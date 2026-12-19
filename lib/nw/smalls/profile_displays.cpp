#include "runtime.hpp"

#include "../kernel/Strings.hpp"
#include "../objects/AreaTileFields.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/ObjectText.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"
#include "Bytecode.hpp"
#include "PropsetPool.hpp"
#include "record_snapshot.hpp"

#include <absl/container/flat_hash_set.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tuple>

namespace nw::smalls {
namespace {
// Budget owned declarations, including spare vector/string capacity. VM schema
// storage and the final semantic validator's temporary indices are separate.
template <typename Row>
void reserve_reflected_assignments(std::vector<Row>& rows, size_t additional, size_t& bytes)
{
    require_with_context(additional <= propset_bindings_fields_limit - rows.size(), "Assignments exceed 4096 fields");
    const auto strings = bytes - rows.capacity() * sizeof(Row);
    const auto total = rows.size() + additional;
    require_with_context(total <= (propset_views_bytes_limit - strings) / sizeof(Row), "Assignment metadata exceeds 1 MiB");
    rows.reserve(total);
    require_with_context(rows.capacity() <= (propset_views_bytes_limit - strings) / sizeof(Row), "Assignment metadata exceeds 1 MiB");
    bytes = strings + rows.capacity() * sizeof(Row);
}

std::string copy_assignment_identifier(StringView source, size_t& bytes)
{
    require_with_context(!source.empty() && source.size() <= 256, "Assignment identifiers require 1..256 bytes");
    require_with_context(source.size() < propset_views_bytes_limit - bytes, "Assignment metadata exceeds 1 MiB");
    std::string result{source};
    require_with_context(result.capacity() < propset_views_bytes_limit - bytes, "Assignment metadata exceeds 1 MiB");
    bytes += result.capacity() + 1;
    return result;
}

// Walk only the selected profile's schema module. Imported profiles must never
// silently contribute authoring eligibility to this profile.
template <typename Emit>
void visit_profile_fields(Runtime& runtime, Emit emit)
{
    const auto& profile = kernel::config().profile();
    if (!profile) { return; }
    const auto prefix = *profile + ".propsets.";
    for (const auto& type : runtime.type_table_.types_) {
        const auto name = type.name.view();
        if (!name.starts_with(prefix) || name.substr(prefix.size()).find('.') != StringView::npos
            || type.type_kind != TK_struct
            || !type.type_params[0].is<StructID>()) { continue; }
        const auto* definition = runtime.type_table_.get(type.type_params[0].as<StructID>());
        if (!definition || !definition->is_propset) { continue; }
        for (uint32_t i = 0; i < definition->field_count; ++i) {
            const auto& member = definition->fields[i];
            ERRARE("[profile/assignments] reflected field '{}.{}'", name, member.name.view());
            emit(name, member);
        }
    }
}

constexpr size_t display_limit = 4096;
constexpr size_t display_bytes_limit = 16 * 1024 * 1024;
void check_handles(std::span<const ObjectHandle> input, ObjectType type)
{
    require_with_context(input.size() <= display_limit, "Profile display batch exceeds limit");
    std::vector<uint64_t> keys;
    keys.reserve(input.size());
    for (const auto object : input) {
        require_with_context((type == ObjectType::invalid || object.type == type) && kernel::objects().valid(object), "Invalid profile display handle");
        keys.push_back(object.to_ull());
    }
    std::ranges::sort(keys);
    require_with_context(std::ranges::adjacent_find(keys) == keys.end(), "Repeated profile display handle");
}
Value objects_array(Runtime& rt, std::span<const ObjectHandle> input, Runtime::ScopedRoots& roots)
{
    const auto pointer = rt.create_array_typed(rt.object_type(), input.size());
    auto* array = rt.get_array_typed(pointer);
    require_with_context(array != nullptr, "Cannot allocate profile display input");
    const auto value = Value::make_heap(pointer, rt.type_id("array!(object)", false));
    roots.add(value);
    for (const auto handle : input) {
        array->append_value(Value::make_object(handle), rt);
    }
    return value;
}
Value run(Runtime& rt, BytecodeModule* module, const CompiledFunction* hook,
    const Vector<Value>& arguments, size_t count, Runtime::ScopedRoots& roots)
{
    require_with_context(module && hook, "Selected profile does not provide the requested display hook");
    // Bounded owner-thread projection. Trusted profile code supplies policy;
    // inspection may refresh derived caches, but never changes authored data.
    auto result = rt.execute_compiled(module, hook, arguments, 10'000'000);
    if (!result.ok()) { throw std::runtime_error(error_with_context(result.error_message)); }
    require_with_context(result.value.type_id == hook->return_type && result.value.storage == ValueStorage::heap
            && result.value.data.hptr.value != 0,
        "Profile display returned the wrong type");
    roots.add(result.value);
    const auto produced = rt.array_size(result.value.data.hptr);
    ERRARE("[profile/display] produced rows {} expected {}", produced, count);
    require_with_context(produced == count, "Profile display returned the wrong row count");
    return result.value;
}
Value element(Runtime& rt, const Value& array, size_t i)
{
    Value result;
    require_with_context(rt.array_get(array.data.hptr, static_cast<uint32_t>(i), result), "Profile display row is unavailable");
    return result;
}
Value field(Runtime& rt, const Value& row, StringView name, TypeID type)
{
    const auto* definition = rt.get_struct_def(row.type_id);
    require_with_context(definition != nullptr, "Profile display row is not a struct");
    const auto index = definition->field_index(name);
    require_with_context(index < definition->field_count, "Profile display field is missing");
    auto value = rt.read_struct_value_field(row, definition, index);
    require_with_context(value.type_id == type, "Invalid profile display field type");
    return value;
}
template <typename Output, typename Read>
bool project(Runtime& rt, BytecodeModule* module, const CompiledFunction* hook, ObjectType type,
    std::span<const ObjectHandle> input, std::span<Output> output, String& error, Read read)
{
    error.clear();
    try {
        require_with_context(input.size() == output.size(), "Profile display capacity mismatch");
        check_handles(input, type);
        if (input.empty()) { return true; }
        Runtime::ScopedRoots roots{rt, 2};
        const auto objects = objects_array(rt, input, roots);
        const auto values = run(rt, module, hook, {objects}, input.size(), roots);
        std::vector<Output> staged(input.size());
        size_t bytes = staged.size() * sizeof(Output);
        for (size_t i = 0; i < input.size(); ++i) {
            read(element(rt, values, i), staged[i], bytes);
        }
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}
template <typename Input, typename Read>
Value column(Runtime& rt, std::span<const Input> input, TypeID type, Runtime::ScopedRoots& roots, Read read)
{
    const auto pointer = rt.create_array_typed(type, input.size());
    auto value = Value::make_heap(pointer, rt.type_id(type == rt.int_type() ? "array!(int)" : type == rt.float_type() ? "array!(float)"
                                                   : type == rt.string_type()                                         ? "array!(string)"
                                                                                                                      : "array!(bool)",
                                               false));
    roots.add(value);
    auto* array = rt.get_array_typed(pointer);
    require_with_context(array != nullptr, "Cannot allocate profile display column");
    for (const auto& row : input) {
        array->append_value(read(row), rt);
    }
    return value;
}
void inspection_rows(Runtime& rt, const Value& values, size_t i,
    std::vector<ObjectInspectionRow>& output, size_t& bytes)
{
    const auto account = [&](size_t count, size_t width) {
        require_with_context(count <= (object_inspection_bytes_limit - bytes) / width, "Inspection storage exceeds limit");
        bytes += count * width;
    };
    const auto rows = field(rt, element(rt, values, i), "rows", rt.type_id("array!(core.inspection.Row)", false));
    require_with_context(rows.storage == ValueStorage::heap && rows.data.hptr.value != 0, "Invalid inspection rows");
    const auto count = rt.array_size(rows.data.hptr);
    require_with_context(count <= object_inspection_rows_limit, "Inspection row count exceeds limit");
    account(count, sizeof(ObjectInspectionRow));
    output.resize(count);
    for (size_t j = 0; j < count; ++j) {
        const auto row = element(rt, rows, j);
        const std::array names{"group", "label", "value"};
        const std::array destinations{&output[j].group, &output[j].label, &output[j].value};
        for (size_t k = 0; k < names.size(); ++k) {
            const auto value = field(rt, row, names[k], rt.string_type());
            require_with_context(value.storage == ValueStorage::heap && value.data.hptr.value != 0, "Invalid inspection text");
            const auto text = rt.get_string_view(value.data.hptr);
            require_with_context(text.size() <= object_inspection_text_limit, "Inspection text exceeds limit");
            account(text.size() + 1, 1);
            *destinations[k] = text;
        }
    }
}
} // namespace

bool Runtime::profile_preview_resources(std::span<const ObjectHandle> input,
    std::span<ProfilePreviewResources> output, String& error)
{
    ERRARE("[profile/previews] owners {} output {} limit {}", input.size(), output.size(), profile_preview_owner_limit);
    try {
        require_with_context(input.size() == output.size() && input.size() <= profile_preview_owner_limit,
            "Profile preview batch capacity mismatch or owner limit exceeded");
        std::array<uint64_t, profile_preview_owner_limit> identities{};
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[profile/previews] selection {} owner {}", i, input[i].to_ull());
            require_with_context(kernel::objects().valid(input[i]), "Stale profile preview owner");
            identities[i] = input[i].to_ull();
        }
        const auto end = identities.begin() + input.size();
        std::sort(identities.begin(), end);
        const auto duplicate = std::adjacent_find(identities.begin(), end);
        if (duplicate != end) { require_with_context(false, fmt::format("Repeated profile preview owner {}", *duplicate)); }
        std::vector<ProfilePreviewResources> staged(input.size());
        if (!input.empty() && profile_preview_resources_hook_) {
            ScopedRoots roots{*this, 2};
            const auto values = run(*this, profile_hook_module_, profile_preview_resources_hook_,
                {objects_array(*this, input, roots)}, input.size(), roots);
            size_t bytes = staged.capacity() * sizeof(ProfilePreviewResources);
            const auto account = [&](size_t count, size_t width = 1) {
                ERRARE("[profile/previews] bytes {} count {} width {} limit {}", bytes, count, width, profile_preview_bytes_limit);
                require_with_context(count <= (profile_preview_bytes_limit - bytes) / width, "Profile preview metadata exceeds 1 MiB");
                bytes += count * width;
            };
            const auto text = [&](std::string_view value, size_t limit) {
                ERRARE("[profile/previews] text bytes {} limit {}", value.size(), limit);
                require_with_context(value.size() <= limit && value.find('\0') == value.npos, "Invalid profile preview text length or NUL");
                try {
                    (void)nlohmann::json(value).dump();
                } catch (const std::exception& ex) {
                    throw std::runtime_error(error_with_context(ex.what()));
                }
                account(value.size() + 1);
            };
            const auto resource_type = type_id("core.types.Resource", false);
            const auto resource_array_type = type_id("array!(core.types.Resource)", false);
            for (size_t i = 0; i < input.size(); ++i) {
                ERRARE("[profile/previews] selection {} owner {}", i, input[i].to_ull());
                const auto row = element(*this, values, i);
                const auto total = field(*this, row, "total", int_type()).data.ival;
                const auto references = field(*this, row, "resources", resource_array_type);
                const auto diagnostic = field(*this, row, "diagnostic", string_type());
                require_with_context(total >= 0 && references.storage == ValueStorage::heap && references.data.hptr.value
                        && diagnostic.storage == ValueStorage::heap && diagnostic.data.hptr.value,
                    "Invalid profile preview total, resource array or diagnostic");
                const auto count = array_size(references.data.hptr);
                ERRARE("[profile/previews] total {} prefix {} limit {}", total, count, profile_preview_resource_limit);
                require_with_context(count == std::min(size_t(total), profile_preview_resource_limit), "Profile preview resource prefix differs from its total");
                auto& target = staged[i];
                target.total = static_cast<uint32_t>(total);
                const auto message = get_string_view(diagnostic.data.hptr);
                text(message, 16 * 1024);
                target.diagnostic = message;
                account(target.diagnostic.capacity() - message.size());
                account(count, sizeof(Resource));
                target.resources.reserve(count);
                account(target.resources.capacity() - count, sizeof(Resource));
                for (size_t j = 0; j < count; ++j) {
                    ERRARE("[profile/previews] resource row {}", j);
                    const auto value = element(*this, references, j);
                    require_with_context(value.type_id == resource_type, "Profile preview row has the wrong resource type");
                    const auto* resource = static_cast<const Resource*>(get_value_data_ptr(value));
                    require_with_context(resource != nullptr, "Profile preview resource value is unavailable");
                    ERRARE("[profile/previews] resource '{}' format {}", resource->resref.view(), int32_t(resource->type));
                    require_with_context(!ResourceType::to_string(resource->type).empty(), "Profile preview resource format is invalid");
                    text(resource->resref.view(), Resref::maximum_size);
                    target.resources.push_back(*resource);
                }
            }
        }
        std::ranges::move(staged, output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_propset_views(std::span<const PropsetViewDefinition> input, std::string& error)
{
    ERRARE("[profile/replication] declarations {} limit {}", input.size(), propset_views_limit);
    try {
        require_with_context(input.size() <= propset_views_limit, "Replication views exceed 256");
        size_t bytes = input.size_bytes(), fields = 0;
        const auto account = [&](size_t count, size_t width = 1) {
            require_with_context(count <= (propset_views_bytes_limit - bytes) / width, "Replication declarations exceed 1 MiB");
            bytes += count * width;
        };
        const auto text = [&](const std::string& value) {
            require_with_context(!value.empty() && value.size() <= 256 && value.find('\0') == value.npos,
                "Replication identifiers require 1..256 bytes without NUL");
            account(value.capacity() + 1);
            try {
                (void)nlohmann::json(value).dump(); // Existing strict UTF-8 validation.
            } catch (const std::exception& ex) {
                throw std::runtime_error(error_with_context(ex.what()));
            }
        };
        std::vector<std::string_view> names;
        for (const auto& view : input) {
            ERRARE("[profile/replication] view '{}' fields {} presentation clients {}", std::string_view{view.name}, view.fields.size(), uint32_t(view.presentation_clients));
            text(view.name);
            require_with_context(view.presentation_clients <= 3, "Invalid presentation audience mask");
            names.push_back(view.name);
            require_with_context((!view.fields.empty() || view.presentation_clients) && view.fields.size() <= propset_bindings_fields_limit - fields,
                "Replication views require fields or presentation and at most 4096 field rows total");
            fields += view.fields.size();
            account(view.fields.capacity(), sizeof(PropsetViewField));
            std::vector<std::pair<std::string_view, std::string_view>> keys;
            for (const auto& field : view.fields) {
                ERRARE("[profile/replication] schema '{}' field '{}' clients {} maximum {}",
                    std::string_view{field.schema}, std::string_view{field.field}, uint32_t(field.clients), field.maximum);
                text(field.schema);
                text(field.field);
                require_with_context(uint32_t(field.clients) >= 1 && uint32_t(field.clients) <= 3,
                    "Replication field clients must be game, toolset or shared");
                require_with_context(field.maximum && field.maximum <= propset_snapshot_array_limit,
                    "Replication maximum must be 1..65536");
                keys.emplace_back(field.schema, field.field);
            }
            std::ranges::sort(keys);
            require_with_context(std::ranges::adjacent_find(keys) == keys.end(), "Repeated field in replication view");
        }
        std::ranges::sort(names);
        require_with_context(std::ranges::adjacent_find(names) == names.end(), "Repeated replication view name");
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_propset_assignments(std::span<const PropsetAssignmentDefinition> input, std::string& error)
{
    ERRARE("[profile/assignments] declarations {} limit {}", input.size(), propset_bindings_fields_limit);
    try {
        require_with_context(input.size() <= propset_bindings_fields_limit, "Propset assignments exceed 4096 fields");
        size_t bytes = input.size_bytes();
        require_with_context(bytes <= propset_views_bytes_limit, "Propset assignments exceed 1 MiB");
        const auto text = [&](const std::string& value) {
            require_with_context(!value.empty() && value.size() <= 256 && value.find('\0') == value.npos,
                "Assignment identifiers require 1..256 bytes without NUL");
            require_with_context(string::valid_utf8(value), "Assignment identifier is not valid UTF-8");
            require_with_context(value.capacity() < propset_views_bytes_limit - bytes, "Propset assignments exceed 1 MiB");
            bytes += value.capacity() + 1;
        };
        std::vector<std::pair<std::string_view, std::string_view>> keys;
        keys.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[profile/assignments] declaration {} schema '{}' field '{}'", i, std::string_view{row.schema}, std::string_view{row.field});
            require_with_context(row.minimum <= row.maximum, "Assignment integer bounds are reversed");
            text(row.schema);
            text(row.field);
            keys.emplace_back(row.schema, row.field);
        }
        std::ranges::sort(keys);
        const auto repeated = std::ranges::adjacent_find(keys);
        if (repeated != keys.end()) {
            ERRARE("[profile/assignments] repeated schema '{}' field '{}'", repeated->first, repeated->second);
            require_with_context(false, "Repeated propset assignment declaration");
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_text_assignments(std::span<const TextAssignmentDefinition> input, std::string& error)
{
    ERRARE("[profile/text-assignments] declarations {} limit {}", input.size(), propset_bindings_fields_limit);
    try {
        require_with_context(input.size() <= propset_bindings_fields_limit, "Text assignments exceed 4096 fields");
        size_t bytes = input.size_bytes();
        require_with_context(bytes <= propset_views_bytes_limit, "Text assignments exceed 1 MiB");
        const auto text = [&](const std::string& value, bool required) {
            require_with_context((!required || !value.empty()) && value.size() <= 256 && value.find('\0') == value.npos
                    && string::valid_utf8(value),
                "Text assignment identifiers require at most 256 UTF-8 bytes without NUL and nonempty required names");
            require_with_context(value.capacity() < propset_views_bytes_limit - bytes, "Text assignments exceed 1 MiB");
            bytes += value.capacity() + 1;
        };
        std::vector<std::string_view> names;
        names.reserve(input.size());
        std::vector<std::tuple<ObjectTextStorage, std::string_view, std::string_view>> destinations;
        destinations.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[profile/text-assignments] declaration {} name '{}' storage {} schema '{}' field '{}'",
                i, std::string_view{row.name}, int(row.storage), std::string_view{row.schema}, std::string_view{row.field});
            require_with_context(row.storage >= ObjectTextStorage::object_name && row.storage <= ObjectTextStorage::module_script,
                "Unknown text assignment storage");
            const bool propset = is_propset_text_storage(row.storage);
            const bool native_named = is_native_named_text_storage(row.storage);
            text(row.name, true);
            text(row.schema, propset);
            text(row.field, propset || native_named);
            require_with_context(propset || row.schema.empty(), "Non-propset text storage forbids schema names");
            require_with_context(propset || native_named || row.field.empty(), "Direct text storage forbids schema and field names");
            if (native_named) {
                uint32_t native_index = 0;
                require_with_context(resolve_native_string_field(row.storage, row.field, native_index),
                    "Unknown native string/ResRef assignment field");
            }
            names.push_back(row.name);
            destinations.emplace_back(row.storage, row.schema, row.field);
        }
        std::ranges::sort(names);
        const auto duplicate = std::ranges::adjacent_find(names);
        if (duplicate != names.end()) {
            ERRARE("[profile/text-assignments] repeated name '{}'", *duplicate);
            require_with_context(false, "Repeated text assignment name");
        }
        std::ranges::sort(destinations);
        require_with_context(std::ranges::adjacent_find(destinations) == destinations.end(),
            "Repeated native text assignment destination");
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_rule_catalogues(std::vector<ProfileCatalogueExport>& exports,
    std::vector<Value>& sources, ScopedRoots& roots, String& error)
{
    ERRARE("[profile/catalogues] read selected profile exports");
    error.clear();
    try {
        require_with_context(roots.runtime_ == this, "Catalogue sources require a root scope for this Runtime");
        std::vector<ProfileCatalogueExport> staged;
        std::vector<Value> values;
        if (profile_rule_catalogues_hook_) {
            auto result = execute_compiled(profile_hook_module_, profile_rule_catalogues_hook_, {}, 10'000'000);
            require_with_context(result.ok(), result.error_message);
            require_with_context(result.value.type_id == profile_rule_catalogues_hook_->return_type
                    && result.value.storage == ValueStorage::heap && result.value.data.hptr.value,
                "Invalid rule catalogue declaration result");
            // Use only the caller's scope: an inner root scope would pop values
            // appended for the caller when it unwinds.
            roots.add(result.value);
            const auto count = array_size(result.value.data.hptr);
            ERRARE("[profile/catalogues] declarations {} limit {}", count, record_snapshot_batch_limit);
            require_with_context(count <= record_snapshot_batch_limit, "Rule catalogue declarations exceed 16");
            staged.resize(count);
            size_t bytes = staged.capacity() * sizeof(ProfileCatalogueExport);
            const auto account = [&](size_t size) {
                ERRARE("[profile/catalogues] metadata bytes {} adding {} limit {}", bytes, size, profile_catalogue_bytes_limit);
                require_with_context(size <= profile_catalogue_bytes_limit - bytes, "Rule catalogue metadata exceeds 1 MiB");
                bytes += size;
            };
            const auto text = [&](const Value& value) {
                require_with_context(value.type_id == string_type() && value.storage == ValueStorage::heap && value.data.hptr.value,
                    "Invalid rule catalogue identifier storage");
                const auto view = get_string_view(value.data.hptr);
                require_with_context(!view.empty() && view.size() <= 256 && view.find('\0') == view.npos,
                    "Rule catalogue identifiers require 1..256 bytes without NUL");
                try {
                    (void)nlohmann::json(view).dump();
                } catch (const std::exception& ex) {
                    throw std::runtime_error(error_with_context(ex.what()));
                }
                std::string owned{view};
                account(owned.capacity() + 1);
                return owned;
            };
            std::array<std::string, record_snapshot_batch_limit> names;
            std::array<const CompiledFunction*, record_snapshot_batch_limit> providers{};
            size_t provider_count = 0;
            for (size_t i = 0; i < count; ++i) {
                ERRARE("[profile/catalogues] declaration {}", i);
                const auto row = element(*this, result.value, i);
                roots.add(row);
                auto& destination = staged[i];
                destination.name = text(field(*this, row, "name", string_type()));
                const auto source = text(field(*this, row, "source", string_type()));
                const auto clients = field(*this, row, "clients", int_type()).data.ival;
                const auto language = field(*this, row, "language", int_type()).data.ival;
                ERRARE("[profile/catalogues] export '{}' source '{}' clients {} language {}",
                    std::string_view{destination.name}, std::string_view{source}, clients, language);
                require_with_context(clients >= 1 && clients <= 3, "Rule catalogue audience must be game, toolset or shared");
                require_with_context(language == -1 || (language >= 0 && !Language::to_string(static_cast<LanguageID>(language)).empty()),
                    "Unknown rule catalogue language");
                destination.clients = static_cast<PropsetClient>(clients);
                destination.language = static_cast<LanguageID>(language);
                for (size_t previous = 0; previous < i; ++previous) {
                    require_with_context(staged[previous].name != destination.name || staged[previous].language != destination.language,
                        "Repeated rule catalogue name/language");
                }
                const auto found = std::find(names.begin(), names.begin() + provider_count, source);
                destination.source = uint32_t(found - names.begin());
                if (destination.source == provider_count) {
                    const auto* provider = profile_hook_module_->get_function(source);
                    require_with_context(provider && provider->param_count == 0 && provider->upvalue_count == 0,
                        "Rule catalogue source requires a zero-argument function in the selected profile module");
                    providers[provider_count] = provider;
                    names[provider_count++] = source;
                }
                const auto* type = get_type(providers[destination.source]->return_type);
                require_with_context(type && type->type_kind == TK_array && type->type_params[0].is<TypeID>(),
                    "Rule catalogue provider must return a typed record array");
                const auto element_type = type->type_params[0].as<TypeID>();
                const auto* record_type = get_type(element_type);
                const auto* definition = get_struct_def(element_type);
                require_with_context(record_type && record_type->type_kind == TK_struct && definition && !definition->is_propset,
                    "Rule catalogue provider requires ordinary records, not object propsets");
                const auto fields = field(*this, row, "fields", type_id("array!(string)", false));
                require_with_context(fields.storage == ValueStorage::heap && fields.data.hptr.value, "Invalid rule catalogue fields array");
                const auto field_count = array_size(fields.data.hptr);
                ERRARE("[profile/catalogues] selected fields {} limit {}", field_count, record_snapshot_fields_limit);
                require_with_context(field_count && field_count <= record_snapshot_fields_limit, "Rule catalogue requires 1..64 selected fields");
                destination.fields.reserve(field_count);
                account(destination.fields.capacity() * sizeof(uint32_t));
                for (size_t j = 0; j < field_count; ++j) {
                    const auto name = text(element(*this, fields, j));
                    ERRARE("[profile/catalogues] source '{}' field {} '{}'", std::string_view{source}, j, std::string_view{name});
                    const auto index = definition->field_index(name);
                    require_with_context(index < definition->field_count, "Rule catalogue field does not exist in its source record");
                    require_with_context(std::ranges::find(destination.fields, index) == destination.fields.end(), "Repeated rule catalogue field");
                    destination.fields.push_back(index);
                }
            }
            values.reserve(provider_count);
            for (size_t i = 0; i < provider_count; ++i) {
                ERRARE("[profile/catalogues] provider {} '{}'", i, std::string_view{names[i]});
                auto produced = execute_compiled(profile_hook_module_, providers[i], {}, 10'000'000);
                require_with_context(produced.ok(), produced.error_message);
                require_with_context(produced.value.type_id == providers[i]->return_type
                        && produced.value.storage == ValueStorage::heap && produced.value.data.hptr.value,
                    "Rule catalogue provider returned invalid array storage");
                roots.add(produced.value);
                const auto* array = resolve_array(produced.value);
                ERRARE("[profile/catalogues] provider array present {} rows {} limit {}",
                    array != nullptr, array ? array->size() : 0, record_snapshot_rows_limit);
                require_with_context(array && array->size() <= record_snapshot_rows_limit,
                    "Rule catalogue provider array is unavailable or exceeds 65536 rows");
                values.push_back(produced.value);
            }
        }
        exports = std::move(staged);
        sources = std::move(values);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

namespace {
std::string record_identifier(Runtime& runtime, const Value& value)
{
    require_with_context(value.type_id == runtime.string_type() && value.storage == ValueStorage::heap && value.data.hptr.value,
        "Invalid record view identifier storage");
    const auto text = runtime.get_string_view(value.data.hptr);
    require_with_context(!text.empty() && text.size() <= 256 && text.find('\0') == text.npos,
        "Record view identifiers require 1..256 bytes without NUL");
    try {
        (void)nlohmann::json(text).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
    return std::string{text};
}

void record_metadata_budget(const std::vector<ProfileRecordView>& rows)
{
    size_t bytes = 0;
    const auto account = [&](size_t count, size_t width = 1) {
        ERRARE("[profile/records] metadata bytes {} adding {} x {} limit {}", bytes, count, width, profile_catalogue_bytes_limit);
        require_with_context(count <= (profile_catalogue_bytes_limit - bytes) / width, "Record view metadata exceeds 1 MiB");
        bytes += count * width;
    };
    account(rows.capacity(), sizeof(ProfileRecordView));
    for (const auto& row : rows) {
        account(row.name.capacity() + 1);
        account(row.source.capacity() + 1);
        account(row.fields.capacity(), sizeof(uint32_t));
        account(row.parameters.capacity(), sizeof(std::string));
        for (const auto& parameter : row.parameters) {
            account(parameter.capacity() + 1);
        }
        account(row.schema.schema.capacity() + 1);
        account(row.schema.columns.capacity(), sizeof(RecordColumn));
        for (const auto& column : row.schema.columns) {
            account(column.name.capacity() + 1);
            account(column.declared_type.capacity() + 1);
            account(column.element_type.capacity() + 1);
        }
    }
}

void check_record_preview(const ProfileRecordSelection& selection, size_t& bytes)
{
    const auto& context = selection.preview;
    ERRARE("[profile/records] preview prepared={} total={} rows={}", context.prepared, context.total, context.rows.size());
    if (!context.prepared) {
        require_with_context(!context.total && context.rows.empty() && context.diagnostic.empty(), "Unprepared preview context contains values");
        return;
    }
    const auto account = [&](size_t count) {
        require_with_context(count <= profile_preview_bytes_limit - bytes, "Record preview context exceeds 1 MiB");
        bytes += count;
    };
    const auto text = [&](std::string_view value, size_t limit) {
        ERRARE("[profile/records] preview text bytes={} limit={}", value.size(), limit);
        require_with_context(value.size() <= limit && value.find('\0') == value.npos, "Invalid preview context text length or NUL");
        try {
            (void)nlohmann::json(value).dump();
        } catch (const std::exception& ex) {
            throw std::runtime_error(error_with_context(ex.what()));
        }
        account(value.size() + 1);
    };
    require_with_context(context.total <= INT32_MAX && context.rows.size() == std::min<size_t>(context.total, profile_preview_resource_limit),
        "Invalid preview context shape");
    account(sizeof(context) + context.rows.size() * sizeof(ProfilePreviewObject));
    text(context.diagnostic, record_snapshot_text_limit);
    std::array<uint64_t, profile_preview_resource_limit> handles;
    size_t count = 0;
    for (size_t i = 0; i < context.rows.size(); ++i) {
        const auto& row = context.rows[i];
        ERRARE("[profile/records] preview row={} object={} resource='{}' format={}",
            i, row.object.to_ull(), row.resource.resref.view(), uint32_t(row.resource.type));
        require_with_context(!ResourceType::to_string(row.resource.type).empty(), "Invalid preview context resource format");
        text(row.resource.resref.view(), Resref::maximum_size);
        text(row.diagnostic, record_snapshot_text_limit);
        if (row.object == ObjectHandle{}) { continue; }
        require_with_context(!row.resource.resref.empty() && row.object != selection.object && kernel::objects().valid(row.object),
            "Invalid, stale or self-owned preview context child");
        handles[count++] = row.object.to_ull();
    }
    const auto end = handles.begin() + count;
    std::sort(handles.begin(), end);
    require_with_context(std::adjacent_find(handles.begin(), end) == end, "Repeated preview context child");
}

Value record_preview_contexts(Runtime& rt, std::span<const ProfilePreviewContext> contexts, Runtime::ScopedRoots& roots)
{
    const auto context_type = rt.type_id("core.preview.Context", false);
    const auto resource_type = rt.type_id("core.types.Resource", false);
    const auto array = [&](TypeID element_type, const char* name, size_t capacity) {
        ERRARE("[profile/records] preview array '{}' capacity={}", name, capacity);
        const auto value = Value::make_heap(rt.create_array_typed(element_type, capacity), rt.type_id(name, false));
        roots.add(value);
        require_with_context(rt.resolve_array(value) != nullptr, "Cannot allocate preview context array");
        return value;
    };
    const auto text = [&](std::string_view input) {
        const auto value = Value::make_heap(rt.alloc_string(input), rt.string_type());
        roots.add(value);
        require_with_context(value.data.hptr.value != 0, "Cannot allocate preview context text");
        return value;
    };
    const auto output = array(context_type, "array!(core.preview.Context)", contexts.size());
    for (size_t i = 0; i < contexts.size(); ++i) {
        const auto& context = contexts[i];
        ERRARE("[profile/records] preview context={} prepared={} total={} rows={}", i, context.prepared, context.total, context.rows.size());
        const auto row = Value::make_heap(rt.alloc_struct(context_type), context_type);
        roots.add(row);
        require_with_context(row.data.hptr.value != 0, "Cannot allocate preview context row");
        const auto objects = array(rt.object_type(), "array!(object)", context.rows.size());
        const auto resources = array(resource_type, "array!(core.types.Resource)", context.rows.size());
        const auto diagnostics = array(rt.string_type(), "array!(string)", context.rows.size());
        for (const auto& child : context.rows) {
            rt.resolve_array(objects)->append_value(Value::make_object(child.object), rt);
            const auto resource = detail::make_value(&rt, child.resource);
            roots.add(resource);
            require_with_context(resource.type_id == resource_type && resource.data.hptr.value, "Cannot copy preview context resource");
            rt.resolve_array(resources)->append_value(resource, rt);
            const auto diagnostic = text(child.diagnostic);
            rt.resolve_array(diagnostics)->append_value(diagnostic, rt);
        }
        const auto write = [&](const char* name, const Value& value) {
            ERRARE("[profile/records] preview field '{}'", name);
            require_with_context(rt.write_struct_field(row.data.hptr, context_type, name, value), "Cannot write preview context field");
        };
        write("prepared", Value::make_bool(context.prepared));
        write("total", Value::make_int(static_cast<int32_t>(context.total)));
        write("objects", objects);
        write("resources", resources);
        write("diagnostics", diagnostics);
        write("diagnostic", text(context.diagnostic));
        rt.resolve_array(output)->append_value(row, rt);
    }
    return output;
}
} // namespace

bool Runtime::profile_record_views(std::vector<ProfileRecordView>& output, String& error)
{
    ERRARE("[profile/records] read declarations from '{}'",
        profile_hook_module_ ? std::string_view{profile_hook_module_->module_name} : std::string_view{"<none>"});
    error.clear();
    try {
        std::vector<ProfileRecordView> staged;
        if (profile_record_views_hook_) {
            auto result = execute_compiled(profile_hook_module_, profile_record_views_hook_, {}, 10'000'000);
            require_with_context(result.ok(), result.error_message);
            require_with_context(result.value.type_id == profile_record_views_hook_->return_type
                    && result.value.storage == ValueStorage::heap && result.value.data.hptr.value,
                "Invalid record view declaration result");
            ScopedRoots roots{*this, 1};
            roots.add(result.value);
            const auto count = array_size(result.value.data.hptr);
            ERRARE("[profile/records] declarations {} limit {}", count, propset_views_limit);
            require_with_context(count <= propset_views_limit, "Record views exceed 256 declarations");
            staged.resize(count);
            std::vector<RecordSchemaSelection> schemas;
            schemas.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                ERRARE("[profile/records] declaration {}", i);
                const auto row = element(*this, result.value, i);
                auto& destination = staged[i];
                destination.name = record_identifier(*this, field(*this, row, "name", string_type()));
                destination.source = record_identifier(*this, field(*this, row, "source", string_type()));
                ERRARE("[profile/records] view '{}' source '{}'", std::string_view{destination.name}, std::string_view{destination.source});
                require_with_context(std::ranges::none_of(std::span{staged}.first(i), [&](const auto& previous) { return previous.name == destination.name; }),
                    "Repeated record view name");
                const auto clients = field(*this, row, "clients", int_type()).data.ival;
                require_with_context(clients >= 1 && clients <= 3, "Record view audience must be game, toolset or shared");
                destination.clients = static_cast<PropsetClient>(clients);
                const auto* provider = profile_hook_module_->get_function(destination.source);
                ERRARE("[profile/records] provider present {} parameters {} expected 2..5", provider != nullptr, provider ? int(provider->param_count) : -1);
                require_with_context(provider && provider->param_count >= 2 && provider->param_count <= 5 && !provider->upvalue_count
                        && get_function_param_type(provider->function_type, 0) == type_id("array!(object)", false)
                        && get_function_param_type(provider->function_type, 1) == type_id("array!(array!(int))", false)
                        && (provider->param_count < 3 || get_function_param_type(provider->function_type, 2) == type_id("array!(object)", false))
                        && (provider->param_count < 4 || get_function_param_type(provider->function_type, 3) == type_id("array!(object)", false))
                        && (provider->param_count < 5 || get_function_param_type(provider->function_type, 4) == type_id("array!(core.preview.Context)", false)),
                    "Record provider requires owner/argument batches and optional parent/container-root/preview context batches");
                destination.context_parameters = static_cast<uint8_t>(provider->param_count - 2);
                const auto* outer = get_type(provider->return_type);
                require_with_context(outer && outer->type_kind == TK_array && outer->type_params[0].is<TypeID>(), "Record provider result must be an array batch");
                const auto* inner = get_type(outer->type_params[0].as<TypeID>());
                require_with_context(inner && inner->type_kind == TK_array && inner->type_params[0].is<TypeID>(), "Record provider must return one typed array per selection");
                const auto record = inner->type_params[0].as<TypeID>();
                const auto* definition = get_struct_def(record);
                require_with_context(definition && !definition->is_propset, "Record provider requires ordinary records");
                const auto fields = field(*this, row, "fields", type_id("array!(string)", false));
                require_with_context(fields.storage == ValueStorage::heap && fields.data.hptr.value, "Invalid record fields array");
                const auto explicit_count = array_size(fields.data.hptr);
                const auto field_count = explicit_count ? explicit_count : definition->field_count;
                ERRARE("[profile/records] selected fields {} limit {}", field_count, record_snapshot_fields_limit);
                require_with_context(field_count && field_count <= record_snapshot_fields_limit, "Record view requires 1..64 selected fields");
                destination.fields.reserve(field_count);
                for (size_t j = 0; j < field_count; ++j) {
                    if (!explicit_count) {
                        destination.fields.push_back(static_cast<uint32_t>(j));
                        continue;
                    }
                    const auto name = record_identifier(*this, element(*this, fields, j));
                    ERRARE("[profile/records] selected field {} '{}'", j, std::string_view{name});
                    const auto index = definition->field_index(name);
                    require_with_context(index < definition->field_count, "Record view field is missing");
                    destination.fields.push_back(index);
                }
                const auto parameters = field(*this, row, "parameters", type_id("array!(string)", false));
                require_with_context(parameters.storage == ValueStorage::heap && parameters.data.hptr.value, "Invalid record parameters array");
                const auto parameter_count = array_size(parameters.data.hptr);
                ERRARE("[profile/records] selection parameters {} limit {}", parameter_count, profile_record_parameters_limit);
                require_with_context(parameter_count <= profile_record_parameters_limit, "Record view supports 0..3 integer selection parameters");
                destination.parameters.reserve(parameter_count);
                for (size_t j = 0; j < parameter_count; ++j) {
                    auto name = record_identifier(*this, element(*this, parameters, j));
                    require_with_context(std::ranges::find(destination.parameters, name) == destination.parameters.end(), "Repeated record selection parameter");
                    destination.parameters.push_back(std::move(name));
                }
                schemas.push_back({record, destination.fields});
            }
            std::vector<RecordPage> descriptions(count);
            record_metadata_budget(staged);
            for (size_t first = 0; first < count; first += record_snapshot_batch_limit) {
                const auto size = std::min(record_snapshot_batch_limit, count - first);
                if (!describe_record_schemas(*this, std::span{schemas}.subspan(first, size),
                        std::span{descriptions}.subspan(first, size), error)) { return false; }
                for (size_t i = first; i < first + size; ++i) {
                    staged[i].schema = std::move(descriptions[i]);
                }
                record_metadata_budget(staged);
            }
        }
        auto cached = staged;
        output = std::move(staged);
        cached_record_views_ = std::move(cached);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_record_sources(std::span<const ProfileRecordSelection> input,
    std::vector<ProfileRecordView>& exports, std::vector<Value>& sources, ScopedRoots& roots, String& error)
{
    ERRARE("[profile/records] profile '{}' selected sources {} limit {}",
        profile_hook_module_ ? std::string_view{profile_hook_module_->module_name} : std::string_view{"<none>"}, input.size(), record_snapshot_batch_limit);
    error.clear();
    try {
        require_with_context(roots.runtime_ == this, "Record sources require a root scope for this Runtime");
        require_with_context(input.size() <= record_snapshot_batch_limit, "Record selections exceed 16");
        if (!input.empty() && !cached_record_views_) {
            std::vector<ProfileRecordView> declarations;
            if (!profile_record_views(declarations, error)) { return false; }
        }
        const auto declarations = cached_record_views_
            ? std::span<const ProfileRecordView>{*cached_record_views_}
            : std::span<const ProfileRecordView>{};
        std::vector<ProfileRecordView> selected;
        selected.reserve(input.size());
        size_t preview_bytes = 0;
        std::array<size_t, record_snapshot_batch_limit> order{};
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& request = input[i];
            require_with_context(!request.view.empty() && request.view.size() <= 256 && request.view.find('\0') == request.view.npos,
                "Record selection view requires 1..256 bytes without NUL");
            ERRARE("[profile/records] selection {} owner {} view '{}' client {} arguments {}", i,
                request.object.to_ull(), std::string_view{request.view}, uint32_t(request.client), request.arguments.size());
            const auto* owner = kernel::objects().get_object_base(request.object);
            require_with_context(owner && owner->handle() == request.object, "Invalid or stale record view owner");
            ERRARE("[profile/records] parent {}", request.parent.to_ull());
            const auto* parent = kernel::objects().get_object_base(request.parent);
            require_with_context(request.parent == ObjectHandle{} || (request.parent != request.object && parent && parent->handle() == request.parent),
                "Invalid, stale or self-parent record context");
            ERRARE("[profile/records] container root {}", request.container_root.to_ull());
            const auto* container_root = kernel::objects().get_object_base(request.container_root);
            require_with_context(request.container_root == ObjectHandle{}
                    || (request.parent != ObjectHandle{} && request.container_root != request.object
                        && container_root && container_root->handle() == request.container_root),
                "Invalid, stale, self or parentless record container root");
            check_record_preview(request, preview_bytes);
            const auto declared = std::ranges::find(declarations, request.view, &ProfileRecordView::name);
            require_with_context(declared != declarations.end(), "Undeclared record view");
            require_with_context((request.client == PropsetClient::game || request.client == PropsetClient::toolset)
                    && (uint8_t(declared->clients) & uint8_t(request.client)),
                "Record view audience is unavailable");
            require_with_context(request.arguments.size() == declared->parameters.size(), "Record selection argument count mismatch");
            require_with_context(std::none_of(input.begin(), input.begin() + i, [&](const auto& previous) {
                return previous.object == request.object && previous.view == request.view
                    && previous.client == request.client && previous.arguments == request.arguments;
            }),
                "Repeated record selection");
            selected.push_back(*declared);
            order[i] = i;
        }
        record_metadata_budget(selected);
        std::sort(order.begin(), order.begin() + input.size(), [&](auto a, auto b) {
            return selected[a].source == selected[b].source ? a < b : selected[a].source < selected[b].source;
        });
        std::vector<Value> values(input.size());
        for (size_t first = 0; first < input.size();) {
            const auto& source = selected[order[first]].source;
            size_t end = first + 1;
            while (end < input.size() && selected[order[end]].source == source) {
                ++end;
            }
            ERRARE("[profile/records] provider '{}' selections {}", std::string_view{source}, end - first);
            std::vector<ObjectHandle> owners;
            owners.reserve(end - first);
            const auto context_parameters = selected[order[first]].context_parameters;
            std::vector<ObjectHandle> parents, container_roots;
            std::vector<ProfilePreviewContext> previews;
            if (context_parameters > 0) { parents.reserve(end - first); }
            if (context_parameters > 1) { container_roots.reserve(end - first); }
            if (context_parameters > 2) { previews.reserve(end - first); }
            const auto integer_array = type_id("array!(int)", false);
            const auto arguments = Value::make_heap(create_array_typed(integer_array, end - first), type_id("array!(array!(int))", false));
            roots.add(arguments);
            auto* outer = resolve_array(arguments);
            require_with_context(outer, "Cannot allocate record argument batch");
            for (size_t i = first; i < end; ++i) {
                const auto& request = input[order[i]];
                owners.push_back(request.object);
                if (context_parameters > 0) { parents.push_back(request.parent); }
                if (context_parameters > 1) { container_roots.push_back(request.container_root); }
                if (context_parameters > 2) { previews.push_back(request.preview); }
                const auto row = Value::make_heap(create_array_typed(int_type(), request.arguments.size()), integer_array);
                roots.add(row);
                auto* inner = resolve_array(row);
                require_with_context(inner, "Cannot allocate record selection arguments");
                for (auto value : request.arguments) {
                    inner->append_value(Value::make_int(value), *this);
                }
                outer->append_value(row, *this);
            }
            const auto* provider = profile_hook_module_->get_function(source);
            const auto owner_values = objects_array(*this, owners, roots);
            Vector<Value> provider_arguments;
            provider_arguments.reserve(2 + context_parameters);
            provider_arguments.push_back(owner_values);
            provider_arguments.push_back(arguments);
            if (context_parameters > 0) { provider_arguments.push_back(objects_array(*this, parents, roots)); }
            if (context_parameters > 1) { provider_arguments.push_back(objects_array(*this, container_roots, roots)); }
            if (context_parameters > 2) { provider_arguments.push_back(record_preview_contexts(*this, previews, roots)); }
            const auto produced = run(*this, profile_hook_module_, provider, provider_arguments, end - first, roots);
            const auto array_type = get_type(provider->return_type)->type_params[0].as<TypeID>();
            for (size_t i = first; i < end; ++i) {
                const auto value = element(*this, produced, i - first);
                require_with_context(value.type_id == array_type && value.storage == ValueStorage::heap && value.data.hptr.value,
                    "Invalid record provider source array");
                const auto* array = resolve_array(value);
                ERRARE("[profile/records] selection {} rows {} limit {}", order[i], array ? array->size() : 0, record_snapshot_rows_limit);
                require_with_context(array && array->size() <= record_snapshot_rows_limit, "Record provider source exceeds 65536 rows or is missing");
                values[order[i]] = value; // Produced outer batch remains rooted by the caller.
            }
            first = end;
        }
        exports = std::move(selected);
        sources = std::move(values);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_replication_views(std::vector<PropsetViewDefinition>& output, String& error)
{
    ERRARE("[profile/replication] read selected profile declarations");
    try {
        std::vector<PropsetViewDefinition> staged;
        if (profile_replication_views_hook_) {
            auto result = execute_compiled(profile_hook_module_, profile_replication_views_hook_, {}, 10'000'000);
            require_with_context(result.ok(), result.error_message);
            require_with_context(result.value.type_id == profile_replication_views_hook_->return_type
                    && result.value.storage == ValueStorage::heap && result.value.data.hptr.value,
                "Invalid replication declaration result");
            ScopedRoots roots{*this, 1};
            roots.add(result.value);
            const auto count = array_size(result.value.data.hptr);
            require_with_context(count <= propset_views_limit, "Replication views exceed 256");
            staged.resize(count);
            size_t total = 0, bytes = staged.capacity() * sizeof(PropsetViewDefinition);
            const auto text = [&](const Value& row, StringView name) {
                const auto value = field(*this, row, name, string_type());
                require_with_context(value.storage == ValueStorage::heap && value.data.hptr.value, "Invalid replication identifier storage");
                const auto value_text = get_string_view(value.data.hptr);
                require_with_context(!value_text.empty() && value_text.size() <= 256 && value_text.size() < propset_views_bytes_limit - bytes,
                    "Replication identifier or declaration storage exceeds limit");
                bytes += value_text.size() + 1;
                return std::string{value_text};
            };
            for (size_t i = 0; i < count; ++i) {
                ERRARE("[profile/replication] declaration {}", i);
                const auto row = element(*this, result.value, i);
                auto& view = staged[i];
                view.name = text(row, "name");
                const auto presentation_clients = field(*this, row, "presentation_clients", int_type()).data.ival;
                ERRARE("[profile/replication] view '{}' presentation clients {}", std::string_view{view.name}, presentation_clients);
                require_with_context(presentation_clients >= 0 && presentation_clients <= 3, "Invalid presentation audience mask");
                view.presentation_clients = static_cast<uint8_t>(presentation_clients);
                const auto fields = field(*this, row, "fields", type_id("array!(core.replication.Field)", false));
                require_with_context(fields.storage == ValueStorage::heap && fields.data.hptr.value, "Invalid replication field storage");
                const auto size = array_size(fields.data.hptr);
                require_with_context((size || presentation_clients) && size <= propset_bindings_fields_limit - total
                        && size <= (propset_views_bytes_limit - bytes) / sizeof(PropsetViewField),
                    "Replication field count or declaration storage exceeds limit");
                total += size;
                bytes += size * sizeof(PropsetViewField);
                view.fields.resize(size);
                for (size_t j = 0; j < size; ++j) {
                    ERRARE("[profile/replication] field {}", j);
                    const auto source = element(*this, fields, j);
                    auto& destination = view.fields[j];
                    destination.schema = text(source, "schema");
                    destination.field = text(source, "field");
                    const auto clients = field(*this, source, "clients", int_type()).data.ival;
                    const auto maximum = field(*this, source, "maximum", int_type()).data.ival;
                    require_with_context(clients >= 1 && clients <= 3 && maximum > 0 && maximum <= int32_t(propset_snapshot_array_limit),
                        "Invalid replication clients or maximum");
                    destination.clients = static_cast<PropsetClient>(clients);
                    destination.maximum = static_cast<uint32_t>(maximum);
                }
            }
            const bool valid = validate_propset_views(staged, error);
            require_with_context(valid, error);
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_propset_assignments(std::vector<PropsetAssignmentDefinition>& output, String& error)
{
    ERRARE("[profile/assignments] read selected profile declarations");
    try {
        std::vector<PropsetAssignmentDefinition> staged;
        size_t bytes = 0;
        if (profile_propset_assignments_hook_) {
            auto result = execute_compiled(profile_hook_module_, profile_propset_assignments_hook_, {}, 10'000'000);
            require_with_context(result.ok(), result.error_message);
            require_with_context(result.value.type_id == profile_propset_assignments_hook_->return_type
                    && result.value.storage == ValueStorage::heap && result.value.data.hptr.value,
                "Invalid propset assignment declaration result");
            ScopedRoots roots{*this, 1};
            roots.add(result.value);
            const auto count = array_size(result.value.data.hptr);
            require_with_context(count <= propset_bindings_fields_limit, "Propset assignments exceed 4096 fields");
            staged.resize(count);
            require_with_context(staged.capacity() <= propset_views_bytes_limit / sizeof(PropsetAssignmentDefinition),
                "Propset assignments exceed 1 MiB");
            bytes = staged.capacity() * sizeof(PropsetAssignmentDefinition);
            const auto text = [&](const Value& row, StringView name) {
                ERRARE("[profile/assignments] identifier '{}'", name);
                const auto value = field(*this, row, name, string_type());
                require_with_context(value.storage == ValueStorage::heap && value.data.hptr.value, "Invalid assignment identifier storage");
                const auto source = get_string_view(value.data.hptr);
                require_with_context(!source.empty() && source.size() <= 256, "Assignment identifiers require 1..256 bytes");
                require_with_context(source.size() < propset_views_bytes_limit - bytes, "Propset assignments exceed 1 MiB");
                std::string copied{source};
                require_with_context(copied.capacity() < propset_views_bytes_limit - bytes, "Propset assignments exceed 1 MiB");
                bytes += copied.capacity() + 1;
                return copied;
            };
            for (size_t i = 0; i < count; ++i) {
                ERRARE("[profile/assignments] declaration {}", i);
                const auto row = element(*this, result.value, i);
                staged[i].schema = text(row, "schema");
                staged[i].field = text(row, "field");
                staged[i].minimum = field(*this, row, "minimum", int_type()).data.ival;
                staged[i].maximum = field(*this, row, "maximum", int_type()).data.ival;
            }
        }
        const bool hooks_valid = validate_propset_assignments(staged, error);
        require_with_context(hooks_valid, error);
        std::vector<std::pair<std::string, std::string>> hook_fields;
        hook_fields.reserve(staged.size());
        for (const auto& row : staged) {
            hook_fields.emplace_back(row.schema, row.field);
        }
        std::ranges::sort(hook_fields);
        const auto overridden = [&](StringView schema, const FieldDef& member) {
            return std::ranges::binary_search(hook_fields, std::pair{schema, member.name.view()}, {},
                [](const auto& row) { return std::pair<StringView, StringView>{row.first, row.second}; });
        };
        const auto first_reflected = staged.size();
        const auto text_type = type_id("core.types.TextRef", false);
        const auto resref_type = type_id("core.types.ResRef", false);
        const auto is_text_reflected = [&](const FieldDef& member) {
            return member.type_id == text_type || member.type_id == string_type()
                || (resref_type != invalid_type_id && member.type_id == resref_type);
        };
        size_t reflected = 0;
        visit_profile_fields(*this, [&](StringView schema, const FieldDef& member) {
            if (member.is_editable && !is_text_reflected(member) && !overridden(schema, member)) { ++reflected; }
        });
        reserve_reflected_assignments(staged, reflected, bytes);
        visit_profile_fields(*this, [&](StringView schema, const FieldDef& member) {
            if (!member.is_editable || is_text_reflected(member) || overridden(schema, member)) { return; }
            require_with_context(staged.size() < propset_bindings_fields_limit, "Propset assignments exceed 4096 fields");
            staged.push_back({copy_assignment_identifier(schema, bytes), copy_assignment_identifier(member.name.view(), bytes), member.edit_min, member.edit_max});
        });
        std::sort(staged.begin() + first_reflected, staged.end(), [](const auto& left, const auto& right) {
            return std::tie(left.schema, left.field) < std::tie(right.schema, right.field);
        });
        const bool valid = validate_propset_assignments(staged, error);
        require_with_context(valid, error);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void Runtime::compile_profile_text_sources(const CompiledFunction* intrinsic_hook)
{
    ERRARE("[profile/text-sources] compile selected profile read sources");
    std::vector<ProfileTextSource> staged;
    if (intrinsic_hook) {
        auto result = execute_compiled(profile_hook_module_, intrinsic_hook, {}, 10'000'000);
        require_with_context(result.ok(), result.error_message);
        require_with_context(result.value.type_id == intrinsic_hook->return_type
                && result.value.storage == ValueStorage::heap && result.value.data.hptr.value,
            "Invalid intrinsic text read declarations");
        ScopedRoots roots{*this, 1};
        roots.add(result.value);
        const auto count = array_size(result.value.data.hptr);
        require_with_context(count <= 4, "At most four localized intrinsic text sources are supported");
        for (size_t i = 0; i < count; ++i) {
            const auto value = element(*this, result.value, i);
            ERRARE("[profile/text-sources] intrinsic row {}", i);
            require_with_context(value.type_id == int_type() && value.storage == ValueStorage::immediate
                    && value.data.ival >= int32_t(ObjectTextStorage::object_name)
                    && value.data.ival <= int32_t(ObjectTextStorage::module_description),
                "Unsupported intrinsic localized text source");
            ProfileTextSource row;
            row.storage = static_cast<ObjectTextStorage>(value.data.ival);
            row.object_type = row.storage == ObjectTextStorage::area_name ? ObjectType::area
                : row.storage == ObjectTextStorage::object_name           ? ObjectType::invalid
                                                                          : ObjectType::module;
            staged.push_back(std::move(row));
        }
    }
    size_t string_bytes = 0;
    const auto text_type = type_id("core.types.TextRef", false);
    visit_profile_fields(*this, [&](StringView schema, const FieldDef& member) {
        if (text_type == invalid_type_id || member.type_id != text_type) { return; }
        require_with_context(schema.size() <= 256 && member.name.view().size() <= 256,
            "Text read source identifier exceeds 256 bytes");
        require_with_context(staged.size() < propset_bindings_fields_limit, "Text read sources exceed 4096 fields");
        const auto propset_type = type_id(schema, false);
        const auto* definition = get_struct_def(propset_type);
        const auto* native_text = get_type(text_type);
        require_with_context(definition && native_text && native_text->size == sizeof(TextRef)
                && native_text->alignment == alignof(TextRef)
                && (definition->propset_object_type <= ObjectType::player || definition->propset_object_type == ObjectType::invalid)
                && !member.is_object_component_array && member.offset % alignof(TextRef) == 0
                && uint64_t{member.offset} + sizeof(TextRef) <= definition->size,
            "Text read source has incompatible native storage");
        ProfileTextSource row;
        row.schema = schema;
        row.field = member.name.view();
        row.storage = ObjectTextStorage::propset_text_ref;
        row.object_type = definition->propset_object_type;
        row.propset_type = propset_type;
        row.field_index = static_cast<uint32_t>(&member - definition->fields);
        string_bytes += row.schema.capacity() + row.field.capacity() + 2;
        staged.push_back(std::move(row));
        require_with_context(string_bytes <= propset_views_bytes_limit
                && staged.capacity() <= (propset_views_bytes_limit - string_bytes) / sizeof(ProfileTextSource),
            "Text read source metadata exceeds 1 MiB");
    });
    const auto key = [](const ProfileTextSource& row) { return std::tie(row.storage, row.schema, row.field); };
    std::ranges::sort(staged, {}, key);
    require_with_context(std::ranges::adjacent_find(staged, {}, key) == staged.end(), "Duplicate text read source");
    profile_text_sources_ = std::move(staged);
}

bool Runtime::profile_text_assignments(std::vector<TextAssignmentDefinition>& output, String& error)
{
    ERRARE("[profile/text-assignments] read selected profile declarations");
    try {
        std::vector<TextAssignmentDefinition> staged;
        size_t bytes = 0;
        if (profile_text_assignments_hook_) {
            auto result = execute_compiled(profile_hook_module_, profile_text_assignments_hook_, {}, 10'000'000);
            require_with_context(result.ok(), result.error_message);
            require_with_context(result.value.type_id == profile_text_assignments_hook_->return_type
                    && result.value.storage == ValueStorage::heap && result.value.data.hptr.value,
                "Invalid text assignment declaration result");
            ScopedRoots roots{*this, 1};
            roots.add(result.value);
            const auto count = array_size(result.value.data.hptr);
            require_with_context(count <= propset_bindings_fields_limit, "Text assignments exceed 4096 fields");
            staged.resize(count);
            require_with_context(staged.capacity() <= propset_views_bytes_limit / sizeof(TextAssignmentDefinition), "Text assignments exceed 1 MiB");
            bytes = staged.capacity() * sizeof(TextAssignmentDefinition);
            const auto text = [&](const Value& row, StringView name) {
                ERRARE("[profile/text-assignments] identifier '{}'", name);
                const auto value = field(*this, row, name, string_type());
                require_with_context(value.storage == ValueStorage::heap && value.data.hptr.value, "Invalid text assignment identifier storage");
                const auto source = get_string_view(value.data.hptr);
                require_with_context(source.size() <= 256 && source.size() < propset_views_bytes_limit - bytes,
                    "Text assignment identifier or metadata size exceeded");
                std::string copied{source};
                require_with_context(copied.capacity() < propset_views_bytes_limit - bytes, "Text assignments exceed 1 MiB");
                bytes += copied.capacity() + 1;
                return copied;
            };
            for (size_t i = 0; i < count; ++i) {
                ERRARE("[profile/text-assignments] declaration {}", i);
                const auto row = element(*this, result.value, i);
                auto& output_row = staged[i];
                output_row.name = text(row, "name");
                const auto storage = field(*this, row, "storage", int_type());
                require_with_context(storage.storage == ValueStorage::immediate && storage.data.ival >= 1 && storage.data.ival <= int32_t(ObjectTextStorage::module_script),
                    "Unknown text assignment storage");
                output_row.storage = static_cast<ObjectTextStorage>(storage.data.ival);
                output_row.schema = text(row, "schema");
                output_row.field = text(row, "field");
            }
        }
        const bool hooks_valid = validate_text_assignments(staged, error);
        require_with_context(hooks_valid, error);
        std::vector<std::pair<std::string, std::string>> hook_fields;
        hook_fields.reserve(staged.size());
        for (const auto& row : staged) {
            hook_fields.emplace_back(row.schema, row.field);
        }
        std::ranges::sort(hook_fields);
        const auto overridden = [&](StringView schema, const FieldDef& member) {
            return std::ranges::binary_search(hook_fields, std::pair{schema, member.name.view()}, {},
                [](const auto& row) { return std::pair<StringView, StringView>{row.first, row.second}; });
        };
        const auto first_reflected = staged.size();
        const auto text_type = type_id("core.types.TextRef", false);
        const auto resref_type = type_id("core.types.ResRef", false);
        const auto reflected_storage = [&](const FieldDef& member) -> ObjectTextStorage {
            if (member.type_id == text_type) { return ObjectTextStorage::propset_text_ref; }
            if (member.type_id == string_type()) { return ObjectTextStorage::propset_string; }
            if (resref_type != invalid_type_id && member.type_id == resref_type) { return ObjectTextStorage::propset_resref; }
            return ObjectTextStorage::none;
        };
        size_t reflected = 0;
        visit_profile_fields(*this, [&](StringView schema, const FieldDef& member) {
            if (member.is_editable && reflected_storage(member) != ObjectTextStorage::none && !overridden(schema, member)) { ++reflected; }
        });
        reserve_reflected_assignments(staged, reflected, bytes);
        visit_profile_fields(*this, [&](StringView schema, const FieldDef& member) {
            const auto storage_kind = reflected_storage(member);
            if (!member.is_editable || storage_kind == ObjectTextStorage::none || overridden(schema, member)) { return; }
            require_with_context(staged.size() < propset_bindings_fields_limit, "Text assignments exceed 4096 fields");
            const auto field_name = member.name.view();
            require_with_context(schema.size() < 256 && field_name.size() < 256 - schema.size(),
                "Canonical text assignment identifier exceeds 256 bytes");
            auto name = std::string{schema} + "." + std::string{field_name};
            require_with_context(name.capacity() < propset_views_bytes_limit - bytes, "Assignment metadata exceeds 1 MiB");
            bytes += name.capacity() + 1;
            staged.push_back({std::move(name), storage_kind,
                copy_assignment_identifier(schema, bytes), copy_assignment_identifier(field_name, bytes)});
        });
        std::sort(staged.begin() + first_reflected, staged.end(), [](const auto& left, const auto& right) {
            return left.name < right.name;
        });
        const bool valid = validate_text_assignments(staged, error);
        require_with_context(valid, error);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

namespace {
bool decode_profile_validation(Runtime& runtime, Value value, TypeID expected_type,
    Runtime::ScopedRoots& roots, String& error, ProfileValidationStatus* outcome)
{
    require_with_context(value.type_id == expected_type && value.storage == ValueStorage::heap
            && value.data.hptr.value,
        "Invalid profile validation result");
    roots.add(value);
    const auto code = field(runtime, value, "status", runtime.int_type()).data.ival;
    require_with_context(code >= int32_t(ProfileValidationStatus::accepted) && code <= int32_t(ProfileValidationStatus::unavailable),
        "Unknown profile validation status");
    const auto message = field(runtime, value, "diagnostic", runtime.string_type());
    require_with_context(message.storage == ValueStorage::heap && message.data.hptr.value, "Invalid profile diagnostic storage");
    const auto diagnostic = runtime.get_string_view(message.data.hptr);
    require_with_context(diagnostic.size() <= 16384 && diagnostic.find('\0') == diagnostic.npos && string::valid_utf8(diagnostic),
        "Invalid profile validation diagnostic");
    require_with_context(diagnostic.empty() == (code == int32_t(ProfileValidationStatus::accepted)),
        "Profile validation status and diagnostic disagree");
    if (code != int32_t(ProfileValidationStatus::accepted)) {
        error = error_with_context(diagnostic);
        if (outcome) { *outcome = static_cast<ProfileValidationStatus>(code); }
        return false;
    }
    if (outcome) { *outcome = ProfileValidationStatus::accepted; }
    return true;
}
} // namespace

bool Runtime::profile_validate_record_assignments(const PropsetRecordBindings& bindings,
    std::span<const PropsetRecordAssignment> input, String& error, ProfileValidationStatus* outcome, bool forward_edit)
{
    ERRARE("[profile/records] validate collections={}", input.size());
    error.clear();
    if (outcome) { *outcome = ProfileValidationStatus::unavailable; }
    try {
        require_with_context(propsets_ && bindings.generation() == propsets_->generation()
                && input.size() <= record_snapshot_batch_limit,
            "Record policy bindings or batch size are invalid");
        std::vector<ObjectHandle> owners;
        std::vector<std::string> schemas, fields, names;
        std::vector<int32_t> kinds, extents, cuts;
        std::array<RecordPage, 2> values;
        size_t cells = 0, bytes = 0;
        const auto charge = [&](size_t count) {
            require_with_context(count <= record_snapshot_bytes_limit - bytes, "Record policy exceeds 1 MiB");
            bytes += count;
        };
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            require_with_context(row.binding < bindings.fields().size() && kernel::objects().valid(row.owner), "Invalid record policy target");
            for (size_t j = 0; j < i; ++j) {
                require_with_context(row.owner != input[j].owner || row.binding != input[j].binding, "Repeated record policy target");
            }
            const auto& binding = bindings.fields()[row.binding];
            std::string_view schema;
            std::string_view field_name;
            if (binding.native_storage == PropsetNativeStorage::item_properties) {
                require_with_context(row.owner.type == ObjectType::item, "Record policy owner/schema mismatch");
                schema = item_properties_schema_name;
                field_name = item_properties_field_name;
            } else {
                const auto* definition = get_struct_def(binding.schema);
                require_with_context(definition && definition->is_propset && !definition->is_transient && binding.field < definition->field_count
                        && (definition->propset_object_type == ObjectType::invalid || definition->propset_object_type == row.owner.type
                            || (definition->propset_object_type == ObjectType::creature && row.owner.type == ObjectType::player)),
                    "Record policy owner/schema mismatch");
                schema = type_name(binding.schema);
                field_name = definition->fields[binding.field].name.view();
            }
            const std::array pages{&row.expected, &row.desired};
            std::array<std::array<size_t, 4>, 2> used{};
            for (const auto* page : pages) {
                require_with_context(page->schema == binding.layout.schema && page->columns.size() == binding.layout.columns.size()
                        && page->first == 0 && page->count == page->total && page->count <= record_snapshot_rows_limit && page->objects.empty(),
                    "Record policy requires complete matching columns");
                for (const auto count : {page->integers.size(), page->reals.size(), page->booleans.size(), page->strings.size()}) {
                    require_with_context(count <= propset_edit_elements_limit - cells, "Record policy exceeds 16384 cells");
                    cells += count;
                }
                charge(page->integers.size() * sizeof(int32_t) + page->reals.size() * sizeof(float)
                    + page->booleans.size() + page->strings.size() * sizeof(std::string));
                require_with_context(std::ranges::all_of(page->reals, [](float v) { return std::isfinite(v); })
                        && std::ranges::all_of(page->booleans, [](uint8_t v) { return v <= 1; }),
                    "Invalid record policy values");
                for (const auto& text : page->strings) {
                    charge(text.size());
                }
            }
            for (size_t c = 0; c < binding.layout.columns.size(); ++c) {
                const auto& expected = binding.layout.columns[c];
                const size_t kind = expected.type == DataValueType::integer ? 0 : expected.type == DataValueType::floating ? 1
                    : expected.type == DataValueType::boolean                                                              ? 2
                                                                                                                           : 3;
                require_with_context(kind != 3 || expected.type == DataValueType::resref || expected.type == DataValueType::string,
                    "Unsupported record policy column");
                charge(schema.size() + field_name.size() + expected.name.size() + 3 * sizeof(std::string) + sizeof(ObjectHandle) + 6 * sizeof(int32_t));
                owners.push_back(row.owner);
                schemas.emplace_back(schema);
                fields.emplace_back(field_name);
                names.push_back(expected.name);
                kinds.push_back(int32_t(kind));
                extents.push_back(int32_t(expected.extent));
                for (size_t side = 0; side < pages.size(); ++side) {
                    const auto& page = *pages[side];
                    const auto& actual = page.columns[c];
                    const auto offset = actual.offset;
                    require_with_context(actual.name == expected.name && actual.declared_type == expected.declared_type
                            && actual.element_type == expected.element_type && actual.type == expected.type
                            && actual.fixed_array == expected.fixed_array && actual.extent == expected.extent,
                        "Record policy column layout changed");
                    const std::array sizes{page.integers.size(), page.reals.size(), page.booleans.size(), page.strings.size()};
                    const size_t count = size_t(page.count) * expected.extent;
                    require_with_context(offset == used[side][kind] && count <= sizes[kind] - used[side][kind], "Record policy column buffer mismatch");
                    if (kind == 3) {
                        for (size_t s = 0; s < count; ++s) {
                            const auto& text = page.strings[offset + s];
                            if (expected.type == DataValueType::resref) {
                                require_with_context(text.size() <= Resref::maximum_size && text.find('\0') == text.npos
                                        && string::valid_utf8(text) && Resref{text}.view() == text,
                                    "Record policy requires canonical resource references");
                            } else {
                                require_with_context(text.size() <= object_item_property_tag_limit
                                        && text.find('\0') == text.npos && string::valid_utf8(text),
                                    "Record policy requires bounded valid UTF-8 strings");
                            }
                        }
                    }
                    used[side][kind] += count;
                    auto& destination = values[side];
                    const auto append = [&](const auto& source, auto& target) {
                        cuts.push_back(int32_t(target.size()));
                        cuts.push_back(int32_t(count));
                        target.insert(target.end(), source.begin() + offset, source.begin() + offset + count);
                    };
                    switch (kind) {
                    case 0:
                        append(page.integers, destination.integers);
                        break;
                    case 1:
                        append(page.reals, destination.reals);
                        break;
                    case 2:
                        append(page.booleans, destination.booleans);
                        break;
                    case 3:
                        append(page.strings, destination.strings);
                        break;
                    }
                }
            }
            for (size_t side = 0; side < pages.size(); ++side) {
                const auto& page = *pages[side];
                require_with_context(used[side] == std::array{page.integers.size(), page.reals.size(), page.booleans.size(), page.strings.size()}, "Unused record policy values");
            }
        }
        if (input.empty()) {
            if (outcome) { *outcome = ProfileValidationStatus::accepted; }
            return true;
        }
        require_with_context(profile_hook_module_ && profile_validate_record_assignments_hook_, "Selected profile does not provide record assignment validation");
        ScopedRoots roots{*this, 16};
        Vector<Value> args{objects_array(*this, owners, roots)};
        for (const auto* strings : {&schemas, &fields, &names}) {
            args.push_back(column(*this, std::span{*strings}, string_type(), roots, [&](const auto& v) { return Value::make_string(alloc_string(v)); }));
        }
        for (const auto* integers : {&kinds, &extents, &cuts}) {
            args.push_back(column(*this, std::span{*integers}, int_type(), roots, [](auto v) { return Value::make_int(v); }));
        }
        for (const auto& side : values) {
            args.push_back(column(*this, std::span{side.integers}, int_type(), roots, [](auto v) { return Value::make_int(v); }));
        }
        for (const auto& side : values) {
            args.push_back(column(*this, std::span{side.reals}, float_type(), roots, [](auto v) { return Value::make_float(v); }));
        }
        for (const auto& side : values) {
            args.push_back(column(*this, std::span{side.booleans}, bool_type(), roots, [](auto v) { return Value::make_bool(v != 0); }));
        }
        for (const auto& side : values) {
            args.push_back(column(*this, std::span{side.strings}, string_type(), roots, [&](const auto& v) { return Value::make_string(alloc_string(v)); }));
        }
        const auto* hook = forward_edit && profile_validate_record_edits_hook_
            ? profile_validate_record_edits_hook_
            : profile_validate_record_assignments_hook_;
        const auto result = execute_compiled(profile_hook_module_, hook, args, 10'000'000);
        require_with_context(result.ok(), result.error_message);
        return decode_profile_validation(*this, result.value, hook->return_type, roots, error, outcome);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_validate_array_assignments(const PropsetFieldBindings& bindings,
    const PropsetSnapshot& before, const PropsetSnapshot& after, String& error, ProfileValidationStatus* outcome)
{
    ERRARE("[profile/arrays] validate fields={}", before.fields.size());
    error.clear();
    if (outcome) { *outcome = ProfileValidationStatus::unavailable; }
    try {
        require_with_context(propsets_ && bindings.generation() == propsets_->generation(), "Array policy bindings are stale");
        require_with_context(before.fields.size() == after.fields.size() && before.fields.size() <= propset_snapshot_fields_limit,
            "Array policy row counts differ or exceed 128");
        size_t bytes = 0;
        const auto charge = [&](size_t count, size_t width) {
            require_with_context(count <= (propset_snapshot_bytes_limit - bytes) / width,
                "Array policy values exceed 1 MiB");
            bytes += count * width;
        };
        size_t total = 0;
        for (const auto* side : {&before, &after}) {
            charge(side->fields.size(), sizeof(PropsetSnapshotField));
            charge(side->integers.size(), sizeof(int32_t));
            charge(side->reals.size(), sizeof(float));
            charge(side->booleans.size(), sizeof(uint8_t));
            charge(side->resources.size(), sizeof(std::string));
            for (const auto& value : side->resources) {
                require_with_context(value.size() <= Resref::maximum_size
                        && value.find('\0') == std::string::npos && string::valid_utf8(value),
                    "Invalid array policy resource reference");
                charge(value.size() + 1, 1);
            }
            for (const auto count : {side->integers.size(), side->reals.size(), side->booleans.size(), side->resources.size()}) {
                require_with_context(count <= propset_edit_elements_limit - total, "Array policy values exceed 16384");
                total += count;
            }
            require_with_context(std::ranges::all_of(side->reals, [](float v) { return std::isfinite(v); })
                    && std::ranges::all_of(side->booleans, [](uint8_t v) { return v <= 1; }),
                "Invalid array policy primitive value");
        }
        std::array<size_t, 4> before_used{}, after_used{};
        std::array<ObjectHandle, propset_snapshot_objects_limit> owners{};
        size_t owner_count = 0;
        std::vector<int32_t> cuts;
        cuts.reserve(before.fields.size() * 4);
        for (size_t i = 0; i < before.fields.size(); ++i) {
            const auto& a = before.fields[i];
            const auto& b = after.fields[i];
            require_with_context(a.owner == b.owner && a.binding == b.binding && a.primitive == b.primitive
                    && a.binding < bindings.fields().size() && kernel::objects().valid(a.owner),
                "Invalid array policy target");
            const auto& field = bindings.fields()[a.binding];
            require_with_context(field.shape == PropsetFieldShape::dynamic_array && field.primitive == a.primitive,
                "Array policy target is not a matching primitive array");
            for (size_t j = 0; j < i; ++j) {
                require_with_context(a.owner != before.fields[j].owner || a.binding != before.fields[j].binding, "Repeated array policy target");
            }
            const auto used_owners = std::span{owners}.first(owner_count);
            if (std::ranges::find(used_owners, a.owner) == used_owners.end()) {
                require_with_context(owner_count < owners.size(), "Array policy exceeds 16 owners");
                owners[owner_count++] = a.owner;
            }
            const auto check = [](const auto& snapshot, const auto& row, auto& used) {
                const auto kind = static_cast<size_t>(row.primitive);
                const std::array counts{snapshot.integers.size(), snapshot.reals.size(), snapshot.booleans.size(), snapshot.resources.size()};
                require_with_context(kind < used.size() && row.present && row.first == 0 && row.count == row.total
                        && row.offset == used[kind] && row.count <= counts[kind] - used[kind],
                    "Array policy columns are not complete packed fields");
                used[kind] += row.count;
            };
            check(before, a, before_used);
            check(after, b, after_used);
            cuts.insert(cuts.end(), {int32_t(a.offset), int32_t(a.count), int32_t(b.offset), int32_t(b.count)});
        }
        require_with_context(before_used == std::array{before.integers.size(), before.reals.size(), before.booleans.size(), before.resources.size()}
                && after_used == std::array{after.integers.size(), after.reals.size(), after.booleans.size(), after.resources.size()},
            "Unused array policy values");
        if (before.fields.empty()) {
            if (outcome) { *outcome = ProfileValidationStatus::accepted; }
            return true;
        }
        require_with_context(profile_hook_module_ && profile_validate_array_assignments_hook_, "Selected profile does not provide array assignment validation");
        ScopedRoots roots{*this, 14};
        std::vector<ObjectHandle> handles;
        for (const auto& row : before.fields) {
            handles.push_back(row.owner);
        }
        const auto fields = std::span{before.fields};
        Vector<Value> args{objects_array(*this, handles, roots)};
        args.push_back(column(*this, fields, string_type(), roots, [&](const auto& row) { return Value::make_string(alloc_string(bindings.fields()[row.binding].schema_name)); }));
        args.push_back(column(*this, fields, string_type(), roots, [&](const auto& row) { return Value::make_string(alloc_string(bindings.fields()[row.binding].field_name)); }));
        args.push_back(column(*this, fields, int_type(), roots, [](const auto& row) { return Value::make_int(int32_t(row.primitive)); }));
        args.push_back(column(*this, std::span<const int32_t>{cuts}, int_type(), roots, [](auto v) { return Value::make_int(v); }));
        for (const auto* side : {&before, &after}) {
            args.push_back(column(*this, std::span{side->integers}, int_type(), roots, [](auto v) { return Value::make_int(v); }));
        }
        for (const auto* side : {&before, &after}) {
            args.push_back(column(*this, std::span{side->reals}, float_type(), roots, [](auto v) { return Value::make_float(v); }));
        }
        for (const auto* side : {&before, &after}) {
            args.push_back(column(*this, std::span{side->booleans}, bool_type(), roots, [](auto v) { return Value::make_bool(v != 0); }));
        }
        for (const auto* side : {&before, &after}) {
            args.push_back(column(*this, std::span{side->resources}, string_type(), roots,
                [&](const auto& v) { return Value::make_string(alloc_string(v)); }));
        }
        const auto result = execute_compiled(profile_hook_module_, profile_validate_array_assignments_hook_, args, 10'000'000);
        require_with_context(result.ok(), result.error_message);
        return decode_profile_validation(*this, result.value, profile_validate_array_assignments_hook_->return_type, roots, error, outcome);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_validate_primitive_assignments(const PropsetFieldBindings& bindings,
    std::span<const ProfilePrimitiveCandidate> rows, ProfilePrimitiveValues before,
    ProfilePrimitiveValues after, String& error, ProfileValidationStatus* outcome)
{
    return run_profile_primitive_candidates(bindings, rows, before, after, error, outcome, nullptr);
}

bool Runtime::profile_prepare_primitive_assignments(const PropsetFieldBindings& bindings,
    std::span<const ProfilePrimitiveCandidate> rows, ProfilePrimitiveValues before,
    ProfilePrimitiveValues after, std::vector<ProfileRecordCandidate>& output,
    String& error, ProfileValidationStatus* outcome)
{
    return run_profile_primitive_candidates(bindings, rows, before, after, error, outcome, &output);
}

bool Runtime::run_profile_primitive_candidates(const PropsetFieldBindings& bindings,
    std::span<const ProfilePrimitiveCandidate> rows, ProfilePrimitiveValues before,
    ProfilePrimitiveValues after, String& error, ProfileValidationStatus* outcome,
    std::vector<ProfileRecordCandidate>* output)
{
    ERRARE("[profile/primitives] validate rows={}", rows.size());
    error.clear();
    if (outcome) { *outcome = ProfileValidationStatus::unavailable; }
    try {
        require_with_context(propsets_ && bindings.generation() == propsets_->generation(), "Primitive policy bindings are stale");
        require_with_context(rows.size() <= propset_edit_elements_limit, "Primitive policy exceeds 16384 rows");
        for (const auto& side : {before, after}) {
            require_with_context(side.integers.size() <= rows.size()
                    && side.reals.size() <= rows.size() - side.integers.size()
                    && side.booleans.size() <= rows.size() - side.integers.size() - side.reals.size(),
                "Primitive policy columns exceed row count");
            require_with_context(std::ranges::all_of(side.reals, [](float v) { return std::isfinite(v); })
                    && std::ranges::all_of(side.booleans, [](uint8_t v) { return v <= 1; }),
                "Invalid primitive policy value");
        }
        // Sort indices, not candidate values: preserve caller row/column order for
        // the profile while checking unique slots and bounded owner/field counts.
        std::vector<size_t> order(rows.size());
        for (size_t i = 0; i < rows.size(); ++i) {
            order[i] = i;
        }
        const auto key = [&](size_t i) { return std::tie(rows[i].owner, rows[i].binding, rows[i].element); };
        std::ranges::sort(order, [&](size_t a, size_t b) { return key(a) < key(b); });
        size_t owners = 0, fields = 0;
        for (size_t i = 0; i < order.size(); ++i) {
            const auto& row = rows[order[i]];
            require_with_context(!i || key(order[i - 1]) != key(order[i]), "Repeated primitive policy slot");
            if (!i || rows[order[i - 1]].owner != row.owner) { ++owners; }
            if (!i || rows[order[i - 1]].owner != row.owner || rows[order[i - 1]].binding != row.binding) { ++fields; }
        }
        require_with_context(owners <= propset_snapshot_objects_limit && fields <= propset_snapshot_fields_limit,
            "Primitive policy exceeds owner or field limits");
        std::array<size_t, 3> before_used{}, after_used{};
        const std::array before_sizes{before.integers.size(), before.reals.size(), before.booleans.size()};
        const std::array after_sizes{after.integers.size(), after.reals.size(), after.booleans.size()};
        bool reads = false;
        size_t writes = 0;
        std::vector<int32_t> cuts;
        cuts.reserve(rows.size() * 2);
        std::vector<ObjectHandle> handles;
        handles.reserve(rows.size());
        for (const auto& row : rows) {
            require_with_context(row.binding < bindings.fields().size(), "Invalid primitive policy binding");
            if (!kernel::objects().valid(row.owner)) {
                if (outcome) { *outcome = ProfileValidationStatus::conflict; }
                require_with_context(false, "Primitive policy owner is unavailable");
            }
            const auto& field = bindings.fields()[row.binding];
            const auto kind = static_cast<size_t>(field.primitive);
            require_with_context(field.shape != PropsetFieldShape::dynamic_array && row.element < field.extent
                    && kind < before_used.size(),
                "Invalid primitive policy field or element");
            require_with_context(row.before == before_used[kind] && before_used[kind] < before_sizes[kind],
                "Primitive policy expected columns are not packed");
            ++before_used[kind];
            const bool read = row.after == UINT32_MAX;
            require_with_context(!reads || read, "Primitive policy writes must precede reads");
            reads |= read;
            if (!read) {
                require_with_context(row.after == after_used[kind] && after_used[kind] < after_sizes[kind],
                    "Primitive policy desired columns are not packed");
                ++after_used[kind];
                ++writes;
            }
            cuts.insert(cuts.end(), {int32_t(row.before), read ? -1 : int32_t(row.after)});
            handles.push_back(row.owner);
        }
        require_with_context(before_used == before_sizes && after_used == after_sizes, "Unused primitive policy values");
        const auto* hook = output ? profile_prepare_primitive_assignments_hook_ : profile_validate_primitive_assignments_hook_;
        if (!writes || !hook) {
            if (output) { output->clear(); }
            if (outcome) { *outcome = ProfileValidationStatus::accepted; }
            return true;
        }
        ScopedRoots roots{*this, 14};
        Vector<Value> args{objects_array(*this, handles, roots)};
        args.push_back(column(*this, rows, string_type(), roots, [&](const auto& row) { return Value::make_string(alloc_string(bindings.fields()[row.binding].schema_name)); }));
        args.push_back(column(*this, rows, string_type(), roots, [&](const auto& row) { return Value::make_string(alloc_string(bindings.fields()[row.binding].field_name)); }));
        args.push_back(column(*this, rows, int_type(), roots, [](const auto& row) { return Value::make_int(int32_t(row.element)); }));
        args.push_back(column(*this, rows, int_type(), roots, [&](const auto& row) { return Value::make_int(int32_t(bindings.fields()[row.binding].primitive)); }));
        args.push_back(column(*this, rows, bool_type(), roots, [](const auto& row) { return Value::make_bool(row.after == UINT32_MAX); }));
        args.push_back(column(*this, std::span<const int32_t>{cuts}, int_type(), roots, [](auto v) { return Value::make_int(v); }));
        for (const auto& side : {before, after}) {
            args.push_back(column(*this, side.integers, int_type(), roots, [](auto v) { return Value::make_int(v); }));
        }
        for (const auto& side : {before, after}) {
            args.push_back(column(*this, side.reals, float_type(), roots, [](auto v) { return Value::make_float(v); }));
        }
        for (const auto& side : {before, after}) {
            args.push_back(column(*this, side.booleans, bool_type(), roots, [](auto v) { return Value::make_bool(v != 0); }));
        }
        const auto result = execute_compiled(profile_hook_module_, hook, args, 10'000'000);
        require_with_context(result.ok(), result.error_message);
        if (!decode_profile_validation(*this, result.value, hook->return_type, roots, error, outcome)) { return false; }
        if (!output) { return true; }
        if (outcome) { *outcome = ProfileValidationStatus::unavailable; }
        const auto selections = field(*this, result.value, "records", type_id("array!(core.replication.DerivedRecords)", false));
        const auto* selected_records = resolve_array(selections);
        require_with_context(selected_records, "Invalid derived record selections");
        std::vector<ProfileRecordCandidate> staged_records;
        if (selected_records->size()) {
            const bool captured = capture_profile_primitive_records(selections, rows.first(writes), args, staged_records, error);
            require_with_context(captured, error);
        }
        *output = std::move(staged_records);
        if (outcome) { *outcome = ProfileValidationStatus::accepted; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_validate_tile_rows(std::span<const AreaTileFieldRow> input, String& error, ProfileValidationStatus* outcome, std::span<const ObjectHandle> removed_objects)
{
    static_assert(int(AreaTileField::invalid) == 11, "Update the profile tile value columns when native fields change");
    ERRARE("[profile/tiles] validate rows={}", input.size());
    error.clear();
    auto status = ProfileValidationStatus::unavailable;
    if (outcome) { *outcome = status; }
    try {
        require_with_context(input.size() <= area_tile_fields_limit, "Tile validation exceeds row limit");
        require_with_context(removed_objects.size() <= 128, "Tile validation exceeds removal limit");
        for (size_t i = 0; i < removed_objects.size(); ++i) {
            require_with_context(kernel::objects().valid(removed_objects[i])
                    && (!i || removed_objects[i - 1] < removed_objects[i]),
                "Tile removal context requires sorted unique live objects");
        }
        if (input.empty()) {
            require_with_context(removed_objects.empty(), "Tile removal context requires candidate rows");
            if (outcome) { *outcome = ProfileValidationStatus::accepted; }
            return true;
        }
        require_with_context(profile_hook_module_ && profile_validate_tile_rows_hook_,
            "Selected profile does not provide tile validation");
        require_with_context(removed_objects.empty() || profile_validate_tile_rows_hook_->param_count == 5,
            "Selected profile does not accept tile removal context");
        const Area* owner = nullptr;
        size_t owners = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            status = ProfileValidationStatus::unavailable;
            const auto& row = input[i];
            ERRARE("[profile/tiles] row={} owner={} cell={}", i, row.owner.to_ull(), row.tile);
            require_with_context(!i || std::tie(input[i - 1].owner, input[i - 1].tile) < std::tie(row.owner, row.tile),
                "Tile validation requires sorted unique owner/cell rows");
            if (!owner || owner->handle() != row.owner) {
                require_with_context(++owners <= area_tile_field_owners_limit, "Tile validation exceeds owner limit");
                status = ProfileValidationStatus::conflict;
                const auto* object = kernel::objects().get_object_base(row.owner);
                owner = object ? object->as_area() : nullptr;
                require_with_context(owner && owner->handle() == row.owner, "Tile validation owner is unavailable");
                require_with_context(owner->width > 0 && owner->height > 0
                        && uint64_t(owner->width) * uint64_t(owner->height) == owner->tiles.size(),
                    "Tile validation grid dimensions do not match storage");
            }
            status = ProfileValidationStatus::conflict;
            require_with_context(row.tile < owner->tiles.size() && row.tile <= INT32_MAX,
                "Tile validation cell is outside the grid");
            require_with_context(owner->tiles[row.tile] == row.before, "Tile validation source changed");
        }
        status = ProfileValidationStatus::unavailable;
        std::vector<ObjectHandle> handles;
        std::vector<int32_t> cells, before, after;
        handles.reserve(input.size());
        cells.reserve(input.size());
        before.reserve(input.size() * area_tile_field_count);
        after.reserve(input.size() * area_tile_field_count);
        const auto pack = [](std::vector<int32_t>& values, const AreaTile& tile) {
            values.insert(values.end(), {tile.id, tile.height, tile.orientation, tile.animloop1, tile.animloop2, tile.animloop3, tile.mainlight1, tile.mainlight2, tile.srclight1, tile.srclight2, int32_t(tile.liquid)});
        };
        for (const auto& row : input) {
            handles.push_back(row.owner);
            cells.push_back(static_cast<int32_t>(row.tile));
            pack(before, row.before);
            pack(after, row.after);
        }
        ScopedRoots roots{*this, 6};
        const auto integers = [&](std::span<const int32_t> values) {
            const auto pointer = create_array_typed(int_type(), values.size());
            auto* array = get_array_typed(pointer);
            require_with_context(array, "Cannot allocate tile validation input");
            const auto value = Value::make_heap(pointer, type_id("array!(int)", false));
            roots.add(value);
            for (const auto integer : values) {
                array->append_value(Value::make_int(integer), *this);
            }
            return value;
        };
        Vector<Value> arguments{objects_array(*this, handles, roots), integers(cells), integers(before), integers(after)};
        if (profile_validate_tile_rows_hook_->param_count == 5) { arguments.push_back(objects_array(*this, removed_objects, roots)); }
        const auto result = execute_compiled(profile_hook_module_, profile_validate_tile_rows_hook_, arguments, 10'000'000);
        require_with_context(result.ok(), result.error_message);
        return decode_profile_validation(*this, result.value, profile_validate_tile_rows_hook_->return_type, roots, error, outcome);
    } catch (const std::bad_alloc& ex) {
        error = error_with_context(ex.what());
        if (outcome) { *outcome = ProfileValidationStatus::unavailable; }
        return false;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (outcome) { *outcome = status; }
        return false;
    }
}

bool Runtime::profile_validate_area_insertions(ObjectHandle area_handle, std::span<const ObjectHandle> objects,
    std::span<const AreaTileFieldRow> tiles, String& error, ProfileValidationStatus* outcome)
{
    ERRARE("[profile/insertions] area={} roots={} tiles={}", area_handle.to_ull(), objects.size(), tiles.size());
    error.clear();
    if (outcome) { *outcome = ProfileValidationStatus::unavailable; }
    try {
        require_with_context(objects.size() <= 128 && tiles.size() <= area_tile_fields_limit, "Insertion validation exceeds limits");
        const auto* area = kernel::objects().get<Area>(area_handle);
        require_with_context(area, "Insertion Area is unavailable");
        auto unique = std::vector<ObjectHandle>{objects.begin(), objects.end()};
        std::sort(unique.begin(), unique.end());
        require_with_context(std::adjacent_find(unique.begin(), unique.end()) == unique.end(), "Duplicate insertion roots");
        for (const auto object : objects) {
            require_with_context(kernel::objects().valid(object), "Insertion root is stale");
        }
        if (objects.empty()) {
            require_with_context(tiles.empty(), "Insertion tile context requires roots");
            if (outcome) { *outcome = ProfileValidationStatus::accepted; }
            return true;
        }
        require_with_context(profile_hook_module_ && profile_validate_area_insertions_hook_, "Selected profile does not provide insertion validation");
        std::vector<int32_t> cells, after;
        cells.reserve(tiles.size());
        after.reserve(tiles.size() * area_tile_field_count);
        for (size_t i = 0; i < tiles.size(); ++i) {
            const auto& row = tiles[i];
            require_with_context(row.owner == area_handle && row.tile < area->tiles.size() && row.tile <= INT32_MAX
                    && (!i || tiles[i - 1].tile < row.tile) && area->tiles[row.tile] == row.before,
                "Insertion candidate rows are stale or malformed");
            cells.push_back(static_cast<int32_t>(row.tile));
            const auto& t = row.after;
            after.insert(after.end(), {t.id, t.height, t.orientation, t.animloop1, t.animloop2, t.animloop3, t.mainlight1, t.mainlight2, t.srclight1, t.srclight2, int32_t(t.liquid)});
        }
        ScopedRoots roots{*this, 4};
        const auto integers = [&](std::span<const int32_t> values) {
            const auto pointer = create_array_typed(int_type(), values.size());
            auto* array = get_array_typed(pointer);
            require_with_context(array, "Cannot allocate insertion validation input");
            const auto value = Value::make_heap(pointer, type_id("array!(int)", false));
            roots.add(value);
            for (const auto integer : values) {
                array->append_value(Value::make_int(integer), *this);
            }
            return value;
        };
        Vector<Value> arguments{Value::make_object(area_handle), objects_array(*this, objects, roots), integers(cells), integers(after)};
        const auto result = execute_compiled(profile_hook_module_, profile_validate_area_insertions_hook_, arguments, 10'000'000);
        require_with_context(result.ok(), result.error_message);
        return decode_profile_validation(*this, result.value, profile_validate_area_insertions_hook_->return_type, roots, error, outcome);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_prepare_area_duplicates(ObjectHandle area, std::span<const ObjectHandle> sources,
    std::span<const ObjectHandle> copies, String& error, ProfileValidationStatus* outcome)
{
    ERRARE("[profile/duplicates] area={} sources={} copies={}", area.to_ull(), sources.size(), copies.size());
    error.clear();
    if (outcome) { *outcome = ProfileValidationStatus::unavailable; }
    try {
        require_with_context(sources.size() <= 128 && sources.size() == copies.size(), "Invalid duplicate batch shape");
        require_with_context(kernel::objects().get<Area>(area), "Duplicate Area is unavailable");
        std::vector<ObjectHandle> unique;
        unique.reserve(sources.size() * 2);
        for (size_t i = 0; i < sources.size(); ++i) {
            ERRARE("[profile/duplicates] row={} source={} copy={}", i, sources[i].to_ull(), copies[i].to_ull());
            require_with_context(sources[i].type == copies[i].type
                    && area_membership_index(sources[i].type) < area_membership_types.size()
                    && kernel::objects().valid(sources[i]) && kernel::objects().valid(copies[i]),
                "Duplicate roots are stale or have incompatible types");
            const auto* source = kernel::objects().components().find_spatial(sources[i]);
            const auto* copy = kernel::objects().components().find_spatial(copies[i]);
            require_with_context(source && source->area == area.id && copy && copy->area == object_invalid,
                "Duplicate requires area sources and detached copies");
            unique.push_back(sources[i]);
            unique.push_back(copies[i]);
        }
        std::sort(unique.begin(), unique.end());
        require_with_context(std::adjacent_find(unique.begin(), unique.end()) == unique.end(), "Duplicate roots alias or repeat");
        if (sources.empty()) {
            if (outcome) { *outcome = ProfileValidationStatus::accepted; }
            return true;
        }
        require_with_context(profile_hook_module_ && profile_prepare_area_duplicates_hook_, "Selected profile does not provide duplicate preparation");
        ScopedRoots roots{*this, 3};
        Vector<Value> arguments{Value::make_object(area), objects_array(*this, sources, roots), objects_array(*this, copies, roots)};
        const auto result = execute_compiled(profile_hook_module_, profile_prepare_area_duplicates_hook_, arguments, 10'000'000);
        require_with_context(result.ok(), result.error_message);
        return decode_profile_validation(*this, result.value, profile_prepare_area_duplicates_hook_->return_type, roots, error, outcome);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_prepare_area_placements(ObjectHandle area, std::span<const ObjectSpatialState> poses,
    String& error, ProfileValidationStatus* outcome)
{
    ERRARE("[profile/placements] area={} rows={}", area.to_ull(), poses.size());
    error.clear();
    if (outcome) { *outcome = ProfileValidationStatus::unavailable; }
    try {
        require_with_context(poses.size() <= 128 && kernel::objects().get<Area>(area), "Invalid placement batch or Area");
        std::vector<ObjectHandle> owners;
        const auto finite = [](glm::vec3 value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); };
        for (const auto& row : poses) {
            ERRARE("[profile/placements] owner={}", row.owner.to_ull());
            const auto* spatial = kernel::objects().components().find_spatial(row.owner);
            require_with_context(kernel::objects().valid(row.owner) && area_membership_index(row.owner.type) < area_membership_types.size()
                    && spatial && spatial->area == object_invalid && row.area == area.id
                    && finite(row.position) && finite(row.orientation) && finite(row.scale)
                    && row.scale.x > 0 && row.scale.y > 0 && row.scale.z > 0
                    && std::ranges::find(owners, row.owner) == owners.end(),
                "Placement requires unique detached roots and finite positive poses");
            owners.push_back(row.owner);
        }
        if (poses.empty()) {
            if (outcome) { *outcome = ProfileValidationStatus::accepted; }
            return true;
        }
        require_with_context(profile_hook_module_ && profile_prepare_area_placements_hook_, "Selected profile does not provide placement preparation");
        ScopedRoots roots{*this, 3};
        const auto objects = objects_array(*this, owners, roots);
        const auto pointer = create_array_typed(float_type(), poses.size() * 9);
        auto* values = get_array_typed(pointer);
        require_with_context(values, "Cannot allocate placement pose input");
        const auto packed = Value::make_heap(pointer, type_id("array!(float)", false));
        roots.add(packed);
        for (const auto& row : poses) {
            for (const auto vector : {row.position, row.orientation, row.scale}) {
                for (int i = 0; i < 3; ++i) {
                    values->append_value(Value::make_float(vector[i]), *this);
                }
            }
        }
        Vector<Value> arguments{Value::make_object(area), objects, packed};
        const auto result = execute_compiled(profile_hook_module_, profile_prepare_area_placements_hook_, arguments, 10'000'000);
        require_with_context(result.ok(), result.error_message);
        return decode_profile_validation(*this, result.value, profile_prepare_area_placements_hook_->return_type, roots, error, outcome);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_tile_assignments(std::vector<TileFieldDefinition>& output, String& error)
{
    ERRARE("[profile/tile-assignments] read selected profile declarations");
    try {
        std::vector<TileFieldDefinition> staged;
        if (profile_tile_assignments_hook_) {
            auto result = execute_compiled(profile_hook_module_, profile_tile_assignments_hook_, {}, 10'000'000);
            require_with_context(result.ok(), result.error_message);
            require_with_context(result.value.type_id == profile_tile_assignments_hook_->return_type
                    && result.value.storage == ValueStorage::heap && result.value.data.hptr.value,
                "Invalid tile assignment declaration result");
            ScopedRoots roots{*this, 1};
            roots.add(result.value);
            const auto count = array_size(result.value.data.hptr);
            require_with_context(count <= size_t(AreaTileField::invalid), "Tile assignments exceed native field count");
            staged.resize(count);
            constexpr size_t limit = 16384;
            size_t bytes = staged.capacity() * sizeof(TileFieldDefinition);
            require_with_context(bytes <= limit, "Tile declarations exceed 16 KiB");
            const auto text = [&](const Value& row, StringView member) {
                const auto value = field(*this, row, member, string_type());
                require_with_context(value.storage == ValueStorage::heap && value.data.hptr.value, "Invalid tile declaration string storage");
                const auto source = get_string_view(value.data.hptr);
                require_with_context(!source.empty() && source.size() <= 256 && source.find('\0') == source.npos
                        && string::valid_utf8(source),
                    "Tile names must contain 1..256 UTF-8 bytes without NUL");
                std::string copied{source};
                require_with_context(copied.capacity() < limit - bytes, "Tile declarations exceed 16 KiB");
                bytes += copied.capacity() + 1;
                return copied;
            };
            for (size_t i = 0; i < count; ++i) {
                ERRARE("[profile/tile-assignments] row={}", i);
                const auto row = element(*this, result.value, i);
                auto& destination = staged[i];
                destination.schema = text(row, "schema");
                destination.field = text(row, "field");
                const auto storage = field(*this, row, "storage", int_type());
                require_with_context(storage.data.ival >= 0 && storage.data.ival < int32_t(AreaTileField::invalid), "Unknown native tile storage selector");
                destination.storage = static_cast<AreaTileField>(storage.data.ival);
                if (field(*this, row, "bounded", bool_type()).data.bval) {
                    destination.domain = TileIntegerDomain{field(*this, row, "minimum", int_type()).data.ival,
                        field(*this, row, "maximum", int_type()).data.ival};
                }
            }
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_creature_classes(std::span<const ObjectHandle> input,
    std::span<CreatureClassState> output, String& error)
{
    ERRARE("[profile/classes] capture owners={} output={}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= creature_classes_batch_limit,
            "Invalid class state batch capacity");
        if (input.empty()) { return true; }
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[profile/classes] batch={} owner={}", i, input[i].to_ull());
            const auto* object = kernel::objects().get_object_base(input[i]);
            require_with_context(input[i].type == ObjectType::creature && input[i].id != object_invalid
                    && input[i].version != ObjectHandle::max_version && object && object->handle() == input[i],
                "Invalid or stale class state owner");
            require_with_context(std::find(input.begin(), input.begin() + i, input[i]) == input.begin() + i,
                "Repeated class state owner");
        }
        ScopedRoots roots{*this, 2};
        const auto values = run(*this, profile_hook_module_, profile_creature_classes_hook_,
            {objects_array(*this, input, roots)}, input.size(), roots);
        std::vector<CreatureClassState> staged(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[profile/classes] batch={} owner={}", i, input[i].to_ull());
            auto& state = staged[i];
            state.owner = input[i];
            const auto rows = field(*this, element(*this, values, i), "rows", type_id("array!(core.creature_classes.Level)", false));
            require_with_context(rows.storage == ValueStorage::heap && rows.data.hptr.value != 0, "Invalid class state rows");
            const auto count = array_size(rows.data.hptr);
            require_with_context(count <= creature_classes_rows_limit, "Class state row count exceeds limit");
            state.rows.reserve(count);
            for (size_t j = 0; j < count; ++j) {
                ERRARE("[profile/classes] row={}", j);
                const auto row = element(*this, rows, j);
                state.rows.push_back({field(*this, row, "slot", int_type()).data.ival,
                    field(*this, row, "class_id", int_type()).data.ival,
                    field(*this, row, "level", int_type()).data.ival});
            }
        }
        if (!validate_creature_classes(staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_class_rules(std::span<const int32_t> input,
    std::span<CreatureClassRule> output, String& error)
{
    ERRARE("[profile/classes] local rules={} output={}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= creature_class_rules_limit,
            "Invalid class rule batch capacity");
        if (input.empty()) { return true; }
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[profile/classes] rule={} id={}", i, input[i]);
            require_with_context(input[i] >= 0, "Invalid class rule ID");
        }
        ScopedRoots roots{*this, 2};
        const auto ids = column(*this, input, int_type(), roots, [](int32_t id) { return Value::make_int(id); });
        const auto values = run(*this, profile_hook_module_, profile_class_rules_hook_, {ids}, input.size(), roots);
        std::vector<CreatureClassRule> staged(input.size());
        size_t bytes = staged.size() * sizeof(CreatureClassRule);
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[profile/classes] rule={} id={}", i, input[i]);
            const auto row = element(*this, values, i);
            auto& rule = staged[i];
            rule.minimum_level = field(*this, row, "minimum_level", int_type()).data.ival;
            rule.maximum_level = field(*this, row, "maximum_level", int_type()).data.ival;
            const auto label = field(*this, row, "label", string_type());
            require_with_context(label.storage == ValueStorage::heap && label.data.hptr.value != 0, "Invalid class label storage");
            const auto text = get_string_view(label.data.hptr);
            require_with_context(text.size() <= creature_class_text_limit && text.size() < creature_class_bytes_limit - bytes,
                "Class rule text exceeds limit");
            bytes += text.size() + 1;
            rule.label = text;
        }
        if (!validate_creature_class_rules(staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_object_inspections(std::span<const ObjectInspectionSelection> input,
    std::span<ObjectInspection> output, String& error)
{
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= object_inspection_batch_limit,
            "Invalid inspection batch size");
        if (input.empty()) { return true; }
        std::vector<ObjectHandle> handles;
        handles.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto* object = kernel::objects().get_object_base(input[i].object);
            require_with_context(valid_object_inspection_selection(input[i]) && object && object->handle() == input[i].object,
                "Invalid or stale inspection selection");
            require_with_context(std::find(input.begin(), input.begin() + i, input[i]) == input.begin() + i,
                "Repeated inspection selection");
            handles.push_back(input[i].object);
        }
        ScopedRoots roots{*this, 4};
        Vector<Value> args{objects_array(*this, handles, roots)};
        args.push_back(column(*this, input, int_type(), roots, [](const auto& row) { return Value::make_int(static_cast<int32_t>(row.surface)); }));
        args.push_back(column(*this, input, int_type(), roots, [](const auto& row) { return Value::make_int(static_cast<int32_t>(row.language)); }));
        const auto values = run(*this, profile_hook_module_, profile_object_inspections_hook_, args, input.size(), roots);
        std::vector<ObjectInspection> staged(input.size());
        size_t bytes = staged.size() * sizeof(ObjectInspection);
        for (size_t i = 0; i < input.size(); ++i) {
            auto& view = staged[i];
            view.selection = input[i];
            inspection_rows(*this, values, i, view.rows, bytes);
        }
        // Include allocator capacities, UTF-8 and inserted headings before
        // publishing any row. The budget concerns owned output, not VM scratch.
        if (!validate_object_inspections(staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool Runtime::profile_information(std::span<const NamedInspectionSelection> input,
    std::span<NamedInspection> output, String& error)
{
    ERRARE("[profile/information] input {} output {} limit {}", input.size(), output.size(), object_inspection_batch_limit);
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= object_inspection_batch_limit,
            "Invalid information batch capacity");
        if (input.empty()) { return true; }
        std::vector<NamedInspection> staged(input.size());
        std::vector<ObjectHandle> handles;
        handles.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& selected = input[i];
            ERRARE("[profile/information] selection {} owner {} view '{}' client {}", i,
                selected.object.to_ull(), std::string_view{selected.view}, uint32_t(selected.client));
            require_with_context(valid_named_inspection_selection(selected), "Invalid named information selection");
            const auto* object = kernel::objects().get_object_base(selected.object);
            require_with_context(object && object->handle() == selected.object, "Invalid or stale information owner");
            staged[i].selection = selected;
            handles.push_back(selected.object);
        }
        // Check identifiers, duplicate selections and retained input capacity before calling profile code.
        if (!validate_named_inspections(staged, error)) { return false; }
        ScopedRoots roots{*this, 5};
        Vector<Value> args{objects_array(*this, handles, roots)};
        args.push_back(column(*this, input, string_type(), roots, [&](const auto& row) { return Value::make_string(alloc_string(row.view)); }));
        args.push_back(column(*this, input, int_type(), roots, [](const auto& row) { return Value::make_int(row.client); }));
        args.push_back(column(*this, input, int_type(), roots, [](const auto& row) { return Value::make_int(static_cast<int32_t>(row.language)); }));
        const auto values = run(*this, profile_hook_module_, profile_information_hook_, args, input.size(), roots);
        size_t bytes = staged.size() * sizeof(NamedInspection);
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[profile/information] result {} owner {} view '{}'", i, input[i].object.to_ull(), std::string_view{input[i].view});
            const auto size = staged[i].selection.view.capacity() + 1;
            require_with_context(size <= object_inspection_bytes_limit - bytes, "Information selection storage exceeds limit");
            bytes += size;
            inspection_rows(*this, values, i, staged[i].rows, bytes);
        }
        if (!validate_named_inspections(staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::profile_model_uses(std::span<const SceneModelSelection> input,
    std::span<int32_t> output, String& error)
{
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= display_limit, "Invalid model use batch size");
        if (input.empty()) { return true; }
        ScopedRoots roots{*this, 7};
        Vector<Value> args;
        for (auto member : {&SceneModelSelection::type, &SceneModelSelection::kind, &SceneModelSelection::slot, &SceneModelSelection::part}) {
            args.push_back(column(*this, input, int_type(), roots, [member](const auto& row) { return Value::make_int(row.*member); }));
        }
        for (auto member : {&SceneModelSelection::humanoid, &SceneModelSelection::hand_item_visible}) {
            args.push_back(column(*this, input, bool_type(), roots, [member](const auto& row) { return Value::make_bool(row.*member); }));
        }
        const auto values = run(*this, profile_hook_module_, profile_model_uses_hook_, args, input.size(), roots);
        std::vector<int32_t> staged(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto value = element(*this, values, i);
            require_with_context(value.type_id == int_type() && value.data.ival >= 0 && value.data.ival <= 3, "Invalid profile model use");
            staged[i] = value.data.ival;
        }
        std::ranges::copy(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool Runtime::profile_object_lists(std::span<const ObjectListSelection> input,
    std::span<ObjectListPage> output, String& error)
{
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= object_list_batch_limit, "Invalid object list batch size");
        if (input.empty()) { return true; }
        std::vector<ObjectHandle> handles;
        handles.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto* owner = kernel::objects().get_object_base(input[i].owner);
            require_with_context(valid_object_list_selection(input[i]) && owner && owner->handle() == input[i].owner, "Invalid or stale object list selection");
            require_with_context(std::find(input.begin(), input.begin() + i, input[i]) == input.begin() + i, "Repeated object list selection");
            handles.push_back(input[i].owner);
        }
        ScopedRoots roots{*this, 6};
        Vector<Value> args{objects_array(*this, handles, roots)};
        args.push_back(column(*this, input, int_type(), roots, [](const auto& row) { return Value::make_int(static_cast<int32_t>(row.surface)); }));
        args.push_back(column(*this, input, int_type(), roots, [](const auto& row) { return Value::make_int(static_cast<int32_t>(row.language)); }));
        args.push_back(column(*this, input, int_type(), roots, [](const auto& row) { return Value::make_int(static_cast<int32_t>(row.first)); }));
        args.push_back(column(*this, input, int_type(), roots, [](const auto& row) { return Value::make_int(static_cast<int32_t>(row.count)); }));
        const auto values = run(*this, profile_hook_module_, profile_object_lists_hook_, args, input.size(), roots);
        std::vector<ObjectListPage> staged(input.size());
        size_t bytes = staged.size() * sizeof(ObjectListPage);
        const auto account = [&](size_t count, size_t width) {
            require_with_context(count <= (object_list_bytes_limit - bytes) / width, "Object list storage exceeds limit");
            bytes += count * width;
        };
        for (size_t i = 0; i < input.size(); ++i) {
            auto& page = staged[i];
            page.selection = input[i];
            const auto source = element(*this, values, i);
            const auto total = field(*this, source, "total", int_type()).data.ival;
            require_with_context(total >= 0 && page.selection.first <= static_cast<uint32_t>(total), "Invalid object list range");
            page.total = static_cast<uint32_t>(total);
            const auto rows = field(*this, source, "rows", type_id("array!(core.object_list.Row)", false));
            require_with_context(rows.storage == ValueStorage::heap && rows.data.hptr.value != 0, "Invalid object list rows");
            const auto count = array_size(rows.data.hptr);
            require_with_context(count == std::min(page.selection.count, page.total - page.selection.first), "Object list page is incomplete");
            account(count, sizeof(ObjectListRow));
            page.rows.resize(count);
            for (size_t j = 0; j < count; ++j) {
                const auto row = element(*this, rows, j);
                auto& out = page.rows[j];
                out.member = field(*this, row, "member", object_type()).data.oval;
                const auto mask = field(*this, row, "enabled_mask", int_type()).data.ival;
                require_with_context(mask >= 0 && mask <= 15, "Invalid object list cell availability");
                out.enabled_mask = static_cast<uint8_t>(mask);
                if (page.selection.surface == ObjectListSurface::store_inventory) {
                    const auto* member = kernel::objects().get_object_base(out.member);
                    require_with_context(member && member->handle() == out.member, "Stale object list member");
                } else {
                    require_with_context(out.member == ObjectHandle{}, "Unexpected value list member");
                }
                constexpr std::array names{"cell0", "cell1", "cell2", "cell3"};
                for (size_t k = 0; k < names.size(); ++k) {
                    const auto value = field(*this, row, names[k], string_type());
                    require_with_context(value.storage == ValueStorage::heap && value.data.hptr.value != 0, "Invalid object list text");
                    const auto text = get_string_view(value.data.hptr);
                    require_with_context(text.size() <= object_list_text_limit, "Object list text exceeds limit");
                    account(text.size() + 1, 1);
                    out.cells[k] = text;
                }
            }
        }
        if (!validate_object_lists(staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool Runtime::profile_toolset_models(std::span<const ToolsetModelSelection> input,
    std::span<ToolsetModelDisplay> output, String& error)
{
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= display_limit, "Invalid toolset model batch size");
        if (input.empty()) { return true; }
        ScopedRoots roots{*this, 4};
        Vector<Value> args;
        args.push_back(column(*this, input, int_type(), roots, [](const auto& row) { return Value::make_int(row.type); }));
        for (auto member : {&ToolsetModelSelection::positional, &ToolsetModelSelection::random_position}) {
            args.push_back(column(*this, input, bool_type(), roots, [member](const auto& row) { return Value::make_bool(row.*member); }));
        }
        const auto values = run(*this, profile_hook_module_, profile_toolset_models_hook_, args, input.size(), roots);
        std::vector<ToolsetModelDisplay> staged(input.size());
        size_t bytes = input.size() * sizeof(ToolsetModelDisplay);
        for (size_t i = 0; i < input.size(); ++i) {
            const auto value = element(*this, values, i);
            auto& row = staged[i];
            const auto name = field(*this, value, "model", string_type());
            const auto text = get_string_view(name.data.hptr);
            require_with_context(text.size() <= Resref::maximum_size && text.find('\0') == text.npos
                    && text.size() + 1 <= display_bytes_limit - bytes,
                "Invalid toolset model name or storage limit");
            row.model = text;
            string::tolower(&row.model);
            bytes += row.model.capacity() + 1;
            require_with_context(bytes <= display_bytes_limit, "Toolset model storage limit exceeded");
            row.scale = field(*this, value, "scale", float_type()).data.fval;
            require_with_context(std::isfinite(row.scale) && row.scale > 0, "Invalid toolset model scale");
            row.render = field(*this, value, "render", bool_type()).data.bval;
        }
        std::move(staged.begin(), staged.end(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool Runtime::profile_creature_models(std::span<const CreatureModelSelection> input,
    std::span<CreatureModelDisplay> output, String& error)
{
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= display_limit,
            "Profile creature model batch capacity mismatch or limit exceeded");
        if (input.empty()) { return true; }
        ScopedRoots roots{*this, 3};
        const auto integers = type_id("array!(int)", false);
        const auto appearances = Value::make_heap(create_array_typed(int_type(), input.size()), integers);
        roots.add(appearances);
        const auto variants = Value::make_heap(create_array_typed(int_type(), input.size()), integers);
        roots.add(variants);
        auto* appearance_array = get_array_typed(appearances.data.hptr);
        auto* variant_array = get_array_typed(variants.data.hptr);
        require_with_context(appearance_array && variant_array, "Cannot allocate creature model input");
        for (const auto& row : input) {
            appearance_array->append_value(Value::make_int(row.appearance), *this);
            variant_array->append_value(Value::make_int(row.body_variant), *this);
        }
        const auto values = run(*this, profile_hook_module_, profile_creature_models_hook_,
            {appearances, variants}, input.size(), roots);
        std::vector<CreatureModelDisplay> staged(input.size());
        size_t bytes = staged.size() * sizeof(CreatureModelDisplay);
        for (size_t i = 0; i < input.size(); ++i) {
            const auto value = element(*this, values, i);
            auto& row = staged[i];
            const auto diagnostic = field(*this, value, "error", string_type());
            const auto message = get_string_view(diagnostic.data.hptr);
            require_with_context(message.size() + 1 <= display_bytes_limit - bytes, "Creature model diagnostic exceeds limit");
            row.error = message;
            bytes += row.error.capacity() + 1;
            require_with_context(bytes <= display_bytes_limit, "Creature model storage exceeds limit");
            const auto models = field(*this, value, "models", type_id("array!(string)", false));
            const auto count = array_size(models.data.hptr);
            require_with_context(count <= display_limit && count * sizeof(std::string) <= display_bytes_limit - bytes,
                "Creature model candidates exceed limit");
            require_with_context(row.error.empty() ? count > 0 : count == 0, "Invalid creature model candidates/diagnostic");
            row.models.reserve(count);
            bytes += count * sizeof(std::string);
            for (size_t candidate = 0; candidate < count; ++candidate) {
                const auto name_value = element(*this, models, candidate);
                require_with_context(name_value.type_id == string_type(), "Creature model candidate is not a string");
                const auto name = get_string_view(name_value.data.hptr);
                require_with_context(!name.empty() && name.size() <= Resref::maximum_size
                        && name.size() + 1 <= display_bytes_limit - bytes,
                    "Invalid creature model candidate name or storage limit");
                row.models.emplace_back(name);
                string::tolower(&row.models.back());
                bytes += row.models.back().capacity() + 1;
                require_with_context(bytes <= display_bytes_limit, "Creature model storage exceeds limit");
            }
            row.humanoid = field(*this, value, "humanoid", bool_type()).data.bval;
            row.hand_item_visible = field(*this, value, "hand_item_visible", bool_type()).data.bval;
            row.wing_tail_scale = field(*this, value, "wing_tail_scale", float_type()).data.fval;
            row.helmet_scale = field(*this, value, "helmet_scale", float_type()).data.fval;
            row.hand_item_scale = field(*this, value, "hand_item_scale", float_type()).data.fval;
            for (const float scale : {row.wing_tail_scale, row.helmet_scale, row.hand_item_scale}) {
                require_with_context(std::isfinite(scale) && scale >= 0, "Invalid creature model scale");
            }
        }
        std::move(staged.begin(), staged.end(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

void Runtime::load_profile_creature_animations(const CompiledFunction* hook)
{
    CreatureAnimationSet staged{};
    if (hook) {
        ScopedRoots roots{*this, 1};
        auto result = execute_compiled(profile_hook_module_, hook, {}, 10'000'000);
        if (!result.ok()) { throw std::runtime_error(error_with_context(result.error_message)); }
        require_with_context(result.value.type_id == hook->return_type && result.value.storage == ValueStorage::heap,
            "Invalid profile creature animations");
        roots.add(result.value);
        const auto count = result.value.data.hptr.value ? array_size(result.value.data.hptr) : 0;
        require_with_context(count <= staged.rows.size(), "Too many creature motions");
        for (size_t i = 0; i < count; ++i) {
            const auto value = element(*this, result.value, i);
            const auto motion = field(*this, value, "motion", int_type()).data.ival;
            require_with_context(motion >= 0 && static_cast<size_t>(motion) < staged.rows.size(), "Invalid creature motion");
            auto& row = staged.rows[motion];
            require_with_context(row.clips.empty(), "Repeated creature motion");
            row.delay = field(*this, value, "delay", float_type()).data.fval;
            row.duration = field(*this, value, "duration", float_type()).data.fval;
            require_with_context(std::isfinite(row.delay) && row.delay >= 0 && std::isfinite(row.duration) && row.duration >= 0,
                "Invalid creature animation window");
            const auto read_clips = [&](const char* key, std::vector<std::string>& out) {
                const auto clips = field(*this, value, key, type_id("array!(string)", false));
                const auto size = clips.data.hptr.value ? array_size(clips.data.hptr) : 0;
                require_with_context(size <= 16, "Too many creature animation candidates");
                out.reserve(size);
                for (size_t j = 0; j < size; ++j) {
                    const auto clip = element(*this, clips, j);
                    require_with_context(clip.data.hptr.value != 0, "Missing creature animation name");
                    const auto name = get_string_view(clip.data.hptr);
                    require_with_context(!name.empty() && name.size() <= 64, "Invalid creature animation name");
                    out.emplace_back(name);
                }
            };
            read_clips("clips", row.clips);
            require_with_context(!row.clips.empty(), "Missing creature animation candidates");
            read_clips("alternate_clips", row.alternate_clips);
        }
    }
    creature_animations_ = std::move(staged);
}

bool Runtime::profile_startup_models(Vector<String>& output, String& error)
{
    error.clear();
    if (!profile_startup_models_hook_) {
        output.clear();
        return true;
    }
    try {
        ScopedRoots roots{*this, 1};
        auto result = execute_compiled(profile_hook_module_, profile_startup_models_hook_, {}, 10'000'000);
        if (!result.ok()) { throw std::runtime_error(error_with_context(result.error_message)); }
        require_with_context(result.value.type_id == profile_startup_models_hook_->return_type
                && result.value.storage == ValueStorage::heap,
            "Profile startup models returned the wrong type");
        roots.add(result.value);
        const auto count = array_size(result.value.data.hptr);
        require_with_context(count <= display_limit, "Profile startup model count exceeds display limit");
        Vector<String> staged;
        staged.reserve(count);
        size_t bytes = count * sizeof(String);
        absl::flat_hash_set<String> seen;
        for (size_t i = 0; i < count; ++i) {
            const auto value = element(*this, result.value, i);
            require_with_context(value.type_id == string_type() && value.storage == ValueStorage::heap,
                "Profile startup model is not a string");
            const auto name = get_string_view(value.data.hptr);
            require_with_context(!name.empty() && name.size() <= Resref::maximum_size
                    && name.size() + 1 <= display_bytes_limit - bytes,
                "Invalid profile startup model name or storage limit");
            String canonical{name};
            string::tolower(&canonical);
            bytes += canonical.capacity() + 1;
            require_with_context(bytes <= display_bytes_limit, "Profile startup model storage limit exceeded");
            if (seen.insert(canonical).second) { staged.push_back(std::move(canonical)); }
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool Runtime::profile_object_animations(std::span<const ObjectHandle> input, std::span<Resref> output, String& error)
{
    ERRARE("[profile/display] animations for {} owners", input.size());
    if (!profile_display_hooks_[4]) {
        error.clear();
        try {
            require_with_context(input.size() == output.size(), "Animation projection capacity mismatch");
            check_handles(input, ObjectType::invalid);
            std::vector<Resref> staged(input.size());
            const auto& components = kernel::objects().components();
            for (size_t i = 0; i < input.size(); ++i) {
                if (const auto* visual = components.find_visual(input[i])) { staged[i] = visual->hold_animation; }
            }
            std::ranges::copy(staged, output.begin());
            return true;
        } catch (const std::exception& ex) {
            error = error_with_context(ex.what());
            return false;
        }
    }
    return project(*this, profile_hook_module_, profile_display_hooks_[4], ObjectType::invalid, input, output, error,
        [&](const Value& value, Resref& row, size_t&) {
            require_with_context(value.type_id == string_type() && value.storage == ValueStorage::heap && value.data.hptr.value,
                "Invalid profile animation name type");
            const auto name = get_string_view(value.data.hptr);
            require_with_context(name.size() <= Resref::maximum_size && name.find('\0') == name.npos && nw::string::valid_utf8(name),
                "Invalid profile animation name");
            row = Resref{name};
        });
}

bool Runtime::profile_item_displays(std::span<const ObjectHandle> input, std::span<int32_t> output, String& error)
{
    return project(*this, profile_hook_module_, profile_display_hooks_[0], ObjectType::item, input, output, error,
        [&](const Value& value, int32_t& row, size_t&) {
            require_with_context(value.type_id == int_type() && value.data.ival >= 0 && value.data.ival <= 2, "Invalid profile item display pose");
            row = value.data.ival;
        });
}

bool Runtime::profile_marker_displays(std::span<const ObjectHandle> input, std::span<ObjectMarkerDisplay> output, String& error)
{
    return project(*this, profile_hook_module_, profile_display_hooks_[1], ObjectType::waypoint, input, output, error,
        [&](const Value& value, ObjectMarkerDisplay& row, size_t& bytes) {
            const auto model = field(*this, value, "model", type_id("core.types.ResRef", false));
            const auto* reference = static_cast<const Resref*>(get_value_data_ptr(model));
            require_with_context(reference != nullptr, "Invalid profile marker model");
            row.appearance = field(*this, value, "appearance", int_type()).data.ival;
            const auto diagnostic = field(*this, value, "error", string_type());
            const auto text = get_string_view(diagnostic.data.hptr);
            require_with_context(text.size() <= Resref::maximum_size && reference->length() <= Resref::maximum_size
                    && text.size() + reference->length() + 2 <= display_bytes_limit - bytes,
                "Profile marker storage limit exceeded");
            row.model = reference->view();
            row.error = text;
            bytes += row.model.capacity() + row.error.capacity() + 2;
            require_with_context(bytes <= display_bytes_limit, "Profile marker storage limit exceeded");
            require_with_context(row.valid() || (!row.error.empty() && row.model.empty()), "Invalid profile marker fallback");
        });
}

bool Runtime::profile_sound_displays(std::span<const ObjectHandle> input, std::span<ObjectSoundDisplay> output, String& error)
{
    return project(*this, profile_hook_module_, profile_display_hooks_[2], ObjectType::sound, input, output, error,
        [&](const Value& value, ObjectSoundDisplay& row, size_t&) {
            require_with_context(field(*this, value, "valid", bool_type()).data.bval, "Required profile sound display is unavailable");
            row.distance_min = field(*this, value, "distance_min", float_type()).data.fval;
            row.distance_max = field(*this, value, "distance_max", float_type()).data.fval;
            row.elevation = field(*this, value, "elevation", float_type()).data.fval;
            row.positional = field(*this, value, "positional", bool_type()).data.bval;
            row.random_position = field(*this, value, "random_position", bool_type()).data.bval;
            require_with_context(std::isfinite(row.distance_min) && std::isfinite(row.distance_max) && std::isfinite(row.elevation)
                    && row.distance_min >= 0 && row.distance_max >= row.distance_min,
                "Invalid profile sound display range");
        });
}

bool Runtime::profile_creature_names(std::span<const ObjectNameSelection> input, std::span<LocString> output, String& error)
{
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= 128, "Invalid profile name batch");
        if (input.empty()) { return true; }
        std::vector<ObjectHandle> handles;
        std::vector<std::pair<uint64_t, bool>> keys;
        handles.reserve(input.size());
        keys.reserve(input.size());
        for (const auto& selection : input) {
            require_with_context(selection.object.type == ObjectType::creature && kernel::objects().valid(selection.object), "Invalid profile name handle");
            handles.push_back(selection.object);
            keys.emplace_back(selection.object.to_ull(), selection.last);
        }
        std::ranges::sort(keys);
        require_with_context(std::ranges::adjacent_find(keys) == keys.end(), "Repeated profile name selection");
        ScopedRoots roots{*this, 3};
        const auto objects = objects_array(*this, handles, roots);
        const auto pointer = create_array_typed(bool_type(), input.size());
        auto* array = get_array_typed(pointer);
        require_with_context(array != nullptr, "Cannot allocate profile name fields");
        const auto fields = Value::make_heap(pointer, type_id("array!(bool)", false));
        roots.add(fields);
        for (const auto& selection : input) {
            array->append_value(Value::make_bool(selection.last), *this);
        }
        const auto values = run(*this, profile_hook_module_, profile_display_hooks_[3], {objects, fields}, input.size(), roots);
        std::vector<LocString> staged(input.size());
        size_t bytes = staged.size() * sizeof(LocString);
        for (size_t i = 0; i < input.size(); ++i) {
            const auto value = element(*this, values, i);
            require_with_context(value.type_id == type_id("core.types.TextRef", false), "Invalid profile name type");
            const auto* reference = static_cast<const TextRef*>(get_value_data_ptr(value));
            require_with_context(reference != nullptr, "Invalid profile name reference");
            if (!reference->valid()) { continue; } // Empty authored name, no catalog entry.
            const auto* text = kernel::strings().authored_text(*reference);
            require_with_context(text && text->size() <= 20, "Invalid profile authored name");
            require_with_context(text->size() <= (1024 * 1024 - bytes) / sizeof(LocString::LocStringPair), "Profile name storage limit exceeded");
            bytes += text->size() * sizeof(LocString::LocStringPair);
            for (const auto& [language, string] : *text) {
                (void)language;
                require_with_context(string.size() <= 16 * 1024 && string.size() + 1 <= 1024 * 1024 - bytes, "Profile name storage limit exceeded");
                bytes += string.size() + 1;
            }
            staged[i] = *text; // Copy only after checking the borrowed authored data.
        }
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw::smalls

namespace nw {

const CreatureAnimationSet& creature_animations()
{
    static const CreatureAnimationSet empty{};
    const auto* runtime = kernel::services().get<smalls::Runtime>();
    return runtime ? runtime->profile_creature_animations() : empty;
}

bool read_marker_displays(std::span<const ObjectHandle> markers,
    std::span<ObjectMarkerDisplay> states)
{
    if (markers.size() != states.size()) {
        return false;
    }
    auto& runtime = kernel::runtime();
    auto& objects = kernel::objects();
    bool all_valid = true;
    for (size_t i = 0; i < markers.size(); ++i) {
        states[i] = {};
        const auto handle = markers[i];
        const auto* object = objects.get_object_base(handle);
        if (handle.type != ObjectType::waypoint || !object || object->handle() != handle) {
            states[i].error = "Waypoint handle is not live";
            all_valid = false;
            continue;
        }
        String error;
        ObjectMarkerDisplay row{};
        if (!runtime.profile_marker_displays(std::span{&handle, 1}, std::span{&row, 1}, error)) {
            states[i].error = error.empty() ? "Waypoint marker display is unavailable" : std::string{error};
            all_valid = false;
            continue;
        }
        states[i] = std::move(row);
        all_valid = states[i].valid() && all_valid;
    }
    return all_valid;
}

ObjectSoundDisplayBatchStats read_sound_displays(
    std::span<const ObjectHandle> sounds,
    std::span<ObjectSoundDisplay> states,
    std::span<uint8_t> valid)
{
    ObjectSoundDisplayBatchStats stats{
        .input_count = sounds.size(),
    };
    std::fill(states.begin(), states.end(), ObjectSoundDisplay{});
    std::fill(valid.begin(), valid.end(), uint8_t{0});
    if (states.size() != sounds.size() || valid.size() != sounds.size()) {
        stats.rejected_count = sounds.size();
        return stats;
    }
    auto& runtime = kernel::runtime();
    auto& objects = kernel::objects();
    for (size_t i = 0; i < sounds.size(); ++i) {
        const auto handle = sounds[i];
        if (handle.type != ObjectType::sound || !objects.valid(handle)) {
            ++stats.rejected_count;
            continue;
        }
        String error;
        ObjectSoundDisplay row{};
        if (!runtime.profile_sound_displays(std::span{&handle, 1}, std::span{&row, 1}, error)) {
            ++stats.rejected_count;
            continue;
        }
        states[i] = row;
        valid[i] = 1;
        ++stats.output_count;
    }
    return stats;
}

std::optional<ObjectSoundDisplay> read_sound_display(ObjectHandle sound)
{
    const std::array sounds{sound};
    std::array<ObjectSoundDisplay, 1> states{};
    std::array<uint8_t, 1> valid{};
    const auto stats = read_sound_displays(sounds, states, valid);
    return stats.output_count == 1 && valid[0]
        ? std::optional{states[0]}
        : std::nullopt;
}

} // namespace nw
