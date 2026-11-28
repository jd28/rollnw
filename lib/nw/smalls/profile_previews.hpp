#pragma once

#include "../objects/ObjectHandle.hpp"
#include "../resources/assets.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::smalls {

constexpr size_t profile_preview_owner_limit = 16;
constexpr size_t profile_preview_resource_limit = 16;
constexpr size_t profile_preview_bytes_limit = 1024 * 1024;

// Ordered prefix of profile-selected child preview sources. No native children
// are allocated by selection. Resource names use the existing kernel interner;
// other values are owned. Empty names retain unavailable rows in source order.
struct ProfilePreviewResources {
    uint32_t total = 0;
    std::vector<Resource> resources;
    std::string diagnostic;
    bool operator==(const ProfilePreviewResources&) const = default;
};

struct ProfilePreviewObject {
    Resource resource;
    ObjectHandle object{}; // Invalid preserves an unavailable source row.
    std::string diagnostic;
    bool operator==(const ProfilePreviewObject&) const = default;
};

// Call-scoped immutable host context. Rows/text remain borrowed until capture
// returns; providers receive owned VM values. This is not a client read grant.
struct ProfilePreviewContext {
    bool prepared = false;
    uint32_t total = 0;
    std::span<const ProfilePreviewObject> rows;
    std::string_view diagnostic;
    bool operator==(const ProfilePreviewContext& other) const
    {
        return prepared == other.prepared && total == other.total && diagnostic == other.diagnostic
            && std::equal(rows.begin(), rows.end(), other.rows.begin(), other.rows.end());
    }
};

} // namespace nw::smalls
