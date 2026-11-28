#pragma once

#include "../config.hpp"
#include "../util/memory.hpp"
#include "Config.hpp"

#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <typeindex>

namespace nw {

// Forward decls
struct Module;
struct EffectSystem;
struct ObjectManager;
struct ResourceManager;

namespace smalls {
struct Runtime;
}

namespace kernel {

enum struct ModuleLoadProgressStage : uint8_t {
    reset_services,
    load_module_resource,
    load_dependencies,
    initialize_services,
    instantiate_module,
    complete,
};

using ModuleLoadProgressCallback = void (*)(
    void* user_data, ModuleLoadProgressStage stage);

// Synchronous, borrowed callback protocol. The caller owns user_data for the
// complete load call; the kernel stores neither pointer after load_module.
struct ModuleLoadProgressSink {
    ModuleLoadProgressCallback callback = nullptr;
    void* user_data = nullptr;
};

struct ModuleLoadOptions {
    Vector<std::filesystem::path> hak_roots;
    Vector<std::filesystem::path> tlk_roots;
    ModuleLoadProgressSink progress;
    // Fail before initializing rules/objects if a declared HAK or TLK cannot load.
    bool require_dependencies = false;
    // Reject legacy module containers before deserialization; import keeps the default.
    bool require_native_module = false;
};

/// Guides services on load order.
enum struct ServiceInitTime {
    /// Immediately after the kernel is started with ``nw::kernel::start()``.
    /// @note example: The resource manager loading base game resources.
    kernel_start,

    /// Before module is constructed and assets, i.e. haks/tlks, have been loaded.
    /// @note example: Initializing the object system, since the module itself, must be
    /// constructed via that system.
    module_pre_load,

    /// After module assets have been loaded, i.e. haks, tlk. but before any areas have been loaded
    /// @note example: The rules system needs to be initialized here that will effect all other objects,
    /// creatures, etc, when constructed during module instantiation
    module_post_load,

    /// After the module has been instantiated, i.e. all areas have been constructed.
    /// @note example:
    module_post_instantiation,
};

enum struct ServiceMode {
    game,
    language,
};

/// Abstract base class of all services
struct Service {
    Service(MemoryResource* memory_);
    virtual ~Service() { };

    /// Gets the memory allocator for the servce
    MemoryResource* allocator() const noexcept;

    /// Initializes a service
    /// @note Every service will be called with as many values as exist in ``ServiceInitTime``.
    /// it's up to the service itself to filter/ignore what's not relevant to them.
    virtual void initialize(ServiceInitTime /*time*/){};

    /// Log service stats, if the service wants.
    virtual nlohmann::json stats() const = 0;

private:
    MemoryResource* memory_ = nullptr;
};

struct ServiceEntry {
    std::type_index index = typeid(int);
    Service* service = nullptr;
};

struct Services {
    Services();

    /// Sets that a module is loading.
    void set_module_loading(bool value);

    /// Creates services for the selected process mode.
    void create(ServiceMode mode = ServiceMode::game);

    /// Initializes services for the selected process mode.
    void start(ServiceMode mode = ServiceMode::game);

    /// Runs one existing initialization phase in service dependency order.
    void initialize(ServiceInitTime time);

    /// Shutsdown kernel services
    void shutdown();

    /// Gets the generation of the current service set. Zero means services
    /// have not been created yet.
    [[nodiscard]] uint64_t generation() const noexcept;

    /// Gets the selected process service mode.
    [[nodiscard]] ServiceMode mode() const noexcept;

    /// Adds a service
    template <typename T>
    T* add();

    /// Gets a service
    template <typename T>
    const T* get() const;

    /// Gets a service as non-const
    template <typename T>
    T* get_mut();

    friend EffectSystem& effects();
    friend GlobalMemory* global_allocator();
    friend Module* load_module(const std::filesystem::path& path, bool instantiate, const ModuleLoadOptions& options);
    friend ObjectManager& objects();
    friend ResourceManager& resman();
    friend smalls::Runtime& runtime();
    friend nlohmann::json stats();
    friend void unload_module();

private:
    std::array<ServiceEntry, 32> services_;
    size_t services_count_ = 0;
    EffectSystem* effects_ = nullptr;
    ObjectManager* objects_ = nullptr;
    ResourceManager* resman_ = nullptr;
    smalls::Runtime* runtime_ = nullptr;
    GlobalMemory global_alloc_;
    MemoryArena kernel_arena_;
    MemoryScope kernel_scope_;
    bool services_created_ = false;
    bool serices_started_ = false;
    bool module_loaded_ = false;
    bool module_loading_ = false;
    ServiceMode mode_ = ServiceMode::game;
    uint64_t generation_ = 0;

    void load_services();
};

template <typename T>
T* Services::add()
{
    T* service = get_mut<T>();
    if (!service) {
        service = kernel_scope_.alloc_obj<T>(&kernel_scope_);
        CHECK_F(services_count_ < 32, "Only 32 total services are allowed");
        services_[services_count_] = ServiceEntry{T::type_index, service};
        ++services_count_;
    }
    return service;
}

template <typename T>
const T* Services::get() const
{
    for (auto& s : services_) {
        if (!s.service) { break; }
        if (s.index == T::type_index) {
            return static_cast<const T*>(s.service);
        }
    }
    return nullptr;
}

template <typename T>
T* Services::get_mut()
{
    for (auto& s : services_) {
        if (!s.service) { break; }
        if (s.index == T::type_index) {
            return static_cast<T*>(s.service);
        }
    }
    return nullptr;
}

/// Gets configuration options
[[nodiscard]] Config& config();

/// Gets effect system
EffectSystem& effects();

/// Gets object manager
[[nodiscard]] ObjectManager& objects();

/// Gets Resource Manager
[[nodiscard]] ResourceManager& resman();

/// Gets script runtime
[[nodiscard]] smalls::Runtime& runtime();

/// Gets services
[[nodiscard]] Services& services();

/// Builds module dependency roots for a rollnw project directory.
[[nodiscard]] ModuleLoadOptions module_load_options_for_project(const std::filesystem::path& project_dir);

/// Loads a module
/// If instantiate is false, no areas are loaded and Service::initialize at ``module_post_instantiation``
/// is not called.
[[nodiscard]] Module* load_module(const std::filesystem::path& path,
    bool instantiate = true,
    const ModuleLoadOptions& options = {});

/// Logs service stats
nlohmann::json stats();

/// Unloads currently active module
void unload_module();

} // namespace kernel
} // namespace nw
