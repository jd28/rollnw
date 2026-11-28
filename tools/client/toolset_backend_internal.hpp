#pragma once

#include "client_edit_trace.hpp"
#include "toolset_backend.hpp"

#include "appearance_view.hpp"
#include "area_map.hpp"
#include "area_object_editor.hpp"
#include "forward_plus_debug.hpp"
#include "object_edits.hpp"
#include "project.hpp"
#include "script_commands.hpp"
#include "ui_v1.hpp"

#include "smalls_object_properties.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/area_lighting.hpp>
#include <nw/server/protocol_json.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/string.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <numbers>
#include <optional>
#include <ranges>
#include <unordered_set>
#include <utility>

namespace nw::toolset::backend_detail {

std::string to_lower_ascii(std::string_view value);

bool contains_casefold(std::string_view haystack, std::string_view needle);

bool is_blank_ascii(std::string_view value);

bool project_module_locstring_editable(
    const ObjectLocStringTarget& target,
    const std::filesystem::path& project_dir,
    std::string& diagnostic);

std::optional<uint32_t> parse_positive_u32(std::string_view value);

std::optional<uint32_t> parse_u32(std::string_view value);

std::optional<int32_t> parse_i32(std::string_view value);

std::optional<UiListSelection> parse_list_selection(
    const CommandInvocation& invocation);

std::optional<bool> parse_assignment(std::string_view value);

std::optional<float> parse_finite_f32(std::string_view value);

std::optional<ObjectVariableType> parse_object_variable_type(std::string_view value);

std::optional<ObjectVariableRecord> find_object_variable(
    ObjectHandle object,
    std::string_view name,
    ObjectVariableType type,
    std::string& diagnostic);

ObjectVariableRecord default_object_variable_record(
    std::string name, ObjectVariableType type);

struct ActiveTransform {
    ObjectHandle object{};
    ObjectTransformState state;
};

std::optional<ActiveTransform> active_transform(const RmlSmallsBridge* bridge);

std::optional<bool> creature_has_feat(smalls::Runtime& runtime, ObjectHandle object, uint32_t feat_id);

std::string_view display_name_or_resref(const LoadedAreaEntry& area);

void append_project_areas(const ProjectTreeNode& node,
    const std::filesystem::path& project_dir,
    std::vector<LoadedAreaEntry>& areas);

bool is_module_container(const std::filesystem::directory_entry& entry);

bool relative_path_escapes_root(const std::filesystem::path& relative);

CommandResult command_result(CommandStatus status, std::string message, CommandOutputChannel channel = CommandOutputChannel::info);

CommandContext context_with_backend_defaults(CommandContext context, WorkspaceState* workspace);

} // namespace nw::toolset::backend_detail
