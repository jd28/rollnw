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
    uint64_t synced_dm_areas_revision = 0;
    bool synced_dm_areas_populated = false;
    bool visible = false;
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

// Synchronizes live_play_hud.rml DOM elements from the headless LivePlayHudState
// snapshot. Only rewrites DOM markup when hud.revision changes or visibility toggles.
void sync_live_play_hud_document(LivePlayHudView& view, const LivePlayHudState& hud, bool active);

// Returns true when point lies within any currently visible interactive live-play
// HUD panel (status bar, conversation panel, or journal drawer).
[[nodiscard]] bool live_play_hud_contains_point(const LivePlayHudView& view, Rml::Vector2f point);

} // namespace nw::toolset
