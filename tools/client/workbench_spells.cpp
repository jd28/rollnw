#include "workbench_spells.hpp"

#include <nw/server/view_interest.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
using namespace server;
using smalls::DataValueType;
constexpr std::array<std::string_view, 8> roles{"classes", "modifiers", "state", "definitions", "known_add", "known_remove", "prepared_add", "prepared_remove"};
constexpr std::array<size_t, 8> column_counts{3, 2, 4, 1, 0, 0, 0, 0};

void identifier(std::string_view name)
{
    require_with_context(!name.empty() && name.size() <= 256 && name.find('\0') == name.npos, "Spells binding requires bounded names without NUL");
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
        require_with_context(std::find(input.begin(), input.begin() + i, input[i]) == input.begin() + i, "Repeated Spells binding name");
    }
}
void validate(std::span<const WorkbenchSpellBinding> input)
{
    require_with_context(input.empty() || input.size() == 4 || input.size() == 6 || input.size() == roles.size(), "Spells requires zero, four, six or eight source roles");
    std::array<bool, 8> seen{};
    for (const auto& row : input) {
        const auto role = size_t(row.role);
        ERRARE("[client/spell-binding] role {} source '{}' columns {} parameters {}", role, std::string_view{row.source}, row.columns.size(), row.parameters.size());
        require_with_context(role < roles.size() && !seen[role], "Invalid or repeated Spells source role");
        seen[role] = true;
        require_with_context(row.columns.size() == column_counts[role] && row.parameters.size() == (role >= 6 ? 3u : row.role == WorkbenchSpellRole::state || role >= 4 ? 2u
                                                                                                                                                                        : 0u),
            "Spells source shape does not match its role");
        if (role >= 4) {
            identifier(row.schema);
            identifier(row.field);
        }
        identifier(row.source);
        names(row.columns);
        names(row.parameters);
    }
    require_with_context(input.empty() || (seen[0] && seen[1] && seen[2] && seen[3] && seen[4] == seen[5] && seen[6] == seen[7]), "Spells requires read roles and paired edit roles");
}
// Fixed scalar destinations use row-scaled offsets within the wire primitive
// buffers. Other advertised columns may be fixed arrays; account for their width.
uint32_t column(std::span<const smalls::RecordColumn> columns, std::string_view name, DataValueType type)
{
    uint32_t offset = 0;
    for (const auto& value : columns) {
        if (value.name == name) {
            ERRARE("[client/spell-binding] column '{}' expected type {} received {} fixed {}", name, int(type), int(value.type), value.fixed_array);
            require_with_context(value.type == type && !value.fixed_array, "Spells role requires a compatible scalar column");
            return offset;
        }
        if (value.type == type) { offset += value.extent; }
    }
    throw std::runtime_error(error_with_context("Spells role column is missing: " + std::string{name}));
}
struct RecordLocation {
    uint32_t batch = UINT32_MAX, result = 0;
};
using Locations = std::array<RecordLocation, 3>;
Locations locate(const PropsetManifest& manifest, const RuleCatalogueManifestView& rules,
    const WorkbenchSpellSelection& selected, ObjectHandle owner, std::span<const InformationRecordsView> input,
    bool with_state)
{
    require_with_context(!input.empty() && input.size() <= (with_state ? 3u : 2u), "Spells requires bounded complete record responses");
    const std::array ids{selected.classes, selected.modifiers, selected.state};
    Locations locations;
    for (uint32_t b = 0; b < input.size(); ++b) {
        const auto& batch = input[b];
        ERRARE("[client/spell-records] batch {} world {} sequence {} schema {} rules {}", b, batch.context.world, batch.context.sequence, batch.generation, batch.catalogue_generation);
        require_with_context(batch.context.world == rules.context.world && batch.catalogue_generation == rules.generation
                && rules.context.sequence <= batch.context.sequence && batch.scope == input.front().scope
                && batch.context.sequence == input.front().context.sequence && batch.manifest_subscription == input.front().manifest_subscription,
            "Spells records do not share scope, sequence, manifest and current rules");
        require_with_context(!batch.results.empty() && batch.results.size() <= (with_state ? 3u : 2u), "Unexpected Spells record result count");
        ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {batch.context.world, 0, 0}}, 1};
        if (batch.scope.type == ObjectType::module) {
            request.module = batch.scope;
        } else if (batch.scope.type == ObjectType::area) {
            request.area = batch.scope;
        } else {
            request.object = batch.scope;
        }
        request.source_sequence = batch.context.sequence;
        request.propset_generation = manifest.generation;
        request.manifest_subscription = batch.manifest_subscription;
        request.catalogue_generation = rules.generation;
        for (uint32_t r = 0; r < batch.results.size(); ++r) {
            const auto& choice = batch.results[r].selection;
            const auto found = std::ranges::find(ids, choice.view);
            require_with_context(found != ids.end(), "Unexpected Spells record view");
            const auto role = size_t(found - ids.begin());
            require_with_context((with_state || role != 2) && locations[role].batch == UINT32_MAX
                    && choice.owner == owner && choice.client == uint8_t(smalls::PropsetClient::toolset)
                    && choice.arguments.size() == (role == 2 ? 2u : 0u),
                "Repeated or incompatible Spells record selection");
            locations[role] = {b, r};
            request.records.push_back(choice);
        }
        std::string error;
        if (!validate_information_records(manifest, request, batch, error)) { throw std::runtime_error(error); }
    }
    require_with_context(locations[0].batch != UINT32_MAX && locations[1].batch != UINT32_MAX, "Spells choice records are incomplete");
    return locations;
}
const InformationRecordValues& values(std::span<const InformationRecordsView> input, RecordLocation where)
{
    return input[where.batch].results[where.result];
}
std::vector<CreatureSpellChoiceData> choices(const InformationRecordValues& values, std::span<const uint32_t> columns)
{
    std::vector<CreatureSpellChoiceData> output;
    output.reserve(values.total);
    uint32_t first = 0;
    for (const auto& page : values.pages) {
        const auto count = std::min(smalls::record_snapshot_page_limit, values.total - first);
        for (uint32_t i = 0; i < count; ++i) {
            output.push_back({page.integers[columns[0] * count + i], page.integers[columns[1] * count + i],
                columns.size() == 3 && page.booleans[columns[2] * count + i] != 0});
        }
        first += count;
    }
    return output;
}
bool make_choices(const WorkbenchSpellSelection& selected, std::span<const InformationRecordsView> input,
    const Locations& located, ObjectHandle owner, int32_t class_id, int32_t modifier,
    CreatureSpellViewSnapshot& output, std::string& error)
{
    const auto classes = choices(values(input, located[0]), selected.class_columns);
    const auto modifiers = choices(values(input, located[1]), selected.modifier_columns);
    return build_creature_spell_choices(classes, modifiers, owner, class_id, modifier, true, output, error);
}
} // namespace

bool load_workbench_spell_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchSpellBinding>& output, std::string& error)
{
    ERRARE("[client/spell-binding] load installed module '{}'", module);
    try {
        const auto result = runtime.execute_script(module, "__toolset_spell_bindings_v1");
        require_with_context(result.ok(), result.error_message);
        require_with_context(result.value.storage == smalls::ValueStorage::heap && result.value.data.hptr.value, "Spells binding hook must return an array");
        smalls::Runtime::ScopedRoots roots{runtime, 1};
        roots.add(result.value);
        const auto* rows = runtime.get_array_typed(result.value.data.hptr);
        require_with_context(rows && (rows->size() == 0 || rows->size() == 4 || rows->size() == 6 || rows->size() == 8), "Spells bindings require zero, four, six or eight roles");
        const auto* shape = runtime.get_struct_def(rows->element_type());
        require_with_context(shape && (shape->field_count == 4 || shape->field_count == 6), "Spells binding requires four read fields or six authoring fields");
        for (const auto name : {"role", "source", "columns", "parameters"}) {
            const auto index = shape->field_index(name);
            const auto type = std::string_view{name} == "role" || std::string_view{name} == "source"
                ? runtime.string_type()
                : runtime.type_id("array!(string)", false);
            require_with_context(index < shape->field_count && shape->fields[index].type_id == type, "Spells binding v1 field shape mismatch");
        }
        const auto text = [&](const smalls::Value& value) {
            require_with_context(value.type_id == runtime.string_type() && value.storage == smalls::ValueStorage::heap && value.data.hptr.value, "Spells binding name must be a string");
            const auto name = runtime.get_string_view(value.data.hptr);
            identifier(name);
            return std::string{name};
        };
        std::vector<WorkbenchSpellBinding> staged;
        for (size_t i = 0; i < rows->size(); ++i) {
            smalls::Value row;
            require_with_context(rows->get_value(i, row, runtime) && row.storage == smalls::ValueStorage::heap && row.data.hptr.value, "Spells binding row is unavailable");
            const auto field = [&](std::string_view name) { return runtime.read_struct_field(row.data.hptr, row.type_id, name); };
            const auto role = text(field("role"));
            const auto found = std::ranges::find(roles, role);
            require_with_context(found != roles.end(), "Unknown Spells binding role");
            WorkbenchSpellBinding binding{WorkbenchSpellRole(found - roles.begin()), text(field("source"))};
            for (const auto name : {"columns", "parameters"}) {
                const auto value = field(name);
                require_with_context(value.storage == smalls::ValueStorage::heap && value.data.hptr.value, "Spells binding names must be arrays");
                const auto* list = runtime.get_array_typed(value.data.hptr);
                require_with_context(list && list->size() <= 4 && list->element_type() == runtime.string_type(), "Invalid Spells binding name array");
                auto& names = std::string_view{name} == "columns" ? binding.columns : binding.parameters;
                for (size_t j = 0; j < list->size(); ++j) {
                    smalls::Value item;
                    require_with_context(list->get_value(j, item, runtime), "Spells binding name is unavailable");
                    names.push_back(text(item));
                }
            }
            if (size_t(binding.role) >= 4) {
                binding.schema = text(field("schema"));
                binding.field = text(field("field"));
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

bool select_workbench_spells(std::span<const WorkbenchSpellBinding> bindings,
    const PropsetManifest& manifest, const RuleCatalogueManifestView& rules,
    WorkbenchSpellSelection& output, std::string& error)
{
    ERRARE("[client/spell-binding] select world {} schema {} rules {}", manifest.world, manifest.generation, rules.generation);
    try {
        validate(bindings);
        if (!validate_propset_manifests({&manifest, 1}, error) || !validate_rule_catalogue_manifests({&rules, 1}, error)) { return false; }
        require_with_context(manifest.world == rules.context.world, "Spells metadata worlds do not match");
        WorkbenchSpellSelection staged;
        for (const auto& binding : bindings) {
            ERRARE("[client/spell-binding] role {} source '{}'", int(binding.role), std::string_view{binding.source});
            if (binding.role == WorkbenchSpellRole::definitions) {
                const auto source = std::ranges::find_if(rules.catalogues, [&](const auto& value) {
                    return value.name == binding.source && value.language == LanguageID::invalid;
                });
                require_with_context(source != rules.catalogues.end() && (uint8_t(source->clients) & uint8_t(smalls::PropsetClient::toolset)), "Spells catalogue is unavailable");
                (void)column(source->columns, binding.columns[0], DataValueType::integer);
                staged.catalogue = uint32_t(source - rules.catalogues.begin() + 1);
                staged.label_column = uint32_t(std::ranges::find(source->columns, binding.columns[0], &smalls::RecordColumn::name) - source->columns.begin());
                continue;
            }
            const auto source = std::ranges::find(manifest.views, binding.source, &PropsetInformationView::name);
            require_with_context(source != manifest.views.end() && (source->records.clients & uint8_t(smalls::PropsetClient::toolset)), "Spells record view is unavailable");
            const auto& schema = source->records;
            const auto id = uint32_t(source - manifest.views.begin() + 1);
            require_with_context(schema.parameters.size() == binding.parameters.size(), "Spells record parameter count mismatch");
            if (size_t(binding.role) >= 4) {
                auto& edit = staged.edits[size_t(binding.role) - 4];
                edit.source = id;
                const auto target = std::ranges::find(manifest.schemas, binding.schema, &PropsetSchema::name);
                require_with_context(target != manifest.schemas.end(), "Spells edit schema is unavailable");
                const auto field = std::ranges::find(target->fields, binding.field, &PropsetSchemaField::name);
                require_with_context(field != target->fields.end() && field->shape == smalls::PropsetFieldShape::record_array
                        && field->record && field->record <= manifest.record_schemas.size(),
                    "Spells edit target requires a record collection");
                const auto& layout = manifest.record_schemas[field->record - 1];
                require_with_context(schema.schema == layout.name && schema.columns == layout.columns, "Spells candidate layout differs from target");
                edit.schema = uint32_t(target - manifest.schemas.begin() + 1);
                edit.field = uint32_t(field - target->fields.begin() + 1);
                for (size_t i = 0; i < binding.parameters.size(); ++i) {
                    const auto parameter = std::ranges::find(schema.parameters, binding.parameters[i]);
                    require_with_context(parameter != schema.parameters.end(), "Spells edit parameter is missing");
                    edit.parameters[i] = uint32_t(parameter - schema.parameters.begin());
                }
                continue;
            }
            auto offsets = binding.role == WorkbenchSpellRole::classes ? std::span<uint32_t>{staged.class_columns}
                : binding.role == WorkbenchSpellRole::modifiers        ? std::span<uint32_t>{staged.modifier_columns}
                                                                       : std::span<uint32_t>{staged.state_columns};
            for (size_t i = 0; i < binding.columns.size(); ++i) {
                const bool boolean = (binding.role == WorkbenchSpellRole::classes && i == 2) || (binding.role == WorkbenchSpellRole::state && i == 3);
                offsets[i] = column(schema.columns, binding.columns[i], boolean ? DataValueType::boolean : DataValueType::integer);
            }
            if (binding.role == WorkbenchSpellRole::classes) {
                staged.classes = id;
            } else if (binding.role == WorkbenchSpellRole::modifiers) {
                staged.modifiers = id;
            } else {
                staged.state = id;
                for (size_t i = 0; i < binding.parameters.size(); ++i) {
                    const auto parameter = std::ranges::find(schema.parameters, binding.parameters[i]);
                    require_with_context(parameter != schema.parameters.end(), "Spells state parameter is missing");
                    staged.parameters[i] = uint32_t(parameter - schema.parameters.begin());
                }
            }
        }
        require_with_context(bindings.empty() || (staged.classes != staged.modifiers && staged.classes != staged.state && staged.modifiers != staged.state), "Spells roles require distinct record views");
        output = staged;
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_spell_choices(std::span<const WorkbenchSpellBinding> bindings,
    const PropsetManifest& manifest, const RuleCatalogueManifestView& rules,
    ObjectHandle owner, std::span<const InformationRecordsView> input,
    int32_t selected_class, int32_t selected_modifier, CreatureSpellViewSnapshot& output, std::string& error)
{
    ERRARE("[client/spell-choices] owner {} responses {}", owner.to_ull(), input.size());
    try {
        require_with_context(!bindings.empty(), "Spells presentation is not declared");
        WorkbenchSpellSelection selected;
        if (!select_workbench_spells(bindings, manifest, rules, selected, error)) { return false; }
        const auto located = locate(manifest, rules, selected, owner, input, false);
        return make_choices(selected, input, located, owner, selected_class, selected_modifier, output, error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_spells(std::span<const WorkbenchSpellBinding> bindings,
    const PropsetManifest& manifest, const RuleCatalogueCache& rules,
    ObjectHandle owner, std::span<const InformationRecordsView> input,
    CreatureSpellViewSnapshot& output, std::string& error)
{
    ERRARE("[client/spells] owner {} responses {}", owner.to_ull(), input.size());
    try {
        require_with_context(!bindings.empty(), "Spells presentation is not declared");
        WorkbenchSpellSelection selected;
        if (!select_workbench_spells(bindings, manifest, rules.manifest(), selected, error)) { return false; }
        const auto located = locate(manifest, rules.manifest(), selected, owner, input, true);
        CreatureSpellViewSnapshot choices;
        if (values(input, located[0]).total == 0) {
            require_with_context(located[2].batch == UINT32_MAX, "Spells state was supplied without an offered class");
            return make_choices(selected, input, located, owner, -1, -1, output, error);
        }
        require_with_context(located[2].batch != UINT32_MAX, "Selected spell state is missing");
        const auto& state = values(input, located[2]);
        require_with_context(std::ranges::all_of(state.selection.arguments, [](auto value) { return value >= 0; }), "Selected spell arguments must name offered choices");
        if (!make_choices(selected, input, located, owner, state.selection.arguments[selected.parameters[0]],
                state.selection.arguments[selected.parameters[1]], choices, error)) { return false; }
        require_with_context(rules.complete(selected.catalogue), "Spells catalogue is incomplete");
        std::vector<CreatureSpellRowData> rows;
        rows.reserve(state.total);
        uint32_t first = 0;
        for (const auto& page : state.pages) {
            const auto count = std::min(smalls::record_snapshot_page_limit, state.total - first);
            for (uint32_t i = 0; i < count; ++i) {
                const auto& c = selected.state_columns;
                rows.push_back({page.integers[c[0] * count + i], -1, page.integers[c[1] * count + i],
                    page.integers[c[2] * count + i], page.booleans[c[3] * count + i] != 0});
            }
            first += count;
        }
        std::ranges::sort(rows, {}, &CreatureSpellRowData::spell_id);
        require_with_context(std::ranges::adjacent_find(rows, {}, &CreatureSpellRowData::spell_id) == rows.end(), "Repeated selected spell key");
        const auto& descriptor = rules.manifest().catalogues[selected.catalogue - 1];
        const auto pages = std::max(1u, (descriptor.total + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit);
        size_t matched = 0;
        for (uint32_t p = 0; p < pages; ++p) {
            const RuleCatalogueRequest request{manifest.world, rules.manifest().generation, selected.catalogue, p};
            smalls::RecordPage page;
            if (!read_cached_rule_catalogue_pages(rules, {&request, 1}, {&page, 1}, error)) { return false; }
            for (uint32_t i = 0; i < page.count; ++i) {
                const auto key = page.integers[page.columns.front().offset + i];
                const auto found = std::ranges::lower_bound(rows, key, {}, &CreatureSpellRowData::spell_id);
                if (found == rows.end() || found->spell_id != key) { continue; }
                found->name_strref = page.integers[page.columns[selected.label_column].offset + i];
                ++matched;
            }
        }
        require_with_context(matched == rows.size(), "Selected spell key is missing from the complete catalogue");
        return build_creature_spell_rows(rows, choices, output, error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::toolset
