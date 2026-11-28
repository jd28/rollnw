#pragma once

#include "workbench_preview_records.hpp"

#include <nw/objects/ObjectDisplay.hpp>

namespace nw::toolset {

struct WorkbenchObjectPreview {
    ObjectVisualState visual;
    CreatureModelDisplay display;
    bool available = false;
};
struct WorkbenchObjectPreviews {
    server::ViewContext context;
    ObjectHandle scope{};
    uint64_t generation = 0, manifest_subscription = 0, catalogue_generation = 0;
    std::vector<WorkbenchObjectPreview> objects;
};

bool load_object_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<PreviewRecordBinding>& output, std::string& error);
// 1..5 distinct standalone-capable identities -> three ordinary record selections
// per owner. Bindings provide all record/column names. No native object lookup.
bool select_workbench_object_previews(std::span<const PreviewRecordBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    std::vector<server::InformationRecordSelection>& output, std::string& error);
// Complete correlated pages -> owned component and rig rows. Area/standalone
// scopes are accepted; membership remains the retained interest's responsibility.
// <=16384 aggregate models and lights each. Owned batches allow up to 16 objects
// for gallery composition; direct requests still select at most five owners.
// Failure preserves the whole output.
// No rules, resources, network, renderer or native object access.
bool build_workbench_object_previews(std::span<const PreviewRecordBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, WorkbenchObjectPreviews& output, std::string& error);
bool validate_workbench_object_previews(const WorkbenchObjectPreviews& input, std::string& error);

struct WorkbenchGalleryEntry {
    Resref source;
    ObjectHandle child{};
    std::string diagnostic;
    uint32_t object = UINT32_MAX; // Dense preview index; unavailable sources have none.
};
struct WorkbenchGalleryPreviews {
    ObjectHandle owner{};
    uint32_t total = 0;
    bool prepared = false;
    std::string diagnostic;
    std::vector<WorkbenchGalleryEntry> entries;
    WorkbenchObjectPreviews previews;
};

bool load_gallery_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<PreviewRecordBinding>& output, std::string& error);
// One retained gallery scope -> four correlated record selections covering its
// entire bounded child batch. The returned references confer no child grants.
bool select_workbench_gallery_previews(std::span<const PreviewRecordBinding> bindings,
    const server::PropsetManifest& manifest, ObjectHandle owner,
    std::vector<server::InformationRecordSelection>& output, std::string& error);
// <=16 entries and the same aggregate visual limits as ordinary previews.
// Missing sources retain diagnostics with no visual object; empty/unprepared
// galleries need no asset work. No native lookup; failure preserves all output.
bool build_workbench_gallery_previews(std::span<const PreviewRecordBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, WorkbenchGalleryPreviews& output, std::string& error);
bool validate_workbench_gallery_previews(const WorkbenchGalleryPreviews& input, std::string& error);

} // namespace nw::toolset
