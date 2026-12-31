find_package(Threads)

# The dedicated server indexes client-only render assets without shipping their
# payloads. Generate the repeated one-triangle model fixtures from one template;
# semantically distinct rigs and animated attachments remain normal test-data
# files.
set(ROLLNW_TEST_GENERATED_DATA_DIR
    ${CMAKE_CURRENT_BINARY_DIR}/generated_test_data/user/development)
file(MAKE_DIRECTORY ${ROLLNW_TEST_GENERATED_DATA_DIR})

set(ROLLNW_TEST_HUMANOID_PART_MODELS
    pfh0_chest001
    pfh0_head001
    pfh0_pelvis001
    pmd0_testexact
    pma0_belt007
    pma0_bicepl001
    pma0_bicepl004
    pma0_bicepr001
    pma0_bicepr004
    pma0_chest001
    pma0_chest043
    pma0_footl001
    pma0_footl004
    pma0_footr001
    pma0_footr004
    pma0_forel001
    pma0_forel004
    pma0_forer001
    pma0_forer004
    pma0_handl001
    pma0_handl004
    pma0_handr001
    pma0_handr004
    pma0_head001
    pma0_legl001
    pma0_legl004
    pma0_legr001
    pma0_legr004
    pma0_neck001
    pma0_pelvis001
    pma0_pelvis008
    pma0_shinl001
    pma0_shinl008
    pma0_shinr001
    pma0_shinr008
    pma0_shol007
    pma0_shor007)

set(ROLLNW_TEST_HUMANOID_PART_PALETTES
    pfh0_chest001
    pfh0_head001
    pfh0_pelvis001
    pmd0_testexact
    pmh0_belt007
    pmh0_bicepl001
    pmh0_bicepl004
    pmh0_bicepr001
    pmh0_bicepr004
    pmh0_chest001
    pmh0_chest043
    pmh0_footl001
    pmh0_footl004
    pmh0_footr001
    pmh0_footr004
    pmh0_forel001
    pmh0_forel004
    pmh0_forer001
    pmh0_forer004
    pmh0_handl001
    pmh0_handl004
    pmh0_handr001
    pmh0_handr004
    pmh0_head001
    pmh0_legl001
    pmh0_legl004
    pmh0_legr001
    pmh0_legr004
    pmh0_neck001
    pmh0_pelvis001
    pmh0_pelvis008
    pmh0_shinl001
    pmh0_shinl008
    pmh0_shinr001
    pmh0_shinr008
    pmh0_shol007
    pmh0_shor007)

list(LENGTH ROLLNW_TEST_HUMANOID_PART_MODELS ROLLNW_TEST_HUMANOID_PART_MODEL_COUNT)
list(LENGTH ROLLNW_TEST_HUMANOID_PART_PALETTES ROLLNW_TEST_HUMANOID_PART_PALETTE_COUNT)
if(NOT ROLLNW_TEST_HUMANOID_PART_MODEL_COUNT EQUAL ROLLNW_TEST_HUMANOID_PART_PALETTE_COUNT)
    message(FATAL_ERROR "Humanoid model and palette fixture counts differ")
endif()

math(EXPR ROLLNW_TEST_HUMANOID_PART_LAST "${ROLLNW_TEST_HUMANOID_PART_MODEL_COUNT} - 1")
foreach(ROLLNW_TEST_HUMANOID_PART_INDEX RANGE ${ROLLNW_TEST_HUMANOID_PART_LAST})
    list(GET ROLLNW_TEST_HUMANOID_PART_MODELS
        ${ROLLNW_TEST_HUMANOID_PART_INDEX} ROLLNW_TEST_MODEL_NAME)
    list(GET ROLLNW_TEST_HUMANOID_PART_PALETTES
        ${ROLLNW_TEST_HUMANOID_PART_INDEX} ROLLNW_TEST_PALETTE_NAME)
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/test_data/renderer/render_model_triangle.mdl.in
        ${ROLLNW_TEST_GENERATED_DATA_DIR}/${ROLLNW_TEST_MODEL_NAME}.mdl
        @ONLY)
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/test_data/user/development/pmh0_testplt.plt
        ${ROLLNW_TEST_GENERATED_DATA_DIR}/${ROLLNW_TEST_PALETTE_NAME}.plt
        COPYONLY)
endforeach()

# Exercise a race-specific PLT that shares its resref with a TGA while a
# canonical human PLT also exists. The exact PLT must win both collisions.
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/test_data/user/development/pmh0_testplt.plt
    ${ROLLNW_TEST_GENERATED_DATA_DIR}/pmh0_testexact.plt
    COPYONLY)
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/test_data/renderer/nwn_dump_user/development/tga/black.tga
    ${ROLLNW_TEST_GENERATED_DATA_DIR}/pmd0_testexact.tga
    COPYONLY)

# Hold the source image constant while varying TXI material settings.
foreach(texture IN ITEMS test_envmap test_envblend test_arturo test_arturo_off test_arturo_pool test_arturo_zero)
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/test_data/renderer/nwn_dump_user/development/tga/w_metal_tex.tga
        ${ROLLNW_TEST_GENERATED_DATA_DIR}/${texture}.tga
        COPYONLY)
endforeach()
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/test_data/renderer/nwn_dump_user/development/txi/w_metal_tex.txi
    ${ROLLNW_TEST_GENERATED_DATA_DIR}/test_envmap.txi
    COPYONLY)

set(ROLLNW_TEST_GENERIC_MODEL_FIXTURES
    c_a_chicken
    c_demon
    gifp
    gi_waypoint01
    gi_waypoint02
    gi_waypoint03
    gi_waypoint04
    plc_o01
    t_door01
    ttf02_a09_01
    ttf02_o01_01
    ttf02_o02_01
    ttf02_o03_01
    ttf02_o04_01
    ttf02_p01_01
    ttf02_p02_01
    ttf02_p03_01
    ttf02_p04_01
    ttf02_p15_01
    ttf02_p18_01
    wswsc_b_041
    wswsc_b_044
    wswsc_m_031
    wswsc_m_054
    wswsc_t_044
    wswsc_t_051)

foreach(ROLLNW_TEST_MODEL_NAME IN LISTS ROLLNW_TEST_GENERIC_MODEL_FIXTURES)
    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/test_data/renderer/render_model_triangle.mdl.in
        ${ROLLNW_TEST_GENERATED_DATA_DIR}/${ROLLNW_TEST_MODEL_NAME}.mdl
        @ONLY)
endforeach()

add_custom_target(copy-files2 ALL
    COMMAND ${CMAKE_COMMAND} -E remove_directory
    ${CMAKE_CURRENT_BINARY_DIR}/test_data

    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${CMAKE_CURRENT_SOURCE_DIR}/test_data
    ${CMAKE_CURRENT_BINARY_DIR}/test_data

    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${CMAKE_CURRENT_SOURCE_DIR}/test_data/renderer/equipped_bow
    ${CMAKE_CURRENT_BINARY_DIR}/test_data/user/development/equipped_bow

    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${CMAKE_CURRENT_BINARY_DIR}/generated_test_data
    ${CMAKE_CURRENT_BINARY_DIR}/test_data

    COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/test_data/renderer/nwn_dump_user/development/mdl/c_aribeth.mdl
    ${CMAKE_CURRENT_BINARY_DIR}/test_data/user/development/c_aribeth.mdl

    COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/test_data/renderer/nwn_dump_user/development/dds/c_aribeth.dds
    ${CMAKE_CURRENT_BINARY_DIR}/test_data/user/development/c_aribeth.dds

    COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/test_data/renderer/nwn_dump_user/development/dds/c_drgshad_wing.dds
    ${CMAKE_CURRENT_BINARY_DIR}/test_data/user/development/c_drgshad_wing.dds

    COMMAND ${CMAKE_COMMAND} -E remove_directory
    ${CMAKE_CURRENT_BINARY_DIR}/stdlib

    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${CMAKE_CURRENT_SOURCE_DIR}/../lib/nw/smalls/scripts
    ${CMAKE_CURRENT_BINARY_DIR}/stdlib

    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${CMAKE_CURRENT_SOURCE_DIR}/../tools/ui/scripts/toolset
    ${CMAKE_CURRENT_BINARY_DIR}/stdlib/toolset
)

# Need .cpp extension for ctest
add_executable(rollnw_test
    main.cpp
    nwn1_test_builders.cpp
    server_world.cpp
    server_simulation.cpp
    server_sim_runtime.cpp
    server_sim_checkpoints.cpp
    gameplay_events_dialog.cpp
    server_sim_milestone3.cpp
    server_navigation.cpp
    server_navigation_bake.cpp
    server_protocol.cpp
    server_tile_bindings.cpp
    server_tile_assignments.cpp

    rollnw_client_appearance_catalog.cpp
    rollnw_client_area_creation.cpp
    rollnw_client_area_navigation.cpp
    rollnw_client_area_tile_edits.cpp
    rollnw_client_blueprints.cpp
    rollnw_client_commands.cpp
    rollnw_client_dialog_document.cpp
    rollnw_client_documents.cpp
    rollnw_client_frame.cpp
    rollnw_client_object_edits.cpp
    rollnw_client_pc_input.cpp
    rollnw_client_ui_action.cpp
    rollnw_client_preview.cpp
    rollnw_client_live_session.cpp
    rollnw_client_live_play.cpp
    rollnw_client_launcher.cpp
    rollnw_client_smalls_creature_feats.cpp
    rollnw_client_workbench_catalogues.cpp
    rollnw_client_workbench_lists.cpp
    rollnw_client_workbench_spells.cpp
    rollnw_client_workbench_text.cpp
    rollnw_client_body_preview.cpp
    rollnw_client_item_preview.cpp
    rollnw_client_object_preview.cpp
    rollnw_client_helper_preview.cpp
    rollnw_client_gallery_preview.cpp
    rollnw_client_workbench_appearance.cpp
    rollnw_client_smalls_creature_inventory.cpp
    rollnw_client_smalls_item_editor.cpp
    rollnw_client_smalls_creature_spells.cpp
    rollnw_client_smalls_property_tree.cpp
    rollnw_client_sound_catalog.cpp
    rollnw_client_virtual_list.cpp
    formats_dialog.cpp
    formats_faction.cpp
    formats_ini.cpp
    #formats_journal.cpp
    formats_twoda.cpp

    kernel_factions.cpp
    kernel_load_module.cpp
    kernel_events.cpp
    kernel_models.cpp
    kernel_objects.cpp
    kernel_rules.cpp
    kernel_tilesets.cpp

    legacy_image.cpp
    legacy_locstring.cpp
    legacy_palette.cpp
    legacy_plt.cpp
    legacy_tlk.cpp

    model_parse.cpp
    model_particles.cpp
    model_walkmesh.cpp
    nav_geometry.cpp
    nav_tile_build.cpp
    nav_world.cpp
    physics_world.cpp
    ../tools/mudl/benchmark_report.cpp
    ../tools/mudl/mudl_cli.cpp
    ../tools/ui/smalls_property_tree.cpp
    ../tools/ui/smalls_creature_feats.cpp
    ../tools/ui/smalls_creature_inventory.cpp
    ../tools/ui/smalls_object_properties.cpp
    ../tools/ui/smalls_creature_spells.cpp
    ../tools/ui/smalls_item_icons.cpp
    ../tools/ui/ui_v1.cpp
    ../tools/ui/rml_generated_texture.cpp
    ../tools/ui/virtual_combobox.cpp
    ../tools/ui/virtual_list.cpp
    mudl_benchmark_report.cpp
    mudl_cli.cpp
    nwn1_gff_propset_component_json.cpp

    objects_area.cpp
    objects_creature.cpp
    objects_door.cpp
    objects_encounter.cpp
    objects_item.cpp
    objects_equipment_changes.cpp
    objects_item_transfers.cpp
    gameplay_actions.cpp
    objects_module.cpp
    objects_inventory_placements.cpp
    objects_spatial_edits.cpp
    spatial_queries.cpp
    objects_area_tile_fields.cpp
    nwn1_area_tile_validation.cpp
    objects_placeable.cpp
    objects_player.cpp
    objects_sound.cpp
    objects_store.cpp
    objects_trigger.cpp
    objects_waypoint.cpp

    resources.cpp
    resource_manifest.cpp

    rules_effects.cpp
    rules_creature_body_parts.cpp
    rules_qualifier.cpp
    rules_random.cpp
    rules_requirement.cpp
    rules_runtime_object.cpp

    render_particles.cpp

    script_nss.cpp

    serial_gff.cpp

    smalls_heap.cpp
    smalls_bytecode.cpp
    smalls_bytecode_verifier.cpp
    smalls_compiler.cpp
    smalls_data_transform.cpp
    smalls_gc.cpp
    smalls_diagnostics.cpp
    smalls_lexer.cpp
    smalls_parser.cpp
    smalls_parser_decl.cpp
    smalls_parser_expr.cpp
    smalls_parser_fixed_array.cpp
    smalls_parser_import.cpp
    smalls_parser_init.cpp
    smalls_parser_stmt.cpp
    smalls_parser_types.cpp
    smalls_resolver.cpp
    smalls_resolver_array.cpp
    smalls_resolver_types.cpp
    smalls_lsp.cpp
    smalls_lsp_protocol.cpp
    smalls_lsp_text.cpp
    smalls_lsp_uri.cpp
    ../tools/smalls-lsp/ast_providers.cpp
    ../tools/smalls-lsp/lsp_uri.cpp
    ../tools/smalls-lsp/server.cpp
    smalls_runtime.cpp
    smalls_const_eval.cpp
    smalls_corpus.cpp
    nwn1_ability_pipeline.cpp
    nwn1_combat_subsystems.cpp
    smalls_engine_integration.cpp
    smalls_lsp_bootstrap.cpp
    smalls_modules.cpp
    smalls_virtual_machine.cpp
    smalls_config.cpp
    smalls_architecture.cpp
    smalls_propset_parity.cpp
    smalls_vm_reentrant.cpp

    util_containers.cpp
    util_error_context.cpp
    util_game_install.cpp
    util_hndlptrmap.cpp
    util_memory.cpp
    util_string.cpp
    util_tokenizer.cpp
    formats_txi.cpp
)

# These contracts have one CTest owner per configuration. Keep the focused
# developer target when server tests are enabled without compiling/running the
# same sources again in the main test shards.
set(ROLLNW_WORKSPACE_SHARED_TEST_SOURCES
    kernel_strings.cpp
    kernel_twoda_cache.cpp
    objects_abilities.cpp
    objects_text.cpp
    server_authored_text_records.cpp
    server_propset_assignments.cpp
    smalls_config_sources.cpp
    smalls_data_sources.cpp
    smalls_propset_edits.cpp
    smalls_script_sources.cpp
    smalls_text_values.cpp
)
if(NOT ROLLNW_BUILD_SERVER)
    target_sources(rollnw_test PRIVATE ${ROLLNW_WORKSPACE_SHARED_TEST_SOURCES})
endif()

add_dependencies(rollnw_test copy-files2)

function(rollnw_configure_test_runtime_libs target)
    cmake_parse_arguments(RTRL "GNS;RENDER" "" "" ${ARGN})
    if(APPLE)
        set_target_properties(${target} PROPERTIES
            INSTALL_RPATH "@loader_path"
            BUILD_RPATH "@loader_path"
        )
    elseif(UNIX)
        set_target_properties(${target} PROPERTIES
            INSTALL_RPATH "$ORIGIN"
            BUILD_RPATH_USE_ORIGIN TRUE
        )
    endif()
    if(RTRL_GNS AND (WIN32 OR APPLE) AND TARGET rollnw-gns)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:rollnw-gns>
                $<TARGET_FILE_DIR:${target}>
        )
    endif()
    if(RTRL_RENDER AND APPLE AND ROLLNW_BUNDLED_SDL AND TARGET SDL3::SDL3-shared)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:SDL3::SDL3-shared>
                $<TARGET_FILE_DIR:${target}>
        )
    endif()
    if(RTRL_RENDER AND APPLE AND ROLLNW_SHADER_COMPILER_RUNTIME_LIBS)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${ROLLNW_SHADER_COMPILER_RUNTIME_LIBS}
                $<TARGET_FILE_DIR:${target}>
        )
    endif()
endfunction()

rollnw_configure_test_runtime_libs(rollnw_test GNS RENDER)


if(TARGET nw-render-nwn)
    target_sources(rollnw_test PRIVATE
        render_asset_cache.cpp
        render_model_instance.cpp
        render_model_loader.cpp
        render_model_sources.cpp
    )
    target_link_libraries(rollnw_test PRIVATE
        nw-render-nwn)
endif()

if(TARGET nw-render)
    target_sources(rollnw_test PRIVATE
        render_gfx_bindless.cpp
        render_gfx_resources.cpp
        render_frame_storage_arena.cpp
        render_model_asset.cpp
        render_pipeline_cache.cpp
        render_shader_includes.cpp
        render_shadow_culling.cpp
    )
    target_link_libraries(rollnw_test PRIVATE
        nw-render)
endif()

if(TARGET nw-render-viewer)
    target_sources(rollnw_test PRIVATE
        mudl_app_runtime.cpp
        render_gltf_import.cpp
        render_prepared_model_draws.cpp
        render_preview_model_animation.cpp
        render_forward_plus.cpp
        render_viewer_area_selection.cpp
        render_viewer_camera_occlusion.cpp
        render_viewer_prepared_draws.cpp
        render_viewer_prepared_exchange.cpp
        render_viewer_particles.cpp
        render_viewer_lighting.cpp
        rollnw_client_viewer_camera.cpp
    )
    target_link_libraries(rollnw_test PRIVATE
        nw-render-viewer)
endif()

if(TARGET rollnw_client_scene)
    target_sources(rollnw_test PRIVATE server_nwn_helper_scene.cpp server_nwn_object_scene.cpp server_nwn_area_scene.cpp server_nwn_body_scene.cpp server_nwn_item_scene.cpp server_browser_body_preview.cpp server_browser_object_loading.cpp)
    target_link_libraries(rollnw_test PRIVATE rollnw_client_scene)
    set_property(SOURCE rollnw_client_live_play.cpp rollnw_client_live_session.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS "ROLLNW_TEST_HAS_SCENE=1")
endif()

add_dependencies(rollnw_test rollnw-tool-versions)
target_include_directories(rollnw_test PRIVATE
    "${ROLLNW_TOOL_VERSION_DIR}/smalls-lsp"
    ../lib
    ../lib/nw
    ../tools/mudl
    ../tools/smalls-lsp
    ../tools/ui
)

target_compile_definitions(rollnw_test PRIVATE
    ROLLNW_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

include(../cmake/CompilerWarnings.cmake)
set_project_warnings(rollnw_test OWN_SOURCES)

target_link_libraries(rollnw_test PRIVATE
    rollnw_client_core
    nw-server
    nw-nav
    nw-physics
    nw
    RecastNavigation::Detour
    Threads::Threads
    GTest::gtest)

if(ROLLNW_BUILD_SERVER)
    target_sources(rollnw_test PRIVATE server_transport.cpp server_broker.cpp server_edit_admission.cpp server_sim_loopback.cpp server_sim_dm.cpp)
    target_link_libraries(rollnw_test PRIVATE nw-server-gns)
    set_source_files_properties(server_sim_loopback.cpp PROPERTIES
        COMPILE_DEFINITIONS "ROLLNW_TEST_SERVER_EXECUTABLE=\"$<TARGET_FILE:rollnw-server>\"")
    set_property(SOURCE server_sim_checkpoints.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS "ROLLNW_TEST_SERVER_EXECUTABLE=\"$<TARGET_FILE:rollnw-server>\"")
    set_property(SOURCE rollnw_client_live_session.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS "ROLLNW_TEST_SERVER_EXECUTABLE=\"$<TARGET_FILE:rollnw-server>\"")
    add_dependencies(rollnw_test rollnw-server)
endif()

if(TARGET RmlUi::RmlUi)
    set_property(SOURCE rollnw_client_launcher.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS "ROLLNW_TEST_HAS_RMLUI=1")
    target_sources(rollnw_test PRIVATE
        rollnw_client_input.cpp
        rollnw_client_loading.cpp
        rollnw_client_rml_files.cpp
        rollnw_client_sdl_runtime.cpp
        ../tools/client/play_audio.cpp
        ../tools/client/client_system_interface.cpp
        ../tools/client/client_runtime.cpp
        rollnw_client_rml_runtime.cpp
        ../tools/client/client_rml_runtime.cpp
        ../tools/client/live_play_hud_view.cpp
        ../tools/client/client_rml_file_interface.cpp
        rollnw_client_browser_workspace.cpp
        rollnw_client_object_workbench.cpp
        rollnw_client_inventory_appearance.cpp
        rollnw_client_external_workbench.cpp
        rollnw_client_received_text_panel.cpp
        rollnw_client_runtime_input.cpp
        ../tools/client/gameplay_input.cpp
        ../tools/client/launcher_view.cpp
        ../tools/client/runtime_input.cpp
        ../tools/client/loading_view.cpp
        ../tools/client/browser_view.cpp
        ../tools/client/browser_sheet.cpp
        ../tools/client/browser_details.cpp
        ../tools/client/browser_home.cpp
        ../tools/client/browser_item_preview.cpp
        server_browser_item_preview.cpp
        ../tools/client/browser_workbench.cpp
        ../tools/client/browser_area_objects.cpp
        ../tools/client/browser_classes.cpp
        rollnw_client_browser_classes.cpp
        ../tools/client/browser_variables.cpp
        rollnw_client_browser_variables.cpp
        ../tools/client/browser_appearance.cpp
        rollnw_client_browser_appearance.cpp
        ../tools/client/browser_inventory.cpp
        ../tools/client/browser_icons.cpp
        ../tools/client/browser_lists.cpp
        rollnw_client_browser_lists.cpp
        rollnw_client_browser_inventory.cpp
        ../tools/client/browser_feats.cpp
        rollnw_client_browser_feats.cpp
        ../tools/client/browser_spells.cpp
        rollnw_client_browser_spells.cpp
        rollnw_client_browser_sheet.cpp
        rollnw_client_browser_details.cpp
        rollnw_client_workbench_titles.cpp
        rollnw_client_appearance_records.cpp
        ../tools/client/shell_view.cpp
        ../tools/client/smalls_view.cpp
        ../tools/client/client_preferences.cpp
        ../tools/client/project_import.cpp
        ../tools/client/local_server.cpp
        ../tools/client/project_resource_drag.cpp
        ../tools/client/area_object_editor.cpp
        ../tools/client/area_commands.cpp
        ../tools/client/area_tile_editor.cpp
        ../tools/client/area_tile_editor_runtime.cpp
        ../tools/client/renderer.cpp
        rollnw_client_rml_smalls_data_model.cpp
        rollnw_client_rml_smalls_expression_binding.cpp
        rollnw_client_rml_smalls_language_binding.cpp
        ../tools/client/live_play_hud_view.cpp
        ../tools/client/play_preview_view.cpp
        ../tools/client/play_preview_inventory.cpp
        ../tools/client/play_quickbar.cpp
        ../tools/client/play_preview_runtime.cpp
        ../tools/client/runtime_input_renderer.cpp
        ../tools/client/client_metrics.cpp
        ../tools/client/command_view.cpp
        ../tools/client/client_input.cpp
        ../tools/client/editor_input.cpp
        ../external/RmlUi-6.2/Backends/RmlUi_Platform_SDL.cpp
        ../tools/client/creature_body_part_editor.cpp
        ../tools/client/color_picker.cpp
        ../tools/client/creature_workbench_view.cpp
        ../tools/client/inventory_drag.cpp
        ../tools/client/inventory_workbench_view.cpp
        ../tools/client/appearance_view.cpp
        ../tools/client/item_editor.cpp
        ../tools/client/item_preview.cpp
        ../tools/client/item_editor_data_model.cpp
        ../tools/client/toolset_backend.cpp
        ../tools/client/toolset_backend_editor_commands.cpp
        ../tools/client/toolset_backend_shell_commands.cpp
        ../tools/client/toolset_backend_property_commands.cpp
        ../tools/client/toolset_backend_object_commands.cpp
        ../tools/client/browser_commands.cpp
        ../tools/client/blueprint_commands.cpp
        ../tools/client/blueprint_reference_commands.cpp
        ../tools/client/blueprint_update_job.cpp
        ../tools/client/workspace_view.cpp
        ../tools/client/dialog_view.cpp
        ../tools/client/object_workbench_view.cpp
        ../tools/client/object_workbench_view_interactions.cpp
        ../tools/ui/rml_smalls_data_model.cpp
        ../tools/ui/rml_smalls_expression_binding.cpp
        ../tools/ui/rml_smalls_language_binding.cpp
        ../tools/ui/rml_smalls_bridge.cpp
        ../tools/ui/rml_managed_list.cpp
        ../tools/ui/smalls_diagnostics.cpp
        ../tools/ui/smalls_rmlui.cpp
        ../tools/ui/smalls_ui_v1.cpp
    )
    target_include_directories(rollnw_test PRIVATE
        ../external/RmlUi-6.2/Include
    )
    set_source_files_properties(
        rollnw_client_sdl_runtime.cpp
        ../tools/client/client_system_interface.cpp
        ../tools/client/client_input.cpp
        ../external/RmlUi-6.2/Backends/RmlUi_Platform_SDL.cpp
        PROPERTIES
            INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/external/RmlUi-6.2/Backends"
            COMPILE_DEFINITIONS RMLUI_SDL_VERSION_MAJOR=3)
    target_link_libraries(rollnw_test PRIVATE RmlUi::RmlUi SDL3::SDL3 rollnw_dialogue_text)
    set_property(SOURCE rollnw_client_live_session.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS "ROLLNW_TEST_HAS_LOCAL_SERVER=1")
endif()

if(CMAKE_HOST_UNIX)
    target_link_libraries(rollnw_test PRIVATE dl)
endif()

if(TARGET rollnw-client)
    target_include_directories(rollnw_test SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/external/RmlUi-6.2/Backends)
    target_sources(rollnw_test PRIVATE
        rollnw_client_application.cpp
        rollnw_client_gfx_resources.cpp
        ../tools/client/rml_nwgfx_renderer.cpp
        ../tools/client/rml_nwgfx_shaders.cpp
        rollnw_client_project_import.cpp
        rollnw_client_blueprint_jobs.cpp
    )
    target_link_libraries(rollnw_test PRIVATE SDL3::SDL3)
    target_compile_definitions(rollnw_test PRIVATE
        ROLLNW_TEST_CLIENT_EXECUTABLE="$<TARGET_FILE:rollnw-client>")
    add_dependencies(rollnw_test rollnw-client)
    if(ROLLNW_BUILD_SERVER)
        target_sources(rollnw_test PRIVATE rollnw_client_local_server.cpp rollnw_client_panel_processes.cpp)
        target_compile_definitions(rollnw_test PRIVATE
            ROLLNW_TEST_PANEL_PROBE=1
            ROLLNW_TEST_SELF_EXECUTABLE="$<TARGET_FILE:rollnw_test>")
        set_source_files_properties(rollnw_client_local_server.cpp PROPERTIES
            COMPILE_DEFINITIONS "ROLLNW_TEST_SERVER_EXECUTABLE=\"$<TARGET_FILE:rollnw-server>\"")
        add_dependencies(rollnw_test rollnw-server)
    endif()
endif()

# A test process initializes the dedicated-server resource, rules, and tileset
# services before GoogleTest runs. Registering every case as a separate CTest
# process repeated that fixed startup for every case. GoogleTest's stable
# sharding protocol retains eight isolated test processes while amortizing
# startup across a bounded batch of cases in each process.
set(ROLLNW_TEST_SHARD_COUNT 8)
set(ROLLNW_TEST_TMP_FIXTURE rollnw_test_tmp)
add_test(
    NAME rollnw_test_prepare_tmp
    COMMAND ${CMAKE_COMMAND}
        -DROLLNW_TEST_TMP_DIR=$<TARGET_FILE_DIR:rollnw_test>/tmp
        -P ${CMAKE_CURRENT_SOURCE_DIR}/prepare_test_tmp.cmake)
set_tests_properties(rollnw_test_prepare_tmp PROPERTIES
    FIXTURES_SETUP ${ROLLNW_TEST_TMP_FIXTURE})

math(EXPR ROLLNW_TEST_LAST_SHARD "${ROLLNW_TEST_SHARD_COUNT} - 1")
foreach(ROLLNW_TEST_SHARD_INDEX RANGE ${ROLLNW_TEST_LAST_SHARD})
    set(ROLLNW_TEST_SHARD_NAME "rollnw_test_shard_${ROLLNW_TEST_SHARD_INDEX}")
    add_test(
        NAME ${ROLLNW_TEST_SHARD_NAME}
        COMMAND $<TARGET_FILE:rollnw_test>)
    set_tests_properties(${ROLLNW_TEST_SHARD_NAME} PROPERTIES
        ENVIRONMENT
            "GTEST_TOTAL_SHARDS=${ROLLNW_TEST_SHARD_COUNT};GTEST_SHARD_INDEX=${ROLLNW_TEST_SHARD_INDEX}"
        FIXTURES_REQUIRED ${ROLLNW_TEST_TMP_FIXTURE}
        WORKING_DIRECTORY $<TARGET_FILE_DIR:rollnw_test>)
endforeach()

install(TARGETS rollnw_test)
install(DIRECTORY test_data/ DESTINATION bin/test_data)

if(ROLLNW_BUILD_SERVER)
    add_executable(rollnw_browser_probe server_browser_probe.cpp)
    target_link_libraries(rollnw_browser_probe PRIVATE rollnw_client_core nw-server-gns)
    if(TARGET rollnw_client_nwn)
        target_link_libraries(rollnw_browser_probe PRIVATE rollnw_client_nwn)
        target_compile_definitions(rollnw_browser_probe PRIVATE ROLLNW_BROWSER_PROBE_AREA_ASSETS=1)
    endif()
    rollnw_configure_test_runtime_libs(rollnw_browser_probe GNS)
    set_project_warnings(rollnw_browser_probe OWN_SOURCES)
endif()

add_executable(rollnw_browser_test main.cpp rollnw_client_choices.cpp rollnw_client_authoring.cpp rollnw_client_workbench_text.cpp ../tools/ui/smalls_object_properties.cpp smalls_text_values.cpp server_browser.cpp server_catalog_revisions.cpp server_browser_revisions.cpp server_browser_assets.cpp server_browser_views.cpp server_browser_metadata.cpp server_scalar_variables.cpp rollnw_client_startup_models.cpp rollnw_client_helper_preview.cpp rollnw_client_object_preview.cpp rollnw_client_gallery_preview.cpp)
add_dependencies(rollnw_browser_test copy-files2)
target_compile_definitions(rollnw_browser_test PRIVATE ROLLNW_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(rollnw_browser_test PRIVATE rollnw_client_core GTest::gtest)
if(TARGET rollnw_client_nwn)
    target_sources(rollnw_browser_test PRIVATE server_nwn_object_assets.cpp server_nwn_body_assets.cpp server_nwn_item_assets.cpp server_nwn_model_assets.cpp server_nwn_tile_assets.cpp server_nwn_creature_assets.cpp server_nwn_area_assets.cpp)
    target_link_libraries(rollnw_browser_test PRIVATE rollnw_client_nwn)
endif()
rollnw_configure_test_runtime_libs(rollnw_browser_test GNS)
add_test(NAME server_browser_contracts COMMAND rollnw_browser_test)
set_tests_properties(server_browser_contracts PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

if(TARGET rollnw_client_scene)
    add_executable(rollnw_browser_scene_test main.cpp server_browser_object_loading.cpp server_nwn_helper_scene.cpp server_nwn_object_scene.cpp server_nwn_area_scene.cpp server_nwn_body_scene.cpp server_nwn_item_scene.cpp server_browser_body_preview.cpp
        render_viewer_area_selection.cpp render_viewer_prepared_exchange.cpp ../tools/ui/smalls_property_tree.cpp)
    add_dependencies(rollnw_browser_scene_test copy-files2)
    target_include_directories(rollnw_browser_scene_test PRIVATE ../tools/ui)
    target_compile_definitions(rollnw_browser_scene_test PRIVATE ROLLNW_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(rollnw_browser_scene_test PRIVATE rollnw_client_scene GTest::gtest)
    rollnw_configure_test_runtime_libs(rollnw_browser_scene_test GNS RENDER)
    set_project_warnings(rollnw_browser_scene_test OWN_SOURCES)
    foreach(viewport_test IN ITEMS rollnw_browser_scene_test rollnw_test)
        add_custom_command(TARGET ${viewport_test} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/lib/nw/render/shaders"
                $<TARGET_FILE_DIR:${viewport_test}>/shaders
            VERBATIM)
    endforeach()
    add_test(NAME server_browser_presentation_contracts COMMAND rollnw_browser_scene_test
        "--gtest_filter=BrowserAreaPresentations.*:PreparedArea*.*:NwnAreaScenes.Rejects*:NwnAreaScenes.Empty*:NwnAreaScenes.ViewerSession*:NwnAreaScenes.Geometryless*:NwnBodyScenes.Rejects*:NwnItemScenes.Rejects*:NwnObjectScenes.*:NwnHelperScenes.*:PreparedHelperScenes.*:PreparedStaticObjectScenes.*:PreparedObjectSession.*:PreparedVisualExchange.*:PreparedGalleryScenes.*:BrowserObjectLoadingTest.*")
    set_tests_properties(server_browser_presentation_contracts PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME server_browser_viewport_contracts COMMAND rollnw_browser_scene_test
        "--gtest_filter=BrowserClientViewport.*")
    set_tests_properties(server_browser_viewport_contracts PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;LP_NUM_THREADS=2"
        RUN_SERIAL TRUE TIMEOUT 90)
endif()

add_executable(rollnw_smalls_vm_test main.cpp smalls_virtual_machine.cpp)
add_dependencies(rollnw_smalls_vm_test copy-files2)
target_include_directories(rollnw_smalls_vm_test PRIVATE ${CMAKE_SOURCE_DIR}/lib)
target_compile_definitions(rollnw_smalls_vm_test PRIVATE ROLLNW_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(rollnw_smalls_vm_test PRIVATE nw GTest::gtest)
set_project_warnings(rollnw_smalls_vm_test OWN_SOURCES)
add_test(NAME smalls_vm_contracts COMMAND rollnw_smalls_vm_test)
set_tests_properties(smalls_vm_contracts PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

# Storage tests need neither kernel startup nor a graphics/display connection.
if(ROLLNW_BUILD_SERVER)
    add_executable(rollnw_workspace_test server_workspace_store.cpp util_error_context.cpp)
    target_link_libraries(rollnw_workspace_test PRIVATE nw-server sqlite3 GTest::gtest_main)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
      target_compile_definitions(rollnw_workspace_test PRIVATE ROLLNW_WORKSPACE_OS_FAULTS=1)
      target_link_options(rollnw_workspace_test PRIVATE
        "-Wl,--wrap=write" "-Wl,--wrap=fsync" "-Wl,--wrap=rename")
    endif()
    set_project_warnings(rollnw_workspace_test OWN_SOURCES)
    add_test(NAME server_workspace_contracts COMMAND rollnw_workspace_test)

    add_executable(rollnw_workspace_protocol_test server_workspace_protocol.cpp server_workspace_compression.cpp server_view_protocol.cpp server_view_transfer.cpp server_view_interest.cpp server_propset_protocol.cpp server_propset_replica.cpp server_rule_catalogue_protocol.cpp server_rule_catalogue_cache.cpp)
    target_link_libraries(rollnw_workspace_protocol_test PRIVATE nw-server GTest::gtest_main)
    set_project_warnings(rollnw_workspace_protocol_test OWN_SOURCES)
    add_test(NAME server_workspace_protocol_contracts COMMAND rollnw_workspace_protocol_test)

    add_executable(rollnw_workspace_targets_test main.cpp server_workspace_targets.cpp server_workspace_graphs.cpp server_workspace_identities.cpp server_workspace_operations.cpp server_workspace_checkpoints.cpp server_workspace_views.cpp server_view_subscriptions.cpp server_rule_catalogue_subscriptions.cpp server_catalog_areas.cpp server_catalog_blueprints.cpp server_profile_displays.cpp server_toolset_preview_records.cpp server_propset_replication.cpp server_text_bindings.cpp server_object_assignments.cpp server_object_history.cpp server_workspace_intents.cpp server_workspace_history.cpp server_rule_catalogues.cpp smalls_record_snapshot.cpp server_editable_fields.cpp ${ROLLNW_WORKSPACE_SHARED_TEST_SOURCES})
    add_dependencies(rollnw_workspace_targets_test copy-files2)
    target_compile_definitions(rollnw_workspace_targets_test PRIVATE ROLLNW_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(rollnw_workspace_targets_test PRIVATE nw-server nw-compat-nwn1 GTest::gtest)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT ENABLE_SANITIZER_ADDRESS)
      target_sources(rollnw_workspace_targets_test PRIVATE server_checkpoint_allocations.cpp)
      target_compile_definitions(rollnw_workspace_targets_test PRIVATE ROLLNW_CHECKPOINT_ALLOCATIONS=1)
      target_link_options(rollnw_workspace_targets_test PRIVATE
        "-Wl,--wrap=_Znwm" "-Wl,--wrap=_Znam"
        "-Wl,--wrap=_ZnwmRKSt9nothrow_t" "-Wl,--wrap=_ZnamRKSt9nothrow_t"
        "-Wl,--wrap=_ZnwmSt11align_val_t" "-Wl,--wrap=_ZnamSt11align_val_t"
        "-Wl,--wrap=_ZnwmSt11align_val_tRKSt9nothrow_t"
        "-Wl,--wrap=_ZnamSt11align_val_tRKSt9nothrow_t")
    endif()
    set_project_warnings(rollnw_workspace_targets_test OWN_SOURCES)
    add_test(NAME server_workspace_targets_contracts COMMAND rollnw_workspace_targets_test)
    add_test(NAME server_profile_display_boundary
        COMMAND ${CMAKE_COMMAND} -DROLLNW_SOURCE_DIR=${CMAKE_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/profile_display_boundary.cmake)
    set_tests_properties(server_workspace_targets_contracts PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

    # Link-boundary proof: links ONLY core targets (nw-core, nw-nav, nw-gameplay,
    # nw-server) with zero NWN1 compatibility library linked.
    add_executable(nw_core_isolation_test core_nwn1_isolation.cpp)
    target_compile_definitions(nw_core_isolation_test PRIVATE ROLLNW_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(nw_core_isolation_test PRIVATE nw-core nw-nav nw-physics nw-gameplay nw-server GTest::gtest_main)
    set_project_warnings(nw_core_isolation_test OWN_SOURCES)
    add_test(NAME core_nwn1_isolation_contracts COMMAND nw_core_isolation_test)

    add_executable(rollnw_workspace_transport_test main.cpp server_workspace_authoring.cpp server_workspace_transport.cpp server_browser_revision_transport.cpp server_transport.cpp server_view_transport.cpp)
    target_compile_definitions(rollnw_workspace_transport_test PRIVATE
        ROLLNW_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
        ROLLNW_SERVER_EXECUTABLE="$<TARGET_FILE:rollnw-server>")
    add_dependencies(rollnw_workspace_transport_test rollnw-server)
    target_link_libraries(rollnw_workspace_transport_test PRIVATE nw-server-gns rollnw_client_core sqlite3 GTest::gtest)
    if(TARGET rollnw_client_scene)
        target_link_libraries(rollnw_workspace_transport_test PRIVATE rollnw_client_scene)
        target_compile_definitions(rollnw_workspace_transport_test PRIVATE ROLLNW_TEST_CLIENT_SCENES=1)
        rollnw_configure_test_runtime_libs(rollnw_workspace_transport_test GNS RENDER)
    else()
        rollnw_configure_test_runtime_libs(rollnw_workspace_transport_test GNS)
    endif()
    set_project_warnings(rollnw_workspace_transport_test OWN_SOURCES)
    set(ROLLNW_WORKSPACE_TRANSPORT_STARTUP_FILTER
        "*WorkspaceEditingStartup*:*WorkspaceStartup*:*WorkspaceSpatialStartup*")
    add_test(NAME server_workspace_transport_contracts
        COMMAND rollnw_workspace_transport_test
            "--gtest_filter=-${ROLLNW_WORKSPACE_TRANSPORT_STARTUP_FILTER}")
    set_tests_properties(server_workspace_transport_contracts PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    foreach(ROLLNW_TRANSPORT_SHARD_INDEX RANGE 0 1)
        set(ROLLNW_TRANSPORT_SHARD_NAME "server_workspace_transport_startup_shard_${ROLLNW_TRANSPORT_SHARD_INDEX}")
        add_test(NAME ${ROLLNW_TRANSPORT_SHARD_NAME}
            COMMAND rollnw_workspace_transport_test
                "--gtest_filter=${ROLLNW_WORKSPACE_TRANSPORT_STARTUP_FILTER}")
        set_tests_properties(${ROLLNW_TRANSPORT_SHARD_NAME} PROPERTIES
            ENVIRONMENT "GTEST_TOTAL_SHARDS=2;GTEST_SHARD_INDEX=${ROLLNW_TRANSPORT_SHARD_INDEX}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endforeach()
endif()
