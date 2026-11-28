#include "browser_module_presentation.hpp"

#include <algorithm>
#include <stdexcept>

namespace nw::toolset {
namespace {
static_assert(std::is_nothrow_move_assignable_v<BrowserModulePresentation>);
void require(bool value, const std::string& error)
{
    if (!value) { throw std::runtime_error(error); }
}
const BrowserView* find(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    return request && row != views.rows.end() && row->kind == server::ViewKind::module ? &*row : nullptr;
}
bool current(const BrowserSession& session, const BrowserViews& views)
{
    return session.phase == BrowserPhase::ready && views.discovered && views.world
        && session.dependencies.world == views.world && session.generation == views.generation;
}
} // namespace

bool build_browser_module_presentations(const BrowserSession& session, const BrowserViews& views,
    std::span<const uint64_t> requests, std::span<BrowserModulePresentation> output, std::string& error)
{
    error.clear();
    try {
        require(requests.size() <= 2 && requests.size() == output.size(), "Invalid module presentation capacity");
        if (requests.empty()) { return true; }
        require(current(session, views), "Module presentation session is not current");
        std::string manifest;
        require(server::encode_module_dependencies(std::span{&session.dependencies, 1}, std::span{&manifest, 1}),
            "Invalid module presentation dependencies");
        std::array<BrowserModulePresentation, 2> staged;
        for (size_t i = 0; i < requests.size(); ++i) {
            require(std::find(requests.begin(), requests.begin() + i, requests[i]) == requests.begin() + i,
                "Repeated module presentation request");
            const auto* row = find(views, requests[i]);
            require(row && (row->phase == BrowserViewPhase::ready || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live),
                "Module view is not ready for presentation");
            const auto* snapshot = std::get_if<server::ModuleViewSnapshot>(&row->snapshot);
            require(snapshot && snapshot->context == row->accepted.key.context && snapshot->context.world == views.world
                    && snapshot->view.selection.object == row->accepted.module && snapshot->view.selection.language == row->language,
                "Module presentation identity/language mismatch");
            require(server::validate_module_views(std::span{snapshot, 1}, error), error);
            auto& next = staged[i];
            require(build_inspection_details(std::span{&snapshot->view, 1}, std::span{&next.details, 1}, error), error);
            next.request = requests[i];
            next.catalog_generation = session.generation;
            next.context = snapshot->context;
            next.session_directory = session.directory;
            next.language = row->language;
            next.name = snapshot->name;
            next.summary = {true, session.dependencies.haks, {}};
            next.tlk = session.dependencies.tlk;
        }
        std::move(staged.begin(), staged.begin() + requests.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool install_browser_module_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, BrowserModulePresentation& output, uint64_t now, std::string& error)
{
    error.clear();
    bool handoff = false;
    try {
        const auto* row = find(views, request);
        require(current(session, views) && row && row->phase == BrowserViewPhase::ready
                && now >= row->progress_ms && now - row->progress_ms < server::view_transfer_lease_ms,
            "Module presentation is not ready for installation");
        if (!views.outgoing.empty()) { return false; }
        BrowserModulePresentation next;
        require(build_browser_module_presentations(session, views, std::span{&request, 1}, std::span{&next, 1}, error), error);
        handoff = true;
        output = std::move(next);
        require(install_browser_views(views, std::span{&request, 1}, now, error), error);
        return true;
    } catch (const std::exception& ex) {
        if (handoff) { output = {}; }
        error = ex.what();
        return false;
    }
}

bool browser_module_presentation_current(const BrowserSession& session, const BrowserViews& views,
    const BrowserModulePresentation& output)
{
    const auto* row = find(views, output.request);
    return current(session, views) && session.generation == output.catalog_generation
        && session.directory == output.session_directory && row && !row->cancelled
        && (row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live)
        && row->accepted.key.context == output.context && row->accepted.module == output.details.object
        && row->language == output.language;
}

bool reconcile_browser_module_presentation(const BrowserSession& session, const BrowserViews& views,
    BrowserModulePresentation& output)
{
    if (!output.request || browser_module_presentation_current(session, views, output)) { return false; }
    output = {};
    return true;
}

bool close_browser_module_presentation(BrowserViews& views, BrowserModulePresentation& output,
    uint64_t now, std::string& error)
{
    std::array<uint64_t, 2> requests{};
    size_t count = 0;
    for (const auto& row : std::span{views.rows}.subspan(6, 2)) {
        if (row.phase != BrowserViewPhase::empty) { requests[count++] = row.request; }
    }
    output = {};
    return close_browser_views(views, std::span{requests}.first(count), now, error);
}

} // namespace nw::toolset
