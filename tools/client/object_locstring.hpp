#pragma once

#include <nw/objects/ObjectText.hpp>

#include <optional>

namespace nw::toolset {

using nw::ObjectLocStringTarget;
using nw::ObjectTextStorage;

// Compatibility adapter: one selected UI field uses the shared native batch.
[[nodiscard]] std::optional<LocString> read_object_locstring(
    smalls::Runtime& runtime, const ObjectLocStringTarget& target,
    std::string* diagnostic = nullptr);

} // namespace nw::toolset
