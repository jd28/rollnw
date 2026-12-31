find_package(Threads)

add_library(nw-core STATIC
    functions.cpp
    log.cpp

    formats/Dialog.cpp
    formats/Faction.cpp
    formats/Image.cpp
    formats/Ini.cpp
    formats/Journal.cpp
    formats/Palette.cpp
    formats/Plt.cpp
    formats/StaticTwoDA.cpp
    formats/Tileset.cpp
    formats/Txi.cpp
    formats/TwoDA.cpp

    i18n/conversion.cpp
    i18n/Language.cpp
    i18n/LocString.cpp
    i18n/Tlk.cpp

    kernel/Kernel.cpp
    kernel/Config.cpp
    kernel/FactionSystem.cpp
    kernel/ModelCache.cpp
    kernel/EventSystem.cpp
    kernel/Memory.cpp
    kernel/ProfileNativeSupport.cpp
    kernel/Rules.cpp
    kernel/Strings.cpp
    kernel/TilesetRegistry.cpp
    kernel/TwoDACache.cpp

    model/Mdl.cpp
    model/MdlTextParser.cpp
    model/MdlBinaryParser.cpp
    model/mdl_particle_import.cpp

    render/area_tile_grid.cpp
    render/particle_compile.cpp
    render/particle_json.cpp
    render/particle_render.cpp
    render/particle_system.cpp

    # Objects
    objects/equipment_changes.cpp
    objects/Area.cpp
    objects/Weather.cpp
    objects/AreaDoorHooks.cpp
    objects/AreaDuplication.cpp
    objects/AreaMembership.cpp
    objects/AreaRegions.cpp
    gameplay/ground_target.cpp
    objects/AreaSpatialIndex.cpp
    objects/AreaTileValidation.cpp
    objects/AreaTransforms.cpp
    objects/Creature.cpp
    objects/CreatureClasses.cpp
    objects/Door.cpp
    objects/Encounter.cpp
    objects/Item.cpp
    objects/Module.cpp
    objects/ObjectBase.cpp
    objects/ObjectComponentSystem.cpp
    objects/ObjectHandle.cpp
    objects/ObjectInspection.cpp
    objects/ObjectList.cpp
    objects/ObjectManager.cpp
    objects/ObjectAbilityEdits.cpp
    objects/ObjectGeometryEdits.cpp
    objects/InventoryPlacements.cpp
    objects/AreaTileFields.cpp
    objects/ObjectSpatialEdits.cpp
    objects/ObjectItemVisualEdits.cpp
    objects/ObjectAreaModuleEdits.cpp
    objects/ObjectItemPropertyEdits.cpp
    objects/ObjectText.cpp
    objects/ScalarVariables.cpp
    objects/Placeable.cpp
    objects/Player.cpp
    objects/Sound.cpp
    objects/Store.cpp
    objects/Trigger.cpp
    objects/Waypoint.cpp
    # Components
    objects/Equips.cpp
    objects/Inventory.cpp
    objects/LocalData.cpp
    objects/Location.cpp

    resources/assets.cpp
    resources/Container.cpp
    resources/Erf.cpp
    resources/ResourceManifest.cpp
    resources/ResourceManager.cpp
    resources/StaticDirectory.cpp
    resources/StaticErf.cpp
    resources/StaticKey.cpp
    resources/StaticZip.cpp

    rules/attributes.cpp
    rules/Class.cpp
    rules/combat.cpp
    rules/combat_scheduler.cpp
    rules/creature_body_parts.cpp
    rules/Dice.cpp
    rules/effects.cpp
    rules/feats.cpp
    rules/items.cpp
    rules/RuntimeObject.cpp
    rules/Spell.cpp
    rules/system.cpp

    script/Ast.cpp
    script/Context.cpp
    script/Nss.cpp
    script/NssLexer.cpp
    script/NssParser.cpp

    serialization/gff_common.cpp
    serialization/gff_conversion.cpp
    serialization/component_propset_json.cpp
    serialization/Gff.cpp
    serialization/GffBuilder.cpp
    serialization/Serialization.cpp

    smalls/Array.cpp
    smalls/UnmanagedArray.cpp
    smalls/Ast.cpp
    smalls/AstCompiler.cpp
    smalls/AstResolver.cpp
    smalls/Bytecode.cpp
    smalls/BytecodeVerifier.cpp
    smalls/Context.cpp
    smalls/ObjectValueComponent.cpp
    smalls/data_spec.cpp
    smalls/data_sources.cpp
    smalls/data_transform.cpp
    smalls/Diagnostic.cpp
    smalls/GarbageCollector.cpp
    smalls/Lexer.cpp
    smalls/NameResolver.cpp
    smalls/native/core_array.cpp
    smalls/native/core_area.cpp
    smalls/native/core_replication.cpp
    smalls/native/core_creature.cpp
    smalls/native/core_door.cpp
    smalls/native/core_combat.cpp
    smalls/native/core_effects.cpp
    smalls/native/core_item.cpp
    smalls/native/core_journal.cpp
    smalls/native/core_map.cpp
    smalls/native/core_math.cpp
    smalls/native/core_module.cpp
    smalls/native/core_object.cpp
    smalls/native/core_placeable.cpp
    smalls/native/core_prelude.cpp
    smalls/native/core_string.cpp
    smalls/native/core_test.cpp
    smalls/native/core_time.cpp
    smalls/native/core_types.cpp
    smalls/native/core_text_values.cpp
    smalls/native/core_terrain.cpp
    smalls/native/core_visual.cpp
    smalls/Parser.cpp
    smalls/PropsetPool.cpp
    smalls/propset_edits.cpp
    smalls/propset_json.cpp
    smalls/propset_snapshot.cpp
    smalls/propset_records.cpp
    smalls/record_snapshot.cpp
    smalls/profile_displays.cpp
    smalls/profile_archives.cpp
    smalls/profile_preparation.cpp
    smalls/script_sources.cpp
    smalls/runtime.cpp
    smalls/runtime_config.cpp
    smalls/runtime_types.cpp
    smalls/runtime_values.cpp
    smalls/ScriptHeap.cpp
    smalls/Smalls.cpp
    smalls/TypeResolver.cpp
    smalls/types.cpp
    smalls/Validator.cpp
    smalls/VirtualMachine.cpp

    util/Allocator.cpp
    util/base64.cpp
    util/BatchWorkerPool.cpp
    util/ByteArray.cpp
    util/compression.cpp
    util/content_receipt.cpp
    util/error_context.cpp
    util/game_install.cpp
    util/HandlePool.cpp
    util/memory.cpp
    util/platform.cpp
    util/string.cpp
    util/Tokenizer.cpp

)

target_compile_definitions(nw-core PUBLIC -DGLM_ENABLE_EXPERIMENTAL)

if(WIN32)
    target_link_libraries(nw-core PRIVATE advapi32 shell32 ole32)
endif()

target_link_libraries(nw-core PUBLIC
    fmt::fmt
    absl::base
    absl::flat_hash_map
    absl::hash
    absl::hash_function_defaults
    absl::raw_hash_set
    absl::span
    absl::utility
    absl::strings
    nowide::nowide
    offsetallocator
    Threads::Threads

    coverage_config
)

target_link_libraries(nw-core PRIVATE
    zip
    zlibstatic
    libzstd_static
    sqlite3
    stb_image
    fzy
    inih
)

if(ROLLNW_ENABLE_TRACY)
target_link_libraries(nw-core PUBLIC Tracy::TracyClient)
target_compile_definitions(nw-core PUBLIC ROLLNW_ENABLE_TRACY)
endif()

if(NOT LINUX)
target_link_libraries(nw-core PRIVATE
    iconv
)
endif()

if(ROLLNW_BUILD_WITH_MIMALLOC AND NOT APPLE)
target_link_libraries(nw-core PRIVATE
    mimalloc-static
)
endif()

# Optional legacy NWN1 format/asset compatibility adapter library.
# Core targets (nw-core, nw-nav, nw-gameplay, nw-server, nw-render) never link
# this target; NWN-capable tools and tests link it explicitly (or via `nw`).
add_library(nw-compat-nwn1 STATIC
    compat/nwn1/area_gff_ownership.cpp
    compat/nwn1/body_part_catalog.cpp
    compat/nwn1/creature_ability_loadout.cpp
    compat/nwn1/spellbook_migration.cpp
    compat/nwn1/equipment_gff.cpp
    compat/nwn1/gff_propset_component_json.cpp
    compat/nwn1/geometry_component_gff.cpp
    compat/nwn1/inventory_component_gff.cpp
    compat/nwn1/legacy_gff_compat.cpp
    compat/nwn1/legacy_spellbook_gff.cpp
    compat/nwn1/object_name_preview.cpp
    compat/nwn1/object_compat_fields.cpp
    compat/nwn1/player_history_gff.cpp
    compat/nwn1/profile_support.cpp
    compat/nwn1/propset_gff_policy.cpp
    compat/nwn1/propset_gff_importer.cpp
    compat/nwn1/propset_gff_exporter.cpp
    compat/nwn1/store_inventory_gff.cpp
)
target_link_libraries(nw-compat-nwn1 PUBLIC nw-core)

add_library(nw INTERFACE)
target_link_libraries(nw INTERFACE nw-core nw-compat-nwn1)

include(../../cmake/ProjectSettings.cmake)

include(../../cmake/CompilerWarnings.cmake)
set_project_warnings(nw-core OWN_SOURCES)
set_project_warnings(nw-compat-nwn1 OWN_SOURCES)

if(NOT MSVC)
  # -Wuseless-cast resolves typedefs on the compiling platform, so what it calls
  # redundant here can be a real widening on Windows, where size_t is unsigned
  # long long rather than unsigned long. Enabling it would mean deciding it per
  # platform. See issues/nw-library-warnings-unchecked.md.
  #
  # The flag is GCC-only, so clang rejects -Wno-useless-cast as unknown.
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(nw-core PRIVATE -Wno-useless-cast)
    target_compile_options(nw-compat-nwn1 PRIVATE -Wno-useless-cast)
  endif()

  # The VM dispatches through a computed goto, which ISO C++ does not have. It
  # is a deliberate optimization behind a __GNUC__/__clang__ guard, with a
  # switch-based fallback for MSVC, so -Wpedantic reports the design rather than
  # a defect.
  set_source_files_properties(smalls/VirtualMachine.cpp
    PROPERTIES COMPILE_OPTIONS -Wno-pedantic)
endif()

include(../../cmake/Sanitizers.cmake)
enable_sanitizers(nw-core)
enable_sanitizers(nw-compat-nwn1)

add_subdirectory(nav)
add_subdirectory(physics)
add_subdirectory(gameplay)
add_subdirectory(server)
