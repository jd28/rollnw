#pragma once

#include "../kernel/Kernel.hpp"
#include "../resources/ResourceManager.hpp"
#include "../serialization/Gff.hpp"
#include "../serialization/component_propset_json.hpp"
#include "../util/error_context.hpp"
#include "../util/memory.hpp"
#include "Area.hpp"
#include "Creature.hpp"
#include "Door.hpp"
#include "Encounter.hpp"
#include "Module.hpp"
#include "ObjectBase.hpp"
#include "ObjectComponentSystem.hpp"
#include "ObjectHandle.hpp"
#include "Placeable.hpp"
#include "Player.hpp"
#include "Sound.hpp"
#include "Store.hpp"
#include "Trigger.hpp"
#include "Waypoint.hpp"

#include <absl/container/btree_map.h>
#include <nlohmann/json.hpp>

#include <limits>

namespace nw {

struct Area;
struct Creature;
struct Door;
struct Encounter;
struct Item;
struct Module;
struct ObjectBase;
struct Placeable;
struct Player;
struct Sound;
struct Store;
struct Trigger;
struct Waypoint;

// == ObjectArray =============================================================
// ============================================================================

struct ObjectArrayPayload {
    ObjectBase* obj = nullptr;
    uint32_t version;
    size_t next_free = std::numeric_limits<size_t>::max();
};

struct ObjectArrayInternal {
    ObjectArrayInternal(size_t chunk, nw::MemoryResource* allocator)
        : array(chunk, allocator)
    {
    }

    ChunkVector<ObjectArrayPayload> array;
    uint32_t free_list_head_ = std::numeric_limits<uint32_t>::max();
};

struct ObjectArray {

    ObjectArray(nw::MemoryResource* allocator);
    ~ObjectArray();

    /// Allocate an object
    ObjectBase* alloc(ObjectType type);

    /// Destroy an object
    bool destroy(ObjectHandle hndl);

    /// Gets an object if valid
    ObjectBase* get(ObjectHandle hndl) const;

    /// Resolves a live handle from a raw ObjectID when its slot holds `expected_type`.
    ObjectHandle find_handle(ObjectID id, ObjectType expected_type) const noexcept;

    /// Determines of object handle is valid
    bool valid(ObjectHandle obj) const;

    /// Number of live objects across every typed pool, including the module.
    [[nodiscard]] size_t size() const noexcept;

private:
    nw::MemoryResource* allocator_;
    Module* module_ = nullptr;

    ObjectArrayInternal object_array_;
    ObjectArrayInternal player_array_;

    // Members destruct in reverse declaration order. Creature/Player/
    // Placeable/Store (and Item itself, for nested containers) all release
    // Item references from their own destructor (Equips::destroy()/
    // Inventory::destroy() call nw::kernel::objects().destroy() on each
    // contained/equipped item) -- items_ must still be live when that runs,
    // so it's declared first here to destruct last.
    ObjectPool<Item> items_;
    ObjectPool<Area> areas_;
    ObjectPool<Creature> creatures_;
    ObjectPool<Door> doors_;
    ObjectPool<Encounter> encounters_;
    ObjectPool<Store> stores_;
    ObjectPool<Placeable> placeables_;
    ObjectPool<Player> players_;
    ObjectPool<Sound> sounds_;
    ObjectPool<Trigger> triggers_;
    ObjectPool<Waypoint> waypoints_;
};

struct ObjectManager : public kernel::Service {
    const static std::type_index type_index;
    ObjectManager(MemoryResource* scope);
    ObjectManager(const ObjectManager&) = delete;
    ObjectManager(ObjectManager&&) = delete;
    ObjectManager& operator=(const ObjectManager&) = delete;
    ObjectManager& operator=(ObjectManager&&) = delete;
    ~ObjectManager();

    /// Destroys a single object
    void destroy(ObjectHandle obj);

    /// Gets an object
    template <typename T>
    T* get(ObjectHandle obj);

    /// Gets an object
    ObjectBase* get_object_base(ObjectHandle obj) const;

    /// Resolves a live handle from a raw ObjectID when its slot holds `expected_type`.
    ObjectHandle find_handle(ObjectID id, ObjectType expected_type) const noexcept;

    /// Gets object by tag
    ObjectBase* get_by_tag(StringView tag, int nth = 0) const;

    /// Gets object by tag scoped to a single live area instance (by Area ObjectID).
    /// Returns nullptr for invalid area_id, negative nth, or no matching object in that area.
    ObjectBase* get_by_tag_in_area(ObjectID area_id, StringView tag, int nth = 0) const;

    /// Collects all live object handles matching `tag` inside `area_id`.
    /// Clears `out` before appending. Returns the number of handles found.
    size_t find_by_tag_in_area(ObjectID area_id, StringView tag, std::vector<ObjectHandle>& out) const;

    /// Loads an object from file system
    /// @note Player objects (BIC) loaded from the file system will be loaded as instances, all others as blueprints.
    template <typename T>
    T* load_file(const std::filesystem::path& archive);

    /// Loads an object from resource system
    template <typename T>
    T* load(Resref resref);

    /// Loads an object from gff isntance
    template <typename T>
    T* load_instance(const GffStruct& archive);

    /// Loads an object from json isntance
    template <typename T>
    T* load_instance(const nlohmann::json& archive);

    /// Loads an object from resource system
    Player* load_player(StringView cdkey, StringView resref);

    /// Logs service metrics
    nlohmann::json stats() const override;

    /// Gets native object component tables
    ObjectComponentSystem& components() noexcept { return components_; }
    const ObjectComponentSystem& components() const noexcept { return components_; }

    /// Creates a new object
    template <typename T>
    T* make();

    struct AreaLoadProfile {
        int64_t demand_ms = 0;
        int64_t deserialize_ms = 0;
        uint32_t creatures = 0;
        uint32_t doors = 0;
        uint32_t encounters = 0;
        uint32_t items = 0;
        uint32_t placeables = 0;
        uint32_t sounds = 0;
        uint32_t stores = 0;
        uint32_t triggers = 0;
        uint32_t waypoints = 0;
    };

    /// Creates an area object
    Area* make_area(Resref area, AreaLoadProfile* profile = nullptr);

    /// Creates a module object
    /// @warning: `nw::kernel::resman().load_module(...)` **must** be called before this.
    Module* make_module();

    /// Run instantiate callback
    bool run_instantiate_callback(ObjectBase* obj);

    /// Set destroy callback — called just before an object is freed
    void set_destroy_callback(void (*callback)(ObjectBase*));

    /// Determines of object handle is valid
    bool valid(ObjectHandle obj) const;

    /// Cold lifecycle metrics used by diagnostics and leak/soak tests.
    [[nodiscard]] size_t object_count() const noexcept { return objects_array_.size(); }
    [[nodiscard]] size_t tag_count() const noexcept { return object_tag_map_.size(); }

    ObjectComponentSystem components_;
    // Declared before objects_array_ so it destructs after: objects_array_'s
    // pools call ObjectManager::destroy() from their own objects'
    // destructors (Equips::destroy()/Inventory::destroy() on teardown),
    // which looks tags up here. Must still be live when that runs.
    absl::btree_multimap<InternedString, ObjectHandle> object_tag_map_;
    ObjectArray objects_array_;
    void (*destroy_callback_)(ObjectBase*) = nullptr;

    void initialize_new_object(ObjectBase* object);
};

inline ObjectType serial_id_to_obj_type(StringView id)
{
    if (string::icmp("UTC", id)) {
        return ObjectType::creature;
    } else if (string::icmp("UTD", id)) {
        return ObjectType::door;
    } else if (string::icmp("UTE", id)) {
        return ObjectType::encounter;
    } else if (string::icmp("UTI", id)) {
        return ObjectType::item;
    } else if (string::icmp("UTM", id)) {
        return ObjectType::store;
    } else if (string::icmp("UTP", id)) {
        return ObjectType::placeable;
    } else if (string::icmp("UTS", id)) {
        return ObjectType::sound;
    } else if (string::icmp("UTT", id)) {
        return ObjectType::trigger;
    } else if (string::icmp("UTW", id)) {
        return ObjectType::waypoint;
    } else if (string::icmp("BIC", id)) {
        return ObjectType::player;
    }

    return ObjectType::invalid;
}

template <typename T>
T* ObjectManager::get(ObjectHandle hndl)
{
    if constexpr (std::is_same_v<T, ObjectBase>) {
        return objects_array_.get(hndl);
    } else if constexpr (std::is_same_v<T, Creature>) {
        if (hndl.type != ObjectType::creature && hndl.type != ObjectType::player) {
            return nullptr;
        }
        return static_cast<T*>(objects_array_.get(hndl));
    } else {
        if (hndl.type != T::object_type) {
            return nullptr;
        }
        return static_cast<T*>(objects_array_.get(hndl));
    }
}

template <typename T>
T* ObjectManager::make()
{
    T* obj = static_cast<T*>(objects_array_.alloc(T::object_type));
    initialize_new_object(obj);
    return obj;
}

template <typename T>
T* ObjectManager::load_file(const std::filesystem::path& archive)
{
    if (!std::filesystem::exists(archive)) {
        LOG_F(ERROR, "file '{}' does not exist", archive);
        return nullptr;
    }

    T* obj = make<T>();
    ObjectType type;
    auto data = ResourceData::from_file(archive);
    bool good = false;

    if (string::startswith(data.bytes.string_view(), T::serial_id)) {
        Gff in{std::move(data)};
        if (in.valid()) {
            type = serial_id_to_obj_type(in.type());
            if (type == T::object_type) {
                if constexpr (!std::is_same_v<T, nw::Player>) {
                    good = deserialize(obj, in.toplevel(), SerializationProfile::blueprint);
                } else {
                    good = deserialize(obj, in.toplevel());
                }
            } else {
                LOG_F(ERROR, "serial id mismatch: expected '{}' got '{}'", T::serial_id, in.type());
            }
        }
    } else {
        try {
            nlohmann::json j = nlohmann::json::parse(data.bytes.string_view());
            String serial_id{T::serial_id};
            type = T::object_type;
            if (auto type_it = j.find("$type"); type_it != j.end()) {
                serial_id = type_it->get<String>();
                type = serial_id_to_obj_type(serial_id);
            }
            if (type == T::object_type) {
                if constexpr (std::is_same_v<T, nw::Player>) {
                    good = deserialize(obj, j);
                } else {
                    good = deserialize(obj, j, SerializationProfile::blueprint);
                }
            } else {
                LOG_F(ERROR, "serial id mismatch: expected '{}' got '{}'", T::serial_id, serial_id);
            }
        } catch (std::exception& e) {
            LOG_F(ERROR, "Failed to parse json file '{}' because {}", archive, e.what());
        }
    }

    if (!good) {
        destroy(obj->handle());
        LOG_F(ERROR, "failed to open file: '{}'", archive);
        return nullptr;
    }

    if (auto tag = obj->tag) {
        object_tag_map_.insert({tag, obj->handle()});
    }

    if (!obj->instantiate()) {
        LOG_F(ERROR, "Failed to instantiate object");
        destroy(obj->handle());
        obj = nullptr;
    }

    return obj;
}

template <typename T>
T* ObjectManager::load(Resref resref)
{
    ERRARE("[kernel/objects] loading object of type {} from blueprint '{}'", int(T::object_type), resref.view());
    ObjectType type;
    bool good = false;

    ResourceData data = kernel::resman().demand({resref, T::restype});
    if (data.bytes.size() == 0) {
        LOG_F(WARNING, "\n{}", get_error_context());
        LOG_F(WARNING, "[kernel/objects] failed to load blueprint from resman");
        return nullptr;
    }

    T* obj = make<T>();

    if (string::startswith(data.bytes.string_view(), T::serial_id)) {
        ERRARE("[kernel/objects] deserializing object from GFF");
        Gff in{std::move(data)};
        if (in.valid()) {
            good = deserialize(obj, in.toplevel(), SerializationProfile::blueprint);
        }
    } else {
        ERRARE("[kernel/objects] deserializing object from JSON");
        try {
            nlohmann::json j = nlohmann::json::parse(data.bytes.string_view());
            String serial_id{T::serial_id};
            type = T::object_type;
            if (auto type_it = j.find("$type"); type_it != j.end()) {
                serial_id = type_it->get<String>();
                type = serial_id_to_obj_type(serial_id);
            }
            if (type == T::object_type) {
                good = deserialize(obj, j, SerializationProfile::blueprint);
            } else {
                LOG_F(ERROR, "serial id mismatch: expected '{}' got '{}'", T::serial_id, serial_id);
            }
        } catch (std::exception& e) {
            LOG_F(ERROR, "{}", get_error_context());
            LOG_F(ERROR, "Failed to parse json file '{}' because {}", resref.view(), e.what());
        }
    }

    if (!good) {
        destroy(obj->handle());
        return nullptr;
    }

    // Loading by blueprint reference creates an instance. Its persistent
    // identity must not be copied from the blueprint document.
    obj->uuid = {};

    if (auto tag = obj->tag) {
        object_tag_map_.insert({tag, obj->handle()});
    }

    if (!obj->instantiate()) {
        LOG_F(ERROR, "Failed to instantiate object");
        destroy(obj->handle());
        obj = nullptr;
    }

    return obj;
}

template <typename T>
T* ObjectManager::load_instance(const GffStruct& archive)
{
    auto ob = make<T>();
    try {
        if (ob && deserialize(ob, archive, SerializationProfile::instance) && ob->instantiate()) {
            if (auto tag = ob->tag) {
                object_tag_map_.insert({tag, ob->handle()});
            }
            return ob;
        }
        LOG_F(WARNING, "Something dreadfully wrong.");
        if (ob) { destroy(ob->handle()); }
        return nullptr;
    } catch (...) {
        // Failed instantiation may already own inventory/equipment descendants.
        // Release the whole object before propagating to the area loader.
        if (ob) { destroy(ob->handle()); }
        throw;
    }
}

template <typename T>
T* ObjectManager::load_instance(const nlohmann::json& archive)
{
    auto ob = make<T>();
    try {
        bool good = false;
        if (ob) {
            if (archive.contains("$type")) {
                LOG_F(ERROR, "legacy '$type' object JSON is not supported for embedded instances");
            } else {
                auto result = object_from_component_propset_json(
                    ob, archive, &kernel::runtime(), SerializationProfile::instance);
                good = result && ob->instantiate();
                if (!result) {
                    LOG_F(ERROR, "component/propset JSON load failed for object type {}: {}",
                        int(result.object_type), result.error);
                }
            }
        }

        if (good) {
            if (auto tag = ob->tag) {
                object_tag_map_.insert({tag, ob->handle()});
            }
            return ob;
        }
        LOG_F(WARNING, "Something dreadfully wrong.");
        if (ob) { destroy(ob->handle()); }
        return nullptr;
    } catch (...) {
        // Failed instantiation may already own inventory/equipment descendants.
        // Release the whole object before propagating to the area loader.
        if (ob) { destroy(ob->handle()); }
        throw;
    }
}

} // namespace nw
