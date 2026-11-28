#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace nw::server {

constexpr uint32_t world_session_limit = 1024;

enum class Status : uint32_t { ok,
    invalid_input,
    wrong_world,
    invalid_session,
    stale_grant,
    forbidden,
    unknown_target,
    stale_revision,
    rejected,
    duplicate_conflict,
    expired_sequence,
    expired_history,
    capacity,
    committed_callback_failed,
    unavailable,
    expired_admission,
    used_admission
};

struct SessionState {
    uint64_t generation = 0;
};

// One owner thread and kernel service generation. Authentication epochs only;
// object identity/visibility belongs to the common ObjectHandle view grants.
struct World {
    uint64_t incarnation = 0;
    uint64_t service_generation = 0;
    std::vector<SessionState> sessions;
};

// Cold process singleton. Reject zero incarnation, capacity outside 1..1024,
// inactive services or an already initialized World. Allocation may throw;
// failure never publishes a partially initialized World.
bool initialize_world(World& world, uint64_t incarnation, uint32_t session_capacity);

// Owner-thread admission/revocation. Parallel outputs, 0..1024 rows; malformed
// capacity rejects before mutation. Otherwise each row independently advances
// its indexed epoch, rejecting stale worlds, invalid indices and exhaustion.
// Repeated indices advance in input order. No object lookup or allocation.
bool advance_session_generations(World& world, std::span<const uint32_t> sessions,
    std::span<Status> results);

const char* status_name(Status status) noexcept;

} // namespace nw::server
