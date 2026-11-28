#include "object_assignments.hpp"

#include "../objects/ObjectManager.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <type_traits>
#include <utility>

namespace nw::server {
namespace {

void current(smalls::Runtime& runtime, const TextBindings& bindings, const ObjectFieldVersions* versions = nullptr)
{
    std::string error;
    const bool valid = current_text_bindings(runtime, bindings, error);
    require_with_context(valid, error);
    if (versions) {
        require_with_context(versions->world() == bindings.world() && versions->generation() == bindings.generation()
                && versions->runtime_generation() == bindings.runtime_generation(),
            "Stale or missing text version table");
    }
}

void current(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, const ObjectFieldVersions& versions)
{
    current(runtime, texts, &versions);
    require_with_context(kernel::services().get<kernel::Strings>() == &strings,
        "Object assignments require the active Strings service");
    require_with_context(texts.world() == propsets.manifest().world
            && texts.generation() == propsets.manifest().generation
            && texts.runtime_generation() == propsets.runtime_generation(),
        "Primitive and text assignment bindings have different epochs");
}

bool live(ObjectHandle owner)
{
    const auto* object = kernel::objects().get_object_base(owner);
    return object && object->handle() == owner;
}

void validate_selection(const TextBindings& bindings, const TextFieldSelection& selection)
{
    require_with_context(valid_text_field_target(bindings, {selection.owner, selection.field}), "Invalid text assignment field or owner");
    const auto storage = bindings.fields()[selection.field - 1].storage;
    const bool plain = storage == ObjectTextStorage::object_tag || storage == ObjectTextStorage::object_comment;
    require_with_context(plain == (selection.translation == plain_text_selector), "Text selector kind differs from declared storage");
    if (plain || selection.translation == UINT32_MAX) { return; }
    const auto [language, feminine] = Language::to_base_id(selection.translation);
    require_with_context(!Language::to_string(language).empty() && (!feminine || Language::has_feminine(language))
            && Language::to_runtime_id(language, feminine) == selection.translation,
        "Invalid authored text translation selector");
}

void admit_texts(const TextBindings& bindings, std::span<const TextFieldSelection> grants,
    std::span<const TextFieldSelection> requests, AdmissionFailure* failure = nullptr)
{
    require_with_context(grants.size() <= propset_grants_limit, "Text assignment grants exceed 4096 selectors");
    require_with_context(requests.size() <= object_locstring_batch_limit, "Text assignments exceed 128 selectors");
    for (size_t i = 0; i < grants.size(); ++i) {
        const auto& grant = grants[i];
        ERRARE("[server/object-assignments] grant={} owner={} field={} translation={}", i, grant.owner.to_ull(), grant.field, grant.translation);
        validate_selection(bindings, grant);
        require_with_context(!i || grants[i - 1] < grant, "Text assignment grants must be sorted and unique");
    }
    if (failure) { *failure = AdmissionFailure::rejected; }
    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& request = requests[i];
        ERRARE("[server/object-assignments] selection={} owner={} field={} translation={}", i, request.owner.to_ull(), request.field, request.translation);
        validate_selection(bindings, request);
        require_with_context(std::ranges::binary_search(grants, request), "Text assignment selector is not granted");
        require_with_context(std::ranges::find(requests.first(i), request) == requests.first(i).end(), "Repeated text assignment selector");
    }
    if (failure) { *failure = AdmissionFailure::unavailable; }
}

bool valid_placement_target(const InventoryPlacementTarget& target) noexcept
{
    return target.owner.id != object_invalid && target.owner.version != ObjectHandle::max_version
        && (target.owner.type == ObjectType::creature || target.owner.type == ObjectType::item || target.owner.type == ObjectType::placeable)
        && target.item.id != object_invalid && target.item.version != ObjectHandle::max_version
        && target.item.type == ObjectType::item && target.owner != target.item;
}

bool valid_spatial_target(const ObjectSpatialTarget& target) noexcept
{
    return target.owner.id != object_invalid && target.owner.version != ObjectHandle::max_version
        && target.owner.type > ObjectType::invalid && target.owner.type <= ObjectType::player
        && static_cast<uint8_t>(target.field) <= static_cast<uint8_t>(ObjectSpatialField::scale);
}

bool same_spatial_value(glm::vec3 left, glm::vec3 right) noexcept
{
    for (int component = 0; component < 3; ++component) {
        if (std::bit_cast<uint32_t>(left[component]) != std::bit_cast<uint32_t>(right[component])) { return false; }
    }
    return true;
}

void admit_spatial_targets(std::span<const ObjectSpatialTarget> grants, std::span<const ObjectSpatialTarget> requests)
{
    require_with_context(grants.size() <= propset_grants_limit, "Spatial grants exceed 4096 slots");
    require_with_context(requests.size() <= object_spatial_slots_limit, "Spatial capture exceeds 48 slots");
    for (size_t i = 0; i < grants.size(); ++i) {
        require_with_context(valid_spatial_target(grants[i]), "Invalid spatial grant target");
        require_with_context(!i || grants[i - 1] < grants[i], "Spatial grants must be sorted and unique");
    }
    for (size_t i = 0; i < requests.size(); ++i) {
        const auto target = requests[i];
        ERRARE("[server/object-assignments] spatial row={} owner={} field={}", i, target.owner.to_ull(), int(target.field));
        require_with_context(valid_spatial_target(target), "Invalid spatial capture target");
        require_with_context(std::ranges::binary_search(grants, target), "Spatial selector is not granted");
        require_with_context(std::ranges::find(requests.first(i), target) == requests.first(i).end(), "Repeated spatial selector");
    }
}

bool same_spawn_values(std::span<const ObjectSpawnPoint> a, std::span<const ObjectSpawnPoint> b)
{
    if (a.size() != b.size()) { return false; }
    for (size_t i = 0; i < a.size(); ++i) {
        if (!same_spatial_value(a[i].position, b[i].position)
            || std::bit_cast<uint32_t>(a[i].orientation) != std::bit_cast<uint32_t>(b[i].orientation)) { return false; }
    }
    return true;
}
void admit_spawns(std::span<const ObjectHandle> grants, std::span<const ObjectHandle> requests)
{
    require_with_context(grants.size() <= propset_grants_limit && requests.size() <= object_spawn_owners_limit, "Spawn grant/request capacity exceeded");
    for (size_t i = 0; i < grants.size(); ++i) {
        require_with_context(valid_spatial_target({grants[i], ObjectSpatialField::position}), "Invalid spawn grant owner");
        require_with_context(!i || grants[i - 1] < grants[i], "Spawn grants must be sorted and unique");
    }
    for (size_t i = 0; i < requests.size(); ++i) {
        ERRARE("[server/object-assignments] spawn row={} owner={}", i, requests[i].to_ull());
        require_with_context(std::ranges::binary_search(grants, requests[i]), "Spawn owner is not granted");
        require_with_context(std::ranges::find(requests.first(i), requests[i]) == requests.first(i).end(), "Repeated spawn owner");
    }
}

ScalarVariableTarget variable_target(const VariableAssignment& row)
{
    return {row.owner, row.values.expected.name, row.values.expected.type};
}
void admit_variables(std::span<const ScalarVariableTarget> grants, std::span<const ScalarVariableTarget> requests)
{
    require_with_context(grants.size() <= propset_grants_limit && requests.size() <= scalar_variable_page_limit, "Variable grant/request capacity exceeded");
    for (size_t i = 0; i < grants.size(); ++i) {
        const auto& row = grants[i];
        require_with_context(valid_scalar_variable_selection({row.owner}) && row.type >= ScalarVariableType::integer
                && row.type <= ScalarVariableType::string && row.name.size() <= scalar_variable_text_limit
                && row.name.find('\0') == row.name.npos && string::valid_utf8(row.name),
            "Invalid variable grant");
        require_with_context(!i || grants[i - 1] < row, "Variable grants must be sorted and unique");
    }
    for (size_t i = 0; i < requests.size(); ++i) {
        ERRARE("[server/variables] owner {} slot '{}'", requests[i].owner.to_ull(), std::string_view(requests[i].name));
        require_with_context(std::ranges::binary_search(grants, requests[i]), "Variable slot is not granted");
        require_with_context(std::ranges::find(requests.first(i), requests[i]) == requests.first(i).end(), "Repeated variable request");
    }
}

template <typename Row>
void admit_owners(std::span<const Row> primitives, std::span<const TextFieldSelection> texts,
    std::span<const ObjectSpatialTarget> spatial = {}, std::span<const ObjectHandle> spawns = {}, std::span<const ScalarVariableTarget> variables = {}, std::span<const PropsetBaselineField> dependencies = {})
{
    std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
    size_t count = 0;
    const auto add = [&](ObjectHandle owner) {
        const auto admitted = std::span{owners}.first(count);
        if (std::ranges::find(admitted, owner) != admitted.end()) { return; }
        require_with_context(count < owners.size(), "Object assignments exceed 16 combined owners");
        owners[count++] = owner;
    };
    for (const auto& row : primitives) {
        add(row.owner);
    }
    for (const auto& row : dependencies) {
        add(row.target.owner);
    }
    for (const auto& row : texts) {
        add(row.owner);
    }
    for (const auto& row : spatial) {
        add(row.owner);
    }
    for (const auto owner : spawns) {
        add(owner);
    }
    for (const auto& row : variables) {
        add(row.owner);
    }
}

void charge(size_t& bytes, size_t amount)
{
    require_with_context(amount <= object_locstring_bytes_limit - bytes, "Text assignment values exceed 1 MiB per side");
    bytes += amount;
}

void validate_variable_values(const ScalarVariableAssignment& row)
{
    require_with_context(row.expected.name == row.desired.name && row.expected.type == row.desired.type,
        "Variable assignment changes its slot identity");
    for (const auto* value : {&row.expected, &row.desired}) {
        require_with_context(value->type >= ScalarVariableType::integer && value->type <= ScalarVariableType::string,
            "Invalid variable assignment type");
        require_with_context(value->name.size() <= scalar_variable_text_limit && value->string.size() <= scalar_variable_text_limit
                && value->name.find('\0') == value->name.npos && value->string.find('\0') == value->string.npos
                && string::valid_utf8(value->name) && string::valid_utf8(value->string),
            "Invalid variable assignment text");
        require_with_context(std::isfinite(value->floating)
                && (value->type == ScalarVariableType::integer || value->integer == 0)
                && (value->type == ScalarVariableType::floating || value->floating == 0)
                && (value->type == ScalarVariableType::string || value->string.empty()),
            "Invalid inactive variable value");
    }
    const auto empty = [](const auto& value) { return value.integer == 0 && value.floating == 0 && value.string.empty(); };
    require_with_context((row.expected_present || empty(row.expected)) && (row.desired_present || empty(row.desired)),
        "Absent variable carries a value");
    require_with_context(row.expected_present != row.desired_present || row.expected != row.desired,
        "Variable assignment has no effect");
}

void validate_text_payload(const ObjectAssignmentBatch& input)
{
    require_with_context(input.localized.size() <= object_locstring_batch_limit
            && input.strrefs.size() <= object_locstring_batch_limit - input.localized.size(),
        "Text assignments exceed 128 selectors");
    require_with_context(input.strings.size() <= object_locstring_batch_limit - input.localized.size() - input.strrefs.size(),
        "Combined text assignments exceed 128 selectors");
    size_t before = input.localized.size() * sizeof(LocalizedTextAssignment) + input.strrefs.size() * sizeof(StrrefAssignment)
        + input.strings.size() * sizeof(StringAssignment);
    size_t after = before;
    for (size_t i = 0; i < input.localized.size(); ++i) {
        const auto& row = input.localized[i];
        ERRARE("[server/object-assignments] localized={} owner={} field={} translation={}", i, row.target.owner.to_ull(), row.target.field, row.target.translation);
        require_with_context(row.target.translation < plain_text_selector, "Localized assignment cannot select an intrinsic string or StrRef");
        require_with_context(row.version && row.version <= INT64_MAX, "Invalid localized assignment version");
        require_with_context((row.expected_present || row.expected.empty()) && (row.desired_present || row.desired.empty()),
            "Absent localized assignment must contain empty bytes");
        const std::array values{std::string_view{row.expected}, std::string_view{row.desired}};
        for (const auto value : values) {
            require_with_context(value.size() <= object_locstring_text_limit && value.find('\0') == std::string_view::npos
                    && string::valid_utf8(value),
                "Text assignment requires UTF-8 without NUL and at most 16 KiB");
        }
        charge(before, row.expected.capacity());
        charge(before, 1);
        charge(after, row.desired.capacity());
        charge(after, 1);
    }
    for (const auto& row : input.strrefs) {
        require_with_context(row.version && row.version <= INT64_MAX, "Invalid StrRef assignment version");
    }
    for (const auto& row : input.strings) {
        require_with_context(row.version && row.version <= INT64_MAX, "Invalid intrinsic string version");
        for (const auto value : {std::string_view{row.expected}, std::string_view{row.desired}}) {
            require_with_context(value.size() <= object_locstring_text_limit && value.find('\0') == value.npos
                    && string::valid_utf8(value),
                "Intrinsic string requires UTF-8 without NUL and at most 16 KiB");
        }
        charge(before, row.expected.capacity() + 1);
        charge(after, row.desired.capacity() + 1);
    }
}

void validate_effect_bytes(const ObjectAssignmentEffects& effects)
{
    size_t before = 0;
    charge(before, effects.localized.capacity() * sizeof(LocalizedTextAssignmentEffect));
    charge(before, effects.strrefs.capacity() * sizeof(StrrefAssignmentEffect));
    charge(before, effects.strings.capacity() * sizeof(StringAssignmentEffect));
    charge(before, effects.placements.capacity() * sizeof(PlacementAssignmentEffect));
    charge(before, effects.tiles.fields.capacity() * sizeof(TileAssignmentEffect));
    charge(before, effects.tiles.grids.capacity() * sizeof(TileGridIdentity));
    charge(before, effects.variables.capacity() * sizeof(VariableAssignmentEffect));
    size_t after = before;
    charge(before, effects.arrays.fields.capacity() * sizeof(PropsetArrayAssignmentField));
    charge(after, effects.arrays.fields.capacity() * sizeof(PropsetArrayAssignmentField));
    charge(before, effects.arrays.expected.integers.capacity() * sizeof(int32_t));
    charge(before, effects.arrays.expected.reals.capacity() * sizeof(float));
    charge(before, effects.arrays.expected.booleans.capacity());
    charge(after, effects.arrays.desired.integers.capacity() * sizeof(int32_t));
    charge(after, effects.arrays.desired.reals.capacity() * sizeof(float));
    charge(after, effects.arrays.desired.booleans.capacity());
    for (const auto& row : effects.variables) {
        charge(before, row.values.expected.name.capacity() + row.values.expected.string.capacity() + 2);
        charge(after, row.values.desired.name.capacity() + row.values.desired.string.capacity() + 2);
    }
    for (const auto& row : effects.localized) {
        charge(before, row.expected.capacity());
        charge(before, 1);
        charge(after, row.desired.capacity());
        charge(after, 1);
    }
    for (const auto& row : effects.strings) {
        charge(before, row.expected.capacity() + 1);
        charge(after, row.desired.capacity() + 1);
    }
}

auto find_slot(std::span<const TextSlotVersion> rows, const TextFieldSelection& target)
{
    return std::ranges::lower_bound(rows, target, {}, &TextSlotVersion::target);
}

uint64_t version(const ObjectFieldVersions& versions, const TextFieldSelection& target)
{
    const auto found = find_slot(versions.rows(), target);
    return found != versions.rows().end() && found->target == target ? found->version : 1;
}

std::array<ObjectLocStringTarget, object_locstring_batch_limit> resolve(
    smalls::Runtime& runtime, const TextBindings& bindings, std::span<const TextFieldSelection> selections, AdmissionFailure* failure = nullptr)
{
    std::array<TextFieldTarget, object_locstring_batch_limit> targets{};
    std::array<ObjectLocStringTarget, object_locstring_batch_limit> result{};
    for (size_t i = 0; i < selections.size(); ++i) {
        targets[i] = {selections[i].owner, selections[i].field};
    }
    std::string error;
    const bool resolved = resolve_text_targets(runtime, bindings, std::span{targets}.first(selections.size()),
        std::span{result}.first(selections.size()), error, failure);
    require_with_context(resolved, error);
    return result;
}

// Cold seed ingestion resolves bounded metadata groups, then proves each distinct
// target independently. A ledger accumulated across edits must not acquire a new
// aggregate content cap during seeding. This pays one native capture per target.
void validate_seed_rows(smalls::Runtime& runtime, const TextBindings& bindings, std::span<const TextSlotVersion> rows)
{
    size_t cursor = 0;
    while (cursor < rows.size()) {
        std::array<TextFieldTarget, object_locstring_batch_limit> targets{};
        std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
        size_t count = 0, owner_count = 0;
        while (cursor < rows.size() && count < targets.size()) {
            const TextFieldTarget target{rows[cursor].target.owner, rows[cursor].target.field};
            const auto current_owners = std::span{owners}.first(owner_count);
            if (std::ranges::find(current_owners, target.owner) == current_owners.end()) {
                if (owner_count == owners.size()) { break; }
                owners[owner_count++] = target.owner;
            }
            targets[count++] = target;
            do {
                ++cursor;
            } while (cursor < rows.size() && rows[cursor].target.owner == target.owner && rows[cursor].target.field == target.field);
        }
        auto selected = std::span{targets}.first(count);
        const auto split = std::partition(selected.begin(), selected.end(), [&](const auto& target) {
            const auto storage = bindings.fields()[target.field - 1].storage;
            return storage == ObjectTextStorage::object_tag || storage == ObjectTextStorage::object_comment;
        });
        const size_t plain_count = split - selected.begin();
        std::array<ObjectStringTarget, object_locstring_batch_limit> plain{};
        std::array<ObjectLocStringTarget, object_locstring_batch_limit> native{};
        std::string error;
        const bool plain_resolved = resolve_string_targets(runtime, bindings, selected.first(plain_count), std::span{plain}.first(plain_count), error);
        require_with_context(plain_resolved, error);
        for (size_t i = 0; i < plain_count; ++i) {
            ObjectStringAssignment captured;
            const bool valid = capture_object_strings(std::span{&plain[i], 1}, std::span{&captured, 1}, error);
            require_with_context(valid, error);
        }
        const bool resolved = resolve_text_targets(runtime, bindings, selected.subspan(plain_count), std::span{native}.first(count - plain_count), error);
        require_with_context(resolved, error);
        for (size_t i = 0; i < count - plain_count; ++i) {
            ObjectStrrefAssignment captured;
            const bool valid = capture_object_text_assignments(runtime, kernel::strings(), {}, std::span{&native[i], 1},
                {}, std::span{&captured, 1}, error);
            require_with_context(valid, error);
        }
    }
}

} // namespace

bool capture_inventory_assignment_rows(smalls::Runtime& runtime, const TextBindings& bindings,
    const ObjectFieldVersions& versions, std::span<const InventoryPlacementTarget> grants,
    std::span<const InventoryPlacementTarget> requests, std::span<PlacementAssignment> output, std::string& error)
{
    ERRARE("[server/inventory] capture {} placement rows", requests.size());
    error.clear();
    try {
        current(runtime, bindings, &versions);
        require_with_context(grants.size() <= propset_grants_limit && requests.size() <= inventory_placement_rows_limit
                && output.size() == requests.size(),
            "Invalid inventory placement grant/request capacity");
        for (size_t i = 0; i < grants.size(); ++i) {
            require_with_context(valid_placement_target(grants[i]) && (!i || grants[i - 1] < grants[i]), "Placement grants must be valid, sorted and unique");
        }
        for (const auto& target : requests) {
            ERRARE("[server/inventory] owner={} item={}", target.owner.to_ull(), target.item.to_ull());
            require_with_context(std::ranges::binary_search(grants, target), "Inventory placement target is not granted");
        }
        std::array<InventoryPlacementAssignment, inventory_placement_rows_limit> captured;
        const bool captured_ok = capture_inventory_placements(requests, std::span{captured}.first(requests.size()), error);
        require_with_context(captured_ok, error);
        std::array<PlacementAssignment, inventory_placement_rows_limit> staged;
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto found = std::ranges::lower_bound(versions.placement_rows(), requests[i], {}, &PlacementSlotVersion::target);
            const auto version = found != versions.placement_rows().end() && found->target == requests[i] ? found->version : 1;
            staged[i] = {requests[i], version, captured[i].expected, captured[i].desired};
        }
        std::ranges::copy(std::span{staged}.first(requests.size()), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool bind_object_field_versions(smalls::Runtime& runtime, const TextBindings& bindings,
    std::span<const TextSlotVersion> input, ObjectFieldVersions& output, std::string& error,
    std::span<const SpatialSlotVersion> spatial, std::span<const SpawnSlotVersion> spawns, std::span<const PlacementSlotVersion> placements,
    std::span<const TileSlotVersion> tiles)
{
    ERRARE("[server/object-assignments] bind text versions world={} generation={} rows={}", bindings.world(), bindings.generation(), input.size());
    try {
        current(runtime, bindings);
        require_with_context(!output.world_ || output.world_ != bindings.world() || output.generation_ < bindings.generation(),
            "Text version reset requires a new world or greater schema generation");
        require_with_context(input.size() <= object_field_versions_limit && spatial.size() <= object_field_versions_limit - input.size()
                && spawns.size() <= object_field_versions_limit - input.size() - spatial.size()
                && placements.size() <= object_field_versions_limit - input.size() - spatial.size() - spawns.size()
                && tiles.size() <= object_field_versions_limit - input.size() - spatial.size() - spawns.size() - placements.size(),
            "Native field version table exceeds 100000 selectors");
        std::vector<TextSlotVersion> staged(input.begin(), input.end());
        for (const auto& row : staged) {
            ERRARE("[server/object-assignments] seed owner={} field={} translation={} version={}", row.target.owner.to_ull(), row.target.field, row.target.translation, row.version);
            validate_selection(bindings, row.target);
            require_with_context(row.version >= 2 && row.version <= INT64_MAX, "Invalid text selector seed version");
        }
        std::ranges::sort(staged, {}, &TextSlotVersion::target);
        require_with_context(std::ranges::adjacent_find(staged, [](const auto& a, const auto& b) { return a.target == b.target; }) == staged.end(),
            "Repeated text selector seed");
        validate_seed_rows(runtime, bindings, staged);
        std::vector<SpatialSlotVersion> spatial_staged(spatial.begin(), spatial.end());
        std::ranges::sort(spatial_staged, {}, &SpatialSlotVersion::target);
        for (size_t i = 0; i < spatial_staged.size(); ++i) {
            const auto& row = spatial_staged[i];
            ERRARE("[server/object-assignments] spatial seed={} owner={} field={} version={}", i,
                row.target.owner.to_ull(), int(row.target.field), row.version);
            require_with_context(row.version >= 2 && row.version <= INT64_MAX, "Invalid spatial seed version");
            require_with_context(!i || spatial_staged[i - 1].target < row.target, "Repeated spatial seed");
        }
        // Cold seed validation in batches of <=16 targets also bounds owners.
        std::array<ObjectSpatialTarget, object_spatial_owners_limit> targets{};
        std::array<ObjectSpatialAssignment, object_spatial_owners_limit> values{};
        for (size_t start = 0; start < spatial_staged.size(); start += targets.size()) {
            const auto count = std::min(targets.size(), spatial_staged.size() - start);
            for (size_t i = 0; i < count; ++i) {
                targets[i] = spatial_staged[start + i].target;
            }
            const bool captured = capture_object_spatial_fields(std::span{targets}.first(count), std::span{values}.first(count), error);
            require_with_context(captured, error);
        }
        std::vector<SpawnSlotVersion> spawn_staged(spawns.begin(), spawns.end());
        std::ranges::sort(spawn_staged, {}, &SpawnSlotVersion::target);
        for (size_t i = 0; i < spawn_staged.size(); ++i) {
            const auto& row = spawn_staged[i];
            ERRARE("[server/object-assignments] spawn seed={} owner={} version={}", i, row.target.to_ull(), row.version);
            require_with_context(row.version >= 2 && row.version <= INT64_MAX, "Invalid spawn seed version");
            require_with_context(!i || spawn_staged[i - 1].target < row.target, "Repeated spawn seed");
        }
        std::array<ObjectHandle, object_spawn_owners_limit> spawn_owners{};
        std::array<ObjectSpawnAssignment, object_spawn_owners_limit> spawn_values{};
        for (size_t start = 0; start < spawn_staged.size(); start += spawn_owners.size()) {
            const auto count = std::min(spawn_owners.size(), spawn_staged.size() - start);
            for (size_t i = 0; i < count; ++i) {
                spawn_owners[i] = spawn_staged[start + i].target;
            }
            const bool captured = capture_object_spawn_points(std::span{spawn_owners}.first(count), std::span{spawn_values}.first(count), error);
            require_with_context(captured, error);
        }
        std::vector<PlacementSlotVersion> placement_staged(placements.begin(), placements.end());
        std::ranges::sort(placement_staged, {}, &PlacementSlotVersion::target);
        for (size_t i = 0; i < placement_staged.size(); ++i) {
            const auto& row = placement_staged[i];
            require_with_context(row.version >= 2 && row.version <= INT64_MAX, "Invalid placement seed version");
            require_with_context(!i || placement_staged[i - 1].target < row.target, "Repeated placement seed");
        }
        std::array<InventoryPlacementTarget, inventory_placement_owners_limit> placement_targets;
        std::array<InventoryPlacementAssignment, inventory_placement_owners_limit> placement_values;
        for (size_t first = 0; first < placement_staged.size(); first += placement_targets.size()) {
            const auto count = std::min(placement_targets.size(), placement_staged.size() - first);
            for (size_t i = 0; i < count; ++i) {
                placement_targets[i] = placement_staged[first + i].target;
            }
            const bool captured = capture_inventory_placements(std::span{placement_targets}.first(count), std::span{placement_values}.first(count), error);
            require_with_context(captured, error);
        }
        std::vector<TileSlotVersion> tile_staged(tiles.begin(), tiles.end());
        std::ranges::sort(tile_staged, {}, &TileSlotVersion::target);
        for (size_t i = 0; i < tile_staged.size(); ++i) {
            const auto& row = tile_staged[i];
            ERRARE("[server/object-assignments] tile seed={} owner={} cell={} field={} version={}",
                i, row.target.owner.to_ull(), row.target.tile, int(row.target.field), row.version);
            require_with_context(row.version >= 2 && row.version <= INT64_MAX, "Invalid tile seed version");
            require_with_context(!i || tile_staged[i - 1].target < row.target, "Repeated tile seed");
        }
        std::array<AreaTileFieldTarget, area_tile_field_owners_limit> tile_targets;
        std::array<AreaTileFieldAssignment, area_tile_field_owners_limit> tile_values;
        for (size_t first = 0; first < tile_staged.size(); first += tile_targets.size()) {
            const auto count = std::min(tile_targets.size(), tile_staged.size() - first);
            for (size_t i = 0; i < count; ++i) {
                tile_targets[i] = tile_staged[first + i].target;
            }
            const bool captured = capture_area_tile_fields(std::span{tile_targets}.first(count), std::span{tile_values}.first(count), error);
            require_with_context(captured, error);
        }
        output.tile_rows_ = std::move(tile_staged);
        output.placement_rows_ = std::move(placement_staged);
        output.rows_ = std::move(staged);
        output.spatial_rows_ = std::move(spatial_staged);
        output.spawn_rows_ = std::move(spawn_staged);
        output.variable_rows_.clear();
        output.variable_name_bytes_ = 0;
        output.world_ = bindings.world();
        output.generation_ = bindings.generation();
        output.runtime_generation_ = bindings.runtime_generation();
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prune_object_field_versions(smalls::Runtime& runtime, const TextBindings& bindings, ObjectFieldVersions& versions, std::string& error)
{
    ERRARE("[server/object-assignments] prune text versions world={} generation={} rows={}", versions.world(), versions.generation(), versions.rows().size());
    try {
        current(runtime, bindings, &versions);
        std::erase_if(versions.rows_, [](const auto& row) { return !live(row.target.owner); });
        std::erase_if(versions.spatial_rows_, [](const auto& row) { return !live(row.target.owner); });
        std::erase_if(versions.spawn_rows_, [](const auto& row) { return !live(row.target); });
        std::erase_if(versions.placement_rows_, [](const auto& row) { return !live(row.target.owner) || !live(row.target.item); });
        std::erase_if(versions.variable_rows_, [](const auto& row) { return !live(row.target.owner); });
        std::erase_if(versions.tile_rows_, [](const auto& row) { return !live(row.target.owner); });
        versions.variable_name_bytes_ = 0;
        for (const auto& row : versions.variable_rows_) {
            versions.variable_name_bytes_ += row.target.name.capacity() + 1;
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

PreparedObjectAssignments& PreparedObjectAssignments::operator=(PreparedObjectAssignments&& other) noexcept
{
    if (this != &other) {
        native_ = std::move(other.native_);
        tiles_ = std::move(other.tiles_);
        primitives_ = std::move(other.primitives_);
        effects_ = std::move(other.effects_);
        updates_ = std::move(other.updates_);
        inserted_ = std::move(other.inserted_);
        variable_updates_ = std::move(other.variable_updates_);
        variable_inserted_ = std::move(other.variable_inserted_);
        previous_variable_size_ = std::exchange(other.previous_variable_size_, 0);
        final_variable_size_ = std::exchange(other.final_variable_size_, 0);
        final_variable_name_bytes_ = std::exchange(other.final_variable_name_bytes_, 0);
        placement_updates_ = std::move(other.placement_updates_);
        placement_inserted_ = std::move(other.placement_inserted_);
        previous_placement_size_ = std::exchange(other.previous_placement_size_, 0);
        final_placement_size_ = std::exchange(other.final_placement_size_, 0);
        spawn_updates_ = std::move(other.spawn_updates_);
        spawn_inserted_ = std::move(other.spawn_inserted_);
        previous_spawn_size_ = std::exchange(other.previous_spawn_size_, 0);
        final_spawn_size_ = std::exchange(other.final_spawn_size_, 0);
        spatial_updates_ = std::move(other.spatial_updates_);
        spatial_inserted_ = std::move(other.spatial_inserted_);
        previous_spatial_size_ = std::exchange(other.previous_spatial_size_, 0);
        final_spatial_size_ = std::exchange(other.final_spatial_size_, 0);
        runtime_ = std::exchange(other.runtime_, nullptr);
        strings_ = std::exchange(other.strings_, nullptr);
        versions_ = std::exchange(other.versions_, nullptr);
        runtime_generation_ = std::exchange(other.runtime_generation_, 0);
        previous_size_ = std::exchange(other.previous_size_, 0);
        final_size_ = std::exchange(other.final_size_, 0);
    }
    return *this;
}

void PreparedObjectAssignments::capture(smalls::Runtime& runtime, kernel::Strings& strings,
    const PropsetBindings& propsets, const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants,
    std::span<const TextFieldSelection> text_grants, const PropsetVersions& primitive_versions, const ObjectFieldVersions& text_versions,
    std::span<const PropsetRequestedField> primitive_requests, std::span<const TextFieldSelection> text_requests,
    ObjectAssignmentBatch& output, std::string& error,
    std::span<const ObjectSpatialTarget> spatial_grants, std::span<const ObjectSpatialTarget> spatial_requests,
    std::span<const ObjectHandle> spawn_grants, std::span<const ObjectHandle> spawn_requests,
    std::span<const ScalarVariableTarget> variable_grants, std::span<const ScalarVariableTarget> variable_requests)
{
    current(runtime, strings, propsets, texts, text_versions);
    const auto selected = detail::PropsetAssignmentChanges::admit_requests(runtime, propsets, primitive_grants, primitive_versions, primitive_requests);
    admit_texts(texts, text_grants, text_requests);
    admit_spatial_targets(spatial_grants, spatial_requests);
    admit_spawns(spawn_grants, spawn_requests);
    admit_variables(variable_grants, variable_requests);
    admit_owners(std::span{selected}.first(primitive_requests.size()), text_requests, spatial_requests, spawn_requests, variable_requests);

    ObjectAssignmentBatch staged;
    const bool captured = detail::PropsetAssignmentChanges::capture_admitted(runtime, propsets, primitive_versions,
        primitive_requests, std::span{selected}.first(primitive_requests.size()), staged.propsets, error);
    require_with_context(captured, error);
    std::array<TextFieldSelection, object_locstring_batch_limit> locale_requests{};
    std::array<TextFieldTarget, object_locstring_batch_limit> plain_requests{};
    size_t locale_count = 0, plain_count = 0;
    for (const auto& request : text_requests) {
        if (request.translation == plain_text_selector) {
            plain_requests[plain_count++] = {request.owner, request.field};
        } else {
            locale_requests[locale_count++] = request;
        }
    }
    const auto locales = std::span<const TextFieldSelection>{locale_requests}.first(locale_count);
    const auto targets = resolve(runtime, texts, locales);
    std::array<ObjectStringTarget, object_locstring_batch_limit> plain_targets{};
    const bool plain_resolved = resolve_string_targets(runtime, texts, std::span{plain_requests}.first(plain_count),
        std::span{plain_targets}.first(plain_count), error);
    require_with_context(plain_resolved, error);
    std::vector<ObjectStringAssignment> plain_values(plain_count);
    const bool plain_captured = capture_object_strings(std::span{plain_targets}.first(plain_count), plain_values, error);
    require_with_context(plain_captured, error);
    std::vector<ObjectLocalizedTextSelection> localized;
    std::vector<ObjectLocStringTarget> strrefs;
    localized.reserve(locales.size());
    strrefs.reserve(locales.size());
    for (size_t i = 0; i < locales.size(); ++i) {
        if (locales[i].translation == UINT32_MAX) {
            strrefs.push_back(targets[i]);
        } else {
            const auto [language, feminine] = Language::to_base_id(locales[i].translation);
            localized.push_back({targets[i], language, feminine});
        }
    }
    std::vector<ObjectLocalizedTextAssignment> localized_values(localized.size());
    std::vector<ObjectStrrefAssignment> strref_values(strrefs.size());
    const bool texts_captured = capture_object_text_assignments(runtime, strings, localized, strrefs, localized_values, strref_values, error);
    require_with_context(texts_captured, error);
    staged.localized.reserve(localized.size());
    staged.strrefs.reserve(strrefs.size());
    staged.strings.reserve(plain_count);
    size_t next_localized = 0, next_strref = 0, next_plain = 0;
    for (const auto& request : text_requests) {
        const auto guard = version(text_versions, request);
        if (request.translation == plain_text_selector) {
            auto& row = plain_values[next_plain++];
            staged.strings.push_back({{request.owner, request.field}, guard, std::move(row.expected), std::move(row.desired)});
        } else if (request.translation == UINT32_MAX) {
            const auto& row = strref_values[next_strref++];
            staged.strrefs.push_back({{request.owner, request.field}, guard, row.expected, row.desired});
        } else {
            auto& row = localized_values[next_localized++];
            staged.localized.push_back({request, guard, row.expected_present, row.desired_present, std::move(row.expected), std::move(row.desired)});
        }
    }
    validate_text_payload(staged);
    std::array<ObjectSpatialAssignment, object_spatial_slots_limit> spatial_values{};
    const bool spatial_captured = capture_object_spatial_fields(spatial_requests,
        std::span{spatial_values}.first(spatial_requests.size()), error);
    require_with_context(spatial_captured, error);
    staged.spatial.reserve(spatial_requests.size());
    for (size_t i = 0; i < spatial_requests.size(); ++i) {
        const auto target = spatial_requests[i];
        const auto slots = text_versions.spatial_rows();
        const auto found = std::ranges::lower_bound(slots, target, {}, &SpatialSlotVersion::target);
        const auto guard = found != slots.end() && found->target == target ? found->version : uint64_t{1};
        staged.spatial.push_back({target, guard, spatial_values[i].expected, spatial_values[i].desired});
    }
    std::array<ObjectSpawnAssignment, object_spawn_owners_limit> spawn_values{};
    const bool spawn_captured = capture_object_spawn_points(spawn_requests, std::span{spawn_values}.first(spawn_requests.size()), error);
    require_with_context(spawn_captured, error);
    for (size_t i = 0; i < spawn_requests.size(); ++i) {
        const auto target = spawn_requests[i];
        const auto slots = text_versions.spawn_rows();
        const auto found = std::ranges::lower_bound(slots, target, {}, &SpawnSlotVersion::target);
        const auto guard = found != slots.end() && found->target == target ? found->version : uint64_t{1};
        staged.spawns.push_back({target, guard, std::move(spawn_values[i].expected), std::move(spawn_values[i].desired)});
    }
    std::vector<ScalarVariableAssignment> variable_values(variable_requests.size());
    const bool variables_captured = capture_scalar_variable_assignments(kernel::objects(), variable_requests, variable_values, error);
    require_with_context(variables_captured, error);
    for (size_t i = 0; i < variable_requests.size(); ++i) {
        const auto found = std::ranges::lower_bound(text_versions.variable_rows(), variable_requests[i], {}, &VariableSlotVersion::target);
        const auto guard = found != text_versions.variable_rows().end() && found->target == variable_requests[i] ? found->version : uint64_t{1};
        staged.variables.push_back({variable_requests[i].owner, guard, std::move(variable_values[i])});
    }
    output = std::move(staged);
}

void PreparedObjectAssignments::prepare(smalls::Runtime& runtime, kernel::Strings& strings,
    const PropsetBindings& propsets, const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants,
    std::span<const TextFieldSelection> text_grants, PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions,
    const ObjectAssignmentBatch& input, std::string& error, AdmissionFailure& failure,
    std::span<const ObjectSpatialTarget> spatial_grants, std::span<const ObjectHandle> spawn_grants, std::span<const ScalarVariableTarget> variable_grants, std::span<const InventoryPlacementTarget> placement_grants, const TileBindings* tiles, std::span<const TileFieldTarget> tile_grants, std::span<const ObjectHandle> removed_objects, std::span<const PropsetGrantedField> array_grants, ObjectAssignmentOrigin origin, std::span<const PropsetGrantedField> record_grants)
{
    current(runtime, strings, propsets, texts, text_versions);
    failure = AdmissionFailure::rejected;
    require_with_context(origin == ObjectAssignmentOrigin::edit
            || origin == ObjectAssignmentOrigin::retained_history
            || origin == ObjectAssignmentOrigin::durable_replay,
        "Unknown object assignment origin");
    if (input.dependencies != PropsetReadDependencies{}) {
        require_with_context(input.dependencies.world == input.propsets.world && input.dependencies.generation == input.propsets.generation
                && input.arrays == PropsetArrayAssignmentBatch{} && input.placements.empty() && input.tiles == TileAssignmentBatch{},
            "Primitive read dependencies have incompatible epochs or mutation families");
        require_with_context(input.dependencies.fields.size() <= smalls::propset_snapshot_fields_limit
                && input.propsets.fields.size() <= smalls::propset_snapshot_fields_limit - input.dependencies.fields.size()
                && input.dependencies.versions.size() <= propset_assignment_elements_limit
                && input.propsets.versions.size() <= propset_assignment_elements_limit - input.dependencies.versions.size(),
            "Combined primitive writes and dependencies exceed limits");
        for (const auto& dependency : input.dependencies.fields) {
            require_with_context(std::ranges::none_of(input.propsets.fields, [&](const auto& write) { return write.target == dependency.target; }),
                "Read dependency and write select the same field");
        }
        if (!validate_propset_dependencies(runtime, propsets, primitive_grants, primitive_versions, input.dependencies, error, &failure)) {
            throw std::runtime_error(error);
        }
        effects_.dependencies = input.dependencies;
    }
    if (input.tiles.world || input.tiles.generation || !input.tiles.fields.empty() || !input.tiles.grids.empty()) {
        require_with_context(tiles, "Tile assignments require explicit bindings and grants");
        require_with_context(input.propsets.world == input.tiles.world && input.propsets.generation == input.tiles.generation
                && input.propsets.fields.empty() && input.arrays == PropsetArrayAssignmentBatch{} && input.records == PropsetRecordAssignmentBatch{}
                && input.localized.empty() && input.strrefs.empty() && input.strings.empty() && input.spatial.empty()
                && input.spawns.empty() && input.variables.empty() && input.placements.empty(),
            "Tile assignments cannot mix mutation families or epochs");
        failure = AdmissionFailure::unavailable;
        const auto metadata = detail::PropsetAssignmentChanges::admit(runtime, propsets, primitive_grants, primitive_versions, input.propsets, failure);
        primitives_.prepare(runtime, primitive_versions, input.propsets, metadata.elements, failure);
        primitives_.finish_preparation(runtime, primitive_versions, failure);
        const bool prepared = prepare_tile_assignments(runtime, *tiles, text_versions, tile_grants, input.tiles, tiles_, error, &failure, removed_objects);
        require_with_context(prepared, error);
        effects_.propsets = std::move(primitives_.effects_);
        effects_.tiles = std::move(tiles_.effects_);
        runtime_ = &runtime;
        strings_ = &strings;
        versions_ = &text_versions;
        runtime_generation_ = text_versions.runtime_generation();
        return;
    }
    require_with_context(input.placements.size() <= inventory_placement_rows_limit, "Placement assignments exceed 128 slots");
    require_with_context(input.placements.empty() || (input.records == PropsetRecordAssignmentBatch{} && input.arrays == PropsetArrayAssignmentBatch{} && input.propsets.fields.empty() && input.localized.empty() && input.strrefs.empty() && input.strings.empty() && input.spatial.empty() && input.spawns.empty() && input.variables.empty()),
        "Mixed placement assignments require final-state profile footprint validation");
    std::array<InventoryPlacementTarget, inventory_placement_rows_limit> placement_targets{};
    std::array<PlacementAssignment, inventory_placement_rows_limit> placement_captured{};
    for (size_t i = 0; i < input.placements.size(); ++i) {
        placement_targets[i] = input.placements[i].target;
    }
    const bool placements_captured = capture_inventory_assignment_rows(runtime, texts, text_versions, placement_grants,
        std::span{placement_targets}.first(input.placements.size()), std::span{placement_captured}.first(input.placements.size()), error);
    require_with_context(placements_captured, error);
    require_with_context(input.variables.size() <= scalar_variable_page_limit, "Variable assignments exceed 128 slots");
    size_t variable_before_bytes = input.variables.size() * sizeof(VariableAssignment);
    size_t variable_after_bytes = variable_before_bytes;
    for (const auto& row : input.variables) {
        const auto& before = row.values.expected;
        const auto& after = row.values.desired;
        validate_variable_values(row.values);
        charge(variable_before_bytes, before.name.capacity() + before.string.capacity() + 2);
        charge(variable_after_bytes, after.name.capacity() + after.string.capacity() + 2);
    }
    std::vector<ScalarVariableTarget> variable_requests;
    variable_requests.reserve(input.variables.size());
    for (const auto& row : input.variables) {
        variable_requests.push_back(variable_target(row));
    }
    admit_variables(variable_grants, variable_requests);
    require_with_context(input.spawns.size() <= object_spawn_owners_limit, "Spawn assignments exceed 16 owners");
    std::array<ObjectHandle, object_spawn_owners_limit> spawn_targets{};
    for (size_t i = 0; i < input.spawns.size(); ++i) {
        spawn_targets[i] = input.spawns[i].target;
        require_with_context(input.spawns[i].expected.size() <= object_spawn_points_limit && input.spawns[i].desired.size() <= object_spawn_points_limit, "Spawn array exceeds 1024 points");
    }
    const auto spawn_requests = std::span<const ObjectHandle>{spawn_targets}.first(input.spawns.size());
    admit_spawns(spawn_grants, spawn_requests);
    require_with_context(input.spatial.size() <= object_spatial_slots_limit, "Spatial assignments exceed 48 slots");
    std::array<ObjectSpatialTarget, object_spatial_slots_limit> spatial_targets{};
    for (size_t i = 0; i < input.spatial.size(); ++i) {
        spatial_targets[i] = input.spatial[i].target;
    }
    const auto spatial_requests = std::span<const ObjectSpatialTarget>{spatial_targets}.first(input.spatial.size());
    admit_spatial_targets(spatial_grants, spatial_requests);
    validate_text_payload(input);
    failure = AdmissionFailure::unavailable;
    const auto metadata = detail::PropsetAssignmentChanges::admit(runtime, propsets, primitive_grants, primitive_versions, input.propsets, failure);
    detail::PropsetAssignmentChanges::Metadata array_metadata;
    const bool arrays = input.arrays != PropsetArrayAssignmentBatch{};
    if (arrays) {
        array_metadata = detail::PropsetAssignmentChanges::admit_arrays(runtime, propsets, array_grants, primitive_versions, input.arrays, failure);
    }
    detail::PropsetAssignmentChanges::RecordMetadata record_metadata;
    bool records = input.records != PropsetRecordAssignmentBatch{};
    const PropsetRecordAssignmentBatch* record_input = &input.records;
    if (records) {
        record_metadata = detail::PropsetAssignmentChanges::admit_records(runtime, propsets, record_grants,
            primitive_versions, input.records, error, failure);
    }
    std::array<TextFieldSelection, object_locstring_batch_limit> selected{};
    size_t count = 0;
    for (const auto& row : input.localized) {
        selected[count++] = row.target;
    }
    for (const auto& row : input.strrefs) {
        selected[count++] = {row.target.owner, row.target.field, UINT32_MAX};
    }
    for (const auto& row : input.strings) {
        selected[count++] = {row.target.owner, row.target.field, plain_text_selector};
    }
    const auto requests = std::span<const TextFieldSelection>{selected}.first(count);
    admit_texts(texts, text_grants, requests, &failure);
    admit_owners(std::span<const smalls::PropsetSnapshotField>{metadata.expected.fields}, requests, spatial_requests, spawn_requests, variable_requests, input.dependencies.fields);

    std::vector<smalls::ProfileRecordCandidate> derived_records;
    detail::PropsetAssignmentChanges::validate_policy(runtime, propsets, input.propsets, input.dependencies, error, failure, &derived_records,
        origin == ObjectAssignmentOrigin::edit);
    PropsetRecordAssignmentBatch merged_records;
    std::vector<PropsetGrantedField> merged_record_grants;
    if (!derived_records.empty()) {
        // Explicit rows were admitted with their original grants above. Only
        // selected write owners can receive authority from profile preparation.
        if (!records) {
            const PropsetRecordAssignmentBatch empty{input.propsets.world, input.propsets.generation, {}};
            (void)detail::PropsetAssignmentChanges::admit_records(runtime, propsets, record_grants,
                primitive_versions, empty, error, failure);
        }
        merged_records = input.records;
        merged_records.world = input.propsets.world;
        merged_records.generation = input.propsets.generation;
        merged_record_grants.assign(record_grants.begin(), record_grants.end());
        const auto same_page = [](const auto& a, const auto& b) {
            return a == b && std::ranges::equal(std::as_bytes(std::span{a.reals}), std::as_bytes(std::span{b.reals}));
        };
        for (auto& row : derived_records) {
            require_with_context(row.generation == runtime.propset_generation(), "Derived record candidate generation is stale");
            const auto& schemas = propsets.manifest().schemas;
            const auto schema = std::ranges::find(schemas, runtime.type_name(row.schema), &PropsetSchema::name);
            require_with_context(schema != schemas.end(), "Derived record schema is not declared");
            const auto* definition = runtime.get_struct_def(row.schema);
            require_with_context(definition && row.field < definition->field_count, "Derived record field is unavailable");
            const auto field = std::ranges::find(schema->fields, definition->fields[row.field].name.view(), &PropsetSchemaField::name);
            require_with_context(field != schema->fields.end(), "Derived record field is not declared");
            const PropsetGrantedField target{row.owner, uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
            require_with_context(field->shape == smalls::PropsetFieldShape::record_array
                    && propsets.assignment_allowed(target.schema, target.field),
                "Derived record field is not assignable");
            const auto found = std::ranges::find(merged_records.fields, target, &PropsetRecordAssignmentField::target);
            const bool accepted_replay = origin == ObjectAssignmentOrigin::retained_history || origin == ObjectAssignmentOrigin::durable_replay;
            if (found != merged_records.fields.end()) {
                require_with_context(same_page(found->expected, row.expected)
                        && (accepted_replay || same_page(found->desired, row.desired)),
                    "Explicit record values disagree with profile-derived candidate");
                continue;
            }
            if (same_page(row.expected, row.desired)) { continue; }
            if (accepted_replay) {
                failure = AdmissionFailure::conflict;
                require_with_context(false, "Compensation or replay would change records absent from retained effects");
            }
            const auto counters = primitive_versions.rows();
            const auto key = std::tuple{target, propset_array_version_element};
            const auto counter = std::ranges::lower_bound(counters, key, {}, [](const auto& value) {
                return std::tuple{value.target, value.element};
            });
            const auto version = counter != counters.end() && counter->target == target
                    && counter->element == propset_array_version_element
                ? counter->version
                : 1;
            merged_records.fields.push_back({target, std::move(row.expected), std::move(row.desired), version});
            merged_record_grants.push_back(target);
        }
        std::ranges::sort(merged_record_grants);
        merged_record_grants.erase(std::unique(merged_record_grants.begin(), merged_record_grants.end()), merged_record_grants.end());
        records = !merged_records.fields.empty();
        if (records) {
            // Run profile policy before any native token. Validate the inverse
            // values as well, so accepted derived changes remain compensable.
            const bool valid = validate_propset_record_assignments(runtime, propsets, merged_record_grants,
                primitive_versions, merged_records, error, &failure);
            require_with_context(valid, error);
            auto inverse = merged_records;
            for (auto& row : inverse.fields) {
                std::swap(row.expected, row.desired);
            }
            const bool inverse_valid = validate_propset_record_assignments(runtime, propsets, merged_record_grants,
                primitive_versions, inverse, error, &failure);
            require_with_context(inverse_valid, error);
            record_metadata = detail::PropsetAssignmentChanges::admit_records(runtime, propsets, merged_record_grants,
                primitive_versions, merged_records, error, failure);
        }
        record_input = &merged_records;
    }

    primitives_.prepare(runtime, primitive_versions, input.propsets, metadata.elements, failure);
    if (arrays) {
        primitives_.prepare_arrays(propsets, primitive_versions, input.arrays, effects_.arrays, failure);
        if (effects_.arrays.fields.empty()) { effects_.arrays = {}; }
    }
    if (records) {
        primitives_.prepare_records(primitive_versions, *record_input, effects_.records, failure);
        if (effects_.records.fields.empty()) { effects_.records = {}; }
    }
    primitives_.finish_preparation(runtime, primitive_versions, failure);
    effects_.propsets = std::move(primitives_.effects_);
    effects_.localized.reserve(input.localized.size());
    effects_.strrefs.reserve(input.strrefs.size());
    effects_.strings.reserve(input.strings.size());
    updates_.reserve(count);
    inserted_.reserve(count);
    const auto stage_version = [&](const TextFieldSelection& target, uint64_t expected, bool changed) {
        const auto found = find_slot(text_versions.rows(), target);
        const bool retained = found != text_versions.rows().end() && found->target == target;
        const auto before = retained ? found->version : uint64_t{1};
        ERRARE("[server/object-assignments] owner={} field={} translation={} expected={} current={}", target.owner.to_ull(), target.field, target.translation, expected, before);
        if (expected != before) { failure = AdmissionFailure::conflict; }
        require_with_context(expected == before, "Text selector version conflict");
        if (!changed) { return before; }
        if (before == INT64_MAX) { failure = AdmissionFailure::capacity; }
        require_with_context(before < INT64_MAX, "Text selector version exhausted");
        if (retained) {
            updates_.push_back({static_cast<size_t>(found - text_versions.rows().begin()), before + 1});
        } else {
            inserted_.push_back({target, before + 1});
        }
        return before + 1;
    };
    for (const auto& row : input.localized) {
        const bool changed = row.expected_present != row.desired_present || row.expected != row.desired;
        const auto after = stage_version(row.target, row.version, changed);
        if (changed) {
            effects_.localized.push_back({row.target, row.version, after, row.expected_present, row.desired_present, row.expected, row.desired});
        }
    }
    for (const auto& row : input.strrefs) {
        const bool changed = row.expected != row.desired;
        const auto after = stage_version({row.target.owner, row.target.field, UINT32_MAX}, row.version, changed);
        if (changed) { effects_.strrefs.push_back({row.target, row.version, after, row.expected, row.desired}); }
    }
    for (const auto& row : input.strings) {
        const bool changed = row.expected != row.desired;
        const auto after = stage_version({row.target.owner, row.target.field, plain_text_selector}, row.version, changed);
        if (changed) { effects_.strings.push_back({row.target, row.version, after, row.expected, row.desired}); }
    }
    std::array<InventoryPlacementAssignment, inventory_placement_rows_limit> placements{};
    for (size_t i = 0; i < input.placements.size(); ++i) {
        const auto& row = input.placements[i];
        ERRARE("[server/inventory] owner={} item={} version={}", row.target.owner.to_ull(), row.target.item.to_ull(), row.version);
        const uint64_t before = placement_captured[i].version;
        if (row.version != before) { failure = AdmissionFailure::conflict; }
        require_with_context(row.version == before, "Placement slot version conflict");
        if (row.expected != row.desired) {
            if (before == INT64_MAX) { failure = AdmissionFailure::capacity; }
            require_with_context(before < INT64_MAX, "Placement slot version exhausted");
            const auto found = std::ranges::lower_bound(text_versions.placement_rows(), row.target, {}, &PlacementSlotVersion::target);
            if (found != text_versions.placement_rows().end() && found->target == row.target) {
                placement_updates_.push_back({static_cast<size_t>(found - text_versions.placement_rows().begin()), before + 1});
            } else {
                placement_inserted_.push_back({row.target, before + 1});
            }
            effects_.placements.push_back({row.target, before, before + 1, row.expected, row.desired});
        }
        placements[i] = {row.target, row.expected, row.desired};
    }
    std::ranges::sort(placement_inserted_, {}, &PlacementSlotVersion::target);
    previous_placement_size_ = text_versions.placement_rows_.size();
    final_placement_size_ = previous_placement_size_ + placement_inserted_.size();
    effects_.spatial.reserve(input.spatial.size());
    spatial_updates_.reserve(input.spatial.size());
    spatial_inserted_.reserve(input.spatial.size());
    std::array<ObjectSpatialAssignment, object_spatial_slots_limit> spatial{};
    for (size_t i = 0; i < input.spatial.size(); ++i) {
        const auto& row = input.spatial[i];
        ERRARE("[server/object-assignments] spatial owner={} field={} version={}", row.target.owner.to_ull(), int(row.target.field), row.version);
        const auto found = std::ranges::lower_bound(text_versions.spatial_rows(), row.target, {}, &SpatialSlotVersion::target);
        const bool retained = found != text_versions.spatial_rows().end() && found->target == row.target;
        const uint64_t before = retained ? found->version : 1;
        if (row.version != before) { failure = AdmissionFailure::conflict; }
        require_with_context(row.version == before, "Spatial slot version conflict");
        const bool changed = !same_spatial_value(row.expected, row.desired);
        if (changed) {
            if (before == INT64_MAX) { failure = AdmissionFailure::capacity; }
            require_with_context(before < INT64_MAX, "Spatial slot version exhausted");
            if (retained) {
                spatial_updates_.push_back({static_cast<size_t>(found - text_versions.spatial_rows().begin()), before + 1});
            } else {
                spatial_inserted_.push_back({row.target, before + 1});
            }
            effects_.spatial.push_back({row.target, before, before + 1, row.expected, row.desired});
        }
        spatial[i] = {row.target, row.expected, row.desired};
    }
    effects_.spawns.reserve(input.spawns.size());
    spawn_updates_.reserve(input.spawns.size());
    spawn_inserted_.reserve(input.spawns.size());
    std::array<ObjectSpawnAssignment, object_spawn_owners_limit> spawn{};
    for (size_t i = 0; i < input.spawns.size(); ++i) {
        const auto& row = input.spawns[i];
        ERRARE("[server/object-assignments] spawn owner={} version={}", row.target.to_ull(), row.version);
        const auto found = std::ranges::lower_bound(text_versions.spawn_rows(), row.target, {}, &SpawnSlotVersion::target);
        const bool retained = found != text_versions.spawn_rows().end() && found->target == row.target;
        const uint64_t before = retained ? found->version : 1;
        if (row.version != before) { failure = AdmissionFailure::conflict; }
        require_with_context(row.version == before, "Spawn slot version conflict");
        const bool changed = !same_spawn_values(row.expected, row.desired);
        if (changed) {
            if (before == INT64_MAX) { failure = AdmissionFailure::capacity; }
            require_with_context(before < INT64_MAX, "Spawn slot version exhausted");
            if (retained) {
                spawn_updates_.push_back({static_cast<size_t>(found - text_versions.spawn_rows().begin()), before + 1});
            } else {
                spawn_inserted_.push_back({row.target, before + 1});
            }
            effects_.spawns.push_back({row.target, before, before + 1, row.expected, row.desired});
        }
        spawn[i] = {row.target, row.expected, row.desired};
    }
    std::vector<std::vector<ScalarVariableAssignment>> variable_slots;
    std::vector<ObjectVariableAssignments> variables;
    variable_slots.reserve(scalar_variable_batch_limit);
    variables.reserve(scalar_variable_batch_limit);
    final_variable_name_bytes_ = text_versions.variable_name_bytes_;
    for (size_t i = 0; i < input.variables.size(); ++i) {
        const auto& row = input.variables[i];
        const auto& target = variable_requests[i];
        const auto found = std::ranges::lower_bound(text_versions.variable_rows(), target, {}, &VariableSlotVersion::target);
        const bool retained = found != text_versions.variable_rows().end() && found->target == target;
        const uint64_t before = retained ? found->version : 1;
        if (row.version != before) { failure = AdmissionFailure::conflict; }
        require_with_context(row.version == before, "Variable slot version conflict");
        require_with_context(before < INT64_MAX, "Variable slot version exhausted");
        if (retained) {
            variable_updates_.push_back({static_cast<size_t>(found - text_versions.variable_rows().begin()), before + 1});
        } else {
            variable_inserted_.push_back({target, before + 1});
            const size_t bytes = variable_inserted_.back().target.name.capacity() + 1;
            require_with_context(bytes <= variable_version_names_limit - final_variable_name_bytes_, "Variable version names exceed 8 MiB");
            final_variable_name_bytes_ += bytes;
        }
        effects_.variables.push_back({row.owner, before, before + 1, row.values});
        auto owner = std::ranges::find(variables, row.owner, &ObjectVariableAssignments::owner);
        if (owner == variables.end()) {
            variable_slots.emplace_back();
            variables.push_back({row.owner, {}});
            owner = variables.end() - 1;
        }
        variable_slots[owner - variables.begin()].push_back(row.values);
    }
    for (size_t i = 0; i < variables.size(); ++i) {
        variables[i].slots = variable_slots[i];
    }
    std::ranges::sort(variable_inserted_, {}, &VariableSlotVersion::target);
    previous_variable_size_ = text_versions.variable_rows_.size();
    final_variable_size_ = previous_variable_size_ + variable_inserted_.size();
    validate_effect_bytes(effects_);
    if (inserted_.size() + spatial_inserted_.size() + spawn_inserted_.size() + variable_inserted_.size() + placement_inserted_.size() > object_field_versions_limit - text_versions.size()) { failure = AdmissionFailure::capacity; }
    require_with_context(inserted_.size() + spatial_inserted_.size() + spawn_inserted_.size() + variable_inserted_.size() + placement_inserted_.size() <= object_field_versions_limit - text_versions.size(), "Object field version table exceeds 100000 selectors");
    text_versions.placement_rows_.reserve(final_placement_size_);
    std::ranges::sort(inserted_, {}, &TextSlotVersion::target);
    previous_size_ = text_versions.rows_.size();
    final_size_ = previous_size_ + inserted_.size();
    if (final_size_ > text_versions.rows_.capacity()) {
        const size_t capacity = std::min(object_field_versions_limit - text_versions.spatial_rows_.size() - text_versions.spawn_rows_.size(),
            std::max(final_size_, std::max(size_t{16}, text_versions.rows_.capacity() * 2)));
        text_versions.rows_.reserve(capacity);
    }

    std::ranges::sort(spatial_inserted_, {}, &SpatialSlotVersion::target);
    previous_spatial_size_ = text_versions.spatial_rows_.size();
    final_spatial_size_ = previous_spatial_size_ + spatial_inserted_.size();
    if (final_spatial_size_ > text_versions.spatial_rows_.capacity()) {
        const size_t capacity = std::min(object_field_versions_limit - final_size_ - text_versions.spawn_rows_.size(),
            std::max(final_spatial_size_, std::max(size_t{16}, text_versions.spatial_rows_.capacity() * 2)));
        text_versions.spatial_rows_.reserve(capacity);
    }

    std::ranges::sort(spawn_inserted_, {}, &SpawnSlotVersion::target);
    previous_spawn_size_ = text_versions.spawn_rows_.size();
    final_spawn_size_ = previous_spawn_size_ + spawn_inserted_.size();
    if (final_spawn_size_ > text_versions.spawn_rows_.capacity()) {
        const size_t capacity = std::min(object_field_versions_limit - final_size_ - final_spatial_size_,
            std::max(final_spawn_size_, std::max(size_t{16}, text_versions.spawn_rows_.capacity() * 2)));
        text_versions.spawn_rows_.reserve(capacity);
    }

    if (final_variable_size_ > text_versions.variable_rows_.capacity()) {
        text_versions.variable_rows_.reserve(std::min(object_field_versions_limit,
            std::max(final_variable_size_, std::max(size_t{16}, text_versions.variable_rows_.capacity() * 2))));
    }
    const auto targets = resolve(runtime, texts, requests.first(input.localized.size() + input.strrefs.size()), &failure);
    std::vector<ObjectLocalizedTextAssignment> localized;
    std::vector<ObjectStrrefAssignment> strrefs;
    localized.reserve(input.localized.size());
    strrefs.reserve(input.strrefs.size());
    for (size_t i = 0; i < input.localized.size(); ++i) {
        const auto& row = input.localized[i];
        const auto [language, feminine] = Language::to_base_id(row.target.translation);
        localized.push_back({targets[i], language, feminine, row.expected_present, row.desired_present, row.expected, row.desired});
    }
    for (size_t i = 0; i < input.strrefs.size(); ++i) {
        const auto& row = input.strrefs[i];
        strrefs.push_back({targets[input.localized.size() + i], row.expected, row.desired});
    }
    std::array<TextFieldTarget, object_locstring_batch_limit> string_requests{};
    std::array<ObjectStringTarget, object_locstring_batch_limit> string_targets{};
    for (size_t i = 0; i < input.strings.size(); ++i) {
        string_requests[i] = input.strings[i].target;
    }
    const bool strings_resolved = resolve_string_targets(runtime, texts, std::span{string_requests}.first(input.strings.size()),
        std::span{string_targets}.first(input.strings.size()), error, &failure);
    require_with_context(strings_resolved, error);
    std::vector<ObjectStringAssignment> intrinsic;
    intrinsic.reserve(input.strings.size());
    for (size_t i = 0; i < input.strings.size(); ++i) {
        intrinsic.push_back({string_targets[i], input.strings[i].expected, input.strings[i].desired});
    }
    FieldEditFailure native_failure = FieldEditFailure::unavailable;
    const bool prepared = prepare_object_fields(runtime, strings, kernel::services().generation(), propsets.local_,
        metadata.expected, metadata.desired, input.propsets.elements, localized, strrefs, intrinsic,
        std::span<const ObjectSpatialAssignment>{spatial}.first(input.spatial.size()), native_, error, &native_failure, std::span<const ObjectSpawnAssignment>{spawn}.first(input.spawns.size()), variables, std::span<const InventoryPlacementAssignment>{placements}.first(input.placements.size()), array_metadata.expected, array_metadata.desired, records ? &record_metadata.bindings : nullptr, record_metadata.rows);
    failure = classify_field_edit_failure(native_failure);
    require_with_context(prepared, error);
    runtime_ = &runtime;
    strings_ = &strings;
    versions_ = &text_versions;
    runtime_generation_ = text_versions.runtime_generation();
}

bool PreparedObjectAssignments::can_publish(smalls::Runtime& runtime, kernel::Strings& strings,
    const PropsetVersions& primitives, const ObjectFieldVersions& texts) const noexcept
{
    if (tiles_.ready()) {
        return runtime_ == &runtime && strings_ == &strings && versions_ == &texts
            && primitives_.can_publish(runtime, primitives);
    }
    return ready() && runtime_ == &runtime && strings_ == &strings && versions_ == &texts
        && effects_.propsets.world == texts.world_ && effects_.propsets.generation == texts.generation_
        && runtime_generation_ == texts.runtime_generation_ && previous_size_ == texts.rows_.size()
        && final_size_ <= texts.rows_.capacity() && previous_spatial_size_ == texts.spatial_rows_.size()
        && final_spatial_size_ <= texts.spatial_rows_.capacity()
        && previous_spawn_size_ == texts.spawn_rows_.size() && final_spawn_size_ <= texts.spawn_rows_.capacity()
        && previous_variable_size_ == texts.variable_rows_.size() && final_variable_size_ <= texts.variable_rows_.capacity()
        && previous_placement_size_ == texts.placement_rows_.size() && final_placement_size_ <= texts.placement_rows_.capacity()
        && primitives_.can_publish(runtime, primitives);
}

void PreparedObjectAssignments::publish_counters(PropsetVersions& primitives, ObjectFieldVersions& texts, ObjectAssignmentEffects& output) noexcept
{
    static_assert(std::is_nothrow_default_constructible_v<TextSlotVersion>);
    static_assert(std::is_nothrow_copy_assignable_v<TextSlotVersion>);
    static_assert(std::is_nothrow_move_assignable_v<ObjectAssignmentEffects>);
    primitives_.publish(primitives);
    for (const auto& update : updates_) {
        texts.rows_[update.index].version = update.version;
    }
    texts.rows_.resize(final_size_);
    size_t old = previous_size_, added = inserted_.size(), destination = final_size_;
    while (added) {
        if (old && inserted_[added - 1].target < texts.rows_[old - 1].target) {
            texts.rows_[--destination] = texts.rows_[--old];
        } else {
            texts.rows_[--destination] = inserted_[--added];
        }
    }
    static_assert(std::is_nothrow_default_constructible_v<SpatialSlotVersion>);
    static_assert(std::is_nothrow_copy_assignable_v<SpatialSlotVersion>);
    for (const auto& update : spatial_updates_) {
        texts.spatial_rows_[update.index].version = update.version;
    }
    texts.spatial_rows_.resize(final_spatial_size_);
    old = previous_spatial_size_;
    added = spatial_inserted_.size();
    destination = final_spatial_size_;
    while (added) {
        if (old && spatial_inserted_[added - 1].target < texts.spatial_rows_[old - 1].target) {
            texts.spatial_rows_[--destination] = texts.spatial_rows_[--old];
        } else {
            texts.spatial_rows_[--destination] = spatial_inserted_[--added];
        }
    }
    for (const auto& update : spawn_updates_) {
        texts.spawn_rows_[update.index].version = update.version;
    }
    texts.spawn_rows_.resize(final_spawn_size_);
    old = previous_spawn_size_;
    added = spawn_inserted_.size();
    destination = final_spawn_size_;
    while (added) {
        if (old && spawn_inserted_[added - 1].target < texts.spawn_rows_[old - 1].target) {
            texts.spawn_rows_[--destination] = texts.spawn_rows_[--old];
        } else {
            texts.spawn_rows_[--destination] = spawn_inserted_[--added];
        }
    }
    static_assert(std::is_nothrow_default_constructible_v<VariableSlotVersion>);
    static_assert(std::is_nothrow_move_assignable_v<VariableSlotVersion>);
    for (const auto& update : variable_updates_) {
        texts.variable_rows_[update.index].version = update.version;
    }
    texts.variable_rows_.resize(final_variable_size_);
    old = previous_variable_size_;
    added = variable_inserted_.size();
    destination = final_variable_size_;
    while (added) {
        if (old && variable_inserted_[added - 1].target < texts.variable_rows_[old - 1].target) {
            --old;
            --destination;
            if (old != destination) { texts.variable_rows_[destination] = std::move(texts.variable_rows_[old]); }
        } else {
            texts.variable_rows_[--destination] = std::move(variable_inserted_[--added]);
        }
    }
    static_assert(std::is_nothrow_default_constructible_v<PlacementSlotVersion>);
    static_assert(std::is_nothrow_copy_assignable_v<PlacementSlotVersion>);
    for (const auto& update : placement_updates_) {
        texts.placement_rows_[update.index].version = update.version;
    }
    texts.placement_rows_.resize(final_placement_size_);
    old = previous_placement_size_;
    added = placement_inserted_.size();
    destination = final_placement_size_;
    while (added) {
        if (old && placement_inserted_[added - 1].target < texts.placement_rows_[old - 1].target) {
            texts.placement_rows_[--destination] = texts.placement_rows_[--old];
        } else {
            texts.placement_rows_[--destination] = placement_inserted_[--added];
        }
    }
    texts.variable_name_bytes_ = final_variable_name_bytes_;
    output = std::move(effects_);
}

namespace {
bool pack_object_assignments(const PropsetBindings& propsets, const TextBindings& texts,
    const ObjectAssignmentEffects& input, bool reverse, ObjectAssignmentBatch& output, std::string& error, const TileBindings* tiles)
{
    ERRARE("[server/object-assignments] pack world={} generation={} primitives={} localized={} strrefs={} reverse={}",
        input.propsets.world, input.propsets.generation, input.propsets.fields.size(), input.localized.size(), input.strrefs.size(), reverse);
    try {
        require_with_context(texts.world() && texts.generation() && texts.runtime_generation()
                && texts.world() == propsets.manifest().world && texts.generation() == propsets.manifest().generation
                && texts.runtime_generation() == propsets.runtime_generation(),
            "Primitive and text effect bindings have different or missing epochs");
        require_with_context(input.localized.size() <= object_locstring_batch_limit
                && input.strrefs.size() <= object_locstring_batch_limit - input.localized.size(),
            "Text effects exceed 128 selectors");
        require_with_context(input.strings.size() <= object_locstring_batch_limit - input.localized.size() - input.strrefs.size(),
            "Combined text effects exceed 128 selectors");
        require_with_context(input.spatial.size() <= object_spatial_slots_limit, "Spatial effects exceed 48 slots");
        require_with_context(input.spawns.size() <= object_spawn_owners_limit, "Spawn effects exceed 16 owners");
        require_with_context(input.variables.size() <= scalar_variable_page_limit, "Variable effects exceed 128 slots");
        require_with_context(input.placements.size() <= inventory_placement_rows_limit, "Placement effects exceed 128 slots");
        require_with_context(input.placements.empty() || (input.records == PropsetRecordAssignmentBatch{} && input.arrays == PropsetArrayAssignmentBatch{} && input.propsets.fields.empty() && input.localized.empty() && input.strrefs.empty() && input.strings.empty() && input.spatial.empty() && input.spawns.empty() && input.variables.empty()),
            "Mixed placement effects are not supported yet");
        validate_effect_bytes(input);
        if (input.tiles.world || input.tiles.generation || !input.tiles.fields.empty() || !input.tiles.grids.empty()) {
            require_with_context(tiles, "Tile effects require explicit bindings");
            require_with_context(input.propsets.world == input.tiles.world && input.propsets.generation == input.tiles.generation
                    && input.propsets.fields.empty() && input.arrays == PropsetArrayAssignmentBatch{} && input.records == PropsetRecordAssignmentBatch{}
                    && input.localized.empty() && input.strrefs.empty() && input.strings.empty() && input.spatial.empty()
                    && input.spawns.empty() && input.variables.empty() && input.placements.empty(),
                "Tile effects cannot mix mutation families or epochs");
            ObjectAssignmentBatch staged;
            const bool packed_primitives = forward_propset_assignments(propsets, input.propsets, staged.propsets, error);
            require_with_context(packed_primitives, error);
            const bool packed_tiles = reverse ? reverse_tile_assignments(*tiles, input.tiles, staged.tiles, error)
                                              : forward_tile_assignments(*tiles, input.tiles, staged.tiles, error);
            require_with_context(packed_tiles, error);
            output = std::move(staged);
            error.clear();
            return true;
        }
        ObjectAssignmentBatch staged;
        staged.dependencies = input.dependencies;
        const bool packed = reverse
            ? reverse_propset_assignments(propsets, input.propsets, staged.propsets, error)
            : forward_propset_assignments(propsets, input.propsets, staged.propsets, error);
        require_with_context(packed, error);
        if (input.arrays != PropsetArrayAssignmentBatch{}) {
            const bool packed_arrays = reverse
                ? reverse_propset_array_assignments(propsets, input.arrays, staged.arrays, error)
                : forward_propset_array_assignments(propsets, input.arrays, staged.arrays, error);
            require_with_context(packed_arrays, error);
            size_t elements = 0;
            for (const auto* side : {&staged.propsets.expected, &staged.propsets.desired, &staged.arrays.expected, &staged.arrays.desired}) {
                for (const auto count : {side->integers.size(), side->reals.size(), side->booleans.size(), side->resources.size()}) {
                    require_with_context(count <= propset_assignment_elements_limit - elements, "Mixed array effects exceed 16384 combined values");
                    elements += count;
                }
            }
        }
        if (input.records != PropsetRecordAssignmentBatch{}) {
            const bool packed_records = reverse
                ? reverse_propset_record_assignments(propsets, input.records, staged.records, error)
                : forward_propset_record_assignments(propsets, input.records, staged.records, error);
            require_with_context(packed_records, error);
            size_t cells = 0;
            const auto add = [&](size_t count) {
                require_with_context(count <= propset_assignment_elements_limit - cells, "Mixed record effects exceed 16384 combined cells");
                cells += count;
            };
            for (const auto* side : {&staged.propsets.expected, &staged.propsets.desired, &staged.arrays.expected, &staged.arrays.desired}) {
                add(side->integers.size());
                add(side->reals.size());
                add(side->booleans.size());
                add(side->resources.size());
            }
            for (const auto& row : staged.records.fields) {
                for (const auto* page : {&row.expected, &row.desired}) {
                    add(page->integers.size());
                    add(page->reals.size());
                    add(page->booleans.size());
                    add(page->strings.size());
                }
            }
        }
        require_with_context(staged.arrays.fields.size() <= smalls::propset_snapshot_fields_limit - staged.propsets.fields.size(),
            "Mixed array effects exceed 128 primitive groups");
        require_with_context(staged.records.fields.size() <= smalls::propset_snapshot_fields_limit - staged.propsets.fields.size() - staged.arrays.fields.size(),
            "Mixed record effects exceed 128 fields");
        std::array<TextFieldSelection, object_locstring_batch_limit> selected{};
        size_t count = 0;
        const auto admit = [&](const TextFieldSelection& target, uint64_t before, uint64_t after) {
            validate_selection(texts, target);
            require_with_context(before && before < INT64_MAX && after == before + 1,
                "Text effect requires a consecutive accepted version transition");
            const auto prior = std::span{selected}.first(count);
            require_with_context(std::ranges::find(prior, target) == prior.end(), "Repeated text effect selector");
            selected[count++] = target;
        };
        staged.localized.reserve(input.localized.size());
        staged.strrefs.reserve(input.strrefs.size());
        for (size_t i = 0; i < input.localized.size(); ++i) {
            const auto& row = input.localized[i];
            ERRARE("[server/object-assignments] localized effect={} owner={} field={} translation={}",
                i, row.target.owner.to_ull(), row.target.field, row.target.translation);
            require_with_context(row.target.translation < plain_text_selector, "Localized effect cannot select an intrinsic string or StrRef");
            admit(row.target, row.before_version, row.after_version);
            require_with_context(row.expected_present != row.desired_present || row.expected != row.desired,
                "Localized effect must change its selected value");
            staged.localized.push_back({row.target, reverse ? row.after_version : row.before_version,
                reverse ? row.desired_present : row.expected_present, reverse ? row.expected_present : row.desired_present,
                reverse ? row.desired : row.expected, reverse ? row.expected : row.desired});
        }
        for (size_t i = 0; i < input.strrefs.size(); ++i) {
            const auto& row = input.strrefs[i];
            ERRARE("[server/object-assignments] strref effect={} owner={} field={}", i, row.target.owner.to_ull(), row.target.field);
            admit({row.target.owner, row.target.field, UINT32_MAX}, row.before_version, row.after_version);
            require_with_context(row.expected != row.desired, "StrRef effect must change its selected value");
            staged.strrefs.push_back({row.target, reverse ? row.after_version : row.before_version,
                reverse ? row.desired : row.expected, reverse ? row.expected : row.desired});
        }
        staged.strings.reserve(input.strings.size());
        for (const auto& row : input.strings) {
            admit({row.target.owner, row.target.field, plain_text_selector}, row.before_version, row.after_version);
            require_with_context(row.expected != row.desired, "Intrinsic string effect must change its value");
            staged.strings.push_back({row.target, reverse ? row.after_version : row.before_version,
                reverse ? row.desired : row.expected, reverse ? row.expected : row.desired});
        }
        std::array<ObjectSpatialTarget, object_spatial_slots_limit> spatial_targets{};
        staged.spatial.reserve(input.spatial.size());
        for (size_t i = 0; i < input.spatial.size(); ++i) {
            const auto& row = input.spatial[i];
            ERRARE("[server/object-assignments] spatial effect={} owner={} field={}", i, row.target.owner.to_ull(), int(row.target.field));
            require_with_context(valid_spatial_target(row.target), "Invalid spatial effect target");
            const auto prior = std::span{spatial_targets}.first(i);
            require_with_context(std::ranges::find(prior, row.target) == prior.end(), "Repeated spatial effect target");
            spatial_targets[i] = row.target;
            require_with_context(row.before_version && row.before_version < INT64_MAX && row.after_version == row.before_version + 1,
                "Spatial effect requires a consecutive accepted version transition");
            for (int component = 0; component < 3; ++component) {
                require_with_context(std::isfinite(row.expected[component]) && std::isfinite(row.desired[component])
                        && (row.target.field != ObjectSpatialField::scale || (row.expected[component] > 0.0f && row.desired[component] > 0.0f)),
                    "Spatial effect has invalid coordinates or scale");
            }
            require_with_context(!same_spatial_value(row.expected, row.desired), "Spatial effect must change its selected value");
            staged.spatial.push_back({row.target, reverse ? row.after_version : row.before_version,
                reverse ? row.desired : row.expected, reverse ? row.expected : row.desired});
        }
        std::array<ObjectHandle, object_spawn_owners_limit> spawn_targets{};
        staged.spawns.reserve(input.spawns.size());
        for (size_t i = 0; i < input.spawns.size(); ++i) {
            const auto& row = input.spawns[i];
            ERRARE("[server/object-assignments] spawn effect={} owner={}", i, row.target.to_ull());
            require_with_context(valid_spatial_target({row.target, ObjectSpatialField::position}), "Invalid spawn effect owner");
            const auto prior = std::span{spawn_targets}.first(i);
            require_with_context(std::ranges::find(prior, row.target) == prior.end(), "Repeated spawn effect owner");
            spawn_targets[i] = row.target;
            require_with_context(row.before_version && row.before_version < INT64_MAX && row.after_version == row.before_version + 1,
                "Spawn effect requires a consecutive accepted version transition");
            for (const auto* points : {&row.expected, &row.desired}) {
                require_with_context(points->size() <= object_spawn_points_limit, "Spawn effect exceeds 1024 points");
                for (size_t point = 0; point < points->size(); ++point) {
                    const auto& value = (*points)[point];
                    ERRARE("[server/object-assignments] spawn point={}", point);
                    require_with_context(std::isfinite(value.position.x) && std::isfinite(value.position.y)
                            && std::isfinite(value.position.z) && std::isfinite(value.orientation),
                        "Nonfinite spawn effect point");
                }
            }
            require_with_context(!same_spawn_values(row.expected, row.desired), "Spawn effect must change its selected value");
            staged.spawns.push_back({row.target, reverse ? row.after_version : row.before_version,
                reverse ? row.desired : row.expected, reverse ? row.expected : row.desired});
        }
        std::vector<ScalarVariableTarget> variable_targets;
        variable_targets.reserve(input.variables.size());
        staged.variables.reserve(input.variables.size());
        for (const auto& row : input.variables) {
            ERRARE("[server/object-assignments] variable effect owner={} name='{}'", row.owner.to_ull(), std::string_view(row.values.expected.name));
            require_with_context(valid_scalar_variable_selection({row.owner}), "Invalid variable effect owner");
            require_with_context(row.before_version && row.before_version < INT64_MAX && row.after_version == row.before_version + 1,
                "Variable effect requires a consecutive accepted version transition");
            validate_variable_values(row.values);
            ScalarVariableTarget target{row.owner, row.values.expected.name, row.values.expected.type};
            require_with_context(std::ranges::find(variable_targets, target) == variable_targets.end(), "Repeated variable effect slot");
            variable_targets.push_back(std::move(target));
            auto values = row.values;
            if (reverse) {
                std::swap(values.expected, values.desired);
                std::swap(values.expected_present, values.desired_present);
            }
            staged.variables.push_back({row.owner, reverse ? row.after_version : row.before_version, std::move(values)});
        }
        std::array<ObjectHandle, inventory_placement_owners_limit> placement_owners{};
        size_t placement_owner_count = 0;
        for (const auto& row : input.placements) {
            require_with_context(valid_placement_target(row.target), "Invalid placement effect target");
            require_with_context(row.before_version && row.before_version < INT64_MAX && row.after_version == row.before_version + 1,
                "Placement effect requires a consecutive accepted version transition");
            require_with_context(row.expected != row.desired, "Placement effect must change coordinates");
            require_with_context(std::ranges::none_of(staged.placements, [&](const auto& prior) { return prior.target.item == row.target.item; }),
                "Repeated placement effect item");
            const auto owners = std::span{placement_owners}.first(placement_owner_count);
            if (std::ranges::find(owners, row.target.owner) == owners.end()) {
                require_with_context(placement_owner_count < placement_owners.size(), "Placement effects exceed 16 owners");
                placement_owners[placement_owner_count++] = row.target.owner;
            }
            staged.placements.push_back({row.target, reverse ? row.after_version : row.before_version,
                reverse ? row.desired : row.expected, reverse ? row.expected : row.desired});
        }
        validate_text_payload(staged);
        std::array<smalls::PropsetFieldSelection, smalls::propset_snapshot_fields_limit> primitives{};
        for (size_t i = 0; i < staged.propsets.fields.size(); ++i) {
            primitives[i].owner = staged.propsets.fields[i].target.owner;
        }
        for (size_t i = 0; i < staged.arrays.fields.size(); ++i) {
            primitives[staged.propsets.fields.size() + i].owner = staged.arrays.fields[i].target.owner;
        }
        for (size_t i = 0; i < staged.records.fields.size(); ++i) {
            primitives[staged.propsets.fields.size() + staged.arrays.fields.size() + i].owner = staged.records.fields[i].target.owner;
        }
        admit_owners(std::span<const smalls::PropsetFieldSelection>{primitives}.first(staged.propsets.fields.size() + staged.arrays.fields.size() + staged.records.fields.size()),
            std::span<const TextFieldSelection>{selected}.first(count),
            std::span<const ObjectSpatialTarget>{spatial_targets}.first(input.spatial.size()),
            std::span<const ObjectHandle>{spawn_targets}.first(input.spawns.size()), variable_targets, input.dependencies.fields);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace

bool reverse_object_assignments(const PropsetBindings& propsets, const TextBindings& texts,
    const ObjectAssignmentEffects& input, ObjectAssignmentBatch& output, std::string& error, const TileBindings* tiles)
{
    return pack_object_assignments(propsets, texts, input, true, output, error, tiles);
}

bool forward_object_assignments(const PropsetBindings& propsets, const TextBindings& texts,
    const ObjectAssignmentEffects& input, ObjectAssignmentBatch& output, std::string& error, const TileBindings* tiles)
{
    return pack_object_assignments(propsets, texts, input, false, output, error, tiles);
}

bool capture_object_assignments(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    const PropsetVersions& primitive_versions, const ObjectFieldVersions& text_versions, std::span<const PropsetRequestedField> primitive_requests,
    std::span<const TextFieldSelection> text_requests, ObjectAssignmentBatch& output, std::string& error,
    std::span<const ObjectSpatialTarget> spatial_grants, std::span<const ObjectSpatialTarget> spatial_requests,
    std::span<const ObjectHandle> spawn_grants, std::span<const ObjectHandle> spawn_requests,
    std::span<const ScalarVariableTarget> variable_grants, std::span<const ScalarVariableTarget> variable_requests)
{
    ERRARE("[server/object-assignments] capture primitive ranges={} text selectors={}", primitive_requests.size(), text_requests.size());
    try {
        PreparedObjectAssignments::capture(runtime, strings, propsets, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, primitive_requests, text_requests, output, error, spatial_grants, spatial_requests, spawn_grants, spawn_requests, variable_grants, variable_requests);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_object_assignments(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions, const ObjectAssignmentBatch& input,
    PreparedObjectAssignments& output, std::string& error, AdmissionFailure* failure, std::span<const ObjectSpatialTarget> spatial_grants, std::span<const ObjectHandle> spawn_grants, std::span<const ScalarVariableTarget> variable_grants, std::span<const InventoryPlacementTarget> placement_grants, const TileBindings* tiles, std::span<const TileFieldTarget> tile_grants, std::span<const ObjectHandle> removed_objects, std::span<const PropsetGrantedField> array_grants, ObjectAssignmentOrigin origin, std::span<const PropsetGrantedField> record_grants)
{
    ERRARE("[server/object-assignments] prepare primitive ranges={} localized={} strrefs={}", input.propsets.fields.size(), input.localized.size(), input.strrefs.size());
    AdmissionFailure reason = AdmissionFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        PreparedObjectAssignments staged;
        staged.prepare(runtime, strings, propsets, texts, primitive_grants, text_grants, primitive_versions, text_versions, input, error, reason, spatial_grants, spawn_grants, variable_grants, placement_grants, tiles, tile_grants, removed_objects, array_grants, origin, record_grants);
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

bool PreparedObjectAssignments::publish_tiles(smalls::Runtime& runtime, ObjectFieldVersions& versions,
    ObjectAssignmentEffects& output) noexcept
{
    if (!tiles_.publish(runtime, versions)) { return false; }
    output = std::move(effects_);
    return true;
}

bool publish_object_assignments(smalls::Runtime& runtime, kernel::Strings& strings, PropsetVersions& primitives,
    ObjectFieldVersions& texts, PreparedObjectAssignments&& prepared, ObjectAssignmentEffects& output) noexcept
{
    if (!prepared.can_publish(runtime, strings, primitives, texts)) { return false; }
    if (prepared.tiles_.ready()) { return prepared.publish_tiles(runtime, texts, output); }
    if (!publish_object_fields(runtime, strings, std::move(prepared.native_))) { return false; }
    prepared.publish_counters(primitives, texts, output);
    return true;
}

bool apply_object_assignments(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions, const ObjectAssignmentBatch& input,
    ObjectAssignmentEffects& output, std::string& error, std::span<const ObjectSpatialTarget> spatial_grants, std::span<const ObjectHandle> spawn_grants, std::span<const ScalarVariableTarget> variable_grants, std::span<const InventoryPlacementTarget> placement_grants, const TileBindings* tiles, std::span<const TileFieldTarget> tile_grants)
{
    PreparedObjectAssignments prepared;
    if (!prepare_object_assignments(runtime, strings, propsets, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, input, prepared, error, nullptr, spatial_grants, spawn_grants, variable_grants, placement_grants, tiles, tile_grants)) { return false; }
    if (!publish_object_assignments(runtime, strings, primitive_versions, text_versions, std::move(prepared), output)) {
        error = error_with_context("Prepared object assignment receivers changed before publication");
        return false;
    }
    error.clear();
    return true;
}

} // namespace nw::server
