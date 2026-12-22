#pragma once

#include "play_preview_view.hpp"
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Types.h>

namespace nw::toolset {

inline constexpr const char* play_inventory_events[]{"click", "keydown", "mouseover", "mousemove", "mouseout", "dragstart", "drag", "dragover", "dragmove", "dragout", "dragdrop", "dragend"};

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

bool play_inventory_owns_pointer(const PlayPreviewState& preview, Rml::Vector2f point);
void sync_play_preview_inventory(PlayPreviewState& preview);
void toggle_live_inventory(PlayPreviewState& preview, LivePlaySession& session);
bool open_play_preview_inventory(PlayPreviewState& preview);
void toggle_play_preview_inventory(PlayPreviewState& preview);

} // namespace nw::toolset
