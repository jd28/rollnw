add_library(rollnw_client_core STATIC
    area_creation.cpp
    area_tile_interaction.cpp
    area_tile_palette.cpp
    area_map.cpp
    area_navigation.cpp
    area_tile_edits.cpp
    area_tile_brush.cpp
    appearance_catalog.cpp
    blueprint_edits.cpp
    blueprint_references.cpp
    blueprint_operations.cpp
    client_frame.cpp
    client_edit_trace.cpp
    client_input_routes.cpp
    client_ui_action.cpp
    command_bus.cpp
    dialog_document.cpp
    dock_layout.cpp
    browser_session.cpp
    launcher_state.cpp
    live_session.cpp
    live_play_hud.cpp
    browser_assets.cpp
    browser_authoring.cpp
    browser_record_candidates.cpp
    browser_tile_edits.cpp
    browser_views.cpp
    browser_preview.cpp
    browser_metadata.cpp
    browser_catalogues.cpp
    browser_module_presentation.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/object_inspection_details.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/object_list_presentation.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/creature_class_presentation.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/creature_sheet_presentation.cpp
    forward_plus_debug.cpp
    object_document.cpp
    object_edits.cpp
    object_edits_spatial.cpp
    object_edits_inventory.cpp
    object_edits_encounter_sound.cpp
    object_edits_variables.cpp
    object_edits_appearance.cpp
    object_edits_spells.cpp
    object_edits_item_visuals.cpp
    object_locstring.cpp
    object_workbench.cpp
    pc_input.cpp
    preview_session.cpp
    project.cpp
    project_ignore.cpp
    resource_document.cpp
    script_commands.cpp
    shell_controller.cpp
    sound_catalog.cpp
    startup_models.cpp
    terminal.cpp
    workspace.cpp
    workbench_information.cpp
    workbench_lists.cpp
    workbench_catalogues.cpp
    workbench_spells.cpp
    workbench_titles.cpp
    workbench_choices.cpp
    workbench_text.cpp
    workbench_appearance.cpp
    workbench_body_preview.cpp
    workbench_preview_records.cpp
    workbench_item_preview.cpp
    workbench_object_preview.cpp
    workbench_helper_preview.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/creature_feat_presentation.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/creature_spell_presentation.cpp
)

target_include_directories(rollnw_client_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/lib
)

target_link_libraries(rollnw_client_core PUBLIC nw nw-nav nw-gameplay nw-server)
if(TARGET nw-server-gns)
    target_sources(rollnw_client_core PRIVATE browser_connection.cpp live_connection.cpp)
    target_link_libraries(rollnw_client_core PUBLIC nw-server-gns)
    target_compile_definitions(rollnw_client_core PUBLIC ROLLNW_WITH_SERVER=1)
endif()

if(UNIX)
    target_link_libraries(rollnw_client_core PUBLIC dl)
endif()

if(TARGET nw-render-nwn)
    add_library(rollnw_client_nwn STATIC nwn_preview_assets.cpp nwn_object_assets.cpp nwn_item_assets.cpp nwn_body_assets.cpp nwn_model_assets.cpp nwn_tile_assets.cpp nwn_creature_assets.cpp nwn_area_assets.cpp)
    target_link_libraries(rollnw_client_nwn PUBLIC rollnw_client_core nw-render-nwn)
    set_project_warnings(rollnw_client_nwn OWN_SOURCES)
endif()

if(TARGET rollnw_client_nwn AND TARGET nw-render-viewer)
    add_library(rollnw_client_scene STATIC nwn_object_scene.cpp nwn_item_scene.cpp nwn_body_scene.cpp nwn_area_scene.cpp browser_area_presentation.cpp browser_area_loading.cpp browser_membership_assets.cpp browser_preview_assets.cpp browser_object_loading.cpp browser_body_preview.cpp live_play_runtime.cpp viewer_viewport.cpp)
    target_link_libraries(rollnw_client_scene PUBLIC rollnw_client_nwn nw-render-viewer nw-physics)
    set_project_warnings(rollnw_client_scene OWN_SOURCES)
endif()

if(NOT ROLLNW_BUILD_CLIENT)
    return()
endif()

set(RMLUI_BACKENDS_DIR "${CMAKE_SOURCE_DIR}/external/RmlUi-6.2/Backends")
set(RMLUI_INCLUDE_DIR  "${CMAKE_SOURCE_DIR}/external/RmlUi-6.2/Include")

add_executable(rollnw-client
    area_commands.cpp
    area_object_editor.cpp
    area_object_editor_runtime.cpp
    area_tile_editor.cpp
    area_tile_editor_runtime.cpp
    blueprint_commands.cpp
    blueprint_reference_commands.cpp
    blueprint_update_job.cpp
    local_server.cpp
    browser_view.cpp
    browser_sheet.cpp
    browser_details.cpp
    browser_home.cpp
    browser_item_preview.cpp
    browser_workbench.cpp
    browser_area_objects.cpp
    browser_classes.cpp
    browser_variables.cpp
    browser_appearance.cpp
    browser_inventory.cpp
    browser_icons.cpp
    browser_lists.cpp
    browser_feats.cpp
    browser_spells.cpp
    client_application.cpp
    client_application_browser.cpp
    client_application_frame.cpp
    play_audio.cpp
    client_application_input.cpp
    client_application_editor.cpp
    client_application_placement.cpp
    client_application_preview.cpp
    client_application_shell.cpp
    client_application_workbench.cpp
    client_application_keys.cpp
    client_application_pointer.cpp
    client_application_release.cpp
    client_application_commands.cpp
    client_application_workspace.cpp
    client_system_interface.cpp
    client_cli.cpp
    client_preferences.cpp
    client_runtime.cpp
    client_rml_runtime.cpp
    client_rml_file_interface.cpp
    command_view.cpp
    client_input.cpp
    client_metrics.cpp
    creature_body_part_editor.cpp
    color_picker.cpp
    creature_workbench_view.cpp
    inventory_drag.cpp
    inventory_workbench_view.cpp
    appearance_view.cpp
    appearance_view_runtime.cpp
    dialog_view.cpp
    editor_input.cpp
    browser_commands.cpp
    item_editor.cpp
    item_preview.cpp
    item_editor_data_model.cpp
    launcher_view.cpp
    live_play_hud_view.cpp
    loading_view.cpp
    loading_runtime.cpp
    workspace_view.cpp
    main.cpp
    object_workbench_view.cpp
    object_workbench_view_interactions.cpp
    play_preview_view.cpp
    play_preview_runtime.cpp
    play_preview_inventory.cpp
    play_quickbar.cpp
    project_import.cpp
    project_resource_drag.cpp
    gameplay_input.cpp
    runtime_input.cpp
    runtime_input_renderer.cpp
    shell_view.cpp
    smalls_view.cpp
    renderer.cpp
    toolset_backend.cpp
    toolset_backend_editor_commands.cpp
    toolset_backend_shell_commands.cpp
    toolset_backend_property_commands.cpp
    toolset_backend_object_commands.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/rml_smalls_bridge.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/rml_smalls_data_model.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/rml_smalls_expression_binding.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/rml_smalls_language_binding.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/smalls_diagnostics.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/smalls_creature_feats.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/smalls_creature_inventory.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/smalls_object_properties.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/smalls_creature_spells.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/smalls_item_icons.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/rml_generated_texture.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/rml_managed_list.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/smalls_property_tree.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/smalls_rmlui.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/smalls_ui_v1.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/ui_v1.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/virtual_combobox.cpp
    ${CMAKE_SOURCE_DIR}/tools/ui/virtual_list.cpp
    ${RMLUI_BACKENDS_DIR}/RmlUi_Platform_SDL.cpp
)

if(TARGET rollnw-server)
    add_dependencies(rollnw-client rollnw-server)
endif()
if((WIN32 OR APPLE) AND TARGET rollnw-gns)
    add_custom_command(TARGET rollnw-client POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:rollnw-gns> $<TARGET_FILE_DIR:rollnw-client>)
endif()
rollnw_use_tool_version(rollnw-client)

target_include_directories(rollnw-client PRIVATE
    ${CMAKE_SOURCE_DIR}/tools/mudl
    ${CMAKE_SOURCE_DIR}/tools/ui
)

# Mark RmlUi headers as SYSTEM to suppress warnings from external code
target_include_directories(rollnw-client SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}/external
    ${CMAKE_SOURCE_DIR}/external/glm
    ${RMLUI_BACKENDS_DIR}
    ${RMLUI_INCLUDE_DIR}
)

target_compile_definitions(rollnw-client PRIVATE
    RMLUI_SDL_VERSION_MAJOR=3
    ROLLNW_CLIENT_APP_ID="org.rollnw.client"
)

target_sources(rollnw-client PRIVATE
  renderer_nwgfx.cpp
  rml_nwgfx_renderer.cpp
  rml_nwgfx_shaders.cpp
)
target_compile_definitions(rollnw-client PRIVATE ROLLNW_CLIENT_USE_NWGFX_BACKEND=1)

target_link_libraries(rollnw-client PRIVATE rollnw_client_core SDL3::SDL3)
# Keep optional system text dependencies off the server and other client sources.
add_library(rollnw_dialogue_text STATIC dialogue_text.cpp)
set_project_warnings(rollnw_dialogue_text OWN_SOURCES)
target_include_directories(rollnw_dialogue_text SYSTEM PRIVATE ${RMLUI_INCLUDE_DIR})
target_link_libraries(rollnw-client PRIVATE rollnw_dialogue_text)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PANGOCAIRO QUIET IMPORTED_TARGET pangocairo>=1.46)
endif()
if(TARGET PkgConfig::PANGOCAIRO)
    target_link_libraries(rollnw_dialogue_text PRIVATE PkgConfig::PANGOCAIRO)
    target_compile_definitions(rollnw_dialogue_text PRIVATE ROLLNW_WITH_PANGO=1)
else()
    message(STATUS "rollnw-client: PangoCairo unavailable, using bundled dialogue fonts only")
endif()
if(TARGET rollnw_client_nwn)
    target_link_libraries(rollnw-client PRIVATE rollnw_client_nwn)
endif()
target_link_libraries(rollnw-client PRIVATE nw-gfx)
target_link_libraries(rollnw-client PRIVATE
    nw-render
    nw-render-gltf
    nw-render-nwn
    nw-render-ozz
    nw-render-viewer
    rollnw_client_scene
)

if(TARGET RmlUi::RmlUi)
    target_link_libraries(rollnw_dialogue_text PRIVATE RmlUi::RmlUi)
    target_link_libraries(rollnw-client PRIVATE RmlUi::RmlUi)
elseif(TARGET rmlui_core)
    target_link_libraries(rollnw_dialogue_text PRIVATE rmlui_core)
    target_link_libraries(rollnw-client PRIVATE rmlui_core)
else()
    message(FATAL_ERROR "rollnw-client: cannot find RmlUi target")
endif()

if(APPLE)
    set_target_properties(rollnw-client PROPERTIES
        INSTALL_RPATH "@loader_path"
        BUILD_RPATH "@loader_path"
    )
elseif(UNIX)
    target_link_libraries(rollnw-client PRIVATE dl)
    set_target_properties(rollnw-client PROPERTIES
        INSTALL_RPATH "$ORIGIN"
        BUILD_RPATH_USE_ORIGIN TRUE
    )
endif()

# Copy fonts next to the binary so SDL_GetBasePath() finds them at runtime
set(ROLLNW_CLIENT_FONT_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/inter")
set(ROLLNW_CLIENT_MONO_FONT_ASSET "${CMAKE_SOURCE_DIR}/external/imgui-1.92.7/misc/fonts/Cousine-Regular.ttf")
set(ROLLNW_CLIENT_MONO_FONT_LICENSE "${CMAKE_SOURCE_DIR}/external/imgui-1.92.7/docs/FONTS.md")
set(ROLLNW_CLIENT_UI_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/ui")
file(GLOB ROLLNW_CLIENT_RENDER_SHADER_FILES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/lib/nw/render/shaders/*.hlsl"
)
set(ROLLNW_CLIENT_SHADER_COPY_STAMP "${CMAKE_CURRENT_BINARY_DIR}/rollnw-client_shaders.stamp")
add_custom_command(
    OUTPUT "${ROLLNW_CLIENT_SHADER_COPY_STAMP}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/lib/nw/render/shaders"
        $<TARGET_FILE_DIR:rollnw-client>/shaders
    COMMAND ${CMAKE_COMMAND} -E touch
        "${ROLLNW_CLIENT_SHADER_COPY_STAMP}"
    DEPENDS ${ROLLNW_CLIENT_RENDER_SHADER_FILES}
    VERBATIM
)
add_custom_target(rollnw-client-copy-shaders DEPENDS "${ROLLNW_CLIENT_SHADER_COPY_STAMP}")
add_dependencies(rollnw-client rollnw-client-copy-shaders)
add_custom_target(rollnw-client-copy-stdlib
    COMMAND ${CMAKE_COMMAND} -E remove_directory
        $<TARGET_FILE_DIR:rollnw-client>/stdlib
    COMMAND ${CMAKE_COMMAND} -E make_directory
        $<TARGET_FILE_DIR:rollnw-client>/stdlib/core
        $<TARGET_FILE_DIR:rollnw-client>/stdlib/nwn1
        $<TARGET_FILE_DIR:rollnw-client>/stdlib/toolset
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/lib/nw/smalls/scripts/core"
        $<TARGET_FILE_DIR:rollnw-client>/stdlib/core
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/lib/nw/smalls/scripts/nwn1"
        $<TARGET_FILE_DIR:rollnw-client>/stdlib/nwn1
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/tools/ui/scripts/toolset"
        $<TARGET_FILE_DIR:rollnw-client>/stdlib/toolset
    VERBATIM
)
add_dependencies(rollnw-client rollnw-client-copy-stdlib)
add_custom_target(rollnw-client-copy-ui
    COMMAND ${CMAKE_COMMAND} -E remove_directory
        $<TARGET_FILE_DIR:rollnw-client>/ui
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${ROLLNW_CLIENT_UI_ASSETS}"
        $<TARGET_FILE_DIR:rollnw-client>/ui
    VERBATIM
)
add_dependencies(rollnw-client rollnw-client-copy-ui)
add_custom_command(TARGET rollnw-client POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ROLLNW_CLIENT_FONT_ASSETS}/Inter-Regular.ttf"
        "${ROLLNW_CLIENT_FONT_ASSETS}/Inter-Medium.ttf"
        "${ROLLNW_CLIENT_FONT_ASSETS}/Inter-SemiBold.ttf"
        "${ROLLNW_CLIENT_FONT_ASSETS}/Inter-Bold.ttf"
        $<TARGET_FILE_DIR:rollnw-client>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ROLLNW_CLIENT_FONT_ASSETS}/LICENSE.txt"
        $<TARGET_FILE_DIR:rollnw-client>/Inter-LICENSE.txt
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ROLLNW_CLIENT_MONO_FONT_ASSET}"
        $<TARGET_FILE_DIR:rollnw-client>/Cousine-Regular.ttf
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ROLLNW_CLIENT_MONO_FONT_LICENSE}"
        $<TARGET_FILE_DIR:rollnw-client>/Cousine-LICENSE.md
)

if(ROLLNW_BUNDLED_SDL AND TARGET SDL3::SDL3-shared)
    add_custom_command(TARGET rollnw-client POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:SDL3::SDL3-shared>
            $<TARGET_FILE_DIR:rollnw-client>
    )
endif()

# Windows has no RPATH, so a build-tree run only finds the shader compiler if
# it sits beside the executable. The install rules cover packaged artifacts;
# this covers running rollnw-client straight out of the build directory.
if((WIN32 OR APPLE) AND ROLLNW_SHADER_COMPILER_RUNTIME_LIBS)
    add_custom_command(TARGET rollnw-client POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${ROLLNW_SHADER_COMPILER_RUNTIME_LIBS}
            $<TARGET_FILE_DIR:rollnw-client>
    )
endif()

install(TARGETS rollnw-client RUNTIME DESTINATION bin)
# Declared here too, not just alongside mudl, so a client-only install tree is
# still complete.
if(ROLLNW_SHADER_COMPILER_RUNTIME_LIBS)
    install(FILES ${ROLLNW_SHADER_COMPILER_RUNTIME_LIBS} DESTINATION bin)
endif()
install(FILES
    "${ROLLNW_CLIENT_FONT_ASSETS}/Inter-Regular.ttf"
    "${ROLLNW_CLIENT_FONT_ASSETS}/Inter-Medium.ttf"
    "${ROLLNW_CLIENT_FONT_ASSETS}/Inter-SemiBold.ttf"
    "${ROLLNW_CLIENT_FONT_ASSETS}/Inter-Bold.ttf"
    DESTINATION bin
)
install(FILES "${ROLLNW_CLIENT_FONT_ASSETS}/LICENSE.txt" DESTINATION bin RENAME Inter-LICENSE.txt)
install(FILES "${ROLLNW_CLIENT_MONO_FONT_ASSET}" DESTINATION bin RENAME Cousine-Regular.ttf)
install(FILES "${ROLLNW_CLIENT_MONO_FONT_LICENSE}" DESTINATION bin RENAME Cousine-LICENSE.md)
install(DIRECTORY "${ROLLNW_CLIENT_UI_ASSETS}/" DESTINATION bin/ui)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/lib/nw/render/shaders/" DESTINATION bin/shaders)
install(CODE "
    file(REMOVE_RECURSE
        \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/stdlib/core\"
        \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/stdlib/nwn1\"
        \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/stdlib/toolset\"
    )
")
install(DIRECTORY "${CMAKE_SOURCE_DIR}/lib/nw/smalls/scripts/core/" DESTINATION bin/stdlib/core)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/lib/nw/smalls/scripts/nwn1/" DESTINATION bin/stdlib/nwn1)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/tools/ui/scripts/toolset/" DESTINATION bin/stdlib/toolset)
