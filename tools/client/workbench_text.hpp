#pragma once

#include "../ui/smalls_object_properties.hpp"

#include <nw/server/view_interest.hpp>

namespace nw::toolset {

// Installed widget roles, never wire feature tags or profile field identifiers.
enum class WorkbenchTextRole : uint8_t { details,
    values };
struct WorkbenchTextBinding {
    WorkbenchTextRole role = WorkbenchTextRole::details;
    std::string source;
    std::vector<std::string> columns, parameters;
    bool operator==(const WorkbenchTextBinding&) const = default;
};
struct WorkbenchTextSelection {
    ObjectHandle owner{};
    int32_t field = 0;
    LanguageID language = LanguageID::english;
    bool feminine = false;
    bool operator==(const WorkbenchTextSelection&) const = default;
};
struct WorkbenchTextValue {
    WorkbenchTextSelection selection;
    std::optional<uint32_t> reference;
    std::string text, resolved;
    bool present = false;
    bool operator==(const WorkbenchTextValue&) const = default;
};

// Zero/two installed declarations. Owned copies; malformed hooks preserve output.
bool load_workbench_text_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchTextBinding>& output, std::string& error);

// Explicit 1..16 selections, matching output capacity. Installed names resolve
// against this manifest only. Syntax is not an authority grant; no native lookup.
bool select_workbench_text_details(std::span<const WorkbenchTextBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    LanguageID language, std::span<server::InformationRecordSelection> output, std::string& error);
bool select_workbench_text_values(std::span<const WorkbenchTextBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const WorkbenchTextSelection> input,
    std::span<server::InformationRecordSelection> output, std::string& error);

// Exact complete replies -> owned external Details or one selected text per
// result. No local object/propset/TLK lookup. Failure preserves output. Caller
// fences root/page/UI lifetime and publishes before acknowledging installation.
bool build_workbench_text_details(std::span<const WorkbenchTextBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, std::span<ObjectDetailsSnapshot> output, std::string& error);
bool build_workbench_text_values(std::span<const WorkbenchTextBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, std::span<WorkbenchTextValue> output, std::string& error);

} // namespace nw::toolset
