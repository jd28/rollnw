#include "area_object_editor.hpp"
#include "editor_input.hpp"
#include "toolset_backend.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/util/string.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <new>
#include <numbers>
#include <random>
#include <utility>

namespace nw::toolset {

void randomize_object_orientations(std::span<glm::vec3> output)
{
    if (output.empty()) { return; }
    thread_local std::mt19937 generator{std::random_device{}()};
    std::uniform_real_distribution<float> distribution{0.0f, 2.0f * std::numbers::pi_v<float>};
    for (auto& orientation : output) {
        const float angle = distribution(generator);
        orientation = {std::cos(angle), std::sin(angle), 0.0f};
    }
}

CommandResult prepare_object_transform_commands(const CommandInvocation& invocation,
    std::span<const ObjectSpatialState> input, std::span<ObjectSpatialAssignment> output)
{
    const auto reject = [](std::string message) {
        return CommandResult{.status = CommandStatus::rejected, .message = std::move(message), .output_channel = CommandOutputChannel::warn};
    };
    if (input.size() != output.size() || input.size() > object_spatial_owners_limit) { return reject("Transform batch size is invalid"); }
    const bool position = invocation.command_id == "object.transform.set_position";
    const bool rotate = invocation.command_id == "object.transform.rotate";
    const bool scale = invocation.command_id == "object.transform.scale";
    const bool randomize = invocation.command_id == "object.transform.randomize_orientation";
    if (!position && !rotate && !scale && !randomize) { return reject("Unknown transform command"); }
    const size_t count = position ? 3 : randomize ? 0
                                                  : 1;
    if (invocation.args.size() != count) { return reject("Incorrect transform argument count"); }
    glm::vec3 values{};
    for (size_t i = 0; i < count; ++i) {
        const auto parsed = nw::string::from<float>(command_arg_string(invocation.args, i));
        if (!parsed || !std::isfinite(*parsed)) { return reject("Transform arguments must be finite numbers"); }
        values[static_cast<int>(i)] = *parsed;
    }
    if (scale && values.x <= 0) { return reject("Scale factor must be positive"); }
    const auto finite = [](glm::vec3 value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); };
    std::array<ObjectSpatialAssignment, object_spatial_owners_limit> staged;
    bool changed = false;
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& source = input[i];
        const auto type = source.owner.type;
        if (type != ObjectType::creature && type != ObjectType::placeable && type != ObjectType::item) { return reject("Select a Creature, Placeable, or Item to transform"); }
        if (source.owner.id == object_invalid || std::ranges::find(input.first(i), source.owner, &ObjectSpatialState::owner) != input.first(i).end()) { return reject("Transform owners are invalid or repeated"); }
        auto& row = staged[i];
        row.target = {source.owner, position ? ObjectSpatialField::position : scale ? ObjectSpatialField::scale
                                                                                    : ObjectSpatialField::orientation};
        row.expected = position ? source.position : scale ? source.scale
                                                          : source.orientation;
        if (!finite(row.expected)) { return reject("Displayed transform is nonfinite"); }
        row.desired = row.expected;
        if (position) {
            row.desired = values;
        } else if (scale) {
            row.desired = row.expected * values.x;
        } else if (randomize) {
            randomize_object_orientations(std::span{&row.desired, 1});
        } else if (values.x != 0) {
            const float angle = (std::abs(row.expected.x) > 1.0e-6f || std::abs(row.expected.y) > 1.0e-6f
                                        ? std::atan2(row.expected.y, row.expected.x)
                                        : 0.0f)
                + values.x * std::numbers::pi_v<float> / 180.0f;
            row.desired = {std::cos(angle), std::sin(angle), 0.0f};
        }
        if (!finite(row.desired) || (scale && (row.desired.x <= 0 || row.desired.y <= 0 || row.desired.z <= 0))) { return reject("Transform result is invalid"); }
        changed |= row.expected != row.desired;
    }
    if (!changed) { return {.status = CommandStatus::noop, .message = "Object transform is unchanged", .output_channel = CommandOutputChannel::none}; }
    std::copy_n(staged.begin(), input.size(), output.begin());
    return {.status = CommandStatus::success};
}

bool editable_area_object(nw::ObjectHandle object) noexcept
{
    switch (object.type) {
    case nw::ObjectType::creature:
    case nw::ObjectType::door:
    case nw::ObjectType::encounter:
    case nw::ObjectType::item:
    case nw::ObjectType::placeable:
    case nw::ObjectType::sound:
    case nw::ObjectType::store:
    case nw::ObjectType::trigger:
    case nw::ObjectType::waypoint:
        return true;
    default:
        return false;
    }
}

bool snap_area_door_preview(
    nw::ObjectHandle area,
    nw::ObjectHandle door,
    glm::vec3 requested_position,
    std::unique_ptr<nw::toolset::AreaDoorHookSnapshot>& hooks,
    int32_t& hook_type,
    nw::ObjectSpatialState& preview,
    std::string& diagnostic)
{
    constexpr int32_t k_unresolved_hook_type = -2;
    constexpr int32_t k_invalid_hook_type = -3;
    if (door.type != nw::ObjectType::door) {
        return true;
    }
    if (hook_type == k_unresolved_hook_type) {
        hook_type = nw::toolset::area_door_hook_type(door)
                        .value_or(k_invalid_hook_type);
    }
    if (hook_type == k_invalid_hook_type) {
        diagnostic = "Door hook policy is invalid or unavailable";
        return false;
    }
    if (!hooks) {
        const auto* live_area = nw::kernel::objects().get<nw::Area>(area);
        if (!live_area) {
            diagnostic = "Active area is invalid or stale";
            return false;
        }
        try {
            hooks = std::make_unique<nw::toolset::AreaDoorHookSnapshot>();
        } catch (const std::bad_alloc&) {
            diagnostic = "Door-hook snapshot allocation failed";
            return false;
        }
        if (!nw::toolset::build_area_door_hooks(*live_area, *hooks, diagnostic)) {
            hooks.reset();
            return false;
        }
    }
    const auto hook = nw::toolset::nearest_area_door_hook(
        *hooks, requested_position, hook_type, door);
    if (!hook) {
        diagnostic = "No compatible unoccupied door hook is available";
        return false;
    }
    preview.position = hook->position;
    preview.orientation = hook->orientation;
    diagnostic.clear();
    return true;
}

bool placement_blueprint_resource(const nw::Resource& resource) noexcept
{
    return resource.valid()
        && (resource.type == nw::ResourceType::utc
            || resource.type == nw::ResourceType::utd
            || resource.type == nw::ResourceType::ute
            || resource.type == nw::ResourceType::utp
            || resource.type == nw::ResourceType::uti
            || resource.type == nw::ResourceType::utm
            || resource.type == nw::ResourceType::uts
            || resource.type == nw::ResourceType::utt
            || resource.type == nw::ResourceType::utw);
}

bool region_blueprint_resource(const nw::Resource& resource) noexcept
{
    return resource.type == nw::ResourceType::ute
        || resource.type == nw::ResourceType::utt;
}

bool area_object_placement_position_valid(nw::ObjectHandle area, glm::vec3 position)
{
    constexpr float k_tile_size = 10.0f;
    if (area.type != nw::ObjectType::area) {
        return false;
    }
    const auto* live_area = nw::kernel::objects().get<nw::Area>(area);
    return live_area && live_area->width > 0 && live_area->height > 0
        && std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z)
        && position.x >= 0.0f
        && position.x <= static_cast<float>(live_area->width) * k_tile_size
        && position.y >= 0.0f
        && position.y <= static_cast<float>(live_area->height) * k_tile_size;
}

std::optional<CommandResult> apply_area_object_wheel_action(const EditorWheelAction& action,
    ToolsetBackend& backend, const CommandContext& context, ObjectHandle target,
    ObjectHandle area, uint32_t debug_subindex)
{
    if (!std::isfinite(action.amount) || action.amount == 0) { return std::nullopt; }
    if (action.kind == EditorWheelActionKind::sound_radius) {
        if (const auto sound = nwn1::sound_toolset_visual_state(target)) {
            const float radius = std::max(sound->distance_min, sound->distance_max * std::pow(1.1f, action.amount));
            if (std::isfinite(radius) && radius != sound->distance_max) {
                return backend.resize_sound_radius({.sound = target, .before = sound->distance_max, .after = radius}, context);
            }
        }
        return std::nullopt;
    }
    if (action.kind != EditorWheelActionKind::object_scale && action.kind != EditorWheelActionKind::object_rotate) { return std::nullopt; }
    const bool rotate = action.kind == EditorWheelActionKind::object_rotate;
    if (target.type == ObjectType::encounter) {
        const auto* geometry = kernel::objects().components().find_geometry(target);
        if (!rotate || !geometry || debug_subindex >= geometry->spawn_points.size()
            || geometry->spawn_points.size() > 1024) {
            return CommandResult{.status = CommandStatus::rejected,
                .message = "Select a current Encounter spawn point to rotate",
                .output_channel = CommandOutputChannel::warn};
        }
        std::vector<ObjectSpawnPoint> before{geometry->spawn_points.begin(), geometry->spawn_points.end()};
        auto after = before;
        const float orientation = before[debug_subindex].orientation + glm::radians(action.amount * 15.0f);
        // Keep finite angles bounded; the batch validator rejects nonfinite input.
        after[debug_subindex].orientation = std::isfinite(orientation)
            ? std::remainder(orientation, glm::radians(360.0f))
            : orientation;
        return backend.replace_encounter_spawn_points(
            {.area = area, .encounter = target, .before = std::move(before), .after = std::move(after)}, context);
    }
    const float value = rotate ? action.amount * 15.0f : std::pow(1.1f, action.amount);
    std::array<char, 64> buffer{};
    const auto formatted = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::general, std::numeric_limits<float>::max_digits10);
    if (formatted.ec != std::errc{}) { return std::nullopt; }
    const std::string argument{buffer.data(), formatted.ptr};
    return backend.execute_command(rotate ? "object.transform.rotate" : "object.transform.scale", {argument}, context);
}

} // namespace nw::toolset
