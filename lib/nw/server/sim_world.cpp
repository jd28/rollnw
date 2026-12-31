#include "sim_world.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace nw::server {
namespace {

bool sim_world_current(const SimWorld& sim) noexcept
{
    return sim.initialized
        && sim.incarnation != 0
        && kernel::services().mode() == kernel::ServiceMode::game
        && sim.service_generation == kernel::services().generation();
}

bool finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool valid_actor_handle(ObjectHandle handle) noexcept
{
    return handle != ObjectHandle{}
    && (handle.type == ObjectType::creature || handle.type == ObjectType::player);
}

uint64_t mix_seed(uint64_t seed, uint64_t salt) noexcept
{
    uint64_t x = seed ^ (salt + 0x9e3779b97f4a7c15ULL);
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

void hash_u64(uint64_t& h, uint64_t value) noexcept
{
    h ^= value;
    h *= 1099511628211ULL;
}

void hash_u32(uint64_t& h, uint32_t value) noexcept
{
    hash_u64(h, static_cast<uint64_t>(value));
}

void hash_f32(uint64_t& h, float value) noexcept
{
    // Normalize -0.0f to +0.0f so canonical hashes remain stable.
    const float normalized = value == 0.0f ? 0.0f : value;
    uint32_t bits = 0;
    std::memcpy(&bits, &normalized, sizeof(bits));
    hash_u32(h, bits);
}

bool pose_bit_is_set(const AreaSimState& area, uint32_t actor_index) noexcept
{
    const size_t word = static_cast<size_t>(actor_index >> 6);
    if (word >= area.dirty_pose_bits.size()) {
        return false;
    }
    return (area.dirty_pose_bits[word] & (1ULL << (actor_index & 63u))) != 0;
}

void set_pose_bit(AreaSimState& area, uint32_t actor_index, bool value) noexcept
{
    const size_t word = static_cast<size_t>(actor_index >> 6);
    if (word >= area.dirty_pose_bits.size()) {
        return;
    }
    const uint64_t mask = 1ULL << (actor_index & 63u);
    if (value) {
        area.dirty_pose_bits[word] |= mask;
    } else {
        area.dirty_pose_bits[word] &= ~mask;
    }
}

void clear_area_slot(AreaSimState& area) noexcept
{
    area.instance_id = AreaInstanceId{};
    area.area_handle = ObjectHandle{};
    area.template_resref = Resref{};
    area.dirty_revision = 0;
    area.rng = DiceRng{};
    area.actor_handles.clear();
    area.poses.clear();
    area.dimensions.clear();
    area.dimension_revision = 0;
    area.actions.clear();
    area.announced_impacts.clear();
    area.remains.clear();
    area.routes.clear();
    area.dirty_pose_bits.clear();
    area.spatial_x.clear();
    area.actor_index_by_handle.clear();
    area.occupied = false;
    area.spatial_dirty = false;
}

} // namespace

SimExecutionScope::SimExecutionScope(SimWorld& sim) noexcept
    : previous_rng_(bind_active_dice_rng(&sim.world_rng))
    , previous_scheduler_(combat::bind_scheduler_state(&sim.combat_scheduler))
    , previous_visuals_(bind_visual_cues(&sim.visual_cues))
    , delayed_scope_(sim.delayed_commands.get(), sim.clock.current_tick)
{
}

SimExecutionScope::~SimExecutionScope() noexcept
{
    bind_active_dice_rng(previous_rng_);
    combat::bind_scheduler_state(previous_scheduler_);
    bind_visual_cues(previous_visuals_);
}

bool initialize_sim_world(SimWorld& sim, const World& world, RunMode mode,
    uint64_t seed, uint64_t initial_wall_ns,
    uint32_t area_capacity, uint32_t max_catchup_ticks)
{
    if (sim.initialized
        || mode == RunMode::edit_workspace
        || !world.incarnation
        || kernel::services().mode() != kernel::ServiceMode::game
        || world.service_generation != kernel::services().generation()
        || world.sessions.empty()
        || world.sessions.size() > world_session_limit
        || area_capacity == 0
        || area_capacity > sim_max_areas) {
        return false;
    }

    SimClock staged_clock;
    if (!initialize_sim_clock(staged_clock, initial_wall_ns, max_catchup_ticks)) {
        return false;
    }

    SimWorld staged;
    staged.mode = mode;
    staged.incarnation = world.incarnation;
    staged.service_generation = world.service_generation;
    staged.seed = seed;
    staged.clock = staged_clock;
    staged.delayed_commands = std::make_unique<smalls::DelayedCommands>();
    staged.world_rng = DiceRng::from_seed(seed);
    staged.combat_scheduler.sync_service_generation(world.service_generation);
    staged.areas.resize(area_capacity);
    staged.area_generations.assign(area_capacity, 0);
    staged.area_slot_by_handle.reserve(area_capacity);
    staged.session_controls.resize(world.sessions.size());
    staged.initialized = true;

    sim = std::move(staged);
    return true;
}

AreaSimState* find_sim_area(SimWorld& sim, AreaInstanceId id) noexcept
{
    if (!sim.initialized || !id.valid() || id.slot >= sim.areas.size()) {
        return nullptr;
    }
    auto& area = sim.areas[id.slot];
    if (!area.occupied || area.instance_id != id) {
        return nullptr;
    }
    return &area;
}

const AreaSimState* find_sim_area(const SimWorld& sim, AreaInstanceId id) noexcept
{
    if (!sim.initialized || !id.valid() || id.slot >= sim.areas.size()) {
        return nullptr;
    }
    const auto& area = sim.areas[id.slot];
    if (!area.occupied || area.instance_id != id) {
        return nullptr;
    }
    return &area;
}

bool register_sim_areas(SimWorld& sim, std::span<const SimAreaRegistration> inputs,
    std::span<AreaInstanceId> out_ids, std::span<Status> results)
{
    if (inputs.size() != out_ids.size() || inputs.size() != results.size()) {
        return false;
    }
    std::fill(out_ids.begin(), out_ids.end(), AreaInstanceId{});
    std::fill(results.begin(), results.end(), Status::invalid_input);

    if (!sim_world_current(sim)) {
        std::fill(results.begin(), results.end(), Status::wrong_world);
        return true;
    }

    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& req = inputs[i];
        if (req.area_handle == ObjectHandle{} || req.area_handle.type != ObjectType::area) {
            results[i] = Status::invalid_input;
            continue;
        }
        if (sim.area_slot_by_handle.contains(req.area_handle.to_ull())) {
            results[i] = Status::duplicate_conflict;
            continue;
        }

        uint16_t free_slot = sim_invalid_area_slot;
        for (size_t slot = 0; slot < sim.areas.size(); ++slot) {
            if (!sim.areas[slot].occupied && sim.area_generations[slot] < UINT32_MAX) {
                free_slot = static_cast<uint16_t>(slot);
                break;
            }
        }
        if (free_slot == sim_invalid_area_slot) {
            results[i] = Status::capacity;
            continue;
        }

        const uint32_t generation = ++sim.area_generations[free_slot];
        auto& area = sim.areas[free_slot];
        clear_area_slot(area);
        area.instance_id = AreaInstanceId{.slot = free_slot, .generation = generation};
        area.area_handle = req.area_handle;
        area.template_resref = req.template_resref;
        const uint64_t salt = (static_cast<uint64_t>(generation) << 16) | static_cast<uint64_t>(free_slot);
        area.rng = DiceRng::from_seed(mix_seed(sim.seed, salt));
        area.occupied = true;

        sim.area_slot_by_handle.emplace(req.area_handle.to_ull(), free_slot);
        ++sim.active_area_count;
        out_ids[i] = area.instance_id;
        results[i] = Status::ok;
    }
    return true;
}

bool retire_sim_areas(SimWorld& sim, std::span<const AreaInstanceId> ids,
    std::span<Status> results)
{
    if (ids.size() != results.size()) {
        return false;
    }
    std::fill(results.begin(), results.end(), Status::invalid_input);

    if (!sim_world_current(sim)) {
        std::fill(results.begin(), results.end(), Status::wrong_world);
        return true;
    }

    for (size_t i = 0; i < ids.size(); ++i) {
        auto* area = find_sim_area(sim, ids[i]);
        if (!area) {
            results[i] = Status::unknown_target;
            continue;
        }
        if (!area->actor_handles.empty()) {
            results[i] = Status::rejected;
            continue;
        }
        sim.area_slot_by_handle.erase(area->area_handle.to_ull());
        clear_area_slot(*area);
        --sim.active_area_count;
        results[i] = Status::ok;
    }
    return true;
}

bool spawn_sim_actors(SimWorld& sim, std::span<const SimActorSpawn> inputs,
    std::span<uint32_t> out_actor_indices, std::span<Status> results)
{
    if (inputs.size() != out_actor_indices.size() || inputs.size() != results.size()) {
        return false;
    }
    std::fill(out_actor_indices.begin(), out_actor_indices.end(), sim_invalid_slot);
    std::fill(results.begin(), results.end(), Status::invalid_input);

    if (!sim_world_current(sim)) {
        std::fill(results.begin(), results.end(), Status::wrong_world);
        return true;
    }

    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& req = inputs[i];
        if (!valid_actor_handle(req.actor) || !finite_vec3(req.position) || !std::isfinite(req.yaw)) {
            results[i] = Status::invalid_input;
            continue;
        }
        auto* area = find_sim_area(sim, req.area);
        if (!area) {
            results[i] = Status::unknown_target;
            continue;
        }
        if (area->actor_index_by_handle.contains(req.actor.to_ull())) {
            results[i] = Status::duplicate_conflict;
            continue;
        }
        if (area->actor_handles.size() >= sim_max_actors_per_area) {
            results[i] = Status::capacity;
            continue;
        }

        const uint32_t actor_index = static_cast<uint32_t>(area->actor_handles.size());
        area->actor_handles.push_back(req.actor);
        area->poses.push_back(AreaActorPose{
            .position = req.position,
            .yaw = req.yaw,
            .speed = 0.0f,
            .actor_index = actor_index,
            .locomotion = 0,
            .flags = pose_flag_dirty,
        });
        area->dimensions.emplace_back();
        area->dimension_revision = 0;
        area->actions.push_back(gameplay::ActorActionState{.actor = req.actor});
        area->announced_impacts.push_back(0);
        area->routes.push_back(AreaRouteState{});

        const size_t required_words = (area->actor_handles.size() + 63u) / 64u;
        if (area->dirty_pose_bits.size() < required_words) {
            area->dirty_pose_bits.resize(required_words, 0);
        }
        mark_sim_actor_pose_dirty(*area, actor_index);

        area->actor_index_by_handle.emplace(req.actor.to_ull(), actor_index);
        area->spatial_dirty = true;
        ++sim.active_actor_count;

        out_actor_indices[i] = actor_index;
        results[i] = Status::ok;
    }
    return true;
}

bool despawn_sim_actors(SimWorld& sim, std::span<const SimActorDespawn> inputs,
    std::span<Status> results)
{
    if (inputs.size() != results.size()) {
        return false;
    }
    std::fill(results.begin(), results.end(), Status::invalid_input);

    if (!sim_world_current(sim)) {
        std::fill(results.begin(), results.end(), Status::wrong_world);
        return true;
    }

    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& req = inputs[i];
        auto* area = find_sim_area(sim, req.area);
        if (!area) {
            results[i] = Status::unknown_target;
            continue;
        }
        const auto it = area->actor_index_by_handle.find(req.actor.to_ull());
        if (it == area->actor_index_by_handle.end()) {
            results[i] = Status::unknown_target;
            continue;
        }

        const uint32_t remove_index = it->second;
        const uint32_t last_index = static_cast<uint32_t>(area->actor_handles.size() - 1);
        const ObjectHandle swapped_handle = area->actor_handles[last_index];
        const bool last_was_dirty = pose_bit_is_set(*area, last_index);

        area->actor_index_by_handle.erase(it);
        if (remove_index != last_index) {
            area->actor_handles[remove_index] = swapped_handle;
            area->poses[remove_index] = area->poses[last_index];
            area->dimensions[remove_index] = area->dimensions[last_index];
            area->poses[remove_index].actor_index = remove_index;
            area->actions[remove_index] = area->actions[last_index];
            area->announced_impacts[remove_index] = area->announced_impacts[last_index];
            area->routes[remove_index] = area->routes[last_index];
            set_pose_bit(*area, remove_index, last_was_dirty);
            area->actor_index_by_handle[swapped_handle.to_ull()] = remove_index;
        }
        set_pose_bit(*area, last_index, false);

        area->actor_handles.pop_back();
        area->poses.pop_back();
        area->dimensions.pop_back();
        area->actions.pop_back();
        area->announced_impacts.pop_back();
        area->routes.pop_back();
        const size_t required_words = (area->actor_handles.size() + 63u) / 64u;
        area->dirty_pose_bits.resize(required_words);

        // Keep session bindings consistent with both the removed and swapped actor.
        for (auto& binding : sim.session_controls) {
            if (binding.area != req.area) {
                continue;
            }
            if (binding.actor == req.actor) {
                binding = SessionControlBinding{};
            } else if (remove_index != last_index && binding.actor == swapped_handle) {
                binding.actor_index = remove_index;
            }
        }

        sim.combat_scheduler.remove(req.actor);
        area->spatial_dirty = true;
        ++area->dirty_revision;
        --sim.active_actor_count;
        results[i] = Status::ok;
    }
    return true;
}

bool bind_sim_sessions(SimWorld& sim, std::span<const SimSessionControlRequest> inputs,
    std::span<Status> results)
{
    if (inputs.size() != results.size()) {
        return false;
    }
    std::fill(results.begin(), results.end(), Status::invalid_input);

    if (!sim_world_current(sim)) {
        std::fill(results.begin(), results.end(), Status::wrong_world);
        return true;
    }

    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& req = inputs[i];
        if (req.session_index >= sim.session_controls.size()) {
            results[i] = Status::invalid_session;
            continue;
        }
        if (req.actor == ObjectHandle{}) {
            sim.session_controls[req.session_index] = SessionControlBinding{};
            results[i] = Status::ok;
            continue;
        }
        const auto* area = find_sim_area(sim, req.area);
        if (!area) {
            results[i] = Status::unknown_target;
            continue;
        }
        const auto it = area->actor_index_by_handle.find(req.actor.to_ull());
        if (it == area->actor_index_by_handle.end()) {
            results[i] = Status::unknown_target;
            continue;
        }
        sim.session_controls[req.session_index] = SessionControlBinding{
            .actor = req.actor,
            .area = req.area,
            .actor_index = it->second,
        };
        results[i] = Status::ok;
    }
    return true;
}

void mark_sim_actor_pose_dirty(AreaSimState& area, uint32_t actor_index) noexcept
{
    if (actor_index >= area.poses.size()) {
        return;
    }
    area.poses[actor_index].flags |= pose_flag_dirty;
    set_pose_bit(area, actor_index, true);
    ++area.dirty_revision;
}

bool find_sim_area_objects_by_tag(const SimWorld& sim, AreaInstanceId area_id,
    std::span<const StringView> tags, std::span<ObjectHandle> out_first_matches)
{
    if (tags.size() != out_first_matches.size()) {
        return false;
    }
    const auto* area = find_sim_area(sim, area_id);
    if (!area || area->area_handle.id == object_invalid) {
        return false;
    }
    const auto& objects = nw::kernel::objects();
    for (size_t i = 0; i < tags.size(); ++i) {
        const auto* obj = objects.get_by_tag_in_area(area->area_handle.id, tags[i], 0);
        out_first_matches[i] = obj ? obj->handle() : ObjectHandle{};
    }
    return true;
}

void clear_sim_area_dirty_poses(AreaSimState& area) noexcept
{
    for (size_t word_idx = 0; word_idx < area.dirty_pose_bits.size(); ++word_idx) {
        uint64_t bits = area.dirty_pose_bits[word_idx];
        while (bits != 0) {
            const uint32_t bit = static_cast<uint32_t>(std::countr_zero(bits));
            const uint32_t actor_index = static_cast<uint32_t>((word_idx << 6) + bit);
            if (actor_index < area.poses.size()) {
                area.poses[actor_index].flags = static_cast<uint16_t>(
                    area.poses[actor_index].flags & ~pose_flag_dirty);
            }
            bits &= (bits - 1);
        }
        area.dirty_pose_bits[word_idx] = 0;
    }
}

uint64_t compute_sim_world_hash(const SimWorld& sim)
{
    uint64_t h = 14695981039346656037ULL; // FNV-1a 64-bit offset basis
    hash_u32(h, static_cast<uint32_t>(sim.mode));
    hash_u64(h, sim.seed);
    hash_u64(h, sim.clock.ticks_per_second);
    hash_u64(h, sim.clock.current_tick);
    hash_u32(h, sim.clock.paused ? 1u : 0u);
    for (const uint64_t word : sim.world_rng.state) {
        hash_u64(h, word);
    }

    // Hash occupied areas in deterministic slot order, with actors ordered by
    // ObjectHandle so swap-remove ordering never affects semantic equality.
    std::vector<std::pair<uint64_t, uint32_t>> actor_order;
    for (const auto& area : sim.areas) {
        if (!area.occupied) {
            continue;
        }
        hash_u32(h, area.instance_id.slot);
        hash_u32(h, area.instance_id.generation);
        hash_u64(h, area.area_handle.to_ull());
        for (const uint64_t word : area.rng.state) {
            hash_u64(h, word);
        }

        actor_order.clear();
        actor_order.reserve(area.actor_handles.size());
        for (uint32_t idx = 0; idx < area.actor_handles.size(); ++idx) {
            actor_order.emplace_back(area.actor_handles[idx].to_ull(), idx);
        }
        std::sort(actor_order.begin(), actor_order.end());

        hash_u64(h, actor_order.size());
        for (const auto& [handle_bits, idx] : actor_order) {
            hash_u64(h, handle_bits);
            const auto& pose = area.poses[idx];
            hash_f32(h, pose.position.x);
            hash_f32(h, pose.position.y);
            hash_f32(h, pose.position.z);
            hash_f32(h, pose.yaw);
            const auto scale = area.dimensions[idx].scale;
            hash_f32(h, scale.x);
            hash_f32(h, scale.y);
            hash_f32(h, scale.z);
            hash_f32(h, pose.speed);
            hash_u32(h, pose.locomotion);
            hash_u32(h, pose.flags);

            const auto& action = area.actions[idx];
            hash_u32(h, static_cast<uint32_t>(action.kind));
            hash_u32(h, static_cast<uint32_t>(action.phase));
            hash_u32(h, static_cast<uint32_t>(action.status));
            hash_u32(h, action.elapsed_ticks);
            hash_u64(h, action.target.to_ull());
            hash_u32(h, static_cast<uint32_t>(action.previous.kind));
            if (action.previous.kind != gameplay::ActionKind::cancel) {
                hash_u64(h, action.previous.target.to_ull());
                hash_f32(h, action.previous.destination.x);
                hash_f32(h, action.previous.destination.y);
                hash_f32(h, action.previous.destination.z);
                hash_f32(h, action.previous.attack_range);
                hash_u32(h, action.previous.in_guard ? 1u : 0u);
            }
        }
    }

    // Hash active combat scheduler rows sorted by attacker handle.
    std::vector<std::pair<uint64_t, uint32_t>> combat_order;
    combat_order.reserve(sim.combat_scheduler.rows.size());
    for (uint32_t idx = 0; idx < sim.combat_scheduler.rows.size(); ++idx) {
        combat_order.emplace_back(sim.combat_scheduler.rows[idx].attacker.to_ull(), idx);
    }
    std::sort(combat_order.begin(), combat_order.end());

    hash_u64(h, combat_order.size());
    for (const auto& [attacker_bits, idx] : combat_order) {
        const auto& row = sim.combat_scheduler.rows[idx];
        hash_u64(h, attacker_bits);
        hash_u64(h, row.target.to_ull());
        hash_u64(h, row.generation);
        hash_u64(h, row.next_attack_tick);
        hash_u32(h, row.windup_ticks);
        hash_u32(h, row.policy_windup_ticks);
        hash_u32(h, row.pacing_ticks);
        hash_u32(h, static_cast<uint32_t>(row.initiative));
        hash_u32(h, row.active ? 1u : 0u);
        hash_u32(h, row.has_acted ? 1u : 0u);
        hash_u32(h, row.paused ? 1u : 0u);
    }

    return h;
}

} // namespace nw::server
