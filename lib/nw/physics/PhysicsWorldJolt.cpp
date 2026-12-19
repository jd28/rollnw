#include "PhysicsWorld.hpp"

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <unordered_map>

namespace nw::physics {
namespace {

constexpr uint32_t kLayerCount = 8u;
constexpr uint32_t kMovingLayerOffset = 8u;
constexpr uint32_t kJoltObjectLayerCount = 16u;

namespace BroadPhaseLayers {
constexpr JPH::BroadPhaseLayer non_moving(0);
constexpr JPH::BroadPhaseLayer moving(1);
constexpr JPH::uint num_layers = 2;
} // namespace BroadPhaseLayers

void ensure_jolt_registered()
{
    static std::once_flag once;
    std::call_once(once, []() {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
        std::atexit([]() {
            JPH::UnregisterTypes();
            delete JPH::Factory::sInstance;
            JPH::Factory::sInstance = nullptr;
        });
    });
}

[[nodiscard]] bool is_finite(float v) noexcept
{
    return std::isfinite(v);
}

[[nodiscard]] bool is_finite(const glm::vec3& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool is_finite(const glm::quat& q) noexcept
{
    return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
}

[[nodiscard]] bool valid_single_layer(uint32_t layer) noexcept
{
    return layer != 0u && (layer & ~PhysicsLayer::all) == 0u && std::has_single_bit(layer);
}

[[nodiscard]] uint32_t layer_bit_index(uint32_t layer) noexcept
{
    return static_cast<uint32_t>(std::countr_zero(layer));
}

[[nodiscard]] JPH::ObjectLayer to_jolt_object_layer(uint32_t layer, PhysicsMotionType motion) noexcept
{
    const uint32_t bit = layer_bit_index(layer);
    const uint32_t offset = (motion == PhysicsMotionType::static_body) ? 0u : kMovingLayerOffset;
    return static_cast<JPH::ObjectLayer>(bit + offset);
}

[[nodiscard]] JPH::Vec3 to_jph_vec3(const glm::vec3& v) noexcept
{
    return JPH::Vec3(v.x, v.y, v.z);
}

[[nodiscard]] JPH::RVec3 to_jph_rvec3(const glm::vec3& v) noexcept
{
    return JPH::RVec3(v.x, v.y, v.z);
}

[[nodiscard]] JPH::Quat to_jph_quat(const glm::quat& q) noexcept
{
    const float len_sq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!(len_sq > 1.0e-12f)) {
        return JPH::Quat::sIdentity();
    }
    const float inv_len = 1.0f / std::sqrt(len_sq);
    return JPH::Quat(q.x * inv_len, q.y * inv_len, q.z * inv_len, q.w * inv_len);
}

[[nodiscard]] glm::vec3 from_jph_vec3(JPH::Vec3Arg v) noexcept
{
    return {v.GetX(), v.GetY(), v.GetZ()};
}

[[nodiscard]] glm::vec3 from_jph_rvec3(JPH::RVec3Arg v) noexcept
{
    return {static_cast<float>(v.GetX()), static_cast<float>(v.GetY()), static_cast<float>(v.GetZ())};
}

[[nodiscard]] glm::quat from_jph_quat(JPH::QuatArg q) noexcept
{
    return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()};
}

[[nodiscard]] JPH::EMotionType to_jph_motion(PhysicsMotionType m) noexcept
{
    switch (m) {
    case PhysicsMotionType::static_body:
        return JPH::EMotionType::Static;
    case PhysicsMotionType::kinematic:
        return JPH::EMotionType::Kinematic;
    case PhysicsMotionType::dynamic:
        return JPH::EMotionType::Dynamic;
    }
    return JPH::EMotionType::Static;
}

[[nodiscard]] JPH::EBackFaceMode to_jph_backface(PhysicsBackFaceMode m) noexcept
{
    return m == PhysicsBackFaceMode::collide
        ? JPH::EBackFaceMode::CollideWithBackFaces
        : JPH::EBackFaceMode::IgnoreBackFaces;
}

[[nodiscard]] PhysicsCharacterGroundState from_jph_ground_state(JPH::CharacterBase::EGroundState s) noexcept
{
    switch (s) {
    case JPH::CharacterBase::EGroundState::OnGround:
        return PhysicsCharacterGroundState::on_ground;
    case JPH::CharacterBase::EGroundState::OnSteepGround:
        return PhysicsCharacterGroundState::on_steep_ground;
    case JPH::CharacterBase::EGroundState::NotSupported:
        return PhysicsCharacterGroundState::not_supported;
    case JPH::CharacterBase::EGroundState::InAir:
        return PhysicsCharacterGroundState::in_air;
    }
    return PhysicsCharacterGroundState::in_air;
}

[[nodiscard]] uint64_t pack_body_id(PhysicsBodyId id) noexcept
{
    return (static_cast<uint64_t>(id.generation) << 32) | static_cast<uint64_t>(id.index);
}

[[nodiscard]] PhysicsBodyId unpack_body_id(uint64_t packed) noexcept
{
    return {
        .index = static_cast<uint32_t>(packed & 0xFFFFFFFFull),
        .generation = static_cast<uint32_t>(packed >> 32),
    };
}

class BitmaskGroupFilter final : public JPH::GroupFilter {
public:
    bool CanCollide(const JPH::CollisionGroup& g1, const JPH::CollisionGroup& g2) const override
    {
        const uint32_t layer1 = g1.GetGroupID();
        const uint32_t mask1 = g1.GetSubGroupID();
        const uint32_t layer2 = g2.GetGroupID();
        const uint32_t mask2 = g2.GetSubGroupID();
        return ((layer1 & mask2) != 0u) && ((layer2 & mask1) != 0u);
    }
};

class BPLayerInterface final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::num_layers; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
    {
        return layer < kMovingLayerOffset ? BroadPhaseLayers::non_moving : BroadPhaseLayers::moving;
    }
};

class ObjVsBPLayerFilter final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer layer1, JPH::BroadPhaseLayer layer2) const override
    {
        if (layer1 < kMovingLayerOffset) {
            return layer2 == BroadPhaseLayers::moving;
        }
        return true;
    }
};

class ObjLayerPairFilter final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer layer1, JPH::ObjectLayer layer2) const override
    {
        return layer1 >= kMovingLayerOffset || layer2 >= kMovingLayerOffset;
    }
};

class LayerMaskObjectFilter final : public JPH::ObjectLayerFilter {
public:
    explicit LayerMaskObjectFilter(uint32_t mask) noexcept
        : mask_(mask)
    {
    }
    bool ShouldCollide(JPH::ObjectLayer layer) const override
    {
        const uint32_t bit = static_cast<uint32_t>(layer) & (kLayerCount - 1u);
        return (mask_ & (1u << bit)) != 0u;
    }

private:
    uint32_t mask_;
};

class SingleIgnoreBodyFilter final : public JPH::BodyFilter {
public:
    explicit SingleIgnoreBodyFilter(JPH::BodyID ignored) noexcept
        : ignored_(ignored)
    {
    }
    bool ShouldCollide(const JPH::BodyID& id) const override
    {
        return ignored_.IsInvalid() || id != ignored_;
    }

private:
    JPH::BodyID ignored_;
};

struct ShapeSlot {
    JPH::RefConst<JPH::Shape> shape;
    uint32_t generation = 1;
    bool alive = false;
};

struct BodySlot {
    JPH::BodyID jolt_id;
    uint64_t user_data = 0;
    uint32_t layer = PhysicsLayer::none;
    uint32_t collision_mask = PhysicsLayer::none;
    PhysicsMotionType motion = PhysicsMotionType::static_body;
    uint32_t generation = 1;
    bool alive = false;
    bool enabled = false;
};

struct CharacterSlot {
    JPH::Ref<JPH::CharacterVirtual> character;
    JPH::RefConst<JPH::Shape> shape;
    uint64_t user_data = 0;
    uint32_t collision_mask = PhysicsLayer::none;
    float max_step_height = 0.40f;
    float stick_to_floor_step_down = 0.50f;
    uint32_t generation = 1;
    bool alive = false;
};

} // namespace

struct PhysicsWorldState::Impl {
    PhysicsWorldConfig config{};
    BPLayerInterface bp_interface;
    ObjVsBPLayerFilter obj_vs_bp_filter;
    ObjLayerPairFilter obj_pair_filter;
    JPH::Ref<BitmaskGroupFilter> group_filter;
    std::unique_ptr<JPH::TempAllocatorImpl> temp_allocator;
    std::unique_ptr<JPH::JobSystem> job_system;
    JPH::PhysicsSystem system;

    Vector<ShapeSlot> shapes;
    Vector<uint32_t> free_shapes;

    Vector<BodySlot> bodies;
    Vector<uint32_t> free_bodies;

    Vector<CharacterSlot> characters;
    Vector<uint32_t> free_characters;

    bool initialized = false;

    [[nodiscard]] const ShapeSlot* resolve_shape(PhysicsShapeId id) const noexcept
    {
        if (!id.valid() || id.index >= shapes.size()) return nullptr;
        const auto& slot = shapes[id.index];
        return (slot.alive && slot.generation == id.generation) ? &slot : nullptr;
    }

    [[nodiscard]] BodySlot* resolve_body(PhysicsBodyId id) noexcept
    {
        if (!id.valid() || id.index >= bodies.size()) return nullptr;
        auto& slot = bodies[id.index];
        return (slot.alive && slot.generation == id.generation) ? &slot : nullptr;
    }

    [[nodiscard]] const BodySlot* resolve_body(PhysicsBodyId id) const noexcept
    {
        if (!id.valid() || id.index >= bodies.size()) return nullptr;
        const auto& slot = bodies[id.index];
        return (slot.alive && slot.generation == id.generation) ? &slot : nullptr;
    }

    [[nodiscard]] CharacterSlot* resolve_character(PhysicsCharacterId id) noexcept
    {
        if (!id.valid() || id.index >= characters.size()) return nullptr;
        auto& slot = characters[id.index];
        return (slot.alive && slot.generation == id.generation) ? &slot : nullptr;
    }

    [[nodiscard]] JPH::BodyID resolve_ignored_jolt_id(PhysicsBodyId id) const noexcept
    {
        const BodySlot* slot = resolve_body(id);
        return slot ? slot->jolt_id : JPH::BodyID();
    }

    void resolve_hit_body(const JPH::BodyID& jolt_id, PhysicsBodyId& out_id,
        uint64_t& out_user_data, uint32_t& out_layer) const noexcept
    {
        const uint64_t packed = system.GetBodyInterfaceNoLock().GetUserData(jolt_id);
        const PhysicsBodyId id = unpack_body_id(packed);
        if (const BodySlot* slot = resolve_body(id)) {
            out_id = id;
            out_user_data = slot->user_data;
            out_layer = slot->layer;
        } else {
            out_id = {};
            out_user_data = 0;
            out_layer = PhysicsLayer::none;
        }
    }
};

PhysicsWorldState::PhysicsWorldState() = default;
PhysicsWorldState::~PhysicsWorldState() = default;
PhysicsWorldState::PhysicsWorldState(PhysicsWorldState&&) noexcept = default;
PhysicsWorldState& PhysicsWorldState::operator=(PhysicsWorldState&&) noexcept = default;

bool PhysicsWorldState::valid() const noexcept
{
    return impl && impl->initialized;
}

std::string_view physics_backend_name() noexcept
{
    return "jolt";
}

PhysicsStatus initialize_physics_world(PhysicsWorldState& world, const PhysicsWorldConfig& config)
{
    if (!is_finite(config.gravity)
        || config.max_bodies == 0u
        || config.max_body_pairs == 0u
        || config.max_contact_constraints == 0u
        || config.worker_threads == 0u) {
        return PhysicsStatus::rejected;
    }

    ensure_jolt_registered();

    auto next = std::make_unique<PhysicsWorldState::Impl>();
    next->config = config;
    next->group_filter = new BitmaskGroupFilter();
    next->temp_allocator = std::make_unique<JPH::TempAllocatorImpl>(16u * 1024u * 1024u);
    if (config.query_only || config.worker_threads <= 1u) {
        next->job_system = std::make_unique<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
    } else {
        next->job_system = std::make_unique<JPH::JobSystemThreadPool>(
            JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers,
            static_cast<int>(config.worker_threads - 1u));
    }

    next->system.Init(
        config.max_bodies,
        0,
        config.max_body_pairs,
        config.max_contact_constraints,
        next->bp_interface,
        next->obj_vs_bp_filter,
        next->obj_pair_filter);
    next->system.SetGravity(to_jph_vec3(config.gravity));

    JPH::PhysicsSettings settings = next->system.GetPhysicsSettings();
    settings.mAllowSleeping = config.allow_sleeping;
    next->system.SetPhysicsSettings(settings);

    next->initialized = true;
    world.impl = std::move(next);
    return PhysicsStatus::ok;
}

PhysicsBatchStats create_primitive_shapes(
    PhysicsWorldState& world,
    std::span<const PhysicsPrimitiveShapeInput> inputs,
    std::span<PhysicsShapeResult> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    auto& impl = *world.impl;
    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        if (!is_finite(in.local_offset)) {
            ++stats.rejected_count;
            continue;
        }

        JPH::ShapeSettings::ShapeResult created;
        JPH::RefConst<JPH::Shape> base_shape;
        bool need_rotate_z_up = false;

        switch (in.kind) {
        case PhysicsShapeKind::sphere:
            if (!is_finite(in.radius) || !(in.radius > 0.0f)) {
                ++stats.rejected_count;
                continue;
            }
            created = JPH::SphereShapeSettings(in.radius).Create();
            break;
        case PhysicsShapeKind::box:
            if (!is_finite(in.half_extents)
                || !(in.half_extents.x > 0.0f)
                || !(in.half_extents.y > 0.0f)
                || !(in.half_extents.z > 0.0f)) {
                ++stats.rejected_count;
                continue;
            }
            created = JPH::BoxShapeSettings(to_jph_vec3(in.half_extents)).Create();
            break;
        case PhysicsShapeKind::capsule:
            if (!is_finite(in.radius) || !is_finite(in.half_height)
                || !(in.radius > 0.0f) || !(in.half_height > 0.0f)) {
                ++stats.rejected_count;
                continue;
            }
            created = JPH::CapsuleShapeSettings(in.half_height, in.radius).Create();
            need_rotate_z_up = true;
            break;
        case PhysicsShapeKind::triangle_mesh:
            ++stats.rejected_count;
            continue;
        }

        if (created.HasError()) {
            ++stats.rejected_count;
            continue;
        }
        base_shape = created.Get();

        const bool has_offset = in.local_offset.x != 0.0f
            || in.local_offset.y != 0.0f
            || in.local_offset.z != 0.0f;
        if (need_rotate_z_up || has_offset) {
            const JPH::Quat rot = need_rotate_z_up
                ? JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 0.5f * JPH::JPH_PI)
                : JPH::Quat::sIdentity();
            auto wrapped = JPH::RotatedTranslatedShapeSettings(
                to_jph_vec3(in.local_offset), rot, base_shape)
                               .Create();
            if (wrapped.HasError()) {
                ++stats.rejected_count;
                continue;
            }
            base_shape = wrapped.Get();
        }

        uint32_t slot_index = invalid_physics_index;
        if (!impl.free_shapes.empty()) {
            slot_index = impl.free_shapes.back();
            impl.free_shapes.pop_back();
        } else {
            slot_index = static_cast<uint32_t>(impl.shapes.size());
            impl.shapes.push_back(ShapeSlot{});
        }
        auto& slot = impl.shapes[slot_index];
        slot.shape = std::move(base_shape);
        slot.alive = true;

        results[i] = {
            .id = {.index = slot_index, .generation = slot.generation},
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }

    return stats;
}

PhysicsBatchStats create_mesh_shapes(
    PhysicsWorldState& world,
    std::span<const PhysicsMeshShapeInput> inputs,
    std::span<PhysicsShapeResult> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    auto& impl = *world.impl;
    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        if (in.vertices.size() < 3u
            || in.indices.size() < 3u
            || (in.indices.size() % 3u) != 0u
            || (in.weld_vertices && (!is_finite(in.weld_tolerance) || !(in.weld_tolerance > 0.0f)))) {
            ++stats.rejected_count;
            continue;
        }

        bool valid_mesh = true;
        for (const auto& v : in.vertices) {
            if (!is_finite(v)) {
                valid_mesh = false;
                break;
            }
        }
        if (valid_mesh) {
            for (uint32_t idx : in.indices) {
                if (idx >= in.vertices.size()) {
                    valid_mesh = false;
                    break;
                }
            }
        }
        if (!valid_mesh) {
            ++stats.rejected_count;
            continue;
        }

        JPH::VertexList vlist;
        JPH::IndexedTriangleList tlist;
        tlist.reserve(in.indices.size() / 3u);

        if (!in.weld_vertices) {
            vlist.reserve(in.vertices.size());
            for (const auto& v : in.vertices) {
                vlist.push_back(JPH::Float3(v.x, v.y, v.z));
            }
            for (size_t t = 0; t + 2u < in.indices.size(); t += 3u) {
                const uint32_t i0 = in.indices[t];
                const uint32_t i1 = in.indices[t + 1u];
                const uint32_t i2 = in.indices[t + 2u];
                if (i0 == i1 || i1 == i2 || i2 == i0) continue;
                tlist.push_back(JPH::IndexedTriangle(i0, i1, i2));
            }
        } else {
            const double inv_tol = 1.0 / static_cast<double>(in.weld_tolerance);
            std::unordered_map<uint64_t, uint32_t> welded;
            welded.reserve(in.vertices.size());
            auto intern_vertex = [&](const glm::vec3& v) -> uint32_t {
                const int64_t qx = static_cast<int64_t>(std::llround(static_cast<double>(v.x) * inv_tol));
                const int64_t qy = static_cast<int64_t>(std::llround(static_cast<double>(v.y) * inv_tol));
                const int64_t qz = static_cast<int64_t>(std::llround(static_cast<double>(v.z) * inv_tol));
                const uint64_t key = (static_cast<uint64_t>(qx & 0x1FFFFFll) << 42)
                    | (static_cast<uint64_t>(qy & 0x1FFFFFll) << 21)
                    | static_cast<uint64_t>(qz & 0x1FFFFFll);
                if (auto it = welded.find(key); it != welded.end()) {
                    return it->second;
                }
                const uint32_t id = static_cast<uint32_t>(vlist.size());
                vlist.push_back(JPH::Float3(v.x, v.y, v.z));
                welded.emplace(key, id);
                return id;
            };
            for (size_t t = 0; t + 2u < in.indices.size(); t += 3u) {
                const uint32_t i0 = intern_vertex(in.vertices[in.indices[t]]);
                const uint32_t i1 = intern_vertex(in.vertices[in.indices[t + 1u]]);
                const uint32_t i2 = intern_vertex(in.vertices[in.indices[t + 2u]]);
                if (i0 == i1 || i1 == i2 || i2 == i0) continue;
                tlist.push_back(JPH::IndexedTriangle(i0, i1, i2));
            }
        }

        if (tlist.empty()) {
            ++stats.rejected_count;
            continue;
        }

        JPH::MeshShapeSettings settings(std::move(vlist), std::move(tlist));
        settings.mMaxTrianglesPerLeaf = 4u;
        // Camera-only worlds issue a handful of casts per frame and build
        // their terrain and walls synchronously on area entry.
        settings.mBuildQuality = impl.config.query_only
            ? JPH::MeshShapeSettings::EBuildQuality::FavorBuildSpeed
            : JPH::MeshShapeSettings::EBuildQuality::FavorRuntimePerformance;
        auto created = settings.Create();
        if (created.HasError()) {
            ++stats.rejected_count;
            continue;
        }

        uint32_t slot_index = invalid_physics_index;
        if (!impl.free_shapes.empty()) {
            slot_index = impl.free_shapes.back();
            impl.free_shapes.pop_back();
        } else {
            slot_index = static_cast<uint32_t>(impl.shapes.size());
            impl.shapes.push_back(ShapeSlot{});
        }
        auto& slot = impl.shapes[slot_index];
        slot.shape = created.Get();
        slot.alive = true;

        results[i] = {
            .id = {.index = slot_index, .generation = slot.generation},
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }

    return stats;
}

PhysicsBatchStats destroy_shapes(
    PhysicsWorldState& world,
    std::span<const PhysicsShapeId> ids)
{
    PhysicsBatchStats stats{.input_count = ids.size()};
    if (!world.valid()) {
        stats.rejected_count = ids.size();
        return stats;
    }

    auto& impl = *world.impl;
    for (PhysicsShapeId id : ids) {
        if (!id.valid() || id.index >= impl.shapes.size()) {
            ++stats.rejected_count;
            continue;
        }
        auto& slot = impl.shapes[id.index];
        if (!slot.alive || slot.generation != id.generation) {
            ++stats.rejected_count;
            continue;
        }
        slot.shape = nullptr;
        slot.alive = false;
        ++slot.generation;
        if (slot.generation == 0u) slot.generation = 1u;
        impl.free_shapes.push_back(id.index);
        ++stats.output_count;
    }
    return stats;
}

PhysicsBatchStats create_bodies(
    PhysicsWorldState& world,
    std::span<const PhysicsBodyCreateInput> inputs,
    std::span<PhysicsBodyCreateResult> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    auto& impl = *world.impl;
    JPH::BodyInterface& bi = impl.system.GetBodyInterface();
    bool added_static = false;

    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        const ShapeSlot* shape_slot = impl.resolve_shape(in.shape);
        if (!shape_slot
            || !is_finite(in.position)
            || !is_finite(in.rotation)
            || !valid_single_layer(in.layer)
            || !is_finite(in.friction) || in.friction < 0.0f
            || !is_finite(in.restitution) || in.restitution < 0.0f
            || !is_finite(in.linear_damping) || in.linear_damping < 0.0f
            || !is_finite(in.angular_damping) || in.angular_damping < 0.0f
            || !is_finite(in.gravity_factor)
            || !is_finite(in.mass) || in.mass < 0.0f) {
            ++stats.rejected_count;
            continue;
        }

        // Dynamic bodies cannot use non-convex triangle mesh shapes in Jolt.
        if (in.motion == PhysicsMotionType::dynamic
            && shape_slot->shape->GetSubType() == JPH::EShapeSubType::Mesh) {
            ++stats.rejected_count;
            continue;
        }

        uint32_t slot_index = invalid_physics_index;
        if (!impl.free_bodies.empty()) {
            slot_index = impl.free_bodies.back();
            impl.free_bodies.pop_back();
        } else {
            slot_index = static_cast<uint32_t>(impl.bodies.size());
            impl.bodies.push_back(BodySlot{});
        }
        auto& slot = impl.bodies[slot_index];
        const PhysicsBodyId body_id{.index = slot_index, .generation = slot.generation};

        JPH::BodyCreationSettings bcs(
            shape_slot->shape,
            to_jph_rvec3(in.position),
            to_jph_quat(in.rotation),
            to_jph_motion(in.motion),
            to_jolt_object_layer(in.layer, in.motion));
        bcs.mUserData = pack_body_id(body_id);
        bcs.mFriction = in.friction;
        bcs.mRestitution = in.restitution;
        bcs.mLinearDamping = in.linear_damping;
        bcs.mAngularDamping = in.angular_damping;
        bcs.mGravityFactor = in.gravity_factor;
        bcs.mIsSensor = in.is_sensor;
        bcs.mCollisionGroup = JPH::CollisionGroup(
            impl.group_filter,
            static_cast<JPH::CollisionGroup::GroupID>(in.layer),
            static_cast<JPH::CollisionGroup::SubGroupID>(in.collision_mask & PhysicsLayer::all));
        if (in.motion == PhysicsMotionType::dynamic && in.mass > 0.0f) {
            bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            bcs.mMassPropertiesOverride.mMass = in.mass;
        }

        JPH::Body* body = bi.CreateBody(bcs);
        if (!body) {
            if (slot_index + 1u == impl.bodies.size()) {
                impl.bodies.pop_back();
            } else {
                impl.free_bodies.push_back(slot_index);
            }
            ++stats.rejected_count;
            continue;
        }

        const JPH::BodyID jolt_id = body->GetID();
        if (in.enabled) {
            const JPH::EActivation act = (in.motion == PhysicsMotionType::dynamic && !impl.config.query_only)
                ? JPH::EActivation::Activate
                : JPH::EActivation::DontActivate;
            bi.AddBody(jolt_id, act);
            if (in.motion == PhysicsMotionType::static_body) {
                added_static = true;
            }
        }

        slot.jolt_id = jolt_id;
        slot.user_data = in.user_data;
        slot.layer = in.layer;
        slot.collision_mask = in.collision_mask & PhysicsLayer::all;
        slot.motion = in.motion;
        slot.alive = true;
        slot.enabled = in.enabled;

        results[i] = {
            .id = body_id,
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }

    if (added_static) {
        impl.system.OptimizeBroadPhase();
    }
    return stats;
}

PhysicsBatchStats destroy_bodies(
    PhysicsWorldState& world,
    std::span<const PhysicsBodyId> ids)
{
    PhysicsBatchStats stats{.input_count = ids.size()};
    if (!world.valid()) {
        stats.rejected_count = ids.size();
        return stats;
    }

    auto& impl = *world.impl;
    JPH::BodyInterface& bi = impl.system.GetBodyInterface();
    bool mutated_static = false;

    for (PhysicsBodyId id : ids) {
        BodySlot* slot = impl.resolve_body(id);
        if (!slot) {
            ++stats.rejected_count;
            continue;
        }
        if (slot->enabled) {
            bi.RemoveBody(slot->jolt_id);
            if (slot->motion == PhysicsMotionType::static_body) {
                mutated_static = true;
            }
        }
        bi.DestroyBody(slot->jolt_id);
        slot->jolt_id = JPH::BodyID();
        slot->alive = false;
        slot->enabled = false;
        ++slot->generation;
        if (slot->generation == 0u) slot->generation = 1u;
        impl.free_bodies.push_back(id.index);
        ++stats.output_count;
    }

    if (mutated_static) {
        impl.system.OptimizeBroadPhase();
    }
    return stats;
}

PhysicsBatchStats set_bodies_enabled(
    PhysicsWorldState& world,
    std::span<const PhysicsBodyToggleInput> inputs,
    std::span<PhysicsStatus> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = PhysicsStatus::rejected;
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    auto& impl = *world.impl;
    JPH::BodyInterface& bi = impl.system.GetBodyInterface();
    bool mutated_static = false;

    for (size_t i = 0; i < inputs.size(); ++i) {
        BodySlot* slot = impl.resolve_body(inputs[i].id);
        if (!slot) {
            results[i] = PhysicsStatus::not_found;
            ++stats.rejected_count;
            continue;
        }
        if (slot->enabled != inputs[i].enabled) {
            if (inputs[i].enabled) {
                const JPH::EActivation act = (slot->motion == PhysicsMotionType::dynamic && !impl.config.query_only)
                    ? JPH::EActivation::Activate
                    : JPH::EActivation::DontActivate;
                bi.AddBody(slot->jolt_id, act);
            } else {
                bi.RemoveBody(slot->jolt_id);
            }
            slot->enabled = inputs[i].enabled;
            if (slot->motion == PhysicsMotionType::static_body) {
                mutated_static = true;
            }
        }
        results[i] = PhysicsStatus::ok;
        ++stats.output_count;
    }

    if (mutated_static) {
        impl.system.OptimizeBroadPhase();
    }
    return stats;
}

PhysicsBatchStats set_body_transforms(
    PhysicsWorldState& world,
    std::span<const PhysicsBodyTransformInput> inputs,
    std::span<PhysicsStatus> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = PhysicsStatus::rejected;
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    auto& impl = *world.impl;
    JPH::BodyInterface& bi = impl.system.GetBodyInterface();
    bool mutated_static = false;

    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& in = inputs[i];
        BodySlot* slot = impl.resolve_body(in.id);
        if (!slot) {
            results[i] = PhysicsStatus::not_found;
            ++stats.rejected_count;
            continue;
        }
        if (!is_finite(in.position) || !is_finite(in.rotation)) {
            results[i] = PhysicsStatus::rejected;
            ++stats.rejected_count;
            continue;
        }
        const JPH::EActivation act = (in.wake && slot->motion != PhysicsMotionType::static_body && !impl.config.query_only)
            ? JPH::EActivation::Activate
            : JPH::EActivation::DontActivate;
        bi.SetPositionAndRotation(slot->jolt_id, to_jph_rvec3(in.position), to_jph_quat(in.rotation), act);
        if (slot->motion == PhysicsMotionType::static_body && slot->enabled) {
            mutated_static = true;
        }
        results[i] = PhysicsStatus::ok;
        ++stats.output_count;
    }

    if (mutated_static) {
        impl.system.OptimizeBroadPhase();
    }
    return stats;
}

PhysicsBatchStats read_body_transforms(
    const PhysicsWorldState& world,
    std::span<const PhysicsBodyId> ids,
    std::span<PhysicsBodyTransformResult> results)
{
    PhysicsBatchStats stats{.input_count = ids.size()};
    if (!world.valid() || ids.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = ids.size();
        return stats;
    }

    const auto& impl = *world.impl;
    const JPH::BodyInterface& bi = impl.system.GetBodyInterfaceNoLock();

    for (size_t i = 0; i < ids.size(); ++i) {
        results[i] = {};
        const BodySlot* slot = impl.resolve_body(ids[i]);
        if (!slot) {
            results[i].status = PhysicsStatus::not_found;
            ++stats.rejected_count;
            continue;
        }
        JPH::RVec3 pos;
        JPH::Quat rot;
        bi.GetPositionAndRotation(slot->jolt_id, pos, rot);
        results[i] = {
            .position = from_jph_rvec3(pos),
            .rotation = from_jph_quat(rot),
            .linear_velocity = from_jph_vec3(bi.GetLinearVelocity(slot->jolt_id)),
            .active = slot->enabled && bi.IsActive(slot->jolt_id),
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }
    return stats;
}

PhysicsBatchStats cast_rays(
    const PhysicsWorldState& world,
    std::span<const PhysicsRayInput> inputs,
    std::span<PhysicsRayHit> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    const auto& impl = *world.impl;
    const JPH::NarrowPhaseQuery& npq = impl.system.GetNarrowPhaseQueryNoLock();
    const JPH::BroadPhaseLayerFilter all_bp;
    const JPH::BodyLockInterfaceNoLock& lock_if = impl.system.GetBodyLockInterfaceNoLock();

    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        if (!is_finite(in.origin) || !is_finite(in.displacement)) {
            ++stats.rejected_count;
            continue;
        }

        results[i].status = PhysicsStatus::ok;
        const float len_sq = in.displacement.x * in.displacement.x
            + in.displacement.y * in.displacement.y
            + in.displacement.z * in.displacement.z;
        if (in.layer_mask == PhysicsLayer::none || !(len_sq > 1.0e-12f)) {
            ++stats.output_count;
            continue;
        }

        const JPH::RRayCast ray(to_jph_rvec3(in.origin), to_jph_vec3(in.displacement));
        JPH::RayCastSettings settings;
        settings.mBackFaceModeTriangles = to_jph_backface(in.back_face_mode);
        settings.mBackFaceModeConvex = to_jph_backface(in.back_face_mode);

        JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> collector;
        const LayerMaskObjectFilter obj_filter(in.layer_mask);
        const SingleIgnoreBodyFilter body_filter(impl.resolve_ignored_jolt_id(in.ignored_body));
        npq.CastRay(ray, settings, collector, all_bp, obj_filter, body_filter);

        if (collector.HadHit()) {
            const JPH::RayCastResult& hit = collector.mHit;
            const JPH::RVec3 hit_pos = ray.GetPointOnRay(hit.mFraction);
            glm::vec3 normal{0.0f, 0.0f, 1.0f};
            if (const JPH::Body* body = lock_if.TryGetBody(hit.mBodyID)) {
                normal = from_jph_vec3(body->GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, hit_pos));
            }
            PhysicsBodyId body_id{};
            uint64_t user_data = 0;
            uint32_t layer = PhysicsLayer::none;
            impl.resolve_hit_body(hit.mBodyID, body_id, user_data, layer);
            results[i] = {
                .position = from_jph_rvec3(hit_pos),
                .normal = normal,
                .fraction = hit.mFraction,
                .body = body_id,
                .user_data = user_data,
                .layer = layer,
                .hit = true,
                .status = PhysicsStatus::ok,
            };
        }
        ++stats.output_count;
    }
    return stats;
}

PhysicsBatchStats cast_spheres(
    const PhysicsWorldState& world,
    std::span<const PhysicsSphereCastInput> inputs,
    std::span<PhysicsSphereCastHit> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    const auto& impl = *world.impl;
    const JPH::NarrowPhaseQuery& npq = impl.system.GetNarrowPhaseQueryNoLock();
    const JPH::BroadPhaseLayerFilter all_bp;

    // Cache the sphere shape across contiguous inputs sharing the same radius.
    float cached_radius = -1.0f;
    JPH::RefConst<JPH::Shape> cached_sphere;

    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        if (!is_finite(in.origin)
            || !is_finite(in.displacement)
            || !is_finite(in.radius)
            || !(in.radius > 0.0f)) {
            ++stats.rejected_count;
            continue;
        }

        results[i].status = PhysicsStatus::ok;
        const float len_sq = in.displacement.x * in.displacement.x
            + in.displacement.y * in.displacement.y
            + in.displacement.z * in.displacement.z;
        if (in.layer_mask == PhysicsLayer::none || !(len_sq > 1.0e-12f)) {
            ++stats.output_count;
            continue;
        }

        if (!cached_sphere || cached_radius != in.radius) {
            cached_sphere = new JPH::SphereShape(in.radius);
            cached_radius = in.radius;
        }

        const JPH::RShapeCast shape_cast = JPH::RShapeCast::sFromWorldTransform(
            cached_sphere,
            JPH::Vec3::sOne(),
            JPH::RMat44::sTranslation(to_jph_rvec3(in.origin)),
            to_jph_vec3(in.displacement));
        JPH::ShapeCastSettings settings;
        settings.mBackFaceModeTriangles = to_jph_backface(in.back_face_mode);
        settings.mBackFaceModeConvex = to_jph_backface(in.back_face_mode);
        settings.mReturnDeepestPoint = false;

        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
        const LayerMaskObjectFilter obj_filter(in.layer_mask);
        const SingleIgnoreBodyFilter body_filter(impl.resolve_ignored_jolt_id(in.ignored_body));
        npq.CastShape(shape_cast, settings, JPH::RVec3::sZero(), collector, all_bp, obj_filter, body_filter);

        if (collector.HadHit()) {
            const JPH::ShapeCastResult& hit = collector.mHit;
            const glm::vec3 center = in.origin + in.displacement * hit.mFraction;
            glm::vec3 normal = -from_jph_vec3(hit.mPenetrationAxis);
            const float nlen = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
            if (nlen > 1.0e-6f) {
                normal /= nlen;
            } else {
                normal = {0.0f, 0.0f, 1.0f};
            }
            PhysicsBodyId body_id{};
            uint64_t user_data = 0;
            uint32_t layer = PhysicsLayer::none;
            impl.resolve_hit_body(hit.mBodyID2, body_id, user_data, layer);
            results[i] = {
                .center_at_hit = center,
                .contact_point = from_jph_vec3(hit.mContactPointOn2),
                .normal = normal,
                .fraction = hit.mFraction,
                .body = body_id,
                .user_data = user_data,
                .layer = layer,
                .hit = true,
                .status = PhysicsStatus::ok,
            };
        }
        ++stats.output_count;
    }
    return stats;
}

PhysicsBatchStats overlap_spheres(
    const PhysicsWorldState& world,
    std::span<const PhysicsSphereOverlapInput> inputs,
    Vector<PhysicsOverlapHit>& hit_arena,
    std::span<PhysicsSphereOverlapResult> results)
{
    hit_arena.clear();
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    const auto& impl = *world.impl;
    const JPH::NarrowPhaseQuery& npq = impl.system.GetNarrowPhaseQueryNoLock();
    const JPH::BroadPhaseLayerFilter all_bp;

    float cached_radius = -1.0f;
    JPH::RefConst<JPH::Shape> cached_sphere;

    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        if (!is_finite(in.center) || !is_finite(in.radius) || !(in.radius > 0.0f)) {
            ++stats.rejected_count;
            continue;
        }

        const uint32_t offset = static_cast<uint32_t>(hit_arena.size());
        if (in.layer_mask == PhysicsLayer::none) {
            results[i] = {.hit_offset = offset, .hit_count = 0u, .status = PhysicsStatus::ok};
            ++stats.output_count;
            continue;
        }

        if (!cached_sphere || cached_radius != in.radius) {
            cached_sphere = new JPH::SphereShape(in.radius);
            cached_radius = in.radius;
        }

        JPH::CollideShapeSettings settings;
        settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
        JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
        const LayerMaskObjectFilter obj_filter(in.layer_mask);
        const SingleIgnoreBodyFilter body_filter(impl.resolve_ignored_jolt_id(in.ignored_body));
        npq.CollideShape(
            cached_sphere,
            JPH::Vec3::sOne(),
            JPH::RMat44::sTranslation(to_jph_rvec3(in.center)),
            settings,
            JPH::RVec3::sZero(),
            collector,
            all_bp,
            obj_filter,
            body_filter);

        // Deduplicate multiple sub-shape/triangle contacts against the same body.
        for (const JPH::CollideShapeResult& hit : collector.mHits) {
            PhysicsBodyId body_id{};
            uint64_t user_data = 0;
            uint32_t layer = PhysicsLayer::none;
            impl.resolve_hit_body(hit.mBodyID2, body_id, user_data, layer);
            if (!body_id.valid()) continue;

            bool duplicate = false;
            for (size_t j = offset; j < hit_arena.size(); ++j) {
                if (hit_arena[j].body == body_id) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                hit_arena.push_back({
                    .body = body_id,
                    .user_data = user_data,
                    .layer = layer,
                });
            }
        }

        results[i] = {
            .hit_offset = offset,
            .hit_count = static_cast<uint32_t>(hit_arena.size()) - offset,
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }
    return stats;
}

PhysicsBatchStats create_characters(
    PhysicsWorldState& world,
    std::span<const PhysicsCharacterCreateInput> inputs,
    std::span<PhysicsCharacterCreateResult> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    auto& impl = *world.impl;
    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        if (!is_finite(in.position)
            || !is_finite(in.radius) || !(in.radius > 0.0f)
            || !is_finite(in.height) || !(in.height >= 2.0f * in.radius + 0.01f)
            || !is_finite(in.max_slope_radians) || in.max_slope_radians < 0.0f || in.max_slope_radians > 1.5707964f
            || !is_finite(in.max_step_height) || in.max_step_height < 0.0f
            || !is_finite(in.stick_to_floor_step_down) || in.stick_to_floor_step_down < 0.0f) {
            ++stats.rejected_count;
            continue;
        }

        const float half_height = 0.5f * (in.height - 2.0f * in.radius);
        auto shape_res = JPH::RotatedTranslatedShapeSettings(
            JPH::Vec3(0.0f, 0.0f, 0.5f * in.height),
            JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 0.5f * JPH::JPH_PI),
            new JPH::CapsuleShape(half_height, in.radius))
                             .Create();
        if (shape_res.HasError()) {
            ++stats.rejected_count;
            continue;
        }

        JPH::CharacterVirtualSettings cvs;
        cvs.mUp = JPH::Vec3(0.0f, 0.0f, 1.0f);
        cvs.mSupportingVolume = JPH::Plane(JPH::Vec3(0.0f, 0.0f, 1.0f), -in.radius);
        cvs.mShape = shape_res.Get();
        cvs.mMaxSlopeAngle = in.max_slope_radians;

        JPH::Ref<JPH::CharacterVirtual> ch(new JPH::CharacterVirtual(
            &cvs, to_jph_rvec3(in.position), JPH::Quat::sIdentity(), 0, &impl.system));

        uint32_t slot_index = invalid_physics_index;
        if (!impl.free_characters.empty()) {
            slot_index = impl.free_characters.back();
            impl.free_characters.pop_back();
        } else {
            slot_index = static_cast<uint32_t>(impl.characters.size());
            impl.characters.push_back(CharacterSlot{});
        }
        auto& slot = impl.characters[slot_index];
        slot.character = std::move(ch);
        slot.shape = shape_res.Get();
        slot.user_data = in.user_data;
        slot.collision_mask = in.collision_mask & PhysicsLayer::all;
        slot.max_step_height = in.max_step_height;
        slot.stick_to_floor_step_down = in.stick_to_floor_step_down;
        slot.alive = true;

        results[i] = {
            .id = {.index = slot_index, .generation = slot.generation},
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }
    return stats;
}

PhysicsBatchStats destroy_characters(
    PhysicsWorldState& world,
    std::span<const PhysicsCharacterId> ids)
{
    PhysicsBatchStats stats{.input_count = ids.size()};
    if (!world.valid()) {
        stats.rejected_count = ids.size();
        return stats;
    }

    auto& impl = *world.impl;
    for (PhysicsCharacterId id : ids) {
        CharacterSlot* slot = impl.resolve_character(id);
        if (!slot) {
            ++stats.rejected_count;
            continue;
        }
        slot->character = nullptr;
        slot->shape = nullptr;
        slot->alive = false;
        ++slot->generation;
        if (slot->generation == 0u) slot->generation = 1u;
        impl.free_characters.push_back(id.index);
        ++stats.output_count;
    }
    return stats;
}

PhysicsBatchStats move_characters(
    PhysicsWorldState& world,
    std::span<const PhysicsCharacterMoveInput> inputs,
    std::span<PhysicsCharacterMoveResult> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid() || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    auto& impl = *world.impl;
    const JPH::BroadPhaseLayerFilter all_bp;
    const JPH::BodyFilter all_bodies;
    const JPH::ShapeFilter all_shapes;
    const JPH::Vec3 gravity = impl.system.GetGravity();

    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        CharacterSlot* slot = impl.resolve_character(in.id);
        if (!slot) {
            results[i].status = PhysicsStatus::not_found;
            ++stats.rejected_count;
            continue;
        }
        if (!is_finite(in.desired_velocity) || !is_finite(in.dt) || !(in.dt > 0.0f)) {
            results[i].status = PhysicsStatus::rejected;
            ++stats.rejected_count;
            continue;
        }

        slot->character->SetLinearVelocity(to_jph_vec3(in.desired_velocity));
        JPH::CharacterVirtual::ExtendedUpdateSettings ext;
        ext.mStickToFloorStepDown = JPH::Vec3(0.0f, 0.0f, -slot->stick_to_floor_step_down);
        ext.mWalkStairsStepUp = JPH::Vec3(0.0f, 0.0f, slot->max_step_height);

        const LayerMaskObjectFilter obj_filter(slot->collision_mask);
        slot->character->ExtendedUpdate(
            in.dt, gravity, ext, all_bp, obj_filter, all_bodies, all_shapes, *impl.temp_allocator);

        results[i] = {
            .position = from_jph_rvec3(slot->character->GetPosition()),
            .linear_velocity = from_jph_vec3(slot->character->GetLinearVelocity()),
            .ground_normal = from_jph_vec3(slot->character->GetGroundNormal()),
            .ground_state = from_jph_ground_state(slot->character->GetGroundState()),
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }
    return stats;
}

PhysicsBatchStats step_physics_worlds(
    std::span<const PhysicsStepInput> inputs,
    std::span<PhysicsStatus> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (inputs.size() != results.size()) {
        for (auto& r : results) {
            r = PhysicsStatus::rejected;
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& in = inputs[i];
        if (!in.world
            || !in.world->valid()
            || !is_finite(in.dt)
            || !(in.dt > 0.0f)
            || in.collision_steps == 0u) {
            results[i] = PhysicsStatus::rejected;
            ++stats.rejected_count;
            continue;
        }
        auto& impl = *in.world->impl;
        if (!impl.config.query_only) {
            impl.system.Update(
                in.dt,
                static_cast<int>(in.collision_steps),
                impl.temp_allocator.get(),
                impl.job_system.get());
        }
        results[i] = PhysicsStatus::ok;
        ++stats.output_count;
    }
    return stats;
}

PhysicsStatus step_physics_world(
    PhysicsWorldState& world,
    float dt,
    uint32_t collision_steps)
{
    const PhysicsStepInput input{
        .world = &world,
        .dt = dt,
        .collision_steps = collision_steps,
    };
    PhysicsStatus result = PhysicsStatus::rejected;
    (void)step_physics_worlds(std::span{&input, 1u}, std::span{&result, 1u});
    return result;
}

} // namespace nw::physics
