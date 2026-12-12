add_library(nw-physics STATIC
    PhysicsCamera.cpp
    PhysicsNwnGeometry.cpp
    PhysicsWorldJolt.cpp
)

target_include_directories(nw-physics PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

target_link_libraries(nw-physics PUBLIC
    nw-core
    nw-nav
)

target_link_libraries(nw-physics PRIVATE Jolt)

include(../../../cmake/CompilerWarnings.cmake)
set_project_warnings(nw-physics OWN_SOURCES)

include(../../../cmake/Sanitizers.cmake)
enable_sanitizers(nw-physics)
