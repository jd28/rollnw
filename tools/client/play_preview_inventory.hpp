#pragma once

#include "play_preview_view.hpp"
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Types.h>

namespace nw::toolset {

inline constexpr const char* play_inventory_events[]{"click", "mousedown", "mouseup", "mouseover", "mousemove", "mouseout", "dragstart", "drag", "dragover", "dragmove", "dragout", "dragdrop", "dragend"};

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

bool dismiss_play_item_menu(PlayPreviewState& preview);
bool cancel_play_inventory_drag(PlayPreviewState& preview);
bool play_inventory_owns_pointer(const PlayPreviewState& preview, Rml::Vector2f point);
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
