#pragma once

#include "../util/field_edit_failure.hpp"

#include <cstdint>

namespace nw::server {

// Admission policy, independent of diagnostic wording. Only rejected/conflict
// consume a request via a durable rejection receipt. Unavailable includes
// unclassified/internal failures and must never be treated as a semantic reject.
enum class AdmissionFailure : uint8_t {
    none,
    rejected,
    conflict,
    capacity,
    unavailable,
};

constexpr AdmissionFailure classify_field_edit_failure(FieldEditFailure failure) noexcept
{
    switch (failure) {
    case FieldEditFailure::none:
        return AdmissionFailure::none;
    case FieldEditFailure::target_changed:
    case FieldEditFailure::value_changed:
        return AdmissionFailure::conflict;
    case FieldEditFailure::capacity:
        return AdmissionFailure::capacity;
    case FieldEditFailure::unavailable:
        return AdmissionFailure::unavailable;
    }
    return AdmissionFailure::unavailable;
}

} // namespace nw::server
