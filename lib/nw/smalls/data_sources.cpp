#include "data_sources.hpp"

#include "../util/error_context.hpp"
#include "data_transform.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <nlohmann/json.hpp>
#include <tuple>
#include <type_traits>

namespace nw::smalls {
namespace {
using Json = nlohmann::json;

struct Budget {
    size_t bytes = 0, entries = 0;

    void charge(size_t count)
    {
        ERRARE("[smalls/data-sources] bytes {} adding {} limit {}", bytes, count, data_sources_bytes_limit);
        require_with_context(count <= data_sources_bytes_limit - bytes, "Data source metadata exceeds 1 MiB");
        bytes += count;
    }
    void add_entries(size_t count, size_t size)
    {
        ERRARE("[smalls/data-sources] entries {} adding {} limit {}", entries, count, data_sources_resources_limit);
        require_with_context(count <= data_sources_resources_limit - entries, "Data source metadata exceeds 4096 entries");
        entries += count;
        charge(count * size);
    }
    void name(std::string_view text, bool required = false)
    {
        ERRARE("[smalls/data-sources] name '{}' bytes {}", text.substr(0, 256), text.size());
        require_with_context((!required || !text.empty()) && text.size() <= 256
                && text.find('\0') == std::string_view::npos,
            "Data source names require at most 256 bytes without NUL; required names cannot be empty");
        charge(text.size());
    }
};

void check_fields(std::span<const DataFieldSpec> fields, Budget& budget)
{
    budget.add_entries(fields.size(), sizeof(DataFieldSpec));
    for (const auto& field : fields) {
        const auto& value = field.value;
        ERRARE("[smalls/data-sources] field '{}' kind {} type {} missing policy {} column count {} array size {}",
            StringView{field.target}.substr(0, 256), uint8_t(value.kind), uint8_t(value.type), uint8_t(value.on_missing), value.column_count, value.array_size);
        budget.name(field.target, true);
        require_with_context(value.kind <= DataValueKind::struct_array && value.type <= DataValueType::resref
                && value.on_missing <= DataErrorPolicy::omit_row,
            "Unknown data field interpretation tag");
        require_with_context(value.column_count >= 0 && value.array_size >= 0, "Negative data field extent");
        for (const auto* name : {&value.column, &value.reference_column, &value.column_prefix,
                 &value.limit_column, &value.element_value_field, &value.element_type}) {
            budget.name(*name);
        }
        budget.add_entries(value.columns.size(), sizeof(String));
        for (const auto& column : value.columns) {
            budget.name(column);
        }
        for (const auto* pairs : {&value.enum_values, &value.element_constant_fields}) {
            budget.add_entries(pairs->size(), sizeof(std::pair<String, int32_t>));
            for (const auto& pair : *pairs) {
                budget.name(pair.first);
            }
        }
        if (const auto* text = std::get_if<String>(&value.default_value)) { budget.charge(text->size()); }
        if (const auto* resref = std::get_if<Resref>(&value.default_value)) { budget.name(resref->view()); }
        if (const auto* real = std::get_if<float>(&value.default_value)) {
            ERRARE("[smalls/data-sources] floating default {}", *real);
            require_with_context(std::isfinite(*real), "Nonfinite data field default");
        }
    }
}

Json fields_json(std::span<const DataFieldSpec> fields)
{
    auto result = Json::array();
    for (const auto& field : fields) {
        const auto& v = field.value;
        auto scalar = Json::array({v.default_value.index()});
        std::visit([&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, float>) {
                scalar.push_back(std::bit_cast<uint32_t>(value));
            } else if constexpr (std::is_same_v<T, Resref>) {
                scalar.push_back(value.view());
            } else if constexpr (!std::is_same_v<T, std::monostate>) {
                scalar.push_back(value);
            }
        },
            v.default_value);
        result.push_back(Json::array({field.target, uint8_t(v.kind), uint8_t(v.type),
            v.column, v.columns, v.enum_values, v.reference_column, v.column_prefix,
            v.limit_column, v.column_count, v.array_size, v.element_value_field,
            v.element_type, v.element_constant_fields, v.warn_on_bool_coerce,
            uint8_t(v.on_missing), std::move(scalar)}));
    }
    return result;
}

ContentReceipt spec_receipt(const DataSpec& spec)
{
    ERRARE("[smalls/data-sources] spec kind {} invalid-row policy {}", uint8_t(spec.source_kind), uint8_t(spec.invalid_row_policy));
    Budget budget;
    budget.charge(sizeof(DataSpec));
    for (const auto* name : {&spec.source_resource, &spec.config_path, &spec.entry_type}) {
        budget.name(*name, true);
    }
    for (const auto* name : {&spec.source_reference_column, &spec.valid_column,
             &spec.valid_positive_int_column, &spec.snapshot_filename_column}) {
        budget.name(*name);
    }
    require_with_context(spec.source_kind <= DataSourceKind::twoda_references
            && spec.invalid_row_policy <= DataErrorPolicy::omit_row,
        "Unknown data spec interpretation tag");
    check_fields(spec.fields, budget);
    budget.add_entries(spec.field_groups.size(), sizeof(DataFieldGroupSpec));
    for (const auto& group : spec.field_groups) {
        ERRARE("[smalls/data-sources] group '{}' type '{}' owner {}",
            StringView{group.target}.substr(0, 256), StringView{group.type}.substr(0, 256), uint8_t(group.owner));
        budget.name(group.target);
        budget.name(group.type);
        require_with_context(group.owner <= DataOwner::smalls, "Unknown data field group owner");
        check_fields(group.fields, budget);
    }
    // Projection v1 covers every effective DataSpec member except source_path,
    // which is diagnostic filesystem location rather than interpretation.
    auto groups = Json::array();
    for (const auto& group : spec.field_groups) {
        groups.push_back(Json::array({group.target, uint8_t(group.owner), group.type, fields_json(group.fields)}));
    }
    const auto projection = Json::array({1, uint8_t(spec.source_kind), spec.source_resource,
                                            spec.source_reference_column, spec.valid_column, spec.valid_positive_int_column,
                                            uint8_t(spec.invalid_row_policy), spec.config_path, spec.entry_type,
                                            spec.snapshot_filename_column, spec.snapshot_filename_is_strref,
                                            fields_json(spec.fields), std::move(groups)})
                                .dump();
    ERRARE("[smalls/data-sources] encoded spec bytes {} limit {}", projection.size(), data_sources_bytes_limit);
    require_with_context(projection.size() <= data_sources_bytes_limit, "Encoded data spec exceeds 1 MiB");
    return content_receipt(projection);
}

auto resource_key(const DataResourceReceipt& row)
{
    return std::tie(row.reference_column, row.resource, row.layer);
}

void charge_description(const DataSourceDescription& source, Budget& budget)
{
    budget.charge(sizeof(DataSourceDescription));
    budget.name(source.config_path, true);
    budget.name(source.entry_type, true);
    budget.add_entries(source.resources.size(), sizeof(DataResourceReceipt));
    for (const auto& row : source.resources) {
        budget.name(row.resource, true);
        budget.name(row.reference_column);
    }
    budget.add_entries(source.entries.size(), sizeof(ConfigScriptEntry));
    for (const auto& row : source.scripts.scripts) {
        budget.charge(sizeof(ScriptSourceRow));
        budget.name(row.name, true);
    }
    budget.charge(source.scripts.roots.size() * sizeof(uint32_t));
    budget.charge(source.scripts.dependencies.size() * sizeof(uint32_t));
}

} // namespace

bool Runtime::capture_script_config_inputs(StringView path, StringView entry_type,
    std::span<const String> members, std::span<const int32_t> indices,
    DataSourceDescription& output, std::string& error) const
{
    ERRARE("[smalls/config-sources] script config '{}' type '{}' members {} indices {}",
        path.substr(0, 256), entry_type.substr(0, 256), members.size(), indices.size());
    try {
        require_with_context(members.size() == indices.size(), "Script config membership/index spans differ");
        require_with_context(members.size() <= data_sources_resources_limit, "Script config exceeds 4096 members");
        Budget budget;
        budget.name(path, true);
        budget.name(entry_type, true);
        const auto separator = entry_type.rfind('.');
        require_with_context(separator != StringView::npos && separator > 0, "Script config entry type has no declaration module");
        Vector<String> wrapper_names;
        wrapper_names.reserve(members.size());
        for (size_t i = 0; i < members.size(); ++i) {
            ERRARE("[smalls/config-sources] member {} '{}' index {}", i, StringView{members[i]}.substr(0, 256), indices[i]);
            budget.name(members[i], true);
            require_with_context(indices[i] >= 0, "Script config member index is negative");
            wrapper_names.push_back("__config." + normalize_module_name(members[i]));
            budget.name(wrapper_names.back(), true);
        }
        Vector<StringView> roots;
        roots.reserve(wrapper_names.size() + 1);
        roots.push_back(entry_type.substr(0, separator));
        for (const auto& name : wrapper_names) {
            roots.push_back(name);
        }
        DataSourceDescription staged;
        staged.kind = ConfigSourceKind::script;
        staged.config_path = path;
        staged.entry_type = entry_type;
        if (!describe_script_sources(roots, staged.scripts, error)) { return false; }
        staged.entries.reserve(indices.size());
        for (size_t i = 0; i < indices.size(); ++i) {
            const auto script = std::ranges::lower_bound(staged.scripts.scripts, wrapper_names[i], {}, &ScriptSourceRow::name);
            ERRARE("[smalls/config-sources] compiled member '{}'", StringView{wrapper_names[i]});
            require_with_context(script != staged.scripts.scripts.end() && script->name == wrapper_names[i], "Script config member is outside compiled closure");
            staged.entries.push_back({static_cast<uint32_t>(script - staged.scripts.scripts.begin()), indices[i]});
        }
        Budget owned;
        charge_description(staged, owned);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool describe_data_sources(std::span<const DataSourceSelection> input,
    std::span<DataSourceDescription> output, std::string& error)
{
    ERRARE("[smalls/data-sources] configs {} output {} limit {}", input.size(), output.size(), data_sources_configs_limit);
    try {
        require_with_context(input.size() == output.size(), "Data source spans differ in size");
        require_with_context(input.size() <= data_sources_configs_limit, "Data source batch exceeds 128 configs");
        std::vector<DataSourceDescription> staged(input.size());
        Budget budget;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[smalls/data-sources] config {}", i);
            require_with_context(input[i].spec && input[i].sources, "Missing data source selection");
            const auto& spec = *input[i].spec;
            const auto& sources = *input[i].sources;
            ERRARE("[smalls/data-sources] config '{}' primary '{}'",
                StringView{spec.config_path}.substr(0, 256), StringView{spec.source_resource}.substr(0, 256));
            require_with_context(sources.primary.is_valid(), "Primary data table is invalid");
            // Validate each row's bounded metadata before hashing its table.
            budget.charge(sizeof(DataSourceDescription));
            budget.name(spec.config_path, true);
            budget.name(spec.entry_type, true);
            auto& row = staged[i];
            row.specification = spec_receipt(spec);
            row.config_path = spec.config_path;
            row.entry_type = spec.entry_type;
            auto append_tables = [&](StringView resource, StringView column, const StaticTwoDA& active, const StaticTwoDA& base) {
                budget.add_entries(2, sizeof(DataResourceReceipt));
                for (const auto layer : {DataSourceLayer::active, DataSourceLayer::base}) {
                    budget.name(resource, true);
                    budget.name(column);
                    const auto& table = layer == DataSourceLayer::active ? active : base;
                    row.resources.push_back({std::string{resource}, std::string{column}, layer, table.is_valid(), content_receipt(table.source_bytes())});
                }
            };
            append_tables(spec.source_resource, {}, sources.primary, sources.primary_base);
            require_with_context(sources.references.size() <= data_sources_resources_limit, "Data source reference sets exceed 4096");
            for (const auto& set : sources.references) {
                budget.name(set.column, true);
                for (const auto& resource : set.resources) {
                    ERRARE("[smalls/data-sources] reference column '{}' resource '{}'",
                        StringView{set.column}.substr(0, 256), StringView{resource.name}.substr(0, 256));
                    append_tables(resource.name, set.column, resource.active, resource.base);
                }
            }
            std::ranges::sort(row.resources, {}, resource_key);
            require_with_context(std::ranges::adjacent_find(row.resources, [](const auto& a, const auto& b) {
                return resource_key(a) == resource_key(b);
            }) == row.resources.end(),
                "Duplicate data source identity");
        }
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::describe_config_sources(std::span<const ConfigSourceSelection> input,
    std::vector<DataSourceDescription>& output, std::string& error) const
{
    ERRARE("[smalls/config-sources] configs {} limit {}", input.size(), data_sources_configs_limit);
    try {
        ERRARE("[smalls/config-sources] cache cleared by '{}' first evicted module '{}'",
            StringView{config_sources_invalidated_path_}.substr(0, 256), StringView{script_sources_evicted_module_}.substr(0, 256));
        require_with_context(config_sources_invalidated_path_.empty(), "Config sources require a fresh Runtime after cache clear");
        require_with_context(script_sources_evicted_module_.empty(), "Config sources require a fresh Runtime after module eviction");
        require_with_context(input.size() <= data_sources_configs_limit, "Config source batch exceeds 128 selections");
        std::vector<DataSourceDescription> staged;
        Budget budget;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& selection = input[i];
            ERRARE("[smalls/config-sources] selection {} path '{}' type {}", i, selection.path.substr(0, 256), selection.type.value);
            budget.name(selection.path, true);
            const auto key = std::make_pair(normalize_module_name(selection.path), selection.type);
            const auto cached = config_array_cache_.find(key);
            require_with_context(cached != config_array_cache_.end(), "Config array is not loaded");
            const auto recorded = config_source_cache_.find(key);
            require_with_context(recorded != config_source_cache_.end(), "Config array has no source record");
            const auto& source = recorded->second;
            require_with_context(source.array == cached->second && heap_.try_get_header(source.array), "Config source array is stale");
            require_with_context(source.error.empty(), source.error);
            const auto* type = get_type(selection.type);
            require_with_context(type && type->name.view() == source.description.entry_type, "Config source entry type changed");
            ERRARE("[smalls/config-sources] loaded resource generation {} current {}", source.resource_generation, kernel::resman().generation());
            require_with_context(source.resource_generation == kernel::resman().generation(), "Config sources have a stale resource generation");
            if (source.description.kind == ConfigSourceKind::script) {
                ERRARE("[smalls/config-sources] loaded script registry {} current {}", source.script_resource_generation, resman_.generation());
                require_with_context(source.script_resource_generation == resman_.generation(), "Config sources have a stale script registry generation");
            }
            charge_description(source.description, budget);
            staged.push_back(source.description);
        }
        std::ranges::sort(staged, [](const auto& a, const auto& b) { return std::tie(a.config_path, a.entry_type) < std::tie(b.config_path, b.entry_type); });
        const auto duplicate = std::ranges::adjacent_find(staged, [](const auto& a, const auto& b) { return a.config_path == b.config_path && a.entry_type == b.entry_type; });
        if (duplicate != staged.end()) {
            ERRARE("[smalls/config-sources] duplicate config '{}' type '{}'", StringView{duplicate->config_path}, StringView{duplicate->entry_type});
            require_with_context(false, "Duplicate config source selection");
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::smalls
