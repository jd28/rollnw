#include "startup_models.hpp"

#include <nw/kernel/ModelCache.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/smalls/runtime.hpp>

namespace nw::toolset {

bool advance_startup_models(StartupModels& state, std::string& error)
{
    error.clear();
    try {
        const auto service = kernel::services().generation();
        auto& resources = kernel::resman();
        const auto generation = resources.generation();
        if (!resources.is_frozen()) {
            error = "Startup models require finalized resources";
            return false;
        }
        if (state.service_generation != service) {
            state = {service, generation, {}, 0};
            if (!kernel::runtime().profile_startup_models(state.names, error)) { return false; }
        } else if (state.resource_generation != generation) {
            state.resource_generation = generation;
            state.next = 0;
        }
        if (state.next == state.names.size()) { return true; }
        const std::string_view name = state.names[state.next++];
        if (!kernel::models().retain_models(std::span{&name, 1})) {
            error = "Cannot preload optional startup model: " + std::string{name};
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw::toolset
