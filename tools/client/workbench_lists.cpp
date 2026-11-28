#include "workbench_lists.hpp"

#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <nlohmann/json.hpp>

namespace nw::toolset {
namespace {
void text_bounds(std::string_view text, size_t maximum)
{
    require_with_context(!text.empty() && text.size() <= maximum && text.find('\0') == text.npos,
        "Invalid list binding text length or NUL");
    try {
        (void)nlohmann::json(text).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}
}

bool validate_workbench_list_bindings(std::span<const WorkbenchListBinding> bindings, std::string& error)
{
    ERRARE("[client/list-binding] validate {} declarations", bindings.size());
    error.clear();
    try {
        require_with_context(bindings.size() <= 4, "List bindings exceed four existing collection sections");
        for (size_t i = 0; i < bindings.size(); ++i) {
            const auto& row = bindings[i];
            ERRARE("[client/list-binding] row {} section {} source {} list '{}' limit {}", i, int(row.surface),
                int(row.target.surface), std::string_view{row.target.list_id}, row.target.row_limit);
            require_with_context(row.surface == ObjectWorkbenchSurface::store_inventory || row.surface == ObjectWorkbenchSurface::spawns
                    || row.surface == ObjectWorkbenchSurface::sounds || row.surface == ObjectWorkbenchSurface::item_properties,
                "Unsupported workbench collection section");
            require_with_context(object_list_columns(row.target.surface) != 0, "Unknown collection source");
            require_with_context(row.target.row_limit && row.target.row_limit <= 65535, "Collection row limit must be 1..65535");
            text_bounds(row.target.list_id, 256);
            text_bounds(row.target.empty_text, object_list_text_limit);
            const bool edits = !row.remove_source.empty() || !row.single_source.empty() || !row.schema.empty()
                || !row.field.empty() || !row.index_parameter.empty() || !row.expected_parameter.empty() || !row.desired_parameter.empty()
                || !row.available_source.empty() || !row.options_source.empty() || !row.add_source.empty() || !row.set_source.empty();
            if (edits) {
                if (row.surface == ObjectWorkbenchSurface::sounds) {
                    text_bounds(row.schema, 256);
                    text_bounds(row.field, 256);
                    require_with_context(row.remove_source.empty() && row.single_source.empty() && row.index_parameter.empty()
                            && row.expected_parameter.empty() && row.desired_parameter.empty()
                            && row.available_source.empty() && row.options_source.empty() && row.add_source.empty() && row.set_source.empty(),
                        "Resource array bindings do not accept record candidate sources");
                } else if (row.surface == ObjectWorkbenchSurface::item_properties) {
                    require_with_context(row.single_source.empty(), "Item property bindings do not accept single_source");
                    for (const auto* value : {&row.remove_source, &row.schema, &row.field,
                             &row.index_parameter, &row.expected_parameter, &row.desired_parameter,
                             &row.available_source, &row.options_source, &row.add_source, &row.set_source}) {
                        text_bounds(*value, 256);
                    }
                    require_with_context(row.index_parameter != row.expected_parameter && row.index_parameter != row.desired_parameter
                            && row.expected_parameter != row.desired_parameter,
                        "List edit parameter names must be distinct");
                } else {
                    require_with_context(row.surface == ObjectWorkbenchSurface::spawns, "Unsupported collection edit binding");
                    require_with_context(row.available_source.empty() && row.options_source.empty()
                            && row.add_source.empty() && row.set_source.empty(),
                        "Spawn bindings do not accept item property sources");
                    for (const auto* value : {&row.remove_source, &row.single_source, &row.schema, &row.field,
                             &row.index_parameter, &row.expected_parameter, &row.desired_parameter}) {
                        text_bounds(*value, 256);
                    }
                    require_with_context(row.index_parameter != row.expected_parameter && row.index_parameter != row.desired_parameter
                            && row.expected_parameter != row.desired_parameter,
                        "List edit parameter names must be distinct");
                }
            }
            require_with_context(std::ranges::none_of(bindings.first(i), [&](const auto& previous) {
                return previous.surface == row.surface || previous.target.list_id == row.target.list_id;
            }),
                "Repeated collection section or list ID");
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_workbench_list_edits(std::span<const WorkbenchListBinding> bindings,
    const server::PropsetManifest& manifest, std::span<WorkbenchListEdits> output, std::string& error)
{
    ERRARE("[client/list-binding] select {} record targets", bindings.size());
    if (!validate_workbench_list_bindings(bindings, error)) { return false; }
    try {
        require_with_context(output.size() == bindings.size(), "List edit output count mismatch");
        std::array<WorkbenchListEdits, 4> staged{};
        for (size_t i = 0; i < bindings.size(); ++i) {
            const auto& binding = bindings[i];
            if (binding.schema.empty()) { continue; }
            auto& selected = staged[i];
            const auto schema = std::ranges::find(manifest.schemas, binding.schema, &server::PropsetSchema::name);
            require_with_context(schema != manifest.schemas.end(), "List edit schema is unavailable");
            const auto field = std::ranges::find(schema->fields, binding.field, &server::PropsetSchemaField::name);
            if (binding.surface == ObjectWorkbenchSurface::sounds) {
                require_with_context(field != schema->fields.end() && field->shape == smalls::PropsetFieldShape::dynamic_array
                        && field->primitive == smalls::PropsetPrimitive::resref,
                    "Resource list edit field requires a dynamic resource-reference array");
                selected.schema = uint32_t(schema - manifest.schemas.begin() + 1);
                selected.field = uint32_t(field - schema->fields.begin() + 1);
                continue;
            }
            require_with_context(field != schema->fields.end() && field->shape == smalls::PropsetFieldShape::record_array
                    && field->record && field->record <= manifest.record_schemas.size(),
                "List edit field requires a record collection");
            const auto& layout = manifest.record_schemas[field->record - 1];
            selected.schema = uint32_t(schema - manifest.schemas.begin() + 1);
            selected.field = uint32_t(field - schema->fields.begin() + 1);
            const auto resource = std::ranges::find_if(manifest.resource_preparations, [&](const auto& action) {
                return action.schema == selected.schema && action.field == selected.field;
            });
            if (resource != manifest.resource_preparations.end()) {
                selected.resource_action = uint32_t(resource - manifest.resource_preparations.begin() + 1);
            }
            const std::array sources{std::string_view{binding.remove_source},
                std::string_view{binding.surface == ObjectWorkbenchSurface::item_properties ? binding.set_source : binding.single_source}};
            const std::array parameters{std::string_view{binding.index_parameter}, std::string_view{binding.expected_parameter}, std::string_view{binding.desired_parameter}};
            for (size_t action = 0; action < sources.size(); ++action) {
                const auto source = std::ranges::find(manifest.views, sources[action], &server::PropsetInformationView::name);
                require_with_context(source != manifest.views.end() && (source->records.clients & uint8_t(smalls::PropsetClient::toolset)),
                    "List edit source is unavailable to the toolset");
                const auto& records = source->records;
                require_with_context(records.schema == layout.name && records.columns == layout.columns,
                    "List edit candidate layout differs from target");
                const size_t count = action ? 3 : 1;
                require_with_context(records.parameters.size() == count, "List edit parameter count mismatch");
                selected.sources[action] = uint32_t(source - manifest.views.begin() + 1);
                for (size_t parameter = 0; parameter < count; ++parameter) {
                    const auto found = std::ranges::find(records.parameters, parameters[parameter]);
                    require_with_context(found != records.parameters.end(), "List edit parameter is missing");
                    if (action) { selected.parameters[parameter] = uint32_t(found - records.parameters.begin()); }
                }
            }
            if (binding.surface == ObjectWorkbenchSurface::item_properties) {
                const auto add = std::ranges::find(manifest.views, binding.add_source, &server::PropsetInformationView::name);
                require_with_context(add != manifest.views.end() && (add->records.clients & uint8_t(smalls::PropsetClient::toolset))
                        && add->records.schema == layout.name && add->records.columns == layout.columns
                        && add->records.parameters.size() == 1,
                    "Item property add candidate source is unavailable or mismatched");
                selected.add_source = uint32_t(add - manifest.views.begin() + 1);
                const auto available = std::ranges::find(manifest.views, binding.available_source, &server::PropsetInformationView::name);
                require_with_context(available != manifest.views.end() && (available->records.clients & uint8_t(smalls::PropsetClient::toolset))
                        && available->records.parameters.empty() && available->records.columns.size() == 7,
                    "Item available property source is unavailable or mismatched");
                selected.available_source = uint32_t(available - manifest.views.begin() + 1);
                const auto options = std::ranges::find(manifest.views, binding.options_source, &server::PropsetInformationView::name);
                require_with_context(options != manifest.views.end() && (options->records.clients & uint8_t(smalls::PropsetClient::toolset))
                        && options->records.parameters.size() == 2 && options->records.columns.size() == 2,
                    "Item property options source is unavailable or mismatched");
                selected.options_source = uint32_t(options - manifest.views.begin() + 1);
                for (size_t p = 0; p < 2; ++p) {
                    const auto found = std::ranges::find(options->records.parameters, parameters[p]);
                    require_with_context(found != options->records.parameters.end(), "Item property options parameter is missing");
                    selected.option_parameters[p] = uint32_t(found - options->records.parameters.begin());
                }
            }
        }
        std::copy_n(staged.begin(), output.size(), output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_item_available_properties(const server::PropsetManifest& manifest,
    const server::InformationRecordsView& received,
    std::vector<ItemEditorAvailableProperty>& output, std::string& error)
{
    ERRARE("[client/list-binding] build item available properties results {}", received.results.size());
    error.clear();
    try {
        require_with_context(received.results.size() == 1, "Available item properties require one result");
        const auto& result = received.results[0];
        require_with_context(result.total <= 1024 && result.selection.view && result.selection.view <= manifest.views.size(),
            "Available item property rows or view index out of range");
        const auto& cols = manifest.views[result.selection.view - 1].records.columns;
        require_with_context(cols.size() == 7, "Available item properties require 7 columns");
        static constexpr std::array<std::string_view, 7> names{
            "prop_type", "subtype", "cost_table", "cost_value", "param_table", "param_value", "label"};
        std::array<size_t, 6> int_col{};
        size_t str_col = 0;
        size_t int_count = 0, str_count = 0;
        for (size_t c = 0; c < cols.size(); ++c) {
            const auto& col = cols[c];
            require_with_context(col.extent == 1 && !col.fixed_array, "Available item property column must be scalar");
            const auto pos = std::ranges::find(names, col.name);
            require_with_context(pos != names.end(), "Unexpected available item property column");
            const size_t idx = size_t(pos - names.begin());
            if (idx < 6) {
                require_with_context(col.type == smalls::DataValueType::integer, "Available item property integer column type mismatch");
                int_col[idx] = int_count++;
            } else {
                require_with_context(col.type == smalls::DataValueType::string, "Available item property label column type mismatch");
                str_col = str_count++;
            }
        }
        require_with_context(int_count == 6 && str_count == 1, "Available item property column counts mismatch");
        std::vector<ItemEditorAvailableProperty> staged;
        staged.reserve(result.total);
        uint32_t first = 0;
        for (const auto& page : result.pages) {
            const uint32_t count = std::min(smalls::record_snapshot_page_limit, result.total - first);
            require_with_context(page.reals.empty() && page.booleans.empty() && page.objects.empty()
                    && page.integers.size() == size_t(count) * 6 && page.strings.size() == count,
                "Available item properties page layout mismatch");
            for (uint32_t r = 0; r < count; ++r) {
                const auto& label = page.strings[str_col * count + r];
                if (!label.empty()) { text_bounds(label, object_list_text_limit); }
                const int32_t prop_type = page.integers[int_col[0] * count + r];
                require_with_context(prop_type >= 0 && prop_type <= 65535, "Available item property type out of range");
                staged.push_back(ItemEditorAvailableProperty{
                    .prop_type = prop_type,
                    .subtype = page.integers[int_col[1] * count + r],
                    .param_table = page.integers[int_col[4] * count + r],
                    .param_value = page.integers[int_col[5] * count + r],
                    .cost_table = page.integers[int_col[2] * count + r],
                    .cost_value = page.integers[int_col[3] * count + r],
                    .label = label,
                });
            }
            first += count;
        }
        require_with_context(first == result.total && staged.size() == result.total, "Available item properties page count mismatch");
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_item_property_options(const server::PropsetManifest& manifest,
    const server::InformationRecordsView& received,
    std::vector<ItemEditorPropertyOption>& output, std::string& error)
{
    ERRARE("[client/list-binding] build item property options results {}", received.results.size());
    error.clear();
    try {
        require_with_context(received.results.size() == 1, "Item property options require one result");
        const auto& result = received.results[0];
        require_with_context(result.total <= 1024 && result.selection.view && result.selection.view <= manifest.views.size(),
            "Item property option rows or view index out of range");
        const auto& cols = manifest.views[result.selection.view - 1].records.columns;
        require_with_context(cols.size() == 2
                && cols[0].name == "value" && cols[0].type == smalls::DataValueType::integer && cols[0].extent == 1 && !cols[0].fixed_array
                && cols[1].name == "label" && cols[1].type == smalls::DataValueType::string && cols[1].extent == 1 && !cols[1].fixed_array,
            "Item property options column metadata mismatch");
        std::vector<ItemEditorPropertyOption> staged;
        staged.reserve(result.total);
        uint32_t first = 0;
        for (const auto& page : result.pages) {
            const uint32_t count = std::min(smalls::record_snapshot_page_limit, result.total - first);
            require_with_context(page.reals.empty() && page.booleans.empty() && page.objects.empty()
                    && page.integers.size() == count && page.strings.size() == count,
                "Item property options page layout mismatch");
            for (uint32_t r = 0; r < count; ++r) {
                const auto& label = page.strings[r];
                if (!label.empty()) { text_bounds(label, object_list_text_limit); }
                const int32_t value = page.integers[r];
                require_with_context(value >= 0 && value <= 65535, "Item property option value out of range");
                staged.push_back(ItemEditorPropertyOption{.value = value, .label = label});
            }
            first += count;
        }
        require_with_context(first == result.total && staged.size() == result.total, "Item property options page count mismatch");
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool load_workbench_list_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchListBinding>& output, std::string& error)
{
    ERRARE("[client/list-binding] load installed module '{}'", module);
    error.clear();
    try {
        const auto result = runtime.execute_script(module, "__toolset_list_bindings_v1");
        require_with_context(result.ok(), result.error_message);
        require_with_context(result.value.storage == smalls::ValueStorage::heap && result.value.data.hptr.value,
            "List binding hook must return a typed array");
        smalls::Runtime::ScopedRoots roots{runtime, 5};
        roots.add(result.value);
        const auto* rows = runtime.get_array_typed(result.value.data.hptr);
        require_with_context(rows && rows->size() <= 4, "List bindings require at most four rows");
        const auto* shape = runtime.get_struct_def(rows->element_type());
        require_with_context(shape && (shape->field_count == 5 || shape->field_count == 12 || shape->field_count == 16),
            "List binding requires five, twelve, or sixteen fields");
        for (const auto name : {"surface", "source", "list_id", "empty_text", "row_limit"}) {
            const auto index = shape->field_index(name);
            const auto type = std::string_view{name} == "source" || std::string_view{name} == "row_limit"
                ? runtime.int_type()
                : runtime.string_type();
            require_with_context(index < shape->field_count && shape->fields[index].type_id == type, "List binding v1 field shape mismatch");
        }
        if (shape->field_count >= 12) {
            for (const auto name : {"remove_source", "single_source", "schema", "field", "index_parameter", "expected_parameter", "desired_parameter"}) {
                const auto index = shape->field_index(name);
                require_with_context(index < shape->field_count && shape->fields[index].type_id == runtime.string_type(), "List edit binding field shape mismatch");
            }
        }
        if (shape->field_count == 16) {
            for (const auto name : {"available_source", "options_source", "add_source", "set_source"}) {
                const auto index = shape->field_index(name);
                require_with_context(index < shape->field_count && shape->fields[index].type_id == runtime.string_type(), "Item property list binding field shape mismatch");
            }
        }
        std::vector<WorkbenchListBinding> staged;
        staged.reserve(rows->size());
        for (size_t i = 0; i < rows->size(); ++i) {
            ERRARE("[client/list-binding] declaration row {}", i);
            smalls::Value row;
            require_with_context(rows->get_value(i, row, runtime) && row.storage == smalls::ValueStorage::heap && row.data.hptr.value,
                "List binding row must be a record");
            roots.add(row);
            const auto field = [&](std::string_view name) { return runtime.read_struct_field(row.data.hptr, row.type_id, name); };
            const auto text = [&](std::string_view name, size_t maximum) {
                const auto value = field(name);
                require_with_context(value.type_id == runtime.string_type() && value.storage == smalls::ValueStorage::heap && value.data.hptr.value,
                    "List binding text must be a string");
                const auto view = runtime.get_string_view(value.data.hptr);
                text_bounds(view, maximum);
                return std::string{view};
            };
            const auto name = text("surface", 256);
            const auto surface = object_workbench_surface_from_name(name);
            require_with_context(surface.has_value(), "Unknown workbench section name");
            const auto source = field("source");
            const auto limit = field("row_limit");
            require_with_context(source.type_id == runtime.int_type() && source.data.ival >= 1 && source.data.ival <= 4,
                "Invalid list binding source tag");
            require_with_context(limit.type_id == runtime.int_type() && limit.data.ival > 0 && limit.data.ival <= 65535,
                "Invalid list binding row limit");
            staged.push_back({*surface, {static_cast<ObjectListSurface>(source.data.ival), text("list_id", 256), text("empty_text", object_list_text_limit), static_cast<uint32_t>(limit.data.ival)}});
            if (shape->field_count >= 12) {
                auto& binding = staged.back();
                const std::array names{"remove_source", "single_source", "schema", "field", "index_parameter", "expected_parameter", "desired_parameter"};
                const std::array destinations{&binding.remove_source, &binding.single_source, &binding.schema, &binding.field,
                    &binding.index_parameter, &binding.expected_parameter, &binding.desired_parameter};
                for (size_t index = 0; index < names.size(); ++index) {
                    const auto value = field(names[index]);
                    require_with_context(value.type_id == runtime.string_type() && value.storage == smalls::ValueStorage::heap,
                        "List edit binding must be a string");
                    const auto value_text = value.data.hptr.value ? runtime.get_string_view(value.data.hptr) : std::string_view{};
                    if (!value_text.empty()) { text_bounds(value_text, 256); }
                    *destinations[index] = value_text;
                }
            }
            if (shape->field_count == 16) {
                auto& binding = staged.back();
                const std::array names{"available_source", "options_source", "add_source", "set_source"};
                const std::array destinations{&binding.available_source, &binding.options_source, &binding.add_source, &binding.set_source};
                for (size_t index = 0; index < names.size(); ++index) {
                    const auto value = field(names[index]);
                    require_with_context(value.type_id == runtime.string_type() && value.storage == smalls::ValueStorage::heap,
                        "Item property list binding must be a string");
                    const auto value_text = value.data.hptr.value ? runtime.get_string_view(value.data.hptr) : std::string_view{};
                    if (!value_text.empty()) { text_bounds(value_text, 256); }
                    *destinations[index] = value_text;
                }
            }
        }
        if (!validate_workbench_list_bindings(staged, error)) { return false; }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
