add_library(nw-server STATIC world.cpp protocol.cpp protocol_json.cpp dependency_protocol.cpp browser_protocol.cpp browser_catalog.cpp view_protocol.cpp
    view_protocol_area.cpp
    view_membership_snapshot.cpp
    view_protocol_details.cpp
    view_protocol_control.cpp
    view_protocol_records.cpp
    view_protocol_propsets.cpp
    view_protocol_operations.cpp
    view_protocol_record_operations.cpp
    propset_record_effects.cpp
)
target_include_directories(nw-server PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_link_libraries(nw-server PUBLIC nw)

include(../../../cmake/CompilerWarnings.cmake)
set_project_warnings(nw-server OWN_SOURCES)
include(../../../cmake/Sanitizers.cmake)
enable_sanitizers(nw-server)
