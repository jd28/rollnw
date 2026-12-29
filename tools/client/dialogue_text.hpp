#pragma once

#include <string>
#include <string_view>

namespace nw::toolset {

// Register once per RmlUi initialization. Input is plain UTF-8, never markup.
void register_dialogue_text();
bool needs_dialogue_layout(std::string_view text);
std::string dialogue_text(std::string_view text);

} // namespace nw::toolset
