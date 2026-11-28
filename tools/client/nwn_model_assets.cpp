#include "nwn_model_assets.hpp"

#include <nw/render/nwn/model_loader.hpp>
#include <nw/resources/ResourceManager.hpp>

#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace nw::toolset {
namespace {
constexpr uint8_t inheritance = 1, geometry = 2, emitters = 4, cpu_geometry = 8;
using Graph = NwnModelAssets;
using Type = ResourceType;
using Phase = NwnModelAssetPhase;

void require(bool value, const std::string& error)
{
    if (!value) { throw std::runtime_error(std::string{error}); }
}

// Context borrows are restricted to one call. Persisted data is all owned/indexed.
struct Discovery {
    const BrowserSession& session;
    const ResourceManager& resources;
    Graph& graph;

    Resource key(std::string_view name, Type::type type) const
    {
        require(!name.empty() && name.size() <= Resref::maximum_size,
            "Invalid model asset name");
        return Resource{name, type};
    }

    bool present(std::string_view name, Type::type type) const
    {
        if (name.empty()) { return false; }
        const auto resource = key(name, type);
        BrowserAssetLocation location;
        std::string error;
        require(locate_browser_assets(session, resources, graph.index,
                    std::span{&resource, 1}, std::span{&location, 1}, error),
            error);
        return location.available;
    }

    size_t acquire(std::string_view name, Type::type type, uint8_t roles = 0)
    {
        if (!present(name, type)) { return Graph::absent; }
        const auto resource = key(name, type);
        const auto identity = std::pair{std::string{resource.resref.view()}, type};
        const auto [found, inserted] = graph.lookup.try_emplace(identity, graph.assets.size());
        const size_t index = found->second;
        if (inserted) {
            graph.assets.push_back({.name = identity.first, .type = type});
            graph.unread.push_back(index);
            graph.unqueued.push_back(index);
        }
        if ((graph.assets[index].wanted | roles) != graph.assets[index].wanted) {
            graph.assets[index].wanted |= roles;
            graph.work.push_back({.kind = Graph::WorkKind::model, .asset = index});
        }
        return index;
    }

    void texture(std::string_view name, std::initializer_list<Type::type> formats, bool allow_empty = false)
    {
        if (name.empty()) { return; }
        Graph::Work work{.kind = Graph::WorkKind::texture, .texture = std::string{name}, .count = static_cast<uint8_t>(formats.size()), .allow_empty = allow_empty};
        std::ranges::copy(formats, work.formats.begin());
        graph.work.push_back(std::move(work));
    }

    bool model(size_t index)
    {
        const auto asset = graph.assets[index];
        if (!asset.read) { return false; }
        const auto roles = asset.wanted & ~asset.processed;
        const auto& source = graph.models[asset.source];
        if (roles & inheritance) {
            const auto parent = acquire(source.supermodel, Type::mdl, inheritance);
            graph.assets[index].parent = parent;
        }
        if (roles & geometry) {
            for (size_t i = 0; i < source.meshes.size(); ++i) {
                graph.work.push_back({.kind = Graph::WorkKind::mesh, .asset = index, .mesh = i});
            }
        }
        if ((roles & cpu_geometry) && !(asset.wanted & geometry)) {
            // The importer retains hidden tile meshes only when their original
            // bitmap exists. CPU triangle consumers need that same topology.
            for (const auto& mesh : source.meshes) {
                if (mesh.requires_bitmap) { texture(mesh.texture, {Type::dds, Type::tga, Type::plt}, true); }
            }
        }
        if (roles & emitters) {
            for (const auto& emitter : source.emitters) {
                if (emitter.mesh) {
                    acquire(emitter.model, Type::mdl, inheritance | geometry);
                } else {
                    texture(emitter.texture, {Type::dds, Type::tga});
                }
            }
        }
        graph.assets[index].processed |= static_cast<uint8_t>(roles);
        return true;
    }

    bool mesh(Graph::Work& work)
    {
        const auto& source = graph.models[graph.assets[work.asset].source];
        const auto& mesh = source.meshes[work.mesh];
        if (mesh.requires_bitmap && !present(mesh.texture, Type::dds)
            && !present(mesh.texture, Type::tga) && !present(mesh.texture, Type::plt)) { return true; }
        const render::nwn::NwnMaterialSources* material = nullptr;
        while (work.candidate < mesh.materials.size()) {
            const auto index = acquire(mesh.materials[work.candidate], Type::mtr);
            if (index != Graph::absent) {
                const auto& asset = graph.assets[index];
                if (!asset.read) { return false; }
                if (asset.bytes) {
                    material = &graph.materials[asset.source];
                    break;
                }
            }
            ++work.candidate;
        }
        std::string albedo = mesh.bitmap;
        std::string upload = mesh.texture;
        const auto palette = render::nwn::nwn_humanoid_palette_resref(source.model);
        if (present(source.model, Type::plt)) {
            upload = albedo = source.model;
        } else if (present(palette, Type::plt)) {
            upload = albedo = palette;
        }
        bool prefer_plt = !palette.empty() && present(upload, Type::plt);
        if (material && material->diffuse_texture) {
            upload = albedo = *material->diffuse_texture;
            prefer_plt = false;
        }
        // Hidden tile geometry still needs its original image present after
        // publication, even when an MTR replaces the uploaded albedo.
        if (mesh.requires_bitmap) { texture(mesh.texture, {Type::dds, Type::tga, Type::plt}, true); }
        if (prefer_plt) {
            texture(upload, {Type::plt}, true);
        } else {
            texture(upload, {Type::dds, Type::tga, Type::plt});
        }
        // Analysis reads raster data even when palette upload was selected.
        texture(albedo, {Type::dds, Type::tga});
        acquire(albedo, Type::txi);
        if (material) {
            for (const auto* name : {&material->normal_texture, &material->roughness_texture, &material->emissive_texture}) {
                if (*name) { texture(**name, {Type::dds, Type::tga, Type::plt}); }
            }
            // Current importer checks presence for its unsupported-specular diagnostic.
            if (material->specular_texture) { texture(*material->specular_texture, {Type::dds, Type::tga}, true); }
        }
        return true;
    }

    bool texture(Graph::Work& work)
    {
        while (work.candidate < work.count) {
            const auto index = acquire(work.texture, work.formats[work.candidate]);
            if (index != Graph::absent) {
                const auto& asset = graph.assets[index];
                if (!asset.read) { return false; }
                if (asset.bytes || work.allow_empty) { return true; }
            }
            ++work.candidate;
        }
        return true;
    }
};

void check_inheritance(const Graph& graph)
{
    std::vector<uint8_t> visited(graph.assets.size());
    std::vector<size_t> path;
    for (size_t i = 0; i < graph.assets.size(); ++i) {
        auto next = i;
        while (next != Graph::absent && !visited[next]) {
            visited[next] = 1;
            path.push_back(next);
            next = graph.assets[next].parent;
        }
        require(next == Graph::absent || visited[next] != 1, "Cyclic model inheritance");
        for (const auto index : path) {
            visited[index] = 2;
        }
        path.clear();
    }
}
} // namespace

bool begin_nwn_model_assets(const BrowserSession& session, const ResourceManager& resources,
    std::span<const std::string_view> roots, NwnModelAssets& output, std::string& error)
{
    BrowserAssetIndex index;
    if (!index_browser_assets(session, resources, index, error)) { return false; }
    return begin_nwn_model_assets(session, resources, std::move(index), roots, output, error);
}

bool begin_nwn_model_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex index, std::span<const std::string_view> roots,
    NwnModelAssets& output, std::string& error)
{
    try {
        std::vector<NwnModelRoot> rows;
        rows.reserve(roots.size());
        for (const auto root : roots) {
            rows.push_back({root});
        }
        return begin_nwn_model_assets(session, resources, std::move(index), rows, output, error);
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool begin_nwn_model_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex index, std::span<const NwnModelRoot> roots,
    NwnModelAssets& output, std::string& error)
{
    error.clear();
    try {
        Graph next;
        require(validate_browser_asset_index(session, resources, index, error), error);
        next.index = std::move(index);
        Discovery discovery{session, resources, next};
        for (const auto root : roots) {
            require(discovery.acquire(root.name, Type::mdl, root.render ? inheritance | geometry | emitters : inheritance | cpu_geometry) != Graph::absent,
                "Required model is unavailable: " + std::string{root.name});
        }
        next.phase = Phase::loading;
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

NwnModelAssetPhase advance_nwn_model_assets(BrowserSession& session,
    const ResourceManager& resources, NwnModelAssets& state)
{
    if (state.phase == Phase::failed || state.phase == Phase::idle) { return state.phase; }
    try {
        std::string error;
        require(validate_browser_asset_index(session, resources, state.index, error), error);
        if (state.phase == Phase::ready) { return state.phase; }
        Discovery discovery{session, resources, state};
        // Local dependency edges must not each cost a UI frame. Keep a work
        // count bound as well as a cooperative time budget: an individual read
        // or decode cannot be preempted. Admission remains one batch per call.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{2};
        size_t stalled = 0;
        for (size_t step = 0; step < 128; ++step) {
            bool progressed = false;
            if (!state.unread.empty()) {
                const auto index = state.unread.front();
                state.unread.pop_front();
                auto& asset = state.assets[index];
                const auto key = discovery.key(asset.name, asset.type);
                ResourceData data;
                if (read_browser_assets(session, resources, state.index, std::span{&key, 1}, std::span{&data, 1}, error)) {
                    asset.bytes = data.bytes.size();
                    if (asset.type == Type::mdl) {
                        render::nwn::NwnModelSources source;
                        require(render::nwn::decode_nwn_model_sources(std::span{&data, 1}, std::span{&source, 1}, error), error);
                        asset.source = state.models.size();
                        state.models.push_back(std::move(source));
                    } else if (asset.type == Type::mtr && asset.bytes) {
                        render::nwn::NwnMaterialSources source;
                        const auto text = data.bytes.string_view();
                        require(render::nwn::decode_nwn_material_sources(std::span{&text, 1}, std::span{&source, 1}, error), error);
                        asset.source = state.materials.size();
                        state.materials.push_back(std::move(source));
                    }
                    asset.read = true;
                    progressed = true;
                } else {
                    require(error.empty(), error);
                    state.unread.push_back(index);
                }
            }
            if (!state.work.empty()) {
                auto work = std::move(state.work.front());
                state.work.pop_front();
                bool done = false;
                switch (work.kind) {
                case Graph::WorkKind::model:
                    done = discovery.model(work.asset);
                    break;
                case Graph::WorkKind::mesh:
                    done = discovery.mesh(work);
                    break;
                case Graph::WorkKind::texture:
                    done = discovery.texture(work);
                    break;
                }
                if (!done) { state.work.push_back(std::move(work)); }
                progressed |= done;
            }
            // A full rotation without completing a read or edge is waiting on
            // transfers. Do not spin until the time budget expires.
            stalled = progressed ? 0 : stalled + 1;
            if (stalled >= std::max(state.unread.size(), state.work.size())
                || std::chrono::steady_clock::now() >= deadline) { break; }
        }
        if (!state.unqueued.empty()) {
            std::vector<Resource> keys;
            uint64_t bytes = 0;
            for (const auto index : state.unqueued) {
                const auto& asset = state.assets[index];
                const auto key = discovery.key(asset.name, asset.type);
                BrowserAssetLocation location;
                require(locate_browser_assets(session, resources, state.index, std::span{&key, 1}, std::span{&location, 1}, error), error);
                const uint64_t size = location.catalog ? session.catalog[location.catalog - 1].size : 0;
                if (keys.size() == browser_asset_batch_limit || size > server::browser_resource_limit - bytes) { break; }
                bytes += size;
                keys.push_back(key);
            }
            BrowserAssets batch;
            require(queue_browser_assets(session, resources, state.index, keys, batch, error), error);
            for (size_t i = 0; i < keys.size(); ++i) {
                state.unqueued.pop_front();
            }
        }
        if (state.work.empty() && state.unread.empty() && state.unqueued.empty()) {
            check_inheritance(state);
            state.phase = Phase::ready;
        }
    } catch (const std::exception& ex) {
        state.diagnostic = ex.what();
        state.phase = Phase::failed;
    }
    return state.phase;
}

bool publish_nwn_model_assets(BrowserSession& session, ResourceManager& resources,
    NwnModelAssets& state, std::string& error)
{
    error.clear();
    if (state.phase != Phase::ready) {
        error = "Model assets are not ready";
        return false;
    }
    if (!validate_browser_asset_index(session, resources, state.index, error)
        || !publish_browser_resources(session, resources, error)) { return false; }
    state.index.scope.resource_generation = resources.generation();
    return true;
}

} // namespace nw::toolset
