#pragma once

#include "../smalls/profile_previews.hpp"
#include "view_data.hpp"
#include "workspace_targets.hpp"

namespace nw::server {
struct PropsetManifest;
struct ViewInterestMessage;
struct ViewContext;
struct InformationRecordsView;

// Trusted owner-thread capture after complete host scope/grant admission.
// One interest contains a batch of selected records; metadata preflight precedes
// providers, each runs once per batch. Roots end after copying; no query store.
// <=1 MiB owned output plus one bounded record-page scratch; atomic failure.
// Optional aligned parents come from host admission, never the wire. Empty means
// every selection has no parent context. Parent handles are borrowed for capture.
// Optional aligned container roots are the outermost admitted inventory owners,
// not Area scopes. Supplied roots require an aligned parent span.
// Optional aligned preview contexts borrow authority-retained rows for this call;
// empty means unprepared. Native child identities are context, never read grants.
bool capture_workspace_information_records(const PropsetManifest& manifest,
    const ViewInterestMessage& request, ViewContext context, InformationRecordsView& output, std::string& error,
    std::span<const ObjectHandle> parents = {}, std::span<const ObjectHandle> container_roots = {},
    std::span<const smalls::ProfilePreviewContext> previews = {});

// Project the same game-facing names for detached preview and area snapshots.
// Output is aligned with the supplied ground items. Returns false on profile failure.
bool capture_game_item_names(std::span<const ObjectHandle> items, std::span<std::string> names);

struct WorkspaceAreaSource {
    ObjectHandle area{};
    uint32_t document = 0;
    uint64_t revision = 0;
    bool toolset = true; // Explicit capture selection; false skips overlay data.
};
struct WorkspaceAreaView {
    uint64_t world = 0, revision = 0;
    uint32_t document = 0;
    ViewArea view;
    size_t storage_bytes = 0; // Conservative owned-capacity accounting, not wire size.
};

// Trusted native-owner capture, not admission or a wire decoder. Loaded roots,
// members, prepared visual rows and resource services stay pinned during the
// call. No instantiation, inventory traversal, native object allocation or source writes.
// Outputs own every string/row and survive native/service destruction. The nine
// placed categories retain their native order; ranges index the owned arrays.
// Whole batch <=16 MiB owned storage; per-view row limits above also apply.
// Invalid/missing required state or exceeded bounds preserves all old outputs.
// Empty batches publish empty output with a valid world. Publication is atomic;
// the caller still owns world/subscription/revision freshness and authorization.
bool capture_workspace_areas(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceAreaSource> input, std::vector<WorkspaceAreaView>& output, std::string& error);

// Trusted owner-thread capture of <=128 unique live placed-category handles in
// requested order, including retained detached roots before restoration. Caller
// proves membership/authorization; this never grants access or traverses an Area.
// Prepared visuals and spatial state must exist. Toolset overlays are opt-in.
// Owns all selected rows/strings, <=16 MiB; invalid input preserves output.
// Optional storage_bytes receives conservative owned-capacity charging only on success.
// Empty selections succeed. No native allocation, source reads or tile copying.
bool capture_workspace_object_visuals(ObjectManager& objects, uint64_t world,
    std::span<const ObjectHandle> input, bool toolset, ViewObjectRows& output, std::string& error, size_t* storage_bytes = nullptr);

// Trusted capture after caller admission. One selected page of 1..128 full Item
// handles, ordered as requested; a missing materialized icon has zero layers.
// Invalid/stale objects, malformed component rows and excess storage reject the
// entire batch. Output owns all names and survives service/native destruction.
// This does not grant inventory membership or load any missing resources.
bool capture_workspace_item_icons(ObjectManager& objects, uint64_t world,
    std::span<const ObjectHandle> items, uint8_t variant,
    WorkspaceItemIcons& output, std::string& error);

// Trusted owner-thread capture after admission, 1..16 requested pages, including
// a batch of one. Scan native membership but publish only selected-page cells and
// visible Creature equipment. Empty pages are valid. All source coordinates are
// checked; only selected-page members are resolved. Invalid selected members or
// dimensions reject the entire batch without replacing output; no Item graph is serialized.
// Absent grid components publish zero dimensions and no cells for selection 0;
// Creature equipment is independent. Capture never creates inventory state.
bool capture_workspace_inventory_pages(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceInventorySelection> input,
    std::vector<WorkspaceInventoryPage>& output, std::string& error);

} // namespace nw::server
