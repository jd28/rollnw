#include "workspace_recovery.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"
#include "../resources/ResourceManager.hpp"
#include "../resources/StaticDirectory.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "catalog_views.hpp"
#include "workspace_checkpoints.hpp"
#include "workspace_files.hpp"
#include "workspace_memberships.hpp"

#include <algorithm>

namespace nw::server {
namespace {
namespace fs = std::filesystem;

std::vector<uint32_t> recovery_documents(const fs::path& project, const BrowserCatalog& catalog,
    std::span<const WorkspaceDirtyDocument> dirty)
{
    const auto root = fs::canonical(project);
    const auto* directory = dynamic_cast<const StaticDirectory*>(catalog.container);
    require_with_context(directory && catalog.sources.size() == catalog.resources.size(),
        "Workspace recovery requires a directory-backed module catalog");
    require_with_context(!dirty.empty() && dirty.size() <= workspace_file_limit, "Invalid workspace recovery document count");
    std::vector<uint32_t> ids;
    ids.reserve(dirty.size());
    size_t bytes = 0;
    for (const auto& row : dirty) {
        ERRARE("[server/recovery] resolve document='{}'", std::string_view{row.path});
        // StaticDirectory keys retain canonical physical paths. Browser display
        // hierarchy and ResRef winner selection are not persistence identities.
        const auto path = fs::canonical(detail::workspace_path(root, row.path));
        uint32_t id = 0;
        for (size_t i = 0; i < catalog.sources.size(); ++i) {
            if (catalog.sources[i].path != path) { continue; }
            require_with_context(!id, "Workspace recovery source has multiple catalog entries");
            const auto& resource = catalog.resources[i];
            require_with_context(resource.id == i + 1
                    && resource.format == "json" && resource.size != 0
                    && resource.size <= workspace_document_limit,
                "Workspace recovery requires a bounded native source");
            require_with_context(resource.size <= catalog_area_bytes_limit - bytes,
                "Workspace recovery baselines exceed the 64 MiB resident source budget");
            bytes += resource.size;
            id = resource.id;
        }
        require_with_context(id && std::ranges::find(ids, id) == ids.end(), "Unknown or repeated workspace recovery document");
        ids.push_back(id);
    }
    return ids;
}
} // namespace

bool recover_workspace_operations(WorkspaceStore& store, const fs::path& project,
    CatalogViews& views, BrowserCatalog& catalog, std::string& error)
{
    ERRARE("[server/recovery] startup world={} head={} files={}", catalog.world, store.commit_sequence(), store.files_sequence());
    error.clear();
    try {
        require_with_context(store.ready() || !store.fenced(), "Workspace storage is unavailable for recovery");
        if (!store.ready()) { return true; }
        const auto head = store.commit_sequence(), first = store.files_sequence();
        require_with_context(!store.pending_sequence(), "Workspace pending files must drain before native recovery");
        if (head == first) {
            require_with_context(!store.fenced(), "Clean workspace storage remains fenced");
            return true;
        }
        require_with_context(first >= 0 && head > first && store.fenced(), "Workspace native replay requires the startup recovery fence");
        auto& authority = views.authority;
        require_with_context(authority.world && authority.world == catalog.world && views.generation == catalog.generation
                && authority.service_generation == kernel::services().generation()
                && authority.sequence == static_cast<uint64_t>(head) && !authority.module.pins
                && catalog.container == kernel::resman().module_container() && kernel::resman().is_frozen(),
            "Stale workspace recovery owner");
        require_with_context(std::ranges::all_of(authority.roots, [](const auto& row) { return !row.source.document && !row.pins; })
                && std::ranges::all_of(authority.previews, [](const auto& row) { return row.parent == ObjectHandle{}; })
                && std::ranges::all_of(views.allocations, [](const auto& row) { return !row.bytes && !row.objects; })
                && std::ranges::all_of(views.blueprints.roots, [](const auto& row) { return !row.document; })
                && std::ranges::all_of(views.preview_blueprints.roots, [](const auto& row) { return !row.document; }),
            "Workspace recovery requires an empty cold catalog owner");

        std::vector<WorkspaceDirtyDocument> dirty;
        if (!store.read_dirty_documents(dirty, error)) { return false; }
        auto baselines = dirty;
        int64_t scanned = first;
        while (scanned < head) {
            std::vector<WorkspaceRecoveryRecord> records;
            if (!store.read_recovery_records(scanned, 16, records, error)) { return false; }
            require_with_context(!records.empty(), "Workspace dependency scan ended before committed head");
            for (const auto& record : records) {
                require_with_context(record.commit == scanned + 1 && record.commit <= head, "Workspace dependency scan is out of order");
                WorkspaceObjectOperations operations;
                const std::string_view encoded{record.operations};
                if (!decode_workspace_operations({&encoded, 1}, {&operations, 1}, error)) { return false; }
                for (const auto& group : operations.dependencies.fields) {
                    const auto& path = operations.owners[group.owner].path;
                    if (std::ranges::find(baselines, path, &WorkspaceDirtyDocument::path) != baselines.end()) { continue; }
                    require_with_context(baselines.size() < workspace_file_limit, "Workspace recovery dependencies exceed document limit");
                    baselines.emplace_back().path = path;
                }
                scanned = record.commit;
            }
        }
        const auto ids = recovery_documents(project, catalog, baselines);
        std::vector<ObjectHandle> handles(ids.size());
        std::vector<std::string> bytes(ids.size());
        for (size_t start = 0; start < ids.size();) {
            if (catalog.resources[ids[start] - 1].type == ResourceType::ifo) {
                if (!register_catalog_module(views, catalog, ids[start], error)
                    || !read_catalog_resources(catalog, std::span{ids}.subspan(start, 1), std::span{bytes}.subspan(start, 1), error)) { return false; }
                handles[start] = authority.module.object;
                ++start;
                continue;
            }
            size_t count = 0, size = 0;
            const bool area = catalog.resources[ids[start] - 1].type == ResourceType::caf;
            while (start + count < ids.size() && count < browser_request_limit) {
                if (catalog.resources[ids[start + count] - 1].type == ResourceType::ifo) { break; }
                if ((catalog.resources[ids[start + count] - 1].type == ResourceType::caf) != area) { break; }
                const auto length = catalog.resources[ids[start + count] - 1].size;
                if (length > catalog_read_bytes_limit - size) { break; }
                size += length;
                ++count;
            }
            require_with_context(count, "Workspace recovery document exceeds the catalog read budget");
            const auto selected = std::span{ids}.subspan(start, count);
            const auto loaded = std::span{handles}.subspan(start, count);
            const auto sources = std::span{bytes}.subspan(start, count);
            if (area) {
                if (!load_catalog_areas(views, catalog, selected, loaded, sources, error)) { return false; }
            } else {
                if (!load_catalog_objects(views, catalog, selected, loaded, error)
                    || !read_catalog_resources(catalog, selected, sources, error)) { return false; }
                for (size_t i = 0; i < count; ++i) {
                    const auto root = std::ranges::find(views.authority.roots, loaded[i], [](const auto& row) { return row.source.object; });
                    require_with_context(root != views.authority.roots.end()
                            && views.area_source_digests[root - views.authority.roots.begin()] == detail::workspace_digest(sources[i]),
                        "Workspace blueprint source changed during recovery loading");
                }
            }
            start += count;
        }

        std::vector<WorkspaceIdentitySource> sources;
        sources.reserve(baselines.size());
        for (size_t i = 0; i < baselines.size(); ++i) {
            ERRARE("[server/recovery] verify baseline document='{}' bytes={}", std::string_view{baselines[i].path}, bytes[i].size());
            require_with_context(i >= dirty.size() || detail::workspace_digest(bytes[i]) == dirty[i].base_digest,
                "Workspace recovery loaded a different baseline image");
            sources.push_back({{handles[i], ids[i], handles[i].type == ObjectType::area || handles[i].type == ObjectType::module ? SerializationProfile::instance : SerializationProfile::blueprint}, baselines[i].path, bytes[i]});
        }
        std::vector<WorkspaceDocumentIdentities> identities(baselines.size());
        if (!bind_existing_workspace_identities(kernel::objects(), authority.world, sources, identities, error)) { return false; }
        WorkspaceCheckpointSources checkpoints;
        if (!prepare_workspace_checkpoint_sources(kernel::objects(), authority.world, sources, identities, checkpoints, error)) { return false; }
        sources.clear();
        bytes.clear();

        auto& runtime = kernel::runtime();
        auto& strings = kernel::strings();
        PropsetVersions primitives;
        ObjectFieldVersions texts;
        if (!bind_propset_versions(runtime, authority.propset_bindings, {}, primitives, error)
            || !bind_object_field_versions(runtime, authority.text_bindings, {}, texts, error)) { return false; }
        int64_t after = first;
        while (after < head) {
            std::vector<WorkspaceRecoveryRecord> records;
            if (!store.read_recovery_records(after, 16, records, error)) { return false; }
            require_with_context(!records.empty(), "Workspace recovery journal ended before its committed head");
            for (const auto& record : records) {
                ERRARE("[server/recovery] replay commit={} bytes={} documents={}", record.commit, record.operations.size(), record.paths.size());
                require_with_context(record.commit == after + 1 && record.commit <= head, "Workspace recovery journal is out of order");
                WorkspaceObjectOperations operations;
                const std::string_view encoded{record.operations};
                if (!decode_workspace_operations(std::span{&encoded, 1}, std::span{&operations, 1}, error)) { return false; }
                if (!operations.memberships.empty()) {
                    if (!replay_workspace_memberships(authority.world, authority.propset_bindings, authority.text_bindings,
                            authority.tile_bindings, primitives, texts, identities, operations, record.paths, checkpoints, error)) { return false; }
                    after = record.commit;
                    continue;
                }
                PreparedObjectAssignments prepared;
                if (!prepare_workspace_operations(runtime, strings, authority.propset_bindings, authority.text_bindings,
                        identities, primitives, texts, operations, record.paths, prepared, error, &authority.tile_bindings)) { return false; }
                ObjectAssignmentEffects effects;
                require_with_context(publish_object_assignments(runtime, strings, primitives, texts, std::move(prepared), effects),
                    "Workspace recovery native publication failed");
                if (!overlay_workspace_operations(runtime, strings, identities, operations, checkpoints, error)) { return false; }
                after = record.commit;
            }
        }
        require_with_context(store.commit_sequence() == head && store.files_sequence() == first,
            "Workspace recovery storage changed during replay");
        std::vector<WorkspaceChange> changes;
        if (!encode_workspace_checkpoint_sources(dirty, checkpoints, changes, error)) { return false; }
        if (!store.complete_recovery(head, error) || !store.stage_checkpoint(head, changes, error)
            || !store.drain_pending_files(error)) { return false; }
        require_with_context(store.ready() && !store.fenced() && !store.pending_sequence() && store.files_sequence() == head,
            "Workspace recovery checkpoint did not reach its committed head");
        if (!store.read_dirty_documents(dirty, error)) { return false; }
        require_with_context(dirty.empty(), "Workspace recovery checkpoint retained dirty documents");

        // No event loop or transport sweep can interleave. The catalog owner has
        // held every recovered native graph through complete file publication.
        checkpoints = {};
        identities.clear();
        if (!release_catalog_views(views, error)) { return false; }
        for (size_t i = 0; i < authority.roots.size(); ++i) {
            if (authority.roots[i].source.object != authority.module.object) { continue; }
            authority.roots[i] = {};
            views.allocations[i] = {};
            views.area_source_digests[i].clear();
        }
        // The resource registry is replaced below. Empty blueprint owners must
        // not retain its previous generation after all native roots are released.
        views.blueprints = {};
        catalog = {}; // End all old module-container/key borrows before refresh.
        String diagnostic;
        if (!kernel::resman().refresh_module_resources(diagnostic)) {
            error = error_with_context(diagnostic);
            return false;
        }
        if (!build_browser_catalog(catalog, authority.world, error)) { return false; }
        views.generation = catalog.generation;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
