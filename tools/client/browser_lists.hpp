#pragma once

#include "browser_area_presentation.hpp"
#include "workbench_lists.hpp"

namespace nw::toolset {

constexpr size_t browser_list_bytes_limit = 16 * 1024 * 1024;

struct ObjectWorkbenchViewState;
class WorkspaceState;
class ToolsetBackend;
struct CommandResult;
struct CommandInvocation;
struct CommandContext;
struct BrowserRecordEdit;

enum class BrowserListsPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One explicit inspect gesture in the displayed Store list. The wire request is
// a batch containing one row. Ready only after exact membership and install ack.
struct BrowserListMember {
    BrowserListsPhase phase = BrowserListsPhase::idle;
    UiListSelection selection;
    ObjectHandle item{};
    uint64_t request = 0, started_ms = 0;
    std::string diagnostic;
};

// Owned Item property available/option lists and popup selection state.
struct BrowserItemProperties {
    uint64_t manifest_request = 0, rules_request = 0;
    uint64_t available_request = 0, available_started_ms = 0, available_publication = 0;
    bool available_ready = false;
    std::vector<ItemEditorAvailableProperty> available;
    uint64_t options_request = 0, options_started_ms = 0, options_publication = 0;
    int32_t options_index = -1, options_field = -1;
    int32_t requested_options_index = -1, requested_options_field = -1;
    bool options_open = false, options_ready = false;
    std::vector<ItemEditorPropertyOption> options;
};

// One selected collection. Only an incomplete prefix is staged here; complete
// rows belong to the existing host. No native objects, VM data or DOM borrows.
struct BrowserLists {
    BrowserListsPhase phase = BrowserListsPhase::idle;
    BrowserAreaSelection selection;
    ObjectHandle area{};
    ObjectHandle object{};
    uint64_t inventory_request = 0, root_publication = 0;
    server::ViewContext inventory_context;
    BrowserListTarget target;
    LanguageID language = LanguageID::english;
    uint64_t request = 0, progress_ms = 0, host_generation = 0, publication = 0;
    std::vector<ObjectListSelection> pending;
    std::vector<UiListItem> rows;
    uint32_t total = 0, required = 0;
    size_t bytes = 0;
    bool closing = false;
    std::string diagnostic;
    BrowserListMember member;
    BrowserItemProperties item_properties;
};

bool current_browser_list_edits(const BrowserSession& session, const BrowserViews& views,
    const VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    const BrowserLists& demand, uint64_t publication);
// Installed list + advertised action + 1..4 resource keys -> owned unsent draft.
// No source IO or native objects. Failure preserves output; caller retains and
// rechecks publication/generation before handing the draft to the authoring queue.
bool prepare_browser_list_resources(const BrowserLists& demand, std::span<const WorkbenchListBinding> bindings,
    const VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    ToolsetBackend& backend, std::span<const Resource> sources, BrowserRecordEdit& output, std::string& error);
bool submit_browser_list_resources(BrowserRecordEdit draft, const BrowserLists& demand, std::span<const WorkbenchListBinding> bindings,
    const VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    ToolsetBackend& backend, std::string& error);
// One displayed list gesture -> existing generic candidate batch; no native lookup.
CommandResult submit_browser_list_commands(BrowserLists& demand, std::span<const WorkbenchListBinding> bindings,
    VirtualListHost& host, const ObjectWorkbenchViewState& workbench, WorkspaceState& workspace,
    ToolsetBackend& backend, const CommandInvocation& invocation, CommandContext& context);

// Preflight before replacing the current demand; then select the external owner
// and publish loading text. Requests start only in advance. No automatic opens.
bool begin_browser_lists(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    VirtualListHost& host, const BrowserObjectTarget& selection, const BrowserListTarget& target,
    LanguageID language, std::string_view active_resource, uint64_t now_ms,
    BrowserLists& output, std::string& error);

// One selected UI row, owned by this installed Store publication. Reacquires
// only that row at the captured Area sequence, preserving displayed rows and
// selection. Preflight failure preserves the previous demand. No native lookup.
bool begin_browser_list_member(const BrowserSession& session, BrowserViews& views,
    const VirtualListHost& host, const UiListSelection& selection, uint64_t now_ms,
    BrowserLists& output, std::string& error);

// Owner-thread boundary before drawing. Acquires contiguous page batches at one
// exact source sequence, stages before intermediate applied and publishes before
// final applied. Unchanged installed frames never copy/publish rows. Failure
// retains an owned diagnostic, preserves newer UI owners and does not retry.
BrowserListsPhase advance_browser_lists(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    VirtualListHost& host, std::string_view active_resource, uint64_t now_ms, BrowserLists& output);

// Release exactly this host generation/publication before closing this session's
// request. Missing/reused IDs cannot close a different connection or consumer.
bool cancel_browser_lists(const BrowserSession& session, BrowserViews& views,
    VirtualListHost& host, uint64_t now_ms, BrowserLists& output, std::string& error);

// Explicit entry for the one displayed workbench. Requires external ready Details
// at the active read-only Area tab; installed declarations choose the collection.
// A nonzero inventory_request binds the displayed Item to that installed page.
// Failure before handoff preserves the previous consumer. No native lookup.
bool begin_browser_workbench_lists(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    std::span<const WorkbenchListBinding> bindings, uint64_t now_ms,
    BrowserLists& output, std::string& error, uint64_t inventory_request = 0,
    uint64_t manifest_request = 0, uint64_t rules_request = 0);

// Before drawing: leave/replacement cancels the old demand; a matching section
// advances it. Never opens an idle/failed controller automatically. Bindings are
// an immutable validated batch from load_workbench_list_bindings.
BrowserListsPhase advance_browser_workbench_lists(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    std::span<const WorkbenchListBinding> bindings, uint64_t now_ms, BrowserLists& output);

} // namespace nw::toolset
