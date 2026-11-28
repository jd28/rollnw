#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nw::toolset {

// One owner-thread warmup pass over the selected profile's ordered declarations.
// Owns no model/service/VM borrows; the kernel cache owns resident sources.
struct StartupModels {
    uint64_t service_generation = 0, resource_generation = 0;
    std::vector<std::string> names;
    size_t next = 0;
};

// Call only after startup resources/dependencies have been finalized. Copies the
// optional profile declaration once per service generation; resource publication
// restarts warming that same batch. At most one root per call through the
// existing batch model cache; no network/GPU.
// Optional failures report once per attempted row/generation and later calls
// continue. A malformed declaration waits for a new service before retrying.
// At completion repeated calls are no-ops. The caller's normal renderer fallback
// remains authoritative; this does not gate opening a resource or acknowledge it.
bool advance_startup_models(StartupModels& state, std::string& error);

} // namespace nw::toolset
