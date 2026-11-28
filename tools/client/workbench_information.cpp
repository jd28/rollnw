#include "workbench_information.hpp"

#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
void validate(std::span<const WorkbenchInformationBinding> bindings)
{
    require_with_context(bindings.size() <= 4, "Too many named workbench surface bindings");
    for (const auto& row : bindings) {
        require_with_context(std::ranges::count(bindings, row.surface, &WorkbenchInformationBinding::surface) == 1, "Repeated workbench surface binding");
        ERRARE("[client/workbench] surface {} view '{}'", int(row.surface), std::string_view{row.view});
        require_with_context(row.surface == ObjectWorkbenchSurface::details || row.surface == ObjectWorkbenchSurface::sheet || row.surface == ObjectWorkbenchSurface::classes || row.surface == ObjectWorkbenchSurface::inventory, "Workbench surface has no named consumer");
        require_with_context(!row.view.empty() && row.view.size() <= 256 && row.view.find('\0') == row.view.npos,
            "Workbench information name requires 1..256 bytes without NUL");
        try {
            (void)nlohmann::json(row.view).dump();
        } catch (const std::exception& ex) {
            throw std::runtime_error(error_with_context(ex.what()));
        }
    }
}
} // namespace

bool load_workbench_information_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchInformationBinding>& output, std::string& error)
{
    ERRARE("[client/workbench] load information bindings from '{}'", module);
    error.clear();
    try {
        const auto result = runtime.execute_script(module, "__toolset_information_bindings_v1");
        require_with_context(result.ok(), result.error_message);
        auto* rows = result.value.storage == smalls::ValueStorage::heap
            ? runtime.get_array_typed(result.value.data.hptr)
            : nullptr;
        require_with_context(rows && rows->size() <= 4, "Workbench bindings require at most four supported surfaces");
        const auto* shape = runtime.get_struct_def(rows->element_type());
        require_with_context(shape && shape->field_count == 2, "Workbench binding v1 requires surface and view string fields");
        for (const auto name : {"surface", "view"}) {
            const auto index = shape->field_index(name);
            require_with_context(index < shape->field_count && shape->fields[index].type_id == runtime.string_type(),
                "Workbench binding v1 requires surface and view string fields");
        }
        smalls::Runtime::ScopedRoots roots{runtime, 2};
        roots.add(result.value);
        std::vector<WorkbenchInformationBinding> staged;
        staged.reserve(rows->size());
        for (size_t i = 0; i < rows->size(); ++i) {
            ERRARE("[client/workbench] binding row {}", i);
            smalls::Value row;
            require_with_context(rows->get_value(i, row, runtime)
                    && row.storage == smalls::ValueStorage::heap && row.data.hptr.value,
                "Workbench binding must be a record");
            roots.add(row);
            const auto text = [&](std::string_view field) {
                const auto value = runtime.read_struct_field(row.data.hptr, row.type_id, field);
                require_with_context(value.type_id == runtime.string_type()
                        && value.storage == smalls::ValueStorage::heap && value.data.hptr.value,
                    "Workbench binding fields must be strings");
                const auto source = runtime.get_string_view(value.data.hptr);
                require_with_context(!source.empty() && source.size() <= 256, "Workbench binding field exceeds identifier bounds");
                return std::string{source};
            };
            const auto name = text("surface");
            ERRARE("[client/workbench] declared surface '{}'", std::string_view{name});
            const auto surface = object_workbench_surface_from_name(name);
            require_with_context(surface.has_value(), "Unknown workbench surface");
            staged.push_back({*surface, text("view")});
        }
        validate(staged);
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_workbench_information(std::span<const WorkbenchInformationBinding> bindings,
    ObjectWorkbenchSurface surface, std::span<const ObjectHandle> objects, LanguageID language,
    std::span<NamedInspectionSelection> output, std::string& error)
{
    ERRARE("[client/workbench] select surface {} owners {} output {} language {}",
        int(surface), objects.size(), output.size(), uint32_t(language));
    error.clear();
    try {
        validate(bindings);
        require_with_context(!objects.empty() && objects.size() <= object_inspection_batch_limit && objects.size() == output.size(),
            "Workbench information requires 1..16 owners and matching output capacity");
        const auto binding = std::ranges::find(bindings, surface, &WorkbenchInformationBinding::surface);
        require_with_context(binding != bindings.end(), "Workbench surface has no declared information binding");
        std::vector<NamedInspectionSelection> staged;
        staged.reserve(objects.size());
        for (size_t i = 0; i < objects.size(); ++i) {
            const auto object = objects[i];
            ERRARE("[client/workbench] owner {} index {} view '{}'", object.to_ull(), i, std::string_view{binding->view});
            require_with_context(surface == ObjectWorkbenchSurface::details
                    ? valid_object_inspection_selection({object, ObjectInspectionSurface::details, language})
                    : object.type == (surface == ObjectWorkbenchSurface::inventory ? ObjectType::item : ObjectType::creature),
                "Workbench owner type does not match its surface");
            require_with_context(std::find(objects.begin(), objects.begin() + i, object) == objects.begin() + i,
                "Repeated workbench information owner");
            staged.push_back({object, binding->view, 2, language});
            require_with_context(valid_named_inspection_selection(staged.back()), "Invalid workbench information owner or language");
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
