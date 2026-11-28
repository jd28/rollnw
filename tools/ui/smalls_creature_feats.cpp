#include "smalls_creature_feats.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>
#include <limits>

namespace nw::toolset {
namespace {
constexpr size_t max_feat_entries = 65536;

bool read_assigned_feats(smalls::Runtime& runtime,
    ObjectHandle object,
    std::vector<uint32_t>& assigned,
    std::string& diagnostic)
{
    const auto stats_type = runtime.type_id("nwn1.propsets.CreatureStats", false);
    const auto* definition = runtime.get_struct_def(stats_type);
    const uint32_t feats_field = definition ? definition->field_index("feats") : UINT32_MAX;
    if (!definition || feats_field == UINT32_MAX || !definition->fields[feats_field].is_object_component_array) {
        diagnostic = "CreatureStats.feats schema unavailable";
        return false;
    }

    const auto stats = runtime.find_propset_ref(stats_type, object);
    if (stats.type_id == smalls::invalid_type_id) {
        diagnostic = "CreatureStats propset is not instantiated";
        return false;
    }

    const auto& field = definition->fields[feats_field];
    const auto value = runtime.read_value_field_at_offset(stats, field.offset, field.type_id);
    const auto* array = runtime.resolve_array(value);
    if (!array) {
        diagnostic = "CreatureStats.feats storage unavailable";
        return false;
    }
    if (array->size() > max_feat_entries) {
        diagnostic = "CreatureStats.feats exceeds the snapshot count range";
        return false;
    }

    assigned.reserve(array->size());
    uint32_t previous = 0;
    for (size_t i = 0; i < array->size(); ++i) {
        smalls::Value entry;
        if (!array->get_value(i, entry, runtime) || entry.type_id != runtime.int_type() || entry.data.ival < 0) {
            diagnostic = "CreatureStats.feats contains an invalid entry";
            return false;
        }
        const auto feat_id = static_cast<uint32_t>(entry.data.ival);
        if (i > 0 && feat_id <= previous) {
            diagnostic = "CreatureStats.feats is not sorted and unique";
            return false;
        }
        assigned.push_back(feat_id);
        previous = feat_id;
    }
    return true;
}

bool read_int_field(smalls::Runtime& runtime,
    const smalls::Value& row,
    std::string_view field,
    int32_t& output)
{
    if (row.storage != smalls::ValueStorage::heap || row.data.hptr.value == 0) {
        return false;
    }
    const auto value = runtime.read_struct_field(
        row.data.hptr, row.type_id, field);
    if (value.type_id != runtime.int_type()) { return false; }
    output = value.data.ival;
    return true;
}

} // namespace

void build_creature_feat_rows(smalls::Runtime& runtime,
    ObjectHandle active_object,
    std::string_view query,
    CreatureFeatViewSnapshot& output)
{
    output = {};
    output.object = active_object;
    if (active_object.type != ObjectType::creature
        || !kernel::objects().get_object_base(active_object)) {
        output.status = CreatureFeatViewStatus::invalid_object;
        output.diagnostic = "Active object is not a live Creature";
        return;
    }

    std::vector<uint32_t> assigned;
    if (!read_assigned_feats(runtime, active_object, assigned, output.diagnostic)) {
        output.status = CreatureFeatViewStatus::invalid_data;
        return;
    }

    const auto editor_rows = runtime.execute_script(
        "nwn1.feats", "editor_rows", {});
    auto* entries = editor_rows.ok()
        ? runtime.get_array_typed(editor_rows.value.data.hptr)
        : nullptr;
    if (!entries || entries->size() > max_feat_entries) {
        output.status = CreatureFeatViewStatus::invalid_data;
        output.diagnostic = "Smalls feat editor rows are unavailable";
        return;
    }
    std::vector<CreatureFeatDefinition> definitions;
    definitions.reserve(entries->size());
    for (size_t index = 0; index < entries->size(); ++index) {
        smalls::Value row;
        CreatureFeatDefinition definition;
        if (!entries->get_value(index, row, runtime)
            || !read_int_field(runtime, row, "id", definition.id)
            || !read_int_field(runtime, row, "name_strref", definition.name_strref)) {
            output.status = CreatureFeatViewStatus::invalid_data;
            output.diagnostic = "Smalls feat editor rows contain invalid data";
            return;
        }
        definitions.push_back(definition);
    }
    std::string error;
    if (!build_creature_feat_rows(definitions, assigned, active_object, query, false, output, error)) {
        output.status = CreatureFeatViewStatus::invalid_data;
        output.diagnostic = std::move(error);
    }
}

} // namespace nw::toolset
