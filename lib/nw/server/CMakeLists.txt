add_library(nw-server STATIC world.cpp sim_clock.cpp sim_world.cpp sim_navigation.cpp sim_protocol.cpp sim_inventory.cpp sim_triggers.cpp sim_scripts.cpp sim_runtime.cpp sim_checkpoints.cpp protocol.cpp protocol_json.cpp crypto_primitives.cpp dependency_protocol.cpp browser_protocol.cpp browser_catalog.cpp view_protocol.cpp
    navigation_bake.cpp
    view_protocol_area.cpp
    view_membership_snapshot.cpp
    view_protocol_details.cpp
    view_protocol_control.cpp
    view_protocol_records.cpp
    view_protocol_propsets.cpp
    view_protocol_operations.cpp
    view_protocol_record_operations.cpp
    propset_record_effects.cpp
    workspace_store.cpp
    workspace_files.cpp
    workspace_protocol.cpp
    workspace_targets.cpp
    workspace_graphs.cpp
    workspace_identities.cpp
    workspace_operations.cpp
    workspace_intents.cpp
    workspace_history.cpp
    workspace_checkpoints.cpp
    workspace_memberships.cpp
    workspace_insertions.cpp
    workspace_duplicates.cpp
    workspace_recovery.cpp
    workspace_views.cpp
    propset_replication.cpp
    propset_assignments.cpp
    text_assignments.cpp
    tile_bindings.cpp
    tile_assignments.cpp
    object_assignments.cpp
    object_history.cpp
    propset_replica.cpp
    rule_catalogues.cpp
    rule_catalogue_cache.cpp
    workspace_compression.cpp
    view_transfer.cpp
    view_membership_updates.cpp
    view_subscriptions.cpp
    catalog_views.cpp
    catalog_blueprints.cpp
)
target_include_directories(nw-server PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_link_libraries(nw-server PUBLIC nw-core nw-gameplay PRIVATE sqlite3 libzstd_static)
if(WIN32)
    target_link_libraries(nw-server PRIVATE bcrypt)
endif()

include(../../../cmake/CompilerWarnings.cmake)
set_project_warnings(nw-server OWN_SOURCES)
include(../../../cmake/Sanitizers.cmake)
enable_sanitizers(nw-server)
