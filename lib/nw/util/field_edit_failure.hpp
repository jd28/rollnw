#pragma once

#include <cstdint>

namespace nw {

// Facts from atomic native field preparation; callers choose retry/admission policy.
// Unclassified failures remain unavailable, never an inferred value conflict.
enum class FieldEditFailure : uint8_t { none,
    value_changed,
    target_changed,
    capacity,
    unavailable };

} // namespace nw
