#pragma once

#include "object_workbench_view.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace nw::toolset {

std::string escape_html(std::string_view text);
std::string workbench_object_title(const ObjectWorkbenchViewState& state);
Rml::Element* find_el(Rml::ElementDocument* doc, const char* id);
Rml::Element* find_ancestor_with_class(Rml::Element* element, std::string_view class_name);
std::optional<int32_t> parse_decimal_int32(std::string_view value);
bool locstring_source_language(int32_t key, std::optional<LanguageID>& language);

bool current_plain_control(Rml::Element* control, const ObjectWorkbenchViewState& state);
bool queue_received_string_edit(Rml::Element* control, const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend);
bool current_float_control(Rml::Element* control, const ObjectWorkbenchViewState& state);
bool queue_received_float_edit(Rml::Element* control, const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend);
bool current_comment_control(Rml::Element* control, const ObjectWorkbenchViewState& state);
bool queue_received_comment_edit(Rml::Element* control, const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend);
bool current_choice_control(Rml::Element* control, const ObjectWorkbenchViewState& state, bool option = false);
std::optional<uint32_t> current_integer_row(Rml::Element* control, const ObjectWorkbenchViewState& state);
void preview_precipitation_input(Rml::Element* control, ObjectWorkbenchViewState& state, const WorkspaceState& workspace);
bool commit_received_integer_input(Rml::Element* control, const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend, ShellController& shell);
bool queue_received_integer_edit(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, uint32_t index, int32_t expected, int32_t desired);
bool current_text_control(Rml::Element* control, const ObjectWorkbenchViewState& state);

void rebuild_workbench_surface(ObjectWorkbenchViewState& state, ObjectHandle object);

bool current_creature_class_choice(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace);
bool open_creature_class_combobox(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, const CreatureClassChoice& choice, ShellController& shell);
bool commit_creature_class_combobox(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend, ShellController& shell,
    const CommandContext& context, int32_t value);
bool open_object_details_locstring_source_combobox(
    Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, uint32_t row_index);
bool commit_object_details_locstring_source(Rml::ElementDocument* doc,
    ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context,
    int32_t desired);
bool sync_object_comments_panel(Rml::ElementDocument* doc,
    ObjectWorkbenchViewState& state, const WorkspaceState& workspace, bool force);
bool sync_object_locstring_panel(Rml::ElementDocument* doc,
    ObjectWorkbenchViewState& state, const WorkspaceState& workspace, bool force);

} // namespace nw::toolset
