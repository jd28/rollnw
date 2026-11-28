#pragma once

#include <nw/server/view_interest.hpp>

namespace nw::toolset {

// One installed title role, expressed as zero/one declarations. Source and field
// meaning belong to the UI/profile; the transport carries ordinary records.
struct WorkbenchTitleBinding {
    std::string view, column, language;
    bool operator==(const WorkbenchTitleBinding&) const = default;
};

bool load_workbench_title_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchTitleBinding>& output, std::string& error);

// 1..16 owners -> exact toolset record selections in input order. The host still
// checks grants/scope. Missing/invalid declarations reject without replacing output.
bool select_workbench_titles(std::span<const WorkbenchTitleBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    LanguageID language, std::span<server::InformationRecordSelection> output, std::string& error);

// Complete exact request/reply -> one owned string per requested owner. Requires
// one row per result, a scalar string column, and the selected language argument.
// No local object/Runtime/TLK lookup; borrows end at return. Failure is atomic.
// Caller fences the request to its live Area and publishes before applied.
bool build_workbench_titles(std::span<const WorkbenchTitleBinding> bindings,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& input, std::span<std::string> output, std::string& error);

} // namespace nw::toolset
