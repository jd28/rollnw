#pragma once

namespace nw::test {

// Allows test fixtures whose SetUp() unconditionally shuts down and
// reinitializes kernel services to skip RestoreGameServices::OnTestEnd()
// between consecutive cases of the same TestSuite. RestoreGameServices
// always clears this flag and restores default game-mode services on
// OnTestSuiteEnd().
inline bool& game_services_restore_deferred() noexcept
{
    static bool deferred = false;
    return deferred;
}

inline void defer_game_services_restore(bool defer = true) noexcept
{
    game_services_restore_deferred() = defer;
}

} // namespace nw::test
