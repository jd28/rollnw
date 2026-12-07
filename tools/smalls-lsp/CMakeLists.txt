include(GNUInstallDirs)
find_package(Threads)

add_executable(smalls-lsp
    ast_providers.cpp
    lsp_uri.cpp
    main.cpp
    server.cpp
)

rollnw_use_tool_version(smalls-lsp)
target_include_directories(smalls-lsp PRIVATE ../../lib)

target_link_libraries(smalls-lsp PRIVATE nw-core Threads::Threads)

include(../../cmake/CompilerWarnings.cmake)
set_project_warnings(smalls-lsp OWN_SOURCES)

if(CMAKE_HOST_UNIX)
    target_link_libraries(smalls-lsp PRIVATE dl)
endif()

install(TARGETS smalls-lsp
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
