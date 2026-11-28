#pragma once

#include "browser_assets.hpp"

#include <nw/render/nwn/model_sources.hpp>

#include <absl/container/flat_hash_map.h>
#include <deque>

namespace nw::toolset {

enum class NwnModelAssetPhase { idle,
    loading,
    ready,
    failed };

// Owner-thread acquisition state. Names and decoded sources are owned; all
// cross-row edges are indices. No model, resource-service or container borrows.
// Discarding this state cancels discovery; already queued session transfers may
// finish. It neither publishes the registry nor acknowledges scene installation.
struct NwnModelAssets {
    static constexpr size_t absent = SIZE_MAX;
    struct Asset {
        std::string name;
        ResourceType::type type = ResourceType::invalid;
        uint64_t bytes = 0;
        size_t source = absent, parent = absent;
        uint8_t wanted = 0, processed = 0;
        bool read = false;
    };
    enum class WorkKind { model,
        mesh,
        texture };
    struct Work {
        WorkKind kind = WorkKind::model;
        size_t asset = absent, mesh = 0;
        std::string texture;
        std::array<ResourceType::type, 3> formats{};
        uint8_t count = 0, candidate = 0;
        bool allow_empty = false;
    };
    NwnModelAssetPhase phase = NwnModelAssetPhase::idle;
    std::string diagnostic;
    BrowserAssetIndex index;
    std::vector<Asset> assets;
    absl::flat_hash_map<std::pair<std::string, ResourceType::type>, size_t> lookup;
    std::vector<render::nwn::NwnModelSources> models;
    std::vector<render::nwn::NwnMaterialSources> materials;
    std::deque<size_t> unread, unqueued;
    std::deque<Work> work;
};

struct NwnModelRoot {
    std::string_view name;
    bool render = true; // False: CPU geometry/inheritance, including bitmap presence needed for topology; no materials/emitters.
};

bool begin_nwn_model_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex index, std::span<const NwnModelRoot> roots,
    NwnModelAssets& output, std::string& error);

// Required resolved MDL roots. Duplicates coalesce. All roots must be present
// before output changes or any requests are admitted. Empty batches are valid.
bool begin_nwn_model_assets(const BrowserSession& session, const ResourceManager& resources,
    std::span<const std::string_view> roots, NwnModelAssets& output, std::string& error);

// Continue an acquisition job with its existing catalog index. Consumes the
// index, validates its scope, and preserves output on failure just as above.
bool begin_nwn_model_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex index, std::span<const std::string_view> roots,
    NwnModelAssets& output, std::string& error);

// At most 128 resource/work pairs per call, yielding after a cooperative 2 ms
// budget or a full pending queue rotation without progress. Individual reads /
// decodes are non-preemptible. Followed by one <=128-key/256-MiB admission batch
// and final cycle validation. Never waits for network or invokes GPU.
// Missing optional edges use importer fallback; malformed MDLs, inheritance
// cycles, stale scope and IO errors fail. Ready means acquired, not installed.
NwnModelAssetPhase advance_nwn_model_assets(BrowserSession& session,
    const ResourceManager& resources, NwnModelAssets& state);

// Explicit consumer-safe publication only after readiness. Caller remains
// responsible for scene construction/source binding and applied acknowledgment.
bool publish_nwn_model_assets(BrowserSession& session, ResourceManager& resources,
    NwnModelAssets& state, std::string& error);

} // namespace nw::toolset
