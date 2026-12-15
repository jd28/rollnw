#pragma once

#include <nw/objects/ObjectHandle.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace nw::toolset {

class WorkspaceState;

struct CommandResourceRef {
    std::string type;
    std::string resref;
};

struct CommandObjectId {
    uint64_t value = 0;
    std::string type;
};

using CommandValue = std::variant<std::monostate, std::string, int64_t, bool, CommandResourceRef, CommandObjectId>;

struct CommandArg {
    std::string name;
    CommandValue value;

    [[nodiscard]] static CommandArg positional_string(std::string value);
    [[nodiscard]] static CommandArg named_string(std::string name, std::string value);
};

using CommandArgs = std::vector<CommandArg>;

enum class CommandScope : uint8_t {
    global,
    workspace,
    renderer,
};

enum class CommandSource : uint8_t {
    palette,
    terminal,
    menu,
    shortcut,
    widget,
    renderer,
    script,
};

enum class CommandStatus : uint8_t {
    success,
    failed,
    unknown_command,
    rejected,
    noop,
    pending,
};

enum class CommandOutputChannel : uint8_t {
    none,
    info,
    warn,
    error,
    script,
};

enum class CommandFlags : uint32_t {
    none = 0,
    hidden = 1u << 0u,
    disabled = 1u << 1u,
    script = 1u << 2u,
    authoring = 1u << 3u,
    server_authoring = 1u << 4u, // Handler explicitly routes connected edits; never a script bypass.
};

[[nodiscard]] constexpr CommandFlags operator|(CommandFlags lhs, CommandFlags rhs) noexcept
{
    return static_cast<CommandFlags>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

[[nodiscard]] constexpr CommandFlags operator&(CommandFlags lhs, CommandFlags rhs) noexcept
{
    return static_cast<CommandFlags>(static_cast<uint32_t>(lhs) & static_cast<uint32_t>(rhs));
}

[[nodiscard]] constexpr bool has_flag(CommandFlags flags, CommandFlags flag) noexcept
{
    return (static_cast<uint32_t>(flags & flag) != 0u);
}

struct CommandSpec {
    std::string id;
    std::string title;
    std::string description;
    std::string category;
    std::vector<std::string> aliases;
    CommandScope scope = CommandScope::global;
    CommandFlags flags = CommandFlags::none;
    std::string default_binding;
    std::string usage;
};

struct CommandContext {
    std::string active_tab_id;
    std::vector<std::string> selection;
    std::string focused_region;
    nw::ObjectHandle area_object{};
    CommandSource source = CommandSource::palette;
    WorkspaceState* workspace = nullptr;
    bool record_undo = true;
    bool play_preview_active = false;
};

struct CommandInvocation {
    std::string command_id;
    CommandArgs args;
};

struct CommandUndoAction;

struct CommandPromptAction {
    std::string id;
    std::string label;
    std::string command_id;
    std::vector<std::string> args;
};

struct CommandPromptChoice {
    std::string value;
    std::string label;
};

struct CommandPromptField {
    std::string label;
    std::string value;
    std::vector<CommandPromptChoice> choices;
    bool directory = false;
    bool required = true;
};

struct CommandPrompt {
    std::string id;
    std::string title;
    std::string message;
    std::string detail;
    std::vector<CommandPromptAction> actions;
    // Action-only choosers use the compact command-list presentation;
    // confirmation forms retain the standard horizontal button row.
    bool action_list = false;
    // Optional authored inputs, appended to the selected action's arguments in
    // field order. The prompt owns values/choices until submit or cancellation.
    std::vector<CommandPromptField> fields;
    // Blueprint destination forms use fields 0/1 as ResRef/directory.
    std::string file_suffix;
};

struct CommandResult {
    CommandStatus status = CommandStatus::success;
    std::string message;
    CommandOutputChannel output_channel = CommandOutputChannel::info;
    std::shared_ptr<CommandUndoAction> undo_action;
    std::optional<CommandPrompt> prompt;
    // UI-thread consumers release only the derived area-map textures replaced
    // by this command. Paths remain native metadata and are not script fields.
    std::vector<std::filesystem::path> refreshed_area_maps;
    // The desktop exits only after the current input callback returns.
    bool quit_requested = false;
    // Presentation request; the client resolves its currently controlled actor.
    bool inventory_open_requested = false;
    // Preview commands only need a toolbar sync. Keep the workspace DOM intact.
    bool weather_preview_changed = false;

    [[nodiscard]] bool ok() const noexcept;
    [[nodiscard]] bool should_log() const noexcept;
};

struct CommandUndoAction {
    std::string label;
    std::function<CommandResult(CommandContext&)> undo;
    std::function<CommandResult(CommandContext&)> redo;
};

class CommandBus {
public:
    void set_read_only(bool value) noexcept { read_only_ = value; }
    using Handler = std::function<CommandResult(const CommandInvocation&, CommandContext&)>;

    [[nodiscard]] bool register_command(CommandSpec spec, Handler handler, std::string* error = nullptr);
    [[nodiscard]] std::vector<CommandSpec> list_commands(bool include_hidden = false) const;
    [[nodiscard]] const CommandSpec* find_spec(std::string_view id_or_alias) const;
    [[nodiscard]] bool has_command(std::string_view id_or_alias) const;
    [[nodiscard]] std::string resolve_id(std::string_view id_or_alias) const;

    CommandResult execute(CommandInvocation invocation, CommandContext context);
    CommandResult execute(std::string_view id_or_alias, CommandArgs args, CommandContext context);

private:
    bool read_only_ = false;
    struct CommandEntry {
        CommandSpec spec;
        Handler handler;
    };

    [[nodiscard]] const CommandEntry* find_entry(std::string_view id_or_alias) const;
    [[nodiscard]] CommandEntry* find_entry(std::string_view id_or_alias);

    std::vector<CommandEntry> entries_;
    std::unordered_map<std::string, size_t> id_to_index_;
    std::unordered_map<std::string, std::string> alias_to_id_;
};

[[nodiscard]] std::string_view command_status_name(CommandStatus status) noexcept;
[[nodiscard]] std::string_view command_output_channel_name(CommandOutputChannel channel) noexcept;
[[nodiscard]] std::string command_arg_string(const CommandArg& arg);
[[nodiscard]] std::string command_arg_string(const CommandArgs& args, size_t index);

} // namespace nw::toolset
