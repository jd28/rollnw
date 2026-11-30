#pragma once

#include "client_application_input.hpp"

namespace nw::toolset::client_application_detail {

// Root-only frame and teardown integration. True means Home or the active Area/blueprint tab is
// server-owned, including loading/failed/hidden viewports: never load it natively.
bool browser_server_outgoing_pending(ClientApplicationState& state) noexcept;
bool browser_server_roundtrip_active(ClientApplicationState& state) noexcept;
bool browser_server_roundtrip_needed(ClientApplicationState& state, ClientRenderer& renderer) noexcept;
bool advance_client_browser_area(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, const std::optional<WorkspaceViewerViewportRequest>& viewport);
bool render_client_browser_area(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, const std::optional<WorkspaceViewerViewportRequest>& viewport, int32_t dt_ms);
void release_client_browser_area(ClientRenderer& renderer, ClientApplicationState& state, bool retain_scene = false);

} // namespace nw::toolset::client_application_detail
