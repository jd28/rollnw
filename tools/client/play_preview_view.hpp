#pragma once

#include "play_sounds.hpp"

#include "inventory_drag.hpp"
#include "preview_session.hpp"
#include "smalls_creature_inventory.hpp"
#include "viewport_rect.hpp"

#include <nw/server/sim_inventory.hpp>

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

class ClientRenderer;
namespace Rml {
class ElementDocument;
}

namespace nw::toolset {

class ShellController;
struct RuntimeInputState;
struct PcSourceEligibility;
struct LivePlaySession;

// One F9 cut of an installed server area. Resolve catalog IDs once, then
// let the regular browser pump acquire the CAF, UTC and any item references.
struct BrowserPlayPreview {
    std::string area_path;
    std::optional<std::string> actor_path;
    std::array<uint32_t, 2> documents{};
    uint64_t revision = 0;
    uint64_t area_open = 0;
};

// One pointer owns a drag until release. A live page read can replace every
// displayed row, so keep the source identity independent of the row index.
struct PlayInventoryDrag {
    ObjectHandle item{};
    int32_t slot = -1;
    int32_t requested_page = -1;
    int32_t requested_loot_page = -1;
    int32_t loot_source_page = -1;
    int32_t source_page = 0;
    uint16_t stack_size = 0;
    uint16_t quantity = 0; // Nonzero while placing a split stack.
    std::string resref;
    std::string icon_source; // Keep the borrowed drag icon resident across page replacements.
    bool from_loot() const noexcept { return loot_source_page >= 0; }
};

// One detached F9 session/picker for the displayed area. The device connection
// is owned separately. Simulation inputs/outputs retain existing batch layouts.
// Only one menu or examination is open. A change to its source grid invalidates it.
struct PlayItemMenu {
    ObjectHandle item{};
    int32_t source = -1;
    int32_t request = 0;
    float x = 0, y = 0;
    uint16_t stack_size = 0;
    uint16_t quantity = 0;
};

// Window-owned shortcuts reference exact item generations. Names and icon
// sources outlive the inventory page from which the user dragged them.
struct QuickbarSettings {
    std::vector<uint32_t> keys;
    std::vector<std::string> labels;
    std::vector<uint16_t> modifiers;
    std::vector<std::string> row_labels;
    uint32_t preview_debug_key = 0;
    uint32_t preview_exit_key = 0;
    uint16_t preview_modifier = 0;
    std::string edge = "bottom";
    int reveal_dp = 8;
    int hide_ms = 450;
    bool auto_hide = false;
    bool enabled = true;
};

struct QuickbarBinding {
    ObjectHandle item{};
    std::string name;
    std::string icon;
    int width = 1;
    int height = 1;
};

struct PlayQuickbar {
    QuickbarSettings settings;
    LivePlaySession* live = nullptr; // Borrowed for the current live session only.
    ObjectHandle actor{};
    std::array<QuickbarBinding, server::quickbar_capacity> bindings;
    server::QuickItems items{};
    std::vector<server::QuickAbility> abilities;
    std::vector<ActiveSpell> displayed_spells;
    std::vector<std::string> ability_icons;                         // Local Rml sources in ability order, independent of item bindings.
    std::array<uint8_t, server::quickbar_capacity> ability_slots{}; // One-based indices, zero for item or empty.
    std::optional<size_t> targeting;
    uint64_t revision = UINT64_MAX;
    uint64_t reveal_until = 0;
    glm::ivec2 layout_pixels{};
    float layout_scale = 0;
    int32_t request = 0;
    size_t row = 0;
    bool dirty = true;
    bool visible = false;
    bool blocked = false;
};

struct PlayPreviewState {
    PlayQuickbar quickbar;
    std::vector<ActiveSpell> active_spells;
    nw::toolset::ToolsetPreviewSession session;
    nw::toolset::PreviewFixedStepState fixed_step;
    std::array<nw::toolset::PreviewInputSample, 6> tick_inputs{};
    std::array<nw::ObjectSpatialState, 1> spatial_rows{};
    std::array<nw::toolset::PreviewActorLocomotion, 1> locomotion_rows{};
    nw::Resource pending_actor{};
    std::optional<ClientViewportRay> pending_spawn_ray;
    std::optional<BrowserPlayPreview> browser;
    nw::ObjectHandle area{};
    uint64_t module_generation = 0;
    std::string tab_id;
    std::string placement_diagnostic;
    std::string picker_previous_query;
    bool selecting_actor = false;
    bool picker_was_showing_project_tree = false;
    bool picker_was_showing_areas = false;
    bool visuals_attached = false;
    bool locate_items = false;
    int32_t pending_heal = 0;
    PlaySounds pending_sounds;
    ObjectHandle hovered_item{};
    std::string hovered_item_name;
    Rml::ElementDocument* inventory_document = nullptr; // borrowed from Rml runtime
    ItemIconTextureCache* inventory_icons = nullptr;    // shared client cache; borrowed while the UI is bound
    LivePlaySession* live_inventory = nullptr;          // Borrowed only while the shared grid is open in live play.
    InventoryViewSnapshot inventory_rows;
    InventoryViewSnapshot loot_rows;
    ObjectHandle loot_chest{};
    uint64_t loot_revision = 0;
    int32_t loot_page = 0;
    ObjectHandle inventory_selection{};
    PlayItemMenu item_menu;
    int32_t last_menu_request = 0;
    int32_t inventory_page = 0;
    std::optional<PreviewItemRequest> pending_item;
    std::optional<gameplay::EquipmentVisibility> pending_visibility;
    uint32_t hidden_slots = 0;
    ObjectHandle inventory_actor{};
    uint64_t inventory_revision = 0;
    bool inventory_visible = false;
    bool inventory_dirty = true;
    std::optional<PlayInventoryDrag> inventory_dragging;
    InventoryDragGeometry inventory_drag;

    bool placement_pending() const noexcept
    {
        return pending_actor.valid();
    }
};

struct PlayPreviewActorResult {
    Resource actor;
    std::string diagnostic;
};

// The project preview setting is a genuine singleton. Invalid/missing actor
// paths return an unavailable resource and a picker diagnostic.
PlayPreviewActorResult resolve_play_preview_actor(const std::filesystem::path& project,
    const std::filesystem::path& selected_actor);
float play_preview_yaw(const ClientViewportRay& ray) noexcept;
void request_play_preview_actor(Rml::ElementDocument* doc, PlayPreviewState& preview,
    ShellController& shell, std::string_view reason);
bool restore_play_preview_picker_shell(Rml::ElementDocument* doc, PlayPreviewState& preview,
    ShellController& shell);
void sync_item_tooltip(Rml::ElementDocument* doc, ClientViewportRect viewport,
    glm::vec2 point, std::string_view name);
void sync_play_preview_viewport_overlay(Rml::ElementDocument* doc,
    const std::optional<ClientViewportRect>& viewport, const PlayPreviewState& preview);

void reset_play_preview_input(PlayPreviewState& preview, RuntimeInputState& input) noexcept;
void arm_play_preview(PlayPreviewState& preview, RuntimeInputState& input, Resource actor,
    ObjectHandle area, uint64_t module_generation, std::string_view tab_id);
void stop_play_preview(ClientRenderer& renderer, PlayPreviewState& preview,
    RuntimeInputState& input, ShellController& shell);

enum class PlayPreviewStartStatus : uint8_t { unavailable,
    spawn_failed,
    visuals_failed,
    started };
struct PlayPreviewStartResult {
    PlayPreviewStartStatus status = PlayPreviewStartStatus::unavailable;
    std::string message;
};

// Requires current pending placement; failure retains it for another spawn
// ray unless visual attachment fails, which stops the detached session.
PlayPreviewStartResult start_play_preview_from_ray(ClientRenderer& renderer,
    PlayPreviewState& preview, RuntimeInputState& input, ShellController& shell,
    const ClientViewportRay& ray);
// Idle/zero-tick frames retain eligible pending edges. Error stops the session
// after the original update/edge-consumption order; caller restores shell UI.
PreviewStatus update_play_preview_frame(ClientRenderer& renderer, PlayPreviewState& preview,
    RuntimeInputState& input, ShellController& shell, double frame_seconds,
    PcSourceEligibility eligibility);
void apply_play_preview_pointer_action(ClientRenderer& renderer, PlayPreviewState& preview,
    RuntimeInputState& input, glm::vec2 point, ClientViewportRect viewport);

void toggle_play_preview_navigation_debug(ClientRenderer& renderer, PlayPreviewState& preview, ShellController& shell);
const char* play_preview_pointer_cursor(ClientRenderer& renderer, const PlayPreviewState& preview,
    glm::vec2 point, ClientViewportRect viewport);

} // namespace nw::toolset
