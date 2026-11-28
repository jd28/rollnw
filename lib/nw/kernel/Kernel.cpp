#include "Kernel.hpp"

#include "../objects/ObjectManager.hpp"
#include "../resources/ResourceManager.hpp"
#include "../rules/effects.hpp"
#include "../smalls/runtime.hpp"
#include "../util/profile.hpp"
#include "../util/string.hpp"
#include "EventSystem.hpp"
#include "FactionSystem.hpp"
#include "ModelCache.hpp"
#include "Rules.hpp"
#include "Strings.hpp"
#include "TilesetRegistry.hpp"
#include "TwoDACache.hpp"

#include <optional>
#include <stdexcept>

namespace nw::kernel {

namespace fs = std::filesystem;

namespace {

const char* service_name(const ServiceEntry& entry)
{
    if (entry.index == Strings::type_index) { return "strings"; }
    if (entry.index == ResourceManager::type_index) { return "resources"; }
    if (entry.index == smalls::Runtime::type_index) { return "smalls.runtime"; }
    if (entry.index == TwoDACache::type_index) { return "twoda.cache"; }
    if (entry.index == EffectSystem::type_index) { return "effects"; }
    if (entry.index == Rules::type_index) { return "rules"; }
    if (entry.index == ObjectManager::type_index) { return "objects"; }
    if (entry.index == EventSystem::type_index) { return "events"; }
    if (entry.index == ModelCache::type_index) { return "model_cache"; }
    if (entry.index == TilesetRegistry::type_index) { return "tilesets"; }
    if (entry.index == FactionSystem::type_index) { return "factions"; }
    return "unknown";
}

void report_module_load_progress(
    const ModuleLoadOptions& options, ModuleLoadProgressStage stage)
{
    if (options.progress.callback) {
        options.progress.callback(options.progress.user_data, stage);
    }
}

void profile_service_init(ServiceEntry& entry, ServiceInitTime time)
{
    NW_PROFILE_SCOPE_N("kernel.service.initialize");
    NW_PROFILE_TEXT_CSTR(service_name(entry));
    switch (time) {
    case ServiceInitTime::kernel_start:
        NW_PROFILE_TEXT_CSTR("kernel_start");
        break;
    case ServiceInitTime::module_pre_load:
        NW_PROFILE_TEXT_CSTR("module_pre_load");
        break;
    case ServiceInitTime::module_post_load:
        NW_PROFILE_TEXT_CSTR("module_post_load");
        break;
    case ServiceInitTime::module_post_instantiation:
        NW_PROFILE_TEXT_CSTR("module_post_instantiation");
        break;
    }
    entry.service->initialize(time);
}

Vector<fs::path> dependency_roots_or_default(const Vector<fs::path>& roots, const char* directory)
{
    if (!roots.empty()) {
        return roots;
    }

    Vector<fs::path> result;
    result.push_back(config().user_path() / directory);
    return result;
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

std::optional<fs::path> find_existing_path(const fs::path& path)
{
    std::error_code ec;
    if (fs::exists(path, ec)) {
        return path;
    }

    const fs::path parent = path.parent_path().empty() ? fs::path{"."} : path.parent_path();
    if (!fs::is_directory(parent, ec)) {
        return std::nullopt;
    }

    const auto filename = path.filename().string();
    fs::directory_iterator it{parent, ec};
    if (ec) {
        return std::nullopt;
    }

    for (const fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) {
            return std::nullopt;
        }
        if (string::icmp(it->path().filename().string(), filename)) {
            return it->path();
        }
    }

    return std::nullopt;
}

fs::path resolve_custom_tlk_path(const String& tlk, const Vector<fs::path>& roots)
{
    fs::path filename{tlk};
    if (filename.extension().empty()) {
        filename += ".tlk";
    }

    for (const auto& root : roots) {
        if (const auto candidate = find_existing_path(root / filename)) {
            return *candidate;
        }
    }

    return {};
}

} // namespace

// == Service =================================================================

Service::Service(MemoryResource* memory)
    : memory_{memory}
{
}

MemoryResource* Service::allocator() const noexcept
{
    return memory_;
}

Services::Services()
    : kernel_arena_(MB(512))
    , kernel_scope_(&kernel_arena_)
{
}

void Services::set_module_loading(bool value)
{
    module_loading_ = value;
}

void Services::create(ServiceMode mode)
{
    if (services_created_) {
        if (mode != mode_) {
            throw std::logic_error("kernel: services already created for a different mode");
        }
        return;
    }

    mode_ = mode;
    if (mode_ == ServiceMode::game) {
        const auto& selected_profile = config().profile();
        if (!selected_profile) {
            throw std::runtime_error(
                "game services require an explicitly selected runtime profile");
        }
    }

    // Load all the default services.
    load_services();
    if (mode_ == ServiceMode::game) {
        const auto& stdlib_path = config().options().stdlib_path;
        runtime().add_module_path(stdlib_path / "core");
        runtime().add_module_path(stdlib_path / *config().profile());
    }
    CHECK_F(generation_ != UINT64_MAX, "kernel: service generation overflow");
    ++generation_;
    services_created_ = true;
}

void Services::start(ServiceMode mode)
{
    NW_PROFILE_SCOPE_N("kernel.services.start");

    if (serices_started_) {
        if (mode != mode_) {
            throw std::logic_error("kernel: services already started for a different mode");
        }
        return;
    }

    LOG_F(INFO, "kernel: starting kernel services");

    {
        NW_PROFILE_SCOPE_N("kernel.services.create");
        create(mode);
    }

    if (!module_loading_) {
        NW_PROFILE_SCOPE_N("kernel.services.init.kernel_start");
        for (auto& entry : services_) {
            if (!entry.service) { break; }
            if (mode_ == ServiceMode::language
                && entry.index != smalls::Runtime::type_index) {
                continue;
            }
            profile_service_init(entry, ServiceInitTime::kernel_start);
        }
    }

    serices_started_ = true;
}

ServiceMode Services::mode() const noexcept
{
    return mode_;
}

void Services::initialize(ServiceInitTime time)
{
    for (auto& entry : services_) {
        if (!entry.service) { break; }
        profile_service_init(entry, time);
    }
}

void Services::shutdown()
{
    if (!serices_started_ && !services_created_) { return; }
    LOG_F(INFO, "kernel: shutting down kernel services");

    // kernel_scope_.reset() runs each service's destructor via its finalizer
    // (LIFO, i.e. dependents destruct before what they depend on). A
    // destructor may itself look up another still-live service (e.g. a
    // Creature's destructor looking up ObjectManager to release something it
    // owns) -- that only works if services_ (the lookup table) is still
    // intact while this runs. Clear it only after, not before.
    kernel_scope_.reset();
    services_ = std::array<ServiceEntry, 32>{};
    services_count_ = 0;
    effects_ = nullptr;
    objects_ = nullptr;
    resman_ = nullptr;
    runtime_ = nullptr;
    serices_started_ = false;
    services_created_ = false;
    module_loaded_ = false;
    module_loading_ = false;
    mode_ = ServiceMode::game;
}

uint64_t Services::generation() const noexcept
{
    return generation_;
}

void Services::load_services()
{
    // The ordering here is important.  Pretty much everything depends on strings and resman
    add<Strings>();
    resman_ = add<ResourceManager>();
    runtime_ = add<smalls::Runtime>();
    if (mode_ == ServiceMode::language) {
        return;
    }
    add<TwoDACache>();
    effects_ = add<EffectSystem>();
    add<Rules>();
    objects_ = add<ObjectManager>();
    add<EventSystem>();
    add<ModelCache>();
    add<TilesetRegistry>();
    add<FactionSystem>();
}

Config& config()
{
    static Config s_config;
    return s_config;
}

EffectSystem& effects()
{
    auto res = services().effects_;
    if (!res) {
        res = services().get_mut<EffectSystem>();
        if (!res) {
            throw std::runtime_error("kernel: unable to effects service");
        }
    }
    return *res;
}

ObjectManager& objects()
{
    auto res = services().objects_;
    if (!res) {
        res = services().get_mut<ObjectManager>();
        if (!res) {
            throw std::runtime_error("kernel: unable to load object service");
        }
    }
    return *res;
}

ResourceManager& resman()
{
    auto res = services().resman_;
    if (!res) {
        res = services().get_mut<ResourceManager>();
        if (!res) {
            throw std::runtime_error("kernel: unable to load resources service");
        }
    }
    return *res;
}

smalls::Runtime& runtime()
{
    auto res = services().runtime_;
    if (!res) {
        res = services().get_mut<smalls::Runtime>();
        if (!res) {
            throw std::runtime_error("kernel: unable to load resources service");
        }
    }
    return *res;
}

Services& services()
{
    static Services s_services;
    return s_services;
}

ModuleLoadOptions module_load_options_for_project(const fs::path& project_dir)
{
    ModuleLoadOptions result;
    result.hak_roots.push_back(project_dir / "hak");
    result.hak_roots.push_back(config().user_path() / "hak");
    result.tlk_roots.push_back(project_dir / "tlk");
    result.tlk_roots.push_back(config().user_path() / "tlk");
    return result;
}

Module* load_module(const std::filesystem::path& path, bool instantiate, const ModuleLoadOptions& options)
{
    NW_PROFILE_SCOPE_N("kernel.load_module");
    auto load_path = path.string();
    NW_PROFILE_TEXT(load_path.data(), load_path.size());

    report_module_load_progress(
        options, ModuleLoadProgressStage::reset_services);
    if (services().serices_started_) {
        NW_PROFILE_SCOPE_N("kernel.load_module.pre_start_shutdown");
        services().shutdown();
        services().module_loaded_ = false;
    }

    services().module_loading_ = true;

    auto start = std::chrono::high_resolution_clock::now();
    {
        NW_PROFILE_SCOPE_N("kernel.load_module.start_services");
        services().start();
    }

    {
        NW_PROFILE_SCOPE_N("kernel.load_module.init.module_pre_load");
        report_module_load_progress(options, ModuleLoadProgressStage::initialize_services);
        services().initialize(ServiceInitTime::module_pre_load);
    }

    {
        NW_PROFILE_SCOPE_N("kernel.load_module.resman_load_module");
        report_module_load_progress(
            options, ModuleLoadProgressStage::load_module_resource);
        if (!resman().load_module(path)) {
            services().module_loading_ = false;
            services().module_loaded_ = false;
            services().shutdown();
            services().start();
            return nullptr;
        }
    }

    if (options.require_native_module && resman().module_format() != ModuleResourceFormat::native_json) {
        LOG_F(ERROR, "kernel: native JSON module required; import the legacy module before starting the server");
        services().module_loading_ = false;
        services().module_loaded_ = false;
        services().shutdown();
        services().start();
        return nullptr;
    }

    Module* mod = nullptr;
    {
        NW_PROFILE_SCOPE_N("kernel.load_module.make_module");
        mod = objects().make_module();
    }
    if (!mod) {
        services().module_loading_ = false;
        services().module_loaded_ = false;
        services().shutdown();
        services().start();
        return nullptr;
    }

    if (mod->haks.size()) {
        NW_PROFILE_SCOPE_N("kernel.load_module.load_haks");
        report_module_load_progress(
            options, ModuleLoadProgressStage::load_dependencies);
        const auto hak_roots = dependency_roots_or_default(options.hak_roots, "hak");
        const auto loaded = nw::kernel::resman().load_module_haks(mod->haks, hak_roots);
        if (options.require_dependencies && loaded != mod->haks.size()) {
            LOG_F(ERROR, "kernel: failed to load required module HAKs");
            services().shutdown();
            services().start();
            return nullptr;
        }
    }

    if (mod->tlk.size()) {
        NW_PROFILE_SCOPE_N("kernel.load_module.load_custom_tlk");
        report_module_load_progress(
            options, ModuleLoadProgressStage::load_dependencies);
        const auto tlk_roots = dependency_roots_or_default(options.tlk_roots, "tlk");
        const auto tlk_path = resolve_custom_tlk_path(mod->tlk, tlk_roots);
        const bool loaded = !tlk_path.empty() && nw::kernel::strings().load_custom_tlk(tlk_path);
        if (options.require_dependencies && !loaded) {
            LOG_F(ERROR, "kernel: failed to load required custom tlk '{}'", mod->tlk);
            services().shutdown();
            services().start();
            return nullptr;
        }
        if (tlk_path.empty()) {
            LOG_F(WARNING, "kernel: missing custom tlk '{}' (searched: {})",
                mod->tlk, format_search_roots(tlk_roots));
        }
    }

    {
        NW_PROFILE_SCOPE_N("kernel.load_module.init.module_post_load");
        report_module_load_progress(options, ModuleLoadProgressStage::initialize_services);
        services().initialize(ServiceInitTime::module_post_load);
    }

    if (instantiate) {
        NW_PROFILE_SCOPE_N("kernel.load_module.instantiate");
        report_module_load_progress(
            options, ModuleLoadProgressStage::instantiate_module);
        if (mod && !mod->instantiate()) {
            services().module_loading_ = false;
            services().module_loaded_ = false;
            services().shutdown();
            services().start();
            return nullptr;
        }

        {
            NW_PROFILE_SCOPE_N("kernel.load_module.init.module_post_instantiation");
            report_module_load_progress(options, ModuleLoadProgressStage::initialize_services);
            services().initialize(ServiceInitTime::module_post_instantiation);
        }
    }

    services().module_loaded_ = true;
    services().module_loading_ = false;
    report_module_load_progress(
        options, ModuleLoadProgressStage::complete);

    auto elapsed = std::chrono::high_resolution_clock::now() - start;
    auto count = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    LOG_F(INFO, "kernel: loaded module '{}' in {}ms", mod ? strings().get(mod->name) : "???", count);
    return mod;
}

nlohmann::json stats()
{
    nlohmann::json j;
    j["kernel_memory"] = {
        {"kernel_memory_used", services().kernel_arena_.used()},
        {"kernel_memory_allocated", services().kernel_arena_.capacity()},
        {"kernel_services", nlohmann::json::array()},
    };

    for (auto& s : services().services_) {
        if (!s.service) { break; }
        j["kernel_services"].push_back(s.service->stats());
    }
    return j;
}

void unload_module()
{
    // Module (like every other live object) is destructed by
    // ObjectArray::~ObjectArray() when shutdown() below resets kernel_scope_
    // and that cascades into ~ObjectManager(). No explicit call needed here.
    services().shutdown();
    services().module_loaded_ = false;
    services().start();
}

} // namespace nw::kernel
