#include "workbench_text.hpp"

#include "object_edits.hpp"
#include "workbench_choices.hpp"

#include <nw/objects/ObjectAreaModuleEdits.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace nw::toolset {
namespace {
using namespace server;
using smalls::DataValueType;
constexpr std::array<std::string_view, 2> roles{"details", "values"};

void identifier(std::string_view name)
{
    require_with_context(!name.empty() && name.size() <= 256 && name.find('\0') == name.npos,
        "Text binding requires 1..256 UTF-8 bytes without NUL");
    try {
        (void)nlohmann::json(name).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}
void names(std::span<const std::string> input)
{
    for (size_t i = 0; i < input.size(); ++i) {
        identifier(input[i]);
        require_with_context(std::find(input.begin(), input.begin() + i, input[i]) == input.begin() + i,
            "Repeated text binding name");
    }
}
void validate(std::span<const WorkbenchTextBinding> input)
{
    require_with_context(input.empty() || input.size() == roles.size(), "Text requires zero or two installed roles");
    std::array<bool, 2> seen{};
    for (const auto& binding : input) {
        const auto role = size_t(binding.role);
        ERRARE("[client/text-binding] role {} source '{}' columns {} parameters {}", role,
            std::string_view{binding.source}, binding.columns.size(), binding.parameters.size());
        require_with_context(role < roles.size() && !seen[role], "Invalid or repeated text role");
        seen[role] = true;
        require_with_context((binding.columns.size() == 4 || (role == 0 && (binding.columns.size() == 5 || binding.columns.size() == 8 || binding.columns.size() == 10 || binding.columns.size() == 11 || binding.columns.size() == 12 || binding.columns.size() == 15 || binding.columns.size() == 16))) && binding.parameters.size() == role + 1,
            "Text role requires four columns, optional Details assignment, and its declared parameters");
        identifier(binding.source);
        names(binding.columns);
        names(binding.parameters);
    }
}
struct Source {
    uint32_t view = 0;
    uint32_t assignment = UINT32_MAX;
    uint32_t scalar_real = UINT32_MAX;
    std::array<uint32_t, 3> choice{UINT32_MAX, UINT32_MAX, UINT32_MAX};
    std::array<uint32_t, 7> scalar{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    std::array<uint32_t, 4> columns{};
    std::array<uint32_t, 2> parameters{};
};
// Offsets count rows in primitive buffers, including unrelated fixed arrays.
uint32_t column(std::span<const smalls::RecordColumn> columns, std::string_view name, DataValueType type)
{
    uint32_t offset = 0;
    for (const auto& value : columns) {
        if (value.name == name) {
            ERRARE("[client/text-binding] column '{}' expected {} received {} fixed {}", name, int(type), int(value.type), value.fixed_array);
            require_with_context(value.type == type && !value.fixed_array, "Text role requires compatible scalar columns");
            return offset;
        }
        if (value.type == type || (type == DataValueType::string && value.type == DataValueType::resref)) { offset += value.extent; }
    }
    throw std::runtime_error(error_with_context("Text column is missing: " + std::string{name}));
}
std::array<Source, 2> sources(std::span<const WorkbenchTextBinding> bindings, const PropsetManifest& manifest)
{
    validate(bindings);
    require_with_context(bindings.size() == roles.size(), "Text requires both installed roles");
    std::string error;
    if (!validate_propset_manifests({&manifest, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
    std::array<Source, 2> result;
    for (const auto& binding : bindings) {
        const auto role = size_t(binding.role);
        ERRARE("[client/text-binding] resolve role {} source '{}'", role, std::string_view{binding.source});
        const auto found = std::ranges::find(manifest.views, binding.source, &PropsetInformationView::name);
        require_with_context(found != manifest.views.end() && (found->records.clients & uint8_t(smalls::PropsetClient::toolset)),
            "Text source is unavailable to the toolset");
        auto& output = result[role];
        output.view = uint32_t(found - manifest.views.begin() + 1);
        require_with_context(found->records.parameters.size() == binding.parameters.size(), "Text source parameter count differs from binding");
        for (size_t i = 0; i < binding.parameters.size(); ++i) {
            const auto parameter = std::ranges::find(found->records.parameters, binding.parameters[i]);
            require_with_context(parameter != found->records.parameters.end(), "Text source parameter is missing");
            output.parameters[i] = uint32_t(parameter - found->records.parameters.begin());
        }
        for (size_t i = 0; i < output.columns.size(); ++i) {
            const auto type = i < 3 ? DataValueType::string : role == 0 ? DataValueType::integer
                                                                        : DataValueType::boolean;
            output.columns[i] = column(found->records.columns, binding.columns[i], type);
        }
        if (binding.columns.size() >= 5) { output.assignment = column(found->records.columns, binding.columns[4], DataValueType::string); }
        if (binding.columns.size() >= 8) {
            for (size_t i = 0; i < std::min(size_t{7}, binding.columns.size() - 5); ++i) {
                output.scalar[i] = column(found->records.columns, binding.columns[5 + i], i >= 2 ? DataValueType::integer : DataValueType::string);
            }
        }
        if (binding.columns.size() >= 15) {
            for (size_t i = 0; i < output.choice.size(); ++i) {
                output.choice[i] = column(found->records.columns, binding.columns[12 + i], i == 0 ? DataValueType::string : DataValueType::integer);
            }
        }
        if (binding.columns.size() == 16) {
            output.scalar_real = column(found->records.columns, binding.columns[15], DataValueType::floating);
        }
    }
    return result;
}
void language(LanguageID value)
{
    require_with_context(!Language::to_string(value).empty(), "Unsupported text language");
}
WorkbenchTextSelection selection(const InformationRecordSelection& row, const Source& source)
{
    require_with_context(row.view == source.view && row.client == uint8_t(smalls::PropsetClient::toolset)
            && row.arguments.size() == 2,
        "Text selection differs from the installed role");
    const auto field = row.arguments[source.parameters[0]];
    const auto translation = row.arguments[source.parameters[1]];
    ERRARE("[client/text-values] field {} translation {}", field, translation);
    require_with_context(field > 0 && translation >= 0, "Text selection requires a positive field and valid translation ID");
    const auto [locale, feminine] = Language::to_base_id(uint32_t(translation));
    language(locale);
    return {row.owner, field, locale, feminine};
}
} // namespace

bool load_workbench_text_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchTextBinding>& output, std::string& error)
{
    ERRARE("[client/text-binding] load installed module '{}'", module);
    try {
        const auto result = runtime.execute_script(module, "__toolset_text_bindings_v1");
        require_with_context(result.ok(), result.error_message);
        require_with_context(result.value.storage == smalls::ValueStorage::heap && result.value.data.hptr.value, "Text binding hook must return an array");
        smalls::Runtime::ScopedRoots roots{runtime, 3};
        roots.add(result.value);
        const auto* rows = runtime.get_array_typed(result.value.data.hptr);
        require_with_context(rows && (rows->size() == 0 || rows->size() == 2), "Text bindings require zero or two roles");
        const auto* shape = runtime.get_struct_def(rows->element_type());
        require_with_context(shape && shape->field_count == 4, "Text binding v1 requires four fields");
        for (const auto name : {"role", "source", "columns", "parameters"}) {
            const auto index = shape->field_index(name);
            const auto type = std::string_view{name} == "role" || std::string_view{name} == "source"
                ? runtime.string_type()
                : runtime.type_id("array!(string)", false);
            require_with_context(index < shape->field_count && shape->fields[index].type_id == type, "Text binding v1 field shape mismatch");
        }
        const auto text = [&](const smalls::Value& value) {
            require_with_context(value.type_id == runtime.string_type() && value.storage == smalls::ValueStorage::heap && value.data.hptr.value, "Text binding name must be a string");
            const auto name = runtime.get_string_view(value.data.hptr);
            identifier(name);
            return std::string{name};
        };
        std::vector<WorkbenchTextBinding> staged;
        for (size_t i = 0; i < rows->size(); ++i) {
            smalls::Value row;
            require_with_context(rows->get_value(i, row, runtime) && row.storage == smalls::ValueStorage::heap && row.data.hptr.value, "Text binding row is unavailable");
            roots.add(row);
            const auto field = [&](std::string_view name) { return runtime.read_struct_field(row.data.hptr, row.type_id, name); };
            const auto role = text(field("role"));
            const auto found = std::ranges::find(roles, role);
            require_with_context(found != roles.end(), "Unknown Text binding role");
            WorkbenchTextBinding binding{WorkbenchTextRole(found - roles.begin()), text(field("source"))};
            for (const auto name : {"columns", "parameters"}) {
                const auto value = field(name);
                require_with_context(value.storage == smalls::ValueStorage::heap && value.data.hptr.value, "Text binding names must be arrays");
                const auto* list = runtime.get_array_typed(value.data.hptr);
                const size_t limit = std::string_view{name} == "parameters" ? 2 : binding.role == WorkbenchTextRole::details ? 16
                                                                                                                             : 4;
                require_with_context(list && list->size() <= limit && list->element_type() == runtime.string_type(), "Invalid Text binding name array");
                auto& names = std::string_view{name} == "columns" ? binding.columns : binding.parameters;
                for (size_t j = 0; j < list->size(); ++j) {
                    smalls::Value item;
                    require_with_context(list->get_value(j, item, runtime), "Text binding name is unavailable");
                    names.push_back(text(item));
                }
            }
            staged.push_back(std::move(binding));
        }
        validate(staged);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_workbench_text_details(std::span<const WorkbenchTextBinding> bindings,
    const PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    LanguageID locale, std::span<InformationRecordSelection> output, std::string& error)
{
    ERRARE("[client/text-details] select world {} generation {} owners {} language {}", manifest.world, manifest.generation, owners.size(), uint32_t(locale));
    error.clear();
    try {
        require_with_context(!owners.empty() && owners.size() <= smalls::record_snapshot_batch_limit && output.size() == owners.size(),
            "Text Details requires 1..16 owners and matching output capacity");
        language(locale);
        const auto source = sources(bindings, manifest)[0];
        std::vector<InformationRecordSelection> staged;
        staged.reserve(owners.size());
        for (auto owner : owners) {
            staged.push_back({owner, source.view, uint8_t(smalls::PropsetClient::toolset), {int32_t(locale)}});
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_workbench_text_values(std::span<const WorkbenchTextBinding> bindings,
    const PropsetManifest& manifest, std::span<const WorkbenchTextSelection> input,
    std::span<InformationRecordSelection> output, std::string& error)
{
    ERRARE("[client/text-values] select world {} generation {} count {}", manifest.world, manifest.generation, input.size());
    error.clear();
    try {
        require_with_context(!input.empty() && input.size() <= smalls::record_snapshot_batch_limit && output.size() == input.size(),
            "Text values require 1..16 selections and matching output capacity");
        const auto source = sources(bindings, manifest)[1];
        std::vector<InformationRecordSelection> staged;
        staged.reserve(input.size());
        for (const auto& row : input) {
            ERRARE("[client/text-values] owner {} field {} language {} feminine {}", row.owner.to_ull(), row.field, uint32_t(row.language), row.feminine);
            language(row.language);
            require_with_context(row.field > 0, "Authored field keys must be positive");
            auto& next = staged.emplace_back(InformationRecordSelection{row.owner, source.view, uint8_t(smalls::PropsetClient::toolset), {0, 0}});
            next.arguments[source.parameters[0]] = row.field;
            next.arguments[source.parameters[1]] = int32_t(Language::to_runtime_id(row.language, row.feminine));
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_text_details(std::span<const WorkbenchTextBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, std::span<ObjectDetailsSnapshot> output, std::string& error)
{
    ERRARE("[client/text-details] receive world {} sequence {} generation {} results {}", input.context.world, input.context.sequence, input.generation, input.results.size());
    error.clear();
    try {
        const auto source = sources(bindings, manifest)[0];
        require_with_context(output.size() == request.records.size(), "Text Details output capacity mismatch");
        if (!validate_information_records(manifest, request, input, error)) { return false; }
        struct CommentRow {
            bool present = false;
            std::string_view label;
            std::string_view value;
            std::string_view assignment;
        };
        struct ScalarMeta {
            uint32_t schema = 0;
            uint32_t field = 0;
            int32_t value = 0;
            int32_t minimum = 0;
            int32_t maximum = 0;
            int32_t element = -1;
            int32_t editor = 0;
            float real = 0.0f;
            bool dynamic_array = false;
        };
        std::vector<ObjectInspection> inspections;
        std::vector<CommentRow> comments;
        std::vector<std::vector<int32_t>> keys;
        std::vector<std::vector<std::string_view>> assignment_names;
        std::vector<std::vector<ScalarMeta>> scalar_fields;
        std::vector<std::vector<std::array<int64_t, 3>>> choice_fields;
        inspections.reserve(input.results.size());
        comments.reserve(input.results.size());
        keys.reserve(input.results.size());
        assignment_names.reserve(input.results.size());
        for (const auto& result : input.results) {
            ERRARE("[client/text-details] owner {} view {} rows {}", result.selection.owner.to_ull(), result.selection.view, result.total);
            require_with_context(result.selection.view == source.view && result.selection.client == uint8_t(smalls::PropsetClient::toolset)
                    && result.selection.arguments.size() == 1,
                "Details selection differs from its installed role");
            const auto locale = static_cast<LanguageID>(result.selection.arguments[0]);
            language(locale);
            require_with_context(result.total <= object_inspection_rows_limit, "Text Details exceeds row limit");
            auto& rows = inspections.emplace_back(ObjectInspection{{result.selection.owner, ObjectInspectionSurface::details, locale}, {}}).rows;
            auto& comment = comments.emplace_back();
            auto& fields = keys.emplace_back();
            auto& assignments = assignment_names.emplace_back();
            auto& scalars = scalar_fields.emplace_back();
            auto& choices = choice_fields.emplace_back();
            rows.reserve(result.total);
            fields.reserve(result.total);
            assignments.reserve(result.total);
            uint32_t first = 0;
            for (const auto& page : result.pages) {
                const auto count = std::min(smalls::record_snapshot_page_limit, result.total - first);
                for (uint32_t i = 0; i < count; ++i) {
                    const auto key = page.integers[source.columns[3] * count + i];
                    ERRARE("[client/text-details] row {} field {}", first + i, key);
                    require_with_context(key >= 0 && (!key || std::ranges::find(fields, key) == fields.end()),
                        "Details field keys must be zero or unique positive values");
                    const std::string_view assignment = source.assignment == UINT32_MAX ? std::string_view{}
                                                                                        : page.strings[source.assignment * count + i];
                    if (!assignment.empty()) {
                        identifier(assignment);
                    }
                    ScalarMeta scalar{};
                    bool multiline_string = false;
                    if (source.scalar[0] != UINT32_MAX) {
                        const auto& schema_name = page.strings[source.scalar[0] * count + i];
                        const auto& field_name = page.strings[source.scalar[1] * count + i];
                        const auto value = page.integers[source.scalar[2] * count + i];
                        const auto minimum = source.scalar[3] == UINT32_MAX ? 0 : page.integers[source.scalar[3] * count + i];
                        const auto maximum = source.scalar[4] == UINT32_MAX ? 1 : page.integers[source.scalar[4] * count + i];
                        const auto element = source.scalar[5] == UINT32_MAX ? -1 : page.integers[source.scalar[5] * count + i];
                        const auto editor = source.scalar[6] == UINT32_MAX
                            ? static_cast<int64_t>(minimum == 0 && maximum == 1 ? ObjectDetailsEditorKind::boolean : ObjectDetailsEditorKind::integer)
                            : page.integers[source.scalar[6] * count + i];
                        const float real_val = source.scalar_real == UINT32_MAX ? 0.0f : page.reals[source.scalar_real * count + i];
                        if (!schema_name.empty() || !field_name.empty()) {
                            ERRARE("[client/text-details] scalar {}.{} element {} editor {}", std::string_view{schema_name}, std::string_view{field_name}, element, editor);
                            const bool is_float_editor = editor == int64_t(ObjectDetailsEditorKind::floating);
                            require_with_context(editor == int64_t(ObjectDetailsEditorKind::integer)
                                    || (editor == int64_t(ObjectDetailsEditorKind::door_state) && minimum == 0 && maximum == 2)
                                    || (editor == int64_t(ObjectDetailsEditorKind::boolean) && minimum == 0 && maximum == 1)
                                    || (editor == int64_t(ObjectDetailsEditorKind::sound_volume) && minimum == 0 && maximum == 127)
                                    || (is_float_editor && source.scalar_real != UINT32_MAX && std::isfinite(real_val)),
                                "Scalar control has an unsupported editor or incompatible bounds");
                            require_with_context(!key && assignment.empty()
                                    && (is_float_editor || (minimum <= maximum && value >= minimum && value <= maximum)),
                                "Invalid scalar control metadata");
                            const auto schema = std::ranges::find(manifest.schemas, schema_name, &PropsetSchema::name);
                            require_with_context(schema != manifest.schemas.end(), "Scalar schema is not in the manifest");
                            const auto field = std::ranges::find(schema->fields, field_name, &PropsetSchemaField::name);
                            const bool valid_primitive = is_float_editor
                                ? field != schema->fields.end() && field->primitive == smalls::PropsetPrimitive::real
                                : field != schema->fields.end()
                                    && (field->primitive == smalls::PropsetPrimitive::integer
                                        || (field->primitive == smalls::PropsetPrimitive::boolean
                                            && editor == int64_t(ObjectDetailsEditorKind::boolean) && minimum == 0 && maximum == 1));
                            const bool valid_dynamic_array = !is_float_editor
                                && editor == int64_t(ObjectDetailsEditorKind::integer)
                                && field != schema->fields.end()
                                && field->shape == smalls::PropsetFieldShape::dynamic_array
                                && element >= 0 && static_cast<uint32_t>(element) < field->total_limit;
                            require_with_context(valid_primitive
                                    && ((field->shape == smalls::PropsetFieldShape::scalar && field->extent == 1 && element == -1)
                                        || (field->shape == smalls::PropsetFieldShape::fixed_array && element >= 0 && static_cast<uint32_t>(element) < field->extent)
                                        || valid_dynamic_array),
                                "Control requires a compatible scalar, fixed-array, or dynamic-array element");
                            scalar = {
                                uint32_t(schema - manifest.schemas.begin() + 1),
                                uint32_t(field - schema->fields.begin() + 1),
                                static_cast<int32_t>(value),
                                static_cast<int32_t>(minimum),
                                static_cast<int32_t>(maximum),
                                static_cast<int32_t>(element),
                                static_cast<int32_t>(editor),
                                is_float_editor ? real_val : 0.0f,
                                valid_dynamic_array,
                            };
                        } else {
                            multiline_string = source.scalar[6] != UINT32_MAX
                                && editor == int64_t(ObjectDetailsEditorKind::multiline_string)
                                && !key;
                            require_with_context((source.scalar[6] == UINT32_MAX || editor == 0 || multiline_string) && element == -1 && value == 0 && (source.scalar[3] == UINT32_MAX || (minimum == 0 && maximum == 0)), "Unbound scalar field has values");
                        }
                    }
                    std::array<int64_t, 3> choice{};
                    if (source.choice[0] != UINT32_MAX) {
                        const auto& name = page.strings[source.choice[0] * count + i];
                        const auto property = page.integers[source.choice[1] * count + i];
                        const auto current = page.integers[source.choice[2] * count + i];
                        if (name.empty()) {
                            require_with_context(property == 0 && current == 0, "Unbound choice has values");
                        } else {
                            ERRARE("[client/text-details] choice provider='{}' property={}", std::string_view{name}, property);
                            require_with_context(!key && assignment.empty() && !scalar.schema && property > 0 && current >= 0,
                                "Choice binding conflicts with another editor or has invalid values");
                            const auto found = std::ranges::find(manifest.views, name, &PropsetInformationView::name);
                            require_with_context(found != manifest.views.end(), "Choice provider is absent from the manifest");
                            const WorkbenchChoiceSelection selection{result.selection.owner, uint32_t(found - manifest.views.begin() + 1), property};
                            InformationRecordSelection checked;
                            if (!select_workbench_choices(manifest, {&selection, 1}, {&checked, 1}, error)) { return false; }
                            choice = {selection.source, property, current};
                        }
                    }
                    if (multiline_string) {
                        require_with_context(!comment.present, "Details contains multiple multiline comment fields");
                        comment = {true, page.strings[source.columns[1] * count + i], page.strings[source.columns[2] * count + i], assignment};
                        continue;
                    }
                    fields.push_back(key);
                    assignments.push_back(assignment);
                    choices.push_back(choice);
                    scalars.push_back(scalar);
                    rows.push_back({page.strings[source.columns[0] * count + i], page.strings[source.columns[1] * count + i], page.strings[source.columns[2] * count + i]});
                }
                first += count;
            }
        }
        std::vector<ObjectDetailsSnapshot> staged(input.results.size());
        if (!build_inspection_details(inspections, staged, error)) { return false; }
        const auto append_slice = [](std::string& buffer, std::string_view text) -> PropertyTextSlice {
            require_with_context(buffer.size() <= UINT32_MAX - text.size(), "Details text exceeds offset range");
            const PropertyTextSlice slice{uint32_t(buffer.size()), uint32_t(text.size())};
            buffer.append(text);
            return slice;
        };
        for (size_t i = 0; i < staged.size(); ++i) {
            if (comments[i].present) {
                staged[i].comment = {
                    .present = true,
                    .editable = !comments[i].assignment.empty(),
                    .label = append_slice(staged[i].text, comments[i].label),
                    .value = append_slice(staged[i].text, comments[i].value),
                    .authored_assignment = append_slice(staged[i].text, comments[i].assignment),
                };
            }
            size_t value = 0;
            for (auto& row : staged[i].rows) {
                if (row.kind == ObjectDetailsRowKind::section) { continue; }
                row.authored_field = keys[i][value];
                const auto scalar = scalar_fields[i][value];
                const auto choice = choice_fields[i][value];
                const auto assignment = assignment_names[i][value++];
                if (scalar.schema) {
                    row.authored_schema = scalar.schema;
                    row.authored_member = scalar.field;
                    row.editor = static_cast<ObjectDetailsEditorKind>(scalar.editor);
                    row.edit_min = scalar.minimum;
                    row.edit_max = scalar.maximum;
                    row.edit_value = scalar.value;
                    row.element_index = scalar.element;
                    row.edit_real = scalar.real;
                    row.authored_dynamic_array = scalar.dynamic_array;
                    if (staged[i].object.type == ObjectType::area && row.editor == ObjectDetailsEditorKind::integer
                        && row.element_index == -1 && row.edit_min == 0 && (row.edit_max == 0xFFFFFF || row.edit_max == 100)) {
                        const auto& schema = manifest.schemas[scalar.schema - 1];
                        smalls::PropsetFieldRequest native;
                        if (smalls::resolve_native_propset_field(schema.name, schema.fields[scalar.field - 1].name, native)
                            && native.native_storage == smalls::PropsetNativeStorage::area_fields) {
                            // Preview identity only. Writes still use the received schema and member IDs.
                            if (row.edit_max == 0xFFFFFF && object_area_color_member(native.field)) {
                                row.editor = ObjectDetailsEditorKind::area_color;
                                row.field_index = native.field;
                            } else if (row.edit_max == 100 && (native.field == uint32_t(ObjectAreaField::chance_rain) || native.field == uint32_t(ObjectAreaField::chance_snow))) {
                                row.field_index = native.field;
                            }
                        }
                    }
                }
                if (!assignment.empty()) {
                    require_with_context(staged[i].text.size() <= UINT32_MAX - assignment.size(), "Details assignment text exceeds offset range");
                    row.authored_assignment = {uint32_t(staged[i].text.size()), uint32_t(assignment.size())};
                    staged[i].text.append(assignment);
                }
                if (choice[0]) {
                    row.authored_choice_source = static_cast<uint32_t>(choice[0]);
                    row.authored_choice_property = static_cast<int32_t>(choice[1]);
                    row.edit_value = static_cast<int32_t>(choice[2]);
                    row.editor = ObjectDetailsEditorKind::integer_choice;
                }
                if (row.authored_field) {
                    row.editor = ObjectDetailsEditorKind::locstring;
                } else if (!assignment.empty()) {
                    row.editor = ObjectDetailsEditorKind::plain_string;
                }
            }
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_text_values(std::span<const WorkbenchTextBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, std::span<WorkbenchTextValue> output, std::string& error)
{
    ERRARE("[client/text-values] receive world {} sequence {} generation {} results {}", input.context.world, input.context.sequence, input.generation, input.results.size());
    error.clear();
    try {
        const auto source = sources(bindings, manifest)[1];
        require_with_context(output.size() == request.records.size(), "Text value output capacity mismatch");
        if (!validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<WorkbenchTextValue> staged;
        staged.reserve(input.results.size());
        for (const auto& row : input.results) {
            ERRARE("[client/text-values] owner {} view {} rows {}", row.selection.owner.to_ull(), row.selection.view, row.total);
            const auto selected = selection(row.selection, source);
            require_with_context(row.total == 1 && row.pages.size() == 1, "Selected text requires exactly one record");
            const auto& page = row.pages.front();
            const auto& reference = page.strings[source.columns[0]];
            ERRARE("[client/text-values] reference prefix '{}' bytes {}", std::string_view{reference}.substr(0, 32), reference.size());
            WorkbenchTextValue next{.selection = selected, .text = page.strings[source.columns[1]], .resolved = page.strings[source.columns[2]], .present = page.booleans[source.columns[3]] != 0};
            require_with_context(next.present || next.text.empty(), "Absent authored translation contains text");
            if (!reference.empty()) {
                const auto parsed = parse_locstring_strref(reference);
                require_with_context(parsed && std::to_string(*parsed) == reference, "Text reference is not canonical uint32 decimal");
                next.reference = parsed;
            }
            require_with_context(next.reference || next.resolved.empty(), "Unset text reference has a resolved value");
            staged.push_back(std::move(next));
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
