#include "browser_metadata.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <stdexcept>
#include <type_traits>

namespace nw::toolset {
namespace {
using namespace server;
using Phase = BrowserMetadataPhase;
constexpr std::array kinds{ViewKind::propset_manifest, ViewKind::rule_catalogue_manifest};
constexpr std::array<uint32_t, 2> capabilities{read_propset_views, read_rule_catalogues};
constexpr uint32_t metadata_capabilities = read_propset_views | read_rule_catalogues;

void lease(uint64_t progress, uint64_t now)
{
    require_with_context(now >= progress && now - progress < view_transfer_lease_ms,
        "Server metadata timed out or its clock moved backwards");
}

const BrowserView& row(const BrowserViews& views, const BrowserMetadata& state, size_t index)
{
    const auto found = std::ranges::find(views.rows, state.requests[index], &BrowserView::request);
    require_with_context(state.requests[index] && found != views.rows.end()
            && found->kind == kinds[index] && !found->cancelled,
        "Server metadata interest was removed or replaced");
    return *found;
}

void live(const BrowserViews& views, const BrowserMetadata& state, size_t index)
{
    const auto& current = row(views, state, index);
    require_with_context(current.phase == BrowserViewPhase::live
            && current.accepted.key == state.installed[index],
        "Server metadata interest is no longer live at its installed identity");
    if (index == 0) {
        const auto* value = browser_information(views, state.requests[index]);
        require_with_context(value && value->generation == state.generations[index],
            "Server information manifest was replaced or invalidated");
    } else {
        const auto* value = browser_rule_catalogues(views, state.requests[index]);
        require_with_context(value && value->manifest().generation == state.generations[index],
            "Server rule manifest was replaced or invalidated");
    }
}
} // namespace

bool begin_browser_metadata(BrowserSession& session, BrowserViews& views,
    uint64_t now, BrowserMetadata& output, std::string& error)
{
    ERRARE("[client/metadata] begin world {} catalog {} phase {}", session.dependencies.world,
        session.generation, int(output.phase));
    error.clear();
    try {
        require_with_context(output.phase == Phase::idle && !session.directory.empty(),
            "Server metadata requires a fresh connection with session storage");
        BrowserMetadata next{.phase = Phase::discovering, .session_directory = session.directory, .world = session.dependencies.world, .catalog_generation = session.generation, .progress_ms = now};
        if (!enable_browser_views(session, views, now, error)) { return false; }
        next.discovery_request = views.discovery_request;
        static_assert(std::is_nothrow_move_assignable_v<BrowserMetadata>);
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserMetadataPhase advance_browser_metadata(BrowserSession& session, BrowserViews& views,
    uint64_t now, BrowserMetadata& output)
{
    if (output.phase == Phase::idle || output.phase == Phase::failed) { return output.phase; }
    ERRARE("[client/metadata] advance world {} catalog {} stage {} information {} rules {}",
        output.world, output.catalog_generation, output.next, output.requests[0], output.requests[1]);
    try {
        require_with_context(now >= output.progress_ms, "Server metadata clock moved backwards");
        require_with_context(session.phase == BrowserPhase::ready && session.directory == output.session_directory
                && session.dependencies.world == output.world && session.generation == output.catalog_generation
                && views.world == output.world && views.generation == output.catalog_generation
                && views.discovery_request == output.discovery_request,
            "Server metadata connection was closed or replaced");
        if (output.phase == Phase::discovering) {
            lease(output.progress_ms, now);
            if (!views.discovered) { return output.phase; }
            output.capabilities = views.capabilities & metadata_capabilities;
            output.progress_ms = now;
            output.phase = Phase::loading;
        }
        require_with_context(views.discovered && (views.capabilities & metadata_capabilities) == output.capabilities,
            "Server metadata capabilities changed; reconnect to refresh them");
        for (size_t index = 0; index < output.next; ++index) {
            if (output.requests[index]) { live(views, output, index); }
        }
        if (output.phase == Phase::ready) { return output.phase; }
        std::string error;
        while (output.next < kinds.size()) {
            const auto index = output.next;
            if (!(output.capabilities & capabilities[index])) {
                ++output.next;
                continue;
            }
            if (!output.requests[index]) {
                lease(output.progress_ms, now);
                if (!views.outgoing.empty() || std::ranges::any_of(views.rows, [](const auto& value) {
                        return value.phase == BrowserViewPhase::opening || value.phase == BrowserViewPhase::receiving;
                    })) { return output.phase; }
                const bool opened = index == 0
                    ? open_browser_information(session, views, now, output.requests[index], error)
                    : open_browser_rule_catalogues(session, views, now, output.requests[index], error);
                if (!opened) { throw std::runtime_error(error_with_context(error)); }
                output.progress_ms = now;
                return output.phase;
            }
            const auto& current = row(views, output, index);
            lease(current.progress_ms, now);
            if (current.phase == BrowserViewPhase::ready) {
                if (!views.outgoing.empty()) { return output.phase; }
                output.installed[index] = current.accepted.key;
                output.generations[index] = index == 0 ? current.accepted.propset_generation : current.accepted.catalogue_generation;
                if (!install_browser_views(views, {&output.requests[index], 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
                output.progress_ms = now;
                return output.phase;
            }
            if (current.phase != BrowserViewPhase::live) {
                require_with_context(current.phase == BrowserViewPhase::opening || current.phase == BrowserViewPhase::receiving
                        || current.phase == BrowserViewPhase::applying,
                    views.diagnostic.empty() ? "Server metadata was rejected or invalidated" : std::string_view{views.diagnostic});
                return output.phase;
            }
            live(views, output, index);
            ++output.next;
            output.progress_ms = now;
        }
        output.phase = Phase::ready;
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        output.phase = Phase::failed;
    }
    return output.phase;
}

} // namespace nw::toolset
