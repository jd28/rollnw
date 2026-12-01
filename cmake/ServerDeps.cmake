# Self-contained static server dependencies (Abseil, Protobuf, OpenSSL) built
# into an isolated prefix so rollnw-server, rollnw-client, and
# libGameNetworkingSockets have no runtime dependency on system libcrypto,
# libprotobuf, or libabsl shared libraries.
include_guard(GLOBAL)
include(ExternalProject)

if(ROLLNW_USE_SYSTEM_SERVER_DEPS)
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    return()
endif()

set(ROLLNW_OPENSSL_VERSION "3.5.9")
set(ROLLNW_OPENSSL_SHA256
    "603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a")
set(ROLLNW_OPENSSL_URL
    "https://github.com/openssl/openssl/releases/download/openssl-${ROLLNW_OPENSSL_VERSION}/openssl-${ROLLNW_OPENSSL_VERSION}.tar.gz"
    CACHE STRING "OpenSSL source archive URL")

set(ROLLNW_PROTOBUF_VERSION "36.2")
set(ROLLNW_PROTOBUF_SHA256
    "3d9642a662d10e68ebae5e53f14dcce5105684212d5078f8e0d47d1ab3ae6b64")
set(ROLLNW_PROTOBUF_URL
    "https://github.com/protocolbuffers/protobuf/releases/download/v${ROLLNW_PROTOBUF_VERSION}/protobuf-${ROLLNW_PROTOBUF_VERSION}.tar.gz"
    CACHE STRING "Protobuf source archive URL")

if(WIN32)
    find_program(ROLLNW_PERL_EXECUTABLE
        NAMES perl
        HINTS "C:/Strawberry/perl/bin"
        DOC "Perl interpreter used to configure OpenSSL")
else()
    find_program(ROLLNW_PERL_EXECUTABLE
        NAMES perl
        DOC "Perl interpreter used to configure OpenSSL")
endif()
if(NOT ROLLNW_PERL_EXECUTABLE)
    message(FATAL_ERROR
        "Perl is required to build bundled OpenSSL ${ROLLNW_OPENSSL_VERSION}. "
        "Install Perl (Strawberry Perl on Windows) or pass -DROLLNW_USE_SYSTEM_SERVER_DEPS=ON.")
endif()

if(WIN32)
    find_program(ROLLNW_OPENSSL_BUILD_TOOL
        NAMES nmake
        DOC "nmake executable used to build OpenSSL on Windows")
    if(NOT ROLLNW_OPENSSL_BUILD_TOOL)
        message(FATAL_ERROR
            "nmake is required to build bundled OpenSSL ${ROLLNW_OPENSSL_VERSION} on Windows. "
            "Configure from a Visual Studio Developer shell or pass -DROLLNW_USE_SYSTEM_SERVER_DEPS=ON.")
    endif()
else()
    find_program(ROLLNW_OPENSSL_BUILD_TOOL
        NAMES gmake make
        DOC "make executable used to build OpenSSL")
    if(NOT ROLLNW_OPENSSL_BUILD_TOOL)
        message(FATAL_ERROR
            "make is required to build bundled OpenSSL ${ROLLNW_OPENSSL_VERSION}. "
            "Install make or pass -DROLLNW_USE_SYSTEM_SERVER_DEPS=ON.")
    endif()
endif()

find_package(Threads REQUIRED)

set(ROLLNW_SERVER_DEPS_PREFIX "${PROJECT_BINARY_DIR}/server-deps")
set(ROLLNW_SERVER_DEPS_SRC "${PROJECT_BINARY_DIR}/server-deps-src")
file(MAKE_DIRECTORY "${ROLLNW_SERVER_DEPS_PREFIX}/include")
file(MAKE_DIRECTORY "${ROLLNW_SERVER_DEPS_PREFIX}/lib")

set(server_deps_common_cmake_args
    "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
    "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    "-DCMAKE_INSTALL_PREFIX=${ROLLNW_SERVER_DEPS_PREFIX}"
    -DCMAKE_INSTALL_LIBDIR=lib
    -DBUILD_SHARED_LIBS=OFF
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    -DCMAKE_CXX_STANDARD=17
    -DCMAKE_CXX_STANDARD_REQUIRED=ON
    -DCMAKE_CXX_EXTENSIONS=OFF
)
if(CMAKE_BUILD_TYPE)
    list(APPEND server_deps_common_cmake_args "-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}")
endif()
if(CMAKE_TOOLCHAIN_FILE)
    list(APPEND server_deps_common_cmake_args "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
endif()
if(CMAKE_C_COMPILER_LAUNCHER)
    list(APPEND server_deps_common_cmake_args "-DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER}")
endif()
if(CMAKE_CXX_COMPILER_LAUNCHER)
    list(APPEND server_deps_common_cmake_args "-DCMAKE_CXX_COMPILER_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER}")
endif()
if(APPLE)
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND server_deps_common_cmake_args
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
    endif()
    if(CMAKE_OSX_ARCHITECTURES)
        list(APPEND server_deps_common_cmake_args
            "-DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}")
    endif()
endif()
if(UNIX)
    list(APPEND server_deps_common_cmake_args
        -DCMAKE_C_VISIBILITY_PRESET=hidden
        -DCMAKE_CXX_VISIBILITY_PRESET=hidden
        -DCMAKE_VISIBILITY_INLINES_HIDDEN=ON)
endif()

# 1. Static Abseil from the already-vendored tree, installed strictly into the
# isolated server-deps prefix so Protobuf + GNS use one matched static ABI.
set(server_deps_absl_source "${PROJECT_SOURCE_DIR}/external/abseil-cpp-20260107.0")
set(server_deps_absl_config "${ROLLNW_SERVER_DEPS_PREFIX}/lib/cmake/absl/abslConfig.cmake")
ExternalProject_Add(rollnw-absl-build
    SOURCE_DIR "${server_deps_absl_source}"
    BINARY_DIR "${PROJECT_BINARY_DIR}/server-deps-build/absl"
    CMAKE_ARGS
        ${server_deps_common_cmake_args}
        -DABSL_ENABLE_INSTALL=ON
        -DABSL_PROPAGATE_CXX_STD=ON
        -DABSL_BUILD_TESTING=OFF
        -DABSL_MSVC_STATIC_RUNTIME=OFF
    BUILD_BYPRODUCTS "${server_deps_absl_config}"
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --parallel 2
    INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --config $<CONFIG>
)

# 2. Static Protobuf + protoc built strictly against that isolated Abseil.
set(server_deps_protobuf_source "${ROLLNW_SERVER_DEPS_SRC}/protobuf-${ROLLNW_PROTOBUF_VERSION}")
set(server_deps_protobuf_archive "${PROJECT_BINARY_DIR}/rollnw-protobuf-build-prefix/src/protobuf-${ROLLNW_PROTOBUF_VERSION}.tar.gz")
set(server_deps_protobuf_config "${ROLLNW_SERVER_DEPS_PREFIX}/lib/cmake/protobuf/protobuf-config.cmake")
ExternalProject_Add(rollnw-protobuf-build
    DEPENDS rollnw-absl-build
    DOWNLOAD_COMMAND ${CMAKE_COMMAND}
        "-DURL=${ROLLNW_PROTOBUF_URL}"
        "-DSHA256=${ROLLNW_PROTOBUF_SHA256}"
        "-DARCHIVE=${server_deps_protobuf_archive}"
        "-DSOURCE_DIR=${server_deps_protobuf_source}"
        -P "${PROJECT_SOURCE_DIR}/cmake/DownloadArchive.cmake"
    UPDATE_COMMAND ""
    SOURCE_DIR "${server_deps_protobuf_source}"
    BINARY_DIR "${PROJECT_BINARY_DIR}/server-deps-build/protobuf-${ROLLNW_PROTOBUF_VERSION}"
    CMAKE_ARGS
        ${server_deps_common_cmake_args}
        "-DCMAKE_PREFIX_PATH=${ROLLNW_SERVER_DEPS_PREFIX}"
        "-Dabsl_DIR=${ROLLNW_SERVER_DEPS_PREFIX}/lib/cmake/absl"
        -Dprotobuf_BUILD_TESTS=OFF
        -Dprotobuf_BUILD_CONFORMANCE=OFF
        -Dprotobuf_BUILD_EXAMPLES=OFF
        -Dprotobuf_BUILD_PROTOC_BINARIES=ON
        -Dprotobuf_WITH_ZLIB=OFF
        -Dprotobuf_LOCAL_DEPENDENCIES_ONLY=ON
        -Dprotobuf_MSVC_STATIC_RUNTIME=OFF
    BUILD_BYPRODUCTS "${server_deps_protobuf_config}"
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --parallel 2
    INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --config $<CONFIG>
)

# 3. Static OpenSSL (libcrypto + libssl for GNS FindOpenSSL compatibility).
set(server_deps_openssl_source "${ROLLNW_SERVER_DEPS_SRC}/openssl-${ROLLNW_OPENSSL_VERSION}")
set(server_deps_openssl_common_flags
    no-shared
    no-apps
    no-docs
    no-tests
    no-dso
    no-legacy
    no-engine
    no-ssl3
    no-dtls
    no-comp
    no-srp
    no-psk
    no-ts
    no-ocsp
    no-cms
    "--prefix=${ROLLNW_SERVER_DEPS_PREFIX}"
    "--openssldir=${ROLLNW_SERVER_DEPS_PREFIX}/ssl"
    --libdir=lib
)

if(WIN32)
    set(ROLLNW_OPENSSL_CRYPTO_LIBRARY "${ROLLNW_SERVER_DEPS_PREFIX}/lib/libcrypto.lib")
    set(ROLLNW_OPENSSL_SSL_LIBRARY "${ROLLNW_SERVER_DEPS_PREFIX}/lib/libssl.lib")
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
        set(openssl_win_target "VC-WIN64-ARM")
    else()
        set(openssl_win_target "VC-WIN64A")
    endif()
    set(openssl_configure_cmd
        "${ROLLNW_PERL_EXECUTABLE}" "<SOURCE_DIR>/Configure"
        ${openssl_win_target}
        no-asm
        ${server_deps_openssl_common_flags})
    set(openssl_build_cmd "${ROLLNW_OPENSSL_BUILD_TOOL}" build_libs)
    set(openssl_install_cmd "${ROLLNW_OPENSSL_BUILD_TOOL}" install_dev)
else()
    set(ROLLNW_OPENSSL_CRYPTO_LIBRARY "${ROLLNW_SERVER_DEPS_PREFIX}/lib/libcrypto.a")
    set(ROLLNW_OPENSSL_SSL_LIBRARY "${ROLLNW_SERVER_DEPS_PREFIX}/lib/libssl.a")
    set(openssl_unix_flags -fPIC -fvisibility=hidden)
    set(openssl_target)
    if(APPLE)
        if(CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
            set(openssl_target "darwin64-arm64-cc")
        elseif(CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64")
            set(openssl_target "darwin64-x86_64-cc")
        endif()
        if(CMAKE_OSX_DEPLOYMENT_TARGET)
            list(APPEND openssl_unix_flags "-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}")
        endif()
    endif()
    set(openssl_configure_cmd
        ${CMAKE_COMMAND} -E env "CC=${CMAKE_C_COMPILER}"
        "${ROLLNW_PERL_EXECUTABLE}" "<SOURCE_DIR>/Configure"
        ${openssl_target}
        ${server_deps_openssl_common_flags}
        ${openssl_unix_flags})
    set(openssl_build_cmd "${ROLLNW_OPENSSL_BUILD_TOOL}" -j2 build_libs)
    set(openssl_install_cmd "${ROLLNW_OPENSSL_BUILD_TOOL}" install_dev)
endif()

set(server_deps_openssl_archive "${PROJECT_BINARY_DIR}/rollnw-openssl-build-prefix/src/openssl-${ROLLNW_OPENSSL_VERSION}.tar.gz")
ExternalProject_Add(rollnw-openssl-build
    DOWNLOAD_COMMAND ${CMAKE_COMMAND}
        "-DURL=${ROLLNW_OPENSSL_URL}"
        "-DSHA256=${ROLLNW_OPENSSL_SHA256}"
        "-DARCHIVE=${server_deps_openssl_archive}"
        "-DSOURCE_DIR=${server_deps_openssl_source}"
        -P "${PROJECT_SOURCE_DIR}/cmake/DownloadArchive.cmake"
    UPDATE_COMMAND ""
    SOURCE_DIR "${server_deps_openssl_source}"
    BINARY_DIR "${PROJECT_BINARY_DIR}/server-deps-build/openssl-${ROLLNW_OPENSSL_VERSION}"
    CONFIGURE_COMMAND ${openssl_configure_cmd}
    BUILD_COMMAND ${openssl_build_cmd}
    INSTALL_COMMAND ${openssl_install_cmd}
    BUILD_BYPRODUCTS
        "${ROLLNW_OPENSSL_CRYPTO_LIBRARY}"
        "${ROLLNW_OPENSSL_SSL_LIBRARY}"
)

add_library(OpenSSL::Crypto STATIC IMPORTED GLOBAL)
set_target_properties(OpenSSL::Crypto PROPERTIES
    IMPORTED_LOCATION "${ROLLNW_OPENSSL_CRYPTO_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${ROLLNW_SERVER_DEPS_PREFIX}/include"
)
if(WIN32)
    set_property(TARGET OpenSSL::Crypto PROPERTY
        INTERFACE_LINK_LIBRARIES ws2_32 crypt32 advapi32 user32)
else()
    set_property(TARGET OpenSSL::Crypto PROPERTY
        INTERFACE_LINK_LIBRARIES Threads::Threads ${CMAKE_DL_LIBS})
endif()
add_dependencies(OpenSSL::Crypto rollnw-openssl-build)

install(FILES "${server_deps_absl_source}/LICENSE"
    DESTINATION share/licenses/rollnw/abseil-cpp)
install(FILES "${server_deps_protobuf_source}/LICENSE"
    DESTINATION share/licenses/rollnw/protobuf)
install(FILES "${server_deps_openssl_source}/LICENSE.txt"
    DESTINATION share/licenses/rollnw/openssl)
