#include "workbench_preview_records.hpp"

#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <nlohmann/json.hpp>

namespace nw::toolset {
namespace {
using namespace server;
using smalls::DataValueType;
constexpr std::array<std::string_view, 4> roles{"setup", "models", "lights", "entries"};
void text(std::string_view value, size_t limit, bool empty = false)
{
    require_with_context((empty || !value.empty()) && value.size() <= limit && value.find('\0') == value.npos,
        "Preview record name is empty, oversized or contains NUL");
    try {
        (void)nlohmann::json(value).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}
void validate(std::span<const PreviewRecordBinding> bindings, std::span<const PreviewRecordShape> shapes)
{
    require_with_context(!shapes.empty() && shapes.size() <= roles.size(), "Preview records require one to four consumer shapes");
    for (const auto& shape : shapes) {
        require_with_context(!shape.columns.empty() && shape.columns.size() <= PreviewRecordSource{}.columns.size() && shape.parameters <= 1, "Invalid preview consumer shape");
        for (const auto& column : shape.columns) {
            require_with_context(column.extent >= 1 && column.extent <= 10
                    && (column.type == DataValueType::integer || column.type == DataValueType::floating
                        || column.type == DataValueType::boolean || column.type == DataValueType::resref
                        || column.type == DataValueType::string || column.type == DataValueType::object),
                "Invalid preview consumer column type or extent");
        }
    }
    require_with_context(bindings.empty() || bindings.size() == shapes.size(), "Preview binding count differs from consumer shapes");
    std::array<bool, roles.size()> seen{};
    for (const auto& binding : bindings) {
        const auto role = size_t(binding.role);
        ERRARE("[client/preview-binding] role {} source '{}'", role, std::string_view{binding.source});
        require_with_context(role < shapes.size() && !seen[role], "Unknown or repeated preview record role");
        seen[role] = true;
        text(binding.source, 256);
        require_with_context(binding.columns.size() == shapes[role].columns.size(), "Preview record column count differs from consumer shape");
        for (size_t i = 0; i < binding.columns.size(); ++i) {
            text(binding.columns[i], 256);
            require_with_context(std::find(binding.columns.begin(), binding.columns.begin() + i, binding.columns[i]) == binding.columns.begin() + i,
                "Repeated preview record column name");
        }
    }
    for (size_t i = 0; i < bindings.size(); ++i) {
        require_with_context(std::none_of(bindings.begin(), bindings.begin() + i,
                                 [&](const auto& prior) { return prior.source == bindings[i].source; }),
            "Preview record roles require distinct sources");
    }
}
} // namespace

bool load_preview_record_bindings(smalls::Runtime& runtime, std::string_view module,
    std::string_view hook, std::span<const PreviewRecordShape> shapes,
    std::vector<PreviewRecordBinding>& output, std::string& error)
{
    ERRARE("[client/preview-binding] load module '{}'", module);
    try {
        validate({}, shapes);
        const auto result = runtime.execute_script(module, hook);
        require_with_context(result.ok(), result.error_message);
        require_with_context(result.value.storage == smalls::ValueStorage::heap && result.value.data.hptr.value, "Preview record hook requires a typed array");
        smalls::Runtime::ScopedRoots roots{runtime, 4};
        roots.add(result.value);
        const auto* rows = runtime.get_array_typed(result.value.data.hptr);
        require_with_context(rows && (rows->size() == 0 || rows->size() == shapes.size()), "Preview binding count differs from consumer shapes");
        const auto* shape = runtime.get_struct_def(rows->element_type());
        require_with_context(shape && shape->field_count == 3, "Preview record binding v1 requires three fields");
        for (const auto name : {"role", "source", "columns"}) {
            const auto index = shape->field_index(name);
            const auto type = std::string_view{name} == "columns" ? runtime.type_id("array!(string)", false) : runtime.string_type();
            require_with_context(index < shape->field_count && shape->fields[index].type_id == type, "Preview record binding field shape mismatch");
        }
        const auto read_text = [&](const smalls::Value& value) {
            require_with_context(value.type_id == runtime.string_type() && value.storage == smalls::ValueStorage::heap && value.data.hptr.value, "Preview record name must be a string");
            const auto name = runtime.get_string_view(value.data.hptr);
            text(name, 256);
            return std::string{name};
        };
        std::vector<PreviewRecordBinding> staged;
        for (size_t i = 0; i < rows->size(); ++i) {
            smalls::Value row;
            require_with_context(rows->get_value(i, row, runtime) && row.storage == smalls::ValueStorage::heap && row.data.hptr.value, "Preview record binding row is unavailable");
            roots.add(row);
            const auto field = [&](std::string_view name) { return runtime.read_struct_field(row.data.hptr, row.type_id, name); };
            const auto role = read_text(field("role"));
            const auto found = std::ranges::find(roles, role);
            require_with_context(found != roles.end(), "Unknown preview record binding role");
            PreviewRecordBinding binding{PreviewRecordRole(found - roles.begin()), read_text(field("source")), {}};
            require_with_context(size_t(binding.role) < shapes.size(), "Preview role is unavailable in consumer shapes");
            const auto value = field("columns");
            require_with_context(value.storage == smalls::ValueStorage::heap && value.data.hptr.value, "Preview record columns must be an array");
            const auto* columns = runtime.get_array_typed(value.data.hptr);
            require_with_context(columns && columns->size() == shapes[size_t(binding.role)].columns.size() && columns->element_type() == runtime.string_type(), "Preview record binding column count differs from consumer shape");
            binding.columns.resize(columns->size());
            for (size_t j = 0; j < columns->size(); ++j) {
                smalls::Value item;
                require_with_context(columns->get_value(j, item, runtime), "Preview record column name is unavailable");
                binding.columns[j] = read_text(item);
            }
            staged.push_back(std::move(binding));
        }
        validate(staged, shapes);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool resolve_preview_record_sources(std::span<const PreviewRecordBinding> bindings, const PropsetManifest& manifest,
    std::span<const PreviewRecordShape> shapes, std::span<PreviewRecordSource> output, std::string& error)
{
    ERRARE("[client/preview-binding] resolve world {} generation {} roles {}", manifest.world, manifest.generation, bindings.size());
    try {
        validate(bindings, shapes);
        require_with_context(bindings.size() == shapes.size() && output.size() == shapes.size(), "Preview binding or output capacity differs from consumer shapes");
        if (!validate_propset_manifests({&manifest, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
        std::array<PreviewRecordSource, roles.size()> result;
        for (const auto& binding : bindings) {
            const auto role = size_t(binding.role);
            const auto found = std::ranges::find(manifest.views, binding.source, &PropsetInformationView::name);
            ERRARE("[client/preview-binding] source '{}'", std::string_view{binding.source});
            require_with_context(found != manifest.views.end() && (found->records.clients & uint8_t(smalls::PropsetClient::toolset)),
                "Preview record source is unavailable to the toolset");
            require_with_context(found->records.parameters.size() == shapes[role].parameters, "Preview source argument count differs from consumer shape");
            result[role].view = uint32_t(found - manifest.views.begin() + 1);
            const auto columns = shapes[role].columns;
            for (size_t i = 0; i < columns.size(); ++i) {
                const auto extent = columns[i].extent;
                const auto type = columns[i].type;
                ERRARE("[client/preview-binding] column '{}' type {} extent {}", std::string_view{binding.columns[i]}, int(type), extent);
                uint32_t offset = 0;
                bool matched = false;
                for (const auto& column : found->records.columns) {
                    if (column.name == binding.columns[i]) {
                        require_with_context(column.type == type && column.extent == extent && column.fixed_array == (extent > 1),
                            "Preview record column type or extent differs from installed binding");
                        matched = true;
                        break;
                    }
                    const bool text_pool = (type == DataValueType::resref || type == DataValueType::string)
                        && (column.type == DataValueType::resref || column.type == DataValueType::string);
                    if (column.type == type || text_pool) { offset += column.extent; }
                }
                require_with_context(matched, "Preview record column is missing");
                result[role].columns[i] = offset;
            }
        }
        std::copy_n(result.begin(), shapes.size(), output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
