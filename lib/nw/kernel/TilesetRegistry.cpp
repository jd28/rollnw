#include "TilesetRegistry.hpp"

#include "../resources/ResourceManager.hpp"
#include "../util/profile.hpp"

#include <nlohmann/json.hpp>

namespace nw::kernel {
const std::type_index TilesetRegistry::type_index{typeid(TilesetRegistry)};

TilesetRegistry::TilesetRegistry(MemoryResource* memory)
    : Service(memory)
{
}

void TilesetRegistry::initialize(ServiceInitTime time)
{
    NW_PROFILE_SCOPE_N("tilesets.initialize");

    if (time != ServiceInitTime::kernel_start && time != ServiceInitTime::module_post_load) {
        return;
    }

    // Tilesets are loaded on demand via get()/load(), or in bulk via load_all()
    // when enumerating available tilesets. Reset all_loaded_ so module_post_load
    // can discover module-provided .set files if load_all() is called later.
    all_loaded_ = false;
    metrics_.initialization_time = 0;
}

void TilesetRegistry::load_all()
{
    if (all_loaded_) { return; }
    NW_PROFILE_SCOPE_N("tilesets.load_all");

    LOG_F(INFO, "kernel: tileset registry loading all tilesets...");
    auto start = std::chrono::high_resolution_clock::now();

    {
        NW_PROFILE_SCOPE_N("tilesets.initialize.visit_sets");
        auto set_getter = [this](const Resource& res) {
            if (res.type != ResourceType::set) { return; }
            NW_PROFILE_SCOPE_N("tilesets.initialize.load_set");
            auto resref = res.resref.string();
            NW_PROFILE_TEXT(resref.data(), resref.size());
            load(res.resref.view());
        };

        resman().visit(set_getter);
    }

    all_loaded_ = true;
    auto elapsed = std::chrono::high_resolution_clock::now() - start;
    metrics_.initialization_time = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    LOG_F(INFO, "kernel: tileset registry tilesets loaded: {}", metrics_.tilesets_loaded);
    LOG_F(INFO, "kernel: tileset registry loaded ({}ms)", metrics_.initialization_time);
}

Tileset* TilesetRegistry::load(StringView resref)
{
    auto it = tileset_map_.find(resref);
    if (it != std::end(tileset_map_)) {
        return &it->second;
    }

    auto rd = resman().demand({Resref{resref}, ResourceType::set});
    Tileset tileset;
    std::string error;
    if (!decode_tilesets(std::span{&rd, 1}, std::span{&tileset, 1}, error)) {
        LOG_F(ERROR, "[tilesets] {}: {}.set", error, resref);
        return nullptr;
    }

    auto [inserted, was_inserted]
        = tileset_map_.emplace(String{resref}, std::move(tileset));
    if (!was_inserted) {
        return &inserted->second;
    }
    ++metrics_.tilesets_loaded;
    return &inserted->second;
}

Tileset* TilesetRegistry::get(StringView resref)
{
    auto it = tileset_map_.find(resref);
    if (it != std::end(tileset_map_)) {
        return &it->second;
    }

    return load(resref);
}

nlohmann::json TilesetRegistry::stats() const
{
    nlohmann::json j;
    j["tileset service"] = {
        {"total_registered", tileset_map_.size()}};
    return j;
}

} // namespace nw::kernel
