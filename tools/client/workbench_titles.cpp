#include "workbench_titles.hpp"

#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <nlohmann/json.hpp>

namespace nw::toolset {
namespace {
void identifier(std::string_view name)
{
    require_with_context(!name.empty() && name.size() <= 256 && name.find('\0') == name.npos,
        "Title binding requires bounded names without NUL");
    try {
        (void)nlohmann::json(name).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}

struct TitleSource {
    uint32_t view = 0, offset = 0;
};

TitleSource source(std::span<const WorkbenchTitleBinding> bindings, const server::PropsetManifest& manifest)
{
    require_with_context(bindings.size() == 1, "Selected titles require one installed binding");
    const auto& binding = bindings.front();
    ERRARE("[client/title-binding] source '{}' column '{}' language '{}'", std::string_view{binding.view},
        std::string_view{binding.column}, std::string_view{binding.language});
    identifier(binding.view);
    identifier(binding.column);
    identifier(binding.language);
    std::string error;
    if (!server::validate_propset_manifests({&manifest, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
    const auto found = std::ranges::find(manifest.views, binding.view, &server::PropsetInformationView::name);
    require_with_context(found != manifest.views.end()
            && (found->records.clients & uint8_t(smalls::PropsetClient::toolset)),
        "Title record view is unavailable to the toolset");
    require_with_context(found->records.parameters.size() == 1 && found->records.parameters[0] == binding.language,
        "Title records require the declared language parameter");
    uint32_t offset = 0;
    for (const auto& column : found->records.columns) {
        if (column.name == binding.column) {
            require_with_context(column.type == smalls::DataValueType::string && !column.fixed_array,
                "Title column must be a scalar string");
            return {uint32_t(found - manifest.views.begin() + 1), offset};
        }
        if (column.type == smalls::DataValueType::string || column.type == smalls::DataValueType::resref) { offset += column.extent; }
    }
    throw std::runtime_error(error_with_context("Title column is missing"));
}
} // namespace

bool load_workbench_title_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchTitleBinding>& output, std::string& error)
{
    ERRARE("[client/title-binding] load installed module '{}'", module);
    error.clear();
    try {
        const auto result = runtime.execute_script(module, "__toolset_title_bindings_v1");
        require_with_context(result.ok(), result.error_message);
        require_with_context(result.value.storage == smalls::ValueStorage::heap && result.value.data.hptr.value,
            "Title binding hook must return a typed array");
        smalls::Runtime::ScopedRoots roots{runtime, 2};
        roots.add(result.value);
        const auto* rows = runtime.get_array_typed(result.value.data.hptr);
        require_with_context(rows && rows->size() <= 1, "Title bindings require zero or one row");
        const auto* shape = runtime.get_struct_def(rows->element_type());
        require_with_context(shape && shape->field_count == 3, "Title binding v1 requires three fields");
        for (const auto name : {"view", "column", "language"}) {
            const auto index = shape->field_index(name);
            require_with_context(index < shape->field_count && shape->fields[index].type_id == runtime.string_type(),
                "Title binding v1 field shape mismatch");
        }
        std::vector<WorkbenchTitleBinding> staged;
        for (size_t i = 0; i < rows->size(); ++i) {
            ERRARE("[client/title-binding] declaration row {}", i);
            smalls::Value row;
            require_with_context(rows->get_value(i, row, runtime) && row.storage == smalls::ValueStorage::heap && row.data.hptr.value,
                "Title binding row must be a record");
            roots.add(row);
            const auto text = [&](std::string_view name) {
                const auto value = runtime.read_struct_field(row.data.hptr, row.type_id, name);
                require_with_context(value.type_id == runtime.string_type() && value.storage == smalls::ValueStorage::heap && value.data.hptr.value,
                    "Title binding name must be a string");
                const auto view = runtime.get_string_view(value.data.hptr);
                identifier(view);
                return std::string{view};
            };
            staged.push_back({text("view"), text("column"), text("language")});
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_workbench_titles(std::span<const WorkbenchTitleBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    LanguageID language, std::span<server::InformationRecordSelection> output, std::string& error)
{
    ERRARE("[client/titles] select world {} schema {} owners {} language {}", manifest.world, manifest.generation, owners.size(), uint32_t(language));
    error.clear();
    try {
        require_with_context(!owners.empty() && owners.size() <= server::propset_baseline_batch_limit && output.size() == owners.size(),
            "Titles require 1..16 owners and equal output size");
        require_with_context(!Language::to_string(language).empty(), "Unsupported title language");
        const auto selected = source(bindings, manifest);
        std::vector<server::InformationRecordSelection> staged;
        staged.reserve(owners.size());
        for (const auto owner : owners) {
            staged.push_back({owner, selected.view, uint8_t(smalls::PropsetClient::toolset), {int32_t(language)}});
        }
        if (!server::validate_record_selections(manifest, staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_titles(std::span<const WorkbenchTitleBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, std::span<std::string> output, std::string& error)
{
    ERRARE("[client/titles] receive world {} sequence {} schema {} results {}", input.context.world,
        input.context.sequence, input.generation, input.results.size());
    error.clear();
    try {
        const auto selected = source(bindings, manifest);
        require_with_context(output.size() == request.records.size(), "Title output size differs from selected owners");
        if (!server::validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<std::string> staged;
        staged.reserve(input.results.size());
        for (const auto& row : input.results) {
            ERRARE("[client/titles] owner {} view {} rows {}", row.selection.owner.to_ull(), row.selection.view, row.total);
            require_with_context(row.selection.view == selected.view && row.selection.client == uint8_t(smalls::PropsetClient::toolset)
                    && row.selection.arguments.size() == 1
                    && !Language::to_string(static_cast<LanguageID>(row.selection.arguments[0])).empty(),
                "Title selection does not match the installed binding or language");
            require_with_context(row.total == 1 && row.pages.size() == 1, "Title result requires exactly one row");
            staged.push_back(row.pages[0].strings[selected.offset]);
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
