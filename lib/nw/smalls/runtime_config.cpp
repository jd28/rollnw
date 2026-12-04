#include "runtime.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/Strings.hpp"
#include "../log.hpp"
#include "../util/macros.hpp"
#include "../util/platform.hpp"
#include "../util/profile.hpp"
#include "../util/scope_exit.hpp"
#include "AstCompiler.hpp"
#include "AstResolver.hpp"
#include "Context.hpp"
#include "NullVisitor.hpp"
#include "ObjectValueComponent.hpp"
#include "PropsetPool.hpp"
#include "Smalls.hpp"
#include "Token.hpp"
#include "TypeResolver.hpp"
#include "Validator.hpp"
#include "VirtualMachine.hpp"
#include "data_transform.hpp"

#include "xxhash/xxh3.h"
#include <absl/hash/hash.h>
#include <absl/strings/str_cat.h>
#include <fmt/core.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

namespace nw::smalls {

// == Config Loading ===========================================================

void Runtime::set_user_prelude(StringView module_path)
{
    if (module_path.empty()) {
        user_prelude_ = nullptr;
        return;
    }
    user_prelude_ = get_module(module_path);
    if (!user_prelude_) {
        LOG_F(ERROR, "[config] Failed to load user prelude module '{}'", module_path);
    }
}

Value Runtime::call_closure(ScriptClosure closure, const Vector<Value>& args)
{
    if (!closure) {
        return Value{};
    }

    Closure* cl = get_closure(closure.ptr);
    if (!cl) {
        LOG_F(ERROR, "[config] call_closure: invalid closure heap pointer");
        return Value{};
    }

    return vm_->execute_closure(cl, args, default_gas_limit);
}

Value Runtime::load_config_value(StringView path, StringView prelude_module)
{
    Script* prev_prelude = user_prelude_;
    const auto restore_prelude = create_scope_exit([&] {
        if (!prelude_module.empty()) { user_prelude_ = prev_prelude; }
    });

    if (!prelude_module.empty()) {
        set_user_prelude(prelude_module);
    }

    for (const auto& search_path : module_paths_) {
        bool has_package = std::filesystem::exists(search_path / "package.json");
        auto effective_root = has_package ? search_path.parent_path() : search_path;
        auto full_path = effective_root / module_name_to_path(path);
        if (std::filesystem::exists(full_path)) {
            std::ifstream file(full_path);
            if (file.is_open()) {
                std::ostringstream buffer;
                buffer << file.rdbuf();
                std::string content = std::move(buffer).str();

                // Trim trailing whitespace from content before appending semicolon
                while (!content.empty() && (content.back() == '\n' || content.back() == '\r' || content.back() == ' ' || content.back() == '\t')) {
                    content.pop_back();
                }
                String wrapped = fmt::format("var __config = {};", content);
                String config_module = fmt::format("__config.{}", path);

                auto* script = load_module_from_source(config_module, wrapped);
                if (script && script->errors() == 0) {
                    auto* module = get_or_compile_module(script);
                    if (module && module->global_count > 0) {
                        return module->globals[0];
                    }
                } else if (script) {
                    LOG_F(ERROR, "[config] Config file '{}' has {} errors",
                        path, script->errors());
                }

                return Value{};
            }
        }
    }

    LOG_F(ERROR, "[config] Config file '{}' not found in module paths", path);
    return Value{};
}

namespace {

// Find the field index (0-based) for the [[index]] annotated field in a struct.
static uint32_t find_index_field(const StructDef* def)
{
    if (!def || !def->decl) return UINT32_MAX;

    uint32_t fi = 0;
    for (auto* d : def->decl->decls) {
        bool found = false;

        auto check = [&](const VarDecl* vd) {
            for (const auto& ann : vd->annotations_) {
                if (ann.name.loc.view() == "index") {
                    found = true;
                    return;
                }
            }
            fi++;
        };

        if (auto* vdl = dynamic_cast<const DeclList*>(d)) {
            for (auto* d2 : vdl->decls) {
                if (auto* vd = dynamic_cast<const VarDecl*>(d2)) {
                    check(vd);
                    if (found) return fi;
                }
            }
        } else if (auto* vd = dynamic_cast<const VarDecl*>(d)) {
            check(vd);
            if (found) return fi;
        }
    }

    return UINT32_MAX;
}

} // namespace

Value Runtime::load_config_array_value(StringView path, TypeID config_type)
{
    if (resman_needs_build_) {
        resman_.build_registry();
        resman_needs_build_ = false;
    }

    String canonical_path = normalize_module_name(path);

    // Cache lookup
    auto cache_key = std::make_pair(canonical_path, config_type);
    auto it = config_array_cache_.find(cache_key);
    if (it != config_array_cache_.end()) {
        HeapPtr cached_ptr = it->second;
        auto* header = heap_.get_header(cached_ptr);
        if (header) {
            return Value::make_heap(cached_ptr, header->type_id);
        }
    }

    // Get the struct type info
    const Type* type = get_type(config_type);
    if (!type || type->type_kind != TK_struct) {
        LOG_F(ERROR, "[config] load_config! type is not a struct (TypeID={})", config_type.value);
        return Value{};
    }

    Vector<TypeID> visited_types;
    const auto contains_propset = [&](const auto& self, TypeID type_id) -> bool {
        if (type_id == invalid_type_id
            || std::ranges::find(visited_types, type_id) != visited_types.end()) {
            return false;
        }
        visited_types.push_back(type_id);

        if (is_propset_type(type_id)) { return true; }

        const Type* current = get_type(type_id);
        if (!current) { return false; }

        switch (current->type_kind) {
        case TK_alias:
        case TK_newtype:
        case TK_array:
        case TK_fixed_array:
            return self(self, current->type_params[0].as<TypeID>());
        case TK_map:
            return self(self, current->type_params[0].as<TypeID>())
                || self(self, current->type_params[1].as<TypeID>());
        case TK_struct: {
            const StructDef* current_def = get_struct_def(type_id);
            if (!current_def) { return false; }
            for (uint32_t i = 0; i < current_def->field_count; ++i) {
                if (self(self, current_def->fields[i].type_id)) { return true; }
            }
            return false;
        }
        case TK_tuple: {
            const TupleDef* tuple = type_table_.get(current->type_params[0].as<TupleID>());
            if (!tuple) { return false; }
            for (uint32_t i = 0; i < tuple->element_count; ++i) {
                if (self(self, tuple->element_types[i])) { return true; }
            }
            return false;
        }
        case TK_sum: {
            const SumDef* sum = type_table_.get(current->type_params[0].as<SumID>());
            if (!sum) { return false; }
            for (uint32_t i = 0; i < sum->variant_count; ++i) {
                if (self(self, sum->variants[i].payload_type)) { return true; }
            }
            return false;
        }
        default:
            return false;
        }
    };

    if (contains_propset(contains_propset, config_type)) {
        LOG_F(ERROR, "[config] load_config! struct '{}' contains a propset type", type->name.view());
        return Value{};
    }

    StructID sid = type->type_params[0].as<StructID>();
    const StructDef* def = type_table_.get(sid);
    if (!def || !def->decl) {
        LOG_F(ERROR, "[config] load_config! struct definition missing for type '{}'", type->name.view());
        return Value{};
    }

    // Extract module name from type's qualified name
    // e.g., "nwn1.types.rules.ClassEntry" -> "nwn1.types.rules"
    String type_name_str(type->name.view());
    String module_name;
    auto last_dot = type_name_str.rfind('.');
    if (last_dot != String::npos) {
        module_name = type_name_str.substr(0, last_dot);
    }

    // Find the [[index]] field
    uint32_t index_field_idx = find_index_field(def);
    if (index_field_idx == UINT32_MAX) {
        LOG_F(ERROR, "[config] load_config! struct '{}' has no [[index]] field", type->name.view());
        return Value{};
    }

    if (index_field_idx >= def->field_count || def->fields[index_field_idx].type_id != int_type()) {
        LOG_F(ERROR, "[config] load_config! struct '{}' [[index]] field must be int", type->name.view());
        return Value{};
    }

    const auto data_spec_it = data_specs_.find(canonical_path);
    if (data_spec_it != data_specs_.end()) {
        return load_data_spec_as_config_array(
            canonical_path, config_type, data_spec_it->second);
    }

    // Build resref prefix: "nwn1.data.classes" → "nwn1/data/classes/"
    // Resources in the resman are registered with forward-slash paths (no extension).
    String resref_prefix = path_to_string(module_name_to_path(canonical_path, "")) + "/";

    // Collect all .smalls resources directly under this prefix (no deeper nesting).
    CachedConfigSource provenance;
    provenance.resource_generation = kernel::resman().generation();
    provenance.script_resource_generation = resman_.generation();
    provenance.error.clear();
    Vector<String> matching_resrefs;
    resman_.visit([&](Resource res) {
        if (res.type != ResourceType::smalls) { return; }
        StringView rv = res.resref.view();
        if (!rv.starts_with(resref_prefix)) { return; }
        // Only direct children: no additional '/' after the prefix
        if (rv.find('/', resref_prefix.size()) != StringView::npos) { return; }
        matching_resrefs.push_back(String(rv));
    });

    if (matching_resrefs.empty()) {
        LOG_F(WARNING, "[config] load_config! no entries found for path '{}'", canonical_path);
    }

    std::sort(matching_resrefs.begin(), matching_resrefs.end());

    // Set user prelude so the struct type is in scope when parsing config files
    Script* prev_prelude = user_prelude_;
    const auto restore_prelude = create_scope_exit([&] { user_prelude_ = prev_prelude; });
    if (!matching_resrefs.empty() && !module_name.empty()) {
        set_user_prelude(module_name);
    }

    struct Entry {
        int32_t index;
        Value val;
    };
    Vector<Entry> entries;
    int32_t max_index = -1;

    absl::flat_hash_map<int32_t, String> seen_indices;
    const auto incomplete = [&](StringView member, StringView reason) {
        if (provenance.error.empty()) {
            provenance.error = fmt::format("Script config member '{}' ({} bytes): {}",
                member.substr(0, 256), member.size(), reason);
        }
    };

    for (const auto& resref_str : matching_resrefs) {
        // Convert resref "nwn1/data/classes/fighter" → module path "nwn1.data.classes.fighter"
        String entry_path = resref_str;
        for (char& c : entry_path) {
            if (c == '/') { c = '.'; }
        }

        Value entry_val = load_config_value(entry_path, "");
        if (entry_val.type_id == invalid_type_id) {
            LOG_F(WARNING, "[config] load_config! failed to load entry '{}'", entry_path);
            incomplete(entry_path, "entry failed to load");
            continue;
        }
        if (entry_val.type_id != config_type) {
            LOG_F(WARNING, "[config] load_config! entry '{}' has type {}, expected {}",
                entry_path, entry_val.type_id.value, config_type.value);
            incomplete(entry_path, fmt::format("entry type {} does not match expected config type {}", entry_val.type_id.value, config_type.value));
            continue;
        }

        Value idx_val = read_struct_value_field(entry_val, def, index_field_idx);
        if (idx_val.type_id != int_type()) {
            LOG_F(WARNING, "[config] load_config! entry '{}' [[index]] field is not int", entry_path);
            incomplete(entry_path, fmt::format("entry index has type {}, expected integer type {}", idx_val.type_id.value, int_type().value));
            continue;
        }

        int32_t entry_index = idx_val.data.ival;
        if (entry_index < 0) {
            LOG_F(WARNING, "[config] load_config! entry '{}' has negative index {}", entry_path, entry_index);
            incomplete(entry_path, fmt::format("entry index is negative: {}", entry_index));
            continue;
        }

        auto dup_it = seen_indices.find(entry_index);
        if (dup_it != seen_indices.end()) {
            LOG_F(WARNING, "[config] load_config! duplicate index {} in '{}' (previous: '{}'), last-wins",
                entry_index, entry_path, dup_it->second);
        }
        seen_indices[entry_index] = entry_path;

        if (entry_index > max_index) {
            max_index = entry_index;
        }
        entries.push_back({entry_index, entry_val});
    }

    const size_t initial_size = max_index >= 0
        ? static_cast<size_t>(max_index) + 1
        : 0;
    HeapPtr array_ptr = create_array_typed(config_type, initial_size);
    if (array_ptr.value == 0) { return Value{}; }
    IArray* arr = get_array_typed(array_ptr);
    if (!arr) { return Value{}; }
    arr->resize(initial_size);

    // For duplicate indices, later entries (sorted by filename) win
    for (const auto& e : entries) {
        if (!arr->set_value(static_cast<size_t>(e.index), e.val, *this)) {
            LOG_F(ERROR, "[config] load_config! '{}' failed to publish index {} into array of size {}",
                canonical_path, e.index, initial_size);
            return Value{};
        }
    }

    auto* header = heap_.get_header(array_ptr);
    if (!header) return Value{};

    if (provenance.error.empty()) {
        if (matching_resrefs.size() > data_sources_resources_limit) {
            provenance.error = fmt::format("Script config has {} members; source metadata limit is {}",
                matching_resrefs.size(), data_sources_resources_limit);
        } else {
            Vector<int32_t> indices;
            indices.reserve(entries.size());
            for (const auto& entry : entries) {
                indices.push_back(entry.index);
            }
            capture_script_config_inputs(canonical_path, type_name_str, matching_resrefs, indices,
                provenance.description, provenance.error);
        }
    }
    if (provenance.resource_generation != kernel::resman().generation()
        || provenance.script_resource_generation != resman_.generation()) {
        provenance.error = fmt::format("Script config '{}' ({} bytes) registry changed during load (resources {} -> {}, scripts {} -> {})",
            StringView{canonical_path}.substr(0, 256), canonical_path.size(), provenance.resource_generation, kernel::resman().generation(),
            provenance.script_resource_generation, resman_.generation());
    }
    config_roots_.push_back(array_ptr);
    config_array_cache_.emplace(cache_key, array_ptr);
    provenance.array = array_ptr;
    config_source_cache_.insert_or_assign(std::move(cache_key), std::move(provenance));

    return Value::make_heap(array_ptr, header->type_id);
}

bool Runtime::register_data_spec(DataSpec spec, String& diagnostic)
{
    diagnostic.clear();
    const String canonical = normalize_module_name(spec.config_path);
    if (canonical.empty() || canonical != spec.config_path) {
        diagnostic = "Data spec config path is not canonical dotted syntax";
        return false;
    }
    if (data_specs_.contains(canonical)) {
        diagnostic = fmt::format("Duplicate data spec path '{}'", canonical);
        return false;
    }
    data_specs_.emplace(canonical, std::move(spec));
    return true;
}

const DataSpec* Runtime::data_spec(StringView path) const
{
    const auto found = data_specs_.find(normalize_module_name(path));
    return found == data_specs_.end() ? nullptr : &found->second;
}

size_t Runtime::data_spec_retained_vm_bytes(StringView path) const
{
    const auto found = data_spec_retained_vm_bytes_.find(
        normalize_module_name(path));
    return found == data_spec_retained_vm_bytes_.end() ? 0 : found->second;
}

Value Runtime::load_data_spec_as_config_array(
    StringView path, TypeID config_type, const DataSpec& spec)
{
    auto cache_key = std::make_pair(String(path), config_type);
    CachedConfigSource provenance;
    provenance.resource_generation = kernel::resman().generation();
    const auto make_empty_array = [&]() -> Value {
        const HeapPtr empty = create_array_typed(config_type, 0);
        if (!empty.value) { return {}; }
        const auto* header = heap_.get_header(empty);
        if (!header) { return {}; }
        config_roots_.push_back(empty);
        config_array_cache_.emplace(cache_key, empty);
        provenance.array = empty;
        config_source_cache_.insert_or_assign(cache_key, std::move(provenance));
        data_spec_retained_vm_bytes_.insert_or_assign(
            String{path}, header->alloc_size);
        return Value::make_heap(empty, header->type_id);
    };

    const Type* config_type_info = get_type(config_type);
    if (!config_type_info || config_type_info->name.view() != spec.entry_type) {
        LOG_F(ERROR,
            "[config] data spec '{}': load_config! type '{}' does not match declared entry type '{}'",
            path,
            config_type_info ? config_type_info->name.view() : StringView{"<invalid>"},
            spec.entry_type);
        return Value{};
    }

    DataSourceBatch sources;
    MaterializedDataBatch batch;
    Vector<DataDiagnostic> diagnostics;
    const bool sources_loaded = load_data_sources(
        spec, kernel::resman(), sources, diagnostics);
    const bool materialization_succeeded = sources_loaded
        && materialize_data_rows(spec, sources, batch, diagnostics);
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.severity == DiagnosticSeverity::warning) {
            LOG_F(WARNING, "[config] data spec '{}', row {}, target '{}': {}",
                path_to_string(diagnostic.source), diagnostic.row,
                diagnostic.target, diagnostic.message);
        } else {
            LOG_F(ERROR, "[config] data spec '{}', row {}, target '{}': {}",
                path_to_string(diagnostic.source), diagnostic.row,
                diagnostic.target, diagnostic.message);
        }
    }
    if (!materialization_succeeded) {
        LOG_F(WARNING,
            "[config] data spec '{}' could not structurally materialize '{}'; continuing with an empty config array",
            path_to_string(spec.source_path), path);
        provenance.error = fmt::format("Structured config '{}' ({} bytes) source '{}' ({} bytes): materialization failed: {}",
            path.substr(0, 256), path.size(), StringView{spec.source_resource}.substr(0, 256), spec.source_resource.size(),
            diagnostics.empty() ? StringView{"no source diagnostic"} : StringView{diagnostics.front().message}.substr(0, 2048));
        return make_empty_array();
    }

    const DataSourceSelection source_selection{&spec, &sources};
    describe_data_sources(std::span{&source_selection, 1}, std::span{&provenance.description, 1}, provenance.error);
    if (provenance.resource_generation != kernel::resman().generation()) {
        provenance.error = fmt::format("Structured config '{}' ({} bytes) resource generation changed during load ({} -> {})",
            path.substr(0, 256), path.size(), provenance.resource_generation, kernel::resman().generation());
    }

    const size_t array_size = batch.indexed_size;
    HeapPtr array_ptr = create_array_typed(config_type, array_size);
    if (!array_ptr.value) { return Value{}; }
    IArray* array = get_array_typed(array_ptr);
    if (!array) { return Value{}; }
    array->resize(array_size);
    if (auto* struct_array = dynamic_cast<StructArray*>(array)) {
        const StructDef* config_def = get_struct_def(config_type);
        if (!config_def) { return Value{}; }
        const uint32_t index_field = find_index_field(config_def);
        if (index_field == UINT32_MAX
            || index_field >= config_def->field_count) { return Value{}; }
        const uint32_t index_offset = config_def->fields[index_field].offset;
        if (index_offset > struct_array->elem_size
            || sizeof(int32_t) > struct_array->elem_size - index_offset) {
            return Value{};
        }
        constexpr int32_t invalid_index = -1;
        for (size_t index = 0; index < array_size; ++index) {
            std::memcpy(struct_array->buffer.data()
                    + index * struct_array->elem_size + index_offset,
                &invalid_index, sizeof(invalid_index));
        }
    }
    const Value array_value = Value::make_heap(
        array_ptr, heap_.get_header(array_ptr)->type_id);
    ScopedRoots array_roots{*this, 1};
    array_roots.add(array_value);

    const TypeID resref_type = type_id("core.types.ResRef", false);
    size_t retained_string_bytes = 0;
    const auto unwrap = [&](TypeID type_id) {
        const Type* type = get_type(type_id);
        while (type && (type->type_kind == TK_newtype || type->type_kind == TK_alias)) {
            const TypeID next = type->type_params[0].as<TypeID>();
            if (next == invalid_type_id || next == type_id) { break; }
            type_id = next;
            type = get_type(type_id);
        }
        return type_id;
    };

    size_t retained_nested_bytes = 0;
    const auto write_value = [&](HeapPtr root_ptr, uint8_t* root,
                                 const MaterializedDataValue& materialized) {
        uint8_t* data = root;
        TypeID type_id = config_type;
        StringView remaining = materialized.target;
        while (true) {
            const auto dot = remaining.find('.');
            const StringView field_name = dot == StringView::npos
                ? remaining
                : remaining.substr(0, dot);
            const StructDef* struct_def = get_struct_def(type_id);
            if (!struct_def) { return false; }
            const uint32_t field_index = struct_def->field_index(field_name);
            if (field_index == UINT32_MAX) { return false; }
            const FieldDef& field = struct_def->fields[field_index];
            uint8_t* field_data = data + field.offset;
            TypeID field_type = unwrap(field.type_id);

            if (dot != StringView::npos) {
                const Type* nested = get_type(field_type);
                if (!nested || nested->type_kind != TK_struct) { return false; }
                data = field_data;
                type_id = field_type;
                remaining.remove_prefix(dot + 1);
                continue;
            }

            if (const auto* integers = std::get_if<Vector<int32_t>>(&materialized.value)) {
                const Type* array_type = get_type(field_type);
                if (!array_type
                    || (array_type->type_kind != TK_fixed_array
                        && array_type->type_kind != TK_array)
                    || array_type->type_params.empty()
                    || !array_type->type_params[0].is<TypeID>()) {
                    LOG_F(ERROR,
                        "[config] integer-array target '{}' has invalid array type '{}'",
                        materialized.target,
                        array_type ? array_type->name.view() : StringView{"<invalid>"});
                    return false;
                }
                const TypeID element_type = unwrap(
                    array_type->type_params[0].as<TypeID>());
                if (element_type != int_type()) {
                    LOG_F(ERROR,
                        "[config] integer-array target '{}' has non-int element type '{}'",
                        materialized.target, type_name(element_type));
                    return false;
                }
                if (array_type->type_kind == TK_fixed_array) {
                    if (!array_type->type_params[1].is<int32_t>()
                        || array_type->type_params[1].as<int32_t>() < 0
                        || static_cast<size_t>(
                               array_type->type_params[1].as<int32_t>())
                            != integers->size()) {
                        return false;
                    }
                    std::memcpy(field_data, integers->data(),
                        integers->size() * sizeof(int32_t));
                    return true;
                }
                if (array_type->type_kind != TK_array) {
                    LOG_F(ERROR,
                        "[config] integer-array target '{}' is neither fixed nor dynamic",
                        materialized.target);
                    return false;
                }
                HeapPtr field_array_ptr = *reinterpret_cast<const HeapPtr*>(field_data);
                if (!field_array_ptr.value) {
                    field_array_ptr = create_array_typed(
                        array_type->type_params[0].as<TypeID>(),
                        integers->size());
                    if (!field_array_ptr.value) { return false; }
                    std::memcpy(field_data, &field_array_ptr,
                        sizeof(field_array_ptr));
                    gc_->write_barrier(root_ptr, field_array_ptr);
                }
                IArray* values = get_array_typed(field_array_ptr);
                if (!values) {
                    LOG_F(ERROR,
                        "[config] integer-array target '{}' has no initialized array",
                        materialized.target);
                    return false;
                }
                values->resize(integers->size());
                for (size_t index = 0; index < integers->size(); ++index) {
                    if (!values->set_value(index,
                            Value::make_int((*integers)[index]), *this)) {
                        LOG_F(ERROR,
                            "[config] integer-array target '{}' rejected element {}",
                            materialized.target, index);
                        return false;
                    }
                }
                if (const auto* nested_header = heap_.try_get_header(field_array_ptr)) {
                    retained_nested_bytes += nested_header->alloc_size;
                }
                retained_nested_bytes += values->capacity()
                    * sizeof(int32_t);
                return true;
            }

            if (const auto* structs = std::get_if<
                    Vector<MaterializedDataValue::IntegerStruct>>(
                    &materialized.value)) {
                const Type* array_type = get_type(field_type);
                if (!array_type || array_type->type_kind != TK_array
                    || !array_type->type_params[0].is<TypeID>()) {
                    return false;
                }
                const TypeID element_type = array_type->type_params[0].as<TypeID>();
                if (!get_struct_def(element_type)) { return false; }
                HeapPtr field_array_ptr = *reinterpret_cast<const HeapPtr*>(field_data);
                if (!field_array_ptr.value) {
                    field_array_ptr = create_array_typed(element_type,
                        structs->size());
                    if (!field_array_ptr.value) { return false; }
                    std::memcpy(field_data, &field_array_ptr,
                        sizeof(field_array_ptr));
                    gc_->write_barrier(root_ptr, field_array_ptr);
                }
                IArray* values = get_array_typed(field_array_ptr);
                if (!values) { return false; }
                values->clear();
                values->reserve(structs->size());
                for (const auto& source_element : *structs) {
                    const HeapPtr element = alloc_struct(element_type);
                    if (!element.value) { return false; }
                    ScopedRoots element_roots{*this, 1};
                    element_roots.add(
                        Value::make_heap(element, element_type));
                    for (const auto& [name, integer] :
                        source_element.fields) {
                        if (!write_struct_field(element, element_type, name,
                                Value::make_int(integer))) {
                            return false;
                        }
                    }
                    values->append_value(
                        Value::make_heap(element, element_type), *this);
                    if (const auto* element_header = heap_.try_get_header(element)) {
                        retained_nested_bytes += element_header->alloc_size;
                    }
                }
                if (const auto* nested_header = heap_.try_get_header(field_array_ptr)) {
                    retained_nested_bytes += nested_header->alloc_size;
                }
                if (const auto* struct_values = dynamic_cast<const StructArray*>(values)) {
                    retained_nested_bytes += struct_values->buffer.capacity();
                }
                return true;
            }

            switch (materialized.type) {
            case DataValueType::integer:
                if (field_type != int_type()
                    || !std::holds_alternative<int32_t>(materialized.value)) {
                    return false;
                }
                *reinterpret_cast<int32_t*>(field_data)
                    = std::get<int32_t>(materialized.value);
                return true;
            case DataValueType::floating:
                if (field_type != float_type()
                    || !std::holds_alternative<float>(materialized.value)) {
                    return false;
                }
                *reinterpret_cast<float*>(field_data)
                    = std::get<float>(materialized.value);
                return true;
            case DataValueType::boolean:
                if (field_type != bool_type()
                    || !std::holds_alternative<bool>(materialized.value)) {
                    return false;
                }
                *reinterpret_cast<bool*>(field_data)
                    = std::get<bool>(materialized.value);
                return true;
            case DataValueType::string: {
                if (field_type != string_type()
                    || !std::holds_alternative<String>(materialized.value)) {
                    return false;
                }
                const HeapPtr string = alloc_string(
                    std::get<String>(materialized.value));
                if (const auto* string_header = heap_.try_get_header(string)) {
                    retained_string_bytes += string_header->alloc_size;
                    const auto* repr = static_cast<const StringRepr*>(
                        heap_.get_ptr(string));
                    if (const auto* backing_header = heap_.try_get_header(repr->backing)) {
                        retained_string_bytes += backing_header->alloc_size;
                    }
                }
                std::memcpy(field_data, &string, sizeof(string));
                return true;
            }
            case DataValueType::resref:
                if (field_type != resref_type
                    || !std::holds_alternative<Resref>(materialized.value)) {
                    return false;
                }
                std::memcpy(field_data,
                    &std::get<Resref>(materialized.value), sizeof(Resref));
                return true;
            case DataValueType::object:
                return false; // Static config materialization cannot create runtime identities.
            }
            return false;
        }
    };

    for (const auto& row : batch.rows) {
        HeapPtr entry = alloc_struct(config_type);
        if (!entry.value) { return Value{}; }
        ScopedRoots entry_roots{*this, 1};
        entry_roots.add(Value::make_heap(entry, config_type));
        auto* data = static_cast<uint8_t*>(heap_.get_ptr(entry));
        for (const auto& value : batch.row_values(row)) {
            if (!write_value(entry, data, value)) {
                LOG_F(ERROR,
                    "[config] data spec '{}': target '{}' does not match SmallS entry type '{}'",
                    path, value.target, spec.entry_type);
                return Value{};
            }
        }
        if (!array->set_value(static_cast<size_t>(row.id), Value::make_heap(entry, config_type), *this)) {
            LOG_F(ERROR, "[config] data spec '{}': failed to publish row {} into array of size {}",
                path, row.id, array_size);
            return Value{};
        }
    }

    auto* header = heap_.get_header(array_ptr);
    if (!header) { return Value{}; }
    size_t retained_bytes = header->alloc_size + retained_string_bytes
        + retained_nested_bytes;
    if (const auto* struct_array = dynamic_cast<const StructArray*>(array)) {
        retained_bytes += struct_array->buffer.capacity();
    }
    config_roots_.push_back(array_ptr);
    config_array_cache_.emplace(cache_key, array_ptr);
    provenance.array = array_ptr;
    config_source_cache_.insert_or_assign(std::move(cache_key), std::move(provenance));
    data_spec_retained_vm_bytes_.insert_or_assign(String{path}, retained_bytes);
    return array_value;
}

} // namespace nw::smalls
