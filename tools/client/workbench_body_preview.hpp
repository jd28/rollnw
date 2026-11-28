#pragma once

#include "workbench_preview_records.hpp"

#include <nw/objects/ObjectDisplay.hpp>
#include <nw/server/view_interest.hpp>

#include <array>

namespace nw::toolset {

using BodyPreviewRole = PreviewRecordRole;
using BodyPreviewBinding = PreviewRecordBinding;
struct WorkbenchBodyPreview {
    ObjectHandle owner{};
    CreatureModelSelection selection;
    CreatureModelDisplay display;
    PltColors colors{};
    uint32_t palette_mask = 0;
    std::vector<server::ViewModel> models;
};
struct WorkbenchBodyPreviews {
    server::ViewContext context;
    ObjectHandle scope{};
    uint64_t generation = 0, manifest_subscription = 0, catalogue_generation = 0;
    std::vector<WorkbenchBodyPreview> objects;
};

bool load_body_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<BodyPreviewBinding>& output, std::string& error);
// 1..8 distinct Creature handles -> <=16 ordinary selections, setup/models per
// owner. All output is owned; no native objects or local rules are consulted.
bool select_workbench_body_previews(std::span<const BodyPreviewBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    std::vector<server::InformationRecordSelection>& output, std::string& error);
// Area or standalone scope, correlated to the exact request. Scope shape does
// not grant membership; the retained source/selection supplies that authority.
bool build_workbench_body_previews(std::span<const BodyPreviewBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, WorkbenchBodyPreviews& output, std::string& error);
bool validate_workbench_body_previews(const WorkbenchBodyPreviews& input, std::string& error);

} // namespace nw::toolset
