#include "propset_assignments.hpp"

#include "../objects/ObjectAbilityEdits.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/propset_records.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <tuple>
#include <type_traits>
#include <utility>

namespace nw::server {
namespace {

auto key(const PropsetSlotVersion& row) noexcept { return std::tie(row.target, row.element); }
auto key(const PropsetRequestedField& row) noexcept { return std::tie(row.target, row.first); }

void current(smalls::Runtime& runtime, const PropsetBindings& bindings)
{
    require_with_context(&runtime == &kernel::runtime(), "Propset assignments require the active kernel Runtime");
    const auto& manifest = bindings.manifest();
    require_with_context(manifest.world && manifest.generation && bindings.runtime_generation(), "Missing propset assignment bindings");
    smalls::PropsetFieldBindings epoch;
    std::string error;
    const bool described = runtime.describe_propset_fields({}, epoch, error);
    require_with_context(described, error);
    require_with_context(epoch.generation() == bindings.runtime_generation(), "Stale propset assignment Runtime");
}

void current(smalls::Runtime& runtime, const PropsetBindings& bindings, const PropsetVersions& versions)
{
    current(runtime, bindings);
    require_with_context(versions.world() == bindings.manifest().world
            && versions.generation() == bindings.manifest().generation
            && versions.runtime_generation() == bindings.runtime_generation(),
        "Stale or missing propset version table");
}

const PropsetSchemaField& declared_field(const PropsetBindings& bindings, const PropsetGrantedField& target)
{
    const auto& schemas = bindings.manifest().schemas;
    require_with_context(target.schema && target.schema <= schemas.size(), "Unknown assignment schema");
    const auto& schema = schemas[target.schema - 1];
    require_with_context(target.field && target.field <= schema.fields.size(), "Unknown assignment field");
    require_with_context(target.owner.id != object_invalid && target.owner.version != ObjectHandle::max_version
            && target.owner.type > ObjectType::invalid && target.owner.type <= ObjectType::player,
        "Invalid assignment owner handle");
    require_with_context(schema.object_type == ObjectType::invalid || schema.object_type == target.owner.type
            || (schema.object_type == ObjectType::creature && target.owner.type == ObjectType::player),
        "Assignment owner does not match schema restriction");
    return schema.fields[target.field - 1];
}

const PropsetSchemaField& field(const PropsetBindings& bindings, const PropsetGrantedField& target)
{
    const auto& result = declared_field(bindings, target);
    require_with_context(result.shape != smalls::PropsetFieldShape::record_array,
        "Record arrays require record assignment admission");
    return result;
}

const PropsetSchemaField& assignable_field(const PropsetBindings& bindings, const PropsetGrantedField& target)
{
    const auto& result = field(bindings, target);
    require_with_context(bindings.assignment_allowed(target.schema, target.field), "Propset field is not declared assignable");
    require_with_context(result.shape != smalls::PropsetFieldShape::dynamic_array,
        "Dynamic assignments require structural version tracking");
    require_with_context(result.shape == smalls::PropsetFieldShape::scalar || result.shape == smalls::PropsetFieldShape::fixed_array,
        "Unsupported propset assignment shape");
    return result;
}

bool live(ObjectHandle owner)
{
    const auto* object = kernel::objects().get_object_base(owner);
    return object && object->handle() == owner;
}

void present(smalls::Runtime& runtime, const smalls::PropsetFieldBindings& bindings,
    const smalls::PropsetFieldSelection& selection)
{
    require_with_context(live(selection.owner), "Stale or mismatched full assignment owner");
    require_with_context(selection.binding < bindings.fields().size(), "Assignment binding index is invalid");
    const auto& description = bindings.fields()[selection.binding];
    if (description.native_storage == smalls::PropsetNativeStorage::item_visuals) {
        require_with_context(selection.owner.type == ObjectType::item
                && kernel::objects().components().find_item_visuals(selection.owner) != nullptr,
            "Assignment item visual component is absent");
        return;
    }
    if (description.native_storage == smalls::PropsetNativeStorage::item_properties) {
        require_with_context(selection.owner.type == ObjectType::item,
            "Assignment item property owner must be an Item");
        return;
    }
    if (description.native_storage == smalls::PropsetNativeStorage::area_fields) {
        require_with_context(selection.owner.type == ObjectType::area,
            "Assignment Area field owner must be an Area");
        return;
    }
    if (description.native_storage == smalls::PropsetNativeStorage::module_fields) {
        require_with_context(selection.owner.type == ObjectType::module,
            "Assignment Module field owner must be a Module");
        return;
    }
    const auto value = runtime.find_propset_ref(description.schema, selection.owner);
    require_with_context(value.type_id == description.schema && value.storage == smalls::ValueStorage::propset
            && value.data.propset_ptr,
        "Assignment component is absent");
}

void validate_grants(const PropsetBindings& bindings, std::span<const PropsetRequestedField> grants)
{
    require_with_context(grants.size() <= propset_grants_limit, "Assignment grants exceed 4096 ranges");
    for (size_t i = 0; i < grants.size(); ++i) {
        const auto& grant = grants[i];
        ERRARE("[server/assignments] grant {} owner={} schema={} field={} first={} count={}",
            i, grant.target.owner.to_ull(), grant.target.schema, grant.target.field, grant.first, grant.count);
        const auto& description = field(bindings, grant.target);
        require_with_context(grant.count && grant.first <= description.total_limit
                && grant.count <= description.total_limit - grant.first,
            "Assignment grant exceeds declared field extent");
        if (i) {
            const auto& prior = grants[i - 1];
            require_with_context(key(prior) < key(grant), "Assignment grants must be sorted and unique");
            require_with_context(prior.target != grant.target || prior.first + prior.count <= grant.first,
                "Assignment grants overlap");
        }
    }
}

std::array<smalls::PropsetFieldSelection, smalls::propset_snapshot_fields_limit> admit(
    const PropsetBindings& bindings, std::span<const uint32_t> offsets,
    std::span<const PropsetRequestedField> grants, std::span<const PropsetRequestedField> requests,
    std::span<const uint32_t> elements = {}, AdmissionFailure* failure = nullptr)
{
    require_with_context(requests.size() <= smalls::propset_snapshot_fields_limit, "Assignments exceed 128 selected ranges");
    if (failure) { *failure = AdmissionFailure::unavailable; }
    validate_grants(bindings, grants);
    if (failure) { *failure = AdmissionFailure::rejected; }
    std::array<smalls::PropsetFieldSelection, smalls::propset_snapshot_fields_limit> result{};
    std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
    size_t owner_count = 0, element_offset = 0;
    const auto require_granted = [&](const PropsetRequestedField& request) {
        auto grant = std::ranges::upper_bound(grants, key(request), {}, [](const auto& row) { return key(row); });
        require_with_context(grant != grants.begin(), "Assignment range is not granted");
        --grant;
        require_with_context(grant->target == request.target && request.first >= grant->first
                && request.first - grant->first <= grant->count
                && request.count <= grant->count - (request.first - grant->first),
            "Assignment range is not granted");
    };
    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& request = requests[i];
        ERRARE("[server/assignments] selection {} owner={} schema={} field={} first={} count={}",
            i, request.target.owner.to_ull(), request.target.schema, request.target.field, request.first, request.count);
        const auto& description = assignable_field(bindings, request.target);
        if (elements.empty()) {
            require_with_context(request.count && request.count <= smalls::propset_snapshot_page_limit
                    && request.first <= description.extent && request.count <= description.extent - request.first,
                "Assignment selection exceeds scalar/fixed extent or 128 elements");
            require_granted(request);
        } else {
            // Payload validation has already established the packed index span.
            for (const auto element : elements.subspan(element_offset, request.count)) {
                ERRARE("[server/assignments] selected element={}", element);
                require_with_context(element < description.extent, "Assignment index exceeds scalar/fixed extent");
                require_granted({request.target, element, 1});
            }
            element_offset += request.count;
        }
        const auto admitted_owners = std::span{owners}.first(owner_count);
        if (std::ranges::find(admitted_owners, request.target.owner) == admitted_owners.end()) {
            require_with_context(owner_count < owners.size(), "Assignments exceed 16 owners");
            owners[owner_count++] = request.target.owner;
        }
        for (const auto& prior : requests.first(i)) {
            require_with_context(prior.target != request.target || (elements.empty() && (prior.first + prior.count <= request.first || request.first + request.count <= prior.first)),
                "Assignment selections overlap");
        }
        result[i] = {request.target.owner, offsets[request.target.schema - 1] + request.target.field - 1, request.first, request.count};
    }
    return result;
}

auto find_slot(std::span<const PropsetSlotVersion> rows, const PropsetGrantedField& target, uint32_t element)
{
    return std::ranges::lower_bound(rows, std::tie(target, element), {}, [](const auto& row) { return key(row); });
}

uint64_t version(std::span<const PropsetSlotVersion> rows, const PropsetGrantedField& target, uint32_t element)
{
    const auto found = find_slot(rows, target, element);
    return found != rows.end() && found->target == target && found->element == element ? found->version : 1;
}

size_t validate_values(const PropsetAssignmentBatch& input)
{
    require_with_context(input.expected.resources.empty() && input.desired.resources.empty(), "Element assignments do not accept resource columns");
    require_with_context(input.fields.size() <= smalls::propset_snapshot_fields_limit, "Assignments exceed 128 selected ranges");
    const std::array before_sizes{input.expected.integers.size(), input.expected.reals.size(), input.expected.booleans.size()};
    const std::array after_sizes{input.desired.integers.size(), input.desired.reals.size(), input.desired.booleans.size()};
    require_with_context(before_sizes == after_sizes, "Assignment before/after column sizes differ");
    size_t bytes = input.fields.size() * sizeof(PropsetBaselineField);
    const auto charge = [&](size_t count, size_t width) {
        require_with_context(count <= (smalls::propset_snapshot_bytes_limit - bytes) / width, "Assignment values exceed 1 MiB");
        bytes += count * width;
    };
    charge(before_sizes[0], sizeof(int32_t));
    charge(before_sizes[1], sizeof(float));
    charge(before_sizes[2], sizeof(uint8_t));
    require_with_context(input.elements.size() <= propset_assignment_elements_limit, "Assignment indices exceed 16384 elements");
    charge(input.elements.size(), sizeof(uint32_t));
    std::array<size_t, 3> used{};
    size_t total = 0;
    for (size_t i = 0; i < input.fields.size(); ++i) {
        const auto& row = input.fields[i];
        ERRARE("[server/assignments] payload row={} owner={} schema={} field={} offset={} count={}",
            i, row.target.owner.to_ull(), row.target.schema, row.target.field, row.offset, row.count);
        const auto column = static_cast<size_t>(row.primitive);
        require_with_context(column < used.size() && row.present && row.count
                && row.total <= smalls::propset_snapshot_array_limit
                && row.first <= row.total && row.count <= row.total - row.first,
            "Assignment payload requires present nonempty bounded selections");
        if (input.elements.empty()) {
            require_with_context(row.count <= smalls::propset_snapshot_page_limit, "Assignment row exceeds 128 elements");
        } else {
            require_with_context(row.first == 0 && total <= input.elements.size()
                    && row.count <= input.elements.size() - total,
                "Indexed assignment rows require first=0 and packed indices");
            const auto indices = std::span{input.elements}.subspan(total, row.count);
            for (size_t element = 0; element < indices.size(); ++element) {
                ERRARE("[server/assignments] payload index={} element={} extent={}", element, indices[element], row.total);
                require_with_context(indices[element] < row.total && (!element || indices[element - 1] < indices[element]),
                    "Assignment indices must be strictly increasing within each field extent");
            }
        }
        require_with_context(row.offset == used[column] && used[column] <= before_sizes[column]
                && row.count <= before_sizes[column] - used[column],
            "Assignment columns must be packed in request-row order");
        used[column] += row.count;
        total += row.count;
    }
    require_with_context(used == before_sizes && input.versions.size() == total, "Assignment has unused values or mismatched version count");
    require_with_context(input.elements.empty() || input.elements.size() == total, "Assignment has unused indices");
    const std::array sides{&input.expected, &input.desired};
    for (size_t side = 0; side < sides.size(); ++side) {
        ERRARE("[server/assignments] {} values", side ? "desired" : "expected");
        const auto& values = *sides[side];
        const auto real = std::ranges::find_if(values.reals, [](float value) { return !std::isfinite(value); });
        if (real != values.reals.end()) {
            ERRARE("[server/assignments] real index={} value={}", real - values.reals.begin(), *real);
            require_with_context(false, "Assignment floats must be finite");
        }
        const auto boolean = std::ranges::find_if(values.booleans, [](uint8_t value) { return value > 1; });
        if (boolean != values.booleans.end()) {
            ERRARE("[server/assignments] boolean index={} value={}", boolean - values.booleans.begin(), *boolean);
            require_with_context(false, "Assignment booleans must be 0 or 1");
        }
    }
    return total;
}

bool changed(const PropsetAssignmentBatch& input, const PropsetBaselineField& row, uint32_t offset)
{
    const auto index = row.offset + offset;
    switch (row.primitive) {
    case smalls::PropsetPrimitive::integer:
        return input.expected.integers[index] != input.desired.integers[index];
    case smalls::PropsetPrimitive::real:
        return std::bit_cast<uint32_t>(input.expected.reals[index]) != std::bit_cast<uint32_t>(input.desired.reals[index]);
    case smalls::PropsetPrimitive::boolean:
        return input.expected.booleans[index] != input.desired.booleans[index];
    case smalls::PropsetPrimitive::resref:
        return false;
    }
    return false;
}

uint32_t append_effect(PropsetAssignmentEffects& output, const PropsetAssignmentBatch& input,
    const PropsetBaselineField& row, uint32_t offset)
{
    const auto index = row.offset + offset;
    switch (row.primitive) {
    case smalls::PropsetPrimitive::integer: {
        const auto destination = static_cast<uint32_t>(output.before.integers.size());
        output.before.integers.push_back(input.expected.integers[index]);
        output.after.integers.push_back(input.desired.integers[index]);
        return destination;
    }
    case smalls::PropsetPrimitive::real: {
        const auto destination = static_cast<uint32_t>(output.before.reals.size());
        output.before.reals.push_back(input.expected.reals[index]);
        output.after.reals.push_back(input.desired.reals[index]);
        return destination;
    }
    case smalls::PropsetPrimitive::boolean: {
        const auto destination = static_cast<uint32_t>(output.before.booleans.size());
        output.before.booleans.push_back(input.expected.booleans[index]);
        output.after.booleans.push_back(input.desired.booleans[index]);
        return destination;
    }
    case smalls::PropsetPrimitive::resref:
        return 0;
    }
    return 0;
}

void reserve_effects(PropsetAssignmentEffects& output, const PropsetAssignmentBatch& input, size_t elements)
{
    output.fields.reserve(elements);
    output.before.integers.reserve(input.expected.integers.size());
    output.after.integers.reserve(input.expected.integers.size());
    output.before.reals.reserve(input.expected.reals.size());
    output.after.reals.reserve(input.expected.reals.size());
    output.before.booleans.reserve(input.expected.booleans.size());
    output.after.booleans.reserve(input.expected.booleans.size());
    size_t bytes = 0;
    const auto charge = [&](size_t count, size_t width) {
        require_with_context(count <= (smalls::propset_snapshot_bytes_limit - bytes) / width, "Assignment effects exceed 1 MiB owned storage");
        bytes += count * width;
    };
    charge(output.fields.capacity(), sizeof(PropsetAssignmentEffect));
    const std::array sides{&output.before, &output.after};
    for (const auto* side : sides) {
        charge(side->integers.capacity(), sizeof(int32_t));
        charge(side->reals.capacity(), sizeof(float));
        charge(side->booleans.capacity(), sizeof(uint8_t));
    }
}

} // namespace

PreparedPropsetAssignments& PreparedPropsetAssignments::operator=(PreparedPropsetAssignments&& other) noexcept
{
    if (this != &other) {
        native_ = std::move(other.native_);
        changes_ = std::move(other.changes_);
    }
    return *this;
}

bool bind_propset_versions(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetSlotVersion> input, PropsetVersions& output, std::string& error)
{
    ERRARE("[server/assignments] bind versions world={} generation={} rows={}", bindings.manifest().world, bindings.manifest().generation, input.size());
    try {
        current(runtime, bindings);
        require_with_context(!output.world_ || output.world_ != bindings.manifest().world
                || output.generation_ < bindings.manifest().generation,
            "Version table reset requires a new world or greater schema generation");
        require_with_context(input.size() <= propset_versions_limit, "Propset version table exceeds 100000 slots");
        std::vector<PropsetSlotVersion> staged(input.begin(), input.end());
        for (const auto& row : staged) {
            ERRARE("[server/assignments] seed owner={} schema={} field={} element={} version={}",
                row.target.owner.to_ull(), row.target.schema, row.target.field, row.element, row.version);
            const auto& description = declared_field(bindings, row.target);
            require_with_context(bindings.assignment_allowed(row.target.schema, row.target.field), "Propset field is not declared assignable");
            const bool record = description.shape == smalls::PropsetFieldShape::record_array;
            const bool array = record || description.shape == smalls::PropsetFieldShape::dynamic_array;
            require_with_context((array ? row.element == propset_array_version_element : row.element < description.extent)
                    && row.version >= 2 && row.version <= INT64_MAX,
                "Invalid propset slot seed element or version");
            const auto binding = bindings.first_fields_[row.target.schema - 1] + row.target.field - 1;
            present(runtime, bindings.local_, {row.target.owner, binding, array ? 0 : row.element, 1});
            if (record) {
                const auto& local = bindings.local_.fields()[binding];
                const smalls::PropsetFieldRequest request{local.schema, local.field, local.native_storage};
                smalls::PropsetRecordBindings records;
                const bool described = runtime.describe_propset_records({&request, 1}, records, error);
                require_with_context(described, error);
                const smalls::PropsetFieldSelection selected{row.target.owner, 0, 0, 1};
                smalls::RecordPage page;
                const bool captured = runtime.capture_propset_records(records, {&selected, 1}, {&page, 1}, error);
                require_with_context(captured, error);
                require_with_context(page.total <= description.total_limit, "Record seed exceeds declared total limit");
            } else if (array) {
                const smalls::PropsetFieldSelection selected{row.target.owner, binding, 0, 1};
                smalls::PropsetSnapshot snapshot;
                const bool captured = runtime.capture_propset_fields(bindings.local_, {&selected, 1}, snapshot, error);
                require_with_context(captured, error);
                require_with_context(snapshot.fields[0].present, "Array seed storage is absent");
            }
        }
        std::ranges::sort(staged, {}, [](const auto& row) { return key(row); });
        require_with_context(std::ranges::adjacent_find(staged, [](const auto& a, const auto& b) { return key(a) == key(b); }) == staged.end(),
            "Repeated propset slot seed");
        output.rows_ = std::move(staged);
        output.world_ = bindings.manifest().world;
        output.generation_ = bindings.manifest().generation;
        output.runtime_generation_ = bindings.runtime_generation();
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prune_propset_versions(smalls::Runtime& runtime, const PropsetBindings& bindings,
    PropsetVersions& versions, std::string& error)
{
    ERRARE("[server/assignments] prune world={} generation={} rows={}", versions.world(), versions.generation(), versions.rows().size());
    try {
        current(runtime, bindings, versions);
        std::erase_if(versions.rows_, [](const auto& row) { return !live(row.target.owner); });
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

std::array<smalls::PropsetFieldSelection, smalls::propset_snapshot_fields_limit>
detail::PropsetAssignmentChanges::admit_requests(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetRequestedField> grants, const PropsetVersions& versions,
    std::span<const PropsetRequestedField> requests)
{
    current(runtime, bindings, versions);
    return nw::server::admit(bindings, bindings.first_fields_, grants, requests);
}

bool detail::PropsetAssignmentChanges::capture_admitted(smalls::Runtime& runtime, const PropsetBindings& bindings,
    const PropsetVersions& versions, std::span<const PropsetRequestedField> requests,
    std::span<const smalls::PropsetFieldSelection> selections, PropsetAssignmentBatch& output, std::string& error)
{
    for (size_t i = 0; i < selections.size(); ++i) {
        ERRARE("[server/assignments] capture selection={} owner={}", i, selections[i].owner.to_ull());
        present(runtime, bindings.local_, selections[i]);
    }
    smalls::PropsetSnapshot snapshot;
    if (!runtime.capture_propset_fields(bindings.local_, selections, snapshot, error)) { return false; }
    PropsetAssignmentBatch staged;
    staged.world = bindings.manifest().world;
    staged.generation = bindings.manifest().generation;
    staged.fields.reserve(snapshot.fields.size());
    size_t total = 0;
    for (size_t i = 0; i < snapshot.fields.size(); ++i) {
        const auto& row = snapshot.fields[i];
        const auto& request = requests[i];
        const auto& description = field(bindings, request.target);
        require_with_context(row.present && row.count == request.count && row.total == description.extent,
            "Assignment capture omitted or clipped selected storage");
        staged.fields.push_back({request.target, row.primitive, row.present, row.total, row.first, row.offset, row.count});
        total += row.count;
    }
    staged.expected = {std::move(snapshot.integers), std::move(snapshot.reals), std::move(snapshot.booleans)};
    staged.desired = staged.expected;
    staged.versions.reserve(total);
    for (const auto& row : staged.fields) {
        for (uint32_t i = 0; i < row.count; ++i) {
            staged.versions.push_back(version(versions.rows(), row.target, row.first + i));
        }
    }
    output = std::move(staged);
    return true;
}

bool capture_propset_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetRequestedField> grants, const PropsetVersions& versions,
    std::span<const PropsetRequestedField> requests, PropsetAssignmentBatch& output, std::string& error)
{
    ERRARE("[server/assignments] capture world={} generation={} selections={}", versions.world(), versions.generation(), requests.size());
    try {
        const auto selected = detail::PropsetAssignmentChanges::admit_requests(runtime, bindings, grants, versions, requests);
        if (!detail::PropsetAssignmentChanges::capture_admitted(runtime, bindings, versions, requests,
                std::span{selected}.first(requests.size()), output, error)) { return false; }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_propset_array_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetGrantedField> grants, const PropsetVersions& versions,
    std::span<const PropsetGrantedField> requests, PropsetArrayAssignmentBatch& output, std::string& error)
{
    ERRARE("[server/arrays] capture world={} generation={} fields={}", versions.world(), versions.generation(), requests.size());
    error.clear();
    try {
        current(runtime, bindings, versions);
        require_with_context(grants.size() <= propset_grants_limit && std::ranges::is_sorted(grants)
                && std::ranges::adjacent_find(grants) == grants.end(),
            "Array grants must be bounded, sorted and unique");
        for (const auto& grant : grants) {
            require_with_context(field(bindings, grant).shape == smalls::PropsetFieldShape::dynamic_array
                    && bindings.assignment_allowed(grant.schema, grant.field),
                "Invalid whole-array assignment grant");
        }
        require_with_context(requests.size() <= smalls::propset_snapshot_fields_limit, "Array capture exceeds 128 fields");
        std::array<smalls::PropsetFieldSelection, smalls::propset_snapshot_fields_limit> selected{};
        std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
        size_t owner_count = 0;
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& request = requests[i];
            ERRARE("[server/arrays] row={} owner={} schema={} field={}", i, request.owner.to_ull(), request.schema, request.field);
            require_with_context(std::ranges::binary_search(grants, request), "Array field is not granted");
            require_with_context(std::ranges::find(requests.first(i), request) == requests.first(i).end(), "Repeated array capture target");
            const auto seen = std::span{owners}.first(owner_count);
            if (std::ranges::find(seen, request.owner) == seen.end()) {
                require_with_context(owner_count < owners.size(), "Array capture exceeds 16 owners");
                owners[owner_count++] = request.owner;
            }
            selected[i] = {request.owner, bindings.first_fields_[request.schema - 1] + request.field - 1, 0, 1};
            present(runtime, bindings.local_, selected[i]);
        }
        smalls::PropsetSnapshot lengths;
        const bool captured = runtime.capture_propset_fields(bindings.local_, std::span{selected}.first(requests.size()), lengths, error);
        require_with_context(captured, error);
        size_t elements = 0;
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& row = lengths.fields[i];
            require_with_context(row.present && row.total <= field(bindings, requests[i]).total_limit,
                "Array capture storage is absent or exceeds declared extent");
            require_with_context(row.total <= (propset_assignment_elements_limit - elements) / 2,
                "Array capture exceeds 16384 combined before/after elements");
            elements += size_t(row.total) * 2;
        }
        PropsetArrayAssignmentBatch staged;
        staged.world = versions.world();
        staged.generation = versions.generation();
        staged.fields.reserve(requests.size());
        size_t bytes = staged.fields.capacity() * sizeof(PropsetArrayAssignmentField);
        const auto charge = [&](size_t count, size_t width) {
            require_with_context(count <= (smalls::propset_snapshot_bytes_limit - bytes) / width, "Array capture exceeds 1 MiB");
            bytes += count * width;
        };
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& row = lengths.fields[i];
            const std::array offsets{staged.expected.integers.size(), staged.expected.reals.size(), staged.expected.booleans.size(), staged.expected.resources.size()};
            const auto offset = static_cast<uint32_t>(offsets[static_cast<size_t>(row.primitive)]);
            staged.fields.push_back({requests[i], row.primitive, offset, row.total, offset, row.total,
                version(versions.rows(), requests[i], propset_array_version_element)});
            for (uint32_t first = 0; first < row.total;) {
                auto page = selected[i];
                page.first = first;
                page.count = std::min(smalls::propset_snapshot_page_limit, row.total - first);
                smalls::PropsetSnapshot values;
                const bool page_captured = runtime.capture_propset_fields(bindings.local_, {&page, 1}, values, error);
                require_with_context(page_captured, error);
                require_with_context(values.fields[0].present && values.fields[0].total == row.total && values.fields[0].count == page.count,
                    "Array capture changed or clipped a page");
                charge(values.integers.size() * 2, sizeof(int32_t));
                charge(values.reals.size() * 2, sizeof(float));
                charge(values.booleans.size() * 2, sizeof(uint8_t));
                charge(values.resources.size() * 2, sizeof(std::string));
                for (const auto& value : values.resources) {
                    charge((value.size() + 1) * 2, 1);
                }
                staged.expected.resources.insert(staged.expected.resources.end(), values.resources.begin(), values.resources.end());
                staged.expected.integers.insert(staged.expected.integers.end(), values.integers.begin(), values.integers.end());
                staged.expected.reals.insert(staged.expected.reals.end(), values.reals.begin(), values.reals.end());
                staged.expected.booleans.insert(staged.expected.booleans.end(), values.booleans.begin(), values.booleans.end());
                first += page.count;
            }
        }
        require_with_context(std::ranges::all_of(staged.expected.reals, [](float value) { return std::isfinite(value); })
                && std::ranges::all_of(staged.expected.booleans, [](uint8_t value) { return value <= 1; }),
            "Array capture contains invalid primitive values");
        staged.desired = staged.expected;
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

detail::PropsetAssignmentChanges::Metadata detail::PropsetAssignmentChanges::admit(
    smalls::Runtime& runtime, const PropsetBindings& bindings, std::span<const PropsetRequestedField> grants,
    const PropsetVersions& versions, const PropsetAssignmentBatch& input, AdmissionFailure& failure)
{
    current(runtime, bindings, versions);
    failure = AdmissionFailure::rejected;
    require_with_context(input.world == versions.world() && input.generation == versions.generation(), "Stale assignment batch epoch");
    Metadata result;
    result.elements = validate_values(input);
    std::array<PropsetRequestedField, smalls::propset_snapshot_fields_limit> requested{};
    for (size_t i = 0; i < input.fields.size(); ++i) {
        const auto& row = input.fields[i];
        requested[i] = {row.target, row.first, row.count};
    }
    const auto selected = nw::server::admit(bindings, bindings.first_fields_, grants, std::span{requested}.first(input.fields.size()), input.elements, &failure);
    auto& expected = result.expected;
    auto& desired = result.desired;
    expected.fields.reserve(input.fields.size());
    for (size_t i = 0; i < input.fields.size(); ++i) {
        const auto& row = input.fields[i];
        ERRARE("[server/assignments] prepare selection={} owner={} schema={} field={}", i, row.target.owner.to_ull(), row.target.schema, row.target.field);
        const auto& description = field(bindings, row.target);
        require_with_context(row.primitive == description.primitive && row.total == description.extent,
            "Assignment primitive or extent differs from its declaration");
        if (row.primitive == smalls::PropsetPrimitive::integer) {
            const auto& rule = bindings.assignments_[selected[i].binding];
            for (uint32_t j = 0; j < row.count; ++j) {
                const auto value = input.desired.integers[row.offset + j];
                if (value < rule.minimum || value > rule.maximum) {
                    ERRARE("[server/assignments] element={} desired={} minimum={} maximum={}", j, value, rule.minimum, rule.maximum);
                    require_with_context(false, "Desired integer is outside profile assignment bounds");
                }
            }
        }
        expected.fields.push_back({row.target.owner, selected[i].binding, row.primitive, true, row.total, row.first, row.offset, row.count});
    }
    desired.fields = expected.fields;
    expected.integers = input.expected.integers;
    expected.reals = input.expected.reals;
    expected.booleans = input.expected.booleans;
    desired.integers = input.desired.integers;
    desired.reals = input.desired.reals;
    desired.booleans = input.desired.booleans;
    failure = AdmissionFailure::unavailable;
    return result;
}

void detail::PropsetAssignmentChanges::validate_policy(smalls::Runtime& runtime, const PropsetBindings& bindings,
    const PropsetAssignmentBatch& input, const PropsetReadDependencies& dependencies, std::string& error, AdmissionFailure& failure, std::vector<smalls::ProfileRecordCandidate>* records, bool forward_edit)
{
    // Only admitted inputs reach this helper. No VM call for equal-value writes:
    // read dependency validation intentionally uses that same preparation path.
    std::vector<smalls::ProfilePrimitiveCandidate> rows;
    PropsetAssignmentValues before, after;
    const auto append = [&](const auto& row, uint32_t index, uint32_t element,
                            const PropsetAssignmentValues& expected, const PropsetAssignmentValues* desired) {
        const auto binding = bindings.first_fields_[row.target.schema - 1] + row.target.field - 1;
        smalls::ProfilePrimitiveCandidate candidate{row.target.owner, binding, element};
        const auto pack = [&](auto& b, auto& a, const auto& source, const auto* destination) {
            candidate.before = uint32_t(b.size());
            b.push_back(source[row.offset + index]);
            if (destination) {
                candidate.after = uint32_t(a.size());
                a.push_back((*destination)[row.offset + index]);
            }
        };
        switch (row.primitive) {
        case smalls::PropsetPrimitive::integer:
            pack(before.integers, after.integers, expected.integers, desired ? &desired->integers : nullptr);
            break;
        case smalls::PropsetPrimitive::real:
            pack(before.reals, after.reals, expected.reals, desired ? &desired->reals : nullptr);
            break;
        case smalls::PropsetPrimitive::boolean:
            pack(before.booleans, after.booleans, expected.booleans, desired ? &desired->booleans : nullptr);
            break;
        case smalls::PropsetPrimitive::resref:
            break;
        }
        rows.push_back(candidate);
    };
    size_t position = 0;
    for (const auto& row : input.fields) {
        for (uint32_t i = 0; i < row.count; ++i, ++position) {
            if (!changed(input, row, i)) { continue; }
            append(row, i, input.elements.empty() ? row.first + i : input.elements[position], input.expected, &input.desired);
        }
    }
    if (rows.empty()) { return; }
    position = 0;
    for (const auto& row : dependencies.fields) {
        for (uint32_t i = 0; i < row.count; ++i, ++position) {
            append(row, i, dependencies.elements.empty() ? row.first + i : dependencies.elements[position], dependencies.expected, nullptr);
        }
    }
    auto status = smalls::ProfileValidationStatus::unavailable;
    // Retained inverses restore accepted values, including pre-policy authored
    // state. Structural admission/CAS still run, and preparation below still
    // checks that restoration cannot introduce unrecorded derived effects.
    if (forward_edit) {
        const bool valid = runtime.profile_validate_primitive_assignments(bindings.local_, rows,
            {before.integers, before.reals, before.booleans}, {after.integers, after.reals, after.booleans}, error, &status);
        failure = status == smalls::ProfileValidationStatus::rejected ? AdmissionFailure::rejected
            : status == smalls::ProfileValidationStatus::conflict     ? AdmissionFailure::conflict
                                                                      : AdmissionFailure::unavailable;
        require_with_context(valid, error);
    }
    std::vector<smalls::ProfileRecordCandidate> derived_records;
    const bool prepared = runtime.profile_prepare_primitive_assignments(bindings.local_, rows,
        {before.integers, before.reals, before.booleans}, {after.integers, after.reals, after.booleans}, derived_records, error, &status);
    failure = status == smalls::ProfileValidationStatus::rejected ? AdmissionFailure::rejected
        : status == smalls::ProfileValidationStatus::conflict     ? AdmissionFailure::conflict
                                                                  : AdmissionFailure::unavailable;
    require_with_context(prepared, error);
    failure = AdmissionFailure::rejected;
    require_with_context(records || derived_records.empty(), "Derived records require combined object admission");
    if (records) { *records = std::move(derived_records); }
}

void detail::PropsetAssignmentChanges::prepare(smalls::Runtime&, PropsetVersions& versions,
    const PropsetAssignmentBatch& input, size_t elements, AdmissionFailure& failure)
{
    effects_.world = input.world;
    effects_.generation = input.generation;
    reserve_effects(effects_, input, elements);
    updates_.reserve(elements);
    inserted_.reserve(elements);
    size_t guard = 0;
    for (const auto& row : input.fields) {
        for (uint32_t i = 0; i < row.count; ++i, ++guard) {
            const auto element = input.elements.empty() ? row.first + i : input.elements[guard];
            const bool different = changed(input, row, i);
            stage_slot(versions, row.target, element, input.versions[guard], different, failure);
            if (!different) { continue; }
            const auto before = input.versions[guard];
            const auto offset = append_effect(effects_, input, row, i);
            effects_.fields.push_back({row.target, element, row.primitive, offset, before, before + 1});
        }
    }
}

void detail::PropsetAssignmentChanges::stage_slot(const PropsetVersions& versions, PropsetGrantedField target,
    uint32_t element, uint64_t expected, bool different, AdmissionFailure& failure)
{
    const auto found = find_slot(versions.rows(), target, element);
    const bool retained = found != versions.rows().end() && found->target == target && found->element == element;
    const auto before = retained ? found->version : uint64_t{1};
    ERRARE("[server/assignments] owner={} schema={} field={} element={} expected={} current={}",
        target.owner.to_ull(), target.schema, target.field, element, expected, before);
    if (expected != before) { failure = AdmissionFailure::conflict; }
    require_with_context(expected == before, "Propset slot version conflict");
    if (!different) { return; }
    if (before == INT64_MAX) { failure = AdmissionFailure::capacity; }
    require_with_context(before < INT64_MAX, "Propset slot version exhausted");
    if (retained) {
        updates_.push_back({static_cast<size_t>(found - versions.rows().begin()), before + 1});
    } else {
        inserted_.push_back({target, element, before + 1});
    }
}

void detail::PropsetAssignmentChanges::finish_preparation(smalls::Runtime& runtime, PropsetVersions& versions, AdmissionFailure& failure)
{
    if (inserted_.size() > propset_versions_limit - versions.rows_.size()) { failure = AdmissionFailure::capacity; }
    require_with_context(inserted_.size() <= propset_versions_limit - versions.rows_.size(), "Propset version table exceeds 100000 slots");
    std::ranges::sort(inserted_, {}, [](const auto& row) { return key(row); });
    previous_size_ = versions.rows_.size();
    final_size_ = previous_size_ + inserted_.size();
    if (final_size_ > versions.rows_.capacity()) {
        const size_t capacity = std::min(propset_versions_limit, std::max(final_size_, std::max(size_t{16}, versions.rows_.capacity() * 2)));
        versions.rows_.reserve(capacity);
    }
    runtime_ = &runtime;
    versions_ = &versions;
    world_ = versions.world();
    generation_ = versions.generation();
    runtime_generation_ = versions.runtime_generation();
}

bool detail::PropsetAssignmentChanges::can_publish(smalls::Runtime& runtime, const PropsetVersions& versions) const noexcept
{
    return runtime_ == &runtime && versions_ == &versions && world_ == versions.world_
        && generation_ == versions.generation_ && runtime_generation_ == versions.runtime_generation_
        && previous_size_ == versions.rows_.size() && final_size_ <= versions.rows_.capacity();
}

void detail::PropsetAssignmentChanges::publish(PropsetVersions& versions) noexcept
{
    static_assert(std::is_nothrow_default_constructible_v<PropsetSlotVersion>);
    static_assert(std::is_nothrow_copy_assignable_v<PropsetSlotVersion>);
    for (const auto& update : updates_) {
        versions.rows_[update.index].version = update.version;
    }
    versions.rows_.resize(final_size_);
    size_t old = previous_size_, added = inserted_.size(), destination = final_size_;
    while (added) {
        if (old && key(inserted_[added - 1]) < key(versions.rows_[old - 1])) {
            versions.rows_[--destination] = versions.rows_[--old];
        } else {
            versions.rows_[--destination] = inserted_[--added];
        }
    }
}

bool capture_propset_dependencies(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetRequestedField> grants, const PropsetVersions& versions,
    std::span<const PropsetRequestedField> requests, PropsetReadDependencies& output, std::string& error)
{
    ERRARE("[server/dependencies] capture fields={}", requests.size());
    PropsetAssignmentBatch captured;
    if (!capture_propset_assignments(runtime, bindings, grants, versions, requests, captured, error)) { return false; }
    output = {captured.world, captured.generation, std::move(captured.fields), std::move(captured.expected),
        std::move(captured.versions), std::move(captured.elements)};
    return true;
}

bool validate_propset_dependencies(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetRequestedField> grants, PropsetVersions& versions,
    const PropsetReadDependencies& input, std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/dependencies] validate fields={}", input.fields.size());
    if (failure) { *failure = AdmissionFailure::capacity; }
    try {
        // Bound storage before copying into the existing admission representation.
        require_with_context(input.expected.resources.empty(), "Primitive dependencies do not accept resource columns");
        require_with_context(input.fields.size() <= smalls::propset_snapshot_fields_limit
                && input.versions.size() <= propset_assignment_elements_limit
                && input.elements.size() <= propset_assignment_elements_limit
                && input.expected.integers.size() <= propset_assignment_elements_limit
                && input.expected.reals.size() <= propset_assignment_elements_limit - input.expected.integers.size()
                && input.expected.booleans.size() <= propset_assignment_elements_limit - input.expected.integers.size() - input.expected.reals.size(),
            "Read dependencies exceed primitive assignment limits");
        PropsetAssignmentBatch checked{input.world, input.generation, input.fields, input.expected,
            input.expected, input.versions, input.elements};
        PreparedPropsetAssignments prepared;
        if (!prepare_propset_assignments(runtime, bindings, grants, versions, checked, prepared, error, failure)) { return false; }
        // Equal sides validate expected bits and guards without publishing the
        // native token. Its destructor releases all preparation state here.
        require_with_context(prepared.effects().fields.empty(), "Read dependencies produced write effects");
        if (failure) { *failure = AdmissionFailure::none; }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_propset_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetRequestedField> grants, PropsetVersions& versions,
    const PropsetAssignmentBatch& input, PreparedPropsetAssignments& output, std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/assignments] prepare world={} generation={} selections={}", input.world, input.generation, input.fields.size());
    AdmissionFailure reason = AdmissionFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        auto metadata = detail::PropsetAssignmentChanges::admit(runtime, bindings, grants, versions, input, reason);
        detail::PropsetAssignmentChanges::validate_policy(runtime, bindings, input, {}, error, reason);
        PreparedPropsetAssignments staged;
        staged.changes_.prepare(runtime, versions, input, metadata.elements, reason);
        staged.changes_.finish_preparation(runtime, versions, reason);
        FieldEditFailure native_failure = FieldEditFailure::unavailable;
        if (!runtime.prepare_propset_fields(bindings.local_, metadata.expected, metadata.desired, input.elements, staged.native_, error, &native_failure)) {
            if (failure) { *failure = classify_field_edit_failure(native_failure); }
            return false;
        }
        output = std::move(staged);
        if (failure) { *failure = AdmissionFailure::none; }
        error.clear();
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = AdmissionFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_propset_assignments(smalls::Runtime& runtime, PropsetVersions& versions,
    PreparedPropsetAssignments&& prepared, PropsetAssignmentEffects& output) noexcept
{
    if (!prepared.ready() || !prepared.changes_.can_publish(runtime, versions)) { return false; }
    if (!runtime.publish_propset_fields(std::move(prepared.native_))) { return false; }
    prepared.changes_.publish(versions);
    static_assert(std::is_nothrow_move_assignable_v<PropsetAssignmentEffects>);
    output = std::move(prepared.changes_.effects_);
    return true;
}

PreparedPropsetArrayAssignments& PreparedPropsetArrayAssignments::operator=(PreparedPropsetArrayAssignments&& other) noexcept
{
    if (this != &other) {
        native_ = std::move(other.native_);
        counters_ = std::move(other.counters_);
        changes_ = std::move(other.changes_);
    }
    return *this;
}

namespace {
size_t validate_array_values(const PropsetBindings& bindings, const PropsetArrayAssignmentBatch& input)
{
    require_with_context(input.world && input.generation && bindings.runtime_generation()
            && input.world == bindings.manifest().world && input.generation == bindings.manifest().generation,
        "Stale array assignment epoch");
    require_with_context(input.fields.size() <= smalls::propset_snapshot_fields_limit, "Array assignments exceed 128 fields");
    size_t bytes = input.fields.size() * sizeof(PropsetArrayAssignmentField);
    const auto charge = [&](size_t count, size_t width) {
        require_with_context(count <= (smalls::propset_snapshot_bytes_limit - bytes) / width, "Array assignments exceed 1 MiB");
        bytes += count * width;
    };
    size_t elements = 0;
    for (const auto* side : {&input.expected, &input.desired}) {
        charge(side->integers.size(), sizeof(int32_t));
        charge(side->reals.size(), sizeof(float));
        charge(side->booleans.size(), sizeof(uint8_t));
        charge(side->resources.size(), sizeof(std::string));
        for (const auto& value : side->resources) {
            require_with_context(value.size() <= Resref::maximum_size && value.find('\0') == std::string::npos
                    && string::valid_utf8(value),
                "Invalid array assignment resource reference");
            charge(value.size() + 1, 1);
        }
        for (const auto count : {side->integers.size(), side->reals.size(), side->booleans.size(), side->resources.size()}) {
            require_with_context(count <= propset_assignment_elements_limit - elements, "Array assignments exceed 16384 combined elements");
            elements += count;
        }
    }
    std::array<size_t, 4> before_used{}, after_used{};
    const std::array before_sizes{input.expected.integers.size(), input.expected.reals.size(), input.expected.booleans.size(), input.expected.resources.size()};
    const std::array after_sizes{input.desired.integers.size(), input.desired.reals.size(), input.desired.booleans.size(), input.desired.resources.size()};
    std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
    size_t owner_count = 0;
    for (size_t i = 0; i < input.fields.size(); ++i) {
        const auto& row = input.fields[i];
        ERRARE("[server/arrays] row={} owner={} schema={} field={}", i, row.target.owner.to_ull(), row.target.schema, row.target.field);
        const auto& description = field(bindings, row.target);
        require_with_context(description.shape == smalls::PropsetFieldShape::dynamic_array
                && bindings.assignment_allowed(row.target.schema, row.target.field),
            "Invalid whole-array assignment field");
        require_with_context(row.primitive == description.primitive && row.before_count <= description.total_limit
                && row.after_count <= description.total_limit && row.version && row.version <= INT64_MAX,
            "Array assignment primitive, length or revision is invalid");
        const auto column = static_cast<size_t>(row.primitive);
        require_with_context(column < before_used.size() && row.before_offset == before_used[column] && row.after_offset == after_used[column]
                && row.before_count <= before_sizes[column] - before_used[column]
                && row.after_count <= after_sizes[column] - after_used[column],
            "Array columns must be packed in row order");
        before_used[column] += row.before_count;
        after_used[column] += row.after_count;
        for (size_t j = 0; j < i; ++j) {
            require_with_context(input.fields[j].target != row.target, "Repeated array assignment field");
        }
        const auto seen = std::span{owners}.first(owner_count);
        if (std::ranges::find(seen, row.target.owner) == seen.end()) {
            require_with_context(owner_count < owners.size(), "Array assignments exceed 16 owners");
            owners[owner_count++] = row.target.owner;
        }
    }
    require_with_context(before_used == before_sizes && after_used == after_sizes, "Unused array assignment values");
    for (const auto* side : {&input.expected, &input.desired}) {
        require_with_context(std::ranges::all_of(side->reals, [](float value) { return std::isfinite(value); })
                && std::ranges::all_of(side->booleans, [](uint8_t value) { return value <= 1; }),
            "Invalid array assignment primitive values");
    }
    return elements;
}
} // namespace

detail::PropsetAssignmentChanges::Metadata detail::PropsetAssignmentChanges::admit_arrays(
    smalls::Runtime& runtime, const PropsetBindings& bindings, std::span<const PropsetGrantedField> grants,
    const PropsetVersions& versions, const PropsetArrayAssignmentBatch& input, AdmissionFailure& failure)
{
    current(runtime, bindings, versions);
    failure = AdmissionFailure::rejected;
    require_with_context(input.world == versions.world() && input.generation == versions.generation(), "Stale array assignment epoch");
    require_with_context(grants.size() <= propset_grants_limit && std::ranges::is_sorted(grants)
            && std::ranges::adjacent_find(grants) == grants.end(),
        "Array grants must be bounded, sorted and unique");
    for (const auto& grant : grants) {
        require_with_context(field(bindings, grant).shape == smalls::PropsetFieldShape::dynamic_array
                && bindings.assignment_allowed(grant.schema, grant.field),
            "Invalid whole-array assignment grant");
    }
    require_with_context(input.fields.size() <= smalls::propset_snapshot_fields_limit, "Array assignments exceed 128 fields");
    for (const auto& row : input.fields) {
        require_with_context(std::ranges::binary_search(grants, row.target), "Array field is not granted");
    }
    Metadata metadata;
    metadata.elements = validate_array_values(bindings, input);
    auto& expected = metadata.expected;
    auto& desired = metadata.desired;
    for (const auto& row : input.fields) {
        const auto binding = bindings.first_fields_[row.target.schema - 1] + row.target.field - 1;
        expected.fields.push_back({row.target.owner, binding, row.primitive, true, row.before_count, 0, row.before_offset, row.before_count});
        desired.fields.push_back({row.target.owner, binding, row.primitive, true, row.after_count, 0, row.after_offset, row.after_count});
    }
    expected.integers = input.expected.integers;
    expected.reals = input.expected.reals;
    expected.booleans = input.expected.booleans;
    expected.resources = input.expected.resources;
    desired.integers = input.desired.integers;
    desired.reals = input.desired.reals;
    desired.booleans = input.desired.booleans;
    desired.resources = input.desired.resources;
    return metadata;
}

bool validate_propset_array_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetGrantedField> grants, const PropsetVersions& versions,
    const PropsetArrayAssignmentBatch& input, std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/arrays] validate profile candidates fields={}", input.fields.size());
    AdmissionFailure reason = AdmissionFailure::unavailable;
    try {
        const auto metadata = detail::PropsetAssignmentChanges::admit_arrays(runtime, bindings, grants, versions, input, reason);
        reason = AdmissionFailure::unavailable;
        auto status = smalls::ProfileValidationStatus::unavailable;
        const bool valid = runtime.profile_validate_array_assignments(bindings.local_, metadata.expected, metadata.desired, error, &status);
        switch (status) {
        case smalls::ProfileValidationStatus::accepted:
            reason = AdmissionFailure::none;
            break;
        case smalls::ProfileValidationStatus::rejected:
            reason = AdmissionFailure::rejected;
            break;
        case smalls::ProfileValidationStatus::conflict:
            reason = AdmissionFailure::conflict;
            break;
        case smalls::ProfileValidationStatus::unavailable:
            break;
        }
        if (failure) { *failure = reason; }
        return valid;
    } catch (const std::bad_alloc& ex) {
        reason = AdmissionFailure::capacity;
        error = error_with_context(ex.what());
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
    }
    if (failure) { *failure = reason; }
    return false;
}

bool validate_propset_record_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetGrantedField> grants, const PropsetVersions& versions,
    const PropsetRecordAssignmentBatch& input, std::string& error, AdmissionFailure* failure, bool forward_edit)
{
    ERRARE("[server/records] validate profile candidates fields={}", input.fields.size());
    AdmissionFailure reason = AdmissionFailure::unavailable;
    try {
        const auto metadata = detail::PropsetAssignmentChanges::admit_records(runtime, bindings, grants, versions, input, error, reason);
        reason = AdmissionFailure::unavailable;
        auto status = smalls::ProfileValidationStatus::unavailable;
        const bool valid = runtime.profile_validate_record_assignments(metadata.bindings, metadata.rows, error, &status, forward_edit);
        switch (status) {
        case smalls::ProfileValidationStatus::accepted:
            reason = AdmissionFailure::none;
            break;
        case smalls::ProfileValidationStatus::rejected:
            reason = AdmissionFailure::rejected;
            break;
        case smalls::ProfileValidationStatus::conflict:
            reason = AdmissionFailure::conflict;
            break;
        case smalls::ProfileValidationStatus::unavailable:
            break;
        }
        if (failure) { *failure = reason; }
        return valid;
    } catch (const std::bad_alloc& ex) {
        reason = AdmissionFailure::capacity;
        error = error_with_context(ex.what());
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
    }
    if (failure) { *failure = reason; }
    return false;
}

void detail::PropsetAssignmentChanges::prepare_arrays(const PropsetBindings& bindings,
    const PropsetVersions& versions, const PropsetArrayAssignmentBatch& input,
    PropsetArrayAssignmentBatch& changes, AdmissionFailure& failure)
{
    changes.world = input.world;
    changes.generation = input.generation;
    for (const auto& row : input.fields) {
        ERRARE("[server/arrays] owner={} schema={} field={}", row.target.owner.to_ull(), row.target.schema, row.target.field);
        auto changed_row = row;
        const auto pack = [&]<typename T>(const std::vector<T>& before, const std::vector<T>& after,
                              std::vector<T>& packed_before, std::vector<T>& packed_after) {
            const auto a = std::span{before}.subspan(row.before_offset, row.before_count);
            const auto b = std::span{after}.subspan(row.after_offset, row.after_count);
            if constexpr (std::is_same_v<T, std::string>) {
                if (std::ranges::equal(a, b)) { return false; }
            } else {
                if (std::ranges::equal(std::as_bytes(a), std::as_bytes(b))) { return false; }
            }
            changed_row.before_offset = static_cast<uint32_t>(packed_before.size());
            changed_row.after_offset = static_cast<uint32_t>(packed_after.size());
            packed_before.insert(packed_before.end(), a.begin(), a.end());
            packed_after.insert(packed_after.end(), b.begin(), b.end());
            return true;
        };
        bool different = false;
        switch (row.primitive) {
        case smalls::PropsetPrimitive::integer: {
            const auto binding = bindings.first_fields_[row.target.schema - 1] + row.target.field - 1;
            const auto& rule = bindings.assignments_[binding];
            for (const auto value : std::span{input.desired.integers}.subspan(row.after_offset, row.after_count)) {
                require_with_context(value >= rule.minimum && value <= rule.maximum, "Desired array integer is outside profile assignment bounds");
            }
            different = pack(input.expected.integers, input.desired.integers, changes.expected.integers, changes.desired.integers);
            break;
        }
        case smalls::PropsetPrimitive::real:
            different = pack(input.expected.reals, input.desired.reals, changes.expected.reals, changes.desired.reals);
            break;
        case smalls::PropsetPrimitive::boolean:
            different = pack(input.expected.booleans, input.desired.booleans, changes.expected.booleans, changes.desired.booleans);
            break;
        case smalls::PropsetPrimitive::resref:
            different = pack(input.expected.resources, input.desired.resources, changes.expected.resources, changes.desired.resources);
            break;
        }
        stage_slot(versions, row.target, propset_array_version_element, row.version, different, failure);
        if (different) { changes.fields.push_back(changed_row); }
    }
}

bool prepare_propset_array_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetGrantedField> grants, PropsetVersions& versions,
    const PropsetArrayAssignmentBatch& input, PreparedPropsetArrayAssignments& output, std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/arrays] prepare world={} generation={} fields={}", input.world, input.generation, input.fields.size());
    auto reason = AdmissionFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        const auto metadata = detail::PropsetAssignmentChanges::admit_arrays(runtime, bindings, grants, versions, input, reason);
        PreparedPropsetArrayAssignments staged;
        staged.counters_.prepare_arrays(bindings, versions, input, staged.changes_, reason);
        staged.counters_.finish_preparation(runtime, versions, reason);
        FieldEditFailure native_failure = FieldEditFailure::unavailable;
        if (!runtime.prepare_propset_arrays(bindings.local_, metadata.expected, metadata.desired, staged.native_, error, &native_failure)) {
            if (failure) { *failure = classify_field_edit_failure(native_failure); }
            return false;
        }
        output = std::move(staged);
        if (failure) { *failure = AdmissionFailure::none; }
        error.clear();
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = AdmissionFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_propset_array_assignments(smalls::Runtime& runtime, PropsetVersions& versions,
    PreparedPropsetArrayAssignments&& prepared, PropsetArrayAssignmentBatch& output) noexcept
{
    if (!prepared.ready() || !prepared.counters_.can_publish(runtime, versions)) { return false; }
    if (!runtime.publish_propset_arrays(std::move(prepared.native_))) { return false; }
    prepared.counters_.publish(versions);
    static_assert(std::is_nothrow_move_assignable_v<PropsetArrayAssignmentBatch>);
    output = std::move(prepared.changes_);
    return true;
}

namespace {
bool pack_array_assignments(const PropsetBindings& bindings, const PropsetArrayAssignmentBatch& input,
    bool reverse, PropsetArrayAssignmentBatch& output, std::string& error)
{
    ERRARE("[server/arrays] pack world={} generation={} fields={} reverse={}", input.world, input.generation, input.fields.size(), reverse);
    try {
        validate_array_values(bindings, input);
        for (const auto& row : input.fields) {
            require_with_context(row.version < INT64_MAX, "Array effect revision cannot advance");
            const auto changed = [&]<typename T>(const std::vector<T>& before, const std::vector<T>& after) {
                if constexpr (std::is_same_v<T, std::string>) {
                    return !std::ranges::equal(std::span{before}.subspan(row.before_offset, row.before_count),
                        std::span{after}.subspan(row.after_offset, row.after_count));
                }
                return !std::ranges::equal(std::as_bytes(std::span{before}.subspan(row.before_offset, row.before_count)),
                    std::as_bytes(std::span{after}.subspan(row.after_offset, row.after_count)));
            };
            bool different = false;
            switch (row.primitive) {
            case smalls::PropsetPrimitive::integer:
                different = changed(input.expected.integers, input.desired.integers);
                break;
            case smalls::PropsetPrimitive::real:
                different = changed(input.expected.reals, input.desired.reals);
                break;
            case smalls::PropsetPrimitive::boolean:
                different = changed(input.expected.booleans, input.desired.booleans);
                break;
            case smalls::PropsetPrimitive::resref:
                different = changed(input.expected.resources, input.desired.resources);
                break;
            }
            require_with_context(different, "Array effects must contain only changed fields");
        }
        auto staged = input;
        if (reverse) {
            std::swap(staged.expected, staged.desired);
            for (auto& row : staged.fields) {
                std::swap(row.before_offset, row.after_offset);
                std::swap(row.before_count, row.after_count);
                ++row.version;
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
} // namespace

bool forward_propset_array_assignments(const PropsetBindings& bindings, const PropsetArrayAssignmentBatch& input,
    PropsetArrayAssignmentBatch& output, std::string& error)
{
    return pack_array_assignments(bindings, input, false, output, error);
}

bool reverse_propset_array_assignments(const PropsetBindings& bindings, const PropsetArrayAssignmentBatch& input,
    PropsetArrayAssignmentBatch& output, std::string& error)
{
    return pack_array_assignments(bindings, input, true, output, error);
}

bool capture_propset_record_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetGrantedField> grants, const PropsetVersions& versions,
    std::span<const PropsetGrantedField> requests, PropsetRecordAssignmentBatch& output, std::string& error)
{
    ERRARE("[server/records] capture world={} generation={} fields={}", versions.world(), versions.generation(), requests.size());
    try {
        current(runtime, bindings, versions);
        require_with_context(grants.size() <= propset_grants_limit && std::ranges::is_sorted(grants)
                && std::ranges::adjacent_find(grants) == grants.end(),
            "Record read grants must be bounded, sorted and unique");
        for (const auto& grant : grants) {
            require_with_context(declared_field(bindings, grant).shape == smalls::PropsetFieldShape::record_array
                    && bindings.assignment_allowed(grant.schema, grant.field),
                "Invalid record capture grant");
        }
        require_with_context(requests.size() <= smalls::record_snapshot_batch_limit, "Record capture exceeds 16 fields");
        std::vector<smalls::PropsetFieldRequest> fields;
        std::array<smalls::PropsetRecordTarget, smalls::record_snapshot_batch_limit> targets{};
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& request = requests[i];
            require_with_context(std::ranges::binary_search(grants, request), "Record capture field is not granted");
            require_with_context(std::ranges::find(requests.first(i), request) == requests.first(i).end(), "Repeated record capture target");
            const auto& field = declared_field(bindings, request);
            const auto& schema = bindings.manifest().schemas[request.schema - 1];
            smalls::PropsetFieldRequest field_request;
            if (!smalls::resolve_native_propset_field(schema.name, field.name, field_request)) {
                const auto type = runtime.type_id(schema.name, false);
                const auto* definition = runtime.get_struct_def(type);
                require_with_context(definition != nullptr, "Record capture schema is unavailable");
                field_request = {type, definition->field_index(field.name)};
            }
            auto found = std::ranges::find_if(fields, [&](const auto& row) {
                return row.native_storage == field_request.native_storage
                    && row.schema == field_request.schema && row.field == field_request.field;
            });
            if (found == fields.end()) {
                fields.push_back(field_request);
                found = fields.end() - 1;
            }
            targets[i] = {request.owner, uint32_t(found - fields.begin())};
        }
        smalls::PropsetRecordBindings records;
        const bool described = runtime.describe_propset_records(fields, records, error);
        require_with_context(described, error);
        std::array<smalls::RecordPage, smalls::record_snapshot_batch_limit> pages;
        const bool captured = runtime.capture_propset_record_arrays(records, std::span{targets}.first(requests.size()),
            std::span{pages}.first(requests.size()), error);
        require_with_context(captured, error);
        // The result owns both sides, so bound them before duplicating values.
        size_t bytes = 0;
        const auto add = [&](size_t count) {
            require_with_context(count <= smalls::propset_snapshot_bytes_limit / 2 - bytes, "Record capture before/after exceeds 1 MiB");
            bytes += count;
        };
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& page = pages[i];
            require_with_context(page.first == 0 && page.count == page.total
                    && page.total <= declared_field(bindings, requests[i]).total_limit,
                "Record capture is incomplete or exceeds declared total limit");
            add(sizeof(smalls::RecordPage) + page.schema.capacity() + page.columns.capacity() * sizeof(smalls::RecordColumn));
            for (const auto& column : page.columns) {
                add(column.name.capacity() + column.declared_type.capacity() + column.element_type.capacity() + 3);
            }
            add(page.integers.capacity() * sizeof(int32_t) + page.reals.capacity() * sizeof(float)
                + page.booleans.capacity() + page.strings.capacity() * sizeof(std::string));
            for (const auto& text : page.strings) {
                add(text.capacity() + 1);
            }
        }
        PropsetRecordAssignmentBatch staged{versions.world(), versions.generation(), {}};
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto revision = version(versions.rows(), requests[i], propset_array_version_element);
            staged.fields.push_back({requests[i], pages[i], std::move(pages[i]), revision});
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

detail::PropsetAssignmentChanges::RecordMetadata detail::PropsetAssignmentChanges::admit_records(
    smalls::Runtime& runtime, const PropsetBindings& bindings, std::span<const PropsetGrantedField> grants,
    const PropsetVersions& versions, const PropsetRecordAssignmentBatch& input, std::string& error, AdmissionFailure& failure)
{
    current(runtime, bindings, versions);
    failure = AdmissionFailure::rejected;
    require_with_context(input.world == versions.world() && input.generation == versions.generation(), "Stale record assignment epoch");
    require_with_context(input.fields.size() <= smalls::record_snapshot_batch_limit, "Record assignments exceed 16 fields");
    require_with_context(grants.size() <= propset_grants_limit && std::ranges::is_sorted(grants)
            && std::ranges::adjacent_find(grants) == grants.end(),
        "Record grants must be bounded, sorted and unique");
    for (const auto& grant : grants) {
        require_with_context(declared_field(bindings, grant).shape == smalls::PropsetFieldShape::record_array
                && bindings.assignment_allowed(grant.schema, grant.field),
            "Invalid record assignment grant");
    }
    std::array<smalls::PropsetFieldRequest, smalls::record_snapshot_batch_limit> requests;
    size_t cells = 0, bytes = 0;
    for (size_t i = 0; i < input.fields.size(); ++i) {
        const auto& row = input.fields[i];
        ERRARE("[server/records] row={} owner={} schema={} field={}", i, row.target.owner.to_ull(), row.target.schema, row.target.field);
        require_with_context(std::ranges::binary_search(grants, row.target), "Record field is not granted");
        const auto& field = declared_field(bindings, row.target);
        require_with_context(row.version && row.version <= INT64_MAX, "Invalid record revision");
        require_with_context(row.expected.total <= field.total_limit && row.desired.total <= field.total_limit,
            "Record assignment exceeds declared total limit");
        require_with_context(std::ranges::none_of(std::span{input.fields}.first(i), [&](const auto& prior) { return prior.target == row.target; }),
            "Repeated record assignment field");
        // Bound owned copies before constructing native staging rows. Native
        // preparation subsequently validates complete layouts and values.
        const auto add_bytes = [&](size_t count) {
            require_with_context(count <= smalls::propset_snapshot_bytes_limit - bytes, "Record assignments exceed 1 MiB");
            bytes += count;
        };
        for (const auto* page : {&row.expected, &row.desired}) {
            require_with_context(page->columns.size() <= smalls::record_snapshot_fields_limit, "Record columns exceed 64");
            add_bytes(page->schema.size());
            add_bytes(page->columns.size() * sizeof(smalls::RecordColumn));
            for (const auto& column : page->columns) {
                add_bytes(column.name.size());
                add_bytes(column.declared_type.size());
                add_bytes(column.element_type.size());
            }
            for (const auto count : {page->integers.size(), page->reals.size(), page->booleans.size(), page->strings.size(), page->objects.size()}) {
                require_with_context(count <= propset_assignment_elements_limit - cells, "Record assignments exceed 16384 combined cells");
                cells += count;
            }
            add_bytes(page->integers.size() * sizeof(int32_t));
            add_bytes(page->reals.size() * sizeof(float));
            add_bytes(page->booleans.size());
            add_bytes(page->strings.size() * sizeof(std::string));
            add_bytes(page->objects.size() * sizeof(ObjectHandle));
            for (const auto& text : page->strings) {
                add_bytes(text.size());
            }
        }
        const auto& schema = bindings.manifest().schemas[row.target.schema - 1];
        smalls::PropsetFieldRequest field_request;
        if (!smalls::resolve_native_propset_field(schema.name, field.name, field_request)) {
            const auto type = runtime.type_id(schema.name, false);
            const auto* definition = runtime.get_struct_def(type);
            require_with_context(definition != nullptr, "Record assignment schema is unavailable");
            field_request = {type, definition->field_index(field.name)};
        }
        requests[i] = field_request;
    }
    // Multiple owners may select the same field: native bindings are unique
    // schema/field rows, while assignments remain per owner.
    std::vector<smalls::PropsetFieldRequest> unique;
    RecordMetadata metadata;
    auto& native = metadata.rows;
    for (size_t i = 0; i < input.fields.size(); ++i) {
        auto found = std::ranges::find_if(unique, [&](const auto& prior) {
            return prior.native_storage == requests[i].native_storage
                && prior.schema == requests[i].schema && prior.field == requests[i].field;
        });
        if (found == unique.end()) {
            unique.push_back(requests[i]);
            found = unique.end() - 1;
        }
        const auto& row = input.fields[i];
        native.push_back({row.target.owner, uint32_t(found - unique.begin()), row.expected, row.desired});
    }
    auto& records = metadata.bindings;
    const bool described = runtime.describe_propset_records(unique, records, error);
    require_with_context(described, error);
    return metadata;
}

void detail::PropsetAssignmentChanges::prepare_records(const PropsetVersions& versions,
    const PropsetRecordAssignmentBatch& input, PropsetRecordAssignmentBatch& changes, AdmissionFailure& failure)
{
    changes.world = input.world;
    changes.generation = input.generation;
    for (const auto& row : input.fields) {
        // Float comparison must retain signed zero, as native packing does.
        const bool different = row.expected != row.desired
            || !std::ranges::equal(std::as_bytes(std::span{row.expected.reals}), std::as_bytes(std::span{row.desired.reals}));
        stage_slot(versions, row.target, propset_array_version_element, row.version, different, failure);
        if (different) { changes.fields.push_back(row); }
    }
}

bool prepare_propset_record_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetGrantedField> grants, PropsetVersions& versions,
    const PropsetRecordAssignmentBatch& input, PreparedPropsetRecordAssignments& output,
    std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/records] prepare world={} generation={} fields={}", input.world, input.generation, input.fields.size());
    auto reason = AdmissionFailure::unavailable;
    try {
        const auto metadata = detail::PropsetAssignmentChanges::admit_records(runtime, bindings, grants, versions, input, error, reason);
        PreparedPropsetRecordAssignments staged;
        FieldEditFailure native_failure = FieldEditFailure::unavailable;
        if (!runtime.prepare_propset_record_arrays(metadata.bindings, metadata.rows, staged.native_, error, &native_failure)) {
            if (failure) { *failure = classify_field_edit_failure(native_failure); }
            return false;
        }
        staged.counters_.prepare_records(versions, input, staged.changes_, reason);
        staged.counters_.finish_preparation(runtime, versions, reason);
        output = std::move(staged);
        if (failure) { *failure = AdmissionFailure::none; }
        error.clear();
        return true;
    } catch (const std::bad_alloc& ex) {
        reason = AdmissionFailure::capacity;
        error = error_with_context(ex.what());
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
    }
    if (failure) { *failure = reason; }
    return false;
}

bool publish_propset_record_assignments(smalls::Runtime& runtime, PropsetVersions& versions,
    PreparedPropsetRecordAssignments&& prepared, PropsetRecordAssignmentBatch& output) noexcept
{
    if (!prepared.ready() || !prepared.counters_.can_publish(runtime, versions)) { return false; }
    if (!runtime.publish_propset_arrays(std::move(prepared.native_))) { return false; }
    prepared.counters_.publish(versions);
    static_assert(std::is_nothrow_move_assignable_v<PropsetRecordAssignmentBatch>);
    output = std::move(prepared.changes_);
    return true;
}

bool apply_propset_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetRequestedField> grants, PropsetVersions& versions,
    const PropsetAssignmentBatch& input, PropsetAssignmentEffects& output, std::string& error)
{
    PreparedPropsetAssignments prepared;
    if (!prepare_propset_assignments(runtime, bindings, grants, versions, input, prepared, error)) { return false; }
    if (!publish_propset_assignments(runtime, versions, std::move(prepared), output)) {
        error = error_with_context("Prepared propset assignment receivers changed before publication");
        return false;
    }
    error.clear();
    return true;
}

namespace {
bool pack_propset_assignments(const PropsetBindings& bindings, const PropsetAssignmentEffects& input,
    bool reverse, PropsetAssignmentBatch& output, std::string& error)
{
    ERRARE("[server/assignments] pack world={} generation={} effects={} reverse={}", input.world, input.generation, input.fields.size(), reverse);
    try {
        require_with_context(input.world && input.generation && bindings.runtime_generation()
                && input.world == bindings.manifest().world && input.generation == bindings.manifest().generation,
            "Stale or missing assignment effect declarations");
        require_with_context(input.before.resources.empty() && input.after.resources.empty(), "Element effects do not accept resource columns");
        require_with_context(input.fields.size() <= propset_assignment_elements_limit, "Assignment effects exceed 16384 slots");
        size_t bytes = 0;
        const auto charge = [&](size_t count, size_t width) {
            require_with_context(count <= (smalls::propset_snapshot_bytes_limit - bytes) / width,
                "Assignment effects exceed 1 MiB owned storage");
            bytes += count * width;
        };
        charge(input.fields.capacity(), sizeof(PropsetAssignmentEffect));
        for (const auto* side : {&input.before, &input.after}) {
            charge(side->integers.capacity(), sizeof(int32_t));
            charge(side->reals.capacity(), sizeof(float));
            charge(side->booleans.capacity(), sizeof(uint8_t));
        }
        const std::array before_sizes{input.before.integers.size(), input.before.reals.size(), input.before.booleans.size()};
        const std::array after_sizes{input.after.integers.size(), input.after.reals.size(), input.after.booleans.size()};
        require_with_context(before_sizes == after_sizes, "Assignment effect columns differ in size");
        std::array<size_t, 3> used{};
        std::vector<uint32_t> order;
        order.reserve(input.fields.size());
        for (size_t i = 0; i < input.fields.size(); ++i) {
            const auto& row = input.fields[i];
            ERRARE("[server/assignments] effect={} owner={} schema={} field={} element={}",
                i, row.target.owner.to_ull(), row.target.schema, row.target.field, row.element);
            const auto& description = assignable_field(bindings, row.target);
            require_with_context(row.primitive == description.primitive && row.element < description.extent,
                "Assignment effect primitive or element differs from its declaration");
            require_with_context(row.before_version && row.before_version < INT64_MAX
                    && row.after_version == row.before_version + 1,
                "Assignment effect versions are not a changed transition");
            const auto column = static_cast<size_t>(row.primitive);
            require_with_context(column < used.size() && row.offset == used[column] && used[column] < before_sizes[column],
                "Assignment effect columns must be packed in row order");
            ++used[column];
            bool different = false;
            switch (row.primitive) {
            case smalls::PropsetPrimitive::integer:
                different = input.before.integers[row.offset] != input.after.integers[row.offset];
                break;
            case smalls::PropsetPrimitive::real: {
                const auto before = input.before.reals[row.offset], after = input.after.reals[row.offset];
                require_with_context(std::isfinite(before) && std::isfinite(after), "Assignment effect floats must be finite");
                different = std::bit_cast<uint32_t>(before) != std::bit_cast<uint32_t>(after);
                break;
            }
            case smalls::PropsetPrimitive::boolean: {
                const auto before = input.before.booleans[row.offset], after = input.after.booleans[row.offset];
                require_with_context(before <= 1 && after <= 1, "Assignment effect booleans must be 0 or 1");
                different = before != after;
                break;
            }
            case smalls::PropsetPrimitive::resref:
                break;
            }
            require_with_context(different, "Assignment effects must contain changed slots only");
            order.push_back(static_cast<uint32_t>(i));
        }
        require_with_context(used == before_sizes, "Assignment effects have unused values");
        std::ranges::sort(order, {}, [&](uint32_t index) {
            const auto& row = input.fields[index];
            return std::tie(row.target, row.element);
        });
        PropsetAssignmentBatch staged;
        staged.world = input.world;
        staged.generation = input.generation;
        staged.fields.reserve(std::min(input.fields.size(), size_t{smalls::propset_snapshot_fields_limit}));
        staged.elements.reserve(order.size());
        staged.versions.reserve(order.size());
        staged.expected.integers.reserve(before_sizes[0]);
        staged.desired.integers.reserve(before_sizes[0]);
        staged.expected.reals.reserve(before_sizes[1]);
        staged.desired.reals.reserve(before_sizes[1]);
        staged.expected.booleans.reserve(before_sizes[2]);
        staged.desired.booleans.reserve(before_sizes[2]);
        std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
        size_t owner_count = 0;
        for (const auto index : order) {
            const auto& row = input.fields[index];
            ERRARE("[server/assignments] effect selected owner={} schema={} field={} element={}",
                row.target.owner.to_ull(), row.target.schema, row.target.field, row.element);
            uint32_t offset = 0;
            switch (row.primitive) {
            case smalls::PropsetPrimitive::integer:
                offset = static_cast<uint32_t>(staged.expected.integers.size());
                staged.expected.integers.push_back(reverse ? input.after.integers[row.offset] : input.before.integers[row.offset]);
                staged.desired.integers.push_back(reverse ? input.before.integers[row.offset] : input.after.integers[row.offset]);
                break;
            case smalls::PropsetPrimitive::real:
                offset = static_cast<uint32_t>(staged.expected.reals.size());
                staged.expected.reals.push_back(reverse ? input.after.reals[row.offset] : input.before.reals[row.offset]);
                staged.desired.reals.push_back(reverse ? input.before.reals[row.offset] : input.after.reals[row.offset]);
                break;
            case smalls::PropsetPrimitive::boolean:
                offset = static_cast<uint32_t>(staged.expected.booleans.size());
                staged.expected.booleans.push_back(reverse ? input.after.booleans[row.offset] : input.before.booleans[row.offset]);
                staged.desired.booleans.push_back(reverse ? input.before.booleans[row.offset] : input.after.booleans[row.offset]);
                break;
            case smalls::PropsetPrimitive::resref:
                break;
            }
            if (staged.fields.empty() || staged.fields.back().target != row.target) {
                require_with_context(staged.fields.size() < smalls::propset_snapshot_fields_limit, "Assignment effects exceed 128 field groups");
                if (std::ranges::find(std::span{owners}.first(owner_count), row.target.owner) == std::span{owners}.first(owner_count).end()) {
                    require_with_context(owner_count < owners.size(), "Assignment effects exceed 16 owners");
                    owners[owner_count++] = row.target.owner;
                }
                staged.fields.push_back({row.target, row.primitive, true, field(bindings, row.target).extent, 0, offset, 0});
            } else {
                require_with_context(staged.elements.back() < row.element, "Assignment effects repeat a selected slot");
            }
            ++staged.fields.back().count;
            staged.elements.push_back(row.element);
            staged.versions.push_back(reverse ? row.after_version : row.before_version);
        }
        validate_values(staged);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace

bool reverse_propset_assignments(const PropsetBindings& bindings, const PropsetAssignmentEffects& input,
    PropsetAssignmentBatch& output, std::string& error)
{
    return pack_propset_assignments(bindings, input, true, output, error);
}

bool forward_propset_assignments(const PropsetBindings& bindings, const PropsetAssignmentEffects& input,
    PropsetAssignmentBatch& output, std::string& error)
{
    return pack_propset_assignments(bindings, input, false, output, error);
}

} // namespace nw::server
