#pragma once

#include "play_preview_view.hpp"
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Types.h>

namespace nw::toolset {

inline constexpr const char* play_inventory_events[]{"click", "change", "mousedown", "mouseup", "mouseover", "mousemove", "mouseout", "dragstart", "drag", "dragover", "dragmove", "dragout", "dragdrop", "dragend"};

// UI document/context owns elements. This adapter only queues session-bound
// requests; simulation mutation occurs at the next preview tick boundary.
class PlayPreviewInventoryListener final : public Rml::EventListener {
public:
    explicit PlayPreviewInventoryListener(PlayPreviewState& preview)
        : preview_(preview)
    {
    }
    void ProcessEvent(Rml::Event& event) override;

private:
    PlayPreviewState& preview_;
};

// Layout comes from the UI package, then the user's optional overrides.
// Rows are held modifiers, column order defines the visible key labels.
void load_quickbar_settings(QuickbarSettings& settings, const std::filesystem::path& defaults,
    const std::filesystem::path& overrides);
[[nodiscard]] bool toggle_quickbar_auto_hide(PlayQuickbar& bar, const std::filesystem::path& overrides);
void sync_play_quickbar(PlayPreviewState& preview, LivePlaySession* live, Rml::Vector2f mouse,
    uint16_t modifiers, uint64_t now_ms, bool blocked);
void reset_play_quickbar(PlayPreviewState& preview);
bool preview_shortcut_modifier(const QuickbarSettings& settings, uint16_t modifiers);
bool cancel_ability_targeting(PlayQuickbar& bar);
float targeted_ground_radius(const PlayQuickbar& bar);
bool target_quickbar_ability(PlayPreviewState& preview, ObjectHandle target, std::optional<glm::vec3> point = {});
bool play_quickbar_key(PlayPreviewState& preview, uint32_t key, uint16_t modifiers);
bool quickbar_owns_pointer(const PlayPreviewState& preview, Rml::Vector2f point);
bool handle_quickbar_event(PlayPreviewState& preview, Rml::Event& event);

bool dismiss_play_item_menu(PlayPreviewState& preview);
bool cancel_play_inventory_drag(PlayPreviewState& preview);
bool play_inventory_owns_pointer(const PlayPreviewState& preview, Rml::Vector2f point);
inline const char* ability_target_cursor(const PlayQuickbar& bar)
{
    return bar.targeting ? "game_magic" : nullptr;
}

inline const char* play_inventory_cursor(const PlayPreviewState& preview, Rml::Vector2f point)
{
    return play_inventory_owns_pointer(preview, point) ? "game_default" : nullptr;
}
// Call before forwarding left-button release to RmlUi. Only the native drag
// source from the current inventory snapshot may submit a map drop.
void release_play_inventory_on_map(PlayPreviewState& preview, Rml::Vector2f point,
    std::optional<glm::vec3> ground);
void sync_play_preview_inventory(PlayPreviewState& preview);
void toggle_live_inventory(PlayPreviewState& preview, LivePlaySession& session);
bool open_play_preview_inventory(PlayPreviewState& preview);
void toggle_play_preview_inventory(PlayPreviewState& preview);

} // namespace nw::toolset
