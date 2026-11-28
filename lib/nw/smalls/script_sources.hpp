#pragma once

#include "../util/content_receipt.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nw::smalls {

inline constexpr size_t script_sources_modules_limit = 4096;
inline constexpr size_t script_sources_edges_limit = 65536;
inline constexpr size_t script_sources_bytes_limit = 1024 * 1024;

// Exact constructor-owned source bytes, retained after source/AST compaction.
// XXH3-128, canonical byte order, seed 0. Noncryptographic mismatch detection;
// not authentication or proof of compatible rules/native code.
using ScriptSourceReceipt = ContentReceipt;

struct ScriptSourceRow {
    std::string name;
    ScriptSourceReceipt source;
    uint32_t first_dependency = 0, dependency_count = 0;
    bool operator==(const ScriptSourceRow&) const = default;
};

// Owned local metadata, not a wire format or a live compatibility token. Names
// are sorted; roots are sorted unique row indices; dependencies preserve import
// order (including implicit preludes). No executable/source bytes or paths.
struct ScriptSources {
    std::vector<ScriptSourceRow> scripts;
    std::vector<uint32_t> roots;
    std::vector<uint32_t> dependencies;
    bool operator==(const ScriptSources&) const = default;
};

} // namespace nw::smalls
