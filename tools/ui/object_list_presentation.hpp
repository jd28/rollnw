#pragma once

#include "ui_v1.hpp"

#include <nw/objects/ObjectList.hpp>

namespace nw::toolset {

struct ObjectListPresentation {
    ObjectListSelection selection;
    uint32_t total = 0;
    std::vector<UiListItem> items;
};

// Exact page batch -> existing list rows. Store keys are full server handles;
// value keys are absolute source indices scoped by selection and view sequence.
// No native lookup, host mutation or script callbacks. Caller installs only at
// its matching sequence and routes selection through server admission; these
// keys must never reach native edit handlers. Invalid batches preserve output.
bool build_object_list_presentations(std::span<const ObjectListPage> input,
    std::span<ObjectListPresentation> output, std::string& error);

} // namespace nw::toolset
