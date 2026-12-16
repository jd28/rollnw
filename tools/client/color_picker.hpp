#pragma once

#include <nw/objects/ObjectHandle.hpp>

#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Rml {
class ElementDocument;
class Event;
}

namespace nw::toolset {

struct CommandContext;
struct ObjectWorkbenchViewState;
class ShellController;
class ToolsetBackend;
class WorkspaceState;

// The active inspector owns one draft. Keep the continuous HSV coordinates
// during a drag, including hue on gray and saturation on the black edge.
struct ColorPicker {
    int32_t original = 0;
    int32_t value = 0;
    glm::vec3 hsv{};
    enum class Drag { none,
        saturation_value,
        hue } drag = Drag::none;
    bool valid = true;
};

struct AreaColorPicker {
    ObjectHandle area{};
    uint64_t publication = 0;
    uint32_t row = 0;
    uint32_t field = 0;
    ColorPicker draft;
    uint32_t liquid = 0; // Nonzero only for a selected, explicitly styled lake.
    bool apply_liquid = false;
};

std::string color_hex(int32_t color);
std::optional<int32_t> parse_color_hex(std::string_view text);
void open_liquid_color_picker(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    ObjectHandle area, uint32_t word, uint32_t rgb);
uint32_t liquid_picker_word(const AreaColorPicker& picker);
void close_area_color_picker(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state);
void sync_area_color_picker(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state, const WorkspaceState& workspace);
void process_area_color_event(Rml::Event& event, ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context);

} // namespace nw::toolset
