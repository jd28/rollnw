set(NW_PHYSICS_SOURCES
    PhysicsNwnGeometry.cpp
)

if(ROLLNW_PHYSICS_BACKEND STREQUAL "jolt")
    list(APPEND NW_PHYSICS_SOURCES PhysicsWorldJolt.cpp)
else()
    message(FATAL_ERROR "Unsupported ROLLNW_PHYSICS_BACKEND='${ROLLNW_PHYSICS_BACKEND}'")
endif()

add_library(nw-physics STATIC
    ${NW_PHYSICS_SOURCES}
)

target_include_directories(nw-physics PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

target_link_libraries(nw-physics PUBLIC
    nw-core
    nw-nav
)

if(ROLLNW_PHYSICS_BACKEND STREQUAL "jolt")
    target_link_libraries(nw-physics PRIVATE Jolt)
endif()

include(../../../cmake/CompilerWarnings.cmake)
set_project_warnings(nw-physics OWN_SOURCES)

include(../../../cmake/Sanitizers.cmake)
enable_sanitizers(nw-physics)
