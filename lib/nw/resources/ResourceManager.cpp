#include "ResourceManager.hpp"

#include "ResourceManifest.hpp"
#include "StaticDirectory.hpp"
#include "StaticErf.hpp"
#include "StaticKey.hpp"
#include "StaticZip.hpp"

#include "../formats/palette_textures.hpp"
#include "../kernel/Strings.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/macros.hpp"
#include "../util/platform.hpp"
#include "../util/profile.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>

namespace fs = std::filesystem;
using namespace std::literals;

namespace nw {

const std::type_index ResourceManager::type_index{typeid(ResourceManager)};

inline Container* get_container(const LocatorVariant& var)
{
    if (std::holds_alternative<Container*>(var)) {
        return std::get<Container*>(var);
    } else {
        return std::get<unique_container>(var).get();
    }
}

inline unique_container make_unique_container(Container* c)
{
    ContainerDeleter del{c ? c->allocator() : nullptr};
    return unique_container{c, del};
}

String format_search_roots(const Vector<fs::path>& roots)
{
    if (roots.empty()) {
        return "<none>";
    }

    String result;
    for (size_t i = 0; i < roots.size(); ++i) {
        if (i != 0) {
            result += ", ";
        }
        result += roots[i].string();
    }
    return result;
}

struct ClientModuleLocation {
    fs::path directory;
    ModuleResourceFormat format = ModuleResourceFormat::invalid;
};

std::optional<ClientModuleLocation> client_module_location(const fs::path& path)
{
    if (!fs::is_directory(path)) {
        return std::nullopt;
    }

    const fs::path manifest_path = path / "rollnw.json";
    if (!fs::exists(manifest_path)) {
        return std::nullopt;
    }

    try {
        std::ifstream input{manifest_path};
        nlohmann::json manifest;
        input >> manifest;
        if (!manifest.is_object()
            || manifest.value("format", "") != "rollnw.module"
            || !manifest.contains("module")) {
            return std::nullopt;
        }

        const fs::path module_path = path / manifest.value("module", std::string{});
        if (fs::exists(module_path)) {
            const auto format = module_path.extension() == ".json"
                ? ModuleResourceFormat::native_json
                : ModuleResourceFormat::legacy_gff;
            return ClientModuleLocation{module_path.parent_path(), format};
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }

    return std::nullopt;
}

ResourceManager::ResourceManager(MemoryResource* scope, const ResourceManager* parent)
    : Service(scope)
    , parent_(parent)
    , module_{nullptr, ContainerDeleter{allocator()}}
{
}

void ResourceManager::initialize(kernel::ServiceInitTime time)
{
    NW_PROFILE_SCOPE_N("resman.initialize");

    if (time == kernel::ServiceInitTime::kernel_start || time == kernel::ServiceInitTime::module_pre_load) {
        LOG_F(INFO, "kernel: resource system initializing...");
        auto start = std::chrono::high_resolution_clock::now();

        {
            NW_PROFILE_SCOPE_N("resman.initialize.load_resource_manifest");
            const auto& package_directory = kernel::runtime().select_package_directory(
                *kernel::config().profile());
            const auto& options = kernel::config().options();
            ResourceManifestContext context{
                .install_root = kernel::config().install_path(),
                .user_root = kernel::config().user_path(),
                .version = kernel::config().version(),
                .language = kernel::strings().global_language(),
                .include_install = options.include_install,
                .include_user = options.include_user,
            };
            Vector<ResourceManifestContainer> containers;
            String diagnostic;
            if (!load_resource_manifest(package_directory, context,
                    containers, diagnostic)) {
                throw std::runtime_error(fmt::format(
                    "resman: unable to establish package resource policy: {}",
                    diagnostic));
            }
            for (const auto& container : containers) {
                if (container.precedence == ResourceManifestPrecedence::override) {
                    add_override_container(container.directory,
                        container.name, container.resource_type);
                } else {
                    add_base_container(container.directory,
                        container.name, container.resource_type);
                }
            }
        }
        {
            NW_PROFILE_SCOPE_N("resman.initialize.update_search");
            update_container_search();
        }
        {
            NW_PROFILE_SCOPE_N("resman.initialize.load_palette_textures");
            load_palette_textures();
        }

        auto elapsed = std::chrono::high_resolution_clock::now() - start;
        LOG_F(INFO, "kernel: resource system initialized ({}ms)",
            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());

        // module_pre_load adds containers but module_post_load (below) is the
        // only other point that rebuilds the registry, and HAKs/module
        // resources get mounted in between. Without this, anything that
        // queries resman between the two sees every resource as missing --
        // not stale, just not built yet -- and if that result gets cached
        // anywhere the false negative outlives the window. Build immediately
        // with whatever containers exist now; module_post_load rebuilds
        // again once HAKs are mounted.
        if (time == kernel::ServiceInitTime::module_pre_load) {
            if (frozen_) { unfreeze(); }
            build_registry();
        }
    }

    if (time == kernel::ServiceInitTime::kernel_start || time == kernel::ServiceInitTime::module_post_load) {
        LOG_F(INFO, "kernel: resource system building resource registry...");
        auto start = std::chrono::high_resolution_clock::now();
        if (frozen_) { unfreeze(); }
        build_registry();
        auto elapsed = std::chrono::high_resolution_clock::now() - start;
        LOG_F(INFO, "kernel: resource system resource registry built ({}ms)", std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
    }
}

bool ResourceManager::load_module(std::filesystem::path path)
{
    NW_PROFILE_SCOPE_N("resman.load_module");
    auto module_path = path.string();
    NW_PROFILE_TEXT(module_path.data(), module_path.size());

    LOG_F(INFO, "resman: loading module container: {}", path);

    unique_container next_module{nullptr, ContainerDeleter{allocator()}};
    ModuleResourceFormat next_format = ModuleResourceFormat::invalid;

    {
        NW_PROFILE_SCOPE_N("resman.load_module.resolve_container");
        const bool has_legacy_module = fs::is_directory(path) && fs::exists(path / "module.ifo");
        const bool has_native_module = fs::is_directory(path) && fs::exists(path / "module.ifo.json");
        if (has_legacy_module != has_native_module) {
            auto ptr = allocator()->allocate(sizeof(StaticDirectory), alignof(StaticDirectory));
            next_module = make_unique_container(new (ptr) StaticDirectory(path, allocator()));
            next_format = has_native_module
                ? ModuleResourceFormat::native_json
                : ModuleResourceFormat::legacy_gff;
        } else if (const auto location = client_module_location(path)) {
            auto ptr = allocator()->allocate(sizeof(StaticDirectory), alignof(StaticDirectory));
            next_module = make_unique_container(new (ptr) StaticDirectory(location->directory, allocator()));
            next_format = location->format;
        } else if (fs::exists(path)
            && (string::icmp(path_to_string(path.extension()), ".mod")
                || string::icmp(path_to_string(path.extension()), ".nwm"))) {
            auto ptr = allocator()->allocate(sizeof(StaticErf), alignof(StaticErf));
            next_module = make_unique_container(new (ptr) StaticErf(path, allocator()));
            next_format = ModuleResourceFormat::legacy_gff;
        } else if (fs::exists(path) && string::icmp(path_to_string(path.extension()), ".zip")) {
            auto ptr = allocator()->allocate(sizeof(StaticZip), alignof(StaticZip));
            next_module = make_unique_container(new (ptr) StaticZip(path, allocator()));
            next_format = ModuleResourceFormat::legacy_gff;
        }
    }

    if (!next_module || !next_module->valid() || next_format == ModuleResourceFormat::invalid) {
        LOG_F(ERROR, "Failed to load module at '{}'", path);
        return false;
    }

    module_ = std::move(next_module);
    module_format_ = next_format;
    module_path_ = std::move(path);
    {
        NW_PROFILE_SCOPE_N("resman.load_module.update_search");
        update_container_search();
    }
    return true;
}

bool ResourceManager::refresh_module_resources(String& error)
{
    error.clear();
    if (!frozen_ || !dynamic_cast<const StaticDirectory*>(module_.get())) {
        error = "Resource refresh requires a directory-backed module and a frozen registry";
        return false;
    }

    try {
        auto* memory = allocator()->allocate(sizeof(StaticDirectory), alignof(StaticDirectory));
        unique_container next_module{nullptr, ContainerDeleter{allocator()}};
        try {
            next_module = make_unique_container(new (memory) StaticDirectory(module_->path(), allocator()));
        } catch (...) {
            allocator()->deallocate(memory);
            throw;
        }
        if (!next_module->valid()) {
            error = "Failed to enumerate the module directory";
            return false;
        }

        ResourceRegistry next_registry;
        size_t size = 0;
        for (const auto& entry : search_) {
            const auto* container = get_container(entry.container);
            const auto count = container == module_.get() ? next_module->size() : container->size();
            if (count > std::numeric_limits<size_t>::max() - size) {
                error = "Resource registry size exceeds the platform range";
                return false;
            }
            size += count;
        }
        next_registry.reserve(size);
        for (const auto& entry : search_) {
            auto* container = get_container(entry.container);
            if (container == module_.get()) { container = next_module.get(); }
            container->visit([&](Resource resource, const ContainerKey* key) {
                next_registry.insert(resource, container, key);
            });
        }

        // All allocating work precedes publication. Search entries only borrow
        // containers; unchanged base/override/hak keys retain their lifetime.
        for (auto& entry : search_) {
            if (get_container(entry.container) == module_.get()) {
                entry.container = next_module.get();
            }
        }
        registry_ = std::move(next_registry);
        module_ = std::move(next_module);
        advance_generation();
        return true;
    } catch (const std::exception& ex) {
        error = fmt::format("Failed to refresh module resources: {}", ex.what());
        return false;
    }
}

const Container* ResourceManager::resource_container(Resource uri) const noexcept
{
    const auto* source = registry_.source(uri);
    return source || !parent_ ? source : parent_->resource_container(uri);
}

bool ResourceManager::resource_layers(std::span<const Resource> keys, std::span<ResourceLayer> output) const noexcept
{
    if (keys.size() != output.size()) { return false; }
    for (size_t i = 0; i < keys.size(); ++i) {
        output[i] = ResourceLayer::unknown;
        const auto* owner = this;
        const Container* winner = nullptr;
        while (owner && !(winner = owner->registry_.source(keys[i]))) {
            owner = owner->parent_;
        }
        if (!winner) { continue; }
        const auto contains = [winner](const auto& rows) {
            return std::ranges::any_of(rows, [winner](const auto& row) { return get_container(row.container) == winner; });
        };
        if (contains(owner->custom_)) {
            output[i] = ResourceLayer::custom;
        } else if (contains(owner->override_)) {
            output[i] = ResourceLayer::override;
        } else if (std::ranges::any_of(owner->module_haks_, [winner](const auto& row) { return row.get() == winner; })) {
            output[i] = ResourceLayer::module_dependency;
        } else if (owner->module_.get() == winner) {
            output[i] = ResourceLayer::module;
        } else if (contains(owner->game_)) {
            output[i] = ResourceLayer::base;
        }
    }
    return true;
}

bool ResourceManager::module_can_override(Resource uri) const noexcept
{
    if (!module_) { return false; }
    const auto* winner = resource_container(uri);
    for (const auto& entry : search_) {
        const auto* container = get_container(entry.container);
        if (container == module_.get()) { return true; }
        if (container == winner) { return false; }
    }
    return false;
}

size_t ResourceManager::load_module_haks(const Vector<String>& haks)
{
    Vector<fs::path> roots;
    roots.push_back(kernel::config().user_path() / "hak");
    return load_module_haks(haks, roots);
}

size_t ResourceManager::load_module_haks(const Vector<String>& haks, const Vector<fs::path>& roots)
{
    NW_PROFILE_SCOPE_N("resman.load_module_haks");
    NW_PROFILE_VALUE(haks.size());

    auto start = std::chrono::high_resolution_clock::now();

    size_t loaded = 0;
    for (const auto& h : haks) {
        bool found = false;
        for (const auto& root : roots) {
            if (auto* raw = resolve_container(root, h, allocator())) {
                auto container = make_unique_container(raw);
                if (container->valid()) {
                    module_haks_.push_back(std::move(container));
                    ++loaded;
                    found = true;
                    break;
                }
            }
        }

        if (!found) {
            LOG_F(WARNING, "resman: missing module hak '{}' (searched: {})",
                h, format_search_roots(roots));
        }
    }
    update_container_search();

    auto elapsed = std::chrono::high_resolution_clock::now() - start;
    LOG_F(INFO, "    ... loaded {} of {} module haks ({}ms)", loaded, haks.size(),
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
    return loaded;
}

nlohmann::json ResourceManager::stats() const
{
    nlohmann::json j;
    j["name"] = "resources service";
    j["total_static_assets"] = registry_.size();
    j["generation"] = generation_;
    return j;
}

Container* ResourceManager::module_container() const
{
    return module_.get();
}

void ResourceManager::unfreeze()
{
    // Deliberately does not clear registry_/base_twoda_registry_: a query
    // between unfreeze() and the next build_registry() must still see the
    // last-built (if now slightly stale) registry, not nothing. Clearing
    // eagerly here made every resource look transiently missing during that
    // window, and callers that cache a demand()/contains() result without
    // distinguishing "really absent" from "registry mid-rebuild" latched
    // that false negative permanently. build_registry() clears and rebuilds
    // from scratch, which is where stale/removed entries actually get
    // dropped.
    frozen_ = false;
    advance_generation();
}

void ResourceManager::unload_module()
{
    LOG_F(INFO, "resman: unloading module container: {}", module_path_);
    module_path_.clear();
    module_format_ = ModuleResourceFormat::invalid;
    module_haks_.clear();
    module_.reset();
    registry_.clear();
    base_twoda_registry_.clear();
    frozen_ = false;
    advance_generation();
    update_container_search();
    build_registry();
}

bool ResourceManager::add_base_container(const std::filesystem::path& path, const String& name,
    ResourceType::type restype)
{
    ENSURE_OR_RETURN_FALSE(!frozen_, "[resman] asset registry is already frozen: unable to add container '{}/{}'", path, name);

    auto container = make_unique_container(resolve_container(path, name, allocator()));
    ENSURE_OR_RETURN_FALSE(container && container->valid(), "[resman] attempting to add invalid base container '{}/{}'", path, name);
    ENSURE_OR_RETURN_FALSE(container->size() > 0, "[resman] attempting to add empty container '{}/{}'", path, name);

    for (auto& [cont, _] : search_) {
        auto c = get_container(cont);
        if (!c || c->path() == container->path()) {
            return false;
        }
    }

    game_.push_back(LocatorPayload{std::move(container), restype});
    update_container_search();

    return true;
}

bool ResourceManager::add_custom_container(Container* container, bool take_ownership, ResourceType::type restype)
{
    ENSURE_OR_RETURN_FALSE(container && container->valid(), "[resman] attempting to add invalid custom container");
    ENSURE_OR_RETURN_FALSE(!frozen_, "[resman] asset registry is already frozen: unable to add container '{}'", container->path());
    ENSURE_OR_RETURN_FALSE(container->size() > 0, "[resman] attempting to add empty container '{}'", container->path());

    for (auto& [cont, _] : search_) {
        auto c = get_container(cont);
        if (!c || c->path() == container->path()) {
            return false;
        }
    }

    if (take_ownership) {
        custom_.push_back(LocatorPayload{make_unique_container(container), restype});
    } else {
        custom_.push_back(LocatorPayload{container, restype});
    }

    update_container_search();

    return true;
}

bool ResourceManager::add_override_container(const std::filesystem::path& path, const String& name,
    ResourceType::type restype)
{
    ENSURE_OR_RETURN_FALSE(!frozen_, "[resman] asset registry is already frozen: unable to add container '{}/{}'", path, name);

    auto container = make_unique_container(resolve_container(path, name, allocator()));
    ENSURE_OR_RETURN_FALSE(container && container->valid(), "[resman] attempting to add invalid override container: '{}/{}'", path, name);
    ENSURE_OR_RETURN_FALSE(container->size() > 0, "[resman] attempting to add empty container '{}/{}'", path, name);

    for (auto& [cont, _] : search_) {
        auto c = get_container(cont);
        if (!c || c->path() == container->path()) {
            return false;
        }
    }

    override_.push_back(LocatorPayload{std::move(container), restype});
    update_container_search();

    return true;
}

void ResourceManager::build_registry()
{
    NW_PROFILE_SCOPE_N("resman.build_registry");

    ENSURE_OR_RETURN(!frozen_, "[resman] asset registry is already frozen");
    Container* current = nullptr;
    registry_.clear();
    base_twoda_registry_.clear();

    size_t sz = 0;
    {
        NW_PROFILE_SCOPE_N("resman.build_registry.count");
        for (auto& [cont, _] : search_) {
            current = get_container(cont);
            sz += current->size();
        }
    }

    {
        NW_PROFILE_SCOPE_N("resman.build_registry.reserve");
        registry_.reserve(sz);
    }

    // The registry will determine how assets stack..
    auto cb = [this, &current](Resource uri, const ContainerKey* key) {
        registry_.insert(uri, current, key);
    };

    {
        NW_PROFILE_SCOPE_N("resman.build_registry.visit");
        for (auto& [cont, _] : search_) {
            current = get_container(cont);
            current->visit(cb);
        }
    }

    // Preserve only the winning installed/base-layer 2DAs. The main registry
    // intentionally stores one winner; data-spec transforms need this lower
    // layer only when an overriding table lacks an entire column.
    auto base_twoda_cb = [this, &current](Resource uri, const ContainerKey* key) {
        if (uri.type == ResourceType::twoda) {
            base_twoda_registry_.insert(uri, current, key);
        }
    };
    for (auto& [cont, _] : game_) {
        current = get_container(cont);
        current->visit(base_twoda_cb);
    }

    frozen_ = true;
    advance_generation();
}

bool ResourceManager::contains(Resource uri) const noexcept
{
    return registry_.contains(uri);
}

ResourceData ResourceManager::demand(Resource uri) const
{
    // [TODO] Add dynamic registry lookup.
    auto result = registry_.demand(uri);
    if (parent_ && result.bytes.size() == 0) {
        result = parent_->demand(uri);
    }
    return result;
}

bool ResourceManager::read_resources(std::span<const Resource> keys, size_t max_bytes,
    std::span<ResourceData> output, String& error) const
{
    ERRARE("[resources] read batch={} output={} limit={}", keys.size(), output.size(), max_bytes);
    error.clear();
    try {
        require_with_context(keys.size() == output.size(), "Resource read batch capacity mismatch");
        std::vector<ResourceData> staged;
        staged.reserve(keys.size());
        size_t remaining = max_bytes;
        for (size_t i = 0; i < keys.size(); ++i) {
            const auto key = keys[i];
            ERRARE("[resources] batch={} resource='{}' type={} remaining={}", i, key.resref.view(), static_cast<uint32_t>(key.type), remaining);
            require_with_context(key.valid(), "Invalid resource read key");
            const auto* owner = this;
            while (owner && !owner->registry_.contains(key)) {
                owner = owner->parent_;
            }
            require_with_context(owner != nullptr, "Resource read key unavailable");
            auto data = owner->registry_.demand(key, remaining);
            require_with_context(data.name == key && data.bytes.size() && data.bytes.size() <= remaining, "Resource read failed or returned empty/invalid data");
            remaining -= data.bytes.size();
            staged.push_back(std::move(data));
        }
        std::move(staged.begin(), staged.end(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

ResourceData ResourceManager::demand_base_twoda(Resref resref) const
{
    auto result = base_twoda_registry_.demand(
        {resref, ResourceType::twoda});
    if (parent_ && result.bytes.size() == 0) {
        result = parent_->demand_base_twoda(resref);
    }
    return result;
}

ResourceData ResourceManager::demand_in_order(Resref resref, std::initializer_list<ResourceType::type> restypes) const
{
    ResourceData result;
    for (auto rt : restypes) {
        result = demand({resref, rt});
        if (result.bytes.size() > 0) { return result; }
    }
    return parent_ ? parent_->demand_in_order(resref, restypes) : ResourceData{};
}

ResourceData ResourceManager::demand_server_vault(StringView cdkey, StringView resref)
{
    ResourceData result;
    auto vault_path = kernel::config().user_path() / "servervault";
    if (!fs::exists(vault_path)) { return result; }

    vault_path /= cdkey;
    if (!fs::exists(vault_path)) { return result; }

    Resource res{resref, ResourceType::bic};
    vault_path /= res.filename();
    if (!fs::exists(vault_path)) { return result; }
    result = ResourceData::from_file(vault_path);

    return result;
}

void ResourceManager::visit(std::function<void(Resource)> visitor) const
{
    registry_.visit(std::move(visitor));
}

size_t ResourceManager::size() const
{
    return registry_.size();
}

void ResourceManager::load_palette_textures()
{
    // [TODO]: Fix all this with a image/texture cache at some point
    palette_textures_[plt_layer_skin] = std::make_unique<Image>(demand(Resource("pal_skin01"sv, ResourceType::tga)));
    palette_textures_[plt_layer_hair] = std::make_unique<Image>(demand(Resource("pal_hair01"sv, ResourceType::tga)));
    palette_textures_[plt_layer_metal1] = std::make_unique<Image>(demand(Resource("pal_armor01"sv, ResourceType::tga)));
    palette_textures_[plt_layer_metal2] = std::make_unique<Image>(demand(Resource("pal_armor02"sv, ResourceType::tga)));
    palette_textures_[plt_layer_cloth1] = std::make_unique<Image>(demand(Resource("pal_cloth01"sv, ResourceType::tga)));
    palette_textures_[plt_layer_cloth2] = std::make_unique<Image>(demand(Resource("pal_cloth01"sv, ResourceType::tga)));
    palette_textures_[plt_layer_leather1] = std::make_unique<Image>(demand(Resource("pal_leath01"sv, ResourceType::tga)));
    palette_textures_[plt_layer_leather2] = std::make_unique<Image>(demand(Resource("pal_leath01"sv, ResourceType::tga)));
    palette_textures_[plt_layer_tattoo1] = std::make_unique<Image>(demand(Resource("pal_tattoo01"sv, ResourceType::tga)));
    palette_textures_[plt_layer_tattoo2] = std::make_unique<Image>(demand(Resource("pal_tattoo01"sv, ResourceType::tga)));
}

Image* ResourceManager::palette_texture(PltLayer layer)
{
    if (palette_textures_[layer] && palette_textures_[layer]->valid()) {
        return palette_textures_[layer].get();
    }
    ResourceData data;
    data.name = Resource{"<plttex>"sv, ResourceType::tga};
    switch (layer) {
    default:
        return nullptr;
    case plt_layer_skin:
        data.bytes.append(pal_skin01_tga, pal_skin01_tga_len);
        break;
    case plt_layer_hair:
        data.bytes.append(pal_hair01_tga, pal_hair01_tga_len);
        break;
    case plt_layer_metal1:
        data.bytes.append(pal_armor01_tga, pal_armor01_tga_len);
        break;
    case plt_layer_metal2:
        data.bytes.append(pal_armor02_tga, pal_armor02_tga_len);
        break;
    case plt_layer_cloth1:
    case plt_layer_cloth2:
        data.bytes.append(pal_cloth01_tga, pal_cloth01_tga_len);
        break;
    case plt_layer_leather1:
    case plt_layer_leather2:
        data.bytes.append(pal_leath01_tga, pal_leath01_tga_len);
        break;
    case plt_layer_tattoo1:
    case plt_layer_tattoo2:
        data.bytes.append(pal_tattoo01_tga, pal_tattoo01_tga_len);
        break;
    }

    palette_textures_[layer] = std::make_unique<Image>(std::move(data));

    return palette_textures_[layer]->valid() ? palette_textures_[layer].get() : nullptr;
}

std::unique_ptr<Image> ResourceManager::texture(Resref resref) const
{
    auto data = demand_in_order(resref, {ResourceType::dds, ResourceType::tga});
    return data.bytes.size() > 0 ? std::make_unique<Image>(std::move(data)) : nullptr;
}

void ResourceManager::advance_generation()
{
    if (generation_ == std::numeric_limits<uint64_t>::max()) {
        LOG_F(FATAL, "resman: resource generation exhausted");
    }
    ++generation_;
}

void ResourceManager::update_container_search()
{
    search_.clear();

    auto push_container = [this](Container* c, ResourceType::type cat) {
        if (c && c->valid()) {
            search_.push_back(LocatorPayload(LocatorVariant(c), cat));
        }
    };

    for (auto& c : custom_) {
        push_container(get_container(c.container), c.restype);
    }

    for (auto& c : override_) {
        push_container(get_container(c.container), c.restype);
    }

    for (const auto& c : module_haks_) {
        push_container(c.get(), ResourceType::invalid);
    }

    push_container(module_.get(), ResourceType::invalid);

    for (auto& c : game_) {
        push_container(get_container(c.container), c.restype);
    }
}

} // namespace nw
