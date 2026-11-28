#include "ObjectItemVisualEdits.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"
#include "ObjectComponentSystem.hpp"
#include "ObjectManager.hpp"

#include <algorithm>
#include <utility>

namespace nw {
namespace {

bool valid_slot(ObjectItemVisualField field, uint8_t slot) noexcept
{
    switch (field) {
    case ObjectItemVisualField::model_color:
        return slot < ObjectItemVisualState::model_color_count;
    case ObjectItemVisualField::model_part:
        return slot < ObjectItemVisualState::model_part_count;
    case ObjectItemVisualField::part_color:
        return slot < ObjectItemVisualState::part_color_count;
    }
    return false;
}

bool valid_value(ObjectItemVisualField field, uint16_t value) noexcept
{
    switch (field) {
    case ObjectItemVisualField::model_color:
    case ObjectItemVisualField::part_color:
        return value <= UINT8_MAX;
    case ObjectItemVisualField::model_part:
        return true;
    }
    return false;
}

uint16_t read_slot(const ObjectItemVisualState& visuals, ObjectItemVisualField field, uint8_t slot) noexcept
{
    switch (field) {
    case ObjectItemVisualField::model_color:
        return visuals.model_colors[slot];
    case ObjectItemVisualField::model_part:
        return visuals.model_parts[slot];
    case ObjectItemVisualField::part_color:
        return visuals.part_colors[slot];
    }
    return 0;
}

void write_slot(ObjectItemVisualState& visuals, ObjectItemVisualField field, uint8_t slot, uint16_t value) noexcept
{
    switch (field) {
    case ObjectItemVisualField::model_color:
        visuals.model_colors[slot] = static_cast<uint8_t>(value);
        return;
    case ObjectItemVisualField::model_part:
        visuals.model_parts[slot] = value;
        return;
    case ObjectItemVisualField::part_color:
        visuals.part_colors[slot] = static_cast<uint8_t>(value);
        return;
    }
}

void check_targets(std::span<const ObjectItemVisualTarget> targets, FieldEditFailure& reason)
{
    reason = FieldEditFailure::unavailable;
    require_with_context(targets.size() <= object_item_visual_slots_limit, "Item visual fields exceed 128 slots");
    std::array<ObjectHandle, object_item_visual_owners_limit> owners{};
    size_t count = 0;
    for (size_t i = 0; i < targets.size(); ++i) {
        const auto target = targets[i];
        ERRARE("[objects/item_visuals] row={} owner={} field={} slot={}",
            i, target.owner.to_ull(), int(target.field), int(target.slot));
        reason = FieldEditFailure::unavailable;
        require_with_context(valid_slot(target.field, target.slot), "Invalid item visual field or slot");
        require_with_context(std::ranges::find(targets.first(i), target) == targets.first(i).end(),
            "Duplicate item visual slot");
        const auto used = std::span{owners}.first(count);
        if (std::ranges::find(used, target.owner) == used.end()) {
            require_with_context(count < owners.size(), "Item visual fields exceed 16 owners");
            owners[count++] = target.owner;
        }
        reason = FieldEditFailure::target_changed;
        require_with_context(target.owner.type == ObjectType::item && kernel::objects().valid(target.owner),
            "Invalid item visual owner");
        require_with_context(kernel::objects().components().find_item_visuals(target.owner) != nullptr,
            "Missing item visual component");
    }
}

} // namespace

PreparedObjectItemVisualFields::PreparedObjectItemVisualFields(PreparedObjectItemVisualFields&& other) noexcept
{
    *this = std::move(other);
}

PreparedObjectItemVisualFields& PreparedObjectItemVisualFields::operator=(PreparedObjectItemVisualFields&& other) noexcept
{
    if (this != &other) {
        rows_ = other.rows_;
        count_ = std::exchange(other.count_, 0);
        generation_ = std::exchange(other.generation_, 0);
    }
    return *this;
}

bool capture_object_item_visual_fields(std::span<const ObjectItemVisualTarget> input,
    std::span<ObjectItemVisualAssignment> output, std::string& error)
{
    ERRARE("[objects/item_visuals] capture count={}", input.size());
    try {
        require_with_context(input.size() == output.size(), "Item visual capture requires matching output span");
        FieldEditFailure reason = FieldEditFailure::unavailable;
        check_targets(input, reason);
        std::array<ObjectItemVisualAssignment, object_item_visual_slots_limit> staged{};
        auto& components = kernel::objects().components();
        for (size_t i = 0; i < input.size(); ++i) {
            const auto target = input[i];
            const auto* visuals = components.find_item_visuals(target.owner);
            const uint16_t value = read_slot(*visuals, target.field, target.slot);
            staged[i] = {target, value, value};
        }
        std::copy_n(staged.begin(), input.size(), output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_object_item_visual_fields(std::span<const ObjectItemVisualAssignment> input,
    uint64_t service_generation, PreparedObjectItemVisualFields& output,
    std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/item_visuals] prepare count={} generation={}", input.size(), service_generation);
    auto reason = FieldEditFailure::unavailable;
    try {
        require_with_context(service_generation && service_generation == kernel::services().generation(),
            "Stale item visual service generation");
        require_with_context(input.size() <= object_item_visual_slots_limit, "Item visual fields exceed 128 slots");
        std::array<ObjectItemVisualTarget, object_item_visual_slots_limit> targets{};
        for (size_t i = 0; i < input.size(); ++i) {
            targets[i] = input[i].target;
        }
        check_targets(std::span{targets}.first(input.size()), reason);
        PreparedObjectItemVisualFields staged;
        auto& components = kernel::objects().components();
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[objects/item_visuals] prepare row={} owner={} field={} slot={} expected={} desired={}",
                i, row.target.owner.to_ull(), int(row.target.field), int(row.target.slot),
                row.expected, row.desired);
            reason = FieldEditFailure::unavailable;
            require_with_context(valid_value(row.target.field, row.expected)
                    && valid_value(row.target.field, row.desired),
                "Invalid item visual assignment value");
            const auto* visuals = components.find_item_visuals(row.target.owner);
            const uint16_t current = read_slot(*visuals, row.target.field, row.target.slot);
            reason = FieldEditFailure::value_changed;
            require_with_context(current == row.expected, "Item visual value changed before preparation");
            staged.rows_[i] = row;
        }
        staged.count_ = input.size();
        staged.generation_ = service_generation;
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = reason; }
        return false;
    }
}

bool PreparedObjectItemVisualFields::can_publish() const noexcept
{
    if (!ready() || generation_ != kernel::services().generation()) { return false; }
    auto& objects = kernel::objects();
    auto& components = objects.components();
    for (size_t i = 0; i < count_; ++i) {
        const auto& row = rows_[i];
        if (row.target.owner.type != ObjectType::item || !objects.valid(row.target.owner)) { return false; }
        const auto* visuals = components.find_item_visuals(row.target.owner);
        if (!visuals || read_slot(*visuals, row.target.field, row.target.slot) != row.expected) { return false; }
    }
    return true;
}

void PreparedObjectItemVisualFields::publish_unchecked() noexcept
{
    auto& components = kernel::objects().components();
    for (size_t i = 0; i < count_; ++i) {
        const auto& row = rows_[i];
        write_slot(*components.find_item_visuals(row.target.owner), row.target.field, row.target.slot, row.desired);
    }
    generation_ = 0;
    count_ = 0;
}

bool publish_object_item_visual_fields(PreparedObjectItemVisualFields&& prepared) noexcept
{
    if (!prepared.can_publish()) { return false; }
    prepared.publish_unchecked();
    return true;
}

} // namespace nw
