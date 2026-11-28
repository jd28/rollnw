#include "workbench_catalogues.hpp"

#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
using namespace server;

void identifier(std::string_view value)
{
    require_with_context(!value.empty() && value.size() <= 256 && value.find('\0') == value.npos,
        "Catalogue binding names require 1..256 bytes without NUL");
    try {
        (void)nlohmann::json(value).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}

void validate(std::span<const WorkbenchCatalogueBinding> bindings)
{
    require_with_context(bindings.size() <= 1, "Only one catalogue workbench surface is supported");
    for (const auto& binding : bindings) {
        ERRARE("[client/catalogue-binding] surface {} view '{}' catalogue '{}' label '{}'", int(binding.surface),
            std::string_view{binding.view}, std::string_view{binding.catalogue}, std::string_view{binding.label_strref});
        require_with_context(binding.surface == ObjectWorkbenchSurface::feats, "Workbench surface has no catalogue consumer");
        identifier(binding.view);
        identifier(binding.catalogue);
        identifier(binding.label_strref);
    }
}
} // namespace

bool load_workbench_catalogue_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchCatalogueBinding>& output, std::string& error)
{
    ERRARE("[client/catalogue-binding] load UI module '{}'", module);
    try {
        const auto result = runtime.execute_script(module, "__toolset_catalogue_bindings_v1");
        require_with_context(result.ok(), result.error_message);
        auto* rows = result.value.storage == smalls::ValueStorage::heap ? runtime.get_array_typed(result.value.data.hptr) : nullptr;
        require_with_context(rows && rows->size() <= 1, "Catalogue bindings require zero or one supported surface");
        const auto* shape = runtime.get_struct_def(rows->element_type());
        require_with_context(shape && shape->field_count == 4, "Catalogue binding v1 requires four string fields");
        for (const auto name : {"surface", "view", "catalogue", "label_strref"}) {
            const auto index = shape->field_index(name);
            require_with_context(index < shape->field_count && shape->fields[index].type_id == runtime.string_type(),
                "Catalogue binding v1 requires surface/view/catalogue/label_strref strings");
        }
        smalls::Runtime::ScopedRoots roots{runtime, 2};
        roots.add(result.value);
        std::vector<WorkbenchCatalogueBinding> staged;
        for (size_t i = 0; i < rows->size(); ++i) {
            smalls::Value row;
            require_with_context(rows->get_value(i, row, runtime) && row.storage == smalls::ValueStorage::heap && row.data.hptr.value,
                "Catalogue binding must be a record");
            roots.add(row);
            const auto text = [&](std::string_view name) {
                const auto value = runtime.read_struct_field(row.data.hptr, row.type_id, name);
                require_with_context(value.type_id == runtime.string_type() && value.storage == smalls::ValueStorage::heap && value.data.hptr.value,
                    "Catalogue binding field must be a string");
                const auto borrowed = runtime.get_string_view(value.data.hptr);
                identifier(borrowed);
                return std::string{borrowed};
            };
            const auto surface = object_workbench_surface_from_name(text("surface"));
            require_with_context(surface.has_value(), "Unknown catalogue workbench surface");
            staged.push_back({*surface, text("view"), text("catalogue"), text("label_strref")});
        }
        validate(staged);
        error.clear();
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_workbench_catalogues(std::span<const WorkbenchCatalogueBinding> bindings,
    const PropsetManifest& fields, const RuleCatalogueManifestView& rules,
    std::span<WorkbenchCatalogueSelection> output, std::string& error)
{
    ERRARE("[client/catalogue-binding] select world {} schema {} rules {} bindings {} output {}",
        fields.world, fields.generation, rules.generation, bindings.size(), output.size());
    try {
        validate(bindings);
        require_with_context(bindings.size() == output.size(), "Catalogue selection output capacity mismatch");
        if (!validate_propset_manifests({&fields, 1}, error) || !validate_rule_catalogue_manifests({&rules, 1}, error)) { return false; }
        require_with_context(fields.world == rules.context.world, "Catalogue and field worlds do not match");
        WorkbenchCatalogueSelection staged;
        for (const auto& binding : bindings) {
            ERRARE("[client/catalogue-binding] view '{}' catalogue '{}' label '{}'", std::string_view{binding.view},
                std::string_view{binding.catalogue}, std::string_view{binding.label_strref});
            const auto view = std::ranges::find(fields.views, binding.view, &PropsetInformationView::name);
            require_with_context(view != fields.views.end(), "Declared assignment view is unavailable");
            for (const auto& member : view->fields) {
                if (!(uint8_t(member.clients) & uint8_t(smalls::PropsetClient::toolset))) { continue; }
                require_with_context(!staged.field, "Catalogue consumer requires exactly one assignment field");
                const auto& schema = fields.schemas[member.schema - 1];
                const auto& field = schema.fields[member.field - 1];
                require_with_context((schema.object_type == ObjectType::creature || schema.object_type == ObjectType::invalid)
                        && field.primitive == smalls::PropsetPrimitive::integer && field.shape == smalls::PropsetFieldShape::dynamic_array,
                    "Catalogue assignments require a Creature integer array");
                staged.schema = member.schema;
                staged.field = member.field;
            }
            require_with_context(staged.field, "Assignment view has no toolset field");
            const auto catalogue = std::ranges::find_if(rules.catalogues, [&](const auto& row) {
                return row.name == binding.catalogue && row.language == LanguageID::invalid;
            });
            require_with_context(catalogue != rules.catalogues.end() && (uint8_t(catalogue->clients) & uint8_t(smalls::PropsetClient::toolset)),
                "Declared language-independent toolset catalogue is unavailable");
            const auto label = std::ranges::find(catalogue->columns, binding.label_strref, &smalls::RecordColumn::name);
            require_with_context(label != catalogue->columns.end() && label->type == smalls::DataValueType::integer && !label->fixed_array,
                "Catalogue label must be an integer string reference");
            staged.view = static_cast<uint32_t>(view - fields.views.begin()) + 1;
            staged.catalogue = static_cast<uint32_t>(catalogue - rules.catalogues.begin()) + 1;
            staged.label_column = static_cast<uint32_t>(label - catalogue->columns.begin());
        }
        if (!output.empty()) { output.front() = staged; }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_catalogue_feats(const WorkbenchCatalogueBinding& binding,
    const PropsetManifest& fields, const RuleCatalogueCache& rules,
    ObjectHandle owner, std::span<const PropsetBaseline> input,
    std::string_view query, CreatureFeatViewSnapshot& output, std::string& error)
{
    ERRARE("[client/catalogue-feats] owner {} batches {} world {} schema {} rules {}", owner.to_ull(), input.size(),
        fields.world, fields.generation, rules.manifest().generation);
    try {
        WorkbenchCatalogueSelection selected;
        if (!select_workbench_catalogues({&binding, 1}, fields, rules.manifest(), {&selected, 1}, error)) { return false; }
        require_with_context(rules.complete(selected.catalogue), "Feat catalogue is incomplete");
        require_with_context(!input.empty() && input.size() <= smalls::propset_snapshot_array_limit / smalls::propset_snapshot_page_limit,
            "Assignment batches require complete bounded input");
        std::vector<uint32_t> assigned;
        uint32_t total = 0;
        bool first = true;
        for (const auto& batch : input) {
            ERRARE("[client/catalogue-feats] state world {} schema {} sequence {} rules {} expected sequence {} rules {}",
                batch.world, batch.generation, batch.source_sequence, batch.catalogue_generation,
                input.front().source_sequence, rules.manifest().generation);
            require_with_context(batch.world == fields.world && batch.generation == fields.generation
                    && batch.source_sequence == input.front().source_sequence && batch.catalogue_generation == rules.manifest().generation,
                "Assignment provenance does not match the catalogue and object sequence");
            require_with_context(!batch.fields.empty() && batch.fields.size() <= smalls::propset_snapshot_fields_limit,
                "Assignment batch requires bounded field pages");
            PropsetCaptureRequest request{batch.world, batch.generation, batch.source_sequence, {}};
            for (const auto& field : batch.fields) {
                request.fields.push_back({{owner, selected.schema, selected.field}, field.first, smalls::propset_snapshot_page_limit});
            }
            if (!validate_propset_baselines(fields, {&request, 1}, {&batch, 1}, error)) { return false; }
            for (const auto& field : batch.fields) {
                ERRARE("[client/catalogue-feats] field {} first {} count {} total {} accumulated {}",
                    selected.field, field.first, field.count, field.total, assigned.size());
                require_with_context(field.present && field.first == assigned.size(), "Assignments are absent, overlapping or incomplete");
                if (first) {
                    total = field.total;
                    assigned.reserve(total);
                    first = false;
                }
                require_with_context(field.total == total && (field.count || (input.size() == 1 && batch.fields.size() == 1 && total == 0)),
                    "Assignment totals changed or empty pages repeat");
                for (auto key : std::span{batch.integers}.subspan(field.offset, field.count)) {
                    require_with_context(key >= 0, "Feats widget requires nonnegative assignment keys");
                    assigned.push_back(static_cast<uint32_t>(key));
                }
            }
        }
        require_with_context(assigned.size() == total, "Assignment pages do not cover the complete list");
        std::ranges::sort(assigned);
        require_with_context(std::ranges::adjacent_find(assigned) == assigned.end(), "Repeated assigned catalogue keys");
        const auto& catalogue = rules.manifest().catalogues[selected.catalogue - 1];
        std::vector<CreatureFeatDefinition> definitions;
        definitions.reserve(catalogue.total);
        const uint32_t pages = std::max(1u, (catalogue.total + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit);
        for (uint32_t i = 0; i < pages; ++i) {
            const RuleCatalogueRequest request{fields.world, rules.manifest().generation, selected.catalogue, i};
            smalls::RecordPage page;
            if (!read_cached_rule_catalogue_pages(rules, {&request, 1}, {&page, 1}, error)) { return false; }
            for (uint32_t j = 0; j < page.count; ++j) {
                definitions.push_back({page.integers[page.columns.front().offset + j], page.integers[page.columns[selected.label_column].offset + j]});
            }
        }
        std::ranges::sort(definitions, {}, &CreatureFeatDefinition::id);
        for (auto id : assigned) {
            ERRARE("[client/catalogue-feats] assigned key {} catalogue '{}'", id, std::string_view{binding.catalogue});
            require_with_context(std::ranges::binary_search(definitions, static_cast<int32_t>(id), {}, &CreatureFeatDefinition::id),
                "Assigned key is missing from the complete catalogue");
        }
        return build_creature_feat_rows(definitions, assigned, owner, query, true, output, error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
