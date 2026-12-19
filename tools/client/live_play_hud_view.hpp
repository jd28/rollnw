#pragma once

#include "live_play_hud.hpp"

#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Types.h>

#include <cstdint>

namespace Rml {
class ElementDocument;
}

namespace nw::toolset {

struct LivePlayHudView {
    Rml::ElementDocument* document = nullptr;
    uint64_t synced_revision = 0;
    uint64_t synced_conversation_revision = 0;
    int synced_left_offset_px = -1;
    int synced_bottom_offset_px = -1;
    bool visible = false;
    bool scroll_history_to_end = false;
    bool return_to_launcher_requested = false;
};

// RmlUi event adapter for live_play_hud.rml. Translates HUD button/reply clicks
// into headless live_play_hud state actions and LivePlaySession commands.
class LivePlayHudListener final : public Rml::EventListener {
public:
    LivePlayHudListener(LivePlaySession& session, LivePlayHudState& hud, LivePlayHudView& view)
        : session_(session)
        , hud_(hud)
        , view_(view)
    {
    }

    void ProcessEvent(Rml::Event& event) override;

private:
    LivePlaySession& session_;
    LivePlayHudState& hud_;
    LivePlayHudView& view_;
};

// Match the live viewport's pixel insets so the HUD stays clear of the
// DM sidebar and the shared console. A resize preserves the current turn.
void sync_live_play_hud_document(LivePlayHudView& view, const LivePlayHudState& hud, bool active,
    int left_offset_px = 0, int bottom_offset_px = 0, std::span<const LiveDamageNumber> damage = {});

// Returns true when point lies within any currently visible interactive live-play
// HUD panel (conversation panel, journal drawer, or diagnostic banner).
[[nodiscard]] bool live_play_hud_contains_point(const LivePlayHudView& view, Rml::Vector2f point);

} // namespace nw::toolset
