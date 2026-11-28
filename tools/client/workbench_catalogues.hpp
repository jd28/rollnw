#pragma once

#include "../ui/smalls_creature_feats.hpp"
#include "object_workbench.hpp"

#include <nw/server/rule_catalogue_cache.hpp>

namespace nw::smalls {
struct Runtime;
}

namespace nw::toolset {

// Installed UI policy, not received code. Currently only the Feats widget has
// a catalogue consumer; an empty declaration omits it for another profile.
struct WorkbenchCatalogueBinding {
    ObjectWorkbenchSurface surface = ObjectWorkbenchSurface::feats;
    std::string view, catalogue, label_strref;
    bool operator==(const WorkbenchCatalogueBinding&) const = default;
};

struct WorkbenchCatalogueSelection {
    uint32_t view = 0, catalogue = 0, schema = 0, field = 0, label_column = 0;
};

bool load_workbench_catalogue_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchCatalogueBinding>& output, std::string& error);

// Declaration batch (currently zero/one surface) -> generation-local indices.
// Checks metadata only; acquisition and host grants are separate. Atomic output.
bool select_workbench_catalogues(std::span<const WorkbenchCatalogueBinding> bindings,
    const server::PropsetManifest& fields, const server::RuleCatalogueManifestView& rules,
    std::span<WorkbenchCatalogueSelection> output, std::string& error);

// One selected widget consumes complete batches, <=512 baselines/65536 values.
// Requires exact provenance and contiguous complete assignments, and a complete
// catalogue. Failure preserves output. No native lookup, VM execution or network
// wait. Caller verifies live connection/selection and publishes before applied.
bool build_workbench_catalogue_feats(const WorkbenchCatalogueBinding& binding,
    const server::PropsetManifest& fields, const server::RuleCatalogueCache& rules,
    ObjectHandle owner, std::span<const server::PropsetBaseline> input,
    std::string_view query, CreatureFeatViewSnapshot& output, std::string& error);

} // namespace nw::toolset
