#pragma once

#include "item_editor.hpp"
#include "object_workbench.hpp"

#include <nw/objects/ObjectList.hpp>
#include <nw/server/propset_replication.hpp>
#include <nw/server/view_protocol.hpp>

#include <array>
#include <vector>

namespace nw::smalls {
struct Runtime;
}

namespace nw::toolset {

// Installed UI policy; no callbacks, markup or rule evaluation on the wire.
struct BrowserListTarget {
    ObjectListSurface surface = ObjectListSurface::store_inventory;
    std::string list_id, empty_text;
    uint32_t row_limit = 0;
    bool operator==(const BrowserListTarget&) const = default;
};

struct WorkbenchListBinding {
    ObjectWorkbenchSurface surface = ObjectWorkbenchSurface::store_inventory;
    BrowserListTarget target;
    std::string remove_source, single_source, schema, field;
    std::string index_parameter, expected_parameter, desired_parameter;
    std::string available_source, options_source, add_source, set_source;
    bool operator==(const WorkbenchListBinding&) const = default;
};

struct WorkbenchListEdits {
    uint32_t schema = 0, field = 0;
    uint32_t resource_action = 0; // Manifest action position + 1; zero keeps resource drops disabled.
    std::array<uint32_t, 2> sources{};
    std::array<uint32_t, 3> parameters{};
    uint32_t available_source = 0, options_source = 0, add_source = 0;
    std::array<uint32_t, 2> option_parameters{};
    bool operator==(const WorkbenchListEdits&) const = default;
};

// Installed bindings -> generation-local record/resource-array targets and parameters.
// No rule evaluation or write grant. Missing/invalid metadata preserves output.
bool select_workbench_list_edits(std::span<const WorkbenchListBinding> bindings,
    const server::PropsetManifest& manifest, std::span<WorkbenchListEdits> output, std::string& error);

// Received InformationRecords -> owned Item property available/option rows.
// Bounded (<= 1024), valid UTF-8, no NUL; failure preserves output atomically.
bool build_workbench_item_available_properties(const server::PropsetManifest& manifest,
    const server::InformationRecordsView& received,
    std::vector<ItemEditorAvailableProperty>& output, std::string& error);
bool build_workbench_item_property_options(const server::PropsetManifest& manifest,
    const server::InformationRecordsView& received,
    std::vector<ItemEditorPropertyOption>& output, std::string& error);

// Zero to four unique existing collection sections/list IDs. No UI or native
// lookup. Unknown tags, invalid UTF-8/NUL, text/row bounds and duplicates reject.
bool validate_workbench_list_bindings(std::span<const WorkbenchListBinding> bindings, std::string& error);

// Local __toolset_list_bindings_v1 hook. Copies the complete validated batch;
// no VM borrow survives and failure preserves output. Caller reloads on UI/
// service replacement and keeps the resulting declarations immutable in use.
bool load_workbench_list_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchListBinding>& output, std::string& error);

} // namespace nw::toolset
