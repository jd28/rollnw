#pragma once

#include "../ui/smalls_creature_spells.hpp"

#include <nw/server/rule_catalogue_cache.hpp>

namespace nw::toolset {

// Installed UI roles, never protocol feature tags. Empty bindings omit Spells.
enum class WorkbenchSpellRole : uint8_t { classes,
    modifiers,
    state,
    definitions,
    known_add,
    known_remove,
    prepared_add,
    prepared_remove };
struct WorkbenchSpellBinding {
    WorkbenchSpellRole role = WorkbenchSpellRole::classes;
    std::string source;
    std::vector<std::string> columns, parameters;
    std::string schema, field;
    bool operator==(const WorkbenchSpellBinding&) const = default;
};
struct WorkbenchSpellAction {
    uint32_t source = 0, schema = 0, field = 0;
    std::array<uint32_t, 3> parameters{};
    bool operator==(const WorkbenchSpellAction&) const = default;
};
struct WorkbenchSpellSelection {
    uint32_t classes = 0, modifiers = 0, state = 0, catalogue = 0;
    // Primitive-buffer offsets in units of page rows, not native memory offsets.
    std::array<uint32_t, 3> class_columns{};
    std::array<uint32_t, 2> modifier_columns{}, parameters{};
    std::array<uint32_t, 4> state_columns{};
    uint32_t label_column = 0;
    std::array<WorkbenchSpellAction, 4> edits{};
    bool operator==(const WorkbenchSpellSelection&) const = default;
};

bool load_workbench_spell_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<WorkbenchSpellBinding>& output, std::string& error);
// Zero/four/six/eight role declarations -> one widget's generation-local source indices.
// Metadata only, no rule execution, acquisition or implicit permission grant.
bool select_workbench_spells(std::span<const WorkbenchSpellBinding> bindings,
    const server::PropsetManifest& manifest, const server::RuleCatalogueManifestView& rules,
    WorkbenchSpellSelection& output, std::string& error);
// Two complete choice results in <=2 responses -> owned loading choices, or
// ready empty state when there is no casting class. No catalogue pages needed.
bool build_workbench_spell_choices(std::span<const WorkbenchSpellBinding> bindings,
    const server::PropsetManifest& manifest, const server::RuleCatalogueManifestView& rules,
    ObjectHandle owner, std::span<const server::InformationRecordsView> input,
    int32_t selected_class, int32_t selected_modifier, CreatureSpellViewSnapshot& output, std::string& error);
// Two choices plus one selected state, <=3 complete responses, one owner/scope/
// sequence/schema/manifest/rules generation. No state or acquired catalogue is
// required for zero casting classes. Shared definitions must otherwise be complete.
// No native object/Runtime lookup; TLK-backed names are owned. Failure preserves
// output. Caller checks live demand and publishes before acknowledging installation.
bool build_workbench_spells(std::span<const WorkbenchSpellBinding> bindings,
    const server::PropsetManifest& manifest, const server::RuleCatalogueCache& rules,
    ObjectHandle owner, std::span<const server::InformationRecordsView> input,
    CreatureSpellViewSnapshot& output, std::string& error);

} // namespace nw::toolset
