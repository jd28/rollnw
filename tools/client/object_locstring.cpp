#include "object_locstring.hpp"

namespace nw::toolset {

std::optional<LocString> read_object_locstring(smalls::Runtime& runtime,
    const ObjectLocStringTarget& target, std::string* diagnostic)
{
    LocString value;
    std::string error;
    if (!read_object_locstrings(runtime, {&target, 1}, {&value, 1}, error)) {
        if (diagnostic) { *diagnostic = std::move(error); }
        return std::nullopt;
    }
    if (diagnostic) { diagnostic->clear(); }
    return value;
}

} // namespace nw::toolset
