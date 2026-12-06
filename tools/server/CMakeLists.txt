include(GNUInstallDirs)
add_library(rollnw-ed25519 STATIC ed25519_shim.c)
target_include_directories(rollnw-ed25519 PRIVATE
    "${PROJECT_SOURCE_DIR}/external/GameNetworkingSockets-1.6.1/src/external/ed25519-donna")
if(MSVC)
    target_compile_options(rollnw-ed25519 PRIVATE /w)
else()
    target_compile_options(rollnw-ed25519 PRIVATE -w)
endif()
enable_sanitizers(rollnw-ed25519)

add_executable(rollnw-server main.cpp identity.cpp)
rollnw_use_tool_version(rollnw-server)
target_link_libraries(rollnw-server PRIVATE nw-server-gns nw-compat-nwn1 rollnw-ed25519)
set_project_warnings(rollnw-server OWN_SOURCES)
enable_sanitizers(rollnw-server)

# Match the other tools: ship runtime packages beside the executable in both
# build and install trees, without depending on the launch working directory.
file(GLOB_RECURSE ROLLNW_SERVER_STDLIB_FILES CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/lib/nw/smalls/scripts/core/*"
    "${PROJECT_SOURCE_DIR}/lib/nw/smalls/scripts/nwn1/*")
set(ROLLNW_SERVER_STDLIB_STAMP "${CMAKE_CURRENT_BINARY_DIR}/server_stdlib_$<CONFIG>.stamp")
add_custom_command(
    OUTPUT "${ROLLNW_SERVER_STDLIB_STAMP}"
    COMMAND ${CMAKE_COMMAND} -E remove_directory $<TARGET_FILE_DIR:rollnw-server>/stdlib
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_SOURCE_DIR}/lib/nw/smalls/scripts/core" $<TARGET_FILE_DIR:rollnw-server>/stdlib/core
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_SOURCE_DIR}/lib/nw/smalls/scripts/nwn1" $<TARGET_FILE_DIR:rollnw-server>/stdlib/nwn1
    COMMAND ${CMAKE_COMMAND} -E touch "${ROLLNW_SERVER_STDLIB_STAMP}"
    DEPENDS ${ROLLNW_SERVER_STDLIB_FILES}
    VERBATIM)
add_custom_target(rollnw-server-copy-stdlib DEPENDS "${ROLLNW_SERVER_STDLIB_STAMP}")
add_dependencies(rollnw-server rollnw-server-copy-stdlib)
if(APPLE)
    set_target_properties(rollnw-server PROPERTIES
        INSTALL_RPATH "@loader_path"
        BUILD_RPATH "@loader_path"
    )
elseif(UNIX)
    set_target_properties(rollnw-server PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()
if(WIN32 OR APPLE)
    add_custom_command(TARGET rollnw-server POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:rollnw-gns> $<TARGET_FILE_DIR:rollnw-server>)
endif()
install(TARGETS rollnw-server RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY ${PROJECT_SOURCE_DIR}/lib/nw/smalls/scripts/
    DESTINATION ${CMAKE_INSTALL_BINDIR}/stdlib
    FILES_MATCHING PATTERN "*.smalls" PATTERN "*.json")
