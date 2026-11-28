#pragma once

#include "workbench_preview_records.hpp"

#include <nw/objects/ObjectDisplay.hpp>

namespace nw::toolset {

struct WorkbenchHelperPreview {
    ObjectHandle owner{};
    bool available = false;
    int32_t appearance = -1;
    Resref model;
    std::string diagnostic;
    glm::vec3 position{0}, orientation{0}, scale{1};
    ObjectSoundDisplay sound;
};
struct WorkbenchHelperPreviews {
    server::ViewContext context;
    ObjectHandle scope{};
    uint64_t generation = 0, manifest_subscription = 0, catalogue_generation = 0;
    std::vector<WorkbenchHelperPreview> objects;
};

bool load_helper_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<PreviewRecordBinding>& output, std::string& error);
// 1..16 distinct Sound/Store/Waypoint identities -> one toolset record each.
// Installed bindings supply record/column names; no native object lookup.
bool select_workbench_helper_previews(std::span<const PreviewRecordBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    std::vector<server::InformationRecordSelection>& output, std::string& error);
// Complete correlated one-row responses -> owned helpers, including absence and
// missing-model diagnostics. Area/standalone scopes accepted; membership remains
// retained-interest authorization. No rules/resources/network/renderer access.
// Invalid values or stale/incomplete replies preserve the entire prior output.
bool build_workbench_helper_previews(std::span<const PreviewRecordBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, WorkbenchHelperPreviews& output, std::string& error);
bool validate_workbench_helper_previews(const WorkbenchHelperPreviews& input, std::string& error);

} // namespace nw::toolset
