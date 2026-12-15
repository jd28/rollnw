#include "browser_session.hpp"

#include <nw/kernel/Strings.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/StaticDirectory.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/util/string.hpp>
#include <nw/util/utf8.hpp>

#include <nlohmann/json.hpp>
#include <nowide/cstdlib.hpp>

#include <absl/container/flat_hash_set.h>
#include <algorithm>
#include <fstream>
#include <random>
#include <set>
#include <stdexcept>

namespace nw::toolset {
namespace {
std::string lower(std::string text)
{
    string::tolower(&text);
    return text;
}
std::filesystem::path resource_path(const BrowserSession& s, const server::CatalogResource& row)
{
    return row.format == "tiles" ? s.directory / "minimaps" / (std::to_string(row.id) + ".json") : s.resources_path / row.path;
}

void publish_revision(BrowserSession& s)
{
    auto& patch = *s.revision_update;
    // The workspace displays catalog membership and labels. Content-only
    // changes invalidate the resources below and refresh their subscribed
    // views. Replacing the workspace too would blur an unrelated active edit.
    const bool workspace_changed = s.phase != BrowserPhase::ready
        || !patch.added.empty() || !patch.removed.empty()
        || std::ranges::any_of(patch.patches, [&](const auto& row) {
               return row.id > s.catalog.size() || s.catalog[row.id - 1].name != row.name;
           });
    // Startup support assets remain explicit outstanding startup demand. Ready
    // sessions never acquire a changed document merely because it was patched.
    if (s.phase == BrowserPhase::assets || s.phase == BrowserPhase::finalize) {
        for (const auto& row : patch.patches) {
            if (row.content_changed && row.id <= s.catalog.size() && s.catalog[row.id - 1].startup
                && std::ranges::find(s.queued, row.id) == s.queued.end()) { s.queued.push_back(row.id); }
        }
    }
    // Metadata/string allocations were completed when the patch was staged.
    // No published cache file reaches this point until its consumers release it.
    for (const auto& row : patch.patches) {
        if (!row.content_changed || row.id > s.catalog.size() || s.received.empty()) { continue; }
        const auto index = row.id - 1;
        std::filesystem::remove(s.directory / "incomplete" / std::to_string(row.id));
        if (s.complete[index]) { std::filesystem::remove(resource_path(s, s.catalog[index])); }
    }
    for (auto id : patch.removed) {
        if (id > s.catalog.size() || s.received.empty()) { continue; }
        const auto index = id - 1;
        std::filesystem::remove(s.directory / "incomplete" / std::to_string(id));
        if (s.complete[index]) { std::filesystem::remove(resource_path(s, s.catalog[index])); }
    }
    for (auto& row : patch.patches) {
        if (row.id > s.catalog.size()) { continue; }
        const auto index = row.id - 1;
        s.catalog[index].size = row.size;
        s.catalog[index].name.swap(row.name);
        if (!row.content_changed || s.received.empty()) { continue; }
        s.received[index] = 0;
        s.complete[index] = s.published[index] = s.references_checked[index] = 0;
        s.references[index].clear();
        std::erase(s.completed_maps, row.id);
    }
    for (auto id : patch.removed) {
        if (id > s.catalog.size()) { continue; }
        const auto index = id - 1;
        s.catalog[index].format = "deleted";
        s.catalog[index].size = 0;
        s.catalog[index].startup = false;
        if (s.received.empty()) { continue; }
        s.received[index] = 0;
        s.complete[index] = s.published[index] = s.references_checked[index] = 0;
        s.references[index].clear();
        std::erase(s.queued, id);
        std::erase(s.completed_maps, id);
    }
    if (!patch.added.empty()) {
        const size_t new_total = s.total + patch.added.size();
        s.total = static_cast<uint32_t>(new_total);
        if (s.phase != BrowserPhase::catalog) {
            for (auto& row : patch.added) {
                s.catalog.push_back(std::move(row));
            }
            s.received.resize(new_total, 0);
            s.complete.resize(new_total, 0);
            s.published.resize(new_total, 0);
            s.references_checked.resize(new_total, 0);
            s.references.resize(new_total);
        }
    }
    s.content_revision = patch.content_revision;
    s.revision_update.reset();
    s.invalidation_resources.clear();
    s.revision_ack_pending = true;
    if (s.phase == BrowserPhase::finalize && !s.queued.empty()) { s.phase = BrowserPhase::assets; }
    s.diagnostic.clear();
    s.changed |= workspace_changed;
}

void stage_revision(BrowserSession& s, const server::BrowserMessage& message)
{
    if (s.phase != BrowserPhase::catalog && s.phase != BrowserPhase::assets
        && s.phase != BrowserPhase::finalize && s.phase != BrowserPhase::ready) {
        throw std::runtime_error("Resource revision requires an active browser catalog");
    }
    if (!s.total || s.total > server::browser_catalog_limit || s.catalog.size() > s.total
        || (s.phase == BrowserPhase::catalog
                ? (!s.received.empty() || !s.complete.empty() || !s.published.empty()
                      || !s.references_checked.empty() || !s.references.empty())
                : (s.catalog.size() != s.total || s.received.size() != s.total || s.complete.size() != s.total
                      || s.published.size() != s.total || s.references_checked.size() != s.total || s.references.size() != s.total))) {
        throw std::runtime_error("Resource revision cache state is inconsistent");
    }
    const size_t total_changes = message.patches.size() + message.added.size() + message.removed.size();
    if (message.request || s.revision_update || s.revision_ack_pending || s.retired
        || !s.content_revision || s.content_revision == UINT64_MAX
        || message.previous_revision != s.content_revision || message.content_revision != s.content_revision + 1
        || !total_changes || total_changes > server::browser_patch_limit
        || s.total + message.added.size() > server::browser_catalog_limit) {
        throw std::runtime_error("Unexpected resource content revision");
    }
    std::vector<uint32_t> held;
    held.reserve(message.patches.size() + message.removed.size());
    for (size_t i = 0; i < message.patches.size(); ++i) {
        const auto& row = message.patches[i];
        if (!row.id || row.id > s.total || row.size > server::browser_resource_limit
            || row.name.empty() || row.name.size() > 512 || !string::valid_utf8(row.name)
            || std::ranges::any_of(row.name, [](unsigned char c) { return c < 32 || c == 127; })
            || std::ranges::any_of(std::span{message.patches}.first(i), [&](const auto& prior) { return prior.id == row.id; })) {
            throw std::runtime_error("Invalid resource patch row");
        }
        if (row.id > s.catalog.size()) { continue; }
        if (s.catalog[row.id - 1].id != row.id) { throw std::runtime_error("Resource revision catalog ordering is inconsistent"); }
        if (!row.content_changed && row.size != s.catalog[row.id - 1].size) {
            throw std::runtime_error("Label-only resource patch changed its size");
        }
        if (row.content_changed && !s.published.empty() && s.published[row.id - 1]) { held.push_back(row.id); }
    }
    for (size_t i = 0; i < message.added.size(); ++i) {
        const auto& row = message.added[i];
        if (row.id != s.total + static_cast<uint32_t>(i) + 1 || row.format == "deleted") {
            throw std::runtime_error("Invalid added catalog resource ID or format");
        }
    }
    for (size_t i = 0; i < message.removed.size(); ++i) {
        const auto id = message.removed[i];
        if (!id || id > s.total
            || std::ranges::any_of(std::span{message.removed}.first(i), [&](uint32_t prior) { return prior == id; })) {
            throw std::runtime_error("Invalid removed catalog resource ID");
        }
        if (id <= s.catalog.size() && !s.published.empty() && s.published[id - 1]) { held.push_back(id); }
    }
    server::BrowserMessage staged{.kind = message.kind, .world = message.world, .generation = message.generation};
    staged.content_revision = message.content_revision;
    staged.previous_revision = message.previous_revision;
    staged.patches = message.patches;
    staged.added = message.added;
    staged.removed = message.removed;
    auto diagnostic = held.empty() ? std::string{} : "Waiting for consumers to release " + std::to_string(held.size()) + " changed server resources";
    s.revision_update = std::move(staged);
    s.invalidation_resources = std::move(held);
    s.retired = std::move(s.pending);
    s.pending.reset();
    if (s.invalidation_resources.empty()) {
        publish_revision(s);
    } else {
        s.diagnostic = std::move(diagnostic);
        s.changed = true;
    }
}

bool retired_reply(const BrowserSession& s, const server::BrowserMessage& message)
{
    if (!s.retired || message.request != s.retired->request) { return false; }
    const auto& retired = *s.retired;
    const auto revision = s.revision_update ? s.revision_update->content_revision : s.content_revision;
    if (message.kind == server::BrowserMessageKind::resource_retry) {
        return message.previous_revision == retired.content_revision && message.content_revision == revision;
    }
    if (message.content_revision != retired.content_revision) { return false; }
    if (retired.kind == server::BrowserMessageKind::catalog_request) {
        return message.kind == server::BrowserMessageKind::catalog && message.offset == retired.offset && message.total == s.total;
    }
    if (message.kind != server::BrowserMessageKind::chunks || message.chunks.size() != retired.resources.size()) { return false; }
    for (size_t i = 0; i < message.chunks.size(); ++i) {
        if (message.chunks[i].id != retired.resources[i].id || message.chunks[i].offset != retired.resources[i].offset) { return false; }
    }
    return true;
}
}

std::filesystem::path client_cache_root()
{
#ifdef _WIN32
    if (const auto* base = nowide::getenv("LOCALAPPDATA")) { return std::filesystem::path{base} / "rollnw/client/cache"; }
#else
#ifndef __APPLE__
    if (const auto* base = nowide::getenv("XDG_CACHE_HOME"); base && std::filesystem::path{base}.is_absolute()) { return std::filesystem::path{base} / "rollnw/client"; }
#endif
    if (const auto* home = nowide::getenv("HOME")) {
#ifdef __APPLE__
        return std::filesystem::path{home} / "Library/Caches/rollnw/client";
#else
        return std::filesystem::path{home} / ".cache/rollnw/client";
#endif
    }
#endif
    return {};
}

bool start_browser_session(BrowserSession& session, const std::filesystem::path& root, std::string& error)
{
    if (!session.directory.empty() || root.empty()) {
        error = "Client cache location unavailable";
        return false;
    }
    try {
        std::filesystem::create_directories(root);
        std::random_device random;
        for (int attempt = 0; attempt < 16; ++attempt) {
            auto directory = root / (std::to_string(random()) + "-" + std::to_string(random()));
            if (!std::filesystem::create_directory(directory)) { continue; }
            session.directory = std::filesystem::absolute(directory);
            session.resources_path = session.directory / "resources";
            std::filesystem::create_directories(session.resources_path);
            std::filesystem::create_directories(session.directory / "incomplete");
            std::filesystem::create_directories(session.directory / "minimaps");
            session.phase = BrowserPhase::connecting;
            session.changed = true;
            return true;
        }
        error = "Cannot allocate a unique client cache directory";
    } catch (const std::exception& ex) {
        error = "Cannot create client cache: " + std::string{ex.what()};
    }
    close_browser_session(session);
    return false;
}

void close_browser_session(BrowserSession& session)
{
    if (!session.directory.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(session.directory, ec);
        if (ec) { LOG_F(WARNING, "Cannot remove client session cache: {}", ec.message()); }
    }
    session = {};
}

void fail_browser_session(BrowserSession& session, std::string diagnostic)
{
    session.phase = BrowserPhase::failed;
    session.diagnostic = std::move(diagnostic);
    session.pending.reset();
    session.retired.reset();
    session.revision_update.reset();
    session.invalidation_resources.clear();
    session.revision_ack_pending = false;
    session.defer_tiles = false;
    session.queued.clear();
    session.changed = true;
}

bool validate_browser_dependencies(const server::ModuleDependencyMessage& message, std::string& error)
{
    // Validate using existing loaders in isolated cold owners. The displayed UI's
    // resource service remains alive until all startup assets have arrived.
    try {
        ResourceManager resources{kernel::global_allocator()};
        if (resources.load_module_haks(message.haks) != message.haks.size()) {
            error = "Missing or invalid required module HAKs (see resource log)";
            return false;
        }
        if (!message.tlk.empty()) {
            auto name = std::filesystem::path{message.tlk};
            if (name.extension().empty()) { name += ".tlk"; }
            const auto root = kernel::config().user_path() / "tlk";
            auto path = root / name;
            std::error_code ec;
            for (std::filesystem::directory_iterator it{root, ec}, end; !ec && it != end; it.increment(ec)) {
                if (string::icmp(it->path().filename().string(), name.string())) {
                    path = it->path();
                    break;
                }
            }
            kernel::Strings strings{kernel::global_allocator()};
            if (!strings.load_custom_tlk(path)) {
                error = "Missing or invalid custom TLK: " + message.tlk;
                return false;
            }
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool request_browser_resources(BrowserSession& s, std::span<const uint32_t> ids)
{
    if (s.revision_update || (s.phase != BrowserPhase::assets && s.phase != BrowserPhase::ready)) { return false; }
    for (auto id : ids) {
        if (!id || id > s.catalog.size() || s.catalog[id - 1].format == "gff" || s.catalog[id - 1].format == "deleted") { return false; }
    }
    for (auto id : ids) {
        if (!s.complete[id - 1] && std::ranges::find(s.queued, id) == s.queued.end()) { s.queued.push_back(id); }
    }
    return true;
}

std::optional<server::BrowserMessage> next_browser_request(BrowserSession& s)
{
    if (s.revision_update) { return std::nullopt; }
    server::BrowserMessage request;
    request.world = s.dependencies.world;
    request.generation = s.generation;
    request.content_revision = s.content_revision;
    if (s.revision_ack_pending) {
        request.kind = server::BrowserMessageKind::revision_ack;
        s.revision_ack_pending = false;
        return request;
    }
    if (s.pending || s.retired || s.sequence == UINT64_MAX) { return std::nullopt; }
    request.request = s.sequence + 1;
    if (s.phase == BrowserPhase::catalog) {
        request.kind = server::BrowserMessageKind::catalog_request;
        request.offset = static_cast<uint32_t>(s.catalog.size());
    } else if ((s.phase == BrowserPhase::assets || s.phase == BrowserPhase::ready) && !s.queued.empty()) {
        request.kind = server::BrowserMessageKind::resources_request;
        // Interactive documents, active Area/preview loads, and their references
        // precede background thumbnail work. An already pending batch completes
        // unchanged; offsets stay correlated.
        for (const bool tiles : {false, true}) {
            if (tiles && (!s.open_path.empty() || s.defer_tiles)) { break; }
            for (auto id : s.queued) {
                if (request.resources.size() == server::browser_request_limit) { break; }
                if ((s.catalog[id - 1].format == "tiles") != tiles) { continue; }
                request.resources.push_back({id, s.received[id - 1]});
            }
        }
        if (request.resources.empty()) { return std::nullopt; }
    } else {
        return std::nullopt;
    }
    ++s.sequence;
    s.pending = request;
    return request;
}

bool accept_browser_messages(BrowserSession& s, std::span<const server::BrowserMessage> messages)
{
    try {
        for (const auto& message : messages) {
            if (message.world != s.dependencies.world || !message.generation) { throw std::runtime_error("Stale server incarnation"); }
            if (message.kind == server::BrowserMessageKind::ready) {
                if (s.phase != BrowserPhase::dependencies || s.generation || !message.total || message.total > server::browser_catalog_limit) { throw std::runtime_error("Unexpected catalog readiness"); }
                s.generation = message.generation;
                if (!message.content_revision) { throw std::runtime_error("Invalid initial content revision"); }
                s.content_revision = message.content_revision;
                s.total = message.total;
                s.phase = BrowserPhase::catalog;
                s.changed = true;
                continue;
            }
            if (message.generation != s.generation) { throw std::runtime_error("Unexpected catalog namespace"); }
            if (message.kind == server::BrowserMessageKind::resource_patch) {
                stage_revision(s, message);
                continue;
            }
            if (retired_reply(s, message)) {
                s.retired.reset();
                continue;
            }
            if (!s.pending || message.request != s.pending->request || message.content_revision != s.content_revision) { throw std::runtime_error("Unexpected resource reply"); }
            if (message.kind == server::BrowserMessageKind::resource_retry) {
                if (message.previous_revision != s.pending->content_revision) { throw std::runtime_error("Unexpected resource retry revision"); }
                s.pending.reset();
                continue;
            }
            const auto pending = std::move(*s.pending);
            s.pending.reset();
            if (pending.kind == server::BrowserMessageKind::catalog_request) {
                if (message.kind != server::BrowserMessageKind::catalog || message.offset != s.catalog.size() || message.total != s.total
                    || message.catalog.empty() || message.catalog.size() > s.total - s.catalog.size()) { throw std::runtime_error("Invalid catalog page"); }
                for (size_t i = 0; i < message.catalog.size(); ++i) {
                    if (message.catalog[i].id != s.catalog.size() + i + 1) { throw std::runtime_error("Invalid catalog page ordering"); }
                }
                s.catalog.insert(s.catalog.end(), message.catalog.begin(), message.catalog.end());
                if (s.catalog.size() == s.total) {
                    std::set<std::string> paths;
                    for (const auto& row : s.catalog) {
                        if (!paths.insert(lower(row.path)).second) { throw std::runtime_error("Duplicate catalog resource path"); }
                    }
                    s.received.resize(s.total);
                    s.complete.resize(s.total);
                    s.published.resize(s.total);
                    s.references_checked.resize(s.total);
                    s.references.resize(s.total);
                    s.phase = BrowserPhase::assets;
                    for (const auto& row : s.catalog) {
                        if (row.startup) {
                            if (row.format == "gff") { throw std::runtime_error("Server startup requires native JSON project resources: " + row.path); }
                            s.queued.push_back(row.id);
                        }
                    }
                    if (s.queued.empty()) { throw std::runtime_error("Catalog has no module metadata"); }
                }
            } else {
                if (message.kind != server::BrowserMessageKind::chunks || message.chunks.size() != pending.resources.size()) { throw std::runtime_error("Invalid resource batch"); }
                for (size_t index = 0; index < message.chunks.size(); ++index) {
                    const auto& chunk = message.chunks[index];
                    const auto& requested = pending.resources[index];
                    if (chunk.id != requested.id || chunk.offset != requested.offset || !chunk.id || chunk.id > s.catalog.size()) { throw std::runtime_error("Invalid resource chunk identity or offset"); }
                    const auto& row = s.catalog[chunk.id - 1];
                    if (s.complete[chunk.id - 1] || chunk.offset != s.received[chunk.id - 1] || chunk.offset > row.size
                        || chunk.bytes.size() > row.size - chunk.offset || chunk.bytes.size() > server::browser_chunk_size
                        || (chunk.bytes.empty() && row.size)) { throw std::runtime_error("Invalid resource chunk length"); }
                    const auto partial = s.directory / "incomplete" / std::to_string(chunk.id);
                    std::ofstream file{partial, std::ios::binary | (chunk.offset ? std::ios::app : std::ios::trunc)};
                    file.write(chunk.bytes.data(), static_cast<std::streamsize>(chunk.bytes.size()));
                    file.close();
                    if (!file) { throw std::runtime_error("Cannot write resource cache (storage unavailable or full)"); }
                    s.received[chunk.id - 1] += static_cast<uint32_t>(chunk.bytes.size());
                    if (s.received[chunk.id - 1] == row.size) {
                        if (std::filesystem::file_size(partial) != row.size) { throw std::runtime_error("Incomplete resource cache file"); }
                        const auto target = resource_path(s, row);
                        std::filesystem::create_directories(target.parent_path());
                        std::filesystem::rename(partial, target);
                        s.complete[chunk.id - 1] = 1;
                        std::erase(s.queued, chunk.id);
                        if (row.format == "tiles") { s.completed_maps.push_back(row.id); }
                        if (s.phase == BrowserPhase::assets) { s.changed = true; }
                    }
                }
                if (s.phase == BrowserPhase::assets && s.queued.empty()) {
                    s.phase = BrowserPhase::finalize;
                    s.changed = true;
                }
            }
        }
        return true;
    } catch (const std::exception& ex) {
        fail_browser_session(s, ex.what());
        return false;
    }
}

bool complete_browser_invalidations(BrowserSession& s, std::span<const uint32_t> released, std::string& error)
{
    error.clear();
    if (!s.revision_update || released.size() != s.invalidation_resources.size()) {
        error = "Resource invalidation release set does not match the pending revision";
        return false;
    }
    for (size_t i = 0; i < released.size(); ++i) {
        if (std::ranges::find(s.invalidation_resources, released[i]) == s.invalidation_resources.end()
            || std::ranges::find(released.first(i), released[i]) != released.begin() + i) {
            error = "Resource invalidation release set is unknown or repeated";
            return false;
        }
    }
    try {
        publish_revision(s);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        fail_browser_session(s, error);
        return false;
    }
}

namespace {
void append_item_reference(const nlohmann::json& value, std::vector<Resource>& output)
{
    if (value.is_string()) {
        const auto& name = value.get_ref<const std::string&>();
        if (name.empty() || name.size() > Resref::maximum_size || name.find_first_of("/\\:") != name.npos) { throw std::runtime_error("Invalid item resource reference"); }
        output.emplace_back(name, ResourceType::uti);
    }
}

void json_item_references(const nlohmann::json& document, std::vector<Resource>& output)
{
    // Embedded instance objects can themselves own inventories. Traverse stored
    // JSON nodes once; interpret only the serializer's typed component fields.
    std::vector<const nlohmann::json*> pending{&document};
    while (!pending.empty()) {
        const auto& value = *pending.back();
        pending.pop_back();
        if (value.is_object()) {
            const auto components = value.find("components");
            if (components != value.end() && components->is_object()) {
                const auto inventory = [&](const nlohmann::json& rows) {
                    if (!rows.is_array()) { throw std::runtime_error("Invalid inventory rows"); }
                    for (const auto& row : rows) {
                        append_item_reference(row.at("item"), output);
                    }
                };
                if (const auto rows = components->find("inventory"); rows != components->end()) { inventory(*rows); }
                if (const auto slots = components->find("equipment"); slots != components->end() && !slots->is_null()) {
                    if (!slots->is_object()) { throw std::runtime_error("Invalid equipment rows"); }
                    for (const auto& item : *slots) {
                        append_item_reference(item, output);
                    }
                }
                if (const auto store = components->find("store_inventory"); store != components->end()) {
                    if (!store->is_object()) { throw std::runtime_error("Invalid store inventories"); }
                    for (const auto* section : {"armor", "miscellaneous", "potions", "rings", "weapons"}) {
                        inventory(store->at(section));
                    }
                }
            }
        }
        if (value.is_object() || value.is_array()) {
            for (const auto& child : value) {
                if (child.is_structured()) { pending.push_back(&child); }
            }
        }
    }
}

void gff_item_references(const GffStruct& top, std::vector<Resource>& output)
{
    // Blueprint inventories/equipment contain ResRefs; instance lists embed the
    // full item and need no separate blueprint to deserialize/render that item.
    const auto collect = [&](const GffStruct& object) {
        for (const auto& [list_name, field] : {std::pair{"ItemList", "InventoryRes"}, std::pair{"Equip_ItemList", "EquippedRes"}}) {
            const auto list = object[list_name];
            for (size_t i = 0; i < list.size(); ++i) {
                const auto entry = list[i];
                if (entry[field].valid()) {
                    Resref name;
                    if (!entry.get_to(field, name)) { throw std::runtime_error("Invalid blueprint item reference"); }
                    if (name.length()) { output.emplace_back(name, ResourceType::uti); }
                }
            }
        }
    };
    collect(top);
    const auto stores = top["StoreList"];
    if (stores.size() > 5) { throw std::runtime_error("Invalid store inventory count"); }
    for (size_t i = 0; i < stores.size(); ++i) {
        const auto bucket = stores[i];
        if (bucket["StoreList"].valid()) { throw std::runtime_error("Nested store inventory"); }
        collect(bucket);
    }
}
}

bool prepare_browser_resources(BrowserSession& s, std::span<const uint32_t> ids, std::string& error)
{
    error.clear();
    if (s.revision_update) { return false; }
    try {
        struct Visit {
            uint32_t id;
            bool leaving = false;
        };
        std::vector<Visit> pending;
        std::vector<uint8_t> state(s.catalog.size());
        for (auto id : ids) {
            if (!id || id > s.catalog.size()) { throw std::runtime_error("Unknown selected resource"); }
            if (s.catalog[id - 1].format == "gff") { throw std::runtime_error("Native JSON project resource required; import this resource before opening it: " + s.catalog[id - 1].path); }
            pending.push_back({id});
        }
        bool ready = true;
        while (!pending.empty()) {
            const auto visit = pending.back();
            pending.pop_back();
            const auto index = visit.id - 1;
            if (visit.leaving) {
                state[index] = 2;
                continue;
            }
            if (state[index] == 1) { throw std::runtime_error("Cyclic item blueprint references"); }
            if (state[index] == 2) { continue; }
            if (s.catalog[index].format == "gff") { throw std::runtime_error("Native JSON project resource required; import this resource before opening it: " + s.catalog[index].path); }
            if (!s.complete[index]) {
                request_browser_resources(s, std::span{&visit.id, 1});
                ready = false;
                continue;
            }
            if (!s.references_checked[index]) {
                s.references[index].clear();
                const auto& row = s.catalog[index];
                std::vector<Resource> references;
                const bool document = row.type == ResourceType::caf || row.type == ResourceType::utc
                    || row.type == ResourceType::uti || row.type == ResourceType::utp || row.type == ResourceType::utm;
                if (document) {
                    auto bytes = ResourceData::from_file(resource_path(s, row));
                    if (row.format != "json") { throw std::runtime_error("Native JSON project document required"); }
                    json_item_references(nlohmann::json::parse(bytes.bytes.string_view()), references);
                }
                struct Reference {
                    Resource key;
                    bool leaving = false;
                };
                std::vector<Reference> local;
                for (const auto& resource : references) {
                    local.push_back({resource});
                }
                absl::flat_hash_set<Resource> active, complete;
                while (!local.empty()) {
                    const auto ref = local.back();
                    local.pop_back();
                    if (ref.leaving) {
                        active.erase(ref.key);
                        complete.insert(ref.key);
                        continue;
                    }
                    if (active.contains(ref.key)) { throw std::runtime_error("Cyclic installed item references"); }
                    if (complete.contains(ref.key)) { continue; }
                    bool module_resource = false;
                    if (kernel::resman().module_can_override(ref.key) || !kernel::resman().module_container()) {
                        for (const auto& candidate : s.catalog) {
                            if (candidate.format != "tiles" && Resource::from_path(candidate.path) == ref.key) {
                                s.references[index].push_back(candidate.id);
                                module_resource = true;
                            }
                        }
                    }
                    if (module_resource) {
                        complete.insert(ref.key);
                        continue;
                    }
                    auto data = kernel::resman().demand(ref.key);
                    if (data.bytes.size() == 0) { throw std::runtime_error("Missing referenced item: " + ref.key.filename()); }
                    std::vector<Resource> children;
                    if (data.bytes.string_view().starts_with("UTI")) {
                        ResourceLayer layer = ResourceLayer::unknown;
                        (void)kernel::resman().resource_layers(std::span{&ref.key, 1}, std::span{&layer, 1});
                        if (layer != ResourceLayer::module_dependency && layer != ResourceLayer::base) {
                            throw std::runtime_error("Legacy item blueprint requires an installed HAK/base resource: " + ref.key.filename());
                        }
                        Gff archive{std::move(data)};
                        if (!archive.valid()) { throw std::runtime_error("Invalid installed item blueprint"); }
                        gff_item_references(archive.toplevel(), children);
                    } else {
                        json_item_references(nlohmann::json::parse(data.bytes.string_view()), children);
                    }
                    active.insert(ref.key);
                    local.push_back({ref.key, true});
                    for (const auto& child : children) {
                        local.push_back({child});
                    }
                }
                s.references_checked[index] = 1;
            }
            state[index] = 1;
            pending.push_back({visit.id, true});
            for (auto child : s.references[index]) {
                pending.push_back({child});
            }
        }
        return ready;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool mount_browser_resources(BrowserSession& s, ObjectHandle& module_object, std::string& error)
{
    if (s.revision_update || s.phase != BrowserPhase::finalize) {
        error = "Startup assets are incomplete";
        return false;
    }
    try {
        const auto module = std::ranges::find_if(s.catalog, [](const auto& row) { return row.type == ResourceType::ifo && row.format == "json"; });
        if (module == s.catalog.end() || !s.complete[module->id - 1]) { throw std::runtime_error("Server module metadata missing"); }
        const nlohmann::json manifest{{"format", "rollnw.module"}, {"version", 1}, {"name", "Server workspace"}, {"module", module->path}};
        std::ofstream file{s.resources_path / "rollnw.json"};
        file << manifest.dump();
        file.close();
        if (!file) { throw std::runtime_error("Cannot write session resource manifest"); }
        kernel::ModuleLoadOptions options;
        options.require_dependencies = true;
        options.require_native_module = true;
        auto published = s.complete;
        auto* loaded = kernel::load_module(s.resources_path, false, options);
        if (!loaded || loaded->haks != s.dependencies.haks || loaded->tlk != s.dependencies.tlk) { throw std::runtime_error("Module metadata and dependency declaration do not match"); }
        module_object = loaded->handle();
        s.published = std::move(published);
        s.phase = BrowserPhase::ready;
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        fail_browser_session(s, error);
        return false;
    }
}

bool publish_browser_resources(BrowserSession& s, ResourceManager& resources, std::string& error)
{
    error.clear();
    try {
        if (s.revision_update || s.phase != BrowserPhase::ready || s.complete.size() != s.catalog.size()
            || s.published.size() != s.catalog.size() || !resources.module_container()
            || !resources.is_frozen() || !dynamic_cast<const StaticDirectory*>(resources.module_container())
            || !std::filesystem::equivalent(resources.module_container()->path(), s.resources_path)) {
            throw std::runtime_error("Resource publication requires the active session module registry");
        }
        bool refresh = false;
        for (size_t i = 0; i < s.catalog.size(); ++i) {
            refresh |= s.catalog[i].format != "tiles" && s.complete[i] && !s.published[i];
        }
        if (!refresh) { return true; }
        for (size_t i = 0; i < s.catalog.size(); ++i) {
            const auto& row = s.catalog[i];
            if (!s.complete[i] || row.format == "tiles") { continue; }
            if (row.id != i + 1 || !server::valid_catalog_path(row.path)
                || !std::filesystem::is_regular_file(resource_path(s, row))
                || std::filesystem::file_size(resource_path(s, row)) != row.size) {
                throw std::runtime_error("Completed resource missing or changed in cache; reconnect to acquire it again");
            }
        }
        auto published = s.complete; // All allocation precedes registry publication.
        if (!resources.refresh_module_resources(error)) { return false; }
        s.published = std::move(published);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

ProjectTreeResult browser_project_tree(const BrowserSession& s, std::string_view query)
{
    ProjectTreeResult result;
    result.ok = s.phase == BrowserPhase::ready || (s.phase == BrowserPhase::failed && !s.catalog.empty());
    result.root = {.id = ".", .label = "Resources", .path = s.resources_path, .kind = ProjectTreeNodeKind::directory};
    if (!result.ok) {
        result.message = "Waiting for server resources";
        return result;
    }
    const auto filter = lower(std::string{query});
    for (const auto& r : s.catalog) {
        if (r.format == "tiles" || r.format == "deleted" || (!filter.empty() && lower(r.path + " " + r.name).find(filter) == std::string::npos)) { continue; }
        auto* parent = &result.root;
        std::filesystem::path relative;
        const std::filesystem::path path{r.path};
        for (const auto& part : path.parent_path()) {
            relative /= part;
            auto found = std::ranges::find_if(parent->children, [&](const auto& child) { return child.relative_path == relative; });
            if (found == parent->children.end()) {
                parent->children.push_back({.id = relative.generic_string(), .label = part.string(), .path = s.resources_path / relative, .relative_path = relative, .kind = ProjectTreeNodeKind::directory});
                found = parent->children.end() - 1;
                ++result.node_count;
            }
            parent = &*found;
        }
        // ARE's GIT/GIC companions remain server-side; the tree uses the same
        // single area row as the local browser.
        if (r.type == ResourceType::git || r.type == ResourceType::gic) { continue; }
        parent->children.push_back({.id = r.path, .label = r.name, .path = s.resources_path / path, .relative_path = path, .resource_type = std::string{ResourceType::to_string(static_cast<ResourceType::type>(r.type))}, .detail = r.path, .kind = project_resource_is_area(path) ? ProjectTreeNodeKind::area : ProjectTreeNodeKind::resource});
        ++result.node_count;
    }
    sort_project_tree_children(result.root.children);
    return result;
}
} // namespace nw::toolset
