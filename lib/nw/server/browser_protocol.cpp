#include "browser_protocol.hpp"
#include "../i18n/Language.hpp"
#include "../util/utf8.hpp"
#include "protocol_json.hpp"
#include "view_interest.hpp"
#include "view_transfer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>

namespace nw::server {
namespace {
using Json = nlohmann::json;
constexpr std::array kinds{"browse_ready", "browse_catalog_request", "browse_catalog", "browse_resources_request", "browse_chunks", "browse_view_capabilities_request", "browse_view_capabilities", "browse_area_open", "browse_area_failed", "browse_module_open", "browse_module_failed", "browse_object_open", "browse_object_failed", "browse_resource_patch", "browse_revision_ack", "browse_resource_retry"};

bool content_kind(BrowserMessageKind kind)
{
    switch (kind) {
    case BrowserMessageKind::ready:
    case BrowserMessageKind::catalog_request:
    case BrowserMessageKind::catalog:
    case BrowserMessageKind::resources_request:
    case BrowserMessageKind::chunks:
    case BrowserMessageKind::resource_patch:
    case BrowserMessageKind::revision_ack:
    case BrowserMessageKind::resource_retry:
        return true;
    default:
        return false;
    }
}

bool text(const Json& value, std::string& output, size_t limit)
{
    if (!value.is_string()) { return false; }
    output = value.get<std::string>();
    return !output.empty() && output.size() <= limit && string::valid_utf8(output)
        && std::ranges::none_of(output, [](unsigned char ch) { return ch < 32 || ch == 127; });
}

bool decode(const Json& j, BrowserMessage& out)
{
    using detail::fields;
    using detail::identity;
    using detail::number;
    uint32_t version = 0;
    if (!j.is_object() || !j.contains("version") || !number(j["version"], version) || version != browser_version
        || !j.contains("kind") || !j["kind"].is_string() || !j.contains("world") || !identity(j["world"], out.world) || !out.world
        || !j.contains("generation") || !identity(j["generation"], out.generation) || !out.generation
        || !j.contains("request") || !identity(j["request"], out.request)) { return false; }
    const auto found = std::ranges::find(kinds, j["kind"].get<std::string>());
    if (found == kinds.end()) { return false; }
    out.kind = static_cast<BrowserMessageKind>(found - kinds.begin());
    if (content_kind(out.kind)
        && (!j.contains("content_revision") || !identity(j["content_revision"], out.content_revision) || !out.content_revision)) { return false; }
    if (out.kind == BrowserMessageKind::ready) {
        return fields(j, {"version", "kind", "world", "generation", "request", "content_revision", "total"}) && !out.request
            && number(j["total"], out.total) && out.total > 0 && out.total <= browser_catalog_limit;
    }
    if (out.kind == BrowserMessageKind::revision_ack) {
        return !out.request && fields(j, {"version", "kind", "world", "generation", "request", "content_revision"});
    }
    if (out.kind == BrowserMessageKind::resource_patch) {
        const bool has_added = j.contains("added");
        const bool has_removed = j.contains("removed");
        for (const auto& [key, _] : j.items()) {
            if (key != "version" && key != "kind" && key != "world" && key != "generation" && key != "request"
                && key != "content_revision" && key != "previous_revision" && key != "rows"
                && key != "added" && key != "removed") { return false; }
        }
        if (out.request || !j.contains("previous_revision") || !j.contains("rows")
            || !identity(j["previous_revision"], out.previous_revision) || !out.previous_revision
            || out.previous_revision == UINT64_MAX || out.content_revision != out.previous_revision + 1
            || !j["rows"].is_array() || (has_added && !j["added"].is_array()) || (has_removed && !j["removed"].is_array())) { return false; }
        const size_t total_changes = j["rows"].size() + (has_added ? j["added"].size() : 0) + (has_removed ? j["removed"].size() : 0);
        if (!total_changes || total_changes > browser_patch_limit) { return false; }
        for (const auto& value : j["rows"]) {
            ResourcePatchRow row;
            if (!fields(value, {"id", "size", "name", "content_changed"})
                || !number(value["id"], row.id) || !row.id || row.id > browser_catalog_limit
                || !number(value["size"], row.size) || row.size > browser_resource_limit
                || !text(value["name"], row.name, 512) || !value["content_changed"].is_boolean()
                || std::ranges::any_of(out.patches, [&](const auto& prior) { return prior.id == row.id; })) { return false; }
            row.content_changed = value["content_changed"].get<bool>();
            out.patches.push_back(std::move(row));
        }
        if (has_added) {
            for (const auto& row : j["added"]) {
                CatalogResource r;
                if (!fields(row, {"id", "size", "type", "path", "name", "format", "startup"})
                    || !number(row["id"], r.id) || !r.id || r.id > browser_catalog_limit
                    || (!out.added.empty() && r.id != out.added.back().id + 1)
                    || !number(row["size"], r.size) || r.size > browser_resource_limit
                    || !number(row["type"], r.type) || r.type > 65535
                    || !text(row["path"], r.path, 1024) || !valid_catalog_path(r.path)
                    || !text(row["name"], r.name, 512) || !text(row["format"], r.format, 8)
                    || (r.format != "json" && r.format != "gff" && r.format != "binary" && r.format != "tiles")
                    || !row["startup"].is_boolean()
                    || std::ranges::any_of(out.patches, [&](const auto& p) { return p.id == r.id; })) { return false; }
                r.startup = row["startup"].get<bool>();
                out.added.push_back(std::move(r));
            }
        }
        if (has_removed) {
            for (const auto& value : j["removed"]) {
                uint32_t id = 0;
                if (!number(value, id) || !id || id > browser_catalog_limit
                    || std::ranges::find(out.removed, id) != out.removed.end()
                    || std::ranges::any_of(out.patches, [&](const auto& p) { return p.id == id; })
                    || std::ranges::any_of(out.added, [&](const auto& a) { return a.id == id; })) { return false; }
                out.removed.push_back(id);
            }
        }
        return true;
    }
    if (!out.request) { return false; }
    if (out.kind == BrowserMessageKind::resource_retry) {
        return fields(j, {"version", "kind", "world", "generation", "request", "content_revision", "previous_revision"})
            && identity(j["previous_revision"], out.previous_revision) && out.previous_revision
            && out.previous_revision <= out.content_revision;
    }
    if (out.kind == BrowserMessageKind::view_capabilities_request) {
        if (j.contains("transfer_window")) {
            return fields(j, {"version", "kind", "world", "generation", "request", "transfer_window"})
                && number(j["transfer_window"], out.transfer_window)
                && out.transfer_window > 0 && valid_view_transfer_window(out.transfer_window);
        }
        return fields(j, {"version", "kind", "world", "generation", "request"});
    }
    if (out.kind == BrowserMessageKind::view_capabilities) {
        const bool has_window = j.contains("transfer_window");
        const bool ok_fields = has_window
            ? fields(j, {"version", "kind", "world", "generation", "request", "capabilities", "interest_revision", "transfer_window"})
            : fields(j, {"version", "kind", "world", "generation", "request", "capabilities", "interest_revision"});
        return ok_fields
            && number(j["capabilities"], out.capabilities) && !(out.capabilities & ~view_read_capabilities_mask)
            && number(j["interest_revision"], out.interest_revision) && out.interest_revision <= UINT16_MAX
            && (!has_window
                || (number(j["transfer_window"], out.transfer_window)
                    && out.transfer_window > 0 && valid_view_transfer_window(out.transfer_window)));
    }
    if (out.kind == BrowserMessageKind::module_open || out.kind == BrowserMessageKind::module_failed) {
        if (out.request > INT64_MAX) { return false; }
        if (out.kind == BrowserMessageKind::module_open) {
            return fields(j, {"version", "kind", "world", "generation", "request", "language"})
                && number(j["language"], out.language) && !Language::to_string(static_cast<LanguageID>(out.language)).empty();
        }
        return fields(j, {"version", "kind", "world", "generation", "request", "status"})
            && number(j["status"], out.status) && out.status >= 1 && out.status <= 5;
    }
    if (out.kind == BrowserMessageKind::area_open || out.kind == BrowserMessageKind::area_failed
        || out.kind == BrowserMessageKind::object_open || out.kind == BrowserMessageKind::object_failed) {
        if (out.request > INT64_MAX || !j.contains("resource") || !number(j["resource"], out.resource)
            || !out.resource || out.resource > browser_catalog_limit) { return false; }
        if (out.kind == BrowserMessageKind::area_open) {
            if (!fields(j, {"version", "kind", "world", "generation", "request", "resource", "toolset", "spatial_updates", "tile_updates", "membership_updates"})
                || !j["toolset"].is_boolean() || !j["spatial_updates"].is_boolean() || !j["tile_updates"].is_boolean() || !j["membership_updates"].is_boolean()) { return false; }
            out.toolset = j["toolset"].get<bool>();
            out.spatial_updates = j["spatial_updates"].get<bool>();
            out.tile_updates = j["tile_updates"].get<bool>();
            out.membership_updates = j["membership_updates"].get<bool>();
            return (!out.tile_updates || out.spatial_updates) && (!out.membership_updates || out.tile_updates);
        }
        if (out.kind == BrowserMessageKind::object_open) {
            return fields(j, {"version", "kind", "world", "generation", "request", "resource"});
        }
        return fields(j, {"version", "kind", "world", "generation", "request", "resource", "status"})
            && number(j["status"], out.status) && out.status >= 1 && out.status <= 5;
    }
    if (out.kind == BrowserMessageKind::catalog_request) {
        return fields(j, {"version", "kind", "world", "generation", "request", "content_revision", "offset"})
            && number(j["offset"], out.offset) && out.offset < browser_catalog_limit;
    }
    if (out.kind == BrowserMessageKind::catalog) {
        if (!fields(j, {"version", "kind", "world", "generation", "request", "content_revision", "offset", "total", "rows"})
            || !number(j["offset"], out.offset) || !number(j["total"], out.total)
            || !out.total || out.total > browser_catalog_limit || out.offset >= out.total
            || !j["rows"].is_array() || j["rows"].empty() || j["rows"].size() > browser_page_size
            || j["rows"].size() > out.total - out.offset) { return false; }
        for (const auto& row : j["rows"]) {
            CatalogResource r;
            if (!fields(row, {"id", "size", "type", "path", "name", "format", "startup"})
                || !number(row["id"], r.id) || r.id != out.offset + out.catalog.size() + 1
                || !number(row["size"], r.size) || r.size > browser_resource_limit
                || !number(row["type"], r.type) || r.type > 65535
                || !text(row["path"], r.path, 1024) || !valid_catalog_path(r.path)
                || !text(row["name"], r.name, 512) || !text(row["format"], r.format, 8)
                || (r.format != "json" && r.format != "gff" && r.format != "binary" && r.format != "tiles" && r.format != "deleted")
                || !row["startup"].is_boolean()
                || (r.format == "deleted" && (r.size != 0 || row["startup"].get<bool>()))) { return false; }
            r.startup = row["startup"].get<bool>();
            out.catalog.push_back(std::move(r));
        }
        return true;
    }
    if ((out.kind != BrowserMessageKind::resources_request && out.kind != BrowserMessageKind::chunks)
        || !fields(j, {"version", "kind", "world", "generation", "request", "content_revision", "rows"})
        || !j["rows"].is_array() || j["rows"].empty() || j["rows"].size() > browser_request_limit) { return false; }
    for (const auto& row : j["rows"]) {
        uint32_t id = 0, offset = 0;
        if (!row.is_object() || !row.contains("id") || !number(row["id"], id) || !id || id > browser_catalog_limit
            || !row.contains("offset") || !number(row["offset"], offset) || offset > browser_resource_limit) { return false; }
        if (out.kind == BrowserMessageKind::resources_request) {
            if (!fields(row, {"id", "offset"}) || std::ranges::any_of(out.resources, [id](const auto& r) { return r.id == id; })) { return false; }
            out.resources.push_back({id, offset});
        } else {
            if (!fields(row, {"id", "offset", "data"}) || !row["data"].is_string()
                || std::ranges::any_of(out.chunks, [id](const auto& r) { return r.id == id; })) { return false; }
            const auto& hex = row["data"].get_ref<const std::string&>();
            if (hex.size() > 2 * browser_chunk_size || hex.size() % 2) { return false; }
            ResourceChunk r{id, offset, {}};
            if (!detail::decode_hex_bytes(hex, r.bytes)) { return false; }
            out.chunks.push_back(std::move(r));
        }
    }
    return true;
}
} // namespace

bool valid_resource_patches(std::span<const ResourcePatchRow> rows) noexcept
{
    if (rows.empty() || rows.size() > browser_patch_limit) { return false; }
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (!row.id || row.id > browser_catalog_limit || row.size > browser_resource_limit
            || row.name.empty() || row.name.size() > 512 || !string::valid_utf8(row.name)
            || std::ranges::any_of(row.name, [](unsigned char ch) { return ch < 32 || ch == 127; })
            || std::ranges::any_of(rows.first(i), [&](const auto& before) { return before.id == row.id; })) { return false; }
    }
    return true;
}

bool valid_catalog_path(std::string_view path)
{
    if (path.empty() || path.size() > 1024 || path.front() == '/' || path.back() == '/' || path.find_first_of("\\:") != path.npos) { return false; }
    while (!path.empty()) {
        const auto end = path.find('/');
        const auto part = path.substr(0, end);
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' '
            || std::ranges::any_of(part, [](unsigned char c) { return c < 32 || c == 127; })) { return false; }
        if (end == path.npos) { break; }
        path.remove_prefix(end + 1);
    }
    return true;
}

bool decode_browser_documents(std::span<const Json> input, std::span<BrowserMessage> output)
{
    if (input.size() != output.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = {};
        BrowserMessage row;
        if (!decode(input[i], row)) {
            valid = false;
        } else {
            output[i] = std::move(row);
        }
    }
    return valid;
}

bool decode_browser_messages(std::span<const std::string_view> input, std::span<BrowserMessage> output)
{
    if (input.size() != output.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        Json document;
        output[i] = {};
        if (!detail::read_json(input[i], document) || !decode_browser_documents({&document, 1}, output.subspan(i, 1))) { valid = false; }
    }
    return valid;
}

bool encode_browser_messages(std::span<const BrowserMessage> input, std::span<std::string> output)
{
    if (input.size() != output.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        output[i].clear();
        const auto& row = input[i];
        const auto kind = static_cast<size_t>(row.kind);
        if (kind >= kinds.size()) {
            valid = false;
            continue;
        }
        if (row.kind == BrowserMessageKind::resource_patch) {
            const size_t total_changes = row.patches.size() + row.added.size() + row.removed.size();
            if (!total_changes || total_changes > browser_patch_limit
                || (!row.patches.empty() && !valid_resource_patches(row.patches))) {
                valid = false;
                continue;
            }
        }
        Json j{{"version", browser_version}, {"kind", kinds[kind]}, {"world", std::to_string(row.world)},
            {"generation", std::to_string(row.generation)}, {"request", std::to_string(row.request)}};
        if (content_kind(row.kind)) { j["content_revision"] = std::to_string(row.content_revision); }
        if (row.kind == BrowserMessageKind::resource_patch || row.kind == BrowserMessageKind::resource_retry) {
            j["previous_revision"] = std::to_string(row.previous_revision);
        }
        if (row.kind == BrowserMessageKind::ready || row.kind == BrowserMessageKind::catalog) { j["total"] = row.total; }
        if (row.kind == BrowserMessageKind::catalog || row.kind == BrowserMessageKind::catalog_request) { j["offset"] = row.offset; }
        if (row.kind == BrowserMessageKind::resource_patch) {
            j["rows"] = Json::array();
            for (const auto& r : row.patches) {
                j["rows"].push_back({{"id", r.id}, {"size", r.size}, {"name", r.name}, {"content_changed", r.content_changed}});
            }
            if (!row.added.empty()) {
                j["added"] = Json::array();
                for (const auto& r : row.added) {
                    j["added"].push_back({{"id", r.id}, {"size", r.size}, {"type", r.type}, {"path", r.path}, {"name", r.name}, {"format", r.format}, {"startup", r.startup}});
                }
            }
            if (!row.removed.empty()) {
                j["removed"] = Json::array();
                for (auto id : row.removed) {
                    j["removed"].push_back(id);
                }
            }
        } else if (row.kind == BrowserMessageKind::catalog) {
            j["rows"] = Json::array();
            for (const auto& r : row.catalog) {
                j["rows"].push_back({{"id", r.id}, {"size", r.size}, {"type", r.type}, {"path", r.path}, {"name", r.name}, {"format", r.format}, {"startup", r.startup}});
            }
        } else if (row.kind == BrowserMessageKind::resources_request) {
            j["rows"] = Json::array();
            for (const auto& r : row.resources) {
                j["rows"].push_back({{"id", r.id}, {"offset", r.offset}});
            }
        } else if (row.kind == BrowserMessageKind::chunks) {
            j["rows"] = Json::array();
            for (const auto& r : row.chunks) {
                if (r.bytes.size() > browser_chunk_size) {
                    valid = false;
                    break;
                }
                auto hex = detail::encode_hex_bytes(r.bytes);
                j["rows"].push_back({{"id", r.id}, {"offset", r.offset}, {"data", std::move(hex)}});
            }
        }
        if (row.kind == BrowserMessageKind::view_capabilities) {
            j["capabilities"] = row.capabilities;
            j["interest_revision"] = row.interest_revision;
        }
        if ((row.kind == BrowserMessageKind::view_capabilities_request || row.kind == BrowserMessageKind::view_capabilities)
            && row.transfer_window != 0) {
            if (!valid_view_transfer_window(row.transfer_window)) {
                valid = false;
                break;
            }
            j["transfer_window"] = row.transfer_window;
        }
        if (row.kind == BrowserMessageKind::area_open || row.kind == BrowserMessageKind::area_failed
            || row.kind == BrowserMessageKind::object_open || row.kind == BrowserMessageKind::object_failed) { j["resource"] = row.resource; }
        if (row.kind == BrowserMessageKind::area_open) {
            j["toolset"] = row.toolset;
            j["spatial_updates"] = row.spatial_updates;
            j["tile_updates"] = row.tile_updates;
            j["membership_updates"] = row.membership_updates;
        }
        if (row.kind == BrowserMessageKind::area_failed || row.kind == BrowserMessageKind::module_failed || row.kind == BrowserMessageKind::object_failed) { j["status"] = row.status; }
        if (row.kind == BrowserMessageKind::module_open) { j["language"] = row.language; }
        BrowserMessage checked;
        if (!decode(j, checked) || !detail::write(j, output[i])) {
            output[i].clear();
            valid = false;
        }
    }
    return valid;
}
} // namespace nw::server
