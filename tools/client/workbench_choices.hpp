#pragma once

#include "browser_authoring.hpp"
#include <nw/server/view_interest.hpp>

namespace nw::toolset {
struct ObjectDetailsSnapshot;

// Validate the queued row batch against the displayed publication. A choice
// leases its logical property; its component fields need not be visible rows.
// The caller separately checks the active tab/session. No write authorization.
bool current_workbench_integer_edits(const BrowserIntegerEdit& edit,
    const ObjectDetailsSnapshot& details, uint64_t publication);

struct WorkbenchChoiceSelection {
    ObjectHandle owner{};
    uint32_t source = 0;
    int32_t property = 0;
    bool operator==(const WorkbenchChoiceSelection&) const = default;
};
struct WorkbenchIntegerOption {
    int32_t key = 0;
    std::string label;
    uint32_t first = 0, count = 0;
};
struct WorkbenchIntegerChoices {
    WorkbenchChoiceSelection selection;
    int32_t current = 0;
    std::vector<WorkbenchIntegerOption> options;
    std::vector<BrowserIntegerAssignment> rows;
};

// 1..16 explicit owner/provider/property selections -> same-size output. The
// provider must expose the nine-column choice v1 shape. No native lookup/grant.
// Invalid input preserves all caller-owned output.
bool select_workbench_choices(const server::PropsetManifest& manifest,
    std::span<const WorkbenchChoiceSelection> input,
    std::span<server::InformationRecordSelection> output, std::string& error);

// Complete correlated replies -> owned headers and flat rows within record
// transfer limits, <=128 assignments per option. Each option has the same unique target fields/expected values;
// desired replacements differ. Caller fences UI/session publication lifetime.
// Unsupported primitives, mismatched options and malformed records reject the
// whole batch without replacing prior output. This does not authorize writes.
bool build_workbench_choices(const server::PropsetManifest& manifest,
    const server::ViewInterestMessage& request, const server::InformationRecordsView& input,
    std::span<WorkbenchIntegerChoices> output, std::string& error);

// Same assignment-row shape, but each explicit parameterized selection returns
// one candidate rather than a complete option list. 1..16 responses, <=128
// unique targets each. No mutation/publication authority; output is atomic.
bool build_workbench_integer_candidates(const server::PropsetManifest& manifest,
    const server::ViewInterestMessage& request, const server::InformationRecordsView& input,
    std::span<BrowserIntegerEdit> output, std::string& error);
} // namespace nw::toolset
