#!/usr/bin/env bash
# Fast local CI preflight covering the cross-platform matrix pitfalls:
#   1. Static checks: CMake 3.21 script headers, workflow YAML syntax,
#      Apple libc++ / MSVC portability traps, and first-party OpenSSL leaks.
#   2. Non-server / non-renderer Clang build + parallel CTest shards
#      (mirrors Linux Clang, macOS Tests, and Windows !SERVER link surfaces).
#   3. Optional --asan flag to also build and test ci-linux-clang-asan-ubsan.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "${repo_root}"

run_static=1
run_clang=1
run_asan=0

for arg in "$@"; do
    case "${arg}" in
        --static-only)
            run_clang=0
            ;;
        --asan)
            run_asan=1
            ;;
        -h|--help)
            echo "Usage: $0 [--static-only] [--asan]"
            exit 0
            ;;
        *)
            echo "Unknown option: ${arg}" >&2
            exit 2
            ;;
    esac
done

fail() {
    echo "PREFLIGHT FAIL: $*" >&2
    exit 1
}

if [[ "${run_static}" -eq 1 ]]; then
    echo "[preflight] 1/4 Checking workflow YAML syntax..."
    python3 -c '
import glob, yaml
for path in sorted(glob.glob(".github/workflows/*.yml")):
    yaml.safe_load(open(path))
print("  YAML OK:", len(glob.glob(".github/workflows/*.yml")), "workflows")
'

    echo "[preflight] 2/4 Checking CMake -P scripts for cmake_minimum_required(VERSION 3.21)..."
    python3 -c '
import pathlib, re, sys
missing = []
for pattern in ("cmake/*.cmake", "tests/*.cmake", "scripts/ci/*.cmake"):
    for path in sorted(pathlib.Path(".").glob(pattern)):
        text = path.read_text()
        # Only scripts invoked with -P need cmake_minimum_required; check all scripts under tests/ and scripts/ci/
        if path.parts[0] in ("tests", "scripts"):
            if "cmake_minimum_required" not in text:
                missing.append(str(path))
if missing:
    print("Missing cmake_minimum_required in -P scripts:", missing, file=sys.stderr)
    sys.exit(1)
print("  CMake -P scripts OK")
'

    echo "[preflight] 3/4 Checking cross-platform portability traps (MSVC / Apple libc++ / OpenSSL)..."
    if git grep -n "openssl/\|OpenSSL::" -- lib/ tools/ tests/ CMakeLists.txt; then
        fail "First-party code must not depend on OpenSSL headers or targets"
    fi
    if git grep -n "std::from_chars.*float\|std::from_chars.*double" -- lib/ tools/ tests/; then
        fail "Use absl::from_chars instead of std::from_chars for floating-point (Apple libc++ macOS 13.3)"
    fi
    if git grep -n "\.capacity() >" -- lib/ tools/ | grep -v "shrink_to_fit\|return limit;"; then
        fail "Avoid rejecting on capacity() > limit (libc++ / MSVC STL round std::string::reserve up to 16-byte quanta)"
    fi
    if git grep -n -E 'directory = "tmp/|package = std::filesystem::path\{"stdlib"\}' -- tests/smalls_*.cpp tests/kernel_twoda_cache.cpp tests/server_propset_assignments.cpp; then
        fail "Shared test fixtures compiled into sharded rollnw_test must use nw::create_unique_tmp_path()"
    fi
    if git grep -n -E "\{[^{}]*[0-9]+ul\b" -- lib/ tools/ tests/; then
        fail "Avoid mixing ul (32-bit on Windows LLP64) with size_t in braced initializer lists"
    fi
    echo "  Portability checks OK"
fi

if [[ "${run_clang}" -eq 1 ]]; then
    echo "[preflight] 4/4 Building and running ci-linux-clang (ROLLNW_BUILD_SERVER=OFF, parallel shards)..."
    export NWN_ROOT="${NWN_ROOT:-${repo_root}/nwn}"
    cmake --preset ci-linux-clang
    cmake --build --preset ci-linux-clang
    ctest --test-dir build-ci-linux-clang --parallel "$(nproc)" --output-on-failure
fi

if [[ "${run_asan}" -eq 1 ]]; then
    echo "[preflight] Running ci-linux-clang-asan-ubsan (ROLLNW_BUILD_SERVER=ON)..."
    export NWN_ROOT="${NWN_ROOT:-${repo_root}/nwn}"
    ./scripts/ci/linux_clang_asan_ubsan.sh
fi

echo "[preflight] ALL CHECKS PASSED"
