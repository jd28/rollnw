#pragma once

#include "../util/field_edit_failure.hpp"
#include "ObjectComponentSystem.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace nw::smalls {
struct Runtime;
}

namespace nw {

inline constexpr size_t object_item_property_owners_limit = 16;
inline constexpr size_t object_item_property_rows_limit = 1024;
inline constexpr size_t object_item_property_tag_limit = 256;
inline constexpr size_t object_item_property_bytes_limit = 1024 * 1024;

struct ObjectItemPropertyAssignment {
    ObjectHandle owner{};
    Vector<ItemProperty> expected;
    Vector<ItemProperty> desired;
};

// Exclusive prepared native ObjectItemPropertyState replacement token.
// Destruction never touches native objects; publish consumes the token once.
class PreparedObjectItemPropertyArrays {
public:
    PreparedObjectItemPropertyArrays() = default;
    PreparedObjectItemPropertyArrays(const PreparedObjectItemPropertyArrays&) = delete;
    PreparedObjectItemPropertyArrays& operator=(const PreparedObjectItemPropertyArrays&) = delete;
    PreparedObjectItemPropertyArrays(PreparedObjectItemPropertyArrays&& other) noexcept;
    PreparedObjectItemPropertyArrays& operator=(PreparedObjectItemPropertyArrays&& other) noexcept;

    [[nodiscard]] bool ready() const noexcept { return ready_; }

private:
    friend bool prepare_object_item_properties(std::span<const ObjectItemPropertyAssignment>,
        uint64_t, PreparedObjectItemPropertyArrays&, std::string&, FieldEditFailure*);
    friend bool can_publish_object_item_properties(const PreparedObjectItemPropertyArrays&) noexcept;
    friend void publish_object_item_properties_unchecked(PreparedObjectItemPropertyArrays&&) noexcept;
    friend bool publish_object_item_properties(PreparedObjectItemPropertyArrays&&) noexcept;
    friend struct nw::smalls::Runtime;

    struct Row {
        ObjectHandle owner{};
        Vector<ItemProperty> expected;
        Vector<ItemProperty> desired;
    };

    std::vector<Row> rows_;
    uint64_t generation_ = 0;
    bool ready_ = false;
};

bool capture_object_item_properties(std::span<const ObjectHandle> owners,
    std::span<Vector<ItemProperty>> output, std::string& error);
bool prepare_object_item_properties(std::span<const ObjectItemPropertyAssignment> input,
    uint64_t service_generation, PreparedObjectItemPropertyArrays& output,
    std::string& error, FieldEditFailure* failure = nullptr);
bool can_publish_object_item_properties(const PreparedObjectItemPropertyArrays& prepared) noexcept;
void publish_object_item_properties_unchecked(PreparedObjectItemPropertyArrays&& prepared) noexcept;
bool publish_object_item_properties(PreparedObjectItemPropertyArrays&& prepared) noexcept;

} // namespace nw
