# GNS/protobuf must use their matching system Abseil headers and libraries.
# A separate build prevents rollnw's vendored Abseil from leaking into them.
include(ExternalProject)
set(gns_source "${PROJECT_SOURCE_DIR}/external/GameNetworkingSockets-1.6.1")

set(gns_prefix "${PROJECT_BINARY_DIR}/gns")
set(gns_library "${gns_prefix}/lib/${CMAKE_SHARED_LIBRARY_PREFIX}GameNetworkingSockets${CMAKE_SHARED_LIBRARY_SUFFIX}")
set(gns_extra_args)
if(CMAKE_TOOLCHAIN_FILE)
    list(APPEND gns_extra_args "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
endif()
if(WIN32)
    set(gns_library "${gns_prefix}/bin/GameNetworkingSockets.dll")
endif()
set(gns_byproducts "${gns_library}")
if(WIN32)
    list(APPEND gns_byproducts "${gns_prefix}/lib/GameNetworkingSockets.lib")
endif()
ExternalProject_Add(rollnw-gns-build
    SOURCE_DIR "${gns_source}"
    BINARY_DIR "${PROJECT_BINARY_DIR}/gns-build-1.6.1"
    CMAKE_ARGS
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
        "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
        "-DCMAKE_INSTALL_PREFIX=${gns_prefix}"
        -DCMAKE_INSTALL_LIBDIR=lib
        -DBUILD_STATIC_LIB=OFF -DBUILD_SHARED_LIB=ON
        -DBUILD_EXAMPLES=OFF -DBUILD_TESTS=OFF -DBUILD_TOOLS=OFF
        -DENABLE_ICE=OFF -DUSE_STEAMWEBRTC=OFF
        -DUSE_CRYPTO=OpenSSL -DUSE_CRYPTO25519=OpenSSL
        ${gns_extra_args}
    BUILD_BYPRODUCTS ${gns_byproducts}
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --parallel 4
    INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --config $<CONFIG>)
add_library(rollnw-gns SHARED IMPORTED GLOBAL)
set_target_properties(rollnw-gns PROPERTIES
    IMPORTED_LOCATION "${gns_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${gns_source}/include")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_property(TARGET rollnw-gns PROPERTY INTERFACE_COMPILE_DEFINITIONS LINUX)
endif()
if(WIN32)
    set_target_properties(rollnw-gns PROPERTIES
        IMPORTED_IMPLIB "${gns_prefix}/lib/GameNetworkingSockets.lib")
endif()
add_dependencies(rollnw-gns rollnw-gns-build)
install(FILES "${gns_source}/LICENSE" DESTINATION share/licenses/rollnw/GameNetworkingSockets)
# Keep the runtime beside the executables, matching SDL and DXC.
install(FILES "${gns_library}" DESTINATION bin)
