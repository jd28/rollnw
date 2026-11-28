#pragma once

#include "browser_authoring.hpp"
#include "browser_views.hpp"

namespace nw::toolset {
// Correlated workspace capture plus validated complete candidate views -> owned
// record edits. 1..16 fields, <=16384 combined cells and <=1 MiB values. Repack
// page-local columns into whole-array columns; preserve captured expected values.
// Source and target record schemas must agree exactly. Failure preserves output.
// Caller owns live UI/session checks and closes its temporary view before submit.
bool build_browser_record_candidates(const server::WorkspaceCaptureReply& capture,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& candidates, uint64_t publication,
    BrowserRecordEdit& output, std::string& error);
// Advance the one queued candidate batch before advance_browser_record_edits.
// Stale UI/session cancels before submission; close backpressure keeps ownership.
// False reports a newly detected failure. Later calls only retry its cleanup.
bool advance_browser_record_candidates(BrowserSession& session, BrowserViews& views,
    BrowserAuthoring& state, bool current, uint64_t now_ms, std::string& error);
// Selected scalar candidates acquire their rows first, then use ordinary integer
// capture/CAS. Close/cancel ownership is identical to collection candidates.
bool advance_browser_integer_candidates(BrowserSession& session, BrowserViews& views,
    BrowserAuthoring& state, bool current, uint64_t now_ms, std::string& error);
} // namespace nw::toolset
