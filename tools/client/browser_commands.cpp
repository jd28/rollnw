#include "area_map.hpp"
#include "toolset_backend.hpp"

#include <nw/kernel/Strings.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/protocol_json.hpp>

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <utility>

namespace nw::toolset {
namespace {
CommandResult result(CommandStatus status, std::string message)
{
    CommandResult r;
    r.status = status;
    r.message = std::move(message);
    r.output_channel = status == CommandStatus::failed || status == CommandStatus::rejected ? CommandOutputChannel::warn : CommandOutputChannel::info;
    return r;
}
}

#ifdef ROLLNW_WITH_SERVER
CommandResult ToolsetBackend::begin_server_connection(uint16_t port, const server::AccessToken& token)
{
    std::string error;
    if (!connect_browser(browser_connection_, browser_session_, port, token, error)) {
        fail_browser_session(browser_session_, error);
        return result(CommandStatus::failed, error);
    }
    server_target_.activity = "Connecting to 127.0.0.1:" + std::to_string(port);
    return result(CommandStatus::pending, server_target_.activity);
}
#endif

void ToolsetBackend::disconnect_workspace()
{
    visible_area_maps_.clear();
    area_tile_catalog_ids_.clear();
    server_metadata_ = {};
    server_area_open_ = 0;
    server_selected_object_ = ObjectHandle{};
    server_update_source_ = ObjectHandle{};
    server_lifecycle_open_path_.clear();
    server_reference_op_id_.clear();
#ifdef ROLLNW_WITH_SERVER
    close_browser_connection(browser_connection_);
    local_server_.stop();
#endif
    if (release_resources_) { release_resources_(); }
    if (bridge_) {
        bridge_->clear_active_object();
        bridge_->clear_active_area();
    }
    if (workspace_) {
        workspace_->clear();
        workspace_->ensure_default_tabs();
    }
    if (!browser_session_.directory.empty()) {
        // All UI and renderer consumers have released their resources above.
        kernel::unload_module();
        close_browser_session(browser_session_);
        if (bridge_) { bridge_->initialize(); }
    }
    command_bus_.set_read_only(false);
    if (workspace_) { workspace_->read_only = false; }
    module_object_ = ObjectHandle{};
    current_project_dir_.clear();
    loaded_areas_.clear();
    ++module_generation_;
    server_recent_.reset();
    server_target_.activity = "Disconnected";
    browser_session_.changed = true;
    if (shell_) { shell_->set_showing_project_tree(false); }
}

const BrowserViews* ToolsetBackend::server_views() const noexcept
{
#ifdef ROLLNW_WITH_SERVER
    return &browser_connection_.views;
#else
    return nullptr;
#endif
}

bool ToolsetBackend::server_low_rtt() const noexcept
{
#ifdef ROLLNW_WITH_SERVER
    return browser_connection_low_rtt(browser_connection_);
#else
    return false;
#endif
}

BrowserViews* ToolsetBackend::server_views() noexcept
{
#ifdef ROLLNW_WITH_SERVER
    return &browser_connection_.views;
#else
    return nullptr;
#endif
}

BrowserAuthoring* ToolsetBackend::server_authoring() noexcept
{
#ifdef ROLLNW_WITH_SERVER
    return &browser_connection_.authoring;
#else
    return nullptr;
#endif
}

BrowserPreview* ToolsetBackend::server_preview() noexcept
{
#ifdef ROLLNW_WITH_SERVER
    return &browser_connection_.preview;
#else
    return nullptr;
#endif
}

CommandResult ToolsetBackend::submit_server_lifecycle(server::WorkspaceLifecycleRequest request, std::string pending_message)
{
#ifdef ROLLNW_WITH_SERVER
    if (!server_workspace() || browser_session_.phase != BrowserPhase::ready) {
        return result(CommandStatus::rejected, "Server workspace is not ready");
    }
    std::string error;
    if (!queue_browser_lifecycle(browser_connection_.authoring, std::move(request),
            browser_session_.dependencies.world, browser_session_.generation,
            browser_session_.content_revision, server::detail::network_time_ms(), error)) {
        return result(CommandStatus::rejected, error);
    }
    return result(CommandStatus::pending, std::move(pending_message));
#else
    (void)request;
    (void)pending_message;
    return result(CommandStatus::rejected, "This build has no server transport");
#endif
}

CommandResult ToolsetBackend::request_server_preview_test_actor()
{
    server::WorkspaceLifecycleRequest req;
    req.kind = server::WorkspaceLifecycleKind::get_preview_test_actor;
    return submit_server_lifecycle(std::move(req), "Looking up the preview creature...");
}

CommandResult ToolsetBackend::set_server_preview_test_actor(std::string_view relative_path)
{
    server::WorkspaceLifecycleRequest req;
    req.kind = server::WorkspaceLifecycleKind::set_preview_test_actor;
    req.actor_path = std::string{relative_path};
    return submit_server_lifecycle(std::move(req), "Saving preview test actor on server...");
}

std::optional<RecentProjectEntry> ToolsetBackend::take_recent_workspace() { return std::exchange(server_recent_, std::nullopt); }

CommandResult ToolsetBackend::open_recent_workspace(const RecentProjectEntry& target,
    const std::filesystem::path& client_executable, const std::filesystem::path&)
{
#ifdef ROLLNW_WITH_SERVER
    if (!workspace_) { return result(CommandStatus::rejected, "Workspace unavailable"); }
    if (workspace_->has_dirty_tabs()) { return result(CommandStatus::rejected, "Save or discard local documents before connecting"); }
    if (target.kind == RecentProjectKind::server && !loopback_server_port(target.path)) { return result(CommandStatus::rejected, "Invalid local server endpoint"); }
    if (target.kind == RecentProjectKind::project && !std::filesystem::exists(target.path)) { return result(CommandStatus::rejected, "Project or module does not exist"); }
    if (!client_executable.empty()) { client_executable_ = client_executable; }
    if (client_executable_.empty()) {
#ifdef _WIN32
        client_executable_ = std::filesystem::path{SDL_GetBasePath()} / "rollnw-client.exe";
#else
        client_executable_ = std::filesystem::path{SDL_GetBasePath()} / "rollnw-client";
#endif
    }
    disconnect_workspace();
    command_bus_.set_read_only(true);
    workspace_->read_only = true;
    server_target_ = target;
    std::string error;
    if (!start_browser_session(browser_session_, client_cache_root(), error)) {
        server_target_.activity = error;
        return result(CommandStatus::failed, error);
    }
    if (target.kind == RecentProjectKind::server) { return begin_server_connection(*loopback_server_port(target.path), {}); }
    try {
        if (!local_server_.start(local_server_executable(client_executable_), target.path, browser_session_.directory / "server", error)) {
            fail_browser_session(browser_session_, error);
            return result(CommandStatus::failed, error);
        }
    } catch (const std::exception& ex) {
        fail_browser_session(browser_session_, ex.what());
        return result(CommandStatus::failed, ex.what());
    }
    server_target_.activity = "Starting local server";
    return result(CommandStatus::pending, server_target_.activity);
#else
    (void)target;
    (void)client_executable;
    return result(CommandStatus::rejected, "This build has no server transport");
#endif
}

CommandResult ToolsetBackend::connect_workspace(const std::filesystem::path& path)
{
#ifdef ROLLNW_WITH_SERVER
    if (!workspace_) { return result(CommandStatus::rejected, "Workspace unavailable"); }
    if (workspace_->has_dirty_tabs()) { return result(CommandStatus::rejected, "Save or discard local documents before connecting"); }
    if (const auto port = loopback_server_port(path.string())) { return open_recent_workspace({path.string(), path.string(), {}, RecentProjectKind::server}, {}, {}); }
    try {
        if (std::filesystem::file_size(path) > 4096) { throw std::runtime_error("Connection settings exceed 4096 bytes"); }
        std::ifstream file{path};
        const auto j = nlohmann::json::parse(file);
        uint32_t port = 0;
        if (!j.is_object() || !j.contains("port") || !server::detail::number(j["port"], port) || !port || port > UINT16_MAX) { throw std::runtime_error("Invalid local connection port"); }
        server::AccessToken token{};
        if (j.contains("token")) {
            const auto text = j["token"].get<std::string>();
            const std::array<std::string_view, 1> tokens{text};
            if (!server::decode_access_tokens(tokens, std::span{&token, 1})) { throw std::runtime_error("Invalid client credential"); }
        }
        disconnect_workspace();
        command_bus_.set_read_only(true);
        workspace_->read_only = true;
        const auto endpoint = "127.0.0.1:" + std::to_string(port);
        server_target_ = {endpoint, endpoint, {}, RecentProjectKind::server};
        std::string error;
        if (!start_browser_session(browser_session_, client_cache_root(), error)) { return result(CommandStatus::failed, error); }
        return begin_server_connection(static_cast<uint16_t>(port), token);
    } catch (const std::exception&) {
        return result(CommandStatus::rejected, "Cannot read valid connection settings");
    }
#else
    (void)path;
    return result(CommandStatus::rejected, "This build has no server transport");
#endif
}

bool ToolsetBackend::finalize_server_resources()
{
    auto& s = browser_session_;
    try {
        if (release_resources_) { release_resources_(); }
        workspace_->clear();
        if (bridge_) {
            bridge_->clear_active_object();
            bridge_->clear_active_area();
        }
        std::string error;
        if (!mount_browser_resources(s, module_object_, error)) { throw std::runtime_error(error); }
        const auto* loaded = kernel::objects().get<Module>(module_object_);
        if (shell_ && loaded) {
            shell_->set_viewer_module_time({loaded->start_hour, loaded->dawn_hour, loaded->dusk_hour, loaded->minutes_per_hour});
        }
        current_project_dir_ = s.resources_path;
        ++module_generation_;
        if (bridge_ && !bridge_->initialize()) { throw std::runtime_error("Cannot rebind UI scripts after resource loading"); }
        s.phase = BrowserPhase::ready;
#ifdef ROLLNW_WITH_SERVER
        browser_connection_.views.requested_transfer_window = server::view_transfer_stream_window_bytes;
        if (!begin_browser_metadata(s, browser_connection_.views, server::detail::network_time_ms(), server_metadata_, error)) {
            throw std::runtime_error(error);
        }
#endif
        loaded_areas_.clear();
        for (const auto& row : s.catalog) {
            if (row.format != "tiles" && row.format != "deleted" && project_resource_is_area(row.path)) {
                loaded_areas_.push_back({row.name, std::string{Resource::from_path(row.path).resref.view()}, row.path, {}, true});
            }
        }
        rebuild_area_tile_catalog_index();
        auto title = kernel::strings().get(loaded->name);
        if (!title.empty()) { server_target_.name = title; }
        workspace_->ensure_default_tabs(server_target_.name, true);
        if (shell_) { shell_->set_showing_project_tree(true); }
        server_target_.activity = "Loading server information";
        s.changed = true;
        return true;
    } catch (const std::exception& ex) {
        fail_browser_session(s, ex.what());
        return false;
    }
}

CommandResult ToolsetBackend::open_server_resource(std::string_view path)
{
    auto& s = browser_session_;
    if (s.phase != BrowserPhase::ready || workspace_loading()) { return result(CommandStatus::rejected, s.diagnostic.empty() ? "Server resources and information are not ready" : s.diagnostic); }
    const auto found = std::ranges::find_if(s.catalog, [&](const auto& row) { return row.path == path && row.format != "tiles" && row.format != "deleted"; });
    if (found == s.catalog.end()) { return result(CommandStatus::rejected, "Unknown server catalog resource"); }
    if (project_resource_is_area(found->path)) {
        if (server_area_open_ == UINT64_MAX) { return result(CommandStatus::failed, "Area open counter exhausted; reconnect to the server"); }
        // The viewport acquires the bounded visual/tile projection. Opening a
        // tab never requests an authored area or its complete inventory graph.
        s.open_path.clear();
        workspace_->open_area_tab(found->path, found->name);
        ++server_area_open_;
        return result(CommandStatus::success, "Opened " + found->name);
    }
    if (project_resource_is_preview_blueprint(found->path)) {
        if (server_area_open_ == UINT64_MAX) { return result(CommandStatus::failed, "Resource open counter exhausted; reconnect to the server"); }
        s.open_path.clear();
        workspace_->open_or_replace_tab("preview:" + found->path, found->name, WorkspaceTabKind::preview, found->path);
        ++server_area_open_;
        return result(CommandStatus::success, "Opened " + found->name);
    }
    std::vector<uint32_t> ids{found->id};
    std::string error;
    if (!prepare_browser_resources(s, ids, error)) {
        if (!error.empty()) {
            s.open_path.clear();
            return result(CommandStatus::failed, error);
        }
        s.open_path = path;
        return result(CommandStatus::pending, "Loading " + found->name);
    }
    // Acquisition is complete. A failed refresh waits for a new user selection.
    s.open_path.clear();
    // Refresh the existing module slot, preserving HAK and override priority.
    if (!publish_browser_resources(s, kernel::resman(), error)) { return result(CommandStatus::failed, error); }
    const auto kind = project_resource_is_dialog(found->path) ? WorkspaceTabKind::dialog : WorkspaceTabKind::resource;
    const auto prefix = kind == WorkspaceTabKind::dialog ? "dialog:" : "resource:";
    workspace_->open_or_replace_tab(std::string{prefix} + found->path, found->name, kind, found->path);
    s.changed = true;
    return result(CommandStatus::success, "Opened " + found->name);
}

void ToolsetBackend::rebuild_area_tile_catalog_index()
{
    area_tile_catalog_ids_.clear();
    constexpr std::string_view suffix = ".tiles";
    for (const auto& row : browser_session_.catalog) {
        if (row.format == "tiles" && row.path.size() > suffix.size() && row.path.ends_with(suffix)) {
            area_tile_catalog_ids_.emplace(row.path.substr(0, row.path.size() - suffix.size()), row.id);
        }
    }
}

void ToolsetBackend::request_area_maps(std::span<const LoadedAreaEntry> areas)
{
    visible_area_maps_.clear();
    if (browser_session_.phase != BrowserPhase::ready) { return; }
    bool any_incomplete = false;
    visible_area_maps_.reserve(areas.size());
    for (const auto& area : areas) {
        const auto found = area_tile_catalog_ids_.find(std::string_view{area.resource});
        if (found != area_tile_catalog_ids_.end()) {
            const uint32_t id = found->second;
            visible_area_maps_.push_back(id);
            if (id > 0 && id <= browser_session_.complete.size() && !browser_session_.complete[id - 1]) {
                any_incomplete = true;
            }
        }
    }
    if (any_incomplete) {
        request_browser_resources(browser_session_, visible_area_maps_);
        // Prioritize currently visible minimaps ahead of stale offscreen .tiles entries.
        std::stable_partition(browser_session_.queued.begin(), browser_session_.queued.end(), [&](uint32_t id) {
            if (id == 0 || id > browser_session_.catalog.size()) { return false; }
            if (browser_session_.catalog[id - 1].format != "tiles") { return true; }
            return std::ranges::find(visible_area_maps_, id) != visible_area_maps_.end();
        });
    }
}

ServerWorkspaceUpdates ToolsetBackend::poll_server_workspace()
{
    ServerWorkspaceUpdates updates;
    auto& s = browser_session_;
#ifdef ROLLNW_WITH_SERVER
    if (const auto event = local_server_.poll()) {
        if (event->port) {
            (void)begin_server_connection(event->port, {});
        } else {
            fail_browser_session(s, event->message);
            close_browser_connection(browser_connection_);
        }
    }
    const bool awaiting_edit = browser_connection_.authoring.pending.has_value();
    if (s.phase == BrowserPhase::ready) {
        std::string lc_error;
        if (!advance_browser_lifecycle(browser_connection_.authoring, s.content_revision, server::detail::network_time_ms(), lc_error) && shell_) {
            shell_->append_output("warn", lc_error);
        }
    }
    if (browser_connection_.sockets) { pump_browser_connection(browser_connection_, s); }
    auto& authoring = browser_connection_.authoring;
    if (authoring.lifecycle_reply) {
        const auto reply = std::move(*authoring.lifecycle_reply);
        authoring.lifecycle_reply.reset();
        if (reply.kind == server::WorkspaceLifecycleKind::get_preview_test_actor) {
            updates.preview_actor = reply.ok ? reply.actor_path : std::string{};
        }
        if (!reply.ok) {
            if (shell_) { shell_->append_output("warn", reply.diagnostic.empty() ? "Server lifecycle operation failed" : reply.diagnostic); }
            if (reply.kind == server::WorkspaceLifecycleKind::scan_blueprint_references
                || reply.kind == server::WorkspaceLifecycleKind::apply_blueprint_references
                || reply.kind == server::WorkspaceLifecycleKind::restore_blueprint_references) {
                blueprint_progress_.stage = "failed";
                blueprint_progress_.error = reply.diagnostic;
            }
        } else {
            switch (reply.kind) {
            case server::WorkspaceLifecycleKind::create_areas:
                if (!reply.paths.empty()) {
                    server_lifecycle_open_path_ = reply.paths.front();
                    if (shell_) { shell_->append_output("info", "Created area: " + reply.paths.front()); }
                }
                break;
            case server::WorkspaceLifecycleKind::delete_areas:
                if (workspace_) {
                    workspace_->open_area_tab({}, "Area");
                    workspace_->set_active_tab("home");
                }
                if (shell_ && !reply.paths.empty()) { shell_->append_output("info", "Deleted area: " + reply.paths.front()); }
                break;
            case server::WorkspaceLifecycleKind::create_blueprints:
            case server::WorkspaceLifecycleKind::save_as_blueprints:
                if (!reply.paths.empty()) {
                    server_lifecycle_open_path_ = reply.paths.front();
                    if (shell_) { shell_->append_output("info", "Saved blueprint: " + reply.paths.front()); }
                }
                break;
            case server::WorkspaceLifecycleKind::update_blueprints:
                if (shell_ && !reply.paths.empty()) { shell_->append_output("info", "Updated blueprint: " + reply.paths.front()); }
                break;
            case server::WorkspaceLifecycleKind::scan_blueprint_references:
                server_reference_op_id_ = reply.operation_id;
                blueprint_progress_ = {};
                blueprint_progress_.stage = reply.stage;
                blueprint_progress_.instances = static_cast<size_t>(reply.instances);
                blueprint_progress_.covered = static_cast<size_t>(reply.covered);
                blueprint_progress_.reference_uses = static_cast<size_t>(reply.reference_uses);
                blueprint_progress_.total = reply.paths.size();
                blueprint_progress_.completed = reply.paths.size();
                blueprint_progress_.detail = "Review the instance replacements before applying";
                blueprint_updated_documents_.clear();
                for (const auto& p : reply.paths) {
                    blueprint_updated_documents_.emplace_back(p);
                }
                if (shell_) { shell_->append_output("info", "Found " + std::to_string(reply.instances) + " matching blueprint instances"); }
                break;
            case server::WorkspaceLifecycleKind::apply_blueprint_references:
                server_reference_op_id_.clear();
                blueprint_progress_.stage = "complete";
                blueprint_progress_.detail = "Blueprint references updated";
                if (shell_) { shell_->append_output("info", "Blueprint references updated (" + std::to_string(reply.paths.size()) + " documents)"); }
                break;
            case server::WorkspaceLifecycleKind::cancel_blueprint_references:
                server_reference_op_id_.clear();
                blueprint_progress_ = {};
                blueprint_updated_documents_.clear();
                break;
            case server::WorkspaceLifecycleKind::restore_blueprint_references:
                server_reference_op_id_.clear();
                blueprint_progress_.stage = "complete";
                blueprint_progress_.detail = "Original documents restored";
                if (shell_) { shell_->append_output("info", "Restored original documents (" + std::to_string(reply.paths.size()) + " files)"); }
                break;
            case server::WorkspaceLifecycleKind::set_preview_test_actor:
                if (shell_) { shell_->append_output("info", "Saved project preview test actor: " + reply.actor_path); }
                break;
            case server::WorkspaceLifecycleKind::get_preview_test_actor:
                break;
            }
        }
        if (reply.kind != server::WorkspaceLifecycleKind::get_preview_test_actor) { s.changed = true; }
    }
    if (awaiting_edit && !authoring.pending && authoring.outcome && shell_) {
        const auto& outcome = authoring.outcome->outcome;
        if (outcome.status == server::WorkspaceOutcomeStatus::committed) {
            shell_->append_output("info", "Server edit saved");
        } else {
            shell_->append_output("warn", outcome.diagnostic.empty() ? "Server edit was not committed" : outcome.diagnostic);
        }
    }
#endif
    if (s.phase == BrowserPhase::finalize && !s.revision_update) { finalize_server_resources(); }
#ifdef ROLLNW_WITH_SERVER
    if (s.phase == BrowserPhase::ready) {
        const auto previous = server_metadata_.phase;
        const auto phase = advance_browser_metadata(s, browser_connection_.views, server::detail::network_time_ms(), server_metadata_);
        if (phase == BrowserMetadataPhase::failed) {
            fail_browser_session(s, server_metadata_.diagnostic);
        } else if (phase == BrowserMetadataPhase::ready && previous != phase) {
            server_target_.activity = "Connected · Server workspace — edit enabled fields; other controls are read-only";
            server_recent_ = server_target_;
            s.changed = true;
        }
    }
    if (s.phase == BrowserPhase::failed) {
        if (server_metadata_.phase != BrowserMetadataPhase::idle && server_metadata_.phase != BrowserMetadataPhase::failed) {
            server_metadata_.phase = BrowserMetadataPhase::failed;
            server_metadata_.diagnostic = s.diagnostic;
        }
        if (browser_connection_.sockets) { close_browser_connection(browser_connection_); }
    }
#endif
    if (s.phase == BrowserPhase::ready && s.changed) {
        // Rebuild area list from non-deleted catalog rows while preserving cached maps.
        std::unordered_map<std::string_view, size_t> existing_by_resource;
        existing_by_resource.reserve(loaded_areas_.size());
        for (size_t i = 0; i < loaded_areas_.size(); ++i) {
            existing_by_resource.emplace(loaded_areas_[i].resource, i);
        }
        std::vector<LoadedAreaEntry> next_areas;
        next_areas.reserve(loaded_areas_.size());
        for (const auto& row : s.catalog) {
            if (row.format == "tiles" || row.format == "deleted" || !project_resource_is_area(row.path)) { continue; }
            LoadedAreaEntry entry{row.name, std::string{Resource::from_path(row.path).resref.view()}, row.path, {}, true};
            if (const auto existing = existing_by_resource.find(row.path); existing != existing_by_resource.end()) {
                entry.map_path = loaded_areas_[existing->second].map_path;
                entry.map_pending = loaded_areas_[existing->second].map_pending;
            }
            next_areas.push_back(std::move(entry));
            if (workspace_) {
                for (const auto& tab : workspace_->tabs()) {
                    if (tab.detail == row.path) { workspace_->find_tab(tab.id)->title = row.name; }
                }
            }
        }
        loaded_areas_ = std::move(next_areas);
        rebuild_area_tile_catalog_index();
        if (workspace_) {
            for (const auto& row : s.catalog) {
                if (row.format != "deleted") { continue; }
                std::vector<std::string> close_ids;
                for (const auto& tab : workspace_->tabs()) {
                    if (tab.detail == row.path) { close_ids.push_back(tab.id); }
                }
                for (const auto& tab_id : close_ids) {
                    if (tab_id == "area") {
                        workspace_->open_area_tab({}, "Area");
                        workspace_->set_active_tab("home");
                    } else {
                        workspace_->close_tab(tab_id);
                    }
                }
            }
        }
        if (!server_lifecycle_open_path_.empty()) {
            const auto found = std::ranges::find_if(s.catalog, [&](const auto& row) {
                return row.format != "tiles" && row.format != "deleted" && row.path == server_lifecycle_open_path_;
            });
            if (found != s.catalog.end()) {
                const auto path_to_open = std::exchange(server_lifecycle_open_path_, {});
                (void)open_server_resource(path_to_open);
            }
        }
        if (s.revision_update) {
            server_target_.activity = s.diagnostic;
        } else if (server_target_.activity.starts_with("Waiting for consumers to release ")) {
            server_target_.activity = "Connected · Server workspace — edit enabled fields; other controls are read-only";
        }
    }
    if (s.phase == BrowserPhase::ready && !workspace_loading()) {
        const bool opening = !s.open_path.empty();
        if (opening) {
            const auto opened = open_server_resource(s.open_path);
            if (opened.status == CommandStatus::success) {
                s.changed = true;
            } else if (opened.status == CommandStatus::failed && shell_) {
                shell_->append_output("error", opened.message);
            }
        }
        // Return to event handling between maps, and leave selection frames free
        // of thumbnail composition. The compositor still owns live kernel reads.
        const auto next_map = std::ranges::find_if(s.completed_maps, [&](uint32_t id) {
            return std::ranges::find(visible_area_maps_, id) != visible_area_maps_.end();
        });
        if (!opening && next_map != s.completed_maps.end()) {
            const auto id = *next_map;
            s.completed_maps.erase(next_map);
            const auto& path = s.catalog[id - 1].path;
            const auto resref = std::string{Resource::from_path(path.substr(0, path.size() - 6)).resref.view()};
            std::filesystem::path map_path;
            const auto prior = std::ranges::find(loaded_areas_, resref, &LoadedAreaEntry::resref);
            if (prior != loaded_areas_.end()) { map_path = prior->map_path; }
            try {
                std::ifstream file{s.directory / "minimaps" / (std::to_string(id) + ".json")};
                const auto j = nlohmann::json::parse(file);
                AreaMapSource map;
                map.resref = resref;
                map.width = j.at("width").get<int32_t>();
                map.height = j.at("height").get<int32_t>();
                map.tileset = j.at("tileset").get<std::string>();
                if (!area_map_output_size(map.width, map.height) || j.at("tiles").size() != size_t(map.width) * size_t(map.height)) { throw std::runtime_error("Invalid area map dimensions"); }
                for (const auto& tile : j.at("tiles")) {
                    AreaTile value;
                    if (!value.from_json(tile)) { throw std::runtime_error("Invalid map tile"); }
                    map.tiles.push_back(value);
                }
                const auto output = s.directory / "minimaps" / std::to_string(s.content_revision);
                const auto written = write_project_area_maps(output, std::span{&map, 1});
                if (written.failed) { throw std::runtime_error(written.first_error); }
                map_path = project_area_map_path(output, map.resref);
            } catch (const std::exception& ex) {
                if (shell_) { shell_->append_output("warn", ex.what()); }
            }
            for (auto& area : loaded_areas_) {
                if (area.resref == resref) {
                    area.map_path = map_path;
                    area.map_pending = false;
                }
            }
            updates.area_maps.push_back({resref, std::move(map_path)});
        }
    }
    if (s.phase == BrowserPhase::failed && server_target_.activity != s.diagnostic) {
        for (auto& area : loaded_areas_) {
            area.map_pending = false;
        }
        server_target_.activity = s.diagnostic;
        if (shell_) { shell_->append_output("error", s.diagnostic); }
        s.changed = true;
    } else if (s.phase == BrowserPhase::dependencies) {
        server_target_.activity = "Dependencies ready; waiting for resource catalog";
    } else if (s.phase == BrowserPhase::catalog) {
        server_target_.activity = "Loading resource catalog";
    } else if (s.phase == BrowserPhase::assets) {
        server_target_.activity = "Loading module assets (" + std::to_string(s.queued.size()) + " remaining)";
    }
    if (s.phase == BrowserPhase::disconnected || s.phase == BrowserPhase::ready) {
        std::string error;
        if (!advance_startup_models(startup_models_, error) && shell_) {
            shell_->append_output("warn", error);
        }
    }
    updates.workspace_changed = std::exchange(s.changed, false);
    return updates;
}

void ToolsetBackend::register_browser_commands()
{
    std::string error;
    (void)command_bus_.register_command(CommandSpec{.id = "workspace.disconnect", .title = "Disconnect Server", .description = "Close this workspace and stop an owned local server", .category = "workspace", .usage = "workspace.disconnect"}, [this](const CommandInvocation&, CommandContext&) { disconnect_workspace(); return result(CommandStatus::success, "Disconnected"); }, &error);
    (void)command_bus_.register_command(CommandSpec{.id = "workspace.connect", .title = "Connect to Server", .description = "Browse a local server workspace", .category = "workspace", .usage = "workspace.connect <127.0.0.1:port|connection.json>"}, [this](const CommandInvocation& invocation, CommandContext&) {
            if (invocation.args.empty()) {
                auto r = result(CommandStatus::noop, {});
                CommandPrompt prompt;
                prompt.id = "workspace.connect"; prompt.title = "Connect to Server";
                prompt.fields.push_back({.label = "Server address or connection file"});
                prompt.actions.push_back({"connect", "Connect", "workspace.connect", {}});
                r.prompt = std::move(prompt); return r;
            }
            return connect_workspace(command_arg_string(invocation.args, 0)); }, &error);
}
} // namespace nw::toolset
