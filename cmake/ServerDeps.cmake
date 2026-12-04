# Self-contained static server dependencies (Abseil, Protobuf, and on Unix
# OpenSSL) built into an isolated prefix so rollnw-server, rollnw-client, and
# libGameNetworkingSockets have no runtime dependency on system libcrypto,
# libprotobuf, or libabsl shared libraries. On Windows, GameNetworkingSockets
# uses OS BCrypt + vendored Reference 25519, eliminating OpenSSL/Perl/nmake.
include_guard(GLOBAL)
include(ExternalProject)
include(ProcessorCount)

if(ROLLNW_USE_SYSTEM_SERVER_DEPS)
    if(NOT WIN32)
        find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    endif()
    return()
endif()

ProcessorCount(server_deps_build_jobs)
if(NOT server_deps_build_jobs OR server_deps_build_jobs LESS 1)
    set(server_deps_build_jobs 4)
endif()

set(ROLLNW_PROTOBUF_VERSION "36.2")
set(ROLLNW_OPENSSL_VERSION "3.5.9")
set(ROLLNW_OPENSSL_SHA256
    "603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a")
set(ROLLNW_OPENSSL_URL
    "https://github.com/openssl/openssl/releases/download/openssl-${ROLLNW_OPENSSL_VERSION}/openssl-${ROLLNW_OPENSSL_VERSION}.tar.gz"
    CACHE STRING "OpenSSL source archive URL")

if(NOT WIN32)
    find_program(ROLLNW_PERL_EXECUTABLE
        NAMES perl
        DOC "Perl interpreter used to configure OpenSSL")
    if(NOT ROLLNW_PERL_EXECUTABLE)
        message(FATAL_ERROR
            "Perl is required to build bundled OpenSSL ${ROLLNW_OPENSSL_VERSION}. "
            "Install Perl or pass -DROLLNW_USE_SYSTEM_SERVER_DEPS=ON.")
    endif()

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
    if(CMAKE_OSX_SYSROOT)
        list(APPEND server_deps_common_cmake_args
            "-DCMAKE_OSX_SYSROOT=${CMAKE_OSX_SYSROOT}")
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
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --parallel ${server_deps_build_jobs}
    INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --config $<CONFIG>
)

# 2. Static Protobuf + protoc from the vendored C++-only tree, built strictly
# against that isolated Abseil.
set(server_deps_protobuf_source "${PROJECT_SOURCE_DIR}/external/protobuf-${ROLLNW_PROTOBUF_VERSION}")
set(server_deps_protobuf_config "${ROLLNW_SERVER_DEPS_PREFIX}/lib/cmake/protobuf/protobuf-config.cmake")
set(server_deps_protobuf_extra_args)
if(NOT MSVC)
    list(APPEND server_deps_protobuf_extra_args "-DCMAKE_CXX_FLAGS=-Wno-deprecated-declarations")
endif()
ExternalProject_Add(rollnw-protobuf-build
    DEPENDS rollnw-absl-build
    SOURCE_DIR "${server_deps_protobuf_source}"
    BINARY_DIR "${PROJECT_BINARY_DIR}/server-deps-build/protobuf-${ROLLNW_PROTOBUF_VERSION}-vendored"
    CMAKE_ARGS
        ${server_deps_common_cmake_args}
        ${server_deps_protobuf_extra_args}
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
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG> --parallel ${server_deps_build_jobs}
    INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --config $<CONFIG>
)

# 3. Static OpenSSL on Unix (libcrypto + libssl for GNS FindOpenSSL).
if(NOT WIN32)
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

    set(ROLLNW_OPENSSL_CRYPTO_LIBRARY "${ROLLNW_SERVER_DEPS_PREFIX}/lib/libcrypto.a")
    set(ROLLNW_OPENSSL_SSL_LIBRARY "${ROLLNW_SERVER_DEPS_PREFIX}/lib/libssl.a")
    set(openssl_unix_flags -fPIC -fvisibility=hidden)
    set(openssl_target)
    set(openssl_env "CC=${CMAKE_C_COMPILER}")
    if(APPLE)
        if(CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
            set(openssl_target "darwin64-arm64-cc")
        elseif(CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64")
            set(openssl_target "darwin64-x86_64-cc")
        endif()
        if(CMAKE_OSX_DEPLOYMENT_TARGET)
            list(APPEND openssl_unix_flags "-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}")
        endif()
        set(openssl_osx_sysroot "${CMAKE_OSX_SYSROOT}")
        if(NOT openssl_osx_sysroot OR NOT IS_DIRECTORY "${openssl_osx_sysroot}")
            execute_process(
                COMMAND xcrun --sdk macosx --show-sdk-path
                OUTPUT_VARIABLE openssl_osx_sysroot
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)
        endif()
        if(openssl_osx_sysroot AND IS_DIRECTORY "${openssl_osx_sysroot}")
            list(APPEND openssl_env "SDKROOT=${openssl_osx_sysroot}")
            list(APPEND openssl_unix_flags "-isysroot${openssl_osx_sysroot}")
        endif()
    endif()
    set(openssl_configure_cmd
        ${CMAKE_COMMAND} -E env ${openssl_env}
        "${ROLLNW_PERL_EXECUTABLE}" "<SOURCE_DIR>/Configure"
        ${openssl_target}
        ${server_deps_openssl_common_flags}
        ${openssl_unix_flags})
    set(openssl_build_cmd
        ${CMAKE_COMMAND} -E env ${openssl_env}
        "${ROLLNW_OPENSSL_BUILD_TOOL}" -j${server_deps_build_jobs} build_libs)
    set(openssl_install_cmd
        ${CMAKE_COMMAND} -E env ${openssl_env}
        "${ROLLNW_OPENSSL_BUILD_TOOL}" install_dev)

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

    install(FILES "${server_deps_openssl_source}/LICENSE.txt"
        DESTINATION share/licenses/rollnw/openssl)
endif()

install(FILES "${server_deps_absl_source}/LICENSE"
    DESTINATION share/licenses/rollnw/abseil-cpp)
install(FILES "${server_deps_protobuf_source}/LICENSE"
    DESTINATION share/licenses/rollnw/protobuf)
