#include "creature_sheet_presentation.hpp"

#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

namespace nw::toolset {

bool publish_creature_sheet_inspections(smalls::Runtime& runtime,
    std::span<const ObjectInspection> input, std::string& error)
{
    ERRARE("[client/sheet] publish inspection count {}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= 1, "One displayed Creature Sheet accepts at most one inspection");
        if (!validate_object_inspections(input, error)) { return false; }
        if (input.empty()) {
            const auto result = runtime.execute_script("toolset.ui", "release_creature_sheet_model");
            require_with_context(result.ok(), result.error_message);
            require_with_context(result.value.type_id == runtime.bool_type() && result.value.data.bval,
                "Creature Sheet release failed");
            return true;
        }
        const auto& inspection = input.front();
        ERRARE("[client/sheet] owner {} surface {} rows {}", inspection.selection.object.to_ull(),
            int(inspection.selection.surface), inspection.rows.size());
        require_with_context(inspection.selection.surface == ObjectInspectionSurface::creature_sheet,
            "Creature Sheet requires a sheet inspection");
        auto* script = runtime.load_module("toolset.ui");
        require_with_context(script && runtime.get_or_compile_module(script), "Installed Creature Sheet UI module is unavailable");
        const auto row_type = runtime.type_id("core.inspection.Row", false);
        const auto array_type = runtime.type_id("array!(core.inspection.Row)", false);
        require_with_context(row_type != smalls::invalid_type_id && array_type != smalls::invalid_type_id,
            "Installed Creature Sheet row types are unavailable");
        smalls::Runtime::ScopedRoots roots{runtime, 1};
        const auto rows = runtime.create_array_typed(row_type, inspection.rows.size());
        require_with_context(rows.value != 0, "Cannot allocate Creature Sheet row batch");
        const auto argument = smalls::Value::make_heap(rows, array_type);
        roots.add(argument);
        for (uint32_t i = 0; i < inspection.rows.size(); ++i) {
            ERRARE("[client/sheet] row {}", i);
            smalls::Runtime::ScopedRoots row_roots{runtime, 1};
            const auto row = runtime.alloc_struct(row_type);
            require_with_context(row.value != 0, "Cannot allocate Creature Sheet row");
            const auto value = smalls::Value::make_heap(row, row_type);
            row_roots.add(value);
            const auto& source = inspection.rows[i];
            require_with_context(runtime.write_struct_field(row, row_type, "group", smalls::Value::make_string(runtime.alloc_string(source.group)))
                    && runtime.write_struct_field(row, row_type, "label", smalls::Value::make_string(runtime.alloc_string(source.label)))
                    && runtime.write_struct_field(row, row_type, "value", smalls::Value::make_string(runtime.alloc_string(source.value))),
                "Cannot marshal Creature Sheet row");
            runtime.get_array_typed(rows)->append_value(value, runtime);
        }
        const auto result = runtime.execute_script(script, "publish_creature_sheet_rows", {argument});
        require_with_context(result.ok(), result.error_message);
        require_with_context(result.value.type_id == runtime.bool_type() && result.value.data.bval,
            "Creature Sheet publication rejected the row batch");
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
