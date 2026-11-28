#pragma once

#include "browser_views.hpp"

#include <optional>

namespace nw::toolset {
// One transient presentation receiver per connection, never an Area subscription.
struct BrowserPreview {
    server::ViewTransferKey key;
    ObjectHandle area{};
    uint64_t parent = 0, started_ms = 0;
    // A capture can be dismissed before its reply establishes a receiver.
    uint64_t cancelled_request = 0;
    size_t objects = 0;
    bool active = false, cancelled = false;
    server::ViewReceiveState receiver;
    std::optional<server::ObjectVisualSnapshot> snapshot;
};
// Singleton transitions after capture correlation. The matching Area must be live.
// Failed expectation preserves state. No native objects or rendering side effects.
bool expect_browser_preview(BrowserPreview&, const BrowserViews&, server::ViewTransferKey,
    ObjectHandle area, size_t objects, uint64_t now_ms, std::string& error);
bool receive_browser_preview(BrowserPreview&, const server::ViewTransferMessage&, uint64_t now_ms, std::string& error);
// Mark cancelled to dismiss explicitly; parent loss/lease expiry also cancel.
// Before begin, cancellation waits for the server's total. Output is a single
// bounded control/part request or empty. Consumers release visuals on cancellation.
bool next_browser_preview_message(BrowserPreview&, const BrowserViews&, std::string& output, uint64_t now_ms, std::string& error);
} // namespace nw::toolset
