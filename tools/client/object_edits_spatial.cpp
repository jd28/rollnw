#include "object_edits.hpp"

#include "../ui/object_details_protocol.hpp"
#include "area_door_hooks.hpp"
#include "area_navigation.hpp"
#include "area_regions.hpp"
#include "area_tile_edits.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaMembership.hpp>
#include <nw/objects/AreaTransforms.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/profiles/nwn1/area_duplication.hpp>
#include <nw/profiles/nwn1/scriptbridge.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/string.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>

#include <fmt/format.h>

#include "object_edits_internal.hpp"

namespace nw::toolset {
using namespace object_edit_detail;

namespace {
constexpr size_t k_area_object_kind_count = 9;

using AreaMembershipCounts = std::array<size_t, k_area_object_kind_count>;

struct AreaObjectMembershipRow {
    ObjectHandle object{};
    size_t index = 0;
    bool before_attached = false;
    bool attached = false;
};

struct AreaObjectMembershipState {
    ObjectHandle area{};
    ObjectHandle attached_selection{};
    ObjectHandle detached_selection{};
    AreaMembershipCounts before_counts{};
    std::vector<AreaObjectMembershipRow> rows;
    bool owns_detached = true;

    ~AreaObjectMembershipState()
    {
        auto* objects = kernel::services().get_mut<ObjectManager>();
        if (!objects || !owns_detached) {
            return;
        }
        for (const auto& row : rows) {
            if (!row.attached && objects->valid(row.object)) {
                objects->destroy(row.object);
            }
        }
    }
};

bool finite_vec3(glm::vec3 value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool valid_transform_state(const ObjectTransformState& state) noexcept
{
    return finite_vec3(state.position)
        && finite_vec3(state.orientation)
        && finite_vec3(state.scale)
        && state.scale.x > 0.0f
        && state.scale.y > 0.0f
        && state.scale.z > 0.0f;
}

bool transform_state_equal(const ObjectTransformState& lhs, const ObjectTransformState& rhs) noexcept
{
    return lhs.position == rhs.position
        && lhs.orientation == rhs.orientation
        && lhs.scale == rhs.scale;
}

ObjectTransformState transform_state(const ObjectSpatialState& spatial) noexcept
{
    return {
        .position = spatial.position,
        .orientation = spatial.orientation,
        .scale = spatial.scale,
    };
}

const ObjectTransformState& transform_values(
    const ObjectTransformEdit& edit, ObjectEditDirection direction, bool replacement) noexcept
{
    const bool forward = direction == ObjectEditDirection::forward;
    return replacement == forward ? edit.after : edit.before;
}

bool editable_area_object(ObjectHandle object) noexcept
{
    switch (object.type) {
    case ObjectType::creature:
    case ObjectType::door:
    case ObjectType::encounter:
    case ObjectType::item:
    case ObjectType::placeable:
    case ObjectType::sound:
    case ObjectType::store:
    case ObjectType::trigger:
    case ObjectType::waypoint:
        return true;
    default:
        return false;
    }
}

template <typename T>
std::optional<size_t> member_index(const Vector<T*>& members, ObjectHandle object)
{
    const auto found = std::find_if(members.begin(), members.end(), [object](const T* member) {
        return member && member->handle() == object;
    });
    if (found == members.end()) {
        return std::nullopt;
    }
    return static_cast<size_t>(std::distance(members.begin(), found));
}

std::optional<size_t> area_object_index(const Area& area, ObjectHandle object)
{
    switch (object.type) {
    case ObjectType::creature:
        return member_index(area.creatures, object);
    case ObjectType::door:
        return member_index(area.doors, object);
    case ObjectType::encounter:
        return member_index(area.encounters, object);
    case ObjectType::item:
        return member_index(area.items, object);
    case ObjectType::placeable:
        return member_index(area.placeables, object);
    case ObjectType::sound:
        return member_index(area.sounds, object);
    case ObjectType::store:
        return member_index(area.stores, object);
    case ObjectType::trigger:
        return member_index(area.triggers, object);
    case ObjectType::waypoint:
        return member_index(area.waypoints, object);
    default:
        return std::nullopt;
    }
}

size_t membership_kind_index(ObjectType type) noexcept
{
    switch (type) {
    case ObjectType::creature:
        return 0;
    case ObjectType::door:
        return 1;
    case ObjectType::encounter:
        return 2;
    case ObjectType::item:
        return 3;
    case ObjectType::placeable:
        return 4;
    case ObjectType::sound:
        return 5;
    case ObjectType::store:
        return 6;
    case ObjectType::trigger:
        return 7;
    case ObjectType::waypoint:
        return 8;
    default:
        assert(false);
        return 0;
    }
}

AreaMembershipCounts area_membership_counts(const Area& area)
{
    return {area.creatures.size(), area.doors.size(), area.encounters.size(),
        area.items.size(), area.placeables.size(), area.sounds.size(),
        area.stores.size(), area.triggers.size(), area.waypoints.size()};
}

AreaMembershipCounts membership_counts(
    const AreaObjectMembershipState& state, bool attached)
{
    auto result = state.before_counts;
    if (attached == state.rows.front().before_attached) {
        return result;
    }
    for (const auto& row : state.rows) {
        auto& count = result[membership_kind_index(row.object.type)];
        if (attached) {
            ++count;
        } else {
            --count;
        }
    }
    return result;
}

bool membership_row_less(const AreaObjectMembershipRow& lhs, const AreaObjectMembershipRow& rhs) noexcept
{
    return std::tuple{lhs.object.type, lhs.index} < std::tuple{rhs.object.type, rhs.index};
}

ObjectEditApplyResult validate_membership_state(
    const AreaObjectMembershipState& state, ObjectEditDirection direction)
{
    if (state.rows.empty() || state.area.type != ObjectType::area) {
        return edit_result(ObjectEditStatus::empty, "Area object membership batch is empty");
    }
    const auto* area = kernel::objects().get<Area>(state.area);
    if (!area) {
        return edit_result(ObjectEditStatus::invalid_batch, "Area object membership target is invalid or stale");
    }

    const bool expected_attached = direction == ObjectEditDirection::forward
        ? state.rows.front().before_attached
        : !state.rows.front().before_attached;
    for (size_t i = 0; i < state.rows.size(); ++i) {
        const auto& row = state.rows[i];
        if (!editable_area_object(row.object) || !valid_live_object(row.object)
            || row.attached != expected_attached
            || row.before_attached != state.rows.front().before_attached
            || (i > 0 && !membership_row_less(state.rows[i - 1], row))) {
            return edit_result(ObjectEditStatus::invalid_batch, "Area object membership batch is invalid");
        }
    }

    const auto expected_counts = membership_counts(state, expected_attached);
    if (area_membership_counts(*area) != expected_counts) {
        return edit_result(ObjectEditStatus::stale_value, "Area object membership counts changed before the edit was applied");
    }
    for (const auto& row : state.rows) {
        const auto current_index = area_object_index(*area, row.object);
        if (expected_attached) {
            if (!current_index || *current_index != row.index) {
                return edit_result(ObjectEditStatus::stale_value, "Area object membership changed before the edit was applied");
            }
        } else if (current_index) {
            return edit_result(ObjectEditStatus::stale_value, "Detached area object was reinserted before the edit was applied");
        }
    }
    return edit_result(ObjectEditStatus::success);
}

ObjectEditApplyResult apply_membership_state(
    AreaObjectMembershipState& state, ObjectEditDirection direction,
    bool publish = true)
{
    auto validation = validate_membership_state(state, direction);
    if (!validation.ok()) {
        return validation;
    }

    auto* area = kernel::objects().get<Area>(state.area);
    const bool target_attached = direction == ObjectEditDirection::forward
        ? !state.rows.front().before_attached
        : state.rows.front().before_attached;
    if (target_attached) {
        if (direction == ObjectEditDirection::forward) {
            try {
                Vector<ObjectSpatialState> placements;
                placements.reserve(state.rows.size());
                for (const auto& row : state.rows) {
                    const auto* spatial = kernel::objects().components().find_spatial(row.object);
                    if (!spatial) {
                        return edit_result(ObjectEditStatus::invalid_batch, "Placed object has no spatial state");
                    }
                    ObjectSpatialState candidate = *spatial;
                    if (!row.attached && candidate.area == object_invalid) {
                        candidate.area = state.area.id;
                    }
                    placements.push_back(candidate);
                }
                std::string door_diagnostic;
                if (!validate_area_door_hook_transforms(
                        state.area, placements, false, door_diagnostic)) {
                    return edit_result(ObjectEditStatus::invalid_batch,
                        std::move(door_diagnostic));
                }
                AreaPlacementNavigation navigation;
                const auto admission = validate_area_placements(navigation, state.area, placements);
                if (!admission.ok()) {
                    return edit_result(ObjectEditStatus::invalid_batch, admission.diagnostic);
                }
            } catch (const std::bad_alloc&) {
                return edit_result(ObjectEditStatus::failed, "Placement input allocation failed");
            } catch (const std::length_error&) {
                return edit_result(ObjectEditStatus::failed, "Placement input exceeds container capacity");
            }
        }
    }
    try {
        std::vector<AreaMembershipRow> rows;
        rows.reserve(state.rows.size());
        for (const auto& row : state.rows) {
            rows.push_back({row.object, row.index});
        }
        PreparedAreaMemberships prepared;
        std::string diagnostic;
        FieldEditFailure failure = FieldEditFailure::unavailable;
        if (!prepare_area_memberships(kernel::objects(), *area, rows, target_attached, prepared, diagnostic, &failure)) {
            const auto status = failure == FieldEditFailure::value_changed ? ObjectEditStatus::stale_value
                : failure == FieldEditFailure::target_changed              ? ObjectEditStatus::invalid_batch
                                                                           : ObjectEditStatus::failed;
            return edit_result(status, std::move(diagnostic));
        }
        publish_area_memberships(std::move(prepared));
    } catch (const std::bad_alloc&) {
        return edit_result(ObjectEditStatus::failed, "Area object membership allocation failed");
    } catch (const std::length_error&) {
        return edit_result(ObjectEditStatus::failed, "Area object membership exceeds container capacity");
    }
    for (auto& row : state.rows) {
        row.attached = target_attached;
    }
    if (target_attached) { state.owns_detached = true; }

    if (!publish) {
        return {ObjectEditStatus::success, static_cast<uint32_t>(state.rows.size()), {}};
    }

    ++g_mutation_state.epoch;
    ++g_mutation_state.area_structure_epoch;
    g_mutation_state.kind = ObjectMutationKind::structure;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.area = state.area;
    const ObjectHandle requested_selection = target_attached
        ? state.attached_selection
        : state.detached_selection;
    const bool selection_attached = requested_selection.type != ObjectType::invalid
        && area_object_index(*area, requested_selection);
    g_mutation_state.object = selection_attached ? requested_selection : ObjectHandle{};
    return {ObjectEditStatus::success, static_cast<uint32_t>(state.rows.size()), {}};
}

ObjectBase* clone_area_object(
    ObjectHandle source, const Area& area, glm::vec3 offset,
    const nwn1::AreaDuplicatePose& pose, std::string& diagnostic)
{
    auto* object = kernel::objects().get_object_base(source);
    const auto* source_spatial = kernel::objects().components().find_spatial(source);
    if (!object || !source_spatial) {
        diagnostic = "Area object clone source is invalid or missing spatial data";
        return nullptr;
    }

    nlohmann::json archive;
    const auto serialized = object_to_component_propset_json(
        object, archive, &kernel::runtime(), SerializationProfile::instance);
    if (!serialized) {
        diagnostic = serialized.error.empty() ? "Area object clone serialization failed" : serialized.error;
        return nullptr;
    }

    ObjectBase* clone = nullptr;
    switch (source.type) {
    case ObjectType::creature:
        clone = kernel::objects().load_instance<Creature>(archive);
        break;
    case ObjectType::door:
        clone = kernel::objects().load_instance<Door>(archive);
        break;
    case ObjectType::encounter:
        clone = kernel::objects().load_instance<Encounter>(archive);
        break;
    case ObjectType::item:
        clone = kernel::objects().load_instance<Item>(archive);
        break;
    case ObjectType::placeable:
        clone = kernel::objects().load_instance<Placeable>(archive);
        break;
    case ObjectType::sound:
        clone = kernel::objects().load_instance<Sound>(archive);
        break;
    case ObjectType::store:
        clone = kernel::objects().load_instance<Store>(archive);
        break;
    case ObjectType::trigger:
        clone = kernel::objects().load_instance<Trigger>(archive);
        break;
    case ObjectType::waypoint:
        clone = kernel::objects().load_instance<Waypoint>(archive);
        break;
    default:
        diagnostic = "Area object type cannot be duplicated";
        return nullptr;
    }
    if (!clone) {
        diagnostic = "Area object clone instantiation failed";
        return nullptr;
    }

    auto& components = kernel::objects().components();
    if (!components.set_area(clone->handle(), area.handle().id)
        || !components.set_position(clone->handle(), pose.position)
        || !components.set_orientation(clone->handle(), pose.orientation)) {
        diagnostic = "Area object clone spatial initialization failed";
        kernel::objects().destroy(clone->handle());
        return nullptr;
    }
    if (source.type == ObjectType::encounter) {
        if (const auto* geometry = components.find_geometry(clone->handle());
            geometry && !geometry->spawn_points.empty()) {
            std::vector<ObjectSpawnPoint> translated{
                geometry->spawn_points.begin(), geometry->spawn_points.end()};
            for (auto& spawn : translated) {
                spawn.position += offset;
            }
            if (!components.set_spawn_points(clone->handle(), translated)) {
                diagnostic = "Encounter clone spawn-point translation failed";
                kernel::objects().destroy(clone->handle());
                return nullptr;
            }
        }
    }
    return clone;
}

CommandResult replay_object_transform_edit(
    const ObjectTransformEdit& edit, ObjectEditDirection direction, std::string_view label, CommandContext& context)
{
    auto applied = apply_object_transform_edit(edit, direction);
    if (!applied.ok()) {
        return command_edit_result(CommandStatus::failed,
            applied.diagnostic.empty() ? "Object transform edit failed" : std::move(applied.diagnostic),
            CommandOutputChannel::error);
    }
    mark_context_dirty(context);
    return command_edit_result(CommandStatus::success, std::string{label}, CommandOutputChannel::none);
}

CommandResult replay_area_object_membership(
    const std::shared_ptr<AreaObjectMembershipState>& state,
    ObjectEditDirection direction,
    std::string_view label,
    CommandContext& context)
{
    auto applied = apply_membership_state(*state, direction);
    if (!applied.ok()) {
        return command_edit_result(CommandStatus::failed,
            applied.diagnostic.empty() ? "Area object membership edit failed" : std::move(applied.diagnostic),
            CommandOutputChannel::error);
    }
    mark_context_dirty(context);
    return command_edit_result(CommandStatus::success, std::string{label}, CommandOutputChannel::none);
}

CommandResult validate_area_object_command(
    ObjectHandle area, std::span<const ObjectHandle> objects, const CommandContext& context)
{
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (!active_tab || active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Area object structural editing is only available in area tabs",
                CommandOutputChannel::warn);
        }
    }
    if (area.type != ObjectType::area || !kernel::objects().get<Area>(area)) {
        return command_edit_result(
            CommandStatus::rejected, "Active area is invalid or stale", CommandOutputChannel::warn);
    }
    if (objects.empty()) {
        return command_edit_result(CommandStatus::noop, "No area objects selected", CommandOutputChannel::none);
    }
    if (objects.size() > std::numeric_limits<uint32_t>::max()) {
        return command_edit_result(
            CommandStatus::rejected, "Area object batch is too large", CommandOutputChannel::warn);
    }

    std::vector<ObjectHandle> ordered{objects.begin(), objects.end()};
    std::sort(ordered.begin(), ordered.end());
    if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end()) {
        return command_edit_result(
            CommandStatus::rejected, "Area object batch contains duplicate handles", CommandOutputChannel::warn);
    }

    const auto* live_area = area.type == ObjectType::area
        ? kernel::objects().get<Area>(area)
        : nullptr;
    for (const auto object : objects) {
        if (!editable_area_object(object) || !valid_live_object(object)
            || !area_object_index(*live_area, object)) {
            return command_edit_result(CommandStatus::rejected,
                "Selected object is not a live authored-object member of the active area",
                CommandOutputChannel::warn);
        }
    }
    return command_edit_result(CommandStatus::success, {}, CommandOutputChannel::none);
}

CommandResult validate_detached_area_object_command(
    ObjectHandle area, std::span<const ObjectHandle> objects, const CommandContext& context)
{
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (!active_tab || active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Area object placement is only available in area tabs",
                CommandOutputChannel::warn);
        }
    }
    const auto* live_area = area.type == ObjectType::area
        ? kernel::objects().get<Area>(area)
        : nullptr;
    if (!live_area) {
        return command_edit_result(
            CommandStatus::rejected, "Active area is invalid or stale", CommandOutputChannel::warn);
    }
    if (objects.empty()) {
        return command_edit_result(CommandStatus::noop, "No area objects to place", CommandOutputChannel::none);
    }
    if (objects.size() > std::numeric_limits<uint32_t>::max()) {
        return command_edit_result(
            CommandStatus::rejected, "Area object batch is too large", CommandOutputChannel::warn);
    }

    std::vector<ObjectHandle> ordered{objects.begin(), objects.end()};
    std::sort(ordered.begin(), ordered.end());
    if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end()) {
        return command_edit_result(
            CommandStatus::rejected, "Area object batch contains duplicate handles", CommandOutputChannel::warn);
    }

    constexpr float k_tile_size = 10.0f;
    const float area_max_x = static_cast<float>(live_area->width) * k_tile_size;
    const float area_max_y = static_cast<float>(live_area->height) * k_tile_size;
    if (live_area->width <= 0 || live_area->height <= 0) {
        return command_edit_result(CommandStatus::rejected,
            "Area dimensions do not define a valid placement boundary",
            CommandOutputChannel::warn);
    }

    for (const auto object : objects) {
        const auto* spatial = kernel::objects().components().find_spatial(object);
        if (!editable_area_object(object) || !valid_live_object(object)
            || area_object_index(*live_area, object) || !spatial
            || spatial->area != area.id || !valid_transform_state(transform_state(*spatial))
            || spatial->position.x < 0.0f || spatial->position.x > area_max_x
            || spatial->position.y < 0.0f || spatial->position.y > area_max_y) {
            return command_edit_result(CommandStatus::rejected,
                "Placed object is not a valid detached authored object in the active area",
                CommandOutputChannel::warn);
        }
    }
    return command_edit_result(CommandStatus::success, {}, CommandOutputChannel::none);
}

std::shared_ptr<AreaObjectMembershipState> make_delete_membership_state(
    ObjectHandle area, std::span<const ObjectHandle> objects)
{
    auto state = std::make_shared<AreaObjectMembershipState>();
    state->area = area;
    state->attached_selection = objects.front();
    const auto* live_area = kernel::objects().get<Area>(area);
    if (!live_area) {
        return {};
    }
    state->before_counts = area_membership_counts(*live_area);
    state->rows.reserve(objects.size());
    for (const auto object : objects) {
        state->rows.push_back({object, *area_object_index(*live_area, object), true, true});
    }
    std::sort(state->rows.begin(), state->rows.end(), membership_row_less);
    return state;
}

struct AreaTileEraseState {
    AreaTileEraseEditBatch batch;
    std::shared_ptr<AreaObjectMembershipState> membership;
};

ObjectEditApplyResult apply_area_tile_erase_edits(
    AreaTileEraseState& state, ObjectEditDirection direction)
{
    if (!state.batch.tiles.rows.empty()) {
        auto validated = area_tile_edit_detail::validate_area_tile_edits(
            state.batch.tiles, direction, state.batch.doors);
        if (!validated.ok()) { return validated; }
    }
    // Membership validates counts/indices and reserves restoration capacity
    // before changing any data. Tile writes below cannot allocate or fail.
    auto applied = apply_membership_state(*state.membership, direction, false);
    if (!applied.ok()) { return applied; }
    const auto changed = area_tile_edit_detail::write_area_tile_edits(state.batch.tiles, direction);
    const auto selection = direction == ObjectEditDirection::inverse
        ? state.membership->attached_selection
        : ObjectHandle{};
    publish_area_structure_changes(state.batch.tiles.area, selection);
    return {.status = ObjectEditStatus::success,
        .applied_count = changed + static_cast<uint32_t>(state.batch.doors.size())};
}

CommandResult replay_area_tile_erase_edits(AreaTileEraseState& state,
    ObjectEditDirection direction, std::string label, CommandContext& context)
{
    const auto applied = apply_area_tile_erase_edits(state, direction);
    if (!applied.ok()) {
        return command_edit_result(CommandStatus::failed, applied.diagnostic,
            CommandOutputChannel::error);
    }
    mark_context_dirty(context);
    return command_edit_result(CommandStatus::success, std::move(label), CommandOutputChannel::none);
}

std::shared_ptr<AreaObjectMembershipState> make_duplicate_membership_state(
    ObjectHandle area,
    std::span<const ObjectHandle> objects,
    const nwn1::AreaDuplicatePlan& plan,
    std::string& diagnostic)
{
    if (plan.poses.size() != objects.size()) {
        diagnostic = "Door duplicate policy batch is invalid";
        return {};
    }
    auto state = std::make_shared<AreaObjectMembershipState>();
    state->area = area;
    state->detached_selection = objects.front();
    auto* live_area = kernel::objects().get<Area>(area);
    if (!live_area) {
        diagnostic = "Active area is no longer available";
        return {};
    }
    state->before_counts = area_membership_counts(*live_area);
    auto next_indices = state->before_counts;
    state->rows.reserve(objects.size());
    for (size_t source_index = 0; source_index < objects.size(); ++source_index) {
        const auto source = objects[source_index];
        auto* clone = clone_area_object(source, *live_area, plan.offset, plan.poses[source_index], diagnostic);
        if (!clone) {
            return {};
        }
        if (state->attached_selection.type == ObjectType::invalid) {
            state->attached_selection = clone->handle();
        }
        const size_t kind_index = membership_kind_index(clone->handle().type);
        state->rows.push_back({clone->handle(), next_indices[kind_index]++, false, false});
    }
    std::sort(state->rows.begin(), state->rows.end(), membership_row_less);
    return state;
}

std::shared_ptr<AreaObjectMembershipState> make_place_membership_state(
    ObjectHandle area, std::span<const ObjectHandle> objects)
{
    auto state = std::make_shared<AreaObjectMembershipState>();
    // Rejected admission must not consume the caller's detached objects.
    state->owns_detached = false;
    state->area = area;
    state->attached_selection = objects.front();
    auto* live_area = kernel::objects().get<Area>(area);
    if (!live_area) {
        return {};
    }
    state->before_counts = area_membership_counts(*live_area);
    auto next_indices = state->before_counts;
    state->rows.reserve(objects.size());
    for (const auto object : objects) {
        const size_t kind_index = membership_kind_index(object.type);
        state->rows.push_back({object, next_indices[kind_index]++, false, false});
    }
    std::sort(state->rows.begin(), state->rows.end(), membership_row_less);
    return state;
}

CommandResult commit_area_object_membership(
    std::shared_ptr<AreaObjectMembershipState> state, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (!state) {
        return command_edit_result(CommandStatus::rejected,
            "Active area is no longer available", CommandOutputChannel::warn);
    }
    auto applied = apply_membership_state(*state, ObjectEditDirection::forward);
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty() ? "Area object membership edit rejected" : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [state, label](CommandContext& undo_context) {
        return replay_area_object_membership(
            state, ObjectEditDirection::inverse, "Undo " + label, undo_context);
    };
    action->redo = [state = std::move(state), label](CommandContext& redo_context) {
        return replay_area_object_membership(
            state, ObjectEditDirection::forward, "Redo " + label, redo_context);
    };
    result.undo_action = std::move(action);
    return result;
}
} // namespace

ObjectEditApplyResult apply_object_transform_edit(
    const ObjectTransformEdit& edit, ObjectEditDirection direction)
{
    if (!editable_area_object(edit.object)
        || !valid_live_object(edit.object)
        || !valid_transform_state(edit.before)
        || !valid_transform_state(edit.after)
        || transform_state_equal(edit.before, edit.after)) {
        return edit_result(ObjectEditStatus::invalid_batch, "Object transform edit is invalid");
    }

    auto& components = kernel::objects().components();
    const auto* spatial = components.find_spatial(edit.object);
    if (!spatial) {
        return edit_result(ObjectEditStatus::invalid_batch, "Object transform edit targets missing spatial data");
    }

    const auto& expected = transform_values(edit, direction, false);
    if (!transform_state_equal(transform_state(*spatial), expected)) {
        return edit_result(ObjectEditStatus::stale_value, "Object transform changed before the edit was applied");
    }

    const auto& replacement = transform_values(edit, direction, true);
    if (direction == ObjectEditDirection::forward && spatial->area != object_invalid) {
        auto proposed = *spatial;
        proposed.position = replacement.position;
        proposed.orientation = replacement.orientation;
        proposed.scale = replacement.scale;
        const std::array rows{proposed};
        std::string door_diagnostic;
        if (!validate_area_door_hook_transforms(
                edit.area, rows, true, door_diagnostic)) {
            return edit_result(ObjectEditStatus::invalid_batch,
                std::move(door_diagnostic));
        }
        AreaPlacementNavigation navigation;
        const auto admission = validate_area_placements(navigation, edit.area, rows);
        if (!admission.ok()) {
            return edit_result(ObjectEditStatus::invalid_batch, admission.diagnostic);
        }
    }

    std::vector<ObjectSpawnPoint> spawn_points_before;
    std::vector<ObjectSpawnPoint> spawn_points_after;
    if (edit.object.type == ObjectType::encounter) {
        if (const auto* geometry = components.find_geometry(edit.object);
            geometry && !geometry->spawn_points.empty()) {
            spawn_points_before.assign(
                geometry->spawn_points.begin(), geometry->spawn_points.end());
            spawn_points_after = spawn_points_before;
            const glm::vec3 delta = replacement.position - expected.position;
            for (auto& spawn : spawn_points_after) {
                spawn.position += delta;
            }
        }
    }
    if (!components.set_position(edit.object, replacement.position)
        || !components.set_orientation(edit.object, replacement.orientation)
        || !components.set_scale(edit.object, replacement.scale)) {
        components.set_position(edit.object, expected.position);
        components.set_orientation(edit.object, expected.orientation);
        components.set_scale(edit.object, expected.scale);
        return edit_result(ObjectEditStatus::failed, "Object transform write failed and was rolled back");
    }
    if (!spawn_points_after.empty()
        && !components.set_spawn_points(edit.object, spawn_points_after)) {
        components.set_position(edit.object, expected.position);
        components.set_orientation(edit.object, expected.orientation);
        components.set_scale(edit.object, expected.scale);
        components.set_spawn_points(edit.object, spawn_points_before);
        return edit_result(ObjectEditStatus::failed,
            "Encounter spawn-point translation failed and was rolled back");
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::spatial;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.object = edit.object;
    return {ObjectEditStatus::success, 1, {}};
}

CommandResult commit_object_transform_edit(
    ObjectTransformEdit edit, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (edit.area.type == ObjectType::invalid) {
        edit.area = context.area_object;
    }
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (!active_tab || active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Object transform editing is only available in area tabs",
                CommandOutputChannel::warn);
        }
    }

    auto applied = apply_object_transform_edit(edit, ObjectEditDirection::forward);
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty() ? "Object transform edit rejected" : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [edit, label](CommandContext& undo_context) {
        return replay_object_transform_edit(
            edit, ObjectEditDirection::inverse, "Undo " + label, undo_context);
    };
    action->redo = [edit, label](CommandContext& redo_context) {
        return replay_object_transform_edit(
            edit, ObjectEditDirection::forward, "Redo " + label, redo_context);
    };
    result.undo_action = std::move(action);
    return result;
}

CommandResult duplicate_area_objects(
    ObjectHandle area,
    std::span<const ObjectHandle> objects,
    std::string label,
    CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    auto validation = validate_area_object_command(area, objects, context);
    if (validation.status != CommandStatus::success) {
        return validation;
    }

    std::string diagnostic;
    const auto* live_area = kernel::objects().get<Area>(area);
    if (!live_area) {
        return command_edit_result(CommandStatus::rejected,
            "Active area is no longer available", CommandOutputChannel::warn);
    }
    nwn1::AreaDuplicatePlan plan;
    if (!nwn1::plan_area_duplicate_placements(*live_area, objects, plan, diagnostic)) {
        return command_edit_result(CommandStatus::rejected,
            std::move(diagnostic), CommandOutputChannel::warn);
    }
    auto state = make_duplicate_membership_state(
        area, objects, plan, diagnostic);
    if (!state) {
        return command_edit_result(CommandStatus::failed,
            diagnostic.empty() ? "Area object duplication failed" : std::move(diagnostic),
            CommandOutputChannel::error);
    }
    return commit_area_object_membership(std::move(state), std::move(label), context);
}

CommandResult delete_area_objects(
    ObjectHandle area,
    std::span<const ObjectHandle> objects,
    std::string label,
    CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    auto validation = validate_area_object_command(area, objects, context);
    if (validation.status != CommandStatus::success) {
        return validation;
    }
    return commit_area_object_membership(
        make_delete_membership_state(area, objects), std::move(label), context);
}

CommandResult commit_area_tile_erase_edits(
    AreaTileEraseEditBatch batch, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (batch.tiles.rows.empty()) {
        return command_edit_result(CommandStatus::rejected,
            "Area eraser requires at least one tile change",
            CommandOutputChannel::warn);
    }
    if (batch.doors.empty()) {
        return commit_area_tile_edits(std::move(batch.tiles), std::move(label), context);
    }
    const auto area = batch.tiles.area;
    if (context.workspace) {
        const auto* tab = context.workspace->active_tab();
        if (!tab || tab->kind != WorkspaceTabKind::area || tab->document.object() != area) {
            return command_edit_result(CommandStatus::rejected,
                "Erasing is only available for the displayed area", CommandOutputChannel::warn);
        }
    }
    std::shared_ptr<AreaTileEraseState> state;
    std::shared_ptr<CommandUndoAction> action;
    try {
        if (std::ranges::any_of(batch.doors, [](ObjectHandle door) {
                return door.type != ObjectType::door;
            })) {
            return command_edit_result(CommandStatus::rejected,
                "Area eraser can only remove doors", CommandOutputChannel::warn);
        }
        auto validated = validate_area_object_command(area, batch.doors, context);
        if (!validated.ok()) { return validated; }
        state = std::make_shared<AreaTileEraseState>();
        state->membership = make_delete_membership_state(area, batch.doors);
        state->batch = std::move(batch);
        action = std::make_shared<CommandUndoAction>();
        action->label = label;
        action->undo = [state, undo_label = "Undo " + label](CommandContext& undo_context) {
            return replay_area_tile_erase_edits(*state, ObjectEditDirection::inverse,
                undo_label, undo_context);
        };
        action->redo = [state, redo_label = "Redo " + label](CommandContext& redo_context) {
            return replay_area_tile_erase_edits(*state, ObjectEditDirection::forward,
                redo_label, redo_context);
        };
    } catch (const std::bad_alloc&) {
        return command_edit_result(CommandStatus::failed,
            "Area eraser undo allocation failed", CommandOutputChannel::error);
    } catch (const std::length_error&) {
        return command_edit_result(CommandStatus::failed,
            "Area eraser undo exceeds container capacity", CommandOutputChannel::error);
    }
    const auto applied = apply_area_tile_erase_edits(*state, ObjectEditDirection::forward);
    if (!applied.ok()) {
        const bool failed = applied.status == ObjectEditStatus::failed;
        return command_edit_result(failed ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic, failed ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }
    mark_context_dirty(context);
    auto result = command_edit_result(CommandStatus::success, std::move(label), CommandOutputChannel::none);
    result.undo_action = std::move(action);
    return result;
}

AreaObjectBlueprintLoadResult load_area_object_blueprints(
    ObjectHandle area,
    std::span<const AreaObjectBlueprintPlacement> placements)
{
    AreaObjectBlueprintLoadResult result;
    if (placements.empty()) {
        result.diagnostic = "Area object blueprint placement batch is empty";
        return result;
    }
    if (placements.size() > std::numeric_limits<uint32_t>::max()) {
        result.status = AreaObjectBlueprintLoadStatus::invalid_input;
        result.diagnostic = "Area object blueprint placement batch is too large";
        return result;
    }

    const auto* live_area = area.type == ObjectType::area
        ? kernel::objects().get<Area>(area)
        : nullptr;
    if (!live_area || live_area->width <= 0 || live_area->height <= 0) {
        result.status = AreaObjectBlueprintLoadStatus::invalid_input;
        result.diagnostic = "Area object blueprint placement target is invalid or stale";
        return result;
    }

    constexpr float k_tile_size = 10.0f;
    const float area_max_x = static_cast<float>(live_area->width) * k_tile_size;
    const float area_max_y = static_cast<float>(live_area->height) * k_tile_size;
    for (const auto& placement : placements) {
        if ((placement.resource.type != ResourceType::utc
                && placement.resource.type != ResourceType::utd
                && placement.resource.type != ResourceType::ute
                && placement.resource.type != ResourceType::uti
                && placement.resource.type != ResourceType::utm
                && placement.resource.type != ResourceType::utp
                && placement.resource.type != ResourceType::uts
                && placement.resource.type != ResourceType::utt
                && placement.resource.type != ResourceType::utw)
            || !placement.resource.valid()
            || !valid_transform_state(placement.transform)
            || placement.transform.position.x < 0.0f
            || placement.transform.position.x > area_max_x
            || placement.transform.position.y < 0.0f
            || placement.transform.position.y > area_max_y) {
            result.status = AreaObjectBlueprintLoadStatus::invalid_input;
            result.diagnostic = "Area object blueprint placement input is invalid or out of bounds";
            return result;
        }
        const bool region = placement.resource.type == ResourceType::ute
            || placement.resource.type == ResourceType::utt;
        if ((!region && !placement.geometry_points.empty())
            || (placement.resource.type != ResourceType::ute
                && !placement.spawn_points.empty())
            || (region && placement.geometry_points.size() < 3)) {
            result.status = AreaObjectBlueprintLoadStatus::invalid_input;
            result.diagnostic = "Area object placement geometry does not match its resource type";
            return result;
        }
        if (region) {
            try {
                std::vector<glm::vec3> world_points;
                world_points.reserve(placement.geometry_points.size());
                glm::mat4 transform{1.0f};
                if (!build_area_object_world_transform(
                        {
                            .position = placement.transform.position,
                            .orientation = placement.transform.orientation,
                            .scale = placement.transform.scale,
                        },
                        transform)) {
                    result.status = AreaObjectBlueprintLoadStatus::invalid_input;
                    result.diagnostic = "Area region transform is invalid";
                    return result;
                }
                for (const glm::vec3 point : placement.geometry_points) {
                    world_points.push_back(
                        glm::vec3{transform * glm::vec4{point, 1.0f}});
                }
                AreaRegionGeometry normalized;
                if (!build_area_region_geometry(live_area->width,
                        live_area->height, world_points, normalized,
                        result.diagnostic)
                    || normalized.root_position != placement.transform.position) {
                    result.status = AreaObjectBlueprintLoadStatus::invalid_input;
                    if (result.diagnostic.empty()) {
                        result.diagnostic = "Region local geometry must begin at the object root";
                    }
                    return result;
                }
            } catch (const std::bad_alloc&) {
                result.status = AreaObjectBlueprintLoadStatus::failed;
                result.diagnostic = "Area region validation allocation failed";
                return result;
            } catch (const std::length_error&) {
                result.status = AreaObjectBlueprintLoadStatus::invalid_input;
                result.diagnostic = "Area region geometry exceeds container capacity";
                return result;
            }
        }
        for (const auto& spawn : placement.spawn_points) {
            if (!finite_vec3(spawn.position)
                || !std::isfinite(spawn.orientation)
                || spawn.position.x < 0.0f || spawn.position.x > area_max_x
                || spawn.position.y < 0.0f || spawn.position.y > area_max_y) {
                result.status = AreaObjectBlueprintLoadStatus::invalid_input;
                result.diagnostic = "Encounter spawn point is invalid or outside the Area";
                return result;
            }
        }
        if (!kernel::resman().contains(placement.resource)) {
            result.status = AreaObjectBlueprintLoadStatus::invalid_input;
            result.diagnostic = "Area object blueprint is not available from the loaded module";
            return result;
        }
    }

    try {
        result.objects.resize(placements.size());
    } catch (const std::bad_alloc&) {
        result.status = AreaObjectBlueprintLoadStatus::failed;
        result.diagnostic = "Area object blueprint output allocation failed";
        return result;
    } catch (const std::length_error&) {
        result.status = AreaObjectBlueprintLoadStatus::invalid_input;
        result.diagnostic = "Area object blueprint placement batch is too large";
        return result;
    }

    size_t loaded_count = 0;
    auto destroy_loaded = [&result, &loaded_count]() {
        for (size_t i = 0; i < loaded_count; ++i) {
            const auto object = result.objects[i];
            if (kernel::objects().valid(object)) {
                kernel::objects().destroy(object);
            }
        }
        result.objects.clear();
    };

    for (const auto& placement : placements) {
        ObjectBase* object = nullptr;
        switch (placement.resource.type) {
        case ResourceType::utc:
            object = kernel::objects().load<Creature>(placement.resource.resref);
            break;
        case ResourceType::utd:
            object = kernel::objects().load<Door>(placement.resource.resref);
            break;
        case ResourceType::ute:
            object = kernel::objects().load<Encounter>(placement.resource.resref);
            break;
        case ResourceType::uti:
            object = kernel::objects().load<Item>(placement.resource.resref);
            break;
        case ResourceType::utm:
            object = kernel::objects().load<Store>(placement.resource.resref);
            break;
        case ResourceType::utp:
            object = kernel::objects().load<Placeable>(placement.resource.resref);
            break;
        case ResourceType::uts:
            object = kernel::objects().load<Sound>(placement.resource.resref);
            break;
        case ResourceType::utt:
            object = kernel::objects().load<Trigger>(placement.resource.resref);
            break;
        case ResourceType::utw:
            object = kernel::objects().load<Waypoint>(placement.resource.resref);
            break;
        default:
            break;
        }
        if (!object) {
            destroy_loaded();
            result.status = AreaObjectBlueprintLoadStatus::failed;
            result.diagnostic = "Area object blueprint instantiation failed";
            return result;
        }

        const auto handle = object->handle();
        auto& components = kernel::objects().components();
        if (!components.set_area(handle, area.id)
            || !components.set_position(handle, placement.transform.position)
            || !components.set_orientation(handle, placement.transform.orientation)
            || !components.set_scale(handle, placement.transform.scale)
            || (!placement.geometry_points.empty()
                && !components.set_geometry(handle, placement.geometry_points))
            || (!placement.spawn_points.empty()
                && !components.set_spawn_points(handle, placement.spawn_points))) {
            kernel::objects().destroy(handle);
            destroy_loaded();
            result.status = AreaObjectBlueprintLoadStatus::failed;
            result.diagnostic = "Area object blueprint spatial initialization failed";
            return result;
        }
        result.objects[loaded_count++] = handle;
    }

    result.status = AreaObjectBlueprintLoadStatus::success;
    return result;
}

CommandResult place_area_objects(
    ObjectHandle area,
    std::span<const ObjectHandle> objects,
    std::string label,
    CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    auto validation = validate_detached_area_object_command(area, objects, context);
    if (validation.status != CommandStatus::success) {
        return validation;
    }
    return commit_area_object_membership(
        make_place_membership_state(area, objects), std::move(label), context);
}

} // namespace nw::toolset
