#include "world.hpp"

#include "../kernel/Kernel.hpp"

namespace nw::server {

bool initialize_world(World& world, uint64_t incarnation, uint32_t session_capacity)
{
    if (!incarnation || !session_capacity || session_capacity > world_session_limit
        || kernel::services().mode() != kernel::ServiceMode::game
        || !kernel::services().generation() || world.incarnation) { return false; }
    World staged;
    staged.incarnation = incarnation;
    staged.service_generation = kernel::services().generation();
    staged.sessions.resize(session_capacity);
    world = std::move(staged);
    return true;
}

bool advance_session_generations(World& world, std::span<const uint32_t> sessions,
    std::span<Status> results)
{
    if (sessions.size() != results.size() || sessions.size() > world_session_limit) { return false; }
    for (size_t i = 0; i < sessions.size(); ++i) {
        if (!world.incarnation || kernel::services().mode() != kernel::ServiceMode::game
            || world.service_generation != kernel::services().generation()) {
            results[i] = Status::wrong_world;
        } else if (sessions[i] >= world.sessions.size()) {
            results[i] = Status::invalid_session;
        } else if (world.sessions[sessions[i]].generation == UINT64_MAX) {
            results[i] = Status::capacity;
        } else {
            ++world.sessions[sessions[i]].generation;
            results[i] = Status::ok;
        }
    }
    return true;
}

const char* status_name(Status status) noexcept
{
    switch (status) {
    case Status::ok:
        return "ok";
    case Status::invalid_input:
        return "invalid_input";
    case Status::wrong_world:
        return "wrong_world";
    case Status::invalid_session:
        return "invalid_session";
    case Status::stale_grant:
        return "stale_grant";
    case Status::forbidden:
        return "forbidden";
    case Status::unknown_target:
        return "unknown_target";
    case Status::stale_revision:
        return "stale_revision";
    case Status::rejected:
        return "rejected";
    case Status::duplicate_conflict:
        return "duplicate_conflict";
    case Status::expired_sequence:
        return "expired_sequence";
    case Status::expired_history:
        return "expired_history";
    case Status::capacity:
        return "capacity";
    case Status::committed_callback_failed:
        return "committed_callback_failed";
    case Status::unavailable:
        return "unavailable";
    case Status::expired_admission:
        return "expired_admission";
    case Status::used_admission:
        return "used_admission";
    }
    return "invalid_status";
}

const char* run_mode_name(RunMode mode) noexcept
{
    switch (mode) {
    case RunMode::edit_workspace:
        return "edit";
    case RunMode::live_game:
        return "live";
    case RunMode::preview_game:
        return "preview";
    }
    return "invalid_mode";
}

uint32_t run_mode_session_limit(RunMode mode) noexcept
{
    switch (mode) {
    case RunMode::edit_workspace:
    case RunMode::preview_game:
        return edit_session_limit;
    case RunMode::live_game:
        return live_session_limit;
    }
    return 0;
}

} // namespace nw::server
