#pragma once

#include "../i18n/Language.hpp"
#include "propset_views.hpp"

namespace nw::smalls {

constexpr size_t profile_catalogue_bytes_limit = 1024 * 1024;

// Resolved declarations over ordinary profile values, not a network schema.
// source indexes the separately rooted Value batch; fields index its reflected
// record definition, with the unique integer key first. Metadata owns its text.
struct ProfileCatalogueExport {
    std::string name;
    uint32_t source = 0;
    std::vector<uint32_t> fields;
    PropsetClient clients = PropsetClient::shared;
    LanguageID language = LanguageID::invalid;
    bool operator==(const ProfileCatalogueExport&) const = default;
};

} // namespace nw::smalls
