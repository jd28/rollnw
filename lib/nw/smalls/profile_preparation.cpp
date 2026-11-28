#include "runtime.hpp"

#include "../objects/ObjectManager.hpp"
#include "../util/error_context.hpp"
#include "Bytecode.hpp"
#include "propset_records.hpp"

#include <algorithm>
#include <numeric>
#include <tuple>

namespace nw::smalls {
namespace {
Value member(Runtime& runtime, const Value& row, StringView name, TypeID type)
{
    const auto* definition = runtime.get_struct_def(row.type_id);
    require_with_context(definition, "Derived record selector is not a struct");
    const auto index = definition->field_index(name);
    require_with_context(index < definition->field_count, "Derived record selector field is missing");
    const auto result = runtime.read_struct_value_field(row, definition, index);
    require_with_context(result.type_id == type, "Derived record selector field type differs");
    return result;
}
std::string identifier(Runtime& runtime, const Value& row, StringView name)
{
    const auto value = member(runtime, row, name, runtime.string_type());
    const auto text = runtime.get_string_view(value.data.hptr);
    require_with_context(!text.empty() && text.size() <= 256, "Derived record identifier requires 1..256 bytes");
    return std::string{text};
}
void publish_record_candidates(std::vector<ProfileRecordCandidate>& staged,
    std::span<RecordPage> expected, std::span<RecordPage> desired,
    std::vector<ProfileRecordCandidate>& output)
{
    const auto count = staged.size();
    size_t retained_bytes = staged.capacity() * sizeof(ProfileRecordCandidate);
    const auto budget = [&](size_t bytes) {
        require_with_context(retained_bytes <= record_snapshot_bytes_limit
                && bytes <= record_snapshot_bytes_limit - retained_bytes,
            "Derived record candidates exceed 1 MiB retained storage");
        retained_bytes += bytes;
    };
    for (const auto side : {std::span<const RecordPage>{expected}, std::span<const RecordPage>{desired}}) {
        for (const auto& page : side) {
            budget(page.schema.capacity() + 1);
            budget(page.columns.capacity() * sizeof(RecordColumn));
            budget(page.integers.capacity() * sizeof(int32_t));
            budget(page.reals.capacity() * sizeof(float));
            budget(page.booleans.capacity());
            budget(page.strings.capacity() * sizeof(std::string));
            for (const auto& column : page.columns) {
                budget(column.name.capacity() + column.declared_type.capacity() + column.element_type.capacity() + 3);
            }
            for (const auto& text : page.strings) {
                budget(text.capacity() + 1);
            }
        }
    }
    // Both complete captures independently enforce 8192 cells. Together they
    // fit the native before/after limit of 16384 cells; admission checks packing.
    for (size_t i = 0; i < count; ++i) {
        staged[i].expected = std::move(expected[i]);
        staged[i].desired = std::move(desired[i]);
    }
    output = std::move(staged);
}
} // namespace

void Runtime::compile_profile_resource_preparations()
{
    ERRARE("[profile/preparation] compile resource preparation declarations");
    std::vector<ProfileResourcePreparation> staged;
    const auto* hook = profile_hook_module_->get_function("resource_preparations");
    if (!hook) {
        profile_resource_preparations_.clear();
        return;
    }
    require_with_context(!hook->upvalue_count && hook->param_count == 0
            && hook->return_type == type_id("array!(core.replication.ResourcePreparation)", false),
        "Resource preparation declarations require a zero-argument typed array provider");
    auto result = execute_compiled(profile_hook_module_, hook, {}, 10'000'000);
    require_with_context(result.ok(), result.error_message);
    require_with_context(result.value.type_id == hook->return_type
            && result.value.storage == ValueStorage::heap && result.value.data.hptr.value,
        "Invalid resource preparation declaration result");
    ScopedRoots roots{*this, 1};
    roots.add(result.value);
    const auto* rows = resolve_array(result.value);
    require_with_context(rows && rows->size() <= propset_views_limit,
        "Resource preparations exceed 256 declarations");
    staged.reserve(rows->size());
    const auto& profile = kernel::config().profile();
    require_with_context(profile.has_value(), "Resource preparation requires a selected profile");
    const auto prefix = *profile + ".propsets.";
    const auto objects = type_id("array!(object)", false);
    const auto integers = type_id("array!(int)", false);
    for (size_t i = 0; i < rows->size(); ++i) {
        ERRARE("[profile/preparation] declaration {}", i);
        Value row;
        require_with_context(rows->get_value(i, row, *this), "Resource preparation declaration is unavailable");
        ProfileResourcePreparation declaration;
        declaration.name = identifier(*this, row, "name");
        declaration.source = identifier(*this, row, "source");
        declaration.schema_name = identifier(*this, row, "schema");
        declaration.field_name = identifier(*this, row, "field");
        ERRARE("[profile/preparation] action '{}' destination '{}.{}' source '{}'",
            std::string_view{declaration.name}, std::string_view{declaration.schema_name},
            std::string_view{declaration.field_name}, std::string_view{declaration.source});
        require_with_context(declaration.schema_name.starts_with(prefix)
                && declaration.schema_name.substr(prefix.size()).find('.') == std::string::npos,
            "Resource preparation target must belong to selected profile propsets");
        declaration.schema = type_id(declaration.schema_name, false);
        const auto* definition = get_struct_def(declaration.schema);
        require_with_context(definition, "Resource preparation schema is unavailable");
        declaration.field = definition->field_index(declaration.field_name);
        require_with_context(std::ranges::none_of(staged, [&](const auto& prior) {
            return prior.name == declaration.name
                || (prior.schema == declaration.schema && prior.field == declaration.field);
        }),
            "Duplicate resource preparation name or target");
        const PropsetFieldRequest request{declaration.schema, declaration.field};
        PropsetRecordBindings bindings;
        String error;
        const bool described = describe_propset_records({&request, 1}, bindings, error);
        require_with_context(described, error);
        const auto* provider = profile_hook_module_->get_function(declaration.source);
        require_with_context(provider && !provider->upvalue_count && provider->param_count == 4
                && get_function_param_type(provider->function_type, 0) == objects
                && get_function_param_type(provider->function_type, 1) == objects
                && get_function_param_type(provider->function_type, 2) == integers
                && get_function_param_type(provider->function_type, 3) == integers,
            "Resource preparation provider requires owners, sources, first and count arrays");
        const auto* outer = get_type(provider->return_type);
        require_with_context(outer && outer->type_kind == TK_array && outer->type_params[0].is<TypeID>()
                && outer->type_params[0].as<TypeID>() == bindings.fields().front().array_type,
            "Resource preparation provider must return destination record arrays");
        staged.push_back(std::move(declaration));
    }
    profile_resource_preparations_ = std::move(staged);
}

bool Runtime::prepare_profile_resource_records(std::span<const ProfileResourceSelection> selections,
    std::span<const ObjectHandle> sources, std::vector<ProfileRecordCandidate>& output, String& error)
{
    ERRARE("[profile/preparation] derive {} targets from {} resource objects", selections.size(), sources.size());
    try {
        require_with_context(!selections.empty() && selections.size() <= 4 && !sources.empty() && sources.size() <= 4,
            "Resource preparation requires 1..4 destinations and sources");
        for (const auto source : sources) {
            ERRARE("[profile/preparation] source {}", source.to_ull());
            require_with_context(kernel::objects().valid(source), "Resource preparation source is not live");
        }
        const auto count = selections.size();
        std::vector<ProfileRecordCandidate> staged(count);
        std::vector<PropsetFieldRequest> requests;
        std::vector<PropsetRecordTarget> targets;
        uint32_t consumed = 0;
        for (size_t i = 0; i < count; ++i) {
            const auto& selected = selections[i];
            ERRARE("[profile/preparation] selection {} owner {} action {} range {}+{}",
                i, selected.owner.to_ull(), selected.action, selected.first, selected.count);
            require_with_context(selected.action < profile_resource_preparations_.size()
                    && selected.first == consumed && selected.count > 0 && selected.count <= sources.size() - consumed,
                "Unknown resource preparation action or invalid source range");
            consumed += selected.count;
            const auto& declaration = profile_resource_preparations_[selected.action];
            require_with_context(std::ranges::none_of(std::span{staged}.first(i), [&](const auto& prior) {
                return prior.owner == selected.owner && prior.schema == declaration.schema && prior.field == declaration.field;
            }),
                "Duplicate resource preparation destination");
            staged[i].owner = selected.owner;
            staged[i].schema = declaration.schema;
            staged[i].field = declaration.field;
            staged[i].generation = propset_generation();
            const auto found = std::ranges::find_if(requests, [&](const auto& prior) {
                return prior.schema == declaration.schema && prior.field == declaration.field;
            });
            const auto binding = uint32_t(found - requests.begin());
            if (found == requests.end()) { requests.push_back({declaration.schema, declaration.field}); }
            targets.push_back({selected.owner, binding});
        }
        require_with_context(consumed == sources.size(), "Resource preparation left sources unconsumed");
        PropsetRecordBindings bindings;
        const bool described = describe_propset_records(requests, bindings, error);
        require_with_context(described, error);
        std::vector<RecordPage> expected(count), desired(count), current(count);
        const bool captured = capture_propset_record_arrays(bindings, targets, expected, error);
        require_with_context(captured, error);
        ScopedRoots roots{*this, 5 * count};
        const auto make_array = [&](TypeID element, const char* name) {
            const auto result = Value::make_heap(create_array_typed(element, 4), type_id(name, false));
            roots.add(result);
            require_with_context(resolve_array(result), "Cannot allocate resource preparation input");
            return result;
        };
        std::vector<Value> values(count);
        std::array<bool, 4> done{};
        for (size_t first = 0; first < count; ++first) {
            if (done[first]) { continue; }
            const auto action = selections[first].action;
            const auto& declaration = profile_resource_preparations_[action];
            ERRARE("[profile/preparation] action '{}' provider '{}'", std::string_view{declaration.name}, std::string_view{declaration.source});
            Vector<Value> arguments{make_array(object_type(), "array!(object)"), make_array(object_type(), "array!(object)"),
                make_array(int_type(), "array!(int)"), make_array(int_type(), "array!(int)")};
            std::array<size_t, 4> indices;
            size_t grouped = 0;
            int32_t offset = 0;
            for (size_t i = first; i < count; ++i) {
                if (selections[i].action != action) { continue; }
                done[i] = true;
                indices[grouped++] = i;
                const auto& selected = selections[i];
                resolve_array(arguments[0])->append_value(Value::make_object(selected.owner), *this);
                resolve_array(arguments[2])->append_value(Value::make_int(offset), *this);
                resolve_array(arguments[3])->append_value(Value::make_int(int32_t(selected.count)), *this);
                for (const auto source : sources.subspan(selected.first, selected.count)) {
                    resolve_array(arguments[1])->append_value(Value::make_object(source), *this);
                    ++offset;
                }
            }
            const auto* provider = profile_hook_module_->get_function(declaration.source);
            require_with_context(provider, "Compiled resource preparation provider is unavailable");
            const auto result = execute_compiled(profile_hook_module_, provider, arguments, 10'000'000);
            require_with_context(result.ok(), result.error_message);
            roots.add(result.value);
            const auto* returned = resolve_array(result.value);
            require_with_context(result.value.type_id == provider->return_type && returned && returned->size() == grouped,
                "Resource preparation returned the wrong number or type of arrays");
            for (size_t i = 0; i < grouped; ++i) {
                require_with_context(returned->get_value(i, values[indices[i]], *this), "Resource preparation result is unavailable");
            }
        }
        std::array<uint32_t, record_snapshot_fields_limit> columns;
        std::iota(columns.begin(), columns.end(), 0u);
        std::vector<RecordPageSelection> pages;
        for (size_t i = 0; i < count; ++i) {
            pages.push_back({uint32_t(i), std::span{columns}.first(bindings.fields()[targets[i].binding].layout.columns.size()),
                0, record_snapshot_rows_limit});
        }
        const bool projected = capture_record_arrays(*this, values, pages, desired, error);
        require_with_context(projected, error);
        const bool recaptured = capture_propset_record_arrays(bindings, targets, current, error);
        require_with_context(recaptured, error);
        require_with_context(current == expected, "Resource preparation provider changed its destination");
        publish_record_candidates(staged, expected, desired, output);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::capture_profile_primitive_records(const Value& selections,
    std::span<const ProfilePrimitiveCandidate> writes, std::span<const Value> arguments,
    std::vector<ProfileRecordCandidate>& output, String& error)
{
    ERRARE("[profile/preparation] capture derived record candidates");
    try {
        const auto* array = resolve_array(selections);
        require_with_context(array && array->size() <= record_snapshot_batch_limit,
            "Derived records require at most 16 selections");
        const auto count = array->size();
        struct Selection {
            uint32_t row = 0, binding = 0;
            const CompiledFunction* provider = nullptr;
        };
        std::vector<Selection> selected(count);
        std::vector<ProfileRecordCandidate> staged(count);
        std::vector<PropsetFieldRequest> requests;
        std::vector<PropsetRecordTarget> targets;
        const auto& profile = kernel::config().profile();
        require_with_context(profile.has_value(), "Derived records require a selected profile");
        const auto prefix = *profile + ".propsets.";
        for (size_t i = 0; i < count; ++i) {
            ERRARE("[profile/preparation] selector {}", i);
            Value selector;
            require_with_context(array->get_value(i, selector, *this), "Derived record selector is unavailable");
            const auto row = member(*this, selector, "row", int_type()).data.ival;
            require_with_context(row >= 0 && size_t(row) < writes.size() && writes[row].after != UINT32_MAX,
                "Derived records require an admitted primitive write row");
            const auto schema = identifier(*this, selector, "schema");
            const auto name = identifier(*this, selector, "field");
            const auto source = identifier(*this, selector, "source");
            require_with_context(schema.starts_with(prefix) && schema.substr(prefix.size()).find('.') == std::string::npos,
                "Derived destination must belong to selected profile propsets");
            auto& candidate = staged[i];
            candidate.owner = writes[row].owner;
            candidate.schema = type_id(schema, false);
            candidate.generation = propset_generation();
            const auto* definition = get_struct_def(candidate.schema);
            require_with_context(definition, "Derived record schema is unavailable");
            candidate.field = definition->field_index(name);
            require_with_context(candidate.field < definition->field_count, "Derived record field is unavailable");
            require_with_context(std::ranges::none_of(std::span{staged}.first(i), [&](const auto& prior) {
                return prior.owner == candidate.owner && prior.schema == candidate.schema && prior.field == candidate.field;
            }),
                "Duplicate derived record target");
            auto binding = std::ranges::find_if(requests, [&](const auto& request) {
                return request.schema == candidate.schema && request.field == candidate.field;
            });
            const auto binding_index = uint32_t(binding - requests.begin());
            if (binding == requests.end()) { requests.push_back({candidate.schema, candidate.field}); }
            auto& selection = selected[i];
            selection = {uint32_t(row), binding_index, profile_hook_module_->get_function(source)};
            const auto* provider = selection.provider;
            require_with_context(provider && !provider->upvalue_count && provider->param_count == arguments.size() + 1
                    && get_function_param_type(provider->function_type, 0) == type_id("array!(int)", false),
                "Derived provider requires selection indices and primitive candidate columns");
            for (size_t p = 0; p < arguments.size(); ++p) {
                require_with_context(get_function_param_type(provider->function_type, p + 1) == arguments[p].type_id,
                    "Derived provider candidate parameter type differs");
            }
            targets.push_back({candidate.owner, binding_index});
        }
        PropsetRecordBindings bindings;
        const bool described = describe_propset_records(requests, bindings, error);
        require_with_context(described, error);
        for (const auto& selection : selected) {
            const auto* outer = get_type(selection.provider->return_type);
            require_with_context(outer && outer->type_kind == TK_array && outer->type_params[0].is<TypeID>()
                    && outer->type_params[0].as<TypeID>() == bindings.fields()[selection.binding].array_type,
                "Derived provider must return a batch of the destination's exact record arrays");
        }
        std::vector<RecordPage> expected(count), desired(count);
        const bool captured_expected = capture_propset_record_arrays(bindings, targets, expected, error);
        require_with_context(captured_expected, error);
        ScopedRoots roots{*this, count + 2};
        roots.add(selections);
        std::vector<Value> values(count);
        // Partition by provider without ordering unrelated function pointers.
        std::vector<bool> done(count, false);
        for (size_t first = 0; first < count; ++first) {
            if (done[first]) { continue; }
            const auto* provider = selected[first].provider;
            std::vector<size_t> group;
            for (size_t i = first; i < count; ++i) {
                if (selected[i].provider == provider) {
                    group.push_back(i);
                    done[i] = true;
                }
            }
            const auto indices = Value::make_heap(create_array_typed(int_type(), group.size()), type_id("array!(int)", false));
            roots.add(indices);
            auto* indices_array = resolve_array(indices);
            require_with_context(indices_array, "Cannot allocate derived provider selection batch");
            for (auto index : group) {
                indices_array->append_value(Value::make_int(selected[index].row), *this);
            }
            Vector<Value> args{indices};
            args.insert(args.end(), arguments.begin(), arguments.end());
            const auto result = execute_compiled(profile_hook_module_, provider, args, 10'000'000);
            require_with_context(result.ok(), result.error_message);
            roots.add(result.value);
            const auto* returned = resolve_array(result.value);
            require_with_context(result.value.type_id == provider->return_type && returned && returned->size() == group.size(),
                "Derived provider returned the wrong number or type of arrays");
            for (size_t i = 0; i < group.size(); ++i) {
                require_with_context(returned->get_value(i, values[group[i]], *this), "Derived provider array is unavailable");
            }
        }
        std::array<uint32_t, record_snapshot_fields_limit> columns;
        std::iota(columns.begin(), columns.end(), 0u);
        std::vector<RecordPageSelection> pages;
        for (size_t i = 0; i < count; ++i) {
            pages.push_back({uint32_t(i), std::span{columns}.first(bindings.fields()[selected[i].binding].layout.columns.size()),
                0, record_snapshot_rows_limit});
        }
        const bool captured_desired = capture_record_arrays(*this, values, pages, desired, error);
        require_with_context(captured_desired, error);
        publish_record_candidates(staged, expected, desired, output);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::smalls
