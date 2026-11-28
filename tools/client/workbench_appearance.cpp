#include "workbench_appearance.hpp"

#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <nlohmann/json.hpp>

namespace nw::toolset {
namespace {
using namespace server;
using smalls::DataValueType;
constexpr std::array<std::string_view, 17> roles{"fields", "colors", "parts", "item_parts", "item_colors", "candidate", "options", "color_candidate", "accessory_candidate", "wing_options", "tail_options", "body_candidate", "body_options", "item_model_options", "item_model_candidate", "item_reset_candidate", "item_color_candidate"};
constexpr std::array<size_t, 17> widths{6, 4, 3, 7, 7, 9, 5, 9, 9, 5, 5, 9, 3, 4, 9, 9, 9};
constexpr std::array field_types{DataValueType::string, DataValueType::integer,
    DataValueType::string, DataValueType::string, DataValueType::string, DataValueType::boolean};
constexpr std::array color_types{DataValueType::integer, DataValueType::string, DataValueType::integer, DataValueType::integer};
constexpr std::array part_types{DataValueType::integer, DataValueType::string, DataValueType::integer};

constexpr std::array item_part_types{DataValueType::integer, DataValueType::string, DataValueType::integer,
    DataValueType::string, DataValueType::boolean, DataValueType::boolean, DataValueType::integer};
constexpr std::array item_color_types{DataValueType::integer, DataValueType::integer, DataValueType::string,
    DataValueType::integer, DataValueType::integer, DataValueType::integer, DataValueType::boolean};
constexpr std::array candidate_types{DataValueType::integer, DataValueType::integer, DataValueType::integer,
    DataValueType::string, DataValueType::string, DataValueType::string, DataValueType::integer, DataValueType::integer, DataValueType::integer};
constexpr std::array option_types{DataValueType::integer, DataValueType::integer, DataValueType::string, DataValueType::string, DataValueType::string};
constexpr std::array body_option_types{DataValueType::integer, DataValueType::string, DataValueType::string};
constexpr std::array item_model_option_types{DataValueType::integer, DataValueType::integer, DataValueType::string, DataValueType::string};
const std::array<std::span<const DataValueType>, 17> types{field_types, color_types, part_types, item_part_types, item_color_types, candidate_types, option_types, candidate_types, candidate_types, option_types, option_types, candidate_types, body_option_types, item_model_option_types, candidate_types, candidate_types, candidate_types};
size_t option_role(AppearanceEditorField field)
{
    require_with_context(field <= AppearanceEditorField::tail, "Invalid Appearance option field");
    return field == AppearanceEditorField::appearance ? 6 : field == AppearanceEditorField::wings ? 9
                                                                                                  : 10;
}
std::span<const size_t> owner_roles(ObjectType type)
{
    static constexpr std::array<size_t, 1> fields{0};
    static constexpr std::array<size_t, 3> creature{0, 1, 2};
    static constexpr std::array<size_t, 2> item{3, 4};
    if (type == ObjectType::item) { return item; }
    return type == ObjectType::creature ? std::span<const size_t>{creature} : std::span<const size_t>{fields};
}

void text(std::string_view value, size_t limit, bool empty = false)
{
    require_with_context((empty || !value.empty()) && value.size() <= limit && value.find('\0') == value.npos,
        "Appearance text is empty, oversized or contains NUL");
    try {
        (void)nlohmann::json(value).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}
void names(std::span<const std::string> values)
{
    for (size_t i = 0; i < values.size(); ++i) {
        text(values[i], 256);
        require_with_context(std::find(values.begin(), values.begin() + i, values[i]) == values.begin() + i,
            "Repeated Appearance binding name");
    }
}
void validate(std::span<const WorkbenchAppearanceBinding> input)
{
    require_with_context(input.size() <= roles.size(), "Too many Appearance binding roles");
    std::array<bool, 17> seen{};
    for (const auto& row : input) {
        const auto role = size_t(row.role);
        ERRARE("[client/appearance-binding] role {} source '{}'", role, std::string_view{row.source});
        require_with_context(role < roles.size() && !seen[role], "Unknown or repeated Appearance role");
        seen[role] = true;
        text(row.source, 256);
        const size_t parameters = role == 0 || role == 12 || role == 15                     ? 1
            : role == 6 || role == 9 || role == 10 || role == 16                            ? 3
            : role == 5 || role == 7 || role == 8 || role == 11 || role == 13 || role == 14 ? 2
                                                                                            : 0;
        require_with_context(row.columns.size() == widths[role] && row.parameters.size() == parameters
                && row.keys.size() == (role == 0 ? 3u : 0u),
            "Appearance role has incompatible columns, parameters or keys");
        names(row.columns);
        names(row.parameters);
        names(row.keys);
    }
}
struct Source {
    uint32_t view = 0;
    std::array<uint32_t, 9> columns{};
};
std::array<Source, 17> sources(std::span<const WorkbenchAppearanceBinding> bindings, const PropsetManifest& manifest)
{
    validate(bindings);
    require_with_context(!bindings.empty(), "Appearance bindings are not installed");
    std::string error;
    if (!validate_propset_manifests({&manifest, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
    std::array<Source, 17> result{};
    for (const auto& binding : bindings) {
        const auto role = size_t(binding.role);
        const auto found = std::ranges::find(manifest.views, binding.source, &PropsetInformationView::name);
        ERRARE("[client/appearance-binding] source '{}'", std::string_view{binding.source});
        require_with_context(found != manifest.views.end() && (found->records.clients & uint8_t(smalls::PropsetClient::toolset)),
            "Appearance source is not available to the toolset");
        require_with_context(found->records.parameters == binding.parameters, "Appearance source parameters differ from installed binding");
        result[role].view = uint32_t(found - manifest.views.begin() + 1);
        const auto column_types = types[role];
        for (size_t i = 0; i < column_types.size(); ++i) {
            ERRARE("[client/appearance-binding] column '{}' expected type {}", std::string_view{binding.columns[i]}, int(column_types[i]));
            uint32_t offset = 0;
            bool matched = false;
            for (const auto& column : found->records.columns) {
                if (column.name == binding.columns[i]) {
                    require_with_context(column.type == column_types[i] && !column.fixed_array, "Appearance column requires a compatible scalar type");
                    matched = true;
                    break;
                }
                // Strings and resrefs share a primitive buffer.
                if (column.type == column_types[i] || (column_types[i] == DataValueType::string && column.type == DataValueType::resref)) { offset += column.extent; }
            }
            require_with_context(matched, "Appearance column is missing");
            result[role].columns[i] = offset;
        }
    }
    for (size_t i = 0; i < result.size(); ++i) {
        if (!result[i].view) { continue; }
        require_with_context(std::none_of(result.begin(), result.begin() + i, [&](const auto& prior) { return prior.view == result[i].view; }),
            "Appearance roles require distinct sources");
    }
    return result;
}
bool supported(ObjectHandle object)
{
    return object.id != object_invalid && object.version != ObjectHandle::max_version && (object.type == ObjectType::creature || object.type == ObjectType::door || object.type == ObjectType::placeable || object.type == ObjectType::item);
}
} // namespace

bool load_workbench_appearance_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchAppearanceBinding>& output, std::string& error)
{
    ERRARE("[client/appearance-binding] load installed module '{}'", module);
    try {
        const auto result = runtime.execute_script(module, "__toolset_appearance_bindings_v1");
        require_with_context(result.ok(), result.error_message);
        require_with_context(result.value.storage == smalls::ValueStorage::heap && result.value.data.hptr.value, "Appearance binding hook must return an array");
        smalls::Runtime::ScopedRoots roots{runtime, 4};
        roots.add(result.value);
        const auto* rows = runtime.get_array_typed(result.value.data.hptr);
        require_with_context(rows && rows->size() <= roles.size(), "Too many Appearance binding rows");
        const auto* shape = runtime.get_struct_def(rows->element_type());
        require_with_context(shape && shape->field_count == 5, "Appearance binding v1 requires five fields");
        for (const auto name : {"role", "source", "columns", "parameters", "keys"}) {
            const auto index = shape->field_index(name);
            const auto type = std::string_view{name} == "role" || std::string_view{name} == "source" ? runtime.string_type() : runtime.type_id("array!(string)", false);
            require_with_context(index < shape->field_count && shape->fields[index].type_id == type, "Appearance binding field shape mismatch");
        }
        const auto read_text = [&](const smalls::Value& value) {
            require_with_context(value.type_id == runtime.string_type() && value.storage == smalls::ValueStorage::heap && value.data.hptr.value, "Appearance binding name must be a string");
            const auto name = runtime.get_string_view(value.data.hptr);
            text(name, 256);
            return std::string{name};
        };
        std::vector<WorkbenchAppearanceBinding> staged;
        for (size_t i = 0; i < rows->size(); ++i) {
            smalls::Value row;
            require_with_context(rows->get_value(i, row, runtime) && row.storage == smalls::ValueStorage::heap && row.data.hptr.value, "Appearance binding row is unavailable");
            roots.add(row);
            const auto field = [&](std::string_view name) { return runtime.read_struct_field(row.data.hptr, row.type_id, name); };
            const auto role = read_text(field("role"));
            const auto found = std::ranges::find(roles, role);
            require_with_context(found != roles.end(), "Unknown Appearance binding role");
            WorkbenchAppearanceBinding binding{WorkbenchAppearanceRole(found - roles.begin()), read_text(field("source"))};
            for (const auto name : {"columns", "parameters", "keys"}) {
                const auto value = field(name);
                require_with_context(value.storage == smalls::ValueStorage::heap && value.data.hptr.value, "Appearance binding names must be arrays");
                const auto* list = runtime.get_array_typed(value.data.hptr);
                require_with_context(list && list->size() <= 9 && list->element_type() == runtime.string_type(), "Invalid Appearance binding name array");
                auto& dest = std::string_view{name} == "columns" ? binding.columns : std::string_view{name} == "keys" ? binding.keys
                                                                                                                      : binding.parameters;
                for (size_t j = 0; j < list->size(); ++j) {
                    smalls::Value item;
                    require_with_context(list->get_value(j, item, runtime), "Appearance binding name is unavailable");
                    dest.push_back(read_text(item));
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

bool select_workbench_appearance_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const PropsetManifest& manifest, std::span<const ObjectHandle> owners, LanguageID language, AppearanceEditorField field, int32_t after,
    std::vector<InformationRecordSelection>& output, std::string& error)
{
    ERRARE("[client/appearance-options] select world {} owners {}", manifest.world, owners.size());
    try {
        require_with_context(!owners.empty() && owners.size() <= 16 && !Language::to_string(language).empty() && after >= -1 && after < int32_t(smalls::record_snapshot_rows_limit), "Invalid Appearance option owner count or language");
        const auto selected = sources(bindings, manifest);
        const auto role = option_role(field);
        require_with_context(selected[role].view, "Appearance options are not installed");
        std::vector<InformationRecordSelection> staged;
        for (size_t i = 0; i < owners.size(); ++i) {
            require_with_context(supported(owners[i]) && owners[i].type != ObjectType::item
                    && std::find(owners.begin(), owners.begin() + i, owners[i]) == owners.begin() + i,
                "Unsupported or repeated Appearance options owner");
            require_with_context(field == AppearanceEditorField::appearance || owners[i].type == ObjectType::creature, "Accessory options require a Creature");
            staged.push_back({owners[i], selected[role].view, uint8_t(smalls::PropsetClient::toolset), {int32_t(language), after, appearance_options_page_limit}});
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_appearance_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, std::span<AppearanceCatalog> output, std::string& error)
{
    ERRARE("[client/appearance-options] receive world {} results {}", input.context.world, input.results.size());
    try {
        const auto selected = sources(bindings, manifest);
        require_with_context(!output.empty() && output.size() <= 16 && output.size() == request.records.size(), "Appearance options require matching 1..16 outputs");
        if (!validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<ObjectHandle> owners;
        for (const auto& row : request.records) {
            owners.push_back(row.owner);
        }
        require_with_context(request.records.front().arguments.size() == 3, "Appearance options require language");
        const auto view = request.records.front().view;
        const auto field = view && view == selected[6].view ? AppearanceEditorField::appearance
            : view && view == selected[9].view              ? AppearanceEditorField::wings
                                                            : AppearanceEditorField::tail;
        const auto role = option_role(field);
        std::vector<InformationRecordSelection> expected;
        if (!select_workbench_appearance_options(bindings, manifest, owners, LanguageID(request.records.front().arguments[0]), field, request.records.front().arguments[1], expected, error)) { return false; }
        require_with_context(expected == request.records, "Appearance options selection changed");
        std::vector<AppearanceCatalog> staged(output.size());
        const auto& cols = selected[role].columns;
        for (size_t i = 0; i < staged.size(); ++i) {
            const auto& values = input.results[i];
            auto& catalog = staged[i];
            catalog.kind = field == AppearanceEditorField::wings ? AppearanceCatalogKind::wing
                : field == AppearanceEditorField::tail           ? AppearanceCatalogKind::tail
                : owners[i].type == ObjectType::creature         ? AppearanceCatalogKind::creature
                : owners[i].type == ObjectType::door             ? AppearanceCatalogKind::door
                                                                 : AppearanceCatalogKind::placeable;
            require_with_context(values.total <= appearance_options_page_limit, "Appearance options exceed row limit");
            catalog.source_row_count = values.total;
            catalog.rows.reserve(values.total);
            std::vector<int32_t> ids;
            ids.reserve(values.total);
            uint32_t first = 0;
            for (const auto& page : values.pages) {
                const auto count = std::min(smalls::record_snapshot_page_limit, values.total - first);
                for (size_t r = 0; r < count; ++r) {
                    AppearanceCatalogRow row;
                    row.id = page.integers[cols[0] * count + r];
                    row.model_type = page.integers[cols[1] * count + r];
                    row.name = page.strings[cols[2] * count + r];
                    row.label = page.strings[cols[3] * count + r];
                    row.model = page.strings[cols[4] * count + r];
                    require_with_context(row.id > request.records[i].arguments[1] && row.id < int32_t(smalls::record_snapshot_rows_limit) && row.model_type >= -1, "Invalid Appearance option id or model type");
                    text(row.name, 65536);
                    text(row.label, 65536, true);
                    text(row.model, 256, field != AppearanceEditorField::appearance);
                    require_with_context(field == AppearanceEditorField::appearance || row.id == 0 || !row.label.empty() || !row.model.empty(), "Accessory option has neither label nor model");
                    ids.push_back(row.id);
                    catalog.rows.push_back(std::move(row));
                }
                first += count;
            }
            std::sort(ids.begin(), ids.end());
            require_with_context(std::adjacent_find(ids.begin(), ids.end()) == ids.end(), "Repeated Appearance option id");
        }
        sort_appearance_catalogs(staged);
        std::move(staged.begin(), staged.end(), output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_workbench_body_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const PropsetManifest& manifest, std::span<const ObjectHandle> owners, int32_t part,
    std::vector<InformationRecordSelection>& output, std::string& error)
{
    try {
        require_with_context(!owners.empty() && owners.size() <= 16 && part >= 0, "Invalid body option selection");
        const auto selected = sources(bindings, manifest);
        require_with_context(selected[12].view, "Body options are not installed");
        std::vector<InformationRecordSelection> staged;
        for (size_t i = 0; i < owners.size(); ++i) {
            require_with_context(owners[i].type == ObjectType::creature && std::find(owners.begin(), owners.begin() + i, owners[i]) == owners.begin() + i, "Invalid or repeated body owner");
            staged.push_back({owners[i], selected[12].view, uint8_t(smalls::PropsetClient::toolset), {part}});
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_body_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, std::span<std::vector<AppearanceBodyOption>> output, std::string& error)
{
    ERRARE("[client/body-options] world {} outputs {}", manifest.world, output.size());
    try {
        require_with_context(!output.empty() && output.size() <= 16 && request.records.size() == output.size(), "Invalid body option output count");
        if (!validate_information_records(manifest, request, input, error)) { return false; }
        require_with_context(request.records[0].arguments.size() == 1, "Body options require a part");
        std::vector<ObjectHandle> owners;
        for (const auto& row : request.records) {
            owners.push_back(row.owner);
        }
        std::vector<InformationRecordSelection> expected;
        if (!select_workbench_body_options(bindings, manifest, owners, request.records[0].arguments[0], expected, error)) { return false; }
        require_with_context(expected == request.records, "Body option selection changed");
        const auto selected = sources(bindings, manifest);
        const auto& cols = selected[12].columns;
        std::vector<std::vector<AppearanceBodyOption>> staged(output.size());
        for (size_t i = 0; i < output.size(); ++i) {
            const auto& value = input.results[i];
            require_with_context(value.total > 0 && value.total <= 256, "Body options exceed the widget domain");
            int32_t previous = -1;
            uint32_t first = 0;
            for (const auto& page : value.pages) {
                const auto count = std::min(smalls::record_snapshot_page_limit, value.total - first);
                for (size_t r = 0; r < count; ++r) {
                    AppearanceBodyOption row{page.integers[cols[0] * count + r], page.strings[cols[1] * count + r], page.strings[cols[2] * count + r]};
                    require_with_context(row.id > previous && row.id <= 255, "Body option IDs are invalid or unordered");
                    text(row.label, 256);
                    text(row.detail, 256, true);
                    previous = row.id;
                    staged[i].push_back(std::move(row));
                }
                first += count;
            }
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_workbench_item_model_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const PropsetManifest& manifest, std::span<const ObjectHandle> owners, int32_t part, int32_t axis,
    std::vector<InformationRecordSelection>& output, std::string& error)
{
    try {
        require_with_context(!owners.empty() && owners.size() <= 16 && part >= 0 && (axis == 0 || axis == 1),
            "Invalid Item model option selection");
        const auto selected = sources(bindings, manifest);
        require_with_context(selected[13].view, "Item model options are not installed");
        std::vector<InformationRecordSelection> staged;
        for (size_t i = 0; i < owners.size(); ++i) {
            require_with_context(owners[i].type == ObjectType::item
                    && std::find(owners.begin(), owners.begin() + i, owners[i]) == owners.begin() + i,
                "Invalid or repeated Item model owner");
            staged.push_back({owners[i], selected[13].view, uint8_t(smalls::PropsetClient::toolset), {part, axis}});
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_item_model_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, std::span<std::vector<ItemEditorModelOption>> output, std::string& error)
{
    ERRARE("[client/item-model-options] world {} outputs {}", manifest.world, output.size());
    try {
        require_with_context(!output.empty() && output.size() <= 16 && request.records.size() == output.size(),
            "Invalid Item model option output count");
        if (!validate_information_records(manifest, request, input, error)) { return false; }
        require_with_context(request.records[0].arguments.size() == 2, "Item model options require part and axis");
        std::vector<ObjectHandle> owners;
        owners.reserve(request.records.size());
        for (const auto& row : request.records) {
            owners.push_back(row.owner);
        }
        std::vector<InformationRecordSelection> expected;
        if (!select_workbench_item_model_options(bindings, manifest, owners, request.records[0].arguments[0],
                request.records[0].arguments[1], expected, error)) { return false; }
        require_with_context(expected == request.records, "Item model option selection changed");
        const auto selected = sources(bindings, manifest);
        const auto& cols = selected[13].columns;
        std::vector<std::vector<ItemEditorModelOption>> staged(output.size());
        for (size_t i = 0; i < output.size(); ++i) {
            const auto& value = input.results[i];
            require_with_context(value.total > 0 && value.total <= 256, "Item model options exceed the widget domain");
            int32_t previous = -1;
            uint32_t first = 0;
            for (const auto& page : value.pages) {
                const auto count = std::min(smalls::record_snapshot_page_limit, value.total - first);
                for (size_t r = 0; r < count; ++r) {
                    ItemEditorModelOption row{
                        page.integers[cols[0] * count + r],
                        page.integers[cols[1] * count + r],
                        page.strings[cols[2] * count + r],
                        page.strings[cols[3] * count + r],
                    };
                    require_with_context(row.value > previous && row.value <= 255
                            && row.packed_value >= 0 && row.packed_value <= 255,
                        "Item model option values are invalid or unordered");
                    text(row.label, 256);
                    text(row.detail, 256, true);
                    previous = row.value;
                    staged[i].push_back(std::move(row));
                }
                first += count;
            }
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_workbench_appearances(std::span<const WorkbenchAppearanceBinding> bindings,
    const PropsetManifest& manifest, std::span<const ObjectHandle> owners, LanguageID language,
    std::vector<InformationRecordSelection>& output, std::string& error)
{
    ERRARE("[client/appearance] select world {} schema {} owners {} language {}", manifest.world, manifest.generation, owners.size(), uint32_t(language));
    try {
        require_with_context(!owners.empty() && owners.size() <= 16 && !Language::to_string(language).empty(), "Invalid Appearance owner count or language");
        const auto selected = sources(bindings, manifest);
        std::vector<InformationRecordSelection> staged;
        for (size_t i = 0; i < owners.size(); ++i) {
            require_with_context(supported(owners[i]) && std::find(owners.begin(), owners.begin() + i, owners[i]) == owners.begin() + i,
                "Unsupported or repeated Appearance owner");
            for (const auto role : owner_roles(owners[i].type)) {
                require_with_context(selected[role].view, "Required Appearance role is not installed");
                staged.push_back({owners[i], selected[role].view, uint8_t(smalls::PropsetClient::toolset),
                    role == 0 ? std::vector<int32_t>{int32_t(language)} : std::vector<int32_t>{}});
            }
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_workbench_appearances(std::span<const WorkbenchAppearance> input, std::string& error)
{
    ERRARE("[client/appearance] validate presentations {}", input.size());
    try {
        require_with_context(input.size() <= 16, "Too many Appearance presentations");
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[client/appearance] owner {} colors {} parts {}", row.object.to_ull(), row.colors.size(), row.parts.size());
            require_with_context(supported(row.object) && (row.object.type == ObjectType::item || row.fields[0])
                    && std::none_of(input.begin(), input.begin() + i, [&](const auto& prior) { return prior.object == row.object; }),
                "Missing, unsupported or repeated Appearance owner/field");
            if (row.object.type == ObjectType::item) {
                require_with_context(std::ranges::none_of(row.fields, [](const auto& f) { return f.has_value(); })
                        && row.colors.empty() && row.parts.empty() && row.item_parts.size() <= 128 && row.item_colors.size() <= 128,
                    "Item Appearance has unrelated or excessive rows");
                for (size_t p = 0; p < row.item_parts.size(); ++p) {
                    const auto& part = row.item_parts[p];
                    ERRARE("[client/appearance] Item part {} value {}", part.part, part.value);
                    require_with_context(part.part >= 0 && part.value >= 0 && part.value <= 255 && part.reset_value >= 0 && part.reset_value <= 255
                            && std::none_of(row.item_parts.begin(), row.item_parts.begin() + p, [&](const auto& prior) { return prior.part == part.part; }),
                        "Invalid or repeated Item Appearance part");
                    text(part.label, object_inspection_text_limit);
                    text(part.detail, object_inspection_text_limit, true);
                }
                for (size_t c = 0; c < row.item_colors.size(); ++c) {
                    const auto& color = row.item_colors[c];
                    ERRARE("[client/appearance] Item part {} channel {} color {} stored {} palette {}", color.part, color.color, color.value, color.stored_value, color.palette);
                    const auto part = std::ranges::find(row.item_parts, color.part, &ItemEditorPart::part);
                    require_with_context(color.part >= -1 && color.color >= 0 && color.value >= 0 && color.value < item_editor_palette_cell_count
                            && color.stored_value >= 0 && color.stored_value <= 255 && !item_editor_palette_asset(color.palette).empty()
                            && (color.part == -1 || (part != row.item_parts.end() && part->per_part_colors))
                            && std::none_of(row.item_colors.begin(), row.item_colors.begin() + c, [&](const auto& prior) { return prior.part == color.part && prior.color == color.color; }),
                        "Invalid or repeated Item Appearance color");
                    text(color.label, object_inspection_text_limit);
                }
                continue;
            }
            require_with_context(row.item_parts.empty() && row.item_colors.empty(), "Non-Item Appearance has Item rows");
            require_with_context(row.fields[1].has_value() == row.fields[2].has_value() && row.colors.size() <= 4 && row.parts.size() <= 128,
                "Incomplete accessories or excessive Appearance rows");
            require_with_context(row.object.type == ObjectType::creature || (!row.fields[1] && row.colors.empty() && row.parts.empty()), "Non-Creature Appearance has Creature rows");
            for (const auto& field : row.fields) {
                if (!field) { continue; }
                require_with_context(field->value >= 0, "Appearance value is negative");
                for (const auto& str : {std::string_view{field->name}, std::string_view{field->model}, std::string_view{field->source}}) {
                    text(str, object_inspection_text_limit, true);
                }
            }
            for (size_t c = 0; c < row.colors.size(); ++c) {
                const auto& color = row.colors[c];
                require_with_context(color.color >= 0 && color.color < 4 && color.value >= 0 && color.value < 176
                        && color.palette >= 0 && color.palette <= 1
                        && std::none_of(row.colors.begin(), row.colors.begin() + c, [&](const auto& prev) { return prev.color == color.color; }),
                    "Invalid or repeated Appearance color/palette");
                text(color.label, object_inspection_text_limit);
            }
            for (size_t p = 0; p < row.parts.size(); ++p) {
                const auto& part = row.parts[p];
                require_with_context(part.part >= 0 && part.value >= 0 && part.value <= 255
                        && std::none_of(row.parts.begin(), row.parts.begin() + p, [&](const auto& prev) { return prev.part == part.part; }),
                    "Invalid or repeated Appearance body part");
                text(part.label, object_inspection_text_limit);
            }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_appearances(std::span<const WorkbenchAppearanceBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request, const InformationRecordsView& input,
    std::vector<WorkbenchAppearance>& output, std::string& error)
{
    ERRARE("[client/appearance] receive world {} sequence {} schema {} results {}", input.context.world, input.context.sequence, input.generation, input.results.size());
    try {
        const auto selected = sources(bindings, manifest);
        if (!validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<ObjectHandle> owners;
        for (const auto& choice : request.records) {
            if (choice.view == selected[0].view || choice.view == selected[3].view) { owners.push_back(choice.owner); }
        }
        const auto field_request = std::ranges::find(request.records, selected[0].view, &InformationRecordSelection::view);
        auto language = LanguageID::english;
        if (field_request != request.records.end()) {
            require_with_context(field_request->arguments.size() == 1, "Appearance fields require a language");
            language = LanguageID(field_request->arguments[0]);
        }
        std::vector<InformationRecordSelection> expected;
        if (!select_workbench_appearances(bindings, manifest, owners, language, expected, error)) { return false; }
        require_with_context(expected == request.records, "Appearance request does not contain complete ordered owner roles");
        const auto fields = std::ranges::find(bindings, WorkbenchAppearanceRole::fields, &WorkbenchAppearanceBinding::role);
        const std::span<const std::string> keys = fields == bindings.end() ? std::span<const std::string>{} : fields->keys;
        std::vector<WorkbenchAppearance> staged;
        size_t index = 0;
        for (const auto owner : owners) {
            auto& dest = staged.emplace_back();
            dest.object = owner;
            if (owner.type != ObjectType::item) {
                dest.candidate_source = selected[5].view;
                dest.options_sources = {selected[6].view, selected[9].view, selected[10].view};
                dest.color_candidate_source = selected[7].view;
                dest.accessory_candidate_source = selected[8].view;
                dest.body_candidate_source = selected[11].view;
                dest.body_options_source = selected[12].view;
            } else {
                dest.item_model_options_source = selected[13].view;
                dest.item_model_candidate_source = selected[14].view;
                dest.item_reset_candidate_source = selected[15].view;
                dest.item_color_candidate_source = selected[16].view;
            }
            for (const auto role : owner_roles(owner.type)) {
                const auto& values = input.results[index++];
                require_with_context(values.total <= (role == 0 ? 3u : role == 1 ? 4u
                                                                                 : 128u),
                    "Appearance result exceeds widget row bounds");
                const auto& page = values.pages.front(); // All accepted rows fit the existing 128-row page.
                const auto& cols = selected[role].columns;
                for (size_t r = 0; r < values.total; ++r) {
                    const auto number = [&](size_t c) { return page.integers[cols[c] * values.total + r]; };
                    const auto& strings = page.strings;
                    const auto str = [&](size_t c) -> const std::string& { return strings[cols[c] * values.total + r]; };
                    if (role == 0) {
                        const auto found = std::ranges::find(keys, str(0));
                        require_with_context(found != keys.end(), "Unknown Appearance field key");
                        auto& field = dest.fields[size_t(found - keys.begin())];
                        require_with_context(!field, "Repeated Appearance field key");
                        field = AppearanceFieldValue{number(1), str(2), str(3), str(4), page.booleans[cols[5] * values.total + r] != 0};
                    } else if (role == 1) {
                        dest.colors.push_back({number(0), number(2), number(3), str(1)});
                    } else if (role == 2) {
                        dest.parts.push_back({number(0), number(2), str(1)});
                    } else if (role == 3) {
                        dest.item_parts.push_back({number(0), number(2), str(1), str(3),
                            page.booleans[cols[4] * values.total + r] != 0, page.booleans[cols[5] * values.total + r] != 0, number(6)});
                    } else {
                        dest.item_colors.push_back({number(0), number(1), number(3), number(4), number(5), str(2),
                            page.booleans[cols[6] * values.total + r] != 0});
                    }
                }
            }
        }
        if (!validate_workbench_appearances(staged, error)) { return false; }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
