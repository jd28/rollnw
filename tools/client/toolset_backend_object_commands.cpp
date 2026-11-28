#include "toolset_backend_internal.hpp"

namespace nw::toolset {
using namespace backend_detail;

void ToolsetBackend::register_object_commands()
{
    auto register_appearance = [&](CommandSpec spec, CommandBus::Handler local) {
        spec.flags = spec.flags | CommandFlags::server_authoring;
        register_native_command(std::move(spec), [this, local = std::move(local)](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_appearances_) {
                    return command_result(CommandStatus::rejected, "Server Appearance selection is unavailable", CommandOutputChannel::warn);
                }
                return server_appearances_(invocation, context);
            }
            return local(invocation, context);
        });
    };
    auto register_transform = [&](CommandSpec spec, CommandBus::Handler local) {
        spec.flags = spec.flags | CommandFlags::server_authoring;
        register_native_command(std::move(spec), [this, local = std::move(local)](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_transforms_) {
                    return command_result(CommandStatus::rejected, "Server transform selection is unavailable", CommandOutputChannel::warn);
                }
                return server_transforms_(invocation, context);
            }
            return local(invocation, context);
        });
    };

    const auto commit_transform = [this](const CommandInvocation& invocation, CommandContext& context, std::string label) {
        const auto active = active_transform(bridge_);
        if (!active) {
            return command_result(CommandStatus::rejected,
                "Active object is not an editable Creature, Placeable, or Item", CommandOutputChannel::warn);
        }
        const ObjectSpatialState source{.owner = active->object, .position = active->state.position, .orientation = active->state.orientation, .scale = active->state.scale};
        ObjectSpatialAssignment row;
        auto result = prepare_object_transform_commands(invocation, std::span{&source, 1}, std::span{&row, 1});
        if (result.status != CommandStatus::success) { return result; }
        auto after = active->state;
        switch (row.target.field) {
        case ObjectSpatialField::position:
            after.position = row.desired;
            break;
        case ObjectSpatialField::orientation:
            after.orientation = row.desired;
            break;
        case ObjectSpatialField::scale:
            after.scale = row.desired;
            break;
        }
        return commit_object_transform_edit({active->object, active->state, after}, std::move(label), context);
    };

    register_transform(CommandSpec{
                           "object.transform.set_position",
                           "Set Object Position",
                           "Set the active Creature, Placeable, or Item position",
                           "object",
                           {},
                           CommandScope::workspace,
                           CommandFlags::authoring,
                           {},
                           "object.transform.set_position <x> <y> <z>",
                       },
        [commit_transform](const CommandInvocation& invocation, CommandContext& context) {
            return commit_transform(invocation, context, "Move object");
        });

    register_transform(CommandSpec{
                           "object.transform.rotate",
                           "Rotate Object",
                           "Rotate the active Creature, Placeable, or Item by degrees",
                           "object",
                           {},
                           CommandScope::workspace,
                           CommandFlags::authoring,
                           {},
                           "object.transform.rotate <degrees>",
                       },
        [commit_transform](const CommandInvocation& invocation, CommandContext& context) {
            return commit_transform(invocation, context, "Rotate object");
        });

    register_transform(CommandSpec{
                           "object.transform.randomize_orientation",
                           "Randomize Object Orientation",
                           "Set a random facing for the active Creature, Placeable, or Item",
                           "object",
                           {},
                           CommandScope::workspace,
                           CommandFlags::authoring,
                           "R",
                           "object.transform.randomize_orientation",
                       },
        [commit_transform](const CommandInvocation& invocation, CommandContext& context) {
            return commit_transform(invocation, context, "Randomize object orientation");
        });

    register_transform(CommandSpec{
                           "object.transform.scale",
                           "Scale Object",
                           "Multiply the active Creature, Placeable, or Item scale",
                           "object",
                           {},
                           CommandScope::workspace,
                           CommandFlags::authoring,
                           {},
                           "object.transform.scale <positive-factor>",
                       },
        [commit_transform](const CommandInvocation& invocation, CommandContext& context) {
            return commit_transform(invocation, context, "Scale object");
        });

    register_native_command(CommandSpec{
                                "area.object.duplicate",
                                "Duplicate Area Object",
                                "Duplicate the active object in the live area",
                                "object",
                                {"duplicate"},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "area.object.duplicate",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_member_edits_) {
                    return command_result(CommandStatus::rejected, "Server duplication selection is unavailable", CommandOutputChannel::warn);
                }
                return server_member_edits_(invocation, context);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed, "Smalls bridge unavailable", CommandOutputChannel::error);
            }
            const std::array objects{bridge_->active_object()};
            const ObjectHandle area = context.area_object.type == ObjectType::area
                ? context.area_object
                : bridge_->active_area();
            return duplicate_area_objects(
                area, objects, "Duplicate area object", context);
        });

    register_native_command(CommandSpec{
                                "area.object.delete",
                                "Delete Area Object",
                                "Delete the active object from the live area",
                                "object",
                                {"delete"},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "area.object.delete",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_member_edits_) {
                    return command_result(CommandStatus::rejected, "Server deletion selection is unavailable", CommandOutputChannel::warn);
                }
                return server_member_edits_(invocation, context);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed, "Smalls bridge unavailable", CommandOutputChannel::error);
            }
            const std::array objects{bridge_->active_object()};
            const ObjectHandle area = context.area_object.type == ObjectType::area
                ? context.area_object
                : bridge_->active_area();
            return delete_area_objects(
                area, objects, "Delete area object", context);
        });

    register_appearance(CommandSpec{
                            "object.set_appearance",
                            "Set Object Appearance",
                            "Set the active Creature or Placeable appearance",
                            "object",
                            {"appearance"},
                            CommandScope::workspace,
                            CommandFlags::authoring,
                            {},
                            "object.set_appearance <appearance-id>",
                        },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto appearance = parse_u32(command_arg_string(invocation.args, 0));
            if (!appearance || *appearance > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.set_appearance <appearance-id>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed, "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            const ObjectHandle object = bridge_->active_object();
            if (object.type != ObjectType::creature && object.type != ObjectType::placeable) {
                return command_result(
                    CommandStatus::rejected, "Active object has no editable appearance", CommandOutputChannel::warn);
            }

            auto& runtime = kernel::runtime();
            const auto current = object_appearance(runtime, object);
            if (!current) {
                return command_result(CommandStatus::failed, "Object appearance is unavailable", CommandOutputChannel::error);
            }
            const int32_t desired = static_cast<int32_t>(*appearance);
            if (*current == desired) {
                return command_result(CommandStatus::noop, "Object appearance is already set", CommandOutputChannel::none);
            }

            auto edit = make_object_appearance_edit(runtime, object, desired);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "Object appearance edit could not be prepared",
                    CommandOutputChannel::warn);
            }
            return commit_object_appearance_edit(
                std::move(*edit), "Set object appearance", context);
        });

    register_appearance(CommandSpec{
                            "object.door.set_appearance",
                            "Set Door Appearance",
                            "Set the active Door appearance selector pair through Smalls policy",
                            "object",
                            {},
                            CommandScope::workspace,
                            CommandFlags::authoring,
                            {},
                            "object.door.set_appearance <appearance-id> <generic-type-id>",
                        },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto appearance = parse_u32(command_arg_string(invocation.args, 0));
            const auto generic_type = parse_u32(command_arg_string(invocation.args, 1));
            constexpr auto max_selector = static_cast<uint32_t>(
                std::numeric_limits<int32_t>::max());
            if (!appearance || !generic_type
                || *appearance > max_selector || *generic_type > max_selector) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.door.set_appearance <appearance-id> <generic-type-id>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            const ObjectHandle object = bridge_->active_object();
            if (object.type != ObjectType::door) {
                return command_result(CommandStatus::rejected,
                    "Active object is not a Door", CommandOutputChannel::warn);
            }

            auto& runtime = kernel::runtime();
            const auto current = door_appearance(runtime, object);
            if (!current) {
                return command_result(CommandStatus::failed,
                    "Door appearance is unavailable", CommandOutputChannel::error);
            }
            const ObjectAppearanceSelectors desired{
                static_cast<int32_t>(*appearance),
                static_cast<int32_t>(*generic_type),
            };
            if (*current == desired) {
                return command_result(CommandStatus::noop,
                    "Door appearance is already set", CommandOutputChannel::none);
            }

            auto edit = make_door_appearance_edit(
                runtime, object, desired.appearance, desired.generic_type);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "Door appearance edit could not be prepared",
                    CommandOutputChannel::warn);
            }
            return commit_object_appearance_edit(
                std::move(*edit), "Set Door appearance", context);
        });

    register_appearance(CommandSpec{
                            "object.item.set_model_part",
                            "Set Item Model Part",
                            "Set one active Item visual model part through Smalls policy",
                            "object",
                            {},
                            CommandScope::workspace,
                            CommandFlags::authoring,
                            {},
                            "object.item.set_model_part <part-id> <model-value>",
                        },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto part = parse_i32(command_arg_string(invocation.args, 0));
            const auto value = parse_i32(command_arg_string(invocation.args, 1));
            if (!part || !value || !bridge_) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.item.set_model_part <part-id> <model-value>",
                    CommandOutputChannel::warn);
            }
            const ObjectHandle object = bridge_->active_object();
            const std::array parts{*part};
            const std::array values{*value};
            auto batch = make_item_model_part_edits(
                kernel::runtime(), object, parts, values);
            if (!batch) {
                return command_result(CommandStatus::rejected,
                    "Active Item does not expose that model part",
                    CommandOutputChannel::warn);
            }
            if (batch->patches.front().before == *value) {
                return command_result(CommandStatus::noop,
                    "Item model part is already set", CommandOutputChannel::none);
            }
            return commit_object_edits(
                std::move(*batch), "Set Item model part", context);
        });

    register_appearance(CommandSpec{
                            "object.item.set_color",
                            "Set Item Color",
                            "Set one active Item PLT color through Smalls policy",
                            "object",
                            {},
                            CommandScope::workspace,
                            CommandFlags::authoring,
                            {},
                            "object.item.set_color <part-id> <color-id> <palette-value>",
                        },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto part = parse_i32(command_arg_string(invocation.args, 0));
            const auto color = parse_i32(command_arg_string(invocation.args, 1));
            const auto value = parse_i32(command_arg_string(invocation.args, 2));
            if (!part || !color || !value || !bridge_) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.item.set_color <part-id> <color-id> <palette-value>",
                    CommandOutputChannel::warn);
            }
            const ObjectHandle object = bridge_->active_object();
            const std::array parts{*part};
            const std::array colors{*color};
            const std::array values{*value};
            auto batch = make_item_color_edits(
                kernel::runtime(), object, parts, colors, values);
            if (!batch) {
                return command_result(CommandStatus::rejected,
                    "Active Item does not expose that color row",
                    CommandOutputChannel::warn);
            }
            if (batch->patches.front().before == *value) {
                return command_result(CommandStatus::noop,
                    "Item color is already set", CommandOutputChannel::none);
            }
            return commit_object_edits(
                std::move(*batch), "Set Item color", context);
        });

    register_native_command(CommandSpec{
                                "object.item.add_property",
                                "Add Item Property",
                                "Add one valid property to the active Item",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "object.item.add_property <type> <subtype> <cost-table> <cost-value> <param-table> <param-value>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace()) {
                return server_lists_
                    ? server_lists_(invocation, context)
                    : command_result(CommandStatus::rejected, "Server Item property handler is unavailable", CommandOutputChannel::warn);
            }
            const auto prop_type = parse_i32(command_arg_string(invocation.args, 0));
            const auto subtype = parse_i32(command_arg_string(invocation.args, 1));
            const auto cost_table = parse_i32(command_arg_string(invocation.args, 2));
            const auto cost_value = parse_i32(command_arg_string(invocation.args, 3));
            const auto param_table = parse_i32(command_arg_string(invocation.args, 4));
            const auto param_value = parse_i32(command_arg_string(invocation.args, 5));
            if (!prop_type || !subtype || !cost_table || !cost_value
                || !param_table || !param_value || !bridge_) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.item.add_property <type> <subtype> <cost-table> <cost-value> <param-table> <param-value>",
                    CommandOutputChannel::warn);
            }
            const ItemPropertyRecord record{
                .prop_type = *prop_type,
                .subtype = *subtype,
                .cost_table = *cost_table,
                .cost_value = *cost_value,
                .param_table = *param_table,
                .param_value = *param_value,
            };
            const ObjectHandle object = bridge_->active_object();
            const auto properties = snapshot_item_property_records(
                kernel::runtime(), object);
            if (!properties) {
                return command_result(CommandStatus::rejected,
                    "Active object is not an Item",
                    CommandOutputChannel::warn);
            }
            ItemPropertyEditBatch batch{
                .item = object,
                .kind = ItemPropertyEditKind::insert,
            };
            batch.rows.push_back({
                .index = static_cast<int32_t>(properties->size()),
                .after = record,
            });
            return commit_item_property_edits(
                std::move(batch), "Add Item property", context);
        });

    register_native_command(CommandSpec{
                                "object.item.remove_property",
                                "Remove Item Property",
                                "Remove one property from the active Item",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "object.item.remove_property <property-index>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace()) {
                return server_lists_
                    ? server_lists_(invocation, context)
                    : command_result(CommandStatus::rejected, "Server Item property handler is unavailable", CommandOutputChannel::warn);
            }
            const auto index = parse_i32(command_arg_string(invocation.args, 0));
            if (!index || *index < 0 || !bridge_) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.item.remove_property <property-index>",
                    CommandOutputChannel::warn);
            }
            const ObjectHandle object = bridge_->active_object();
            const auto properties = snapshot_item_property_records(
                kernel::runtime(), object);
            if (!properties || static_cast<size_t>(*index) >= properties->size()) {
                return command_result(CommandStatus::rejected,
                    "Item property index is unavailable",
                    CommandOutputChannel::warn);
            }
            ItemPropertyEditBatch batch{
                .item = object,
                .kind = ItemPropertyEditKind::remove,
            };
            batch.rows.push_back({
                .index = *index,
                .before = (*properties)[static_cast<size_t>(*index)],
            });
            return commit_item_property_edits(
                std::move(batch), "Remove Item property", context);
        });

    register_native_command(CommandSpec{
                                "object.item.set_property_value",
                                "Set Item Property Value",
                                "Set one subtype, parameter, or cost option on an active Item property",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "object.item.set_property_value <property-index> <subtype|param|cost> <value>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace()) {
                return server_lists_
                    ? server_lists_(invocation, context)
                    : command_result(CommandStatus::rejected, "Server Item property handler is unavailable", CommandOutputChannel::warn);
            }
            const auto index = parse_i32(command_arg_string(invocation.args, 0));
            const std::string field_name = command_arg_string(invocation.args, 1);
            const auto value = parse_i32(command_arg_string(invocation.args, 2));
            int32_t field = -1;
            if (field_name == "subtype") { field = 0; }
            if (field_name == "param") { field = 1; }
            if (field_name == "cost") { field = 2; }
            if (!index || !value || *index < 0 || field < 0 || !bridge_) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.item.set_property_value <property-index> <subtype|param|cost> <value>",
                    CommandOutputChannel::warn);
            }
            const ObjectHandle object = bridge_->active_object();
            const auto properties = snapshot_item_property_records(
                kernel::runtime(), object);
            if (!properties || static_cast<size_t>(*index) >= properties->size()) {
                return command_result(CommandStatus::rejected,
                    "Item property index is unavailable",
                    CommandOutputChannel::warn);
            }
            ItemPropertyEditRow row{
                .index = *index,
                .field = field,
                .before = (*properties)[static_cast<size_t>(*index)],
            };
            row.after = row.before;
            if (field == 0) { row.after.subtype = *value; }
            if (field == 1) { row.after.param_value = *value; }
            if (field == 2) { row.after.cost_value = *value; }
            if (row.before == row.after) {
                return command_result(CommandStatus::noop,
                    "Item property value is already set", CommandOutputChannel::none);
            }
            ItemPropertyEditBatch batch{
                .item = object,
                .kind = ItemPropertyEditKind::value,
                .rows = {row},
            };
            return commit_item_property_edits(
                std::move(batch), "Set Item property value", context);
        });

    register_appearance(CommandSpec{
                            "object.creature.set_body_part",
                            "Set Creature Body Part",
                            "Set one dynamic Creature body-part model value",
                            "object",
                            {},
                            CommandScope::workspace,
                            CommandFlags::authoring,
                            {},
                            "object.creature.set_body_part <part-id> <model-value>",
                        },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto part = parse_u32(command_arg_string(invocation.args, 0));
            const auto value = parse_u32(command_arg_string(invocation.args, 1));
            if (!part || !value
                || *value > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.set_body_part <part-id> <model-value>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable",
                    CommandOutputChannel::error);
            }

            const ObjectHandle object = bridge_->active_object();
            if (object.type != ObjectType::creature) {
                return command_result(CommandStatus::rejected,
                    "Active object is not a Creature",
                    CommandOutputChannel::warn);
            }

            auto& runtime = kernel::runtime();
            const auto current = editable_creature_body_parts(runtime, object);
            if (current.empty()) {
                return command_result(CommandStatus::rejected,
                    "Active Creature appearance has no editable body parts",
                    CommandOutputChannel::warn);
            }
            if (*part >= current.size()) {
                return command_result(CommandStatus::rejected,
                    "Creature body-part id is outside the active Smalls body-part row",
                    CommandOutputChannel::warn);
            }

            const int32_t desired = static_cast<int32_t>(*value);
            if (current[*part] == desired) {
                return command_result(CommandStatus::noop,
                    "Creature body part is already set",
                    CommandOutputChannel::none);
            }

            ObjectEditBatch batch;
            batch.kind = ObjectEditKind::creature_body_part;
            batch.patches.push_back({object, {}, *part, current[*part], desired});
            return commit_object_edits(
                std::move(batch), "Set Creature body part", context);
        });

    register_appearance(CommandSpec{
                            "object.creature.set_color",
                            "Set Creature Color",
                            "Set one dynamic Creature PLT color",
                            "object",
                            {},
                            CommandScope::workspace,
                            CommandFlags::authoring,
                            {},
                            "object.creature.set_color <color-id> <palette-value>",
                        },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const auto color = parse_u32(command_arg_string(invocation.args, 0));
            const auto value = parse_u32(command_arg_string(invocation.args, 1));
            if (!color || !value
                || *value > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.set_color <color-id> <palette-value>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable",
                    CommandOutputChannel::error);
            }

            const ObjectHandle object = bridge_->active_object();
            if (object.type != ObjectType::creature) {
                return command_result(CommandStatus::rejected,
                    "Active object is not a Creature",
                    CommandOutputChannel::warn);
            }

            auto& runtime = kernel::runtime();
            const auto current = editable_creature_colors(runtime, object);
            if (current.empty()) {
                return command_result(CommandStatus::rejected,
                    "Active Creature appearance has no editable PLT colors",
                    CommandOutputChannel::warn);
            }
            if (*color >= current.size()) {
                return command_result(CommandStatus::rejected,
                    "Creature color id is outside the active Smalls color row",
                    CommandOutputChannel::warn);
            }

            const int32_t desired = static_cast<int32_t>(*value);
            if (current[*color] == desired) {
                return command_result(CommandStatus::noop,
                    "Creature color is already set",
                    CommandOutputChannel::none);
            }

            ObjectEditBatch batch;
            batch.kind = ObjectEditKind::creature_color;
            batch.patches.push_back({object, {}, *color, current[*color], desired});
            return commit_object_edits(
                std::move(batch), "Set Creature color", context);
        });

    register_appearance(CommandSpec{
                            "object.creature.set_accessory",
                            "Set Creature Accessory",
                            "Set the active Creature wings or tail",
                            "object",
                            {},
                            CommandScope::workspace,
                            CommandFlags::authoring,
                            {},
                            "object.creature.set_accessory <wings|tail> <model-row>",
                        },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            const std::string accessory_name = command_arg_string(invocation.args, 0);
            uint32_t accessory = 0;
            if (accessory_name == "wings") {
                accessory = 0;
            } else if (accessory_name == "tail") {
                accessory = 1;
            } else {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.set_accessory <wings|tail> <model-row>",
                    CommandOutputChannel::warn);
            }
            const auto value = parse_u32(command_arg_string(invocation.args, 1));
            if (!value || *value > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.set_accessory <wings|tail> <model-row>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable",
                    CommandOutputChannel::error);
            }

            const ObjectHandle object = bridge_->active_object();
            if (object.type != ObjectType::creature) {
                return command_result(CommandStatus::rejected,
                    "Active object is not a Creature",
                    CommandOutputChannel::warn);
            }

            auto& runtime = kernel::runtime();
            const auto current = editable_creature_accessories(runtime, object);
            if (accessory >= current.size()) {
                return command_result(CommandStatus::rejected,
                    "Active Creature has no editable accessory state",
                    CommandOutputChannel::warn);
            }

            const int32_t desired = static_cast<int32_t>(*value);
            if (current[accessory] == desired) {
                return command_result(CommandStatus::noop,
                    "Creature accessory is already set",
                    CommandOutputChannel::none);
            }

            ObjectEditBatch batch;
            batch.kind = ObjectEditKind::creature_accessory;
            batch.patches.push_back({object, {}, accessory, current[accessory], desired});
            return commit_object_edits(
                std::move(batch), "Set Creature accessory", context);
        });

    register_native_command(CommandSpec{
                                .id = "object.creature.add_class",
                                .title = "Add Creature Class",
                                .description = "Choose a class in a server workspace; add a random unassigned class locally",
                                .category = "object",
                                .scope = CommandScope::workspace,
                                .flags = CommandFlags::authoring | CommandFlags::server_authoring,
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_class_commands_) { return command_result(CommandStatus::rejected, "Server Classes selection is unavailable", CommandOutputChannel::warn); }
                return server_class_commands_(invocation, context);
            }
            if (!invocation.args.empty()) {
                return command_result(CommandStatus::rejected, "Usage: object.creature.add_class", CommandOutputChannel::warn);
            }
            const auto object = bridge_ ? bridge_->active_object() : ObjectHandle{};
            const auto current = editable_creature_class_slots(kernel::runtime(), object);
            if (current.size() != 16) {
                return command_result(CommandStatus::rejected, "Active Creature classes are unavailable", CommandOutputChannel::warn);
            }
            uint32_t slot = 0;
            while (slot < 8 && (current[2 * slot] != -1 || current[2 * slot + 1] != 0)) {
                ++slot;
            }
            if (slot == 8) {
                return command_result(CommandStatus::rejected, "All eight Creature class slots are assigned", CommandOutputChannel::warn);
            }
            std::vector<CommandPromptChoice> available;
            std::string error;
            if (!load_creature_class_choices(object, available, error)) {
                return command_result(CommandStatus::rejected, error, CommandOutputChannel::warn);
            }
            thread_local std::mt19937 generator{std::random_device{}()};
            const auto& choice = available[std::uniform_int_distribution<size_t>{0, available.size() - 1}(generator)];
            const auto selected = parse_i32(choice.value);
            if (!selected) {
                return command_result(CommandStatus::rejected, "Invalid Creature class ID", CommandOutputChannel::warn);
            }
            ObjectEditBatch batch;
            batch.kind = ObjectEditKind::creature_class_slot;
            batch.patches = {{object, {}, 2 * slot, -1, *selected}, {object, {}, 2 * slot + 1, 0, 1}};
            return commit_creature_class_edits(std::move(batch), "Add Creature class", context);
        });

    register_native_command(CommandSpec{
                                .id = "object.creature.remove_class",
                                .title = "Remove Creature Class",
                                .description = "Clear an assigned Creature class slot and its level",
                                .category = "object",
                                .scope = CommandScope::workspace,
                                .flags = CommandFlags::authoring | CommandFlags::server_authoring,
                                .usage = "object.creature.remove_class <class-slot>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_class_commands_) { return command_result(CommandStatus::rejected, "Server Classes selection is unavailable", CommandOutputChannel::warn); }
                return server_class_commands_(invocation, context);
            }
            const auto slot = parse_u32(command_arg_string(invocation.args, 0));
            if (invocation.args.size() != 1 || !slot || *slot >= 8) {
                return command_result(CommandStatus::rejected, "Usage: object.creature.remove_class <class-slot>", CommandOutputChannel::warn);
            }
            const auto object = bridge_ ? bridge_->active_object() : ObjectHandle{};
            const auto current = editable_creature_class_slots(kernel::runtime(), object);
            if (current.size() != 16 || current[2 * *slot] < 0 || current[2 * *slot + 1] <= 0) {
                return command_result(CommandStatus::rejected, "Creature class slot is unavailable", CommandOutputChannel::warn);
            }
            ObjectEditBatch batch;
            batch.kind = ObjectEditKind::creature_class_slot;
            batch.patches = {{object, {}, 2 * *slot, current[2 * *slot], -1},
                {object, {}, 2 * *slot + 1, current[2 * *slot + 1], 0}};
            return commit_creature_class_edits(std::move(batch), "Remove Creature class", context);
        });

    const CommandBus::Handler set_creature_class = [this](const CommandInvocation& invocation, CommandContext& context) {
        if (server_workspace() || read_only()) {
            if (!server_workspace() || !server_class_commands_) { return command_result(CommandStatus::rejected, "Server Classes selection is unavailable", CommandOutputChannel::warn); }
            return server_class_commands_(invocation, context);
        }
        const auto slot = parse_u32(command_arg_string(invocation.args, 0));
        if (invocation.args.size() != 2 || !slot || *slot >= 8) {
            return command_result(CommandStatus::rejected, "Usage: object.creature.set_class <class-slot> <class-id>", CommandOutputChannel::warn);
        }
        const auto object = bridge_ ? bridge_->active_object() : ObjectHandle{};
        const auto current = editable_creature_class_slots(kernel::runtime(), object);
        if (current.size() != 16 || current[2 * *slot] < 0 || current[2 * *slot + 1] <= 0) {
            return command_result(CommandStatus::rejected, "Creature class slot is unavailable", CommandOutputChannel::warn);
        }
        const auto selected = parse_i32(command_arg_string(invocation.args, 1));
        if (!selected || *selected < 0) {
            return command_result(CommandStatus::rejected, "Invalid Creature class ID", CommandOutputChannel::warn);
        }
        if (current[2 * *slot] == *selected) {
            return command_result(CommandStatus::noop, "Creature class is already set", CommandOutputChannel::none);
        }
        ObjectEditBatch batch;
        batch.kind = ObjectEditKind::creature_class_slot;
        batch.patches.push_back({object, {}, 2 * *slot, current[2 * *slot], *selected});
        return commit_creature_class_edits(std::move(batch), "Change Creature class", context);
    };
    register_native_command(CommandSpec{
                                .id = "object.creature.set_class",
                                .title = "Change Creature Class",
                                .description = "Replace an assigned Creature class while keeping its level",
                                .category = "object",
                                .scope = CommandScope::workspace,
                                .flags = CommandFlags::authoring | CommandFlags::server_authoring,
                                .usage = "object.creature.set_class <class-slot> <class-id>",
                            },
        set_creature_class);
    register_native_command(CommandSpec{
                                "object.creature.adjust_class_level",
                                "Adjust Creature Class Level",
                                "Increase or decrease one active Creature class level through Smalls policy",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "object.creature.adjust_class_level <class-slot> <-1|1>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_class_commands_) { return command_result(CommandStatus::rejected, "Server Classes selection is unavailable", CommandOutputChannel::warn); }
                return server_class_commands_(invocation, context);
            }

            const auto slot = parse_u32(command_arg_string(invocation.args, 0));
            const auto delta = parse_i32(command_arg_string(invocation.args, 1));
            if (!slot || *slot >= 8 || !delta || (*delta != -1 && *delta != 1)) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.adjust_class_level <class-slot> <-1|1>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            const ObjectHandle object = bridge_->active_object();
            if (object.type != ObjectType::creature) {
                return command_result(CommandStatus::rejected,
                    "Active object is not a Creature", CommandOutputChannel::warn);
            }

            auto& runtime = kernel::runtime();
            const auto current = editable_creature_class_levels(runtime, object);
            if (current.size() != 8 || current[*slot] <= 0) {
                return command_result(CommandStatus::rejected,
                    "Creature class slot is unavailable", CommandOutputChannel::warn);
            }
            const int64_t desired = static_cast<int64_t>(current[*slot]) + *delta;
            if (desired < std::numeric_limits<int32_t>::min()
                || desired > std::numeric_limits<int32_t>::max()) {
                return command_result(CommandStatus::rejected,
                    "Creature class level is outside its valid range", CommandOutputChannel::warn);
            }

            ObjectEditBatch batch;
            batch.kind = ObjectEditKind::creature_class_level;
            batch.patches.push_back({object, {}, *slot, current[*slot], static_cast<int32_t>(desired)});
            return commit_object_edits(
                std::move(batch), "Adjust Creature class level", context);
        });

    register_native_command(CommandSpec{
                                "object.creature.set_feat",
                                "Set Creature Feat",
                                "Assign or remove a feat on the active Creature",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "object.creature.set_feat <feat-id> <0|1>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_feats_) {
                    return command_result(CommandStatus::rejected, "Server Feats selection is unavailable", CommandOutputChannel::warn);
                }
                return server_feats_(invocation, context);
            }
            const auto feat_id = parse_u32(command_arg_string(invocation.args, 0));
            const auto assigned = parse_assignment(command_arg_string(invocation.args, 1));
            if (!feat_id || !assigned) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.set_feat <feat-id> <0|1>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed, "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            const ObjectHandle object = bridge_->active_object();
            if (object.type != ObjectType::creature) {
                return command_result(CommandStatus::rejected, "Active object is not a Creature", CommandOutputChannel::warn);
            }

            auto& runtime = kernel::runtime();
            const auto current = creature_has_feat(runtime, object, *feat_id);
            if (!current) {
                return command_result(CommandStatus::rejected, "Feat assignment is unavailable", CommandOutputChannel::warn);
            }
            if (*current == *assigned) {
                return command_result(CommandStatus::noop, "Creature feat assignment is already set", CommandOutputChannel::none);
            }

            ObjectEditBatch batch;
            batch.kind = ObjectEditKind::creature_feat;
            batch.patches.push_back({object, {}, *feat_id, *current ? 1 : 0, *assigned ? 1 : 0});
            return commit_object_edits(std::move(batch), "Set Creature feat", context);
        });

    register_native_command(CommandSpec{
                                "object.creature.set_known_spell",
                                "Set Creature Known Spell",
                                "Assign or remove one known spell through Smalls policy",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "object.creature.set_known_spell <class-id> <spell-id> <0|1>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_spells_) {
                    return command_result(CommandStatus::rejected, "Server Spells selection is unavailable", CommandOutputChannel::warn);
                }
                return server_spells_(invocation, context);
            }
            const auto class_id = parse_u32(command_arg_string(invocation.args, 0));
            const auto spell_id = parse_u32(command_arg_string(invocation.args, 1));
            const auto known = parse_assignment(command_arg_string(invocation.args, 2));
            if (!class_id || !spell_id || !known
                || *class_id > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
                || *spell_id > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.set_known_spell <class-id> <spell-id> <0|1>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            auto edit = make_creature_known_spell_edit(kernel::runtime(),
                bridge_->active_object(), static_cast<int32_t>(*class_id),
                static_cast<int32_t>(*spell_id), *known);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "Known spell is invalid, unavailable, or already set",
                    CommandOutputChannel::warn);
            }
            return commit_creature_spell_edits(
                std::move(*edit), "Set Creature known spell", context);
        });

    register_native_command(CommandSpec{
                                "object.creature.adjust_memorized_spell",
                                "Adjust Creature Memorized Spell",
                                "Add or remove one memorized spell use through Smalls policy",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "object.creature.adjust_memorized_spell <class-id> <spell-id> <metamagic> <-1|1>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_spells_) {
                    return command_result(CommandStatus::rejected, "Server Spells selection is unavailable", CommandOutputChannel::warn);
                }
                return server_spells_(invocation, context);
            }
            const auto class_id = parse_u32(command_arg_string(invocation.args, 0));
            const auto spell_id = parse_u32(command_arg_string(invocation.args, 1));
            const auto metamagic = parse_u32(command_arg_string(invocation.args, 2));
            const auto delta = parse_i32(command_arg_string(invocation.args, 3));
            if (!class_id || !spell_id || !metamagic || !delta
                || *class_id > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
                || *spell_id > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
                || *metamagic > 255 || (*delta != -1 && *delta != 1)) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.adjust_memorized_spell <class-id> <spell-id> <metamagic> <-1|1>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            auto edit = make_creature_memorized_spell_edit(kernel::runtime(),
                bridge_->active_object(), static_cast<int32_t>(*class_id),
                static_cast<int32_t>(*spell_id), static_cast<int32_t>(*metamagic), *delta);
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "Memorized spell change is invalid or unavailable",
                    CommandOutputChannel::warn);
            }
            return commit_creature_spell_edits(
                std::move(*edit), "Adjust Creature memorized spell", context);
        });

    register_native_command(CommandSpec{
                                "object.creature.equip_inventory_item",
                                "Equip Creature Inventory Item",
                                "Equip one inventory row into a Creature slot",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "object.creature.equip_inventory_item <inventory-index> <slot-index>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_inventory_) {
                    return command_result(CommandStatus::rejected, "Server inventory selection is unavailable", CommandOutputChannel::warn);
                }
                return server_inventory_(invocation, context);
            }
            const auto inventory_index = parse_u32(command_arg_string(invocation.args, 0));
            const auto slot_index = parse_u32(command_arg_string(invocation.args, 1));
            if (!inventory_index || !slot_index || *slot_index >= 18) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.equip_inventory_item <inventory-index> <slot-index>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            auto edit = make_creature_inventory_equip_edit(
                bridge_->active_object(), *inventory_index, static_cast<EquipIndex>(*slot_index));
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "Cannot equip item: stale selection, incompatible slot, or insufficient inventory space",
                    CommandOutputChannel::warn);
            }
            return commit_creature_inventory_edits(
                std::move(*edit), "Equip Creature item", context);
        });

    register_native_command(CommandSpec{
                                "object.creature.unequip_slot",
                                "Unequip Creature Slot",
                                "Move one equipped Creature item into inventory",
                                "object",
                                {},
                                CommandScope::workspace,
                                CommandFlags::authoring | CommandFlags::server_authoring,
                                {},
                                "object.creature.unequip_slot <slot-index>",
                            },
        [this](const CommandInvocation& invocation, CommandContext& context) {
            if (server_workspace() || read_only()) {
                if (!server_workspace() || !server_inventory_) {
                    return command_result(CommandStatus::rejected, "Server inventory selection is unavailable", CommandOutputChannel::warn);
                }
                return server_inventory_(invocation, context);
            }
            const auto slot_index = parse_u32(command_arg_string(invocation.args, 0));
            if (!slot_index || *slot_index >= 18) {
                return command_result(CommandStatus::rejected,
                    "Usage: object.creature.unequip_slot <slot-index>",
                    CommandOutputChannel::warn);
            }
            if (!bridge_) {
                return command_result(CommandStatus::failed,
                    "Smalls bridge unavailable", CommandOutputChannel::error);
            }

            auto edit = make_creature_inventory_unequip_edit(
                bridge_->active_object(), static_cast<EquipIndex>(*slot_index));
            if (!edit) {
                return command_result(CommandStatus::rejected,
                    "Equipment slot is empty, invalid, or stale",
                    CommandOutputChannel::warn);
            }
            return commit_creature_inventory_edits(
                std::move(*edit), "Unequip Creature item", context);
        });

    register_native_command(CommandSpec{
                                "toolset.save_all",
                                "Save All",
                                "Save all dirty documents",
                                "workspace",
                                {"saveall"},
                                CommandScope::global,
                                CommandFlags::authoring,
                                "Ctrl+Shift+S",
                                "toolset.save_all",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            std::vector<std::string_view> ids;
            for (const auto& tab : workspace_->tabs()) {
                if (tab.dirty) { ids.push_back(tab.id); }
            }
            return save_workspace_documents(
                *workspace_, current_project_dir_, ids, module_object_);
        });

    register_native_command(CommandSpec{
                                "workspace.quit",
                                "Quit Workspace",
                                "Confirm unsaved documents before exiting the client",
                                "workspace",
                                {},
                                CommandScope::global,
                                CommandFlags::hidden,
                                {},
                                "workspace.quit [--save|--discard]",
                            },
        [this](const CommandInvocation& invocation, CommandContext context) {
            if (!workspace_) {
                return command_result(CommandStatus::failed, "Workspace unavailable", CommandOutputChannel::error);
            }
            const auto action = command_arg_string(invocation.args, 0);
            if (invocation.args.size() > 1
                || (!invocation.args.empty() && action != "--save" && action != "--discard")) {
                return command_result(CommandStatus::rejected, "Expected workspace.quit [--save|--discard]", CommandOutputChannel::warn);
            }
            auto result = command_result(CommandStatus::noop, {}, CommandOutputChannel::none);
            if (action == "--save") {
                result = execute_command("toolset.save_all", {}, context);
                if (!result.ok()) { return result; }
            }
            if (action == "--discard" || !workspace_->has_dirty_tabs()) {
                result.quit_requested = true;
            } else {
                result.prompt = CommandPrompt{
                    .id = "workspace.quit",
                    .title = "Unsaved documents",
                    .message = "Save changes before quitting?",
                    .detail = "Discard closes all documents without saving their edits.",
                    .actions = {
                        {"save", "Save All", "workspace.quit", {"--save"}},
                        {"discard", "Discard", "workspace.quit", {"--discard"}},
                        {"cancel", "Cancel", {}, {}},
                    },
                };
            }
            return result;
        });

    register_native_command(CommandSpec{
                                "toolset.open_recent",
                                "Open Recent",
                                "Show recent projects",
                                "workspace",
                                {"recent"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "toolset.open_recent",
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
}

} // namespace nw::toolset
