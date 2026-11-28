#pragma once

#include "workbench_preview_records.hpp"

#include <nw/objects/ObjectDisplay.hpp>

namespace nw::toolset {

struct ItemPreviewSelection {
    ObjectHandle owner{};
    int32_t variant = -1; // Opaque profile argument; the client does not interpret rules.
};
struct WorkbenchItemPreview {
    ObjectVisualState visual;
    CreatureModelDisplay display;
    bool mannequin = false;
};
struct WorkbenchItemPreviews {
    server::ViewContext context;
    ObjectHandle scope{};
    uint64_t generation = 0, manifest_subscription = 0, catalogue_generation = 0;
    std::vector<WorkbenchItemPreview> objects;
};

bool load_item_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<PreviewRecordBinding>& output, std::string& error);
// 1..8 distinct server Item identities -> <=16 ordinary record selections.
// Variant meaning/range belongs to the profile; no parent identity is sent.
bool select_workbench_item_previews(std::span<const PreviewRecordBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ItemPreviewSelection> selections,
    std::vector<server::InformationRecordSelection>& output, std::string& error);
// Fully validated received pages -> owned visual/rig rows, retaining Item identity
// for mannequins. Area/standalone scopes include Items selected through retained
// inventory parents; this transform does not grant membership. No local object,
// rules, resources, network or GPU access.
bool build_workbench_item_previews(std::span<const PreviewRecordBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, WorkbenchItemPreviews& output, std::string& error);
bool validate_workbench_item_previews(const WorkbenchItemPreviews& input, std::string& error);

} // namespace nw::toolset
