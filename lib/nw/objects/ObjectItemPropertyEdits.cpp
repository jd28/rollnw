#include "ObjectItemPropertyEdits.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"
#include "ObjectManager.hpp"

#include <algorithm>
#include <utility>

namespace nw {
namespace {

bool same_item_property(const ItemProperty& lhs, const ItemProperty& rhs) noexcept
{
    return lhs.type == rhs.type && lhs.subtype == rhs.subtype
        && lhs.cost_table == rhs.cost_table && lhs.cost_value == rhs.cost_value
        && lhs.param_table == rhs.param_table && lhs.param_value == rhs.param_value
        && lhs.tag == rhs.tag;
}

bool same_item_properties(std::span<const ItemProperty> lhs, std::span<const ItemProperty> rhs) noexcept
{
    if (lhs.size() != rhs.size()) { return false; }
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (!same_item_property(lhs[i], rhs[i])) { return false; }
    }
    return true;
}

void validate_owners(std::span<const ObjectHandle> owners, FieldEditFailure& reason)
{
    require_with_context(owners.size() <= object_item_property_owners_limit,
        "Item property batch exceeds 16 owners");
    auto& objects = kernel::objects();
    for (size_t i = 0; i < owners.size(); ++i) {
        const auto owner = owners[i];
        ERRARE("[objects/item_properties] owner row={} handle={} type={}",
            i, owner.to_ull(), int(owner.type));
        reason = FieldEditFailure::unavailable;
        require_with_context(owner.type == ObjectType::item,
            "Item property target must be an Item");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(owners[j] != owner, "Duplicate item property owner");
        }
        reason = FieldEditFailure::target_changed;
        require_with_context(objects.valid(owner), "Stale or invalid item property owner");
    }
}

void validate_entries(std::span<const ItemProperty> entries, size_t& bytes, FieldEditFailure& reason)
{
    reason = FieldEditFailure::unavailable;
    require_with_context(entries.size() <= object_item_property_rows_limit,
        "Item property list exceeds 1024 entries");
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& row = entries[i];
        require_with_context(row.tag.size() <= object_item_property_tag_limit
                && row.tag.find('\0') == std::string::npos
                && string::valid_utf8(row.tag),
            "Invalid item property tag");
        const size_t entry_bytes = sizeof(ItemProperty) + row.tag.size();
        require_with_context(entry_bytes <= object_item_property_bytes_limit - bytes,
            "Item property staging exceeds 1 MiB");
        bytes += entry_bytes;
    }
}

} // namespace

PreparedObjectItemPropertyArrays::PreparedObjectItemPropertyArrays(PreparedObjectItemPropertyArrays&& other) noexcept
{
    *this = std::move(other);
}

PreparedObjectItemPropertyArrays& PreparedObjectItemPropertyArrays::operator=(PreparedObjectItemPropertyArrays&& other) noexcept
{
    if (this != &other) {
        rows_ = std::move(other.rows_);
        generation_ = std::exchange(other.generation_, 0);
        ready_ = std::exchange(other.ready_, false);
    }
    return *this;
}

bool capture_object_item_properties(std::span<const ObjectHandle> owners,
    std::span<Vector<ItemProperty>> output, std::string& error)
{
    ERRARE("[objects/item_properties] capture count={}", owners.size());
    try {
        require_with_context(owners.size() == output.size(),
            "Item property capture requires matching output span");
        FieldEditFailure reason = FieldEditFailure::unavailable;
        validate_owners(owners, reason);
        std::vector<Vector<ItemProperty>> staged(owners.size());
        size_t bytes = 0;
        const auto& components = kernel::objects().components();
        for (size_t i = 0; i < owners.size(); ++i) {
            if (const auto* state = components.find_item_properties(owners[i])) {
                validate_entries(state->entries, bytes, reason);
                staged[i] = state->entries;
            }
        }
        for (size_t i = 0; i < owners.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_object_item_properties(std::span<const ObjectItemPropertyAssignment> input,
    uint64_t service_generation, PreparedObjectItemPropertyArrays& output,
    std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/item_properties] prepare count={} generation={}", input.size(), service_generation);
    auto reason = FieldEditFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        require_with_context(service_generation && service_generation == kernel::services().generation(),
            "Stale item property service generation");
        require_with_context(input.size() <= object_item_property_owners_limit,
            "Item property batch exceeds 16 owners");
        std::array<ObjectHandle, object_item_property_owners_limit> owners{};
        for (size_t i = 0; i < input.size(); ++i) {
            owners[i] = input[i].owner;
        }
        validate_owners(std::span{owners}.first(input.size()), reason);
        PreparedObjectItemPropertyArrays staged;
        staged.rows_.reserve(input.size());
        size_t bytes = 0;
        const auto& components = kernel::objects().components();
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            validate_entries(row.expected, bytes, reason);
            validate_entries(row.desired, bytes, reason);
            const auto* state = components.find_item_properties(row.owner);
            const std::span<const ItemProperty> current = state
                ? std::span<const ItemProperty>{state->entries}
                : std::span<const ItemProperty>{};
            reason = FieldEditFailure::value_changed;
            require_with_context(same_item_properties(current, row.expected),
                "Item properties changed before preparation");
            reason = FieldEditFailure::unavailable;
            if (!same_item_properties(row.expected, row.desired)) {
                staged.rows_.push_back({row.owner, row.expected, row.desired});
            }
        }
        staged.generation_ = service_generation;
        staged.ready_ = true;
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = FieldEditFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool can_publish_object_item_properties(const PreparedObjectItemPropertyArrays& prepared) noexcept
{
    if (!prepared.ready_ || !prepared.generation_
        || prepared.generation_ != kernel::services().generation()) {
        return false;
    }
    const auto& objects = kernel::objects();
    const auto& components = objects.components();
    for (const auto& row : prepared.rows_) {
        if (row.owner.type != ObjectType::item || !objects.valid(row.owner)) {
            return false;
        }
        const auto* state = components.find_item_properties(row.owner);
        const std::span<const ItemProperty> current = state
            ? std::span<const ItemProperty>{state->entries}
            : std::span<const ItemProperty>{};
        if (!same_item_properties(current, row.expected)) {
            return false;
        }
    }
    return true;
}

void publish_object_item_properties_unchecked(PreparedObjectItemPropertyArrays&& prepared) noexcept
{
    prepared.ready_ = false;
    auto& components = kernel::objects().components();
    for (auto& row : prepared.rows_) {
        if (auto* state = components.find_item_properties(row.owner)) {
            state->entries = std::move(row.desired);
        } else if (!row.desired.empty()) {
            if (auto* created = components.get_or_create_item_properties(row.owner)) {
                created->entries = std::move(row.desired);
            }
        }
    }
    prepared.rows_.clear();
}

bool publish_object_item_properties(PreparedObjectItemPropertyArrays&& prepared) noexcept
{
    if (!can_publish_object_item_properties(prepared)) {
        prepared.ready_ = false;
        prepared.rows_.clear();
        return false;
    }
    publish_object_item_properties_unchecked(std::move(prepared));
    return true;
}

} // namespace nw
