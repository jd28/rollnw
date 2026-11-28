#include "browser_catalogues.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <stdexcept>

namespace nw::toolset {
namespace {
using Phase = BrowserCataloguesPhase;
using namespace server;

bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserCatalogues& demand)
{
    return session.dependencies.world == demand.context.world && views.world == demand.context.world
        && session.generation == demand.catalog_generation && views.generation == demand.catalog_generation
        && session.directory == demand.session_directory;
}

const RuleCatalogueCache* current(const BrowserSession& session, const BrowserViews& views, const BrowserCatalogues& demand)
{
    if (session.phase != BrowserPhase::ready || !same_session(session, views, demand)) { return nullptr; }
    const auto* cache = browser_rule_catalogues(views, demand.manifest_request);
    return cache && cache->manifest().context == demand.context && cache->manifest().generation == demand.rules_generation
        ? cache
        : nullptr;
}

bool matches(const BrowserView& row, const BrowserCatalogues& demand)
{
    return row.kind == ViewKind::rule_catalogue_pages && row.manifest_request == demand.manifest_request
        && row.accepted.catalogue_generation == demand.rules_generation
        && row.accepted.manifest_subscription == demand.context.subscription;
}

bool release(const BrowserSession& session, BrowserViews& views, uint64_t now,
    const BrowserCatalogues& demand, std::string& error)
{
    if (!demand.page_request || !same_session(session, views, demand)) { return true; }
    const auto row = std::ranges::find(views.rows, demand.page_request, &BrowserView::request);
    if (row == views.rows.end()) { return true; }
    require_with_context(matches(*row, demand), "Catalogue page request no longer belongs to this demand");
    return close_browser_views(views, {&demand.page_request, 1}, now, error);
}

void lease(uint64_t then, uint64_t now)
{
    ERRARE("[client/catalogues] progress {} now {} limit {}", then, now, view_transfer_lease_ms);
    require_with_context(now >= then && now - then < view_transfer_lease_ms, "Catalogue acquisition timed out");
}

bool waiting(const BrowserViews& views)
{
    return !views.discovered || !views.outgoing.empty() || std::ranges::any_of(views.rows, [](const auto& row) {
        return row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving
            || (row.kind == ViewKind::rule_catalogue_pages && row.phase != BrowserViewPhase::empty);
    });
}
} // namespace

bool begin_browser_catalogues(const BrowserSession& session, BrowserViews& views,
    uint64_t manifest_request, std::span<const uint32_t> catalogues, uint64_t now,
    BrowserCatalogues& output, std::string& error)
{
    ERRARE("[client/catalogues] begin world {} manifest request {} catalogues {} limit {}",
        views.world, manifest_request, catalogues.size(), rule_catalogues_limit);
    error.clear();
    try {
        require_with_context(output.phase != Phase::reset_required, "Catalogue acquisition requires a connection reset");
        require_with_context(session.phase == BrowserPhase::ready && session.dependencies.world == views.world
                && session.generation == views.generation && views.discovered && (views.capabilities & read_rule_catalogues),
            "Catalogue session is not ready or capability is unavailable");
        const auto* cache = browser_rule_catalogues(views, manifest_request);
        require_with_context(cache && !catalogues.empty() && catalogues.size() <= rule_catalogues_limit,
            "Catalogue acquisition requires a live manifest and 1..16 IDs");
        for (size_t i = 0; i < catalogues.size(); ++i) {
            const auto id = catalogues[i];
            ERRARE("[client/catalogues] selection {} ID {} available {}", i, id, cache->manifest().catalogues.size());
            require_with_context(id && id <= cache->manifest().catalogues.size(), "Unknown catalogue ID");
            require_with_context(std::find(catalogues.begin(), catalogues.begin() + i, id) == catalogues.begin() + i,
                "Repeated catalogue selection");
            require_with_context((uint8_t(cache->manifest().catalogues[id - 1].clients) & uint8_t(smalls::PropsetClient::toolset)) != 0,
                "Catalogue does not declare a toolset audience");
        }
        BrowserCatalogues next{.phase = Phase::loading,
            .session_directory = session.directory,
            .catalog_generation = session.generation,
            .manifest_request = manifest_request,
            .rules_generation = cache->manifest().generation,
            .context = cache->manifest().context,
            .catalogues = {catalogues.begin(), catalogues.end()},
            .progress_ms = now};
        if (!cancel_browser_catalogues(session, views, now, output, error)) { return false; }
        static_assert(std::is_nothrow_move_assignable_v<BrowserCatalogues>);
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

const RuleCatalogueCache* browser_catalogues(const BrowserSession& session,
    const BrowserViews& views, const BrowserCatalogues& demand)
{
    if (demand.phase != Phase::ready || demand.catalogues.empty()) { return nullptr; }
    const auto* cache = current(session, views, demand);
    return cache && std::ranges::all_of(demand.catalogues, [&](auto id) { return cache->complete(id); }) ? cache : nullptr;
}

bool build_browser_catalogue_propsets(const BrowserSession& session, const BrowserViews& views,
    const BrowserCatalogues& demand, uint64_t request, PropsetBaseline& output, std::string& error)
{
    ERRARE("[client/catalogues] join world {} generation {} manifest {} propset request {}",
        demand.context.world, demand.rules_generation, demand.manifest_request, request);
    error.clear();
    try {
        const auto* cache = browser_catalogues(session, views, demand);
        require_with_context(cache, "Propset catalogue join requires a current complete catalogue demand");
        PropsetBaseline staged;
        if (!build_browser_propset_values(views, request, staged, error)) { return false; }
        ERRARE("[client/catalogues] state world {} schema generation {} rules generation {} expected world {} rules generation {}",
            staged.world, staged.generation, staged.catalogue_generation, cache->manifest().context.world, cache->manifest().generation);
        require_with_context(staged.world == cache->manifest().context.world && staged.catalogue_generation
                && staged.catalogue_generation == cache->manifest().generation,
            "Propset and catalogue rules generations do not match");
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserCataloguesPhase advance_browser_catalogues(BrowserSession& session, BrowserViews& views,
    uint64_t now, BrowserCatalogues& output)
{
    if (output.phase != Phase::loading && output.phase != Phase::ready) { return output.phase; }
    ERRARE("[client/catalogues] advance world {} rules generation {} manifest {} page request {} cursor {}/{}",
        output.context.world, output.rules_generation, output.manifest_request, output.page_request, output.next_catalogue, output.next_page);
    std::string error;
    try {
        const auto* cache = current(session, views, output);
        require_with_context(cache, "Catalogue session or manifest was closed or replaced");
        if (output.phase == Phase::ready) {
            require_with_context(browser_catalogues(session, views, output), "Acquired catalogues are no longer complete");
            return output.phase;
        }
        if (output.page_request) {
            const auto row = std::ranges::find(views.rows, output.page_request, &BrowserView::request);
            if (row == views.rows.end()) {
                require_with_context(output.next_catalogue < output.catalogues.size() && output.next_page
                        && cache->contains(output.catalogues[output.next_catalogue], output.next_page - 1),
                    "Catalogue page closed before installation");
                output.page_request = 0;
                output.progress_ms = now;
            } else {
                require_with_context(matches(*row, output) && !row->cancelled, "Catalogue page interest was replaced or cancelled");
                lease(row->progress_ms, now);
                if (row->phase == BrowserViewPhase::ready) {
                    if (!views.outgoing.empty()) { return output.phase; }
                    if (!install_browser_views(views, {&output.page_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
                } else if (row->phase == BrowserViewPhase::live) {
                    if (!views.outgoing.empty()) { return output.phase; }
                    if (!close_browser_views(views, {&output.page_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
                } else {
                    require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving
                            || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::closing,
                        "Catalogue page interest was rejected or invalidated");
                }
                return output.phase;
            }
        }
        while (output.next_catalogue < output.catalogues.size()) {
            const auto id = output.catalogues[output.next_catalogue];
            const auto total = cache->manifest().catalogues[id - 1].total;
            const auto pages = std::max(1u, (total + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit);
            for (; output.next_page < pages; ++output.next_page) {
                if (cache->contains(id, output.next_page)) { continue; }
                lease(output.progress_ms, now);
                if (waiting(views)) { return output.phase; }
                require_with_context(views.capabilities & read_rule_catalogues, "Catalogue capability was withdrawn");
                const RuleCatalogueRequest selected{output.context.world, output.rules_generation, id, output.next_page};
                if (!open_browser_rule_catalogue_pages(session, views, output.manifest_request, {&selected, 1}, now, output.page_request, error)) {
                    throw std::runtime_error(error_with_context(error));
                }
                ++output.next_page;
                output.progress_ms = now;
                return output.phase;
            }
            ++output.next_catalogue;
            output.next_page = 0;
        }
        require_with_context(std::ranges::all_of(output.catalogues, [&](auto id) { return cache->complete(id); }),
            "Catalogue traversal ended with missing pages");
        output.phase = Phase::ready;
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        bool reset = false;
        try {
            reset = !release(session, views, now, output, error);
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return output.phase;
}

bool cancel_browser_catalogues(const BrowserSession& session, BrowserViews& views,
    uint64_t now, BrowserCatalogues& output, std::string& error)
{
    ERRARE("[client/catalogues] cancel world {} manifest {} page request {}", output.context.world, output.manifest_request, output.page_request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Catalogue acquisition requires a connection reset");
        if (!release(session, views, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
