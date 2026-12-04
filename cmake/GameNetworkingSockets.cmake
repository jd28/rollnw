# GameNetworkingSockets builds in an isolated ExternalProject so its Protobuf
# and Abseil dependency graph stays completely separate from rollnw's own
# vendored Abseil. By default it links statically against the isolated
# server-deps prefix (static Abseil, Protobuf, and OpenSSL) and hides archive
# symbols so libGameNetworkingSockets exports only GNS's API.
include(ExternalProject)
set(gns_source "${PROJECT_SOURCE_DIR}/external/GameNetworkingSockets-1.6.1")

set(gns_prefix "${PROJECT_BINARY_DIR}/gns")
set(gns_library "${gns_prefix}/lib/${CMAKE_SHARED_LIBRARY_PREFIX}GameNetworkingSockets${CMAKE_SHARED_LIBRARY_SUFFIX}")
set(gns_depends)
set(gns_extra_args)
if(CMAKE_BUILD_TYPE)
    list(APPEND gns_extra_args "-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}")
endif()
if(CMAKE_TOOLCHAIN_FILE)
    list(APPEND gns_extra_args "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
endif()
if(CMAKE_C_COMPILER_LAUNCHER)
    list(APPEND gns_extra_args "-DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER}")
endif()
if(CMAKE_CXX_COMPILER_LAUNCHER)
    list(APPEND gns_extra_args "-DCMAKE_CXX_COMPILER_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER}")
endif()
if(APPLE)
    list(APPEND gns_extra_args
        -DCMAKE_MACOSX_RPATH=ON
        -DCMAKE_INSTALL_NAME_DIR=@rpath)
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND gns_extra_args "-DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
    endif()
    if(CMAKE_OSX_ARCHITECTURES)
        list(APPEND gns_extra_args "-DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}")
    endif()
    if(CMAKE_OSX_SYSROOT)
        list(APPEND gns_extra_args "-DCMAKE_OSX_SYSROOT=${CMAKE_OSX_SYSROOT}")
    endif()
endif()

if(WIN32)
    set(gns_crypto_args -DUSE_CRYPTO=BCrypt -DUSE_CRYPTO25519=Reference)
else()
    set(gns_crypto_args -DUSE_CRYPTO=OpenSSL -DUSE_CRYPTO25519=OpenSSL)
endif()

if(ROLLNW_USE_SYSTEM_SERVER_DEPS)
    set(gns_binary_dir "${PROJECT_BINARY_DIR}/gns-build-1.6.1-system")
    if(NOT WIN32)
        # Track the detected system OpenSSL version so system upgrades trigger reconfigure.
        list(APPEND gns_extra_args "-DROLLNW_OPENSSL_VERSION=${OPENSSL_VERSION}")
    endif()
else()
    set(gns_binary_dir "${PROJECT_BINARY_DIR}/gns-build-1.6.1-static")
    list(APPEND gns_depends rollnw-protobuf-build)
    list(APPEND gns_extra_args
        "-DCMAKE_PREFIX_PATH=${ROLLNW_SERVER_DEPS_PREFIX}"
        "-DProtobuf_DIR=${ROLLNW_SERVER_DEPS_PREFIX}/lib/cmake/protobuf"
        "-Dabsl_DIR=${ROLLNW_SERVER_DEPS_PREFIX}/lib/cmake/absl"
        -DProtobuf_USE_STATIC_LIBS=ON
        "-DROLLNW_PROTOBUF_VERSION=${ROLLNW_PROTOBUF_VERSION}"
    )
    if(NOT WIN32)
        list(APPEND gns_depends rollnw-openssl-build)
        list(APPEND gns_extra_args
            "-DOPENSSL_ROOT_DIR=${ROLLNW_SERVER_DEPS_PREFIX}"
            -DOPENSSL_USE_STATIC_LIBS=ON
            "-DROLLNW_OPENSSL_VERSION=${ROLLNW_OPENSSL_VERSION}"
            "-DOPENSSL_INCLUDE_DIR=${ROLLNW_SERVER_DEPS_PREFIX}/include"
            "-DOPENSSL_CRYPTO_LIBRARY=${ROLLNW_OPENSSL_CRYPTO_LIBRARY}"
            "-DOPENSSL_SSL_LIBRARY=${ROLLNW_OPENSSL_SSL_LIBRARY}"
        )
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Keep static OpenSSL, Protobuf, and Abseil symbols private inside
        # libGameNetworkingSockets.so so they cannot collide with rollnw's own
        # vendored Abseil or OpenSSL symbols.
        list(APPEND gns_extra_args "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,--exclude-libs,ALL")
    elseif(APPLE)
        # Keep static OpenSSL (including arm64 assembly), Protobuf, and Abseil
        # symbols private inside libGameNetworkingSockets.dylib so only GNS's C
        # API is exported across the Mach-O dylib boundary.
        set(gns_exports_file "${PROJECT_BINARY_DIR}/gns-exports.txt")
        file(WRITE "${gns_exports_file}" "_GameNetworkingSockets*\n_Steam*\n")
        list(APPEND gns_extra_args
            "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-exported_symbols_list,${gns_exports_file}")
    endif()
endif()

include(ProcessorCount)
ProcessorCount(gns_build_jobs)
if(NOT gns_build_jobs OR gns_build_jobs LESS 1)
    set(gns_build_jobs 4)
endif()

if(WIN32)
    set(gns_library "${gns_prefix}/bin/GameNetworkingSockets.dll")
endif()
set(gns_byproducts "${gns_library}")
if(WIN32)
    list(APPEND gns_byproducts "${gns_prefix}/lib/GameNetworkingSockets.lib")
endif()
ExternalProject_Add(rollnw-gns-build
    DEPENDS ${gns_depends}
    SOURCE_DIR "${gns_source}"
    BINARY_DIR "${gns_binary_dir}"
    CMAKE_ARGS
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
        "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DCMAKE_INSTALL_PREFIX=${gns_prefix}"
        -DCMAKE_INSTALL_LIBDIR=lib
        -DBUILD_STATIC_LIB=OFF -DBUILD_SHARED_LIB=ON
        -DBUILD_EXAMPLES=OFF -DBUILD_TESTS=OFF -DBUILD_TOOLS=OFF
        -DENABLE_ICE=OFF -DUSE_STEAMWEBRTC=OFF
        ${gns_crypto_args}
        ${gns_extra_args}
    BUILD_BYPRODUCTS ${gns_byproducts}
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --parallel ${gns_build_jobs}
    INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --config $<CONFIG>)
add_library(rollnw-gns SHARED IMPORTED GLOBAL)
set_target_properties(rollnw-gns PROPERTIES
    IMPORTED_LOCATION "${gns_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${gns_source}/include")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_property(TARGET rollnw-gns PROPERTY INTERFACE_COMPILE_DEFINITIONS LINUX)
elseif(APPLE)
    set_property(TARGET rollnw-gns PROPERTY INTERFACE_COMPILE_DEFINITIONS OSX)
endif()
if(ENABLE_SANITIZER_UNDEFINED_BEHAVIOR AND NOT MSVC)
    # libGameNetworkingSockets is built with -fno-rtti -fvisibility=hidden, so
    # ISteamNetworkingSockets / ISteamNetworkingUtils vtables carry no RTTI
    # typeinfo across the DSO boundary. Keep all other UBSan checks active.
    set_property(TARGET rollnw-gns APPEND PROPERTY
        INTERFACE_COMPILE_OPTIONS -fno-sanitize=vptr)
endif()
if(WIN32)
    set_target_properties(rollnw-gns PROPERTIES
        IMPORTED_IMPLIB "${gns_prefix}/lib/GameNetworkingSockets.lib")
endif()
add_dependencies(rollnw-gns rollnw-gns-build)
install(FILES "${gns_source}/LICENSE" DESTINATION share/licenses/rollnw/GameNetworkingSockets)
# Keep the runtime beside the executables, matching SDL and DXC.
install(FILES "${gns_library}" DESTINATION bin)
