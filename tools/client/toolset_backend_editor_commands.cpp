#include "toolset_backend_internal.hpp"

#include <nw/util/utf8.hpp>

namespace nw::toolset {
using namespace backend_detail;

void ToolsetBackend::register_editor_commands()
{
    register_native_command(CommandSpec{
                                .id = "object.inventory.open",
                                .title = "Open Inventory",
                                .description = "Open the controlled character's equipment and inventory",
                                .category = "object",
                                .default_binding = "I",
                                .usage = "object.inventory.open",
                            },
        [](const CommandInvocation& invocation, CommandContext& context) {
            if (!invocation.args.empty() || !context.play_preview_active) {
                return command_result(CommandStatus::rejected,
                    "Start play mode to open your character's inventory", CommandOutputChannel::warn);
            }
            auto result = command_result(CommandStatus::success, {}, CommandOutputChannel::none);
            result.inventory_open_requested = true;
            return result;
        });

    register_hidden_editor_command(
        "toolset.data_objects.initialize", CommandFlags::none,
        [this](const CommandInvocation&, CommandContext&) {
            if (!ensure_data_object_editor_lists()) {
                return command_result(CommandStatus::failed, {}, CommandOutputChannel::none);
            }
            return command_result(CommandStatus::success,
                data_object_list_key_prefix(), CommandOutputChannel::none);
        });
    struct CollectionRemovalCommand {
        std::string_view id;
        std::string_view list_id;
        std::string_view label;
        ObjectType type;
    };
    static constexpr std::array removal_commands{
        CollectionRemovalCommand{"toolset.encounter.spawns.remove",
            "data.encounter.spawns", "Remove encounter spawn", ObjectType::encounter},
        CollectionRemovalCommand{"toolset.sound.resources.remove",
            "data.sound.resources", "Remove sound resource", ObjectType::sound},
    };
    for (const auto command : removal_commands) {
        register_hidden_editor_command(std::string{command.id}, CommandFlags::authoring | CommandFlags::server_authoring,
            [this, command](const CommandInvocation& invocation, CommandContext& context) {
                if (server_workspace() || read_only()) {
                    if (!server_workspace() || !server_lists_) {
                        return command_result(CommandStatus::rejected, "Server collection selection is unavailable", CommandOutputChannel::warn);
                    }
                    return server_lists_(invocation, context);
                }
                const auto object = bridge_ ? bridge_->active_object() : ObjectHandle{};
                const auto selected = ui_v1_host().get_selected(command.list_id);
                const auto prefix = data_object_list_key_prefix();
                if (object.type != command.type || prefix.empty()
                    || !selected || selected->index < 0
                    || selected->key != prefix + std::to_string(selected->index)) {
                    return command_result(CommandStatus::rejected,
                        "Select a current list entry before removing it",
                        CommandOutputChannel::warn);
                }

                CommandResult result;
                try {
                    if (command.type == ObjectType::encounter) {
                        auto before = snapshot_encounter_spawns(kernel::runtime(), object);
                        if (!before || static_cast<size_t>(selected->index) >= before->size()) {
                            return command_result(CommandStatus::rejected,
                                "The Encounter spawn selection is invalid or stale",
                                CommandOutputChannel::warn);
                        }
                        auto after = *before;
                        after.erase(after.begin() + selected->index);
                        result = replace_encounter_spawns(
                            {object, std::move(*before), std::move(after)},
                            std::string{command.label}, context);
                    } else {
                        auto before = snapshot_sound_resources(kernel::runtime(), object);
                        if (!before || static_cast<size_t>(selected->index) >= before->size()) {
                            return command_result(CommandStatus::rejected,
                                "The Sound resource selection is invalid or stale",
                                CommandOutputChannel::warn);
                        }
                        auto after = *before;
                        after.erase(after.begin() + selected->index);
                        result = replace_sound_resources(
                            {object, std::move(*before), std::move(after)},
                            std::string{command.label}, context);
                    }
                } catch (const std::bad_alloc&) {
                    return command_result(CommandStatus::failed,
                        "List removal allocation failed", CommandOutputChannel::error);
                } catch (const std::length_error&) {
                    return command_result(CommandStatus::failed,
                        "List removal exceeds container capacity", CommandOutputChannel::error);
                }
                if (result.ok()) {
                    (void)ui_v1_host().set_selected(command.list_id,
                        UiListSelection{.list_id = std::string{command.list_id}}, false);
                }
                return result;
            });
    }
    register_native_command(CommandSpec{
                                .id = "toolset.store.inventory.remove",
                                .title = "Remove Store inventory item",
                                .category = "object",
                                .scope = CommandScope::workspace,
                                .flags = CommandFlags::hidden | CommandFlags::authoring | CommandFlags::server_authoring,
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_lists_) {
                    return command_result(CommandStatus::rejected,
                        "Server Store inventory selection is unavailable", CommandOutputChannel::warn);
                }
                return server_lists_(invocation, context);
            }
            const auto object = bridge_ ? bridge_->active_object() : ObjectHandle{};
            const auto selected = ui_v1_host().get_selected("data.store.inventory");
            const auto prefix = data_object_list_key_prefix();
            auto* store = object.type == ObjectType::store ? kernel::objects().get<Store>(object) : nullptr;
            if (!store || prefix.empty() || !selected || selected->index < 0 || selected->index >= 1024) {
                return command_result(CommandStatus::rejected,
                    "Select a current Store inventory entry before removing it", CommandOutputChannel::warn);
            }
            const auto& inventory = store->inventory();
            const std::array categories{&inventory.armor, &inventory.miscellaneous,
                &inventory.potions, &inventory.rings, &inventory.weapons};
            int32_t index = 0;
            for (size_t category = 0; category < categories.size(); ++category) {
                for (const auto& entry : categories[category]->items) {
                    const auto* item = inventory_item_ptr(entry);
                    if (!item) { continue; }
                    if (index++ != selected->index) { continue; }
                    if (selected->key != prefix + std::to_string(category) + ":" + std::to_string(selected->index)) {
                        return command_result(CommandStatus::rejected,
                            "The Store inventory selection is stale", CommandOutputChannel::warn);
                    }
                    const std::array items{item->handle()};
                    auto result = remove_inventory_items(object, items, "Remove Store inventory item", context);
                    if (result.ok()) {
                        (void)ui_v1_host().set_selected("data.store.inventory",
                            UiListSelection{.list_id = "data.store.inventory"}, false);
                    }
                    return result;
                }
            }
            return command_result(CommandStatus::rejected,
                "The Store inventory selection is unavailable", CommandOutputChannel::warn);
        });
    register_native_command(CommandSpec{
                                .id = "object.inventory.remove",
                                .title = "Remove inventory item",
                                .category = "object",
                                .scope = CommandScope::workspace,
                                .flags = CommandFlags::hidden | CommandFlags::authoring | CommandFlags::server_authoring,
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_inventory_) {
                    return command_result(CommandStatus::rejected,
                        "Server inventory selection is unavailable", CommandOutputChannel::warn);
                }
                return server_inventory_(invocation, context);
            }
            const auto index = parse_u32(command_arg_string(invocation.args, 0));
            const auto owner = bridge_ ? bridge_->active_object() : ObjectHandle{};
            auto* object = kernel::objects().get_object_base(owner);
            const auto* inventory = object && (owner.type == ObjectType::creature || owner.type == ObjectType::item || owner.type == ObjectType::placeable)
                ? kernel::objects().components().find_inventory(*object)
                : nullptr;
            if (invocation.args.size() != 1 || !index || !inventory || *index >= inventory->items.size()) {
                return command_result(CommandStatus::rejected,
                    "Select a current inventory item before removing it", CommandOutputChannel::warn);
            }
            const auto* item = inventory_item_ptr(inventory->items[*index]);
            if (!item) {
                return command_result(CommandStatus::rejected,
                    "The inventory item is unavailable", CommandOutputChannel::warn);
            }
            const std::array items{item->handle()};
            return remove_inventory_items(owner, items, "Remove inventory item", context);
        });
    register_hidden_editor_command(
        "toolset.encounter.spawns.set_single", CommandFlags::authoring | CommandFlags::server_authoring,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_lists_) {
                    return command_result(CommandStatus::rejected, "Server spawn-list selection is unavailable", CommandOutputChannel::warn);
                }
                return server_lists_(invocation, context);
            }
            const auto object = bridge_ ? bridge_->active_object() : ObjectHandle{};
            const auto prefix = data_object_list_key_prefix();
            const auto index = parse_u32(command_arg_string(invocation.args, 1));
            const auto current = parse_i32(command_arg_string(invocation.args, 2));
            const auto desired = parse_i32(command_arg_string(invocation.args, 3));
            if (invocation.args.size() != 4 || object.type != ObjectType::encounter
                || prefix.empty() || !index || !current || !desired
                || (*current != 0 && *current != 1) || (*desired != 0 && *desired != 1)
                || command_arg_string(invocation.args, 0) != prefix + std::to_string(*index)) {
                return command_result(CommandStatus::rejected,
                    "The Encounter spawn checkbox is invalid or stale", CommandOutputChannel::warn);
            }
            auto before = snapshot_encounter_spawns(kernel::runtime(), object);
            if (!before || *index >= before->size() || before->size() > 1024
                || (*before)[*index].single_spawn != *current) {
                return command_result(CommandStatus::rejected,
                    "The Encounter spawn checkbox is invalid or stale", CommandOutputChannel::warn);
            }
            auto after = *before;
            after[*index].single_spawn = *desired;
            return replace_encounter_spawns({object, std::move(*before), std::move(after)},
                "Set encounter Single Spawn", context);
        });
    register_hidden_editor_command(
        "toolset.sound.resources.add", CommandFlags::authoring | CommandFlags::server_authoring,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_lists_) {
                    return command_result(CommandStatus::rejected, "Server collection selection is unavailable", CommandOutputChannel::warn);
                }
                return server_lists_(invocation, context);
            }
            if (!bridge_ || invocation.args.empty() || invocation.args.size() > 1024) {
                return command_result(CommandStatus::rejected, "Select Sound resources to add", CommandOutputChannel::warn);
            }
            std::vector<Resref> additions;
            additions.reserve(invocation.args.size());
            for (size_t i = 0; i < invocation.args.size(); ++i) {
                const auto text = command_arg_string(invocation.args, i);
                if (text.empty() || text.size() > Resref::maximum_size || text.find('\0') != text.npos || !nw::string::valid_utf8(text)) {
                    return command_result(CommandStatus::rejected, "Invalid Sound resource reference", CommandOutputChannel::warn);
                }
                additions.emplace_back(text);
            }
            auto edit = make_sound_resource_additions(kernel::runtime(), bridge_->active_object(), additions);
            if (!edit) { return command_result(CommandStatus::rejected, "The Sound resource list is invalid or full", CommandOutputChannel::warn); }
            return replace_sound_resources(std::move(*edit), "Add sound resources", context);
        });
    register_hidden_editor_command(
        "toolset.sound.resources.reorder", CommandFlags::authoring | CommandFlags::server_authoring,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_lists_) {
                    return command_result(CommandStatus::rejected, "Server collection selection is unavailable", CommandOutputChannel::warn);
                }
                return server_lists_(invocation, context);
            }
            const auto source = parse_u32(
                command_arg_string(invocation.args, 0));
            const auto destination = parse_u32(
                command_arg_string(invocation.args, 1));
            if (!source || !destination) {
                return command_result(CommandStatus::rejected,
                    "Usage: toolset.sound.resources.reorder <source-index> <destination-index>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            auto edit = make_reordered_sound_resources(kernel::runtime(),
                bridge_->active_object(), *source, *destination);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "The Sound resource reorder is invalid or stale",
                    CommandOutputChannel::warn);
            }
            return replace_sound_resources(std::move(*edit),
                "Reorder sound resources", context);
        });
    register_hidden_editor_command(
        "toolset.creature.body_parts.refresh", CommandFlags::none,
        [this](const CommandInvocation&, CommandContext&) {
            return command_result(
                refresh_creature_body_part_editor()
                    ? CommandStatus::success
                    : CommandStatus::failed,
                {}, CommandOutputChannel::none);
        });
    register_hidden_editor_command(
        "toolset.creature.body_parts.close", CommandFlags::none,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) { return command_result(CommandStatus::rejected, "Server body selection is unavailable", CommandOutputChannel::warn); }
                return server_appearances_(invocation, context);
            }
            return command_result(
                creature_body_part_editor_.close_options(ui_v1_host())
                    ? CommandStatus::success
                    : CommandStatus::failed,
                {}, CommandOutputChannel::none);
        });
    register_hidden_editor_command(
        "toolset.creature.body_parts.activate", CommandFlags::none,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) { return command_result(CommandStatus::rejected, "Server body selection is unavailable", CommandOutputChannel::warn); }
                return server_appearances_(invocation, context);
            }
            if (!creature_body_part_editor_is_current()) {
                return command_result(CommandStatus::rejected,
                    "Stale Creature body-part editor",
                    CommandOutputChannel::warn);
            }
            auto selection = parse_list_selection(invocation);
            if (!selection) {
                return command_result(CommandStatus::rejected,
                    "Invalid Creature body-part selection",
                    CommandOutputChannel::warn);
            }
            const bool activated = creature_body_part_editor_.activate_part(
                *selection, kernel::rules().creature_body_parts, ui_v1_host());
            return command_result(
                activated ? CommandStatus::success : CommandStatus::rejected,
                activated ? std::string{}
                          : "Stale Creature body-part selection",
                activated ? CommandOutputChannel::none
                          : CommandOutputChannel::warn);
        });
    register_hidden_editor_command(
        "toolset.creature.body_parts.option.activate", CommandFlags::authoring | CommandFlags::server_authoring,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) { return command_result(CommandStatus::rejected, "Server body selection is unavailable", CommandOutputChannel::warn); }
                return server_appearances_(invocation, context);
            }
            if (!creature_body_part_editor_is_current()) {
                return command_result(CommandStatus::rejected,
                    "Stale Creature body-part editor",
                    CommandOutputChannel::warn);
            }
            const auto selection = parse_list_selection(invocation);
            const auto edit = selection
                ? creature_body_part_editor_.activate_option(*selection)
                : std::nullopt;
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "Stale Creature body-part option selection",
                    CommandOutputChannel::warn);
            }

            const std::array<std::string, 2> storage{
                std::to_string(edit->part), std::to_string(edit->value)};
            const std::vector<std::string_view> args{storage[0], storage[1]};
            auto result = execute_command(
                "object.creature.set_body_part", args, context);
            if (result.ok()
                && (!creature_body_part_editor_.hide_options(ui_v1_host())
                    || !refresh_creature_body_part_editor())) {
                return command_result(CommandStatus::failed,
                    "Creature body-part editor refresh failed",
                    CommandOutputChannel::error);
            }
            return result;
        });

    const auto item_result = [](bool ok) {
        return command_result(
            ok ? CommandStatus::success : CommandStatus::failed,
            ok ? std::string{} : std::string{"Item editor operation failed"},
            ok ? CommandOutputChannel::none : CommandOutputChannel::error);
    };
    const auto item_state_result = [this, item_result](bool ok) {
        if (ok) {
            item_editor_data_model_.refresh(item_editor_.appearance_input());
        }
        return item_result(ok);
    };
    const auto stale_item_editor_result = []() {
        return command_result(CommandStatus::rejected,
            "Stale Item editor", CommandOutputChannel::warn);
    };
    register_hidden_editor_command(
        "toolset.item.initialize", CommandFlags::none,
        [this, item_result](const CommandInvocation&, CommandContext&) {
            return item_result(refresh_item_editor());
        });
    register_hidden_editor_command(
        "toolset.item.refresh", CommandFlags::none,
        [this, item_result](const CommandInvocation&, CommandContext&) {
            return item_result(refresh_item_editor());
        });
    register_hidden_editor_command(
        "toolset.item.details", CommandFlags::none,
        [this](const CommandInvocation&, CommandContext& context) {
            // Received Item inspection has no native editor snapshot. Query its
            // inventory only when selected; the server can report its absence.
            if (context.workspace && context.workspace->read_only) {
                return command_result(CommandStatus::success, "1", CommandOutputChannel::none);
            }
            if (!refresh_item_editor()) {
                return command_result(CommandStatus::failed,
                    "Item editor refresh failed", CommandOutputChannel::error);
            }
            return command_result(CommandStatus::success,
                item_editor_.has_inventory() ? "1" : "0",
                CommandOutputChannel::none);
        });
    register_hidden_editor_command(
        "toolset.item.appearance.open_model", CommandFlags::none,
        [this, item_state_result, stale_item_editor_result](
            const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            if (!item_editor_is_current()) {
                return stale_item_editor_result();
            }
            const auto part = parse_i32(command_arg_string(invocation.args, 0));
            const auto axis = parse_i32(command_arg_string(invocation.args, 1));
            return item_state_result(part && axis
                && item_editor_.open_model(
                    kernel::runtime(), *part, *axis, ui_v1_host()));
        });
    const auto reset_item_models = [this, stale_item_editor_result](
                                       std::span<const ItemEditorPart> rows, CommandContext& context) {
        if (!item_editor_is_current()) {
            return stale_item_editor_result();
        }
        if (rows.empty() || std::ranges::any_of(rows, &ItemEditorPart::split_model_variation)) {
            return command_result(CommandStatus::rejected,
                "Invalid Item variation reset", CommandOutputChannel::warn);
        }
        std::vector<ItemEditorModelEdit> edits;
        edits.reserve(rows.size());
        for (const auto& row : rows) {
            edits.push_back({row.part, row.reset_value});
        }
        std::ranges::sort(edits, {}, &ItemEditorModelEdit::part);
        std::vector<int32_t> parts, values;
        parts.reserve(edits.size());
        values.reserve(edits.size());
        for (const auto& edit : edits) {
            parts.push_back(edit.part);
            values.push_back(edit.value);
        }
        auto batch = make_item_model_part_edits(
            kernel::runtime(), item_editor_.object(), parts, values);
        if (!batch) {
            return command_result(CommandStatus::rejected,
                "Item variation reset could not be prepared", CommandOutputChannel::warn);
        }
        std::erase_if(batch->patches, [](const auto& patch) { return patch.before == patch.after; });
        auto result = commit_object_edits(std::move(*batch), "Reset Item variations", context);
        if (result.ok()) {
            if (!item_editor_.close_appearance(ui_v1_host())
                || !refresh_item_editor()) {
                return command_result(CommandStatus::failed,
                    "Item editor refresh failed", CommandOutputChannel::error);
            }
            result.message.clear();
            result.output_channel = CommandOutputChannel::none;
        }
        return result;
    };
    register_native_command(CommandSpec{
                                .id = "toolset.item.appearance.reset_model",
                                .title = "Reset Item variation",
                                .category = "editor",
                                .scope = CommandScope::workspace,
                                .flags = CommandFlags::hidden | CommandFlags::authoring | CommandFlags::server_authoring,
                            },
        [this, reset_item_models](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            const auto part = parse_i32(command_arg_string(invocation.args, 0));
            const auto rows = item_editor_.appearance_input().parts;
            const auto row = part ? std::ranges::find(rows, *part, &ItemEditorPart::part) : rows.end();
            return reset_item_models(row == rows.end()
                    ? std::span<const ItemEditorPart>{}
                    : rows.subspan(static_cast<size_t>(row - rows.begin()), 1),
                context);
        });
    register_native_command(CommandSpec{
                                .id = "toolset.item.appearance.reset_models",
                                .title = "Reset Item variations",
                                .category = "editor",
                                .scope = CommandScope::workspace,
                                .flags = CommandFlags::hidden | CommandFlags::authoring | CommandFlags::server_authoring,
                            },
        [this, reset_item_models](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            return reset_item_models(item_editor_.appearance_input().parts, context);
        });
    register_hidden_editor_command(
        "toolset.item.appearance.close", CommandFlags::none,
        [this, item_state_result](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            return item_state_result(
                item_editor_.close_appearance(ui_v1_host()));
        });
    register_hidden_editor_command(
        "toolset.item.appearance.open_color", CommandFlags::none,
        [this, item_state_result, stale_item_editor_result](
            const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            if (!item_editor_is_current()) {
                return stale_item_editor_result();
            }
            const auto part = parse_i32(command_arg_string(invocation.args, 0));
            const auto color = parse_i32(command_arg_string(invocation.args, 1));
            return item_state_result(part && color
                && item_editor_.open_color(*part, *color, ui_v1_host()));
        });
    register_hidden_editor_command(
        "toolset.item.appearance.select_color", CommandFlags::none,
        [this, item_state_result, stale_item_editor_result](
            const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            if (!item_editor_is_current()) {
                return stale_item_editor_result();
            }
            const auto color = parse_i32(command_arg_string(invocation.args, 0));
            return item_state_result(
                color && item_editor_.select_color(*color));
        });

    const auto apply_item_color = [this](int32_t value,
                                      CommandContext& context) {
        if (!item_editor_is_current()) {
            return command_result(CommandStatus::rejected,
                "Stale Item editor", CommandOutputChannel::warn);
        }
        const auto edit = item_editor_.color_edit(value);
        if (!edit) {
            return command_result(CommandStatus::rejected,
                "Invalid Item color selection", CommandOutputChannel::warn);
        }
        const std::array<std::string, 3> storage{
            std::to_string(edit->part), std::to_string(edit->color),
            std::to_string(edit->value)};
        const std::vector<std::string_view> args{
            storage[0], storage[1], storage[2]};
        auto result = execute_command("object.item.set_color", args, context);
        if (result.ok()) {
            if (!refresh_item_editor()) {
                return command_result(CommandStatus::failed,
                    "Item editor refresh failed", CommandOutputChannel::error);
            }
            result.message.clear();
            result.output_channel = CommandOutputChannel::none;
        }
        return result;
    };
    register_hidden_editor_command(
        "toolset.item.appearance.apply_color", CommandFlags::authoring | CommandFlags::server_authoring,
        [this, apply_item_color](
            const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            const auto value = parse_i32(command_arg_string(invocation.args, 0));
            return value ? apply_item_color(*value, context)
                         : command_result(CommandStatus::rejected,
                               "Invalid Item color value",
                               CommandOutputChannel::warn);
        });
    register_hidden_editor_command(
        "toolset.item.appearance.inherit_color", CommandFlags::authoring | CommandFlags::server_authoring,
        [this, apply_item_color](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            return apply_item_color(255, context);
        });
    register_hidden_editor_command(
        "toolset.item.appearance.model.activate", CommandFlags::authoring | CommandFlags::server_authoring,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            if (!item_editor_is_current()) {
                return command_result(CommandStatus::rejected,
                    "Stale Item editor", CommandOutputChannel::warn);
            }
            const auto selection = parse_list_selection(invocation);
            const auto edit = selection
                ? item_editor_.activate_model(*selection)
                : std::nullopt;
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "Stale Item model selection", CommandOutputChannel::warn);
            }
            const std::array<std::string, 2> storage{
                std::to_string(edit->part), std::to_string(edit->value)};
            const std::vector<std::string_view> args{storage[0], storage[1]};
            auto result = execute_command(
                "object.item.set_model_part", args, context);
            if (result.ok()) {
                if (!item_editor_.hide_model_options(ui_v1_host())
                    || !refresh_item_editor()) {
                    return command_result(CommandStatus::failed,
                        "Item editor refresh failed",
                        CommandOutputChannel::error);
                }
                item_editor_data_model_.request_model_focus();
                result.message.clear();
                result.output_channel = CommandOutputChannel::none;
            }
            return result;
        });
    register_hidden_editor_command(
        "toolset.item.properties.add", CommandFlags::authoring | CommandFlags::server_authoring,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace()) {
                return server_lists_
                    ? server_lists_(invocation, context)
                    : command_result(CommandStatus::rejected, "Server Item property list handler is unavailable", CommandOutputChannel::warn);
            }
            if (!item_editor_is_current()) {
                return command_result(CommandStatus::rejected,
                    "Stale Item editor", CommandOutputChannel::warn);
            }
            const auto source = item_editor_.selected_available_property(
                ui_v1_host());
            if (!source) {
                return command_result(CommandStatus::rejected,
                    "No available Item property is selected",
                    CommandOutputChannel::warn);
            }
            const int32_t inserted = static_cast<int32_t>(
                item_editor_.applied_property_count());
            const std::array<std::string, 6> storage{
                std::to_string(source->prop_type),
                std::to_string(source->subtype),
                std::to_string(source->cost_table),
                std::to_string(source->cost_value),
                std::to_string(source->param_table),
                std::to_string(source->param_value)};
            const std::vector<std::string_view> args{storage.begin(), storage.end()};
            auto result = execute_command(
                "object.item.add_property", args, context);
            if (result.ok()
                && (!item_editor_.close_property_options(ui_v1_host())
                    || !refresh_item_editor()
                    || !item_editor_.select_applied(inserted, ui_v1_host()))) {
                return command_result(CommandStatus::failed,
                    "Item property editor refresh failed",
                    CommandOutputChannel::error);
            }
            return result;
        });
    register_hidden_editor_command(
        "toolset.item.properties.remove", CommandFlags::authoring | CommandFlags::server_authoring,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace()) {
                return server_lists_
                    ? server_lists_(invocation, context)
                    : command_result(CommandStatus::rejected, "Server Item property list handler is unavailable", CommandOutputChannel::warn);
            }
            if (!item_editor_is_current()) {
                return command_result(CommandStatus::rejected,
                    "Stale Item editor", CommandOutputChannel::warn);
            }
            const auto index = item_editor_.selected_applied_property(
                ui_v1_host());
            if (!index) {
                return command_result(CommandStatus::rejected,
                    "No applied Item property is selected",
                    CommandOutputChannel::warn);
            }
            const std::string storage = std::to_string(*index);
            auto result = execute_command(
                "object.item.remove_property", {storage}, context);
            if (result.ok()) {
                if (!item_editor_.close_property_options(ui_v1_host())
                    || !refresh_item_editor()) {
                    return command_result(CommandStatus::failed,
                        "Item property editor refresh failed",
                        CommandOutputChannel::error);
                }
                const int32_t count = static_cast<int32_t>(
                    item_editor_.applied_property_count());
                const int32_t selected = count == 0
                    ? -1
                    : std::min(*index, count - 1);
                if (!item_editor_.select_applied(selected, ui_v1_host())) {
                    return command_result(CommandStatus::failed,
                        "Item property selection refresh failed",
                        CommandOutputChannel::error);
                }
            }
            return result;
        });
    register_hidden_editor_command(
        "toolset.item.properties.close", CommandFlags::none,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace()) {
                return server_lists_
                    ? server_lists_(invocation, context)
                    : command_result(CommandStatus::rejected, "Server Item property list handler is unavailable", CommandOutputChannel::warn);
            }
            return command_result(
                item_editor_.close_property_options(ui_v1_host())
                    ? CommandStatus::success
                    : CommandStatus::failed,
                {}, CommandOutputChannel::none);
        });
    register_hidden_editor_command(
        "toolset.item.properties.applied.activate", CommandFlags::none,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace()) {
                return server_lists_
                    ? server_lists_(invocation, context)
                    : command_result(CommandStatus::rejected, "Server Item property list handler is unavailable", CommandOutputChannel::warn);
            }
            if (!item_editor_is_current()) {
                return command_result(CommandStatus::rejected,
                    "Stale Item editor", CommandOutputChannel::warn);
            }
            auto selection = parse_list_selection(invocation);
            if (!selection) {
                return command_result(CommandStatus::rejected,
                    "Invalid Item property selection",
                    CommandOutputChannel::warn);
            }
            selection->cell = parse_i32(
                command_arg_string(invocation.args, 3))
                                  .value_or(-1);
            if (selection->cell == -1 || selection->cell == 0) {
                return command_result(CommandStatus::success, {},
                    CommandOutputChannel::none);
            }
            const bool opened = item_editor_.open_property_options(
                kernel::runtime(), *selection, ui_v1_host());
            return command_result(
                opened ? CommandStatus::success : CommandStatus::rejected,
                opened ? std::string{} : "Stale Item property selection",
                opened ? CommandOutputChannel::none
                       : CommandOutputChannel::warn);
        });
    register_hidden_editor_command(
        "toolset.item.properties.option.activate", CommandFlags::authoring | CommandFlags::server_authoring,
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace()) {
                return server_lists_
                    ? server_lists_(invocation, context)
                    : command_result(CommandStatus::rejected, "Server Item property list handler is unavailable", CommandOutputChannel::warn);
            }
            if (!item_editor_is_current()) {
                return command_result(CommandStatus::rejected,
                    "Stale Item editor", CommandOutputChannel::warn);
            }
            const auto selection = parse_list_selection(invocation);
            const auto edit = selection
                ? item_editor_.activate_property_option(*selection)
                : std::nullopt;
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "Stale Item property option selection",
                    CommandOutputChannel::warn);
            }
            static constexpr std::array<std::string_view, 3> fields{
                "subtype", "param", "cost"};
            const std::array<std::string, 3> storage{
                std::to_string(edit->index),
                std::string{fields[static_cast<size_t>(edit->field)]},
                std::to_string(edit->value)};
            const std::vector<std::string_view> args{
                storage[0], storage[1], storage[2]};
            auto result = execute_command(
                "object.item.set_property_value", args, context);
            if (result.ok()
                && (!item_editor_.close_property_options(ui_v1_host())
                    || !refresh_item_editor())) {
                return command_result(CommandStatus::failed,
                    "Item property editor refresh failed",
                    CommandOutputChannel::error);
            }
            return result;
        });
}

} // namespace nw::toolset
