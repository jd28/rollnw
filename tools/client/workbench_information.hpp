#pragma once

#include "object_workbench.hpp"

#include <nw/objects/ObjectInspection.hpp>

namespace nw::smalls {
struct Runtime;
}

namespace nw::toolset {

// Local UI declaration v1. Owns data-selection names, never rules, markup or
// native objects. Details, Classes, inventory and Sheet use zero to four unique bindings.
struct WorkbenchInformationBinding {
    ObjectWorkbenchSurface surface = ObjectWorkbenchSurface::classes;
    std::string view;
    bool operator==(const WorkbenchInformationBinding&) const = default;
};

// Read __toolset_information_bindings_v1() from an installed UI module. Caller
// reloads on UI/service replacement. No VM borrow survives; failure preserves
// output. Missing/wrong hooks, unsupported surfaces and invalid names reject.
bool load_workbench_information_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchInformationBinding>& output, std::string& error);

// Explicit surface demand over 1..16 unique full handles, with output of equal
// size. Selects toolset audience; the live manifest/host still decide availability
// and permission. No native lookup, implicit opening or fallback. Atomic failure.
bool select_workbench_information(std::span<const WorkbenchInformationBinding> bindings,
    ObjectWorkbenchSurface surface, std::span<const ObjectHandle> objects, LanguageID language,
    std::span<NamedInspectionSelection> output, std::string& error);

} // namespace nw::toolset
