#pragma once

#include "../util/field_edit_failure.hpp"
#include "ObjectHandle.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace nw::smalls {
struct Runtime;
}

namespace nw {

enum class ObjectItemVisualField : uint8_t {
    model_color = 0,
    model_part = 1,
    part_color = 2,
};

struct ObjectItemVisualTarget {
    ObjectHandle owner{};
    ObjectItemVisualField field = ObjectItemVisualField::model_part;
    uint8_t slot = 0;
    bool operator==(const ObjectItemVisualTarget&) const = default;
    auto operator<=>(const ObjectItemVisualTarget&) const = default;
};

struct ObjectItemVisualAssignment {
    ObjectItemVisualTarget target;
    uint16_t expected = 0;
    uint16_t desired = 0;
    bool operator==(const ObjectItemVisualAssignment&) const = default;
};

constexpr size_t object_item_visual_slots_limit = 128;
constexpr size_t object_item_visual_owners_limit = 16;

// Native numeric source arrays only: no profile meaning, permission, history or
// persistence. <=128 distinct slots / <=16 existing Item owners with visual
// components, matching output span. Captured expected/desired are equal.
// Invalid targets or components preserve the entire output.
bool capture_object_item_visual_fields(std::span<const ObjectItemVisualTarget> input,
    std::span<ObjectItemVisualAssignment> output, std::string& error);

// Fixed owned values, no pointers into component storage. Preparation and
// publication share one exclusive owner-thread interval; no interleaved writers
// or service changes. Publication checks all owners, components and expectations
// before any write. A successful publish consumes the token, including an empty
// batch. Moving invalidates the source. No component creation or allocation
// during publication.
class PreparedObjectItemVisualFields {
public:
    PreparedObjectItemVisualFields() = default;
    PreparedObjectItemVisualFields(const PreparedObjectItemVisualFields&) = delete;
    PreparedObjectItemVisualFields& operator=(const PreparedObjectItemVisualFields&) = delete;
    PreparedObjectItemVisualFields(PreparedObjectItemVisualFields&& other) noexcept;
    PreparedObjectItemVisualFields& operator=(PreparedObjectItemVisualFields&& other) noexcept;
    bool ready() const noexcept { return generation_ != 0; }

private:
    friend class PreparedObjectFields;
    friend struct nw::smalls::Runtime;
    bool can_publish() const noexcept;
    void publish_unchecked() noexcept;
    friend bool prepare_object_item_visual_fields(std::span<const ObjectItemVisualAssignment>, uint64_t,
        PreparedObjectItemVisualFields&, std::string&, FieldEditFailure*);
    friend bool publish_object_item_visual_fields(PreparedObjectItemVisualFields&&) noexcept;
    std::array<ObjectItemVisualAssignment, object_item_visual_slots_limit> rows_{};
    size_t count_ = 0;
    uint64_t generation_ = 0;
};

// Color fields require uint8 values (0..255); model_part accepts full uint16.
// Same-output preparation is atomic; errors preserve an earlier prepared token
// and all live fields.
bool prepare_object_item_visual_fields(std::span<const ObjectItemVisualAssignment> input,
    uint64_t service_generation, PreparedObjectItemVisualFields& output,
    std::string& error, FieldEditFailure* failure = nullptr);
bool publish_object_item_visual_fields(PreparedObjectItemVisualFields&& prepared) noexcept;

} // namespace nw
