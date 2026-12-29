#include "browser_authoring.hpp"
#include "play_preview_inventory.hpp"
#include "toolset_backend_internal.hpp"

#include <absl/strings/charconv.h>

namespace nw::toolset {
using namespace backend_detail;

namespace {

struct WeatherCommand {
    std::string_view id;
    const char* title;
    const char* description;
    const char* usage;
};

constexpr std::array weather_commands{
    WeatherCommand{"area.weather", "Preview Area Weather",
        "Preview a weather preset", "area.weather auto|clear|rain:0..1|snow:0..1"},
    WeatherCommand{"area.weather.auto", "Weather: Follow Area",
        "Resume the area's current weather", "area.weather.auto"},
    WeatherCommand{"area.weather.clear", "Weather: Clear Sky",
        "Suspend the current weather and preview clear skies", "area.weather.clear"},
    WeatherCommand{"area.weather.rain", "Weather: Preview Rain",
        "Preview rain at half strength or specify a strength from 0 to 1", "area.weather.rain [0..1]"},
    WeatherCommand{"area.weather.snow", "Weather: Preview Snow",
        "Preview snow at half strength or specify a strength from 0 to 1", "area.weather.snow [0..1]"},
    WeatherCommand{"area.weather.wind", "Weather: Preview Wind",
        "Set world wind X and Y (length up to 1), or follow the current weather", "area.weather.wind <x> <y> | auto"},
    WeatherCommand{"area.weather.toggle", "Weather: Toggle Clear Sky",
        "Switch between clear skies and the previous preview or area weather", "area.weather.toggle"},
};

CommandResult preview_area_weather(ShellController& shell, const WeatherCommand& command, const CommandArgs& args)
{
    const auto reject = [&] {
        return command_result(CommandStatus::rejected, std::string{"Usage: "} + command.usage, CommandOutputChannel::warn);
    };
    if (command.id == "area.weather.wind") {
        std::string message = "Wind follows current weather";
        if (args.size() == 1 && command_arg_string(args, 0) == "auto") {
            shell.viewer_area_wind.reset();
        } else {
            if (args.size() != 2) { return reject(); }
            glm::vec2 wind{};
            for (int i = 0; i < 2; ++i) {
                const auto text = command_arg_string(args, i);
                const auto end = text.data() + text.size();
                const auto parsed = absl::from_chars(text.data(), end, wind[i]);
                if (parsed.ec != std::errc{} || parsed.ptr != end) { return reject(); }
            }
            if (!valid_weather_keys(std::array{WeatherKey{1, {.wind_x = wind.x, .wind_y = wind.y}}})) {
                return reject();
            }
            shell.viewer_area_wind = wind;
            message = fmt::format("Previewing wind ({}, {})", wind.x, wind.y);
        }
        auto result = command_result(CommandStatus::success, std::move(message));
        result.weather_preview_changed = true;
        return result;
    }
    std::string preset;
    if (command.id == "area.weather") {
        if (args.size() != 1) { return reject(); }
        preset = command_arg_string(args, 0);
    } else if (command.id == "area.weather.rain" || command.id == "area.weather.snow") {
        if (args.size() > 1) { return reject(); }
        preset = command.id == "area.weather.rain" ? "rain:" : "snow:";
        preset += args.empty() ? "0.5" : command_arg_string(args, 0);
    } else {
        if (!args.empty()) { return reject(); }
        preset = command.id.substr(std::string_view{"area.weather."}.size());
    }

    auto& current = shell.viewer_area_weather;
    auto& previous = shell.viewer_area_weather_before_clear;
    const bool cleared = current == WeatherState{};
    if (command.id == "area.weather.toggle" && cleared) {
        current = previous;
        previous.reset();
        preset = current ? "resumed" : "auto";
    } else {
        if (command.id == "area.weather.toggle") { preset = "clear"; }
        const auto weather = render::viewer::parse_weather_preset(preset);
        if (!weather && preset != "auto") { return reject(); }
        if (weather == WeatherState{}) {
            if (!cleared) { previous = current; }
        } else {
            previous.reset();
        }
        if (preset == "auto") { shell.viewer_area_wind.reset(); }
        current = weather;
    }
    auto result = command_result(CommandStatus::success, "Area weather preview " + preset);
    result.weather_preview_changed = true;
    return result;
}

} // namespace

const CommandSpec& quickbar_auto_hide_command()
{
    static const CommandSpec command{
        .id = "quickbar.auto_hide",
        .title = "Toggle Quickbar Auto-Hide",
        .description = "Show the quickbar all the time or hide it when idle",
        .category = "Gameplay",
        .usage = "quickbar.auto_hide",
    };
    return command;
}

void ToolsetBackend::bind_quickbar(PlayQuickbar& bar, std::filesystem::path overrides)
{
    register_native_command(quickbar_auto_hide_command(),
        [&bar, overrides = std::move(overrides)](const CommandInvocation& invocation, CommandContext&) {
            if (!invocation.args.empty()) {
                return command_result(CommandStatus::rejected, "Usage: quickbar.auto_hide", CommandOutputChannel::warn);
            }
            if (!toggle_quickbar_auto_hide(bar, overrides)) {
                return command_result(CommandStatus::failed, "Could not save quickbar.json. Auto-hide unchanged.", CommandOutputChannel::error);
            }
            return command_result(CommandStatus::success,
                bar.settings.auto_hide ? "Quickbar auto-hide enabled" : "Quickbar auto-hide disabled");
        });
}

CommandResult ToolsetBackend::live_console_execute(std::string_view line)
{
    // Only local settings and weather previews may use the editor command bus.
    auto parsed = terminal_.parse(line);
    if (!parsed.error.empty()) {
        return command_result(CommandStatus::rejected, std::move(parsed.error), CommandOutputChannel::warn);
    }
    if (parsed.invocation.command_id != quickbar_auto_hide_command().id
        && std::ranges::find(weather_commands, parsed.invocation.command_id, &WeatherCommand::id) == weather_commands.end()) {
        return command_result(CommandStatus::unknown_command,
            std::string{"Unknown live command: "} + std::string{line}, CommandOutputChannel::warn);
    }
    return command_bus_.execute(std::move(parsed.invocation),
        CommandContext{.source = CommandSource::terminal, .record_undo = false});
}

void ToolsetBackend::register_shell_commands()
{
    auto register_area_toggle = [&](CommandSpec spec,
                                    bool ShellController::* field,
                                    std::string enabled_message,
                                    std::string disabled_message) {
        register_native_command(std::move(spec),
            [this, field, enabled_message = std::move(enabled_message), disabled_message = std::move(disabled_message)](
                const CommandInvocation&, CommandContext&) {
                if (!shell_) {
                    return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
                }
                (shell_->*field) = !(shell_->*field);
                return command_result(CommandStatus::success,
                    (shell_->*field) ? enabled_message : disabled_message,
                    CommandOutputChannel::info);
            });
    };

    register_native_command(CommandSpec{
                                "command.undo",
                                "Undo",
                                "Undo the last edit in the active workspace tab",
                                "workspace",
                                {"undo"},
                                CommandScope::workspace,
                                CommandFlags::none,
                                "Ctrl+Z",
                                "command.undo",
                            },
        [this](const CommandInvocation&, CommandContext context) {
            if (read_only()) {
                auto* authoring = server_authoring();
                std::string error;
                if (!authoring || !submit_browser_history(*authoring, false, server::detail::network_time_ms(), error)) {
                    return command_result(CommandStatus::rejected, error.empty() ? "Server editing is unavailable" : error, CommandOutputChannel::warn);
                }
                return command_result(CommandStatus::success, "Server undo requested", CommandOutputChannel::info);
            }
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            return workspace_->undo(context);
        });

    register_native_command(CommandSpec{
                                "command.redo",
                                "Redo",
                                "Redo the last undone edit in the active workspace tab",
                                "workspace",
                                {"redo"},
                                CommandScope::workspace,
                                CommandFlags::none,
                                "Ctrl+Y",
                                "command.redo",
                            },
        [this](const CommandInvocation&, CommandContext context) {
            if (read_only()) {
                auto* authoring = server_authoring();
                std::string error;
                if (!authoring || !submit_browser_history(*authoring, true, server::detail::network_time_ms(), error)) {
                    return command_result(CommandStatus::rejected, error.empty() ? "Server editing is unavailable" : error, CommandOutputChannel::warn);
                }
                return command_result(CommandStatus::success, "Server redo requested", CommandOutputChannel::info);
            }
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            return workspace_->redo(context);
        });

    register_native_command(CommandSpec{
                                "smalls.call",
                                "Call Smalls Function",
                                "Call a named function in a loaded Smalls module",
                                "scripting",
                                {"smalls"},
                                CommandScope::global,
                                CommandFlags::authoring,
                                {},
                                "smalls.call <module> <function> [string-args...]",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!bridge_ || !bridge_->initialized()) {
                return command_result(CommandStatus::failed, "Smalls runtime unavailable", CommandOutputChannel::error);
            }
            if (invocation.args.size() < 2) {
                return command_result(CommandStatus::rejected,
                    "Usage: smalls.call <module> <function> [string-args...]",
                    CommandOutputChannel::warn);
            }

            const std::string module_path = command_arg_string(invocation.args, 0);
            const std::string function_name = command_arg_string(invocation.args, 1);
            std::vector<std::string> argument_storage;
            argument_storage.reserve(invocation.args.size() - 2);
            for (size_t i = 2; i < invocation.args.size(); ++i) {
                argument_storage.push_back(command_arg_string(invocation.args, i));
            }
            std::vector<std::string_view> arguments;
            arguments.reserve(argument_storage.size());
            for (const auto& argument : argument_storage) {
                arguments.push_back(argument);
            }

            const auto result = bridge_->invoke(module_path, function_name, arguments);
            return command_result(result.ok ? CommandStatus::success : CommandStatus::failed,
                result.message,
                result.ok ? CommandOutputChannel::script : CommandOutputChannel::error);
        });

    register_native_command(CommandSpec{
                                "workspace.open_tab",
                                "Open Workspace Tab",
                                "Open a workspace tab and make it active",
                                "workspace",
                                {"tab.open"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "workspace.open_tab <id> [title]",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            const std::string id = command_arg_string(invocation.args, 0);
            if (id.empty()) {
                return command_result(CommandStatus::rejected, "Workspace tab id required", CommandOutputChannel::warn);
            }
            std::string title = command_arg_string(invocation.args, 1);
            workspace_->open_tab(id, title);
            return command_result(CommandStatus::success, std::string{"Opened tab: "} + id);
        });

    register_native_command(CommandSpec{
                                "workspace.home",
                                "Home Tab",
                                "Open the workspace home tab",
                                "workspace",
                                {"home", "tab.home"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "workspace.home",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            const std::string title = current_project_dir_.empty()
                ? std::string{"Home"}
                : project_display_name(current_project_dir_);
            workspace_->ensure_default_tabs(title);
            return command_result(CommandStatus::success, "Opened Home", CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "workspace.activate_tab",
                                "Activate Workspace Tab",
                                "Make an existing workspace tab active",
                                "workspace",
                                {"tab.activate"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "workspace.activate_tab <id>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            const std::string id = command_arg_string(invocation.args, 0);
            if (id.empty()) {
                return command_result(CommandStatus::rejected, "Workspace tab id required", CommandOutputChannel::warn);
            }
            if (!workspace_->set_active_tab(id)) {
                return command_result(CommandStatus::rejected, std::string{"Unknown workspace tab: "} + id, CommandOutputChannel::warn);
            }
            return command_result(CommandStatus::success, std::string{"Active tab: "} + id, CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "workspace.close_tab",
                                "Close Workspace Tab",
                                "Close a workspace tab",
                                "workspace",
                                {"tab.close"},
                                CommandScope::global,
                                CommandFlags::none,
                                "Ctrl+W",
                                "workspace.close_tab [id]",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            std::string id;
            bool force = false;
            for (size_t i = 0; i < invocation.args.size(); ++i) {
                const std::string value = command_arg_string(invocation.args, i);
                if (value == "--force" || value == "force") {
                    force = true;
                } else if (id.empty()) {
                    id = value;
                }
            }
            if (id.empty()) {
                id = workspace_->active_tab_id();
            }
            if (id.empty()) {
                return command_result(CommandStatus::noop, "No workspace tab closed", CommandOutputChannel::info);
            }
            const auto close = workspace_->request_close_tab(id, force);
            if (close.needs_save_prompt()) {
                auto result = command_result(CommandStatus::rejected,
                    std::string{"Save changes before closing: "} + (close.title.empty() ? close.tab_id : close.title),
                    CommandOutputChannel::warn);
                CommandPrompt prompt;
                prompt.id = "workspace.close_tab.save";
                prompt.title = "Save changes?";
                prompt.message = "Save changes before closing " + (close.title.empty() ? close.tab_id : close.title) + "?";
                prompt.detail = close.detail;
                prompt.actions.push_back(CommandPromptAction{
                    "save",
                    "Save",
                    "workspace.save_and_close_tab",
                    {close.tab_id},
                });
                prompt.actions.push_back(CommandPromptAction{
                    "discard",
                    "Discard",
                    "workspace.close_tab",
                    {close.tab_id, "--force"},
                });
                prompt.actions.push_back(CommandPromptAction{
                    "cancel",
                    "Cancel",
                    {},
                    {},
                });
                result.prompt = std::move(prompt);
                return result;
            }
            if (!close.closed()) {
                return command_result(CommandStatus::noop, "No workspace tab closed", CommandOutputChannel::info);
            }
            return command_result(CommandStatus::success, std::string{"Closed tab: "} + id);
        });

    register_native_command(CommandSpec{
                                "workspace.save_tab",
                                "Save Workspace Tab",
                                "Save a dirty workspace tab",
                                "workspace",
                                {"tab.save"},
                                CommandScope::workspace,
                                CommandFlags::authoring,
                                "Ctrl+S",
                                "workspace.save_tab [id]",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            const std::string id = [&] {
                const std::string argument = command_arg_string(invocation.args, 0);
                return argument.empty() ? workspace_->active_tab_id() : argument;
            }();
            if (id.empty()) {
                return command_result(CommandStatus::noop, "No workspace tab to save", CommandOutputChannel::info);
            }
            const std::array<std::string_view, 1> ids{id};
            return save_workspace_documents(
                *workspace_, current_project_dir_, ids, module_object_);
        });

    register_native_command(CommandSpec{
                                "workspace.save_and_close_tab",
                                "Save and Close Workspace Tab",
                                "Save a dirty workspace tab and close it only after save succeeds",
                                "workspace",
                                {},
                                CommandScope::workspace,
                                CommandFlags::hidden | CommandFlags::authoring,
                                {},
                                "workspace.save_and_close_tab <id>",
                            },
        [this](const CommandInvocation& invocation, CommandContext context) {
            const std::string id = command_arg_string(invocation.args, 0);
            if (id.empty()) {
                return command_result(CommandStatus::rejected, "Workspace tab id required", CommandOutputChannel::warn);
            }

            auto save = execute_command("workspace.save_tab", {id}, context);
            if (!save.ok()) {
                return save;
            }

            auto close = execute_command("workspace.close_tab", {id}, context);
            close.refreshed_area_maps
                = std::move(save.refreshed_area_maps);
            return close;
        });

    register_native_command(CommandSpec{
                                "workspace.move_tab",
                                "Move Workspace Tab",
                                "Move a workspace tab to a new index",
                                "workspace",
                                {"tab.move"},
                                CommandScope::global,
                                CommandFlags::hidden,
                                {},
                                "workspace.move_tab <id> <index>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            const std::string id = command_arg_string(invocation.args, 0);
            const std::string index_text = command_arg_string(invocation.args, 1);
            if (id.empty() || index_text.empty()) {
                return command_result(CommandStatus::rejected, "Workspace tab id and target index required", CommandOutputChannel::warn);
            }
            char* end = nullptr;
            const auto target_index = static_cast<size_t>(std::strtoull(index_text.c_str(), &end, 10));
            if (!end || *end != '\0') {
                return command_result(CommandStatus::rejected, "Workspace tab target index must be numeric", CommandOutputChannel::warn);
            }
            if (!workspace_->move_tab(id, target_index)) {
                return command_result(CommandStatus::noop, "Workspace tab not moved", CommandOutputChannel::none);
            }
            return command_result(CommandStatus::success, "Workspace tab moved", CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "workspace.open_subtab",
                                "Open Workspace Sub-Tab",
                                "Open a sub-tab below a workspace tab",
                                "workspace",
                                {"subtab.open"},
                                CommandScope::global,
                                CommandFlags::hidden,
                                {},
                                "workspace.open_subtab <tab-id> <subtab-id> [title]",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            std::string tab_id = command_arg_string(invocation.args, 0);
            const std::string subtab_id = command_arg_string(invocation.args, 1);
            std::string title = command_arg_string(invocation.args, 2);
            if (tab_id.empty()) {
                tab_id = workspace_->active_tab_id();
            }
            if (tab_id.empty() || subtab_id.empty()) {
                return command_result(CommandStatus::rejected, "Workspace tab id and sub-tab id required", CommandOutputChannel::warn);
            }
            if (!workspace_->open_subtab(tab_id, subtab_id, std::move(title))) {
                return command_result(CommandStatus::rejected, "Workspace sub-tab not opened", CommandOutputChannel::warn);
            }
            return command_result(CommandStatus::success, "Workspace sub-tab opened", CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "workspace.activate_subtab",
                                "Activate Workspace Sub-Tab",
                                "Activate a sub-tab below a workspace tab",
                                "workspace",
                                {"subtab.activate"},
                                CommandScope::global,
                                CommandFlags::hidden,
                                {},
                                "workspace.activate_subtab <tab-id> <subtab-id>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            std::string tab_id = command_arg_string(invocation.args, 0);
            const std::string subtab_id = command_arg_string(invocation.args, 1);
            if (tab_id.empty()) {
                tab_id = workspace_->active_tab_id();
            }
            if (tab_id.empty() || subtab_id.empty() || !workspace_->set_active_subtab(tab_id, subtab_id)) {
                return command_result(CommandStatus::rejected, "Workspace sub-tab not activated", CommandOutputChannel::warn);
            }
            return command_result(CommandStatus::success, "Workspace sub-tab activated", CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "workspace.close_subtab",
                                "Close Workspace Sub-Tab",
                                "Close a sub-tab below a workspace tab",
                                "workspace",
                                {"subtab.close"},
                                CommandScope::global,
                                CommandFlags::hidden,
                                {},
                                "workspace.close_subtab [tab-id] [subtab-id]",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            std::string tab_id = command_arg_string(invocation.args, 0);
            std::string subtab_id = command_arg_string(invocation.args, 1);
            if (tab_id.empty()) {
                tab_id = workspace_->active_tab_id();
            }
            if (subtab_id.empty() && tab_id == workspace_->active_tab_id()) {
                if (const auto* active_subtab = workspace_->active_subtab()) {
                    subtab_id = active_subtab->id;
                }
            }
            if (tab_id.empty() || subtab_id.empty() || !workspace_->close_subtab(tab_id, subtab_id)) {
                return command_result(CommandStatus::noop, "No workspace sub-tab closed", CommandOutputChannel::none);
            }
            return command_result(CommandStatus::success, "Workspace sub-tab closed", CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "rollnw.client.palette.toggle",
                                "Toggle Command Palette",
                                "Show or hide the command palette",
                                "shell",
                                {"palette"},
                                CommandScope::global,
                                CommandFlags::none,
                                "Ctrl+Shift+P",
                                "rollnw.client.palette.toggle",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }
            shell_->set_command_palette_visible(!shell_->command_palette_visible);
            return command_result(CommandStatus::success,
                shell_->command_palette_visible ? "Command palette shown" : "Command palette hidden",
                CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "rollnw.client.terminal.toggle",
                                "Toggle Terminal",
                                "Show or hide the command terminal",
                                "shell",
                                {"terminal"},
                                CommandScope::global,
                                CommandFlags::none,
                                "`",
                                "rollnw.client.terminal.toggle",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }
            shell_->set_terminal_visible(!shell_->terminal_visible());
            return command_result(CommandStatus::success,
                shell_->terminal_visible() ? "Terminal shown" : "Terminal hidden",
                CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "rollnw.client.terminal.clear",
                                "Clear Terminal",
                                "Clear the command terminal output",
                                "shell",
                                {"clear", "cls", "terminal.clear"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "clear",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }
            shell_->clear_terminal();
            return command_result(CommandStatus::success, {}, CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "rollnw.client.output.toggle",
                                "Toggle Output Log",
                                "Show or hide the passive output log",
                                "shell",
                                {"output"},
                                CommandScope::global,
                                CommandFlags::none,
                                "Ctrl+J",
                                "rollnw.client.output.toggle",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }
            shell_->set_output_panel_visible(!shell_->output_panel_visible());
            return command_result(CommandStatus::success,
                shell_->output_panel_visible() ? "Output log shown" : "Output log hidden",
                CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "rollnw.client.object_editor.toggle",
                                "Toggle Object Editor",
                                "Show or hide properties beside the module browser or 3D viewport",
                                "shell",
                                {"editor.toggle"},
                                CommandScope::global,
                                CommandFlags::none,
                                "Ctrl+Shift+E",
                                "rollnw.client.object_editor.toggle",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }
            const auto* tab = workspace_ ? workspace_->active_tab() : nullptr;
            const bool module_browser = tab && tab->kind == WorkspaceTabKind::home;
            const bool visible = !(module_browser ? shell_->docks.module_properties_visible : shell_->docks.pane(DockRegion::right).visible);
            if (module_browser) {
                shell_->set_module_properties_visible(visible);
            } else {
                shell_->set_object_editor_visible(visible);
            }
            return command_result(CommandStatus::success,
                visible ? "Object editor shown" : "Object editor hidden",
                CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "area.toggle_lights",
                                "Toggle Area Lights",
                                "Turn authored area lights on or off in 3D viewports",
                                "viewer",
                                {},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "area.toggle_lights",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }
            shell_->viewer_area_lights_enabled = !shell_->viewer_area_lights_enabled;
            return command_result(CommandStatus::success,
                shell_->viewer_area_lights_enabled ? "Area lights enabled" : "Area lights disabled",
                CommandOutputChannel::info);
        });

    register_area_toggle(CommandSpec{
                             "area.toggle_debug",
                             "Toggle Area Debug",
                             "Show or hide area debug overlays in 3D viewports",
                             "viewer",
                             {},
                             CommandScope::global,
                             CommandFlags::none,
                             {},
                             "area.toggle_debug",
                         },
        &ShellController::viewer_area_debug_enabled, "Area debug enabled", "Area debug disabled");

    register_area_toggle(CommandSpec{
                             "area.toggle_forward_plus",
                             "Toggle Forward+",
                             "Turn Forward+ local-light clustering on or off in 3D viewports",
                             "viewer",
                             {"area.fplus"},
                             CommandScope::global,
                             CommandFlags::none,
                             {},
                             "area.toggle_forward_plus",
                         },
        &ShellController::viewer_forward_plus_enabled, "Forward+ enabled", "Forward+ disabled");

    register_native_command(CommandSpec{
                                "area.set_forward_plus_config",
                                "Set Forward+ Config",
                                "Use a fixed Forward+ cluster config in 3D viewports",
                                "viewer",
                                {},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "area.set_forward_plus_config <tile-size> <depth-slices> [max-lights-per-cluster]",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }

            const auto tile_size = parse_positive_u32(command_arg_string(invocation.args, 0));
            const auto depth_slices = parse_positive_u32(command_arg_string(invocation.args, 1));
            const std::string max_lights_text = command_arg_string(invocation.args, 2);
            const auto max_lights = max_lights_text.empty()
                ? std::optional<uint32_t>{128u}
                : parse_positive_u32(max_lights_text);
            if (!tile_size || !depth_slices || !max_lights) {
                return command_result(CommandStatus::rejected,
                    "Usage: area.set_forward_plus_config <tile-size> <depth-slices> [max-lights-per-cluster]",
                    CommandOutputChannel::warn);
            }

            shell_->viewer_forward_plus_enabled = true;
            shell_->viewer_forward_plus_auto_configure_area = false;
            shell_->viewer_forward_plus_tile_size = *tile_size;
            shell_->viewer_forward_plus_depth_slices = *depth_slices;
            shell_->viewer_forward_plus_max_lights_per_cluster = *max_lights;
            return command_result(CommandStatus::success,
                fmt::format(
                    "Forward+ config: tile={} depth={} max={}",
                    *tile_size,
                    *depth_slices,
                    *max_lights),
                CommandOutputChannel::info);
        });

    register_native_command(CommandSpec{
                                "area.reset_forward_plus_config",
                                "Reset Forward+ Config",
                                "Return area Forward+ clustering to automatic config",
                                "viewer",
                                {},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "area.reset_forward_plus_config",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }

            shell_->viewer_forward_plus_enabled = true;
            shell_->viewer_forward_plus_auto_configure_area = true;
            shell_->viewer_forward_plus_tile_size = 64u;
            shell_->viewer_forward_plus_depth_slices = 8u;
            shell_->viewer_forward_plus_max_lights_per_cluster = 128u;
            return command_result(CommandStatus::success, "Forward+ config: automatic", CommandOutputChannel::info);
        });

    register_native_command(CommandSpec{
                                "area.cycle_forward_plus_debug",
                                "Cycle Forward+ Debug",
                                "Cycle the Forward+ debug heatmap shown in 3D viewports",
                                "viewer",
                                {"area.forward_plus_debug", "fplusdebug"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "area.cycle_forward_plus_debug",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }

            shell_->viewer_forward_plus_debug_mode = next_forward_plus_debug_mode(shell_->viewer_forward_plus_debug_mode);
            return command_result(CommandStatus::success,
                std::string{"Forward+ debug: "}
                    + forward_plus_debug_mode_label(shell_->viewer_forward_plus_debug_mode),
                CommandOutputChannel::info);
        });

    register_native_command(CommandSpec{
                                "area.set_forward_plus_debug",
                                "Set Forward+ Debug",
                                "Set the Forward+ debug heatmap shown in 3D viewports",
                                "viewer",
                                {},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "area.set_forward_plus_debug <off|cluster-lights|depth-slices>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }

            const std::string mode_text = command_arg_string(invocation.args, 0);
            const auto mode = parse_forward_plus_debug_mode(mode_text);
            if (!mode) {
                return command_result(CommandStatus::rejected,
                    "Usage: area.set_forward_plus_debug <off|cluster-lights|depth-slices>",
                    CommandOutputChannel::warn);
            }

            shell_->viewer_forward_plus_debug_mode = *mode;
            return command_result(CommandStatus::success,
                std::string{"Forward+ debug: "} + forward_plus_debug_mode_label(*mode),
                CommandOutputChannel::info);
        });

    register_area_toggle(CommandSpec{
                             "area.toggle_triggers",
                             "Toggle Area Triggers",
                             "Show or hide area trigger debug geometry in 3D viewports",
                             "viewer",
                             {},
                             CommandScope::global,
                             CommandFlags::none,
                             {},
                             "area.toggle_triggers",
                         },
        &ShellController::viewer_area_triggers_enabled, "Area triggers shown", "Area triggers hidden");

    register_area_toggle(CommandSpec{
                             "area.toggle_encounters",
                             "Toggle Area Encounters",
                             "Show or hide area encounter debug geometry in 3D viewports",
                             "viewer",
                             {},
                             CommandScope::global,
                             CommandFlags::none,
                             {},
                             "area.toggle_encounters",
                         },
        &ShellController::viewer_area_encounters_enabled, "Area encounters shown", "Area encounters hidden");

    register_area_toggle(CommandSpec{
                             "area.toggle_fog",
                             "Toggle Area Fog",
                             "Show or hide authored area fog in 3D viewports",
                             "viewer",
                             {},
                             CommandScope::global,
                             CommandFlags::none,
                             {},
                             "area.toggle_fog",
                         },
        &ShellController::viewer_area_fog_enabled, "Area fog enabled", "Area fog disabled");

    register_area_toggle(CommandSpec{
                             "area.toggle_shadows",
                             "Toggle Area Shadows",
                             "Turn area shadows on or off in 3D viewports",
                             "viewer",
                             {},
                             CommandScope::global,
                             CommandFlags::none,
                             {},
                             "area.toggle_shadows",
                         },
        &ShellController::viewer_area_shadows_enabled, "Area shadows enabled", "Area shadows disabled");

    register_area_toggle(CommandSpec{
                             "area.toggle_time",
                             "Toggle Area Time",
                             "Play or pause the area day-night cycle in 3D viewports",
                             "viewer",
                             {},
                             CommandScope::global,
                             CommandFlags::none,
                             {},
                             "area.toggle_time",
                         },
        &ShellController::viewer_area_day_night_autoplay, "Area time cycle playing", "Area time cycle paused");

    for (const auto& command : weather_commands) {
        register_native_command(CommandSpec{
                                    std::string{command.id},
                                    command.title,
                                    command.description,
                                    "viewer",
                                    {},
                                    CommandScope::global,
                                    command.id == "area.weather" ? CommandFlags::hidden : CommandFlags::none,
                                    {},
                                    command.usage,
                                },
            [this, command](const CommandInvocation& invocation, CommandContext&) {
                if (!shell_) {
                    return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
                }
                return preview_area_weather(*shell_, command, invocation.args);
            });
    }

    register_native_command(CommandSpec{
                                "area.set_time",
                                "Set Area Time",
                                "Set the area day-night cycle hour and pause autoplay",
                                "viewer",
                                {},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "area.set_time <hour>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }

            const std::string hour_text = command_arg_string(invocation.args, 0);
            if (hour_text.empty()) {
                return command_result(CommandStatus::rejected,
                    "Usage: area.set_time <hour>",
                    CommandOutputChannel::warn);
            }

            errno = 0;
            char* end = nullptr;
            const double hour = std::strtod(hour_text.c_str(), &end);
            while (end && std::isspace(static_cast<unsigned char>(*end))) {
                ++end;
            }
            if (end == hour_text.c_str() || (end && *end != '\0') || errno == ERANGE
                || !std::isfinite(hour) || hour < 0.0 || hour > 24.0) {
                return command_result(CommandStatus::rejected,
                    "Area time must be an hour from 0 to 24",
                    CommandOutputChannel::warn);
            }

            shell_->viewer_area_hour = hour == 24.0 ? 0.0 : hour;
            shell_->viewer_area_day_night_autoplay = false;
            return command_result(CommandStatus::success,
                std::string{"Area time set to "} + hour_text,
                CommandOutputChannel::info);
        });

    register_native_command(CommandSpec{
                                "area.reload",
                                "Reload Area",
                                "Reload the active area in 3D viewports",
                                "viewer",
                                {},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "area.reload",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }
            ++shell_->viewer_area_reload_generation;
            return command_result(CommandStatus::success, "Area reload requested", CommandOutputChannel::info);
        });

    register_native_command(CommandSpec{
                                "rollnw.client.dock.toggle",
                                "Toggle Dock",
                                "Show or hide a shell dock",
                                "shell",
                                {"dock.toggle"},
                                CommandScope::global,
                                CommandFlags::none,
                                "Ctrl+B",
                                "rollnw.client.dock.toggle <left|bottom>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }

            DockRegion region = DockRegion::bottom;
            const std::string region_name = command_arg_string(invocation.args, 0);
            if (!region_name.empty() && !dock_region_from_string(region_name, region)) {
                return command_result(CommandStatus::rejected,
                    std::string{"Unknown dock: "} + region_name,
                    CommandOutputChannel::warn);
            }
            if (region == DockRegion::left) {
                shell_->set_left_dock_visible(!shell_->left_dock_visible());
                return command_result(CommandStatus::success,
                    shell_->left_dock_visible() ? "Left dock shown" : "Left dock hidden",
                    CommandOutputChannel::none);
            }
            if (region != DockRegion::bottom) {
                return command_result(CommandStatus::rejected,
                    std::string{"Dock not wired yet: "} + std::string(dock_region_name(region)),
                    CommandOutputChannel::warn);
            }

            shell_->set_bottom_dock_visible(!shell_->bottom_dock_visible());
            return command_result(CommandStatus::success,
                shell_->bottom_dock_visible() ? "Bottom dock shown" : "Bottom dock hidden",
                CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "rollnw.client.dock.activate",
                                "Activate Dock Widget",
                                "Show a widget in a shell dock",
                                "shell",
                                {"dock.activate"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "rollnw.client.dock.activate <bottom> <output|terminal>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }

            DockRegion region = DockRegion::bottom;
            const std::string region_name = command_arg_string(invocation.args, 0);
            const std::string widget = command_arg_string(invocation.args, 1);
            if (!dock_region_from_string(region_name, region)) {
                return command_result(CommandStatus::rejected,
                    std::string{"Unknown dock: "} + region_name,
                    CommandOutputChannel::warn);
            }
            if (region != DockRegion::bottom) {
                return command_result(CommandStatus::rejected,
                    std::string{"Dock not wired yet: "} + std::string(dock_region_name(region)),
                    CommandOutputChannel::warn);
            }
            if (!shell_->activate_bottom_dock_widget(widget)) {
                return command_result(CommandStatus::rejected,
                    std::string{"Unknown bottom dock widget: "} + widget,
                    CommandOutputChannel::warn);
            }
            return command_result(CommandStatus::success, std::string{"Bottom dock: "} + widget, CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "rollnw.client.output.channel",
                                "Toggle Output Channel",
                                "Show or hide an output log channel",
                                "shell",
                                {"output.channel", "output.toggle"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "rollnw.client.output.channel <info|warn|error|script>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!shell_) {
                return command_result(CommandStatus::failed, "Shell unavailable", CommandOutputChannel::error);
            }
            const std::string channel = command_arg_string(invocation.args, 0);
            if (!shell_->toggle_output_channel(channel)) {
                return command_result(CommandStatus::rejected,
                    std::string{"Unknown output channel: "} + channel,
                    CommandOutputChannel::warn);
            }
            return command_result(CommandStatus::success, std::string{"Output channel toggled: "} + channel, CommandOutputChannel::none);
        });

    register_native_command(CommandSpec{
                                "toolset.open",
                                "Open Module",
                                "Open a module and list its areas",
                                "module",
                                {"open", "toolset.open_module"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "toolset.open <path>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            return open_module(command_arg_string(invocation.args, 0));
        });

    register_native_command(CommandSpec{
                                "client.launcher",
                                "Return to Launcher",
                                "Return to the Play / Build / Direct start screen",
                                "workspace",
                                {"launcher", "menu"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "client.launcher",
                            },
        [](const CommandInvocation&, CommandContext&) {
            return command_result(CommandStatus::success, "Returning to launcher");
        });

    register_native_command(CommandSpec{
                                "toolset.open_project",
                                "Open Project",
                                "Open an Client project directory",
                                "project",
                                {"project.open", "open_project"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "toolset.open_project <path>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            return open_project(command_arg_string(invocation.args, 0));
        });

    register_native_command(CommandSpec{
                                "toolset.open_resource",
                                "Open Project Resource",
                                "Open a resource from the active Client project",
                                "project",
                                {"resource.open", "open_resource"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "toolset.open_resource <project-relative-path>",
                            },
        [this](const CommandInvocation& invocation, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            if (server_workspace()) { return open_server_resource(command_arg_string(invocation.args, 0)); }
            if (current_project_dir_.empty()) {
                return command_result(CommandStatus::rejected, "No project is open", CommandOutputChannel::warn);
            }

            const std::string requested_path = command_arg_string(invocation.args, 0);
            if (requested_path.empty()) {
                return command_result(CommandStatus::rejected, "Resource path required", CommandOutputChannel::warn);
            }

            namespace fs = std::filesystem;
            const fs::path input_path{requested_path};
            const fs::path target_path = input_path.is_absolute()
                ? input_path
                : current_project_dir_ / input_path;

            std::error_code ec;
            if (!fs::exists(target_path, ec)) {
                return command_result(CommandStatus::failed,
                    std::string{"Resource does not exist: "} + target_path.string(),
                    CommandOutputChannel::error);
            }
            if (fs::is_directory(target_path, ec)) {
                return command_result(CommandStatus::noop,
                    std::string{"Project folder: "} + fs::relative(target_path, current_project_dir_, ec).generic_string(),
                    CommandOutputChannel::info);
            }

            const fs::path canonical_root = fs::weakly_canonical(current_project_dir_, ec);
            if (ec) {
                return command_result(CommandStatus::failed,
                    std::string{"Failed to resolve project path: "} + current_project_dir_.string(),
                    CommandOutputChannel::error);
            }
            const fs::path canonical_target = fs::weakly_canonical(target_path, ec);
            if (ec) {
                return command_result(CommandStatus::failed,
                    std::string{"Failed to resolve resource path: "} + target_path.string(),
                    CommandOutputChannel::error);
            }

            const fs::path relative = fs::relative(canonical_target, canonical_root, ec);
            if (ec || relative.empty() || relative_path_escapes_root(relative)) {
                return command_result(CommandStatus::rejected,
                    std::string{"Resource is outside the current project: "} + target_path.string(),
                    CommandOutputChannel::warn);
            }

            const std::string relative_text = relative.generic_string();
            const std::string title = project_resource_display_name(current_project_dir_, relative);
            if (project_resource_is_area(relative)) {
                return open_area_document(relative_text, title, invocation);
            }
            if (project_resource_is_preview_blueprint(relative)) {
                workspace_->open_or_replace_tab(
                    std::string{"preview:"} + relative_text, title, WorkspaceTabKind::preview, relative_text);
                return command_result(CommandStatus::success, std::string{"Opened preview: "} + relative_text);
            }
            if (project_resource_is_dialog(relative)) {
                workspace_->open_or_replace_tab(
                    std::string{"dialog:"} + relative_text, title, WorkspaceTabKind::dialog, relative_text);
                return command_result(CommandStatus::success, std::string{"Opened dialog: "} + relative_text);
            }

            workspace_->open_or_replace_tab(
                std::string{"resource:"} + relative_text, title, WorkspaceTabKind::resource, relative_text);
            return command_result(CommandStatus::success, std::string{"Opened resource: "} + relative_text);
        });

    register_native_command(CommandSpec{
                                "toolset.select_area",
                                "Select Area",
                                "Select an area by resource reference",
                                "area",
                                {"area"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "toolset.select_area <resref>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const std::string resref = command_arg_string(invocation.args, 0);
            if (resref.empty()) {
                return command_result(CommandStatus::rejected, "Area resref required", CommandOutputChannel::warn);
            }
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            const auto area = std::find_if(loaded_areas_.begin(), loaded_areas_.end(), [&resref](const LoadedAreaEntry& entry) {
                return entry.resref == resref;
            });
            if (area == loaded_areas_.end()) {
                return command_result(CommandStatus::rejected,
                    std::string{"Unknown area: "} + resref,
                    CommandOutputChannel::warn);
            }

            const std::string title{display_name_or_resref(*area)};
            const std::string resource = area->resource.empty()
                ? area->resref + ".are"
                : area->resource;
            if (!current_project_dir_.empty()) {
                // Reuse project path validation before saving/discarding the
                // current area, including requests from the area list/cards.
                auto request = invocation;
                request.command_id = "toolset.open_resource";
                request.args.front() = CommandArg::positional_string(resource);
                return execute_command(std::move(request), context);
            }
            return open_area_document(resource, title, invocation);
        });
}

} // namespace nw::toolset
