#pragma once

#include "client_application_state.hpp"
#include "renderer.hpp"
#include <RmlUi/Core/EventListener.h>
#include <string>
#include <string_view>

namespace nw::toolset::client_application_detail {

struct ClientApplicationSurfaces;

// Private root command/loading singleton coordination. Existing owning results/
// args and borrowed SDK surfaces are consumed synchronously; owners remain root.
class BlueprintActionListener final : public Rml::EventListener {
public:
    BlueprintActionListener(SDL_Window* window, Rml::ElementDocument* document, ClientApplicationState& state);
    void ProcessEvent(Rml::Event&) override;

private:
    SDL_Window* window_;
    Rml::ElementDocument* document_;
    ClientApplicationState& state_;
};

class HomeProjectActionListener final : public Rml::EventListener {
public:
    HomeProjectActionListener(SDL_Window* window, Rml::ElementDocument* document, ClientApplicationState& state);
    void ProcessEvent(Rml::Event&) override;

private:
    SDL_Window* window_;
    Rml::ElementDocument* document_;
    ClientApplicationState& state_;
};

void sync_command_overlay_visibility(ClientApplicationState& state);
void close_command_form_combobox(ClientApplicationState& state);
void sync_command_form(ClientApplicationState& state, bool force = false);
void sync_blueprint_operation(ClientApplicationState& state);
void sync_project_load_overlay(ClientApplicationState& state);
bool project_load_overlay_active(const ClientApplicationState& state);
bool queue_project_open(ClientApplicationState& state, std::string path,
    nw::toolset::CommandSource source, bool close_import_panel_on_success = false);
nw::toolset::CommandResult resolve_command_result(ClientApplicationState& state,
    nw::toolset::CommandResult result,
    bool terminal_output = false);
nw::toolset::CommandResult dispatch_command_flow(ClientApplicationState& state,
    std::string_view command_id,
    std::vector<std::string_view> args,
    nw::toolset::CommandSource source);
void show_open_module_dialog(SDL_Window* window, ClientApplicationState& state, bool import = false,
    std::string_view command_override = {});
void show_open_project_dialog(SDL_Window* window, ClientApplicationState& state, bool import = false,
    std::string_view command_override = {});
void enter_launcher_mode(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, nw::toolset::LauncherPane pane,
    std::string status = {}, bool status_is_error = false);
void enter_editor_mode(ClientApplicationSurfaces& surfaces, ClientApplicationState& state);
bool start_live_play_session(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, std::string_view target,
    nw::server::RunMode run_mode, nw::server::SimSessionRole role,
    bool remember_recent = true);
void handle_launcher_action(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, const nw::toolset::LauncherAction& action);
void execute_palette_command(ClientApplicationSurfaces& surfaces,
    ClientRenderer& renderer,
    ClientApplicationState& state,
    std::string_view command_id);
void handle_open_module_dialog_result(ClientApplicationSurfaces& surfaces, ClientApplicationState& state, SDL_Event& event);
void run_command_form_action(Rml::ElementDocument* doc, ClientApplicationState& state, size_t index);
void poll_project_import(Rml::ElementDocument* doc, ClientApplicationState& state);
void poll_project_open(SDL_Window* window,
    Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientRenderer& renderer,
    ClientApplicationState& state);

void toggle_command_palette(Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientApplicationState& state,
    bool visible);

void toggle_live_dm_command_palette(Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientApplicationState& state,
    bool visible);

// Returns true when the command armed the DM jump targeting cursor ("cross").
bool execute_live_dm_palette_command(Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientApplicationState& state,
    std::string_view command_id);

nw::toolset::CommandContext command_context(ClientApplicationState& state, nw::toolset::CommandSource source);

void append_command_result(ClientApplicationState& state, const nw::toolset::CommandResult& result);

void append_terminal_result(ClientApplicationState& state, const nw::toolset::CommandResult& result);

nw::toolset::CommandResult dispatch_command(ClientApplicationState& state,
    std::string_view command_id,
    std::vector<std::string_view> args,
    nw::toolset::CommandSource source);

bool ensure_backend_ready(ClientApplicationState& state);

} // namespace nw::toolset::client_application_detail
