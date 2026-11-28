#pragma once

#include "object_edits.hpp"

#include "../ui/object_details_protocol.hpp"
#include "area_door_hooks.hpp"
#include "area_navigation.hpp"
#include "area_regions.hpp"
#include "area_tile_edits.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaTransforms.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/profiles/nwn1/scriptbridge.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/string.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>

#include <fmt/format.h>

namespace nw::toolset::object_edit_detail {

extern ObjectMutationState g_mutation_state;

struct PatchValues {
    int32_t expected = 0;
    int32_t replacement = 0;
};

PatchValues patch_values(const ObjectEditPatch& patch, ObjectEditDirection direction) noexcept;

PatchValues patch_values(const CreatureSpellEditRow& row, ObjectEditDirection direction) noexcept;

ObjectEditApplyResult edit_result(ObjectEditStatus status, std::string diagnostic = {});

bool valid_live_object(ObjectHandle object);

std::vector<int32_t> copy_script_int_array(
    smalls::Runtime& runtime, const smalls::ExecutionResult& result);

bool read_script_int_field(smalls::Runtime& runtime,
    const smalls::Value& row,
    std::string_view field,
    int32_t& output);

bool read_script_string_field(smalls::Runtime& runtime,
    const smalls::Value& row,
    std::string_view field,
    std::string& output);

std::vector<int32_t> read_creature_int_values(
    smalls::Runtime& runtime, ObjectHandle object, std::string_view module, std::string_view function);

bool write_propset_int(smalls::Runtime& runtime, const ObjectEditPatch& patch, int32_t replacement);

void mark_context_dirty(CommandContext& context);

CommandResult command_edit_result(CommandStatus status, std::string message, CommandOutputChannel channel);

} // namespace nw::toolset::object_edit_detail
