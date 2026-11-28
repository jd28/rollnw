#include "workspace_identities.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"
#include "../util/error_context.hpp"
#include "../util/platform.hpp"
#include "catalog_views.hpp"
#include "workspace_files.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <numeric>
#include <random>
#include <type_traits>
#include <utility>

namespace nw::server {
namespace {
using Json = nlohmann::json;

bool current_manager(const ObjectManager& objects) noexcept
{
    return kernel::services().get<ObjectManager>() == &objects;
}

ObjectBase& native(ObjectManager& objects, ObjectHandle handle)
{
    auto* result = objects.get_object_base(handle);
    require_with_context(result && result->handle() == handle, "Stale workspace identity handle");
    return *result;
}

uuids::uuid source_uuid(const Json& value)
{
    const auto& object = value.at("object");
    const auto found = object.find("uuid");
    if (found == object.end()) { return {}; }
    require_with_context(found->is_string(), "Workspace object UUID must be a string");
    const auto result = uuids::uuid::from_string(found->get_ref<const std::string&>());
    require_with_context(result.has_value(), "Malformed workspace object UUID");
    return *result;
}

void check_unique_ids(std::span<const WorkspaceObjectIdentity> rows, bool allow_nil)
{
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        ERRARE("[server/identities] UUID row={} object={}", i, row.object.to_ull());
        if (allow_nil && row.uuid.is_nil()) { continue; }
        require_with_context(!row.uuid.is_nil(), "Missing workspace descendant UUID");
        require_with_context(!i || rows[i - 1].uuid != row.uuid, "Duplicate UUID in workspace document");
    }
}

void check_tables(ObjectManager& objects, uint64_t world, std::span<const WorkspaceDocumentIdentities> tables)
{
    require_with_context(world && current_manager(objects) && kernel::services().generation()
            && tables.size() <= workspace_graph_limit,
        "Invalid workspace identity lookup context");
    size_t count = 0;
    std::array<std::string, workspace_graph_limit> paths;
    std::array<ObjectHandle, workspace_graph_limit> roots;
    for (size_t i = 0; i < tables.size(); ++i) {
        const auto& table = tables[i];
        ERRARE("[server/identities] table={} path='{}' world={} generation={} rows={}",
            i, table.path(), table.world(), table.service_generation(), table.objects().size());
        require_with_context(table.world() == world && table.service_generation() == kernel::services().generation(),
            "Stale workspace identity table");
        require_with_context(count < workspace_binding_limit
                && table.objects().size() <= workspace_binding_limit - count - 1
                && table.objects().size() == table.live_order().size(),
            "Workspace identity table capacity mismatch");
        count += table.objects().size() + 1;
        paths[i] = detail::workspace_path_key(table.path());
        require_with_context(std::find(paths.begin(), paths.begin() + i, paths[i]) == paths.begin() + i,
            "Repeated workspace identity document path");
        require_with_context(table.root().type == ObjectType::area
                || ((table.root().type == ObjectType::module || standalone_view_scope(table.root())) && table.objects().empty()),
            "Invalid workspace identity root type");
        roots[i] = table.root();
        require_with_context(std::find(roots.begin(), roots.begin() + i, roots[i]) == roots.begin() + i,
            "Repeated workspace identity root handle");
        (void)native(objects, table.root());
    }
}

struct LocatedIdentity {
    const WorkspaceDocumentIdentities* document = nullptr;
    const WorkspaceObjectIdentity* object = nullptr; // Null for a document root.
};

LocatedIdentity locate_object(std::span<const WorkspaceDocumentIdentities> tables, ObjectHandle handle)
{
    LocatedIdentity result;
    for (const auto& table : tables) {
        if (table.root() == handle) {
            require_with_context(!result.document, "Workspace handle belongs to multiple documents");
            result.document = &table;
            continue;
        }
        const auto found = std::ranges::lower_bound(table.live_order(), handle.to_ull(), {},
            [&](uint32_t index) { return table.objects()[index].object.to_ull(); });
        if (found == table.live_order().end() || table.objects()[*found].object != handle) { continue; }
        require_with_context(!result.document, "Workspace handle belongs to multiple documents");
        result = {&table, &table.objects()[*found]};
    }
    if (!result.document) {
        require_with_context(false, fmt::format("Object {} (type {}) has no durable workspace identity in {} document(s)", handle.to_ull(), static_cast<uint32_t>(handle.type), tables.size()));
    }
    return result;
}

void check_identity(ObjectManager& objects, const WorkspaceObjectIdentity& row)
{
    const auto& object = native(objects, row.object);
    require_with_context(!row.uuid.is_nil() && object.uuid == row.uuid, "Workspace object UUID changed");
}
} // namespace

WorkspaceDocumentIdentities::WorkspaceDocumentIdentities(WorkspaceDocumentIdentities&& other) noexcept
{
    *this = std::move(other);
}

WorkspaceDocumentIdentities& WorkspaceDocumentIdentities::operator=(WorkspaceDocumentIdentities&& other) noexcept
{
    if (this != &other) {
        world_ = std::exchange(other.world_, 0);
        service_generation_ = std::exchange(other.service_generation_, 0);
        path_ = std::move(other.path_);
        root_ = std::exchange(other.root_, ObjectHandle{});
        objects_ = std::move(other.objects_);
        live_order_ = std::move(other.live_order_);
    }
    return *this;
}

PreparedWorkspaceIdentities::PreparedWorkspaceIdentities(PreparedWorkspaceIdentities&& other) noexcept
{
    *this = std::move(other);
}

PreparedWorkspaceIdentities& PreparedWorkspaceIdentities::operator=(PreparedWorkspaceIdentities&& other) noexcept
{
    if (this != &other) {
        objects_ = std::exchange(other.objects_, nullptr);
        world_ = std::exchange(other.world_, 0);
        service_generation_ = std::exchange(other.service_generation_, 0);
        native_ = std::move(other.native_);
        changes_ = std::move(other.changes_);
        identities_ = std::move(other.identities_);
    }
    return *this;
}

bool prepare_workspace_identities(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceIdentitySource> input, PreparedWorkspaceIdentities& output, std::string& error)
{
    return PreparedWorkspaceIdentities::prepare(objects, world, input, true, output, error);
}

bool bind_existing_workspace_identities(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceIdentitySource> input, std::span<WorkspaceDocumentIdentities> output, std::string& error)
{
    ERRARE("[server/identities] bind existing world={} documents={} output={}", world, input.size(), output.size());
    error.clear();
    if (input.size() != output.size()) {
        error = error_with_context("Workspace identity output capacity mismatch");
        return false;
    }
    PreparedWorkspaceIdentities prepared;
    if (!PreparedWorkspaceIdentities::prepare(objects, world, input, false, prepared, error)) { return false; }
    if (!publish_workspace_identities(objects, world, std::move(prepared), output)) {
        error = error_with_context("Existing workspace identity publication failed");
        return false;
    }
    return true;
}

bool PreparedWorkspaceIdentities::prepare(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceIdentitySource> input, bool initialize, PreparedWorkspaceIdentities& output, std::string& error)
{
    ERRARE("[server/identities] prepare world={} documents={}", world, input.size());
    error.clear();
    try {
        require_with_context(world && current_manager(objects) && kernel::services().generation(), "Invalid workspace identity owner");
        require_with_context(input.size() <= workspace_file_limit, "Workspace identity document limit exceeded");
        size_t source_bytes = 0;
        std::array<WorkspaceGraphRoot, workspace_file_limit> roots;
        std::array<std::string, workspace_file_limit> path_keys;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& source = input[i];
            ERRARE("[server/identities] source={} path='{}' document={} root={} bytes={}",
                i, source.path, source.root.document, source.root.object.to_ull(), source.bytes.size());
            require_with_context(((source.root.object.type == ObjectType::area || source.root.object.type == ObjectType::module)
                                     && source.root.profile == SerializationProfile::instance)
                    || (standalone_view_scope(source.root.object) && source.root.profile == SerializationProfile::blueprint),
                "Workspace identity initialization requires an Area/Module instance or standalone blueprint");
            require_with_context(!source.bytes.empty() && source.bytes.size() <= workspace_document_limit
                    && source.bytes.size() <= workspace_commit_limit - source_bytes,
                "Workspace identity source byte limit exceeded");
            source_bytes += source.bytes.size();
            path_keys[i] = detail::workspace_path_key(source.path);
            require_with_context(path_keys[i].ends_with(".json")
                    && (source.root.object.type == ObjectType::module     ? path_keys[i].ends_with(".ifo.json")
                            : source.root.object.type == ObjectType::area ? path_keys[i].ends_with(".caf.json")
                                                                          : serial_id_to_obj_type(ResourceType::to_string(Resource::from_path(path_from_string(path_keys[i])).type)) == source.root.object.type),
                "Workspace identity source must match its native JSON root type");
            require_with_context(std::find(path_keys.begin(), path_keys.begin() + i, path_keys[i]) == path_keys.begin() + i,
                "Repeated workspace identity source path");
            roots[i] = source.root;
        }

        std::vector<WorkspaceGraph> graphs;
        if (!collect_workspace_graphs(objects, world, std::span{roots}.first(input.size()), graphs, error)) { return false; }
        for (auto& graph : graphs) {
            if (graph.profile == SerializationProfile::blueprint) { graph.nodes.resize(1); }
        }
        PreparedWorkspaceIdentities staged;
        staged.objects_ = &objects;
        staged.world_ = world;
        staged.service_generation_ = kernel::services().generation();
        staged.identities_.resize(input.size());
        staged.changes_.reserve(input.size());
        size_t node_count = 0;
        for (const auto& graph : graphs) {
            node_count += graph.nodes.size();
        }
        staged.native_.reserve(node_count);

        std::vector<Json> documents(input.size());
        std::vector<std::vector<Json*>> values(input.size());
        std::array<size_t, workspace_file_limit> native_first{};
        std::array<bool, workspace_file_limit> changed{};
        size_t events = 0, missing = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& source = input[i];
            const auto& graph = graphs[i];
            ERRARE("[server/identities] inspect path='{}' nodes={}", source.path, graph.nodes.size());
            auto& document = documents[i];
            document = Json::parse(source.bytes, [&](int depth, Json::parse_event_t, Json&) {
                if (depth > catalog_area_json_depth_limit || ++events > catalog_area_json_events_limit) {
                    require_with_context(false, fmt::format("Workspace identity source JSON depth {}/{} or aggregate events {}/{} exceeds limit", depth, catalog_area_json_depth_limit, events, catalog_area_json_events_limit));
                }
                return true;
            });
            if (source.root.profile == SerializationProfile::instance) {
                if (source.root.object.type == ObjectType::area) {
                    require_with_context(document.is_object() && document.value("$type", std::string{}) == "CAF"
                            && document.contains("$version") && document.at("$version") == Area::json_archive_version,
                        "Unsupported workspace identity CAF format");
                }
                if (!detail::collect_workspace_snapshot_objects(world, graph, document, values[i], error)) { return false; }
            } else {
                require_with_context(document.is_object() && document.at("object").is_object()
                        && document.at("object").at("resref").get_ref<const std::string&>() == graph.nodes[0].resref.view(),
                    "Workspace blueprint root identity differs from its source");
                values[i].push_back(&document);
            }

            auto& table = staged.identities_[i];
            table.world_ = world;
            table.service_generation_ = staged.service_generation_;
            table.path_ = source.path;
            table.root_ = source.root.object;
            table.objects_.reserve(graph.nodes.size() - 1);
            native_first[i] = staged.native_.size();
            for (size_t n = 0; n < graph.nodes.size(); ++n) {
                const auto& node = graph.nodes[n];
                ERRARE("[server/identities] node={} object={} parent={} collection={} index={}",
                    n, node.object.to_ull(), node.parent, static_cast<int>(node.collection), node.index);
                require_with_context(!node.reference, "Blueprint references cannot receive authored workspace identities");
                auto& object = native(objects, node.object);
                if (!n) {
                    staged.native_.push_back({&object, node.object, object.uuid, object.uuid});
                    continue;
                }
                const auto uuid = source_uuid(*values[i][n]);
                require_with_context(uuid == object.uuid, "Workspace source and native object UUID differ");
                require_with_context(initialize || !uuid.is_nil(), "Recovery requires existing nonnil descendant UUIDs");
                staged.native_.push_back({&object, node.object, uuid, uuid});
                table.objects_.push_back({uuid, node.object});
                if (uuid.is_nil()) {
                    ++missing;
                    changed[i] = true;
                }
            }
            std::ranges::sort(table.objects_, [](const auto& a, const auto& b) { return a.uuid < b.uuid; });
            check_unique_ids(table.objects_, true);
        }

        if (missing) {
            std::random_device random;
            uuids::basic_uuid_random_generator<std::random_device> generate{random};
            for (size_t i = 0; i < graphs.size(); ++i) {
                for (size_t n = 1; n < graphs[i].nodes.size(); ++n) {
                    auto& row = staged.native_[native_first[i] + n];
                    if (row.expected.is_nil()) { row.desired = generate(); }
                }
            }
        }

        size_t resulting_bytes = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/identities] stage path='{}' changed={}", input[i].path, changed[i]);
            auto& table = staged.identities_[i];
            if (changed[i]) {
                for (size_t n = 1; n < graphs[i].nodes.size(); ++n) {
                    const auto& row = staged.native_[native_first[i] + n];
                    table.objects_[n - 1] = {row.desired, row.object};
                }
                std::ranges::sort(table.objects_, [](const auto& a, const auto& b) { return a.uuid < b.uuid; });
                check_unique_ids(table.objects_, false);
            }
            table.live_order_.resize(table.objects_.size());
            std::iota(table.live_order_.begin(), table.live_order_.end(), 0u);
            std::ranges::sort(table.live_order_, {}, [&](uint32_t index) { return table.objects_[index].object.to_ull(); });
            if (!changed[i]) {
                require_with_context(input[i].bytes.size() <= workspace_commit_limit - resulting_bytes,
                    "Workspace identity output batch byte limit exceeded");
                resulting_bytes += input[i].bytes.size();
                continue;
            }
            for (size_t n = 1; n < graphs[i].nodes.size(); ++n) {
                const auto& row = staged.native_[native_first[i] + n];
                if (row.expected.is_nil()) { values[i][n]->at("object")["uuid"] = uuids::to_string(row.desired); }
            }
            auto bytes = detail::encode_workspace_json(documents[i], std::min(workspace_document_limit, workspace_commit_limit - resulting_bytes));
            resulting_bytes += bytes.size();
            staged.changes_.push_back({table.path_, detail::workspace_digest(input[i].bytes), std::move(bytes)});
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_workspace_identities(ObjectManager& objects, uint64_t world,
    PreparedWorkspaceIdentities&& prepared, std::span<WorkspaceDocumentIdentities> output) noexcept
{
    if (!prepared.ready() || prepared.objects_ != &objects || !world || prepared.world_ != world
        || !current_manager(objects) || prepared.service_generation_ != kernel::services().generation()
        || output.size() != prepared.identities_.size()) {
        return false;
    }
    for (const auto& row : prepared.native_) {
        auto* object = objects.get_object_base(row.object);
        if (object != row.destination || !object || object->handle() != row.object
            || (row.object.type != ObjectType::area && object->uuid != row.expected)) {
            return false;
        }
    }
    static_assert(std::is_nothrow_copy_assignable_v<uuids::uuid>);
    static_assert(std::is_nothrow_move_assignable_v<WorkspaceDocumentIdentities>);
    for (const auto& row : prepared.native_) {
        if (row.object.type != ObjectType::area && row.expected.is_nil()) { row.destination->uuid = row.desired; }
    }
    for (size_t i = 0; i < output.size(); ++i) {
        output[i] = std::move(prepared.identities_[i]);
    }
    prepared = {};
    return true;
}

bool identify_workspace_objects(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceDocumentIdentities> identities, std::span<const ObjectHandle> input,
    std::span<WorkspaceObjectTarget> output, std::string& error)
{
    ERRARE("[server/identities] identify world={} documents={} objects={}", world, identities.size(), input.size());
    error.clear();
    try {
        require_with_context(input.size() <= workspace_identity_requests_limit && input.size() == output.size(),
            "Workspace identity lookup batch capacity mismatch");
        check_tables(objects, world, identities);
        std::vector<WorkspaceObjectTarget> staged;
        staged.reserve(input.size());
        for (const auto handle : input) {
            ERRARE("[server/identities] identify object={}", handle.to_ull());
            const auto found = locate_object(identities, handle);
            if (found.object) { check_identity(objects, *found.object); }
            staged.push_back({std::string{found.document->path()}, found.object ? found.object->uuid : uuids::uuid{},
                static_cast<ObjectType>(handle.type)});
        }
        static_assert(std::is_nothrow_move_assignable_v<WorkspaceObjectTarget>);
        std::move(staged.begin(), staged.end(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_snapshot_identities(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceSnapshotIdentitySource> input,
    std::span<WorkspaceDocumentIdentities> output, std::string& error)
{
    ERRARE("[server/identities] prepare candidates world={} documents={}", world, input.size());
    error.clear();
    try {
        require_with_context(world && current_manager(objects) && input.size() == output.size()
                && input.size() <= workspace_file_limit,
            "Invalid candidate identity batch");
        std::vector<WorkspaceDocumentIdentities> staged(input.size());
        std::vector<std::string> paths;
        std::vector<ObjectHandle> handles;
        size_t count = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& source = input[i];
            ERRARE("[server/identities] candidate={} path='{}'", i, source.path);
            require_with_context(source.candidate, "Missing candidate identity graph");
            const auto& candidate = *source.candidate;
            const auto& graph = candidate.graph;
            require_with_context(graph.world == world && graph.profile == SerializationProfile::instance
                    && !graph.nodes.empty() && graph.nodes.size() == candidate.nodes.size()
                    && graph.nodes[0].object.type == ObjectType::area
                    && graph.nodes.size() <= workspace_binding_limit - count,
                "Invalid candidate identity graph shape");
            count += graph.nodes.size();
            auto path = detail::workspace_path_key(source.path);
            require_with_context(path.ends_with(".caf.json") && std::ranges::find(paths, path) == paths.end(),
                "Candidate identity path must be a distinct native Area path");
            paths.push_back(std::move(path));
            auto& table = staged[i];
            table.world_ = world;
            table.service_generation_ = kernel::services().generation();
            table.path_ = source.path;
            table.root_ = graph.nodes[0].object;
            table.objects_.reserve(graph.nodes.size() - 1);
            for (size_t n = 0; n < graph.nodes.size(); ++n) {
                const auto& node = graph.nodes[n];
                require_with_context(candidate.nodes[n] && !node.reference
                        && (n ? node.parent < n : node.parent == UINT32_MAX),
                    "Invalid candidate identity node");
                const auto& object = native(objects, node.object);
                handles.push_back(node.object);
                if (!n) { continue; }
                const auto uuid = source_uuid(*candidate.nodes[n]);
                require_with_context(!uuid.is_nil() && object.uuid == uuid, "Candidate identity UUID changed");
                table.objects_.push_back({uuid, node.object});
            }
            std::sort(table.objects_.begin(), table.objects_.end(), [](const auto& a, const auto& b) { return a.uuid < b.uuid; });
            check_unique_ids(table.objects_, false);
            table.live_order_.resize(table.objects_.size());
            std::iota(table.live_order_.begin(), table.live_order_.end(), 0u);
            std::ranges::sort(table.live_order_, {}, [&](uint32_t n) { return table.objects_[n].object.to_ull(); });
        }
        std::sort(handles.begin(), handles.end());
        require_with_context(std::adjacent_find(handles.begin(), handles.end()) == handles.end(),
            "Candidate identity graphs share native ownership");
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool resolve_workspace_objects(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceDocumentIdentities> identities, std::span<const WorkspaceObjectTarget> input,
    std::span<ObjectHandle> output, std::string& error)
{
    ERRARE("[server/identities] resolve world={} documents={} targets={}", world, identities.size(), input.size());
    error.clear();
    try {
        require_with_context(input.size() <= workspace_identity_requests_limit && input.size() == output.size(),
            "Workspace identity lookup batch capacity mismatch");
        check_tables(objects, world, identities);
        std::array<ObjectHandle, workspace_identity_requests_limit> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& target = input[i];
            ERRARE("[server/identities] resolve row={} path='{}' type={}", i, std::string_view{target.path}, static_cast<int>(target.type));
            (void)detail::workspace_path_key(target.path);
            const auto table = std::ranges::find(identities, target.path, &WorkspaceDocumentIdentities::path);
            require_with_context(table != identities.end(), "Unknown workspace identity document");
            if (target.uuid.is_nil()) {
                require_with_context(target.type == table->root().type, "Workspace root target type mismatch");
                staged[i] = table->root();
            } else {
                const auto row = std::lower_bound(table->objects().begin(), table->objects().end(), target.uuid,
                    [](const auto& value, const uuids::uuid& uuid) { return value.uuid < uuid; });
                require_with_context(row != table->objects().end() && row->uuid == target.uuid, "Unknown workspace descendant UUID");
                require_with_context(row->object.type == target.type, "Workspace descendant target type mismatch");
                check_identity(objects, *row);
                staged[i] = row->object;
            }
            (void)locate_object(identities, staged[i]);
        }
        std::copy_n(staged.begin(), input.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
