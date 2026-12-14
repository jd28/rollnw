#include "toolset_backend_internal.hpp"

namespace nw::toolset {
using namespace backend_detail;

void ToolsetBackend::register_property_commands()
{
    auto register_variable = [&](CommandSpec spec, CommandBus::Handler local) {
        spec.flags = spec.flags | CommandFlags::server_authoring;
        register_native_command(std::move(spec), [this, local = std::move(local)](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_variables_) {
                    return command_result(CommandStatus::rejected, "Server variable selection is unavailable", CommandOutputChannel::warn);
                }
                return server_variables_(invocation, context);
            }
            return local(invocation, context);
        });
    };
    register_native_command(CommandSpec{
                                "object.details.set_locstring_text",
                                "Set Localized Text",
                                "Set one authored language entry in an active localized string",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::hidden | CommandFlags::authoring,
                                {},
                                "object.details.set_locstring_text <row-index> <runtime-language> <expected> <desired>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto row_index = parse_u32(command_arg_string(invocation.args, 0));
            const auto runtime_language = parse_u32(command_arg_string(invocation.args, 1));
            if (!row_index || !runtime_language || invocation.args.size() != 4) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.details.set_locstring_text <row-index> <runtime-language> <expected> <desired>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }
            const auto [language, feminine] = Language::to_base_id(*runtime_language);
            std::string diagnostic;
            auto edit = prepare_object_details_locstring_text_edit(
                kernel::runtime(), bridge_->active_object(), *row_index,
                command_arg_string(invocation.args, 2),
                command_arg_string(invocation.args, 3), diagnostic,
                language, feminine);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    diagnostic, CommandOutputChannel::warn);
            }
            if (!project_module_locstring_editable(
                    edit->target, current_project_dir_, diagnostic)) {
                return command_result(CommandStatus::rejected,
                    diagnostic, CommandOutputChannel::warn);
            }
            if (edit->before == edit->after) {
                return command_result(CommandStatus::noop,
                    "Localized text is already set", CommandOutputChannel::none);
            }
            ObjectLocStringEdit row{
                edit->target, std::move(edit->before), std::move(edit->after),
                ObjectLocStringEditKind::localized_text, language, feminine};
            return commit_object_locstring_edits(
                {row.target.object, {std::move(row)}},
                "Set localized text", context);
        });

    register_native_command(CommandSpec{
                                "object.details.set_locstring_strref",
                                "Set Localized String Strref",
                                "Set an active localized string's TLK reference",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::hidden | CommandFlags::authoring,
                                {},
                                "object.details.set_locstring_strref <row-index> <expected> <desired-or-empty>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto row_index = parse_u32(command_arg_string(invocation.args, 0));
            const auto expected = parse_u32(command_arg_string(invocation.args, 1));
            const auto desired = parse_locstring_strref(command_arg_string(invocation.args, 2));
            if (!row_index || !expected || !desired || invocation.args.size() != 3) {
                return command_result(CommandStatus::rejected,
                    "Strref must be empty or a decimal integer from 0 through 4294967294",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }
            std::string diagnostic;
            auto edit = prepare_object_details_locstring_strref_edit(
                kernel::runtime(), bridge_->active_object(), *row_index,
                *expected, *desired, diagnostic);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    diagnostic, CommandOutputChannel::warn);
            }
            if (!project_module_locstring_editable(
                    edit->target, current_project_dir_, diagnostic)) {
                return command_result(CommandStatus::rejected,
                    diagnostic, CommandOutputChannel::warn);
            }
            if (edit->before == edit->after) {
                return command_result(CommandStatus::noop,
                    "Localized-string strref is already set", CommandOutputChannel::none);
            }
            ObjectLocStringEdit row{
                edit->target, std::move(edit->before), std::move(edit->after),
                ObjectLocStringEditKind::strref};
            return commit_object_locstring_edits(
                {row.target.object, {std::move(row)}},
                "Set localized-string strref", context);
        });

    register_native_command(CommandSpec{
                                "object.details.set_boolean",
                                "Set Object Details Boolean",
                                "Set one explicitly editable boolean in the active object's Details",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::hidden | CommandFlags::authoring,
                                {},
                                "object.details.set_boolean <row-index> <expected-0|1> <desired-0|1>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto row_index = parse_u32(command_arg_string(invocation.args, 0));
            const auto expected = parse_assignment(command_arg_string(invocation.args, 1));
            const auto desired = parse_assignment(command_arg_string(invocation.args, 2));
            if (!row_index || !expected || !desired) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.details.set_boolean <row-index> <expected-0|1> <desired-0|1>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(
                    CommandStatus::failed, "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            std::string diagnostic;
            auto edit = prepare_object_details_boolean_edit(kernel::runtime(),
                bridge_->active_object(), *row_index, *expected ? 1 : 0, *desired, diagnostic);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    diagnostic.empty() ? "Object Details boolean edit was rejected" : std::move(diagnostic),
                    CommandOutputChannel::warn);
            }

            ObjectEditBatch batch;
            batch.kind = edit->editor
                    == ObjectDetailsEditorKind::area_weather_boolean
                ? ObjectEditKind::area_weather_boolean
                : ObjectEditKind::propset_int;
            batch.patches.push_back({
                edit->object,
                edit->propset_type,
                edit->field_index,
                edit->before,
                edit->after,
                edit->element_index,
            });
            return commit_object_edits(std::move(batch), std::move(edit->label), context);
        });

    register_native_command(CommandSpec{
                                "object.details.set_sound_position",
                                "Set Sound Placement",
                                "Set the active Sound's mutually exclusive placement mode",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::hidden | CommandFlags::authoring,
                                {},
                                "object.details.set_sound_position <row-index> <expected-0..2> <desired-0..2>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto row_index = parse_u32(
                command_arg_string(invocation.args, 0));
            const auto expected = parse_i32(
                command_arg_string(invocation.args, 1));
            const auto desired = parse_i32(
                command_arg_string(invocation.args, 2));
            if (!row_index || !expected || !desired) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.details.set_sound_position <row-index> <expected-0..2> <desired-0..2>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            std::string diagnostic;
            const auto edit = prepare_object_details_sound_position_edit(
                kernel::runtime(), bridge_->active_object(), *row_index,
                *expected, *desired, diagnostic);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    diagnostic.empty()
                        ? "Sound placement edit was rejected"
                        : std::move(diagnostic),
                    CommandOutputChannel::warn);
            }

            ObjectEditBatch batch;
            if (edit->positional_before != edit->positional_after) {
                batch.patches.push_back({
                    edit->object,
                    edit->propset_type,
                    edit->positional_field_index,
                    edit->positional_before,
                    edit->positional_after,
                });
            }
            if (edit->random_position_before
                != edit->random_position_after) {
                batch.patches.push_back({
                    edit->object,
                    edit->propset_type,
                    edit->random_position_field_index,
                    edit->random_position_before,
                    edit->random_position_after,
                });
            }
            std::sort(batch.patches.begin(), batch.patches.end(),
                [](const auto& lhs, const auto& rhs) {
                    return lhs.key < rhs.key;
                });
            return commit_object_edits(
                std::move(batch), std::move(edit->label), context);
        });

    register_native_command(CommandSpec{
                                "object.details.set_integer",
                                "Set Object Details Integer",
                                "Set one explicitly ranged integer in the active object's Details",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::hidden | CommandFlags::authoring,
                                {},
                                "object.details.set_integer <row-index> <expected> <desired>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto row_index = parse_u32(command_arg_string(invocation.args, 0));
            const auto expected = parse_i32(command_arg_string(invocation.args, 1));
            const auto desired = parse_i32(command_arg_string(invocation.args, 2));
            if (!row_index || !expected || !desired) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.details.set_integer <row-index> <expected> <desired>",
                    CommandOutputChannel::warn);
            }
            if (*expected == *desired) {
                return command_result(CommandStatus::noop,
                    "Object Details integer is already set", CommandOutputChannel::none);
            }
            if (!bridge_) {
                return command_result(
                    CommandStatus::failed, "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            std::string diagnostic;
            auto edit = prepare_object_details_integer_edit(kernel::runtime(),
                bridge_->active_object(), *row_index, *expected, *desired, diagnostic);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    diagnostic.empty() ? "Object Details integer edit was rejected" : std::move(diagnostic),
                    CommandOutputChannel::warn);
            }

            ObjectEditBatch batch;
            batch.kind = edit->editor == ObjectDetailsEditorKind::area_color
                ? ObjectEditKind::area_color
                : edit->element_index == -1
                ? ObjectEditKind::propset_int
                : ObjectEditKind::propset_int_element;
            batch.patches.push_back({
                edit->object,
                edit->propset_type,
                edit->field_index,
                edit->before,
                edit->after,
                edit->element_index,
            });
            return commit_object_edits(std::move(batch), std::move(edit->label), context);
        });

    register_variable(CommandSpec{
                          "object.variables.add",
                          "Add Object Variable",
                          "Add one integer variable to the active object",
                          "object",
                          {},
                          CommandScope::workspace,
                          CommandFlags::hidden | CommandFlags::authoring,
                          {},
                          "object.variables.add",
                      },
        [this](const CommandInvocation&, CommandContext& context) {
            if (!bridge_) {
                return command_result(
                    CommandStatus::failed, "Smalls bridge unavailable", CommandOutputChannel::error);
            }
            const ObjectHandle object = bridge_->active_object();
            ObjectVariableSnapshot snapshot;
            snapshot_object_variables(object, snapshot);
            if (snapshot.status != ObjectVariableSnapshotStatus::ready) {
                return command_result(CommandStatus::rejected,
                    snapshot.diagnostic.empty()
                        ? "Object variable data is unavailable"
                        : std::move(snapshot.diagnostic),
                    CommandOutputChannel::warn);
            }

            ObjectVariableEditBatch batch;
            batch.object = object;
            batch.kind = ObjectVariableEditKind::insert;
            batch.rows.push_back({
                .after = default_object_variable_record(
                    "variable", ObjectVariableType::integer),
            });
            return commit_object_variable_edits(
                std::move(batch), "Add Object variable", context);
        });

    register_variable(CommandSpec{
                          "object.variables.remove",
                          "Remove Object Variable",
                          "Remove one variable from the active object",
                          "object",
                          {},
                          CommandScope::workspace,
                          CommandFlags::hidden | CommandFlags::authoring,
                          {},
                          "object.variables.remove <name> <type>",
                      },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const std::string name = command_arg_string(invocation.args, 0);
            const auto type = parse_object_variable_type(
                command_arg_string(invocation.args, 1));
            if (name.empty() || !type || !bridge_) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.variables.remove <name> <integer|float|string>",
                    CommandOutputChannel::warn);
            }
            std::string diagnostic;
            auto before = find_object_variable(
                bridge_->active_object(), name, *type, diagnostic);
            if (!before) {
                return command_result(CommandStatus::rejected,
                    std::move(diagnostic), CommandOutputChannel::warn);
            }

            ObjectVariableEditBatch batch;
            batch.object = bridge_->active_object();
            batch.kind = ObjectVariableEditKind::erase;
            batch.rows.push_back({.before = std::move(*before)});
            return commit_object_variable_edits(
                std::move(batch), "Remove Object variable", context);
        });

    register_variable(CommandSpec{
                          "object.variables.rename",
                          "Rename Object Variable",
                          "Rename one variable on the active object",
                          "object",
                          {},
                          CommandScope::workspace,
                          CommandFlags::hidden | CommandFlags::authoring,
                          {},
                          "object.variables.rename <name> <type> <new-name>",
                      },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const std::string name = command_arg_string(invocation.args, 0);
            const auto type = parse_object_variable_type(
                command_arg_string(invocation.args, 1));
            const std::string desired = command_arg_string(invocation.args, 2);
            if (name.empty() || !type || desired.empty() || !bridge_) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.variables.rename <name> <integer|float|string> <new-name>",
                    CommandOutputChannel::warn);
            }
            if (name == desired) {
                return command_result(CommandStatus::noop,
                    "Object variable name is already set", CommandOutputChannel::none);
            }
            std::string diagnostic;
            auto before = find_object_variable(
                bridge_->active_object(), name, *type, diagnostic);
            if (!before) {
                return command_result(CommandStatus::rejected,
                    std::move(diagnostic), CommandOutputChannel::warn);
            }
            auto after = *before;
            after.name = desired;

            ObjectVariableEditBatch batch;
            batch.object = bridge_->active_object();
            batch.kind = ObjectVariableEditKind::replace;
            batch.rows.push_back({std::move(*before), std::move(after)});
            return commit_object_variable_edits(
                std::move(batch), "Rename Object variable", context);
        });

    register_variable(CommandSpec{
                          "object.variables.set_type",
                          "Set Object Variable Type",
                          "Change one variable type on the active object",
                          "object",
                          {},
                          CommandScope::workspace,
                          CommandFlags::hidden | CommandFlags::authoring,
                          {},
                          "object.variables.set_type <name> <expected-type> <desired-type>",
                      },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const std::string name = command_arg_string(invocation.args, 0);
            const auto expected_type = parse_object_variable_type(
                command_arg_string(invocation.args, 1));
            const auto desired_type = parse_object_variable_type(
                command_arg_string(invocation.args, 2));
            if (name.empty() || !expected_type || !desired_type || !bridge_) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.variables.set_type <name> <expected-type> <desired-type>",
                    CommandOutputChannel::warn);
            }
            if (*expected_type == *desired_type) {
                return command_result(CommandStatus::noop,
                    "Object variable type is already set", CommandOutputChannel::none);
            }
            std::string diagnostic;
            auto before = find_object_variable(
                bridge_->active_object(), name, *expected_type, diagnostic);
            if (!before) {
                return command_result(CommandStatus::rejected,
                    std::move(diagnostic), CommandOutputChannel::warn);
            }
            auto after = default_object_variable_record(name, *desired_type);

            ObjectVariableEditBatch batch;
            batch.object = bridge_->active_object();
            batch.kind = ObjectVariableEditKind::replace;
            batch.rows.push_back({std::move(*before), std::move(after)});
            return commit_object_variable_edits(
                std::move(batch), "Change Object variable type", context);
        });

    register_variable(CommandSpec{
                          "object.variables.set_value",
                          "Set Object Variable Value",
                          "Set one variable value on the active object",
                          "object",
                          {},
                          CommandScope::workspace,
                          CommandFlags::hidden | CommandFlags::authoring,
                          {},
                          "object.variables.set_value <name> <type> <value>",
                      },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const std::string name = command_arg_string(invocation.args, 0);
            const auto type = parse_object_variable_type(
                command_arg_string(invocation.args, 1));
            const std::string desired = command_arg_string(invocation.args, 2);
            if (name.empty() || !type || invocation.args.size() < 3 || !bridge_) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.variables.set_value <name> <integer|float|string> <value>",
                    CommandOutputChannel::warn);
            }
            std::string diagnostic;
            auto before = find_object_variable(
                bridge_->active_object(), name, *type, diagnostic);
            if (!before) {
                return command_result(CommandStatus::rejected,
                    std::move(diagnostic), CommandOutputChannel::warn);
            }
            auto after = *before;
            switch (*type) {
            case ObjectVariableType::integer: {
                const auto value = parse_i32(desired);
                if (!value) {
                    return command_result(CommandStatus::rejected,
                        "Integer variable value must be in the signed 32-bit range",
                        CommandOutputChannel::warn);
                }
                after.integer = *value;
                break;
            }
            case ObjectVariableType::floating: {
                const auto value = parse_finite_f32(desired);
                if (!value) {
                    return command_result(CommandStatus::rejected,
                        "Float variable value must be finite and representable as float32",
                        CommandOutputChannel::warn);
                }
                after.floating = *value;
                break;
            }
            case ObjectVariableType::string:
                after.string = desired;
                break;
            }

            ObjectVariableEditBatch batch;
            batch.object = bridge_->active_object();
            batch.kind = ObjectVariableEditKind::replace;
            batch.rows.push_back({std::move(*before), std::move(after)});
            return commit_object_variable_edits(
                std::move(batch), "Set Object variable value", context);
        });
}

} // namespace nw::toolset
