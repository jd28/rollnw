#pragma once

#include "../objects/ObjectHandle.hpp"

namespace nw::server {
struct Transport;
struct Connection;
namespace detail {
// Existing installed-scope predicate shared by edit routing and preview lifetime.
// Read visibility alone is not mutation authority; callers require host policy.
bool toolset_authoring_scope(const Transport&, const Connection&, ObjectHandle, bool placed = false);
} // namespace detail
} // namespace nw::server
