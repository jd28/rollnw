#pragma once

#include "view_protocol.hpp"
#include "workspace_compression.hpp"

#include <variant>

namespace nw::server {

constexpr uint16_t view_transfer_version = 1;
constexpr uint64_t view_transfer_lease_ms = 120000;
constexpr size_t view_transfer_message_limit = 48 + workspace_frame_wire_limit;
constexpr uint32_t view_transfer_stream_window_bytes = 8 * workspace_frame_decoded_limit;
constexpr size_t view_transfer_concurrent_limit = 8;

constexpr bool valid_view_transfer_window(uint32_t window_bytes) noexcept
{
    return window_bytes == 0
        || (window_bytes <= view_transfer_stream_window_bytes
            && window_bytes % workspace_frame_decoded_limit == 0);
}

enum class ViewKind : uint8_t { area = 1,
    // 2 is retired; authored text uses profile-declared selected records.
    inspections = 3,
    lists = 4,
    module = 5,
    variables = 6,
    // 7 is retired; never reuse its wire identity.
    propset_manifest = 8,
    propset_baseline = 9,
    inventory_pages = 10,
    item_icons = 11,
    rule_catalogue_manifest = 12,
    rule_catalogue_pages = 13,
    information_records = 14,
    object = 15,
    area_spatial_delta = 16,
    area_tile_delta = 17,
    area_membership_delta = 18,
    object_visuals = 19 }; // Transfer only, not an independently opened interest.
enum class ViewTransferOp : uint8_t { none,
    begin,
    request,
    part,
    cancel };
enum class ViewTransferPhase : uint8_t { idle,
    active,
    complete,
    failed };
enum class ViewTransferStatus : uint8_t { ok,
    complete,
    stale,
    cancelled,
    expired,
    invalid,
    codec_failure };

struct ViewTransferKey {
    ViewKind kind = ViewKind::area;
    ViewContext context;
    bool operator==(const ViewTransferKey&) const = default;
};
struct ViewTransferMessage {
    ViewTransferOp op = ViewTransferOp::none; // local no-output marker, never on wire
    ViewTransferKey key;
    uint32_t total = 0, offset = 0, decoded = 0;
    std::string payload;
    bool operator==(const ViewTransferMessage&) const = default;
};
using ViewSnapshot = std::variant<std::monostate, AreaViewSnapshot, InspectionViewSnapshot, ListViewSnapshot, ModuleViewSnapshot, VariableViewSnapshot, PropsetManifestView, PropsetBaselineView, InventoryPageSnapshot, ItemIconViewSnapshot, RuleCatalogueManifestView, RuleCataloguePagesView, InformationRecordsView, ObjectViewSnapshot, AreaSpatialDelta, AreaTileDelta, AreaMembershipDelta, ObjectVisualSnapshot>;

// RNWT v1, explicit little-endian 48-byte header, then a bounded binary frame.
// Syntactic checks only. No peer admission/interest or world freshness policy.
// Same <=16-row atomic batch publication contract as the complete view codec.
bool valid_view_transfer_message(const ViewTransferMessage& message, std::string& error);
bool encode_view_transfers(std::span<const ViewTransferMessage> input, std::span<std::string> output, std::string& error);
bool decode_view_transfers(std::span<const std::string_view> input, std::span<ViewTransferMessage> output, std::string& error);

// One transfer per peer, owner-thread values. No native/kernel/render pointers.
// Sender owns immutable encoded bytes and one cached reply. Receiver owns only
// staging and the last reply; installed views remain with the caller. Treat the
// fields as implementation state; destroy/swap out the state on disconnect.
struct ViewSendState {
    ViewTransferMessage begin, last;
    std::string bytes;
    uint64_t progress_ms = 0;
    uint32_t sent_offset = 0;
    uint32_t acked_offset = 0;
    uint32_t window_bytes = 0; // 0 = pull one part per request; >0 = stream up to window_bytes ahead of acked_offset.
    ViewTransferPhase phase = ViewTransferPhase::idle;
};
struct ViewReceiveState {
    ViewTransferKey expected;
    ViewTransferMessage last;
    std::string bytes;
    uint64_t progress_ms = 0;
    uint32_t total = 0, offset = 0;
    uint32_t acked_offset = 0;
    uint32_t window_bytes = 0; // 0 = pull one part per request; >0 = accept in-order pushed parts within window_bytes.
    bool pending = false;
    ViewTransferPhase phase = ViewTransferPhase::idle;
};

// Atomic initialization, <=16 rows and <=16 MiB aggregate encoded input. Empty
// snapshots/invalid keys reject the entire batch, preserving every old state.
// Expectations come from admitted subscriptions, before an announcement arrives.
bool prepare_view_sends(std::span<const ViewSnapshot> input, std::span<ViewSendState> output, uint64_t now_ms, std::string& error);
bool expect_view_receives(std::span<const ViewTransferKey> input, std::span<ViewReceiveState> output, uint64_t now_ms, std::string& error);

// Parallel peer rows, <=16. Return false only for capacity mismatch (no changes).
// Other results are per row. Messages must not alias outputs. A stale key is
// ignored; malformed current data fails and releases that transfer's staging.
// Exact last duplicates are harmless and never renew the lease. Time must be
// monotonic; reversal or 120 seconds without progress expires an active row.
// Pull one chunk at a time; request offset==total acknowledges complete validated
// receipt, NOT rendered/applied state. The caller sends each non-none reply once.
// Failure never overwrites the caller's last complete snapshot. Completion moves
// a fully validated value into output after matching the inner/outer context.
bool handle_view_requests(std::span<ViewSendState> states, std::span<const ViewTransferMessage> input,
    std::span<ViewTransferMessage> replies, std::span<ViewTransferStatus> results, uint64_t now_ms);
// Emit the next in-window part for active streaming sends (window_bytes > 0).
// Pull-only sends (window_bytes == 0) and full windows emit ViewTransferOp::none.
bool advance_view_sends(std::span<ViewSendState> states, std::span<ViewTransferMessage> replies,
    std::span<ViewTransferStatus> results, uint64_t now_ms);
bool receive_view_parts(std::span<ViewReceiveState> states, std::span<const ViewTransferMessage> input,
    std::span<ViewSnapshot> output, std::span<ViewTransferStatus> results, uint64_t now_ms);
bool next_view_requests(std::span<ViewReceiveState> states, std::span<ViewTransferMessage> output,
    std::span<ViewTransferStatus> results, uint64_t now_ms);
bool expire_view_sends(std::span<ViewSendState> states, std::span<ViewTransferStatus> results, uint64_t now_ms);

} // namespace nw::server
