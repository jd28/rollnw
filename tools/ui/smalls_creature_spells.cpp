#include "smalls_creature_spells.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
bool read_int_field(smalls::Runtime& runtime,
    const smalls::Value& row,
    std::string_view field,
    int32_t& output)
{
    if (row.storage != smalls::ValueStorage::heap || row.data.hptr.value == 0) {
        return false;
    }
    const auto value = runtime.read_struct_field(row.data.hptr, row.type_id, field);
    if (value.type_id != runtime.int_type()) {
        return false;
    }
    output = value.data.ival;
    return true;
}

bool read_bool_field(smalls::Runtime& runtime,
    const smalls::Value& row,
    std::string_view field,
    bool& output)
{
    if (row.storage != smalls::ValueStorage::heap || row.data.hptr.value == 0) {
        return false;
    }
    const auto value = runtime.read_struct_field(row.data.hptr, row.type_id, field);
    if (value.type_id != runtime.bool_type()) {
        return false;
    }
    output = value.data.bval;
    return true;
}

smalls::Value object_value(smalls::Runtime& runtime, ObjectHandle object)
{
    smalls::Value result = smalls::Value::make_object(object);
    result.type_id = runtime.object_subtype_for_tag(object.type);
    return result;
}

bool copy_choices(smalls::Runtime& runtime, const smalls::ExecutionResult& result,
    bool classes, std::vector<CreatureSpellChoiceData>& output)
{
    auto* array = result.ok() ? runtime.get_array_typed(result.value.data.hptr) : nullptr;
    if (!array || array->size() > 65536) { return false; }
    output.reserve(array->size());
    for (size_t i = 0; i < array->size(); ++i) {
        smalls::Value value;
        CreatureSpellChoiceData row;
        if (!array->get_value(i, value, runtime)
            || !read_int_field(runtime, value, classes ? "class_id" : "code", row.value)
            || !read_int_field(runtime, value, "name_strref", row.name_strref)
            || (classes && !read_bool_field(runtime, value, "memorizes", row.memorizes))) { return false; }
        output.push_back(row);
    }
    return true;
}
bool copy_rows(smalls::Runtime& runtime, const smalls::ExecutionResult& result,
    std::vector<CreatureSpellRowData>& output)
{
    auto* array = result.ok() ? runtime.get_array_typed(result.value.data.hptr) : nullptr;
    if (!array || array->size() > 65536) { return false; }
    output.reserve(array->size());
    for (size_t i = 0; i < array->size(); ++i) {
        smalls::Value value;
        CreatureSpellRowData row;
        if (!array->get_value(i, value, runtime)
            || !read_int_field(runtime, value, "spell", row.spell_id)
            || !read_int_field(runtime, value, "name_strref", row.name_strref)
            || !read_int_field(runtime, value, "level", row.level)
            || !read_int_field(runtime, value, "uses", row.uses)
            || !read_bool_field(runtime, value, "known", row.known)) { return false; }
        output.push_back(row);
    }
    return true;
}
} // namespace

void build_creature_spell_rows(smalls::Runtime& runtime, ObjectHandle active_object,
    int32_t selected_class, int32_t selected_metamagic, CreatureSpellViewSnapshot& output)
{
    output = {};
    output.object = active_object;
    if (active_object.type != ObjectType::creature || !kernel::objects().get_object_base(active_object)) {
        output.status = CreatureSpellViewStatus::invalid_object;
        output.diagnostic = "Active object is not a live Creature";
        return;
    }
    const auto object = object_value(runtime, active_object);
    std::vector<CreatureSpellChoiceData> classes, modifiers;
    if (!copy_choices(runtime, runtime.execute_script("nwn1.creature", "get_spell_class_editor_rows", {object}), true, classes)
        || !copy_choices(runtime, runtime.execute_script("nwn1.creature", "get_spell_metamagic_editor_rows", {object}), false, modifiers)) {
        output.status = CreatureSpellViewStatus::invalid_data;
        output.diagnostic = "Smalls spell editor choices are unavailable";
        return;
    }
    // Local selection changes historically fall back to the first offered value.
    if (std::ranges::find(classes, selected_class, &CreatureSpellChoiceData::value) == classes.end()) { selected_class = -1; }
    if (std::ranges::find(modifiers, selected_metamagic, &CreatureSpellChoiceData::value) == modifiers.end()) { selected_metamagic = -1; }
    std::string error;
    if (!build_creature_spell_choices(classes, modifiers, active_object, selected_class, selected_metamagic, false, output, error)) {
        output.status = CreatureSpellViewStatus::invalid_data;
        output.diagnostic = std::move(error);
        return;
    }
    if (output.classes.empty()) { return; }
    std::vector<CreatureSpellRowData> rows;
    if (!copy_rows(runtime, runtime.execute_script("nwn1.creature", "get_spell_editor_rows", {object, smalls::Value::make_int(output.selected_class), smalls::Value::make_int(output.selected_metamagic)}), rows)) {
        output.status = CreatureSpellViewStatus::invalid_data;
        output.diagnostic = "Smalls spell editor rows are unavailable";
        return;
    }
    if (!build_creature_spell_rows(rows, output, output, error)) {
        output.status = CreatureSpellViewStatus::invalid_data;
        output.diagnostic = std::move(error);
    }
}
} // namespace nw::toolset
