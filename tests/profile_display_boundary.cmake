cmake_minimum_required(VERSION 3.21)

# Narrow regression guard for the migrated consumer boundary. Alternate-profile
# runtime tests establish semantics; this check prevents direct dependencies from
# quietly returning. The broader core/profile build split remains separate work.
set(profile_dependency_pattern "profiles/|compat/|nwn[0-9]+::|nwn[0-9]+\\.|\"[A-Za-z0-9_.]+\\.propsets([^A-Za-z0-9_]|$)|(^|[ \t\r\n])(import|from)[ \t]+[A-Za-z0-9_.]+\\.propsets([^A-Za-z0-9_]|$)")
foreach(path IN ITEMS
    lib/nw/kernel/ModelCache.cpp
    lib/nw/kernel/ModelCache.hpp
    lib/nw/kernel/ProfileNativeSupport.hpp
    lib/nw/kernel/ProfileNativeSupport.cpp
    lib/nw/kernel/TwoDACache.hpp
    lib/nw/kernel/TwoDACache.cpp
    lib/nw/gameplay/actions.hpp
    lib/nw/gameplay/actions.cpp
    lib/nw/gameplay/conversation.hpp
    lib/nw/gameplay/conversation.cpp
    lib/nw/gameplay/events.hpp
    lib/nw/gameplay/events.cpp
    lib/nw/gameplay/journal.hpp
    lib/nw/gameplay/journal.cpp
    lib/nw/nav/NavGeometry.cpp
    lib/nw/objects/Area.cpp
    lib/nw/objects/Creature.cpp
    lib/nw/objects/Door.cpp
    lib/nw/objects/Encounter.cpp
    lib/nw/objects/Item.cpp
    lib/nw/objects/Module.cpp
    lib/nw/objects/Placeable.cpp
    lib/nw/objects/Player.cpp
    lib/nw/objects/Sound.cpp
    lib/nw/objects/Store.cpp
    lib/nw/objects/Trigger.cpp
    lib/nw/objects/Waypoint.cpp
    lib/nw/serialization/component_propset_json.hpp
    lib/nw/serialization/component_propset_json.cpp
    lib/nw/server/catalog_blueprints.cpp
    lib/nw/smalls/runtime.cpp
    lib/nw/smalls/native/core_creature.cpp
    lib/nw/smalls/native/core_journal.cpp
    lib/nw/server/sim_protocol.hpp
    lib/nw/server/sim_protocol.cpp
    lib/nw/server/sim_runtime.hpp
    lib/nw/server/sim_runtime.cpp
    lib/nw/server/sim_checkpoints.hpp
    lib/nw/server/sim_checkpoints.cpp
    lib/nw/server/sim_triggers.cpp
    lib/nw/server/workspace_authoring.cpp
    lib/nw/server/workspace_views.cpp
    lib/nw/server/world.hpp
    lib/nw/server/world.cpp
    lib/nw/server/transport_gns.hpp
    lib/nw/server/transport_gns.cpp
    lib/nw/server/view_data.hpp
    lib/nw/server/view_protocol.hpp
    lib/nw/server/view_protocol.cpp
    lib/nw/server/view_transfer.hpp
    lib/nw/server/view_transfer.cpp
    lib/nw/server/view_interest.hpp
    lib/nw/server/view_subscriptions.hpp
    lib/nw/server/catalog_views.hpp
    lib/nw/server/view_subscriptions.cpp
    lib/nw/smalls/profile_displays.cpp
    lib/nw/smalls/profile_catalogues.hpp
    lib/nw/smalls/profile_previews.hpp
    lib/nw/smalls/profile_records.hpp
    lib/nw/smalls/record_snapshot.hpp
    lib/nw/smalls/record_snapshot.cpp
    lib/nw/server/rule_catalogues.hpp
    lib/nw/server/rule_catalogues.cpp
    lib/nw/server/rule_catalogue_cache.hpp
    lib/nw/server/rule_catalogue_cache.cpp
    lib/nw/smalls/Lexer.cpp
    lib/nw/smalls/propset_views.hpp
    lib/nw/smalls/scripts/core/replication.smalls
    lib/nw/smalls/scripts/core/preview.smalls
    lib/nw/smalls/propset_snapshot.hpp
    lib/nw/smalls/propset_snapshot.cpp
    lib/nw/smalls/script_sources.hpp
    lib/nw/smalls/script_sources.cpp
    lib/nw/smalls/data_sources.hpp
    lib/nw/smalls/data_sources.cpp
    lib/nw/server/propset_replication.hpp
    lib/nw/server/propset_replication.cpp
    lib/nw/server/propset_assignments.hpp
    lib/nw/server/propset_assignments.cpp
    lib/nw/server/text_assignments.hpp
    lib/nw/server/text_assignments.cpp
    lib/nw/server/object_assignments.hpp
    lib/nw/server/object_assignments.cpp
    lib/nw/server/object_history.hpp
    lib/nw/server/object_history.cpp
    lib/nw/server/workspace_identities.hpp
    lib/nw/server/workspace_identities.cpp
    lib/nw/server/workspace_operations.hpp
    lib/nw/server/workspace_operations.cpp
    lib/nw/server/workspace_checkpoints.hpp
    lib/nw/server/workspace_checkpoints.cpp
    lib/nw/server/workspace_recovery.hpp
    lib/nw/server/workspace_recovery.cpp
    lib/nw/server/propset_replica.hpp
    lib/nw/server/propset_replica.cpp
    lib/nw/objects/ObjectDisplay.hpp
    lib/nw/objects/AreaDoorHooks.hpp
    lib/nw/objects/AreaDoorHooks.cpp
    lib/nw/objects/AreaDuplication.hpp
    lib/nw/objects/AreaDuplication.cpp
    lib/nw/objects/AreaRegions.hpp
    lib/nw/objects/AreaRegions.cpp
    lib/nw/objects/AreaTileValidation.hpp
    lib/nw/objects/AreaTileValidation.cpp
    lib/nw/smalls/native/core_terrain.cpp
    lib/nw/objects/ObjectInspection.hpp
    lib/nw/objects/ObjectInspection.cpp
    lib/nw/objects/ObjectText.hpp
    lib/nw/objects/ObjectText.cpp
    lib/nw/objects/ObjectList.hpp
    lib/nw/objects/ObjectList.cpp
    lib/nw/objects/CreatureClasses.hpp
    lib/nw/objects/CreatureClasses.cpp
    lib/nw/objects/ScalarVariables.hpp
    lib/nw/objects/ScalarVariables.cpp
    tools/client/browser_assets.hpp
    tools/client/browser_assets.cpp
    tools/client/browser_views.hpp
    tools/client/browser_views.cpp
    tools/client/browser_metadata.hpp
    tools/client/browser_metadata.cpp
    tools/client/workbench_catalogues.hpp
    tools/client/workbench_catalogues.cpp
    tools/client/workbench_spells.hpp
    tools/client/workbench_spells.cpp
    tools/client/workbench_titles.hpp
    tools/client/workbench_titles.cpp
    tools/ui/creature_spell_presentation.cpp
    tools/client/browser_feats.hpp
    tools/client/browser_feats.cpp
    tools/client/browser_lists.hpp
    tools/client/browser_lists.cpp
    tools/client/workbench_lists.hpp
    tools/client/workbench_lists.cpp
    tools/client/browser_spells.hpp
    tools/client/browser_spells.cpp
    tools/client/browser_details.hpp
    tools/client/browser_details.cpp
    tools/client/browser_workbench.hpp
    tools/client/browser_workbench.cpp
    tools/client/browser_area_objects.hpp
    tools/client/browser_area_objects.cpp
    tools/client/browser_appearance.hpp
    tools/client/browser_appearance.cpp
    tools/client/browser_classes.hpp
    tools/client/browser_classes.cpp
    tools/client/browser_variables.hpp
    tools/client/browser_variables.cpp
    tools/client/browser_body_preview.hpp
    tools/client/browser_body_preview.cpp
    tools/client/browser_item_preview.hpp
    tools/client/browser_item_preview.cpp
    tools/client/workbench_body_preview.hpp
    tools/client/workbench_body_preview.cpp
    tools/client/workbench_preview_records.hpp
    tools/client/workbench_preview_records.cpp
    tools/client/workbench_helper_preview.hpp
    tools/client/workbench_helper_preview.cpp
    tools/client/nwn_object_assets.hpp
    tools/client/nwn_object_assets.cpp
    tools/client/workbench_item_preview.hpp
    tools/client/workbench_item_preview.cpp
    tools/client/nwn_body_assets.hpp
    tools/client/nwn_body_assets.cpp
    tools/client/nwn_body_scene.hpp
    tools/client/nwn_body_scene.cpp
    tools/client/nwn_preview_assets.hpp
    tools/client/nwn_preview_assets.cpp
    tools/client/nwn_item_assets.hpp
    tools/client/nwn_item_assets.cpp
    tools/client/nwn_item_scene.hpp
    tools/client/nwn_item_scene.cpp
    tools/client/nwn_object_scene.hpp
    tools/client/nwn_object_scene.cpp
    tools/client/workbench_appearance.hpp
    tools/client/workbench_appearance.cpp
    tools/client/browser_area_presentation.hpp
    tools/client/browser_area_presentation.cpp
    tools/ui/object_inspection_details.cpp
    tools/ui/object_list_presentation.hpp
    tools/ui/object_list_presentation.cpp
    tools/ui/creature_class_presentation.cpp
    tools/client/nwn_area_assets.hpp
    tools/client/nwn_area_assets.cpp
    tools/client/nwn_area_scene.hpp
    tools/client/nwn_area_scene.cpp
    tools/client/nwn_creature_assets.hpp
    tools/client/nwn_creature_assets.cpp
    tools/client/startup_models.hpp
    tools/client/startup_models.cpp
    tools/client/live_play_hud.hpp
    tools/client/live_play_hud.cpp
    tools/client/live_play_hud_view.hpp
    tools/client/live_play_hud_view.cpp
    tools/client/live_play_runtime.hpp
    tools/client/live_play_runtime.cpp)
    file(READ "${ROLLNW_SOURCE_DIR}/${path}" source)
    # Generic profile package names occur in string literals or script imports.
    # Native members such as batch.propsets do not select a profile schema.
    if(source MATCHES "${profile_dependency_pattern}")
        message(FATAL_ERROR "Profile interpretation returned to consumer ${path}")
    endif()
endforeach()

# Classes are selected profile information, not a dedicated shared wire family.
foreach(path IN ITEMS
    lib/nw/server/view_protocol.hpp
    lib/nw/server/view_protocol.cpp
    lib/nw/server/view_transfer.hpp
    lib/nw/server/view_transfer.cpp
    lib/nw/server/view_interest.hpp
    lib/nw/server/view_subscriptions.hpp
    lib/nw/server/view_subscriptions.cpp
    lib/nw/server/transport_gns.hpp
    lib/nw/server/transport_gns.cpp
    tools/client/browser_views.hpp
    tools/client/browser_views.cpp)
    file(READ "${ROLLNW_SOURCE_DIR}/${path}" source)
    if(source MATCHES "CreatureClass|ClassViewSnapshot|ViewKind::classes|read_class_views|profile_creature_classes|profile_classes_available")
        message(FATAL_ERROR "Dedicated Classes dependency returned to shared transport ${path}")
    endif()
endforeach()

# Language syntax must not vary with the process's game configuration.
file(READ "${ROLLNW_SOURCE_DIR}/lib/nw/smalls/Lexer.cpp" lexer_source)
if(lexer_source MATCHES "kernel/|kernel::|GameVersion")
    message(FATAL_ERROR "Game configuration returned to the Smalls lexer")
endif()
