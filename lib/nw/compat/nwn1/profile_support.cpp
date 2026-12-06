#include "profile_support.hpp"

#include "../../kernel/Kernel.hpp"
#include "../../kernel/ProfileNativeSupport.hpp"
#include "../../kernel/Strings.hpp"
#include "../../objects/Creature.hpp"
#include "../../objects/Door.hpp"
#include "../../objects/Encounter.hpp"
#include "../../objects/Item.hpp"
#include "../../objects/ObjectManager.hpp"
#include "../../objects/Placeable.hpp"
#include "../../objects/Player.hpp"
#include "../../objects/Sound.hpp"
#include "../../objects/Store.hpp"
#include "../../objects/Trigger.hpp"
#include "../../objects/Waypoint.hpp"
#include "../../smalls/runtime.hpp"
#include "area_gff_ownership.hpp"
#include "body_part_catalog.hpp"
#include "creature_ability_loadout.hpp"
#include "equipment_gff.hpp"
#include "geometry_component_gff.hpp"
#include "gff_propset_component_json.hpp"
#include "inventory_component_gff.hpp"
#include "legacy_gff_compat.hpp"
#include "object_compat_fields.hpp"
#include "object_name_preview.hpp"
#include "player_history_gff.hpp"
#include "propset_gff_object_io.hpp"
#include "propset_gff_policy.hpp"
#include "spellbook_migration.hpp"
#include "store_inventory_gff.hpp"

#include <nlohmann/json.hpp>

#include <vector>

namespace nwn1 {
namespace {

bool deserialize_object_gff(nw::ObjectBase* obj, nw::ObjectType type,
    const nw::GffStruct& archive, nw::SerializationProfile profile)
{
    if (!obj) { return false; }
    auto& components = nw::kernel::objects().components();
    auto& runtime = nw::kernel::runtime();

    switch (type) {
    case nw::ObjectType::creature: {
        auto* creature = obj->as_creature();
        if (!creature) { return false; }
        obj_compat_fields_from_gff(*creature, archive, profile, nw::ObjectType::creature);
        components.deserialize_spatial(creature->handle(), archive, profile);
        components.deserialize_locals(creature->handle(), archive);
        if (!import_creature_equipment_from_gff(creature->equipment, archive, profile)) { return false; }
        if (!import_inventory_component_from_gff(*creature, archive, profile, 6, 6, 10)) { return false; }
        if (!import_creature_ability_loadout_from_gff(*creature, archive)) { return false; }
        import_creature_propsets_from_gff(&runtime, creature, archive, profile);
        return true;
    }
    case nw::ObjectType::player: {
        auto* player = obj->as_player();
        if (!player) { return false; }
        return deserialize_object_gff(player->as_creature(), nw::ObjectType::creature, archive,
                   nw::SerializationProfile::instance)
            && import_player_history_from_gff(&runtime, player, archive);
    }
    case nw::ObjectType::door: {
        auto* door = obj->as_door();
        if (!door) { return false; }
        obj_compat_fields_from_gff(*door, archive, profile, nw::ObjectType::door);
        components.deserialize_spatial(door->handle(), archive, profile);
        components.deserialize_locals(door->handle(), archive);
        import_door_propsets_from_gff(&runtime, door, archive, profile);
        return true;
    }
    case nw::ObjectType::encounter: {
        auto* encounter = obj->as_encounter();
        if (!encounter) { return false; }
        if (!obj_compat_fields_from_gff(*encounter, archive, profile, nw::ObjectType::encounter)) {
            return false;
        }
        components.deserialize_spatial(encounter->handle(), archive, profile);
        components.deserialize_locals(encounter->handle(), archive);
        if (!import_encounter_geometry_from_gff(encounter->handle(), archive, profile)) { return false; }
        import_encounter_propsets_from_gff(&runtime, encounter, archive, profile);
        return true;
    }
    case nw::ObjectType::item: {
        auto* item = obj->as_item();
        if (!item) { return false; }
        obj_compat_fields_from_gff(*item, archive, profile, nw::ObjectType::item);
        components.deserialize_spatial(item->handle(), archive, profile);
        components.deserialize_locals(item->handle(), archive);
        if (!import_inventory_component_from_gff(*item, archive, profile, 1, 6, 10)) { return false; }
        import_item_propsets_from_gff(&runtime, item, archive, profile);
        return true;
    }
    case nw::ObjectType::placeable: {
        auto* placeable = obj->as_placeable();
        if (!placeable) { return false; }
        obj_compat_fields_from_gff(*placeable, archive, profile, nw::ObjectType::placeable);
        components.deserialize_spatial(placeable->handle(), archive, profile);
        components.deserialize_locals(placeable->handle(), archive);
        if (!import_inventory_component_from_gff(*placeable, archive, profile, 6, 6, 10,
                InventoryGffPresence::has_inventory_or_item_list)) {
            return false;
        }
        import_placeable_propsets_from_gff(&runtime, placeable, archive, profile);
        return true;
    }
    case nw::ObjectType::sound: {
        auto* sound = obj->as_sound();
        if (!sound) { return false; }
        obj_compat_fields_from_gff(*sound, archive, profile, nw::ObjectType::sound);
        components.deserialize_spatial(sound->handle(), archive, profile);
        components.deserialize_locals(sound->handle(), archive);
        import_sound_propsets_from_gff(&runtime, sound, archive, profile);
        return true;
    }
    case nw::ObjectType::store: {
        auto* store = obj->as_store();
        if (!store) { return false; }
        if (!obj_compat_fields_from_gff(*store, archive, profile, nw::ObjectType::store)) {
            return false;
        }
        components.deserialize_spatial(store->handle(), archive, profile);
        components.deserialize_locals(store->handle(), archive);
        if (!import_store_inventory_from_gff(*store, archive, profile)) { return false; }
        import_store_propsets_from_gff(&runtime, store, archive, profile);
        return true;
    }
    case nw::ObjectType::trigger: {
        auto* trigger = obj->as_trigger();
        if (!trigger) { return false; }
        obj_compat_fields_from_gff(*trigger, archive, profile, nw::ObjectType::trigger);
        components.deserialize_spatial(trigger->handle(), archive, profile);
        components.deserialize_locals(trigger->handle(), archive);
        if (!import_trigger_geometry_from_gff(trigger->handle(), archive, profile)) { return false; }
        import_trigger_propsets_from_gff(&runtime, trigger, archive, profile);
        return true;
    }
    case nw::ObjectType::waypoint: {
        auto* waypoint = obj->as_waypoint();
        if (!waypoint) { return false; }
        obj_compat_fields_from_gff(*waypoint, archive, profile, nw::ObjectType::waypoint);
        components.deserialize_spatial(waypoint->handle(), archive, profile);
        components.deserialize_locals(waypoint->handle(), archive);
        import_waypoint_propsets_from_gff(&runtime, waypoint, archive, profile);
        return true;
    }
    default:
        return false;
    }
}

bool serialize_object_gff(const nw::ObjectBase* obj, nw::ObjectType type,
    nw::GffBuilderStruct& archive, nw::SerializationProfile profile)
{
    if (!obj) { return false; }
    auto& components = nw::kernel::objects().components();
    auto& runtime = nw::kernel::runtime();

    switch (type) {
    case nw::ObjectType::creature: {
        const auto* creature = obj->as_creature();
        if (!creature) { return false; }
        obj_compat_fields_to_gff(*creature, archive, profile, nw::ObjectType::creature);
        if (profile != nw::SerializationProfile::blueprint) {
            components.serialize_position_orientation(creature->handle(), archive, profile);
        }
        components.serialize_locals(creature->handle(), archive, profile);
        if (!export_creature_equipment_to_gff(creature->equipment, archive, profile)) { return false; }
        if (!export_inventory_component_to_gff(*creature, archive, profile)) { return false; }
        export_creature_propsets_to_gff(&runtime, creature, archive, profile);
        export_creature_legacy_gff_fields(archive);
        return true;
    }
    case nw::ObjectType::player: {
        const auto* player = obj->as_player();
        if (!player) { return false; }
        return serialize_object_gff(player->as_creature(), nw::ObjectType::creature, archive,
                   nw::SerializationProfile::instance)
            && export_player_history_to_gff(&runtime, player, archive);
    }
    case nw::ObjectType::door: {
        const auto* door = obj->as_door();
        if (!door) { return false; }
        obj_compat_fields_to_gff(*door, archive, profile, nw::ObjectType::door);
        if (profile != nw::SerializationProfile::blueprint) {
            components.serialize_position_orientation(door->handle(), archive, profile);
        }
        components.serialize_locals(door->handle(), archive, profile);
        export_door_propsets_to_gff(&runtime, door, archive, profile);
        return true;
    }
    case nw::ObjectType::encounter: {
        const auto* encounter = obj->as_encounter();
        if (!encounter) { return false; }
        obj_compat_fields_to_gff(*encounter, archive, profile, nw::ObjectType::encounter);
        if (profile != nw::SerializationProfile::blueprint) {
            components.serialize_position_orientation(encounter->handle(), archive, profile);
        }
        components.serialize_locals(encounter->handle(), archive, profile);
        if (profile != nw::SerializationProfile::blueprint) {
            if (!export_encounter_geometry_to_gff(encounter->handle(), archive, profile)) { return false; }
        }
        export_encounter_propsets_to_gff(&runtime, encounter, archive, profile);
        return true;
    }
    case nw::ObjectType::item: {
        const auto* item = obj->as_item();
        if (!item) { return false; }
        obj_compat_fields_to_gff(*item, archive, profile, nw::ObjectType::item);
        if (profile != nw::SerializationProfile::blueprint) {
            components.serialize_position_orientation(item->handle(), archive, profile);
        }
        components.serialize_locals(item->handle(), archive, profile);
        if (!export_inventory_component_to_gff(*item, archive, profile)) { return false; }
        export_item_propsets_to_gff(&runtime, item, archive, profile);
        return true;
    }
    case nw::ObjectType::placeable: {
        const auto* placeable = obj->as_placeable();
        if (!placeable) { return false; }
        obj_compat_fields_to_gff(*placeable, archive, profile, nw::ObjectType::placeable);
        if (profile != nw::SerializationProfile::blueprint) {
            components.serialize_position_orientation(placeable->handle(), archive, profile);
        }
        components.serialize_locals(placeable->handle(), archive, profile);
        if (!export_inventory_component_to_gff(*placeable, archive, profile)) { return false; }
        export_placeable_propsets_to_gff(&runtime, placeable, archive, profile);
        return true;
    }
    case nw::ObjectType::sound: {
        const auto* sound = obj->as_sound();
        if (!sound) { return false; }
        obj_compat_fields_to_gff(*sound, archive, profile, nw::ObjectType::sound);
        if (profile != nw::SerializationProfile::blueprint) {
            components.serialize_position(sound->handle(), archive, profile);
        }
        components.serialize_locals(sound->handle(), archive, profile);
        export_sound_propsets_to_gff(&runtime, sound, archive, profile);
        return true;
    }
    case nw::ObjectType::store: {
        const auto* store = obj->as_store();
        if (!store) { return false; }
        obj_compat_fields_to_gff(*store, archive, profile, nw::ObjectType::store);
        if (profile != nw::SerializationProfile::blueprint) {
            components.serialize_position_orientation(store->handle(), archive, profile);
        }
        components.serialize_locals(store->handle(), archive, profile);
        if (!export_store_inventory_to_gff(*store, archive, profile)) { return false; }
        export_store_propsets_to_gff(&runtime, store, archive, profile);
        return true;
    }
    case nw::ObjectType::trigger: {
        const auto* trigger = obj->as_trigger();
        if (!trigger) { return false; }
        obj_compat_fields_to_gff(*trigger, archive, profile, nw::ObjectType::trigger);
        if (profile != nw::SerializationProfile::blueprint) {
            components.serialize_position_orientation(trigger->handle(), archive, profile);
            if (!export_trigger_geometry_to_gff(trigger->handle(), archive, profile)) { return false; }
        }
        export_trigger_propsets_to_gff(&runtime, trigger, archive, profile);
        export_trigger_legacy_gff_fields(archive);
        return true;
    }
    case nw::ObjectType::waypoint: {
        const auto* waypoint = obj->as_waypoint();
        if (!waypoint) { return false; }
        obj_compat_fields_to_gff(*waypoint, archive, profile, nw::ObjectType::waypoint);
        if (profile != nw::SerializationProfile::blueprint) {
            components.serialize_position_orientation(waypoint->handle(), archive, profile);
        }
        components.serialize_locals(waypoint->handle(), archive, profile);
        export_waypoint_propsets_to_gff(&runtime, waypoint, archive, profile);
        return true;
    }
    default:
        return false;
    }
}

bool deserialize_area_header_gff(nw::ObjectBase& obj, const nw::GffStruct& are)
{
    return obj_compat_fields_from_gff(obj, are, nw::SerializationProfile::any, nw::ObjectType::area);
}

nw::String preview_name_from_gff(const std::filesystem::path& path,
    nw::StringView gff_serial_id, nw::ObjectType object_type)
{
    if (object_type == nw::ObjectType::area) {
        return preview_area_name_from_file(path);
    }
    if (object_type == nw::ObjectType::creature) {
        return preview_creature_name_from_file(path);
    }
    return nwn1::preview_object_name_from_file(path, gff_serial_id, object_type);
}

bool preview_creature_name_from_json(const nlohmann::json& archive, nw::String& out_name)
{
    auto descriptor = archive.find("nwn1.propsets.CreatureDescriptor");
    if (descriptor == archive.end() || !descriptor->is_object()) {
        return false;
    }
    nw::LocString first;
    nw::LocString last;
    descriptor->at("name_first").get_to(first);
    descriptor->at("name_last").get_to(last);

    auto result = nw::kernel::strings().get(first);
    if (!result.empty()) {
        auto last_name = nw::kernel::strings().get(last);
        if (!last_name.empty()) {
            result += " " + last_name;
        }
    }
    out_name = std::move(result);
    return true;
}

bool read_blueprint_gff_refs(std::span<const nw::LegacyBlueprintGffSource> input,
    nw::LegacyBlueprintGffLimits& limits, std::span<std::vector<nw::Resref>> output,
    std::string& error)
{
    std::vector<BlueprintGffSource> mapped;
    mapped.reserve(input.size());
    for (const auto& row : input) {
        mapped.push_back({row.gff, row.path});
    }
    BlueprintGffLimits nwn_limits{limits.references, limits.entries, limits.payload_bytes};
    const bool ok = read_blueprint_gff_references(mapped, nwn_limits, output, error);
    limits = {nwn_limits.references, nwn_limits.entries, nwn_limits.payload_bytes};
    return ok;
}

bool convert_gff_to_propset_json(const nw::Gff& gff, nlohmann::json& out,
    nw::smalls::Runtime* rt, nw::SerializationProfile profile, std::string& error)
{
    const auto result = gff_to_propset_component_json(
        gff, out, rt, &propset_gff_policy_registry(), profile);
    if (!result) {
        error = result.error;
        return false;
    }
    return true;
}

} // namespace

bool register_profile_support() noexcept
{
    nw::ProfileNativeSupport support{};
    support.profile_root = "nwn1";
    support.archive_migration = &migrate_creature_spellbook_archives;
    support.build_body_part_catalog = &build_body_part_catalog;
    support.body_part_assembly_id = &body_part_assembly_id;
    support.gff.deserialize_object_gff = &deserialize_object_gff;
    support.gff.serialize_object_gff = &serialize_object_gff;
    support.gff.deserialize_area_header_gff = &deserialize_area_header_gff;
    support.gff.export_module_legacy_gff = &export_module_legacy_gff_fields;
    support.gff.preview_name_from_gff = &preview_name_from_gff;
    support.gff.preview_creature_name_from_json = &preview_creature_name_from_json;
    support.gff.read_blueprint_gff_references = &read_blueprint_gff_refs;
    support.gff.gff_to_propset_component_json = &convert_gff_to_propset_json;
    return nw::register_profile_native_support(support);
}

} // namespace nwn1
