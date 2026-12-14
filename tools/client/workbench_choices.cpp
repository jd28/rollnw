#include "workbench_choices.hpp"
#include "../ui/smalls_object_properties.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <tuple>

namespace nw::toolset {
bool current_workbench_integer_edits(const BrowserIntegerEdit& edit,
    const ObjectDetailsSnapshot& details, uint64_t publication)
{
    if (!details.external || edit.rows.empty() || edit.rows.size() > smalls::propset_snapshot_fields_limit
        || edit.publication != publication
        || !std::ranges::all_of(edit.rows, [&](const auto& row) { return row.target.owner == details.object; })) {
        return false;
    }
    if (edit.choice) {
        const auto& choice = *edit.choice;
        return choice.source && choice.property > 0
            && std::ranges::any_of(details.rows, [&](const auto& row) {
                   return row.editor == ObjectDetailsEditorKind::integer_choice
                       && row.authored_choice_source == choice.source
                       && row.authored_choice_property == choice.property
                       && row.edit_value == choice.current;
               });
    }
    return std::ranges::all_of(edit.rows, [&](const auto& assignment) {
        return std::ranges::any_of(details.rows, [&](const auto& row) {
            if (row.authored_schema != assignment.target.schema || row.authored_member != assignment.target.field
                || static_cast<uint32_t>(std::max(row.element_index, 0)) != assignment.element) {
                return false;
            }
            if (assignment.is_real) {
                return row.editor == ObjectDetailsEditorKind::floating
                    && std::bit_cast<uint32_t>(row.edit_real) == std::bit_cast<uint32_t>(assignment.expected_real);
            }
            return (row.editor == ObjectDetailsEditorKind::boolean || row.editor == ObjectDetailsEditorKind::integer
                       || row.editor == ObjectDetailsEditorKind::area_color || row.editor == ObjectDetailsEditorKind::sound_volume || row.editor == ObjectDetailsEditorKind::door_state)
                && !row.authored_dynamic_array
                && row.edit_value == assignment.expected;
        });
    });
}

namespace {
using namespace server;
using smalls::DataValueType;
constexpr std::array<std::string_view, 9> columns{"property", "option", "current", "label", "schema", "field", "element", "expected", "desired"};

std::array<uint32_t, 9> offsets(const PropsetManifest& manifest, uint32_t source)
{
    require_with_context(source && source <= manifest.views.size(), "Unknown choice provider");
    const auto& records = manifest.views[source - 1].records;
    require_with_context((records.clients & uint8_t(smalls::PropsetClient::toolset))
            && records.columns.size() == columns.size(),
        "Choice provider has an incompatible signature");
    std::array<uint32_t, 9> result;
    result.fill(UINT32_MAX);
    uint32_t integers = 0, strings = 0;
    for (const auto& column : records.columns) {
        const auto found = std::ranges::find(columns, column.name);
        require_with_context(found != columns.end(), "Unknown choice column");
        const auto index = size_t(found - columns.begin());
        const bool text = index >= 3 && index <= 5;
        require_with_context(result[index] == UINT32_MAX && !column.fixed_array && column.extent == 1
                && column.type == (text ? DataValueType::string : DataValueType::integer),
            "Choice column has an incompatible type or duplicate name");
        result[index] = text ? strings++ : integers++;
    }
    return result;
}
auto key(const BrowserIntegerAssignment& row) { return std::tie(row.target.schema, row.target.field, row.element); }
} // namespace

bool select_workbench_choices(const server::PropsetManifest& manifest,
    std::span<const WorkbenchChoiceSelection> input,
    std::span<server::InformationRecordSelection> output, std::string& error)
{
    ERRARE("[client/choices] select world={} generation={} count={}", manifest.world, manifest.generation, input.size());
    error.clear();
    try {
        require_with_context(!input.empty() && input.size() <= smalls::record_snapshot_batch_limit && output.size() == input.size(), "Invalid choice selection batch");
        if (!validate_propset_manifests({&manifest, 1}, error)) { return false; }
        std::vector<InformationRecordSelection> staged;
        for (const auto& row : input) {
            require_with_context(row.property > 0, "Choice property must be positive");
            (void)offsets(manifest, row.source);
            require_with_context(manifest.views[row.source - 1].records.parameters == std::vector<std::string>{"property"},
                "Choice provider requires one property parameter");
            staged.push_back({row.owner, row.source, uint8_t(smalls::PropsetClient::toolset), {row.property}});
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

namespace {
bool build_choices(const server::PropsetManifest& manifest,
    const server::ViewInterestMessage& request, const server::InformationRecordsView& input,
    std::span<WorkbenchIntegerChoices> output, std::string& error, bool complete_options)
{
    ERRARE("[client/choices] build world={} generation={} results={}", manifest.world, manifest.generation, input.results.size());
    error.clear();
    try {
        require_with_context(output.size() == request.records.size(), "Choice output capacity mismatch");
        if (!validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<WorkbenchIntegerChoices> staged;
        for (const auto& result : input.results) {
            const auto& selected = result.selection;
            ERRARE("[client/choices] owner={} provider={} rows={}", selected.owner.to_ull(), selected.view, result.total);
            const auto layout = offsets(manifest, selected.view);
            require_with_context(selected.client == uint8_t(smalls::PropsetClient::toolset)
                    && result.total && result.total <= (complete_options ? smalls::record_snapshot_rows_limit : smalls::propset_snapshot_fields_limit),
                "Invalid choice result selection or row count");
            require_with_context(!complete_options
                    || (manifest.views[selected.view - 1].records.parameters == std::vector<std::string>{"property"}
                        && selected.arguments.size() == 1 && selected.arguments[0] > 0),
                "Choice result requires one property parameter");
            auto& value = staged.emplace_back();
            value.selection = {selected.owner, selected.view, complete_options ? selected.arguments[0] : 0};
            value.rows.reserve(result.total);
            uint32_t first = 0;
            for (const auto& page : result.pages) {
                const auto count = std::min(smalls::record_snapshot_page_limit, result.total - first);
                for (uint32_t i = 0; i < count; ++i) {
                    const auto integer = [&](size_t index) { return page.integers[layout[index] * count + i]; };
                    const auto& label = page.strings[layout[3] * count + i];
                    const auto option = integer(1), current = integer(2), element = integer(6);
                    if (!complete_options && value.rows.empty()) { value.selection.property = integer(0); }
                    require_with_context(value.selection.property > 0 && integer(0) == value.selection.property
                            && option >= 0 && (!complete_options || current >= 0) && element >= 0
                            && !label.empty() && label.size() <= 256 && label.find('\0') == label.npos,
                        "Invalid choice row identity, element or label");
                    if (value.rows.empty()) { value.current = current; }
                    require_with_context(value.current == current, "Choice rows disagree about current option");
                    if (value.options.empty() || value.options.back().key != option) {
                        require_with_context(value.options.empty() || value.options.back().key < option, "Choice options must be grouped and increasing");
                        value.options.push_back({option, label, uint32_t(value.rows.size()), 0});
                    }
                    require_with_context(value.options.back().label == label, "Choice rows disagree about option label");
                    const auto& schema_name = page.strings[layout[4] * count + i];
                    const auto& field_name = page.strings[layout[5] * count + i];
                    ERRARE("[client/choices] row={} option={} schema='{}' field='{}' element={}",
                        first + i, option, std::string_view{schema_name}, std::string_view{field_name}, element);
                    const auto schema = std::ranges::find(manifest.schemas, schema_name, &PropsetSchema::name);
                    require_with_context(schema != manifest.schemas.end(), "Choice names an unknown propset schema");
                    require_with_context(schema->object_type == ObjectType::invalid || schema->object_type == selected.owner.type
                            || (schema->object_type == ObjectType::creature && selected.owner.type == ObjectType::player),
                        "Choice schema does not match owner type");
                    const auto field = std::ranges::find(schema->fields, field_name, &PropsetSchemaField::name);
                    require_with_context(field != schema->fields.end()
                            && (field->primitive == smalls::PropsetPrimitive::integer || field->primitive == smalls::PropsetPrimitive::boolean)
                            && ((field->shape == smalls::PropsetFieldShape::scalar && element == 0)
                                || (field->shape == smalls::PropsetFieldShape::fixed_array && uint32_t(element) < field->extent)),
                        "Choice requires a known integer/boolean scalar or fixed-array element");
                    const auto expected = integer(7), desired = integer(8);
                    require_with_context(field->primitive != smalls::PropsetPrimitive::boolean
                            || ((expected == 0 || expected == 1) && (desired == 0 || desired == 1)),
                        "Boolean choice requires zero or one");
                    value.rows.push_back({{selected.owner, uint32_t(schema - manifest.schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)}, expected, desired, uint32_t(element)});
                    ++value.options.back().count;
                }
                first += count;
            }
            if (complete_options) {
                require_with_context(std::ranges::find(value.options, value.current, &WorkbenchIntegerOption::key) != value.options.end(), "Current choice is not advertised");
            } else {
                require_with_context(value.options.size() == 1, "Selected candidate must return exactly one option");
            }
            for (const auto& option : value.options) {
                require_with_context(option.count <= smalls::propset_snapshot_fields_limit, "Choice assignment batch exceeds field limit");
                auto rows = std::span{value.rows}.subspan(option.first, option.count);
                std::ranges::sort(rows, {}, key);
                for (size_t i = 1; i < rows.size(); ++i) {
                    require_with_context(key(rows[i - 1]) != key(rows[i]), "Choice repeats an assignment target");
                }
                const auto& baseline = value.options.front();
                require_with_context(option.count == baseline.count, "Choice options have different target counts");
                for (size_t i = 0; i < rows.size(); ++i) {
                    const auto& before = value.rows[baseline.first + i];
                    require_with_context(key(rows[i]) == key(before) && rows[i].expected == before.expected, "Choice options disagree about target fields or expected values");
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
} // namespace

bool build_workbench_choices(const server::PropsetManifest& manifest,
    const server::ViewInterestMessage& request, const server::InformationRecordsView& input,
    std::span<WorkbenchIntegerChoices> output, std::string& error)
{
    return build_choices(manifest, request, input, output, error, true);
}

bool build_workbench_integer_candidates(const server::PropsetManifest& manifest,
    const server::ViewInterestMessage& request, const server::InformationRecordsView& input,
    std::span<BrowserIntegerEdit> output, std::string& error)
{
    error.clear();
    if (output.empty() || output.size() > smalls::record_snapshot_batch_limit) {
        error = "Integer candidates require 1..16 output slots";
        return false;
    }
    std::vector<WorkbenchIntegerChoices> staged(output.size());
    if (!build_choices(manifest, request, input, staged, error, false)) { return false; }
    for (size_t i = 0; i < output.size(); ++i) {
        output[i] = {};
        output[i].rows = std::move(staged[i].rows);
        output[i].choice = BrowserIntegerChoiceLease{staged[i].selection.source, staged[i].selection.property, staged[i].current};
    }
    return true;
}
} // namespace nw::toolset
