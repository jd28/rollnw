#pragma once

#include "appearance_catalog.hpp"
#include "item_editor.hpp"

#include <nw/server/view_interest.hpp>

#include <array>
#include <optional>

namespace nw::toolset {

// Installed widget roles, not wire feature tags. Names/columns/field keys belong
// to the selected UI package. Empty bindings omit this widget's data sources.
enum class AppearanceEditorField : uint8_t { appearance,
    wings,
    tail };
enum class WorkbenchAppearanceRole : uint8_t { fields,
    colors,
    parts,
    item_parts,
    item_colors,
    candidate,
    options,
    color_candidate,
    accessory_candidate,
    wing_options,
    tail_options,
    body_candidate,
    body_options,
    item_model_options,
    item_model_candidate,
    item_reset_candidate,
    item_color_candidate };
struct WorkbenchAppearanceBinding {
    WorkbenchAppearanceRole role = WorkbenchAppearanceRole::fields;
    std::string source;
    std::vector<std::string> columns, parameters, keys;
    bool operator==(const WorkbenchAppearanceBinding&) const = default;
};
struct AppearanceFieldValue {
    int32_t value = 0;
    std::string name, model, source;
    bool available = false;
    bool operator==(const AppearanceFieldValue&) const = default;
};
struct AppearanceColorValue {
    int32_t color = 0, value = 0, palette = 0;
    std::string label;
    bool operator==(const AppearanceColorValue&) const = default;
};
struct AppearancePartValue {
    int32_t part = 0, value = 0;
    std::string label;
    bool operator==(const AppearancePartValue&) const = default;
};
struct AppearanceBodyOption {
    int32_t id = 0;
    std::string label, detail;
};
struct WorkbenchAppearance {
    ObjectHandle object{};
    std::array<std::optional<AppearanceFieldValue>, 3> fields;
    std::vector<AppearanceColorValue> colors;
    std::vector<AppearancePartValue> parts;
    std::vector<ItemEditorPart> item_parts;
    std::vector<ItemEditorColor> item_colors;
    uint32_t candidate_source = 0; // Installed binding resolved against this manifest.
    std::array<uint32_t, 3> options_sources{};
    uint32_t color_candidate_source = 0;
    uint32_t accessory_candidate_source = 0;
    uint32_t body_candidate_source = 0, body_options_source = 0;
    uint32_t item_model_options_source = 0, item_model_candidate_source = 0;
    uint32_t item_reset_candidate_source = 0, item_color_candidate_source = 0;
    bool operator==(const WorkbenchAppearance&) const = default;
};

bool load_workbench_appearance_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchAppearanceBinding>& output, std::string& error);
// 1..16 unique owners -> <=16 ordinary record selections, in owner/role order.
// Creature uses fields/colors/parts, Placeable/Door fields, Item its two roles.
// Failure is atomic; source names and column order belong to the installed UI.
bool select_workbench_appearances(std::span<const WorkbenchAppearanceBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    LanguageID language, std::vector<server::InformationRecordSelection>& output, std::string& error);
// Complete exact request/reply -> owned presentation per selected owner. No
// native object/rule/Runtime lookup. Caller fences live selection before publish.
bool build_workbench_appearances(std::span<const WorkbenchAppearanceBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, std::vector<WorkbenchAppearance>& output, std::string& error);
bool validate_workbench_appearances(std::span<const WorkbenchAppearance> input, std::string& error);

inline constexpr int32_t appearance_options_page_limit = 512;
// Explicit selector demand: 1..16 unique owners, one bounded page after an ID.
bool select_workbench_appearance_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    LanguageID language, AppearanceEditorField field, int32_t after, std::vector<server::InformationRecordSelection>& output, std::string& error);
bool build_workbench_appearance_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, std::span<AppearanceCatalog> output, std::string& error);

// Selected part, 1..16 owners -> complete bounded option batches; no native reads.
bool select_workbench_body_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners, int32_t part,
    std::vector<server::InformationRecordSelection>& output, std::string& error);
bool build_workbench_body_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, std::span<std::vector<AppearanceBodyOption>> output, std::string& error);

// Selected Item part/axis, 1..16 owners -> complete bounded option batches; no native reads.
bool select_workbench_item_model_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners, int32_t part, int32_t axis,
    std::vector<server::InformationRecordSelection>& output, std::string& error);
bool build_workbench_item_model_options(std::span<const WorkbenchAppearanceBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, std::span<std::vector<ItemEditorModelOption>> output, std::string& error);

} // namespace nw::toolset
