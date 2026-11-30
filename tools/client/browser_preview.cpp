#include "browser_preview.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
using namespace server;
auto parent(const BrowserViews& views, ObjectHandle area, uint64_t subscription = 0)
{
    return std::ranges::find_if(views.rows, [&](const auto& row) {
        return row.kind == ViewKind::area && (row.phase == BrowserViewPhase::live || row.phase == BrowserViewPhase::applying)
            && row.accepted.area == area && row.accepted.key.context.world == views.world
            && (!subscription || row.accepted.key.context.subscription == subscription);
    });
}
}

bool expect_browser_preview(BrowserPreview& state, const BrowserViews& views, ViewTransferKey key,
    ObjectHandle area, size_t objects, uint64_t now, std::string& error)
{
    error.clear();
    try {
        require_with_context(!state.active && views.world && key.kind == ViewKind::object_visuals
                && key.context.world == views.world && key.context.subscription > state.key.context.subscription
                && area.type == ObjectType::area && objects && objects <= 4,
            "Invalid or overlapping preview expectation");
        const auto found = parent(views, area);
        const bool cancelled = state.cancelled_request == key.context.subscription;
        require_with_context(cancelled || found != views.rows.end(), "Preview Area is no longer installed");
        BrowserPreview staged;
        staged.key = key;
        staged.area = area;
        staged.parent = found != views.rows.end() ? found->accepted.key.context.subscription : 0;
        staged.cancelled = cancelled;
        staged.started_ms = now;
        staged.objects = objects;
        staged.active = true;
        if (!expect_view_receives({&key, 1}, {&staged.receiver, 1}, now, error)) { return false; }
        staged.receiver.window_bytes = views.transfer_window;
        state = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool receive_browser_preview(BrowserPreview& state, const ViewTransferMessage& input, uint64_t now, std::string& error)
{
    error.clear();
    try {
        require_with_context(state.key.context.world && input.key.kind == ViewKind::object_visuals, "Unrequested preview transfer or kind");
        if (input.key.context.world != state.key.context.world
            || input.key.context.subscription < state.key.context.subscription) { return true; }
        require_with_context(input.key == state.key, "Unrequested preview transfer");
        if (!state.active) { return true; }
        ViewSnapshot decoded;
        ViewTransferStatus status;
        require_with_context(receive_view_parts({&state.receiver, 1}, {&input, 1}, {&decoded, 1}, {&status, 1}, now)
                && (status == ViewTransferStatus::ok || status == ViewTransferStatus::complete),
            "Preview transfer failed");
        if (std::holds_alternative<std::monostate>(decoded)) { return true; }
        auto* visual = std::get_if<ObjectVisualSnapshot>(&decoded);
        require_with_context(visual && visual->scope == state.area && visual->view.objects.size() == state.objects,
            "Preview scope or object count differs from capture");
        if (!state.cancelled) { state.snapshot = std::move(*visual); }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool next_browser_preview_message(BrowserPreview& state, const BrowserViews& views, std::string& output, uint64_t now, std::string& error)
{
    output.clear();
    error.clear();
    try {
        if (!state.active) { return true; }
        if (views.world != state.key.context.world || parent(views, state.area, state.parent) == views.rows.end()
            || now < state.started_ms || now - state.started_ms >= view_transfer_lease_ms) { state.cancelled = true; }
        ViewTransferMessage message;
        if (state.cancelled) {
            state.snapshot.reset();
            if (!state.receiver.total) {
                require_with_context(now >= state.started_ms && now - state.started_ms < view_transfer_lease_ms,
                    "Preview announcement timed out");
                return true;
            }
            message = {ViewTransferOp::cancel, state.key, state.receiver.total};
        } else {
            ViewTransferStatus status;
            require_with_context(next_view_requests({&state.receiver, 1}, {&message, 1}, {&status, 1}, now)
                    && (status == ViewTransferStatus::ok || status == ViewTransferStatus::complete),
                "Preview transfer timed out or failed");
        }
        if (message.op == ViewTransferOp::none) { return true; }
        if (!encode_view_transfers({&message, 1}, {&output, 1}, error)) { return false; }
        if (state.cancelled) {
            state.active = false;
            state.receiver = {};
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::toolset
