cmake_minimum_required(VERSION 3.21)
# Legacy CMake project metadata, not an API/ABI compatibility promise. The
# library lives at HEAD; distribution snapshots use YYYY.MM.DD[.N] tags.
project(rollnw VERSION 0.45.0 LANGUAGES CXX C)
if(APPLE)
    enable_language(OBJCXX)
endif()
set (CMAKE_CXX_STANDARD 20)
include(cmake/Cache.cmake)
include(cmake/Sanitizers.cmake)
include(GNUInstallDirs)

# Apply sanitizer flags globally so vendored template libraries and their
# compiled support code observe the same sanitizer ABI.
enable_global_sanitizers()

option(ROLLNW_BUILD_BENCHMARKS "Build benchmarks" OFF)
option(ROLLNW_BUILD_DOCS "Build documentation" OFF)
option(ROLLNW_BUILD_TESTS "Build tests" OFF)
option(ROLLNW_BUILD_FUZZERS "Build libFuzzer targets" OFF)
option(ROLLNW_BUILD_WITH_MIMALLOC "Build with mimalloc" OFF)
option(ROLLNW_BUILD_TOOLS "Build CLI tools" OFF)
option(ROLLNW_BUILD_RENDERER "Build SDL3 + Vulkan renderer tools" OFF)
option(ROLLNW_BUILD_SERVER "Build headless GameNetworkingSockets server" OFF)
option(ROLLNW_ENABLE_TRACY "Enable Tracy profiling" OFF)
option(ROLLNW_TRACY_ON_DEMAND "Enable Tracy on-demand profiling" ON)
set(ROLLNW_PHYSICS_BACKEND "jolt" CACHE STRING "Physics backend for nw-physics (jolt)")
set_property(CACHE ROLLNW_PHYSICS_BACKEND PROPERTY STRINGS "jolt")

option(ROLLNW_USE_SYSTEM_SDL "Prefer an installed shared SDL3 package for renderer builds" OFF)
option(ROLLNW_USE_SYSTEM_SERVER_DEPS "Use system OpenSSL and Protobuf instead of building static server dependencies" OFF)

if(ROLLNW_BUILD_TOOLS OR ROLLNW_BUILD_RENDERER OR ROLLNW_BUILD_SERVER OR ROLLNW_BUILD_TESTS)
include(cmake/ToolVersions.cmake)
endif()

# Generate compile_commands.json to make it easier to work with clang based tools
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# AppleClang changes visibility to hidden
if(CMAKE_CXX_COMPILER_ID MATCHES ".*Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  add_compile_options(-fvisibility=hidden)
endif()

function(rollnw_silence_target_warnings)
  foreach(target IN LISTS ARGN)
    if(TARGET ${target})
      target_compile_options(${target} PRIVATE
        $<$<COMPILE_LANGUAGE:C>:$<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-w>>
        $<$<COMPILE_LANGUAGE:CXX>:$<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-w>>
        $<$<COMPILE_LANGUAGE:C>:$<$<C_COMPILER_ID:MSVC>:/w>>
        $<$<COMPILE_LANGUAGE:CXX>:$<$<CXX_COMPILER_ID:MSVC>:/w>>
      )
    endif()
  endforeach()
endfunction()

if(MSVC)
    add_definitions(
        -D_CRT_SECURE_NO_WARNINGS
        -DUNICODE
        -D_UNICODE
        -D_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS # abseil
        -D_SILENCE_ALL_MS_EXT_DEPRECATION_WARNINGS # fmt
        -DSTBI_WINDOWS_UTF8 # stbi_image
    )
    if(NOT CMAKE_GENERATOR MATCHES "Ninja")
        add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/MP>)
    endif()
endif()

# Code Coverage Configuration
add_library(coverage_config INTERFACE)

option(CODE_COVERAGE "Enable coverage reporting" OFF)
if(CODE_COVERAGE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # Add required flags (GCC & LLVM/Clang)
    target_compile_options(coverage_config INTERFACE
      -O1        # permit required inlining without the prohibitive -O0 test cost
      -g         # generate debug info
      --coverage # sets all required flags
    )
    target_link_libraries(coverage_config INTERFACE --coverage)
endif(CODE_COVERAGE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")

if(WIN32)
    add_definitions(-DROLLNW_OS_WINDOWS)
elseif(APPLE)
    add_definitions(-DROLLNW_OS_MACOS)
elseif(UNIX)
    add_definitions(-DROLLNW_OS_LINUX)
else()
    message(FATAL "Unsupported target platform")
endif()

# Ignore all this..
set(BUILD_TESTING OFF)
set(FMT_INSTALL OFF)
set(SKIP_INSTALL_ALL OFF)

set(ZLIB_BUILD_EXAMPLES OFF)
set(ZLIB_ENABLE_TESTS OFF)
add_subdirectory(external/zlib-1.3.1 EXCLUDE_FROM_ALL SYSTEM)

include_directories(SYSTEM external)
include_directories(SYSTEM external/immer)
include_directories(SYSTEM external/nowide/include)
include_directories(SYSTEM external/rang-3.2)
include_directories(SYSTEM external/xsimd-13.0.0/include)
include_directories(SYSTEM external/xxhash-0.8.3)

if(ROLLNW_BUILD_WITH_MIMALLOC AND NOT APPLE)
set(MI_BUILD_SHARED OFF)
set(MI_BUILD_OBJECT OFF)
set(MI_BUILD_TESTS OFF)
set(MI_OPT_ARCH OFF)
include_directories(SYSTEM external/mimalloc-3.0.1/include)
add_subdirectory(external/mimalloc-3.0.1 EXCLUDE_FROM_ALL SYSTEM)
endif()

set(ABSL_USE_SYSTEM_INCLUDES ON)
add_subdirectory(external/abseil-cpp-20260107.0 EXCLUDE_FROM_ALL SYSTEM)
add_subdirectory(external/fmt-10.2.1 EXCLUDE_FROM_ALL SYSTEM)

# Clang (especially newer releases) can be overly strict about fmt's consteval
# format string path in this vendored version. Disable fmt's consteval use.
if(CMAKE_CXX_COMPILER_ID MATCHES ".*Clang")
  if(TARGET fmt)
    target_compile_definitions(fmt PRIVATE FMT_CONSTEVAL=)
  endif()
endif()

add_subdirectory(external/fzy EXCLUDE_FROM_ALL SYSTEM)
add_subdirectory(external/immer EXCLUDE_FROM_ALL SYSTEM)
# external/immer sets GLOBAL RULE_LAUNCH_COMPILE to ccache unconditionally,
# which wraps every compile command twice when Cache.cmake already configures
# CMAKE_{C,CXX}_COMPILER_LAUNCHER (notably spawning Chocolatey's ccache.exe
# shim twice per TU on Windows).
if(CMAKE_C_COMPILER_LAUNCHER OR CMAKE_CXX_COMPILER_LAUNCHER)
    set_property(GLOBAL PROPERTY RULE_LAUNCH_COMPILE "")
endif()
add_subdirectory(external/inih EXCLUDE_FROM_ALL SYSTEM)
add_subdirectory(external/libiconv EXCLUDE_FROM_ALL SYSTEM)
add_subdirectory(external/OffsetAllocator EXCLUDE_FROM_ALL SYSTEM)
rollnw_silence_target_warnings(fzy)

include_directories(SYSTEM external/sqlite-3.45.2)
add_subdirectory(external/sqlite-3.45.2 EXCLUDE_FROM_ALL SYSTEM)
rollnw_silence_target_warnings(sqlite3)

set(ZLIB_LINK_LIBRARY_NAME zlibstatic)
add_library(ZLIB::ZLIB ALIAS zlibstatic)
add_subdirectory(external/libzip-1.11.3 EXCLUDE_FROM_ALL SYSTEM)
include_directories(SYSTEM external/libzip-1.11.3/lib)

add_subdirectory(external/nowide EXCLUDE_FROM_ALL SYSTEM)
add_subdirectory(external/stb EXCLUDE_FROM_ALL SYSTEM)
rollnw_silence_target_warnings(stb_image)

# Recast's subdirectories depend on variables from its top-level build. Define
# the vendored libraries we consume directly and leave Crowd, TileCache, and
# DebugUtils out of the build graph.
add_library(Recast STATIC
  external/recastnavigation-1.6.0/Recast/Source/Recast.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastAlloc.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastArea.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastAssert.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastContour.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastFilter.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastLayers.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastMesh.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastMeshDetail.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastRasterization.cpp
  external/recastnavigation-1.6.0/Recast/Source/RecastRegion.cpp
)
add_library(RecastNavigation::Recast ALIAS Recast)
target_include_directories(Recast SYSTEM PUBLIC
  external/recastnavigation-1.6.0/Recast/Include
)
rollnw_silence_target_warnings(Recast)

add_library(Detour STATIC
  external/recastnavigation-1.6.0/Detour/Source/DetourAlloc.cpp
  external/recastnavigation-1.6.0/Detour/Source/DetourAssert.cpp
  external/recastnavigation-1.6.0/Detour/Source/DetourCommon.cpp
  external/recastnavigation-1.6.0/Detour/Source/DetourNavMesh.cpp
  external/recastnavigation-1.6.0/Detour/Source/DetourNavMeshBuilder.cpp
  external/recastnavigation-1.6.0/Detour/Source/DetourNavMeshQuery.cpp
  external/recastnavigation-1.6.0/Detour/Source/DetourNode.cpp
)
add_library(RecastNavigation::Detour ALIAS Detour)
target_include_directories(Detour SYSTEM PUBLIC
  external/recastnavigation-1.6.0/Detour/Include
)
rollnw_silence_target_warnings(Detour)

if(ROLLNW_PHYSICS_BACKEND STREQUAL "jolt")
  set(USE_ASSERTS OFF CACHE BOOL "" FORCE)
  set(DOUBLE_PRECISION OFF CACHE BOOL "" FORCE)
  set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
  set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
  set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
  set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
  set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
  set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
  set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
  set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
  set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
  set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
  set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
  set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
  set(JPH_USE_WGPU OFF CACHE BOOL "" FORCE)
  add_subdirectory(external/JoltPhysics-5.7.0/Build EXCLUDE_FROM_ALL SYSTEM)
  rollnw_silence_target_warnings(Jolt)
else()
  message(FATAL_ERROR "Unsupported ROLLNW_PHYSICS_BACKEND='${ROLLNW_PHYSICS_BACKEND}'")
endif()

if(ROLLNW_ENABLE_TRACY)
  set(TRACY_ENABLE ON CACHE BOOL "" FORCE)
  if(ROLLNW_TRACY_ON_DEMAND)
    set(TRACY_ON_DEMAND ON CACHE BOOL "" FORCE)
  else()
    set(TRACY_ON_DEMAND OFF CACHE BOOL "" FORCE)
  endif()
  add_subdirectory(external/tracy-0.13.1 EXCLUDE_FROM_ALL SYSTEM)
endif()

include_directories(SYSTEM external/zstd-1.5.6/lib)
set(ZSTD_BUILD_PROGRAMS OFF)
set(ZSTD_BUILD_STATIC ON)
set(ZSTD_BUILD_SHARED OFF)
set(ZSTD_BUILD_TESTS OFF)
set(ZSTD_BUILD_CONTRIB OFF)
add_subdirectory(external/zstd-1.5.6/build/cmake EXCLUDE_FROM_ALL SYSTEM)

add_subdirectory(lib/nw)

# The desktop opens projects through an owned server, so its normal build must
# provide both the transport and the sibling executable.
if(ROLLNW_BUILD_RENDERER AND PROJECT_IS_TOP_LEVEL AND (WIN32 OR UNIX))
  set(ROLLNW_BUILD_SERVER ON)
endif()
if(ROLLNW_BUILD_SERVER)
  include(cmake/CompilerWarnings.cmake)
  include(cmake/ServerDeps.cmake)
  include(cmake/GameNetworkingSockets.cmake)
  add_library(nw-server-gns STATIC
      lib/nw/server/workspace_authoring.cpp
      lib/nw/server/workspace_lifecycle.cpp
      lib/nw/server/transport_gns.cpp
      lib/nw/server/transport_placements.cpp
      lib/nw/server/transport_scopes.cpp
      lib/nw/server/network_gns.cpp
      lib/nw/server/broker.cpp
      lib/nw/server/broker_protocol.cpp
      lib/nw/server/broker_gns.cpp)
  target_link_libraries(nw-server-gns PUBLIC nw-server rollnw-gns)
  set_project_warnings(nw-server-gns OWN_SOURCES)
  enable_sanitizers(nw-server-gns)
  add_subdirectory(tools/server)
endif()

set(ROLLNW_BUILD_CLIENT OFF)
if(ROLLNW_BUILD_RENDERER)
set(ROLLNW_BUNDLED_SDL OFF)
if(ROLLNW_USE_SYSTEM_SDL)
  find_package(SDL3 CONFIG QUIET COMPONENTS SDL3-shared)
endif()

if(NOT TARGET SDL3::SDL3)
  if(ROLLNW_GLOBAL_SANITIZERS)
    # Clang does not link sanitizer runtimes into shared libraries. A static
    # SDL lets the final executable provide the sanitizer runtime instead.
    set(SDL_SHARED OFF CACHE BOOL "Build SDL as a shared library" FORCE)
    set(SDL_STATIC ON CACHE BOOL "Build SDL as a static library" FORCE)
  else()
    set(SDL_SHARED ON CACHE BOOL "Build SDL as a shared library" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "Build SDL as a static library" FORCE)
  endif()
  add_subdirectory(external/SDL EXCLUDE_FROM_ALL SYSTEM)
  set(ROLLNW_BUNDLED_SDL ON)
endif()
add_subdirectory(lib/nw/gfx)
add_subdirectory(lib/nw/render)
if(PROJECT_IS_TOP_LEVEL)
  add_subdirectory(tools/mudl)
endif()
if((WIN32 OR UNIX) AND PROJECT_IS_TOP_LEVEL)
  set(ROLLNW_BUILD_CLIENT ON)
  set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
  set(SKIP_INSTALL_ALL ON)
  add_subdirectory(external/freetype-2.13.3 EXCLUDE_FROM_ALL SYSTEM)
  set(SKIP_INSTALL_ALL OFF)
  add_library(Freetype::Freetype ALIAS freetype)
  rollnw_silence_target_warnings(freetype)
  set(CMAKE_DISABLE_FIND_PACKAGE_Freetype ON)
  set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
  set(RMLUI_TESTS OFF CACHE BOOL "" FORCE)
  set(RMLUI_LUA_BINDINGS OFF CACHE BOOL "" FORCE)
  set(RMLUI_TRACY_PROFILING ${ROLLNW_ENABLE_TRACY} CACHE BOOL "" FORCE)
  if(NOT TARGET rmlui_core AND NOT TARGET RmlUi::RmlUi)
    add_subdirectory(external/RmlUi-6.2 external/rmlui EXCLUDE_FROM_ALL)
  endif()
  unset(CMAKE_DISABLE_FIND_PACKAGE_Freetype)
endif()
endif()

if(ROLLNW_BUILD_TESTS OR ROLLNW_BUILD_BENCHMARKS OR ROLLNW_BUILD_CLIENT)
add_subdirectory(tools/client)
endif()

if (ROLLNW_BUILD_TESTS)
set(INSTALL_GTEST OFF)
add_subdirectory(external/googletest-1.14.0 EXCLUDE_FROM_ALL SYSTEM)
rollnw_silence_target_warnings(gtest gtest_main gmock gmock_main)
include(CTest)
enable_testing()
add_subdirectory(tests)
add_subdirectory(tests_ext)
endif()

if (ROLLNW_BUILD_BENCHMARKS)
set(BENCHMARK_ENABLE_INSTALL OFF)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF)
set(BENCHMARK_ENABLE_TESTING OFF)
add_subdirectory(external/benchmark-1.8.3)
# Do not let warnings in vendored benchmark sources fail our builds as newer
# compilers add diagnostics. Project benchmark sources retain project warnings.
rollnw_silence_target_warnings(benchmark benchmark_main)
add_subdirectory(benchmarks)
endif()

if (ROLLNW_BUILD_FUZZERS)
add_subdirectory(fuzz)
endif()

if(ROLLNW_BUILD_DOCS)
add_subdirectory(docs)
endif()

if(ROLLNW_BUILD_TOOLS AND PROJECT_IS_TOP_LEVEL)
add_subdirectory(tools/smalls)
add_subdirectory(tools/smalls-lsp)
add_subdirectory(tools/smalls-datagen)
add_subdirectory(tools/vscode-smalls)
endif()

if(ROLLNW_BUILD_TESTS)
rollnw_add_tool_version_tests()
endif()

# Observe the completed native target declarations, including parent-directory additions.
if(TARGET rollnw-tool-versions)
  rollnw_register_native_inputs(nw-core nw-compat-nwn1)
endif()

if(PROJECT_IS_TOP_LEVEL)
install(FILES LICENSE README.md DESTINATION .)

set(CPACK_PACKAGE_NAME "rollnw-tools")
set(CPACK_PACKAGE_VENDOR "rollnw")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "rollnw tools and runtime")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/jd28/rollnw")
set(CPACK_MONOLITHIC_INSTALL ON)
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)

include(CPack)
endif()
