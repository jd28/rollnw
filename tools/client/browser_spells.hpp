#pragma once

#include "browser_area_presentation.hpp"
#include "browser_catalogues.hpp"
#include "creature_workbench_view.hpp"
#include "workbench_spells.hpp"

namespace nw::toolset {

enum class BrowserSpellsPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

struct BrowserSpellRequest {
    uint64_t request = 0;
    std::vector<server::InformationRecordSelection> selections;
};

// One selected widget, one installed/pending interest, two owned record buffers.
// Shared definitions stay in BrowserViews. No native object, VM or DOM borrows.
struct BrowserSpells {
    BrowserSpellsPhase phase = BrowserSpellsPhase::idle;
    BrowserAreaSelection selection;
    ObjectHandle area{};
    std::vector<WorkbenchSpellBinding> bindings;
    WorkbenchSpellSelection selected;
    BrowserCatalogues catalogues;
    uint64_t manifest_request = 0, manifest_generation = 0;
    uint64_t progress_ms = 0, presentation_generation = 0;
    BrowserSpellRequest current, pending;
    // Choices persist at the pinned source; selected state is released on publish.
    std::array<server::InformationRecordsView, 2> records;
    bool closing = false;
    std::string diagnostic;
};

// Singleton displayed widget -> one existing record candidate batch. No native
// object/rule lookup; stale selections and busy authoring reject without writes.
CommandResult submit_browser_spell_commands(const BrowserSpells& demand,
    const CreatureWorkbenchViewState& widget, ObjectWorkbenchTarget target,
    WorkspaceState& workspace, ToolsetBackend& backend,
    const CommandInvocation& invocation, CommandContext& context);

// Validate replacement before selecting the external Creature and publishing a
// read-only loading placeholder. Four installed UI bindings and live parents.
bool begin_browser_spells(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    CreatureWorkbenchViewState& widget, const BrowserAreaSelection& selection,
    uint64_t manifest_request, uint64_t rules_request, std::span<const WorkbenchSpellBinding> bindings,
    std::string_view active_resource, uint64_t now_ms, BrowserSpells& output, std::string& error);

// Owner-thread before drawing: acquire choices once, definitions only for casters,
// then selected state. Coalesce widget selection intents; publish before applied.
// Installed frames check identities only. No network wait or local-rule fallback.
BrowserSpellsPhase advance_browser_spells(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    CreatureWorkbenchViewState& widget, std::string_view active_resource,
    uint64_t now_ms, BrowserSpells& output);

// Release only this widget revision and this session's owned interests. Shared
// rules survive; failed cleanup requires reset. BrowserViews owns queued closes.
bool cancel_browser_spells(const BrowserSession& session, BrowserViews& views,
    CreatureWorkbenchViewState& widget, uint64_t now_ms, BrowserSpells& output, std::string& error);

} // namespace nw::toolset
