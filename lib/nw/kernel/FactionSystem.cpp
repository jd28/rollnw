#include "FactionSystem.hpp"

#include "../resources/ResourceManager.hpp"
#include "../serialization/Gff.hpp"
#include "../util/error_context.hpp"

#include <nlohmann/json.hpp>

#include <limits>
#include <stdexcept>

using namespace std::literals;

namespace nw::kernel {

const std::type_index FactionSystem::type_index{typeid(FactionSystem)};

FactionSystem::FactionSystem(MemoryResource* scope)
    : Service(scope)
{
}

void FactionSystem::initialize(ServiceInitTime time)
{
    // A resource-only environment has no module-authored faction table yet.
    if (time != ServiceInitTime::module_post_load || !resman().module_container()) { return; }
    const Resource key{"repute"sv, ResourceType::fac};
    ResourceLayer layer = ResourceLayer::unknown;
    (void)resman().resource_layers(std::span{&key, 1}, std::span{&layer, 1});
    auto rd = resman().demand(key);
    const bool native = resman().module_format() == ModuleResourceFormat::native_json;
    ERRARE("[kernel/factions] resource='repute.fac' layer={} native={} bytes={}",
        static_cast<uint32_t>(layer), native, rd.bytes.size());
    try {
        require_with_context(rd.bytes.size() != 0, "Unable to load faction resource");
        std::unique_ptr<Faction> next;
        if (!native) {
            next = std::make_unique<Faction>(std::move(rd));
        } else if (rd.bytes.string_view().starts_with("FAC V3.2")) {
            require_with_context(layer == ResourceLayer::module_dependency || layer == ResourceLayer::base,
                "Native JSON faction resource required; legacy GFF is allowed only from installed HAK/base resources");
            Gff archive{std::move(rd)};
            require_with_context(archive.valid(), "Invalid installed faction GFF resource");
            next = std::make_unique<Faction>(archive);
        } else {
            const auto archive = nlohmann::json::parse(rd.bytes.string_view());
            require_with_context(archive.at("$type") == "FAC" && archive.at("$version") == Faction::json_archive_version,
                "Unsupported native faction format");
            require_with_context(archive.at("factions").is_array() && archive.at("reputations").is_array(),
                "Native faction factions and reputations must be arrays");
            next = std::make_unique<Faction>(archive);
        }
        std::sort(next->reputations.begin(), next->reputations.end());
        absl::flat_hash_map<String, uint32_t> names;
        names.reserve(next->factions.size());
        for (uint32_t i = 0; i < next->factions.size(); ++i) {
            names.emplace(next->factions[i].name, i);
        }
        factions_ = std::move(next);
        name_id_map_ = std::move(names);
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}

Vector<String> FactionSystem::all() const
{
    Vector<String> result;
    if (!factions_) { return result; }

    for (auto& fac : factions_->factions) {
        result.push_back(fac.name);
    }
    return result;
}

size_t FactionSystem::count() const
{
    return factions_ ? factions_->factions.size() : 0;
}

uint32_t FactionSystem::faction_id(StringView name) const
{
    if (!factions_) { return std::numeric_limits<uint32_t>::max(); }

    auto it = name_id_map_.find(name);
    if (it == std::end(name_id_map_)) {
        return std::numeric_limits<uint32_t>::max();
    }
    return it->second;
}

Reputation FactionSystem::locate(uint32_t faction1, uint32_t faction2) const
{
    Reputation result;
    if (!factions_) { return result; }

    Reputation needle{faction1, faction2, 0};
    auto it = std::lower_bound(std::begin(factions_->reputations), std::end(factions_->reputations), needle);
    if (it == std::end(factions_->reputations)) {
        return result;
    }
    if (it->faction_1 == faction1 && it->faction_2 == faction2) {
        return *it;
    }
    return result;
}

StringView FactionSystem::name(uint32_t id) const
{
    if (!factions_ || id >= factions_->factions.size()) { return {}; }
    return factions_->factions[id].name;
}

uint32_t FactionSystem::reputation(uint32_t faction1, uint32_t faction2) const
{
    if (!factions_) { return 0; }
    auto rep = locate(faction1, faction2);
    return rep.reputation;
}

nlohmann::json FactionSystem::stats() const
{
    nlohmann::json j;
    j["faction system"] = {};
    return j;
}

} // nw::kernel
