#pragma once

#include "../util/field_edit_failure.hpp"
#include "Area.hpp"

#include <span>
#include <string>
#include <vector>

namespace nw {

// Trusted native storage selectors, not wire IDs or profile validation policy.
enum class AreaTileField : uint8_t { id,
    height,
    orientation,
    animloop1,
    animloop2,
    animloop3,
    mainlight1,
    mainlight2,
    srclight1,
    srclight2,
    liquid,
    invalid };
constexpr size_t area_tile_field_count = static_cast<size_t>(AreaTileField::invalid);
constexpr bool area_tile_byte_field(AreaTileField field) noexcept
{
    return field >= AreaTileField::animloop1 && field <= AreaTileField::srclight2;
}
struct AreaTileFieldTarget {
    ObjectHandle owner{};
    uint32_t tile = 0;
    AreaTileField field = AreaTileField::invalid;
    auto operator<=>(const AreaTileFieldTarget&) const = default;
};
struct AreaTileFieldAssignment {
    AreaTileFieldTarget target;
    int32_t expected = 0, desired = 0;
    bool operator==(const AreaTileFieldAssignment&) const = default;
};
struct AreaTileFieldRow {
    ObjectHandle owner{};
    uint32_t tile = 0;
    AreaTile before, after;
};
constexpr size_t area_tile_fields_limit = 16384;
constexpr size_t area_tile_field_owners_limit = 16;

// Sorted unique targets, <=16384 fields / <=16 owners. Matching output capacity;
// expected == desired in input order. Any failure preserves the whole output.
// Native ranges only: this provides neither profile policy nor authority.
bool capture_area_tile_fields(std::span<const AreaTileFieldTarget> input,
    std::span<AreaTileFieldAssignment> output, std::string& error);

// Owner-thread exclusive prepare/commit/publish interval. Candidate complete
// rows are owned for profile validation. No native pointers survive preparation.
// Publication rechecks touched rows and grid identity, allocates nothing and
// consumes the token. Do not commit durably without the surrounding admission
// coordinator enforcing that exclusive interval and all profile policy.
class PreparedAreaTileFields {
public:
    PreparedAreaTileFields() = default;
    PreparedAreaTileFields(const PreparedAreaTileFields&) = delete;
    PreparedAreaTileFields& operator=(const PreparedAreaTileFields&) = delete;
    PreparedAreaTileFields(PreparedAreaTileFields&& other) noexcept;
    PreparedAreaTileFields& operator=(PreparedAreaTileFields&& other) noexcept;
    bool ready() const noexcept { return generation_ != 0; }
    std::span<const AreaTileFieldRow> rows() const noexcept { return rows_; }

private:
    struct Owner {
        ObjectHandle handle;
        int32_t width, height;
        Resref tileset;
        size_t first, count;
    };
    friend bool prepare_area_tile_fields(std::span<const AreaTileFieldAssignment>, uint64_t,
        PreparedAreaTileFields&, std::string&, FieldEditFailure*);
    friend bool publish_area_tile_fields(PreparedAreaTileFields&&) noexcept;
    std::vector<Owner> owners_;
    std::vector<AreaTileFieldRow> rows_;
    uint64_t generation_ = 0;
};

bool prepare_area_tile_fields(std::span<const AreaTileFieldAssignment> input,
    uint64_t service_generation, PreparedAreaTileFields& output, std::string& error,
    FieldEditFailure* failure = nullptr);
bool publish_area_tile_fields(PreparedAreaTileFields&& prepared) noexcept;

} // namespace nw
