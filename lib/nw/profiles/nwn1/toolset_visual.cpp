#include "toolset_visual.hpp"

#include "scriptbridge.hpp"

#include "../../kernel/Kernel.hpp"
#include "../../kernel/TwoDACache.hpp"
#include "../../objects/ObjectManager.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace nwn1 {
namespace {

WaypointToolsetVisualState read_waypoint_toolset_visual_state(nw::ObjectHandle waypoint)
{
    WaypointToolsetVisualState result;
    const auto* object = nw::kernel::objects().get_object_base(waypoint);
    if (waypoint.type != nw::ObjectType::waypoint || !object || object->handle() != waypoint) {
        result.error = "Waypoint handle is not live";
        return result;
    }
    auto& runtime = nw::kernel::runtime();
    const auto propset_type = runtime.type_id("nwn1.propsets.WaypointState", false);
    const auto* definition = runtime.get_struct_def(propset_type);
    if (!definition) {
        result.error = "WaypointState propset type is unavailable";
        return result;
    }
    const uint32_t appearance_field = definition->field_index("appearance");
    if (appearance_field == UINT32_MAX) {
        result.error = "WaypointState has no appearance field";
        return result;
    }
    const auto propset = runtime.find_propset_ref(propset_type, waypoint);
    const auto appearance = runtime.read_struct_value_field(propset, definition, appearance_field);
    if (appearance.type_id != runtime.int_type() || appearance.data.ival < 0) {
        result.error = "WaypointState appearance is missing or negative";
        return result;
    }
    result.appearance = appearance.data.ival;
    const auto* table = nw::kernel::twodas().get("waypoint");
    const size_t row = static_cast<size_t>(result.appearance);
    if (!table || row >= table->rows()) {
        result.error = fmt::format("appearance {} is outside waypoint.2da", result.appearance);
        return result;
    }
    const auto model = table->get<nw::String>(row, "RESREF", false);
    if (!model || model->empty()) {
        result.error = fmt::format("appearance {} has no RESREF in waypoint.2da", result.appearance);
        return result;
    }
    result.model = nw::Resref{*model};
    if (result.model.empty()) {
        result.error = fmt::format("appearance {} has an invalid RESREF in waypoint.2da", result.appearance);
    }
    return result;
}

std::optional<SoundToolsetVisualState>
read_sound_toolset_visual_state(nw::ObjectHandle sound)
{
    if (sound.type != nw::ObjectType::sound
        || !nw::kernel::objects().valid(sound)) {
        return std::nullopt;
    }
    const nw::Vector<nw::smalls::Value> args{
        bridge::make_object_arg(sound)};
    const auto value = bridge::call_nwn1_module_value(
        "nwn1.toolset_visual", "sound_visual_state", args);
    if (!value || value->storage != nw::smalls::ValueStorage::heap
        || value->data.hptr.value == 0) {
        return std::nullopt;
    }

    auto& runtime = nw::kernel::runtime();
    const auto distance_min = runtime.read_struct_field(
        value->data.hptr, value->type_id, "distance_min");
    const auto distance_max = runtime.read_struct_field(
        value->data.hptr, value->type_id, "distance_max");
    const auto elevation = runtime.read_struct_field(
        value->data.hptr, value->type_id, "elevation");
    const auto positional = runtime.read_struct_field(
        value->data.hptr, value->type_id, "positional");
    const auto random_position = runtime.read_struct_field(
        value->data.hptr, value->type_id, "random_position");
    const auto valid = runtime.read_struct_field(
        value->data.hptr, value->type_id, "valid");
    if (distance_min.type_id != runtime.float_type()
        || distance_max.type_id != runtime.float_type()
        || elevation.type_id != runtime.float_type()
        || positional.type_id != runtime.bool_type()
        || random_position.type_id != runtime.bool_type()
        || valid.type_id != runtime.bool_type()
        || !valid.data.bval
        || !std::isfinite(distance_min.data.fval)
        || !std::isfinite(distance_max.data.fval)
        || !std::isfinite(elevation.data.fval)
        || distance_min.data.fval < 0.0f
        || distance_max.data.fval < distance_min.data.fval) {
        return std::nullopt;
    }
    return SoundToolsetVisualState{
        .distance_min = distance_min.data.fval,
        .distance_max = distance_max.data.fval,
        .elevation = elevation.data.fval,
        .positional = positional.data.bval,
        .random_position = random_position.data.bval,
    };
}

} // namespace

bool waypoint_toolset_visual_states(std::span<const nw::ObjectHandle> waypoints,
    std::span<WaypointToolsetVisualState> states)
{
    if (waypoints.size() != states.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < waypoints.size(); ++i) {
        states[i] = read_waypoint_toolset_visual_state(waypoints[i]);
        valid = states[i].valid() && valid;
    }
    return valid;
}

SoundToolsetVisualBatchStats sound_toolset_visual_states(
    std::span<const nw::ObjectHandle> sounds,
    std::span<SoundToolsetVisualState> states,
    std::span<uint8_t> valid)
{
    SoundToolsetVisualBatchStats stats{
        .input_count = sounds.size(),
    };
    std::fill(states.begin(), states.end(), SoundToolsetVisualState{});
    std::fill(valid.begin(), valid.end(), uint8_t{0});
    if (states.size() != sounds.size() || valid.size() != sounds.size()) {
        stats.rejected_count = sounds.size();
        return stats;
    }
    for (size_t index = 0; index < sounds.size(); ++index) {
        const auto state = read_sound_toolset_visual_state(sounds[index]);
        if (!state) {
            ++stats.rejected_count;
            continue;
        }
        states[index] = *state;
        valid[index] = 1;
        ++stats.output_count;
    }
    return stats;
}

std::optional<SoundToolsetVisualState>
sound_toolset_visual_state(nw::ObjectHandle sound)
{
    const std::array sounds{sound};
    std::array<SoundToolsetVisualState, 1> states{};
    std::array<uint8_t, 1> valid{};
    const auto stats = sound_toolset_visual_states(
        sounds, states, valid);
    return stats.output_count == 1 && valid[0]
        ? std::optional{states[0]}
        : std::nullopt;
}

bool replace_sound_toolset_radius(
    nw::ObjectHandle sound, float expected, float replacement)
{
    if (sound.type != nw::ObjectType::sound
        || !nw::kernel::objects().valid(sound)
        || !std::isfinite(expected)
        || !std::isfinite(replacement)
        || replacement < 0.0f) {
        return false;
    }
    const nw::Vector<nw::smalls::Value> args{
        bridge::make_object_arg(sound),
        nw::smalls::Value::make_float(expected),
        nw::smalls::Value::make_float(replacement),
    };
    return bridge::call_nwn1_module_bool(
        "nwn1.toolset_visual", "replace_sound_distance_max", args)
        .value_or(false);
}

} // namespace nwn1
