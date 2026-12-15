#include "browser_home.hpp"

#include "object_workbench_view.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <tuple>

namespace nw::toolset {
namespace {
using Phase = BrowserHomePhase;
bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserHome& home)
{
    const auto& root = home.presentation;
    return root.context.world == session.dependencies.world && root.context.world == views.world
        && root.catalog_generation == session.generation && root.catalog_generation == views.generation
        && root.session_directory == session.directory;
}
auto state_key(const BrowserHome& home, const ObjectWorkbenchViewState& widget)
{
    return std::tuple{home.phase, home.details.phase, home.details.text.phase, home.variables.phase,
        widget.object_details_publication, widget.object_variables_publication};
}
bool waiting(const BrowserViews& views)
{
    return browser_views_waiting(views, server::ViewKind::module);
}
void lease(uint64_t start, uint64_t now)
{
    ERRARE("[client/home] progress {} now {} limit {}", start, now, server::view_transfer_lease_ms);
    require_with_context(now >= start && now - start < server::view_transfer_lease_ms, "Home Module acquisition timed out");
}

bool release_home(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t now, BrowserHome& output, std::string& error, bool retain_details)
{
    ERRARE("[client/home] cancel world {} request {}", output.presentation.context.world, output.presentation.request);
    error.clear();
    std::string child_error;
    bool ok = cancel_browser_variables(session, views, widget, now, output.variables, error);
    const bool details_ok = retain_details
        ? suspend_browser_details(session, views, widget, workspace, now, output.details, child_error)
        : cancel_browser_details(session, views, widget, workspace, now, output.details, child_error);
    if (!details_ok) {
        if (error.empty()) { error = child_error; }
        ok = false;
    }
    try {
        const auto& root = output.presentation;
        if (root.request && same_session(session, views, output)) {
            const auto row = std::ranges::find(views.rows, root.request, &BrowserView::request);
            if (row != views.rows.end()) {
                require_with_context(row->kind == server::ViewKind::module && row->language == root.language
                        && (!root.context.subscription || row->accepted.key.context == root.context),
                    "Home cleanup request belongs to another consumer");
                // Children are released first. A root close also invalidates its
                // dependent interests through the existing transport lifecycle.
                if (!close_browser_views(views, {&root.request, 1}, now, child_error)) {
                    throw std::runtime_error(error_with_context(child_error));
                }
            }
        }
    } catch (const std::exception& ex) {
        if (error.empty()) { error = error_with_context(ex.what()); }
        ok = false;
    }
    if (ok) {
        auto retained = std::move(output.details);
        output = {};
        if (retained.phase == BrowserDetailsPhase::suspended) { output.details = std::move(retained); }
    } else {
        output.phase = Phase::reset_required;
        output.diagnostic = error;
    }
    return ok;
}

} // namespace

bool cancel_browser_home(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t now, BrowserHome& output, std::string& error)
{
    return release_home(session, views, widget, workspace, now, output, error, false);
}

bool advance_browser_home(BrowserSession& session, BrowserViews& views, const BrowserMetadata& metadata,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    std::span<const WorkbenchTitleBinding> titles, std::span<const WorkbenchTextBinding> text,
    uint64_t now, BrowserHome& output)
{
    // A service/tab change cannot repair a timed-out or foreign transport.
    if (output.phase == Phase::reset_required) { return false; }
    const auto before = state_key(output, widget);
    const auto* tab = workspace.active_tab();
    const bool selected = workspace.read_only && tab && tab->kind == WorkspaceTabKind::home;
    std::string error;
    if (output.phase != Phase::idle && (!selected || !same_session(session, views, output) || output.tab_id != tab->id || output.presentation.language != widget.toolset_language || output.service_generation != kernel::services().generation())) {
        if (!cancel_browser_home(session, views, widget, workspace, now, output, error)) { return true; }
    }
    if (!selected || output.phase == Phase::reset_required || output.phase == Phase::failed) { return before != state_key(output, widget); }
    if (output.phase == Phase::installed) {
        const auto row = std::ranges::find(views.rows, output.presentation.request, &BrowserView::request);
        if (row != views.rows.end() && row->phase == BrowserViewPhase::invalid) {
            if (!release_home(session, views, widget, workspace, now, output, error, row->resync_requested)) { return true; }
        }
    }
    ERRARE("[client/home] advance world {} request {} phase {}", session.dependencies.world,
        output.presentation.request, int(output.phase));
    try {
        if (output.phase == Phase::idle) {
            if (session.phase != BrowserPhase::ready || metadata.phase != BrowserMetadataPhase::ready) { return before != state_key(output, widget); }
            output.phase = Phase::loading;
            output.presentation = {.catalog_generation = session.generation,
                .context = {session.dependencies.world, 0, 0},
                .session_directory = session.directory,
                .language = widget.toolset_language};
            output.tab_id = tab->id;
            output.service_generation = kernel::services().generation();
            output.started_ms = now;
        }
        require_with_context(session.phase == BrowserPhase::ready && metadata.phase == BrowserMetadataPhase::ready,
            "Home session or metadata is unavailable");
        auto& root = output.presentation;
        if (output.phase == Phase::loading) {
            if (!root.request) {
                lease(output.started_ms, now);
                if (waiting(views)) { return before != state_key(output, widget); }
                if (!open_browser_module(session, views, root.language, now, root.request, error)) { throw std::runtime_error(error_with_context(error)); }
            } else {
                const auto row = std::ranges::find(views.rows, root.request, &BrowserView::request);
                require_with_context(row != views.rows.end() && row->kind == server::ViewKind::module && !row->cancelled
                        && row->language == root.language,
                    "Home Module request was replaced or cancelled");
                if (now < row->progress_ms || now - row->progress_ms >= server::view_transfer_lease_ms) {
                    output.phase = Phase::reset_required;
                }
                lease(row->progress_ms, now);
                if (row->phase == BrowserViewPhase::ready) {
                    if (!install_browser_module_presentation(session, views, root.request, root, now, error)
                        && !error.empty()) { throw std::runtime_error(error_with_context(error)); }
                } else if (row->phase == BrowserViewPhase::live) {
                    require_with_context(browser_module_presentation_current(session, views, root), "Home Module was not installed");
                    if (!begin_browser_module_details(session, views, root, widget, workspace,
                            metadata.requests[0], metadata.requests[1], titles, text, now, output.details, error)) {
                        throw std::runtime_error(error_with_context(error));
                    }
                    output.phase = Phase::installed;
                } else {
                    require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving
                            || row->phase == BrowserViewPhase::applying,
                        "Home Module was rejected or invalidated");
                }
            }
        }
        if (output.phase == Phase::installed) {
            require_with_context(browser_module_presentation_current(session, views, root), "Home Module is no longer current");
            const auto phase = advance_browser_module_details(session, views, root, widget, workspace, now, output.details);
            require_with_context(phase != BrowserDetailsPhase::failed && phase != BrowserDetailsPhase::reset_required,
                output.details.diagnostic);
            const bool variables = phase == BrowserDetailsPhase::installed && widget.object_workbench_surface == ObjectWorkbenchSurface::variables;
            if (!variables) {
                if (!cancel_browser_variables(session, views, widget, now, output.variables, error)) { throw std::runtime_error(error_with_context(error)); }
            } else {
                if (output.variables.phase == BrowserVariablesPhase::idle
                    && !begin_browser_variables(session, views, widget, workspace, root.request, now, output.variables, error)) {
                    throw std::runtime_error(error_with_context(error));
                }
                if (advance_browser_variables(session, views, widget, workspace, now, output.variables) == BrowserVariablesPhase::reset_required) {
                    throw std::runtime_error(error_with_context(output.variables.diagnostic));
                }
            }
        }
    } catch (const std::exception& ex) {
        const auto diagnostic = error_with_context(ex.what());
        const bool reset = output.phase == Phase::reset_required || output.details.phase == BrowserDetailsPhase::reset_required
            || output.variables.phase == BrowserVariablesPhase::reset_required;
        // Preserve the failed demand's identity so unchanged Home does not retry.
        const auto world = output.presentation.context.world;
        const auto generation = output.presentation.catalog_generation;
        const auto language = output.presentation.language;
        const auto directory = output.presentation.session_directory;
        const auto service = output.service_generation;
        const auto id = output.tab_id;
        const bool released = cancel_browser_home(session, views, widget, workspace, now, output, error);
        if (released) {
            output.presentation = {.catalog_generation = generation, .context = {world, 0, 0}, .session_directory = directory, .language = language};
            output.service_generation = service;
            output.tab_id = id;
        }
        output.phase = reset || !released ? Phase::reset_required : Phase::failed;
        output.diagnostic = diagnostic;
        if (!error.empty()) { output.diagnostic += "\n" + error; }
    }
    return before != state_key(output, widget);
}
} // namespace nw::toolset
