#include "workspace_protocol.hpp"

#include "../i18n/Language.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"
#include "browser_protocol.hpp"
#include "protocol.hpp"
#include "protocol_json.hpp"
#include "workspace_files.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>

namespace nw::server {
namespace {
using Json = nlohmann::json;
using detail::fields;
using detail::identity;
using detail::number;
constexpr std::array operations{"set_localized_texts", "set_text_strrefs", "undo_operations", "redo_operations"};
constexpr std::array outcomes{"pending", "committed", "rejected", "not_committed", "expired"};
constexpr std::array stream_kinds{"discover", "open_stream", "resume_stream", "stream_opened", "stream_resumed"};
constexpr std::array stream_statuses{"ok", "busy", "denied", "unavailable"};
constexpr std::array lifecycle_kinds{
    "create_areas",
    "delete_areas",
    "create_blueprints",
    "save_as_blueprints",
    "update_blueprints",
    "scan_blueprint_references",
    "apply_blueprint_references",
    "cancel_blueprint_references",
    "restore_blueprint_references",
    "set_preview_test_actor",
    "get_preview_test_actor",
};

bool valid_utf8_field(std::string_view value, size_t limit, bool allow_empty = false)
{
    if ((!allow_empty && value.empty()) || value.size() > limit || !nw::string::valid_utf8(value)) { return false; }
    return std::ranges::none_of(value, [](unsigned char c) { return c < 32 || c == 127; });
}

bool valid_operation_id(std::string_view value, bool allow_empty = false)
{
    if (value.empty()) { return allow_empty; }
    if (value.size() > 128) { return false; }
    return std::ranges::all_of(value, [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

bool read_lifecycle_kind(const Json& value, WorkspaceLifecycleKind& out)
{
    if (!value.is_string()) { return false; }
    const auto found = std::ranges::find(lifecycle_kinds, value.get_ref<const std::string&>());
    if (found == lifecycle_kinds.end()) { return false; }
    out = static_cast<WorkspaceLifecycleKind>((found - lifecycle_kinds.begin()) + 1);
    return true;
}

bool digest(std::string_view value)
{
    return value.size() == 64 && std::ranges::all_of(value, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
bool string(const Json& value, std::string& output, size_t limit)
{
    if (!value.is_string() || value.get_ref<const std::string&>().size() > limit) { return false; }
    output = value.get<std::string>();
    return true;
}
bool hash(const Json& value, std::string& output)
{
    return string(value, output, 64) && digest(output);
}
bool counter(const Json& value, uint64_t& output, bool zero = false)
{
    return identity(value, output) && (zero || output != 0) && output <= INT64_MAX;
}
bool signed_counter(const Json& value, int64_t& output, bool zero = false)
{
    uint64_t decoded = 0;
    if (!counter(value, decoded, zero)) { return false; }
    output = static_cast<int64_t>(decoded);
    return true;
}
bool envelope(const Json& j, std::string_view kind, uint32_t expected_version = workspace_protocol_version)
{
    uint32_t version = 0;
    return j.is_object() && j.contains("protocol") && j["protocol"] == "workspace"
        && j.contains("version") && number(j["version"], version) && version == expected_version
        && j.contains("kind") && j["kind"].is_string() && j["kind"].get_ref<const std::string&>() == kind;
}
Json envelope(std::string_view kind)
{
    return {{"protocol", "workspace"}, {"version", workspace_protocol_version}, {"kind", kind}};
}

bool read_lifecycle_request(const Json& j, WorkspaceLifecycleRequest& out)
{
    if (!envelope(j, "lifecycle_request") || !j.contains("request") || !j.contains("world")
        || !j.contains("generation") || !j.contains("content_revision") || !j.contains("action")) { return false; }
    if (!counter(j["request"], out.request) || !identity(j["world"], out.world) || !out.world
        || !identity(j["generation"], out.catalog_generation) || !out.catalog_generation
        || !identity(j["content_revision"], out.content_revision) || !out.content_revision
        || !read_lifecycle_kind(j["action"], out.kind)) { return false; }
    const auto check_int32 = [](const Json& v, int32_t& dst) {
        if (!v.is_number_integer()) { return false; }
        const auto n = v.get<int64_t>();
        if (n < INT32_MIN || n > INT32_MAX) { return false; }
        dst = static_cast<int32_t>(n);
        return true;
    };
    switch (out.kind) {
    case WorkspaceLifecycleKind::create_areas: {
        if (!fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action", "rows"})
            || !j["rows"].is_array() || j["rows"].empty() || j["rows"].size() > workspace_lifecycle_batch_limit) { return false; }
        for (const auto& r : j["rows"]) {
            WorkspaceAreaCreateRow row;
            if (!fields(r, {"directory", "resref", "name", "tileset", "width", "height"})
                || !string(r["directory"], row.directory, 1024) || !valid_utf8_field(row.directory, 1024, true)
                || !string(r["resref"], row.resref, 246) || !valid_utf8_field(row.resref, 246)
                || !string(r["name"], row.name, 512) || !valid_utf8_field(row.name, 512)
                || !string(r["tileset"], row.tileset, 64) || !valid_utf8_field(row.tileset, 64)
                || !check_int32(r["width"], row.width) || !check_int32(r["height"], row.height)) { return false; }
            out.areas.push_back(std::move(row));
        }
        return true;
    }
    case WorkspaceLifecycleKind::delete_areas: {
        if (!fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action", "rows"})
            || !j["rows"].is_array() || j["rows"].empty() || j["rows"].size() > workspace_lifecycle_batch_limit) { return false; }
        for (const auto& r : j["rows"]) {
            WorkspaceAreaDeleteRow row;
            if (!fields(r, {"resource_id", "expected_path"})
                || !number(r["resource_id"], row.resource_id) || !row.resource_id || row.resource_id > browser_catalog_limit
                || !string(r["expected_path"], row.expected_path, 1024) || !valid_catalog_path(row.expected_path)) { return false; }
            out.deletions.push_back(std::move(row));
        }
        return true;
    }
    case WorkspaceLifecycleKind::create_blueprints: {
        if (!fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action", "rows"})
            || !j["rows"].is_array() || j["rows"].empty() || j["rows"].size() > workspace_lifecycle_batch_limit) { return false; }
        for (const auto& r : j["rows"]) {
            WorkspaceBlueprintCreateRow row;
            if (!fields(r, {"resource_type", "directory", "resref", "name", "last_name", "race", "class_id", "base_item"})
                || !number(r["resource_type"], row.resource_type) || row.resource_type > 65535
                || !string(r["directory"], row.directory, 1024) || !valid_utf8_field(row.directory, 1024, true)
                || !string(r["resref"], row.resref, 246) || !valid_utf8_field(row.resref, 246)
                || !string(r["name"], row.name, 512) || !valid_utf8_field(row.name, 512, true)
                || !string(r["last_name"], row.last_name, 512) || !valid_utf8_field(row.last_name, 512, true)
                || !check_int32(r["race"], row.race) || !check_int32(r["class_id"], row.class_id)
                || !check_int32(r["base_item"], row.base_item)) { return false; }
            out.blueprints.push_back(std::move(row));
        }
        return true;
    }
    case WorkspaceLifecycleKind::save_as_blueprints: {
        if (!fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action", "rows"})
            || !j["rows"].is_array() || j["rows"].empty() || j["rows"].size() > workspace_lifecycle_batch_limit) { return false; }
        for (const auto& r : j["rows"]) {
            WorkspaceBlueprintSaveAsRow row;
            uint64_t packed = 0;
            if (!fields(r, {"source", "directory", "resref"})
                || !identity(r["source"], packed) || !packed
                || !string(r["directory"], row.directory, 1024) || !valid_utf8_field(row.directory, 1024, true)
                || !string(r["resref"], row.resref, 246) || !valid_utf8_field(row.resref, 246)) { return false; }
            row.source = ObjectHandle::from_ull(packed);
            out.save_as.push_back(std::move(row));
        }
        return true;
    }
    case WorkspaceLifecycleKind::update_blueprints: {
        if (!fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action", "rows"})
            || !j["rows"].is_array() || j["rows"].empty() || j["rows"].size() > workspace_lifecycle_batch_limit) { return false; }
        for (const auto& r : j["rows"]) {
            WorkspaceBlueprintUpdateRow row;
            uint64_t packed = 0;
            if (!fields(r, {"source"}) || !identity(r["source"], packed) || !packed) { return false; }
            row.source = ObjectHandle::from_ull(packed);
            out.updates.push_back(row);
        }
        return true;
    }
    case WorkspaceLifecycleKind::scan_blueprint_references: {
        if (!fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action", "scan"})) { return false; }
        const auto& s = j["scan"];
        if (!fields(s, {"resref", "resource_type", "whole_module", "area_resource_id"})
            || !string(s["resref"], out.reference_scan.resref, 246) || !valid_utf8_field(out.reference_scan.resref, 246)
            || !number(s["resource_type"], out.reference_scan.resource_type) || out.reference_scan.resource_type > 65535
            || !s["whole_module"].is_boolean()
            || !number(s["area_resource_id"], out.reference_scan.area_resource_id)
            || out.reference_scan.area_resource_id > browser_catalog_limit) { return false; }
        out.reference_scan.whole_module = s["whole_module"].get<bool>();
        return out.reference_scan.whole_module || out.reference_scan.area_resource_id != 0;
    }
    case WorkspaceLifecycleKind::apply_blueprint_references:
    case WorkspaceLifecycleKind::cancel_blueprint_references:
    case WorkspaceLifecycleKind::restore_blueprint_references: {
        const bool allow_empty = out.kind == WorkspaceLifecycleKind::restore_blueprint_references;
        return fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action", "operation_id"})
            && string(j["operation_id"], out.operation_id, 128) && valid_operation_id(out.operation_id, allow_empty);
    }
    case WorkspaceLifecycleKind::set_preview_test_actor:
        return fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action", "actor_path"})
            && string(j["actor_path"], out.actor_path, 1024) && valid_catalog_path(out.actor_path);
    case WorkspaceLifecycleKind::get_preview_test_actor:
        return fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action"});
    }
    return false;
}

bool read_lifecycle_reply(const Json& j, WorkspaceLifecycleReply& out)
{
    if (!envelope(j, "lifecycle_reply")
        || !fields(j, {"protocol", "version", "kind", "request", "world", "generation", "content_revision", "action", "ok", "diagnostic", "result"})
        || !counter(j["request"], out.request) || !identity(j["world"], out.world) || !out.world
        || !identity(j["generation"], out.catalog_generation) || !out.catalog_generation
        || !identity(j["content_revision"], out.content_revision) || !out.content_revision
        || !read_lifecycle_kind(j["action"], out.kind) || !j["ok"].is_boolean()
        || !string(j["diagnostic"], out.diagnostic, 1024) || !nw::string::valid_utf8(out.diagnostic)) { return false; }
    const auto& r = j["result"];
    if (!fields(r, {"paths", "operation_id", "stage", "instances", "covered", "reference_uses", "actor_path"})
        || !r["paths"].is_array() || r["paths"].size() > 128
        || !string(r["operation_id"], out.operation_id, 128) || !valid_operation_id(out.operation_id, true)
        || !string(r["stage"], out.stage, 64) || !valid_utf8_field(out.stage, 64, true)
        || !counter(r["instances"], out.instances, true) || !counter(r["covered"], out.covered, true)
        || !counter(r["reference_uses"], out.reference_uses, true)
        || !string(r["actor_path"], out.actor_path, 1024)
        || (!out.actor_path.empty() && !valid_catalog_path(out.actor_path))) { return false; }
    out.ok = j["ok"].get<bool>();
    for (const auto& entry : r["paths"]) {
        std::string p;
        if (!string(entry, p, 1024) || !valid_catalog_path(p)) { return false; }
        out.paths.push_back(std::move(p));
    }
    return true;
}
bool write_strict(const Json& j, std::string& output, size_t limit = max_message_bytes)
{
    auto encoded = j.dump(); // Strict UTF-8: never alter the user's intended text.
    if (encoded.size() > limit) { return false; }
    output = std::move(encoded);
    return true;
}

template <typename Input, typename Output, typename Transform>
bool transform_rows(std::span<const Input> input, std::span<Output> output, Transform transform)
{
    if (input.size() != output.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        Output next{};
        try {
            if (transform(input[i], next)) {
                output[i] = std::move(next);
                continue;
            }
        } catch (const std::exception&) {
            // Malformed values/UTF-8 or excessive allocation never yield a row.
        }
        output[i] = {};
        valid = false;
    }
    return valid;
}

bool context(const Json& j, WorkspaceContext& output)
{
    return fields(j, {"store", "world", "grant", "schema"}) && hash(j["store"], output.store_token)
        && identity(j["world"], output.world) && output.world && counter(j["grant"], output.grant_generation)
        && hash(j["schema"], output.schema_digest);
}
Json context(const WorkspaceContext& value)
{
    return {{"store", value.store_token}, {"world", std::to_string(value.world)},
        {"grant", std::to_string(value.grant_generation)}, {"schema", value.schema_digest}};
}
bool target(const Json& row, ObjectHandle& object, WorkspaceTextField& field, uint64_t& version)
{
    uint64_t packed = 0;
    uint32_t id = 0;
    if (!row.contains("object") || !identity(row["object"], packed) || !row.contains("field") || !number(row["field"], id)
        || id < 1 || id > 3 || !row.contains("version") || !counter(row["version"], version)) { return false; }
    object = ObjectHandle::from_ull(packed);
    field = static_cast<WorkspaceTextField>(id);
    return valid_workspace_field(object, field);
}
bool texts(const Json& rows, std::vector<WorkspaceTextRow>& output, size_t limit)
{
    if (!rows.is_array() || rows.size() > limit) { return false; }
    for (const auto& row : rows) {
        WorkspaceTextRow value;
        if (!fields(row, {"object", "field", "version", "language", "feminine", "present", "text"})
            || !target(row, value.object, value.field, value.version) || !number(row["language"], value.language)
            || !row["feminine"].is_boolean() || !row["present"].is_boolean()
            || !string(row["text"], value.text, workspace_text_limit)) { return false; }
        value.feminine = row["feminine"].get<bool>();
        value.present = row["present"].get<bool>();
        const auto language = static_cast<LanguageID>(value.language);
        if (Language::to_string(language).empty() || (value.feminine && !Language::has_feminine(language))
            || (!value.present && !value.text.empty())) { return false; }
        output.push_back(std::move(value));
    }
    return true;
}
bool strrefs(const Json& rows, std::vector<WorkspaceStrrefRow>& output, size_t limit)
{
    if (!rows.is_array() || rows.size() > limit) { return false; }
    for (const auto& row : rows) {
        WorkspaceStrrefRow value;
        if (!fields(row, {"object", "field", "version", "strref"}) || !target(row, value.object, value.field, value.version)
            || !number(row["strref"], value.strref)) { return false; }
        output.push_back(value);
    }
    return true;
}
bool unique_targets(std::span<const WorkspaceTextRow> texts, std::span<const WorkspaceStrrefRow> strrefs)
{
    std::vector<std::pair<uint64_t, WorkspaceTextField>> seen;
    seen.reserve(texts.size() + strrefs.size());
    for (const auto& row : texts) {
        seen.emplace_back(row.object.to_ull(), row.field);
    }
    for (const auto& row : strrefs) {
        seen.emplace_back(row.object.to_ull(), row.field);
    }
    std::ranges::sort(seen);
    return std::ranges::adjacent_find(seen) == seen.end();
}
bool bounded_texts(std::span<const WorkspaceTextRow> input, size_t budget)
{
    for (const auto& row : input) {
        if (row.text.size() > workspace_text_limit || row.text.size() > budget) { return false; }
        budget -= row.text.size();
    }
    return true;
}
Json texts(std::span<const WorkspaceTextRow> input)
{
    auto rows = Json::array();
    for (const auto& row : input) {
        if (row.text.size() > workspace_text_limit) { throw std::runtime_error(error_with_context("Workspace text limit exceeded")); }
        rows.push_back({{"object", std::to_string(row.object.to_ull())}, {"field", static_cast<uint32_t>(row.field)},
            {"version", std::to_string(row.version)}, {"language", row.language}, {"feminine", row.feminine},
            {"present", row.present}, {"text", row.text}});
    }
    return rows;
}
Json strrefs(std::span<const WorkspaceStrrefRow> input)
{
    auto rows = Json::array();
    for (const auto& row : input) {
        rows.push_back({{"object", std::to_string(row.object.to_ull())}, {"field", static_cast<uint32_t>(row.field)},
            {"version", std::to_string(row.version)}, {"strref", row.strref}});
    }
    return rows;
}

bool read_request(const Json& j, WorkspaceEditRequest& out)
{
    if (!envelope(j, "edit") || !fields(j, {"protocol", "version", "kind", "context", "request", "operation", "rows"})
        || !context(j["context"], out.context) || !fields(j["request"], {"stream", "sequence"})
        || !signed_counter(j["request"]["stream"], out.stream) || !signed_counter(j["request"]["sequence"], out.sequence)
        || out.sequence == INT64_MAX || !j["operation"].is_string() || !j["rows"].is_array() || j["rows"].empty()) { return false; }
    const auto operation = std::ranges::find(operations, j["operation"].get<std::string>());
    if (operation == operations.end()) { return false; }
    out.operation = static_cast<WorkspaceOperation>(operation - operations.begin() + 1);
    if (out.operation == WorkspaceOperation::localized_texts) {
        if (!texts(j["rows"], out.texts, workspace_edit_rows_limit)) { return false; }
    } else if (out.operation == WorkspaceOperation::text_strrefs) {
        if (!strrefs(j["rows"], out.strrefs, workspace_edit_rows_limit)) { return false; }
    } else {
        return j["rows"].size() == 1 && signed_counter(j["rows"][0], out.history);
    }
    return unique_targets(out.texts, out.strrefs);
}
bool write_request(const WorkspaceEditRequest& row, std::string& output)
{
    const auto op = static_cast<size_t>(row.operation);
    if (!op || op > operations.size() || row.texts.size() > workspace_edit_rows_limit || row.strrefs.size() > workspace_edit_rows_limit
        || !bounded_texts(row.texts, max_message_bytes)) { return false; }
    Json j = envelope("edit");
    j["context"] = context(row.context);
    j["request"] = {{"stream", std::to_string(row.stream)}, {"sequence", std::to_string(row.sequence)}};
    j["operation"] = operations[op - 1];
    if (row.operation == WorkspaceOperation::localized_texts) {
        if (!row.strrefs.empty() || row.history) { return false; }
        j["rows"] = texts(row.texts);
    } else if (row.operation == WorkspaceOperation::text_strrefs) {
        if (!row.texts.empty() || row.history) { return false; }
        j["rows"] = strrefs(row.strrefs);
    } else {
        if (!row.texts.empty() || !row.strrefs.empty()) { return false; }
        j["rows"] = Json::array({std::to_string(row.history)});
    }
    WorkspaceEditRequest checked;
    return read_request(j, checked) && write_strict(j, output);
}

bool request_key(const Json& j, WorkspaceRequest& output)
{
    return fields(j, {"store", "stream", "sequence", "digest"}) && hash(j["store"], output.store_token)
        && signed_counter(j["stream"], output.stream) && signed_counter(j["sequence"], output.sequence)
        && output.sequence < INT64_MAX && hash(j["digest"], output.digest);
}
Json request_key(const WorkspaceRequest& row)
{
    return {{"store", row.store_token}, {"stream", std::to_string(row.stream)},
        {"sequence", std::to_string(row.sequence)}, {"digest", row.digest}};
}
bool read_outcome(const Json& j, WorkspaceOutcomeReply& out)
{
    const bool created = envelope(j, "outcome", 2);
    if ((!created && !envelope(j, "outcome"))
        || !(created ? fields(j, {"protocol", "version", "kind", "request", "result", "created"})
                     : fields(j, {"protocol", "version", "kind", "request", "result"}))
        || !request_key(j["request"], out.request)) { return false; }
    const auto& result = j["result"];
    if (!fields(result, {"status", "commit", "diagnostic", "expired_history"}) || !result["status"].is_string()
        || !signed_counter(result["commit"], out.outcome.commit, true) || !string(result["diagnostic"], out.outcome.diagnostic, 512)
        || !result["expired_history"].is_array() || result["expired_history"].size() > 128) { return false; }
    const auto status = std::ranges::find(outcomes, result["status"].get<std::string>());
    if (status == outcomes.end()) { return false; }
    out.outcome.status = static_cast<WorkspaceOutcomeStatus>(status - outcomes.begin());
    if (out.outcome.status != WorkspaceOutcomeStatus::committed && !result["expired_history"].empty()) { return false; }
    if (out.outcome.status != WorkspaceOutcomeStatus::committed && out.outcome.status != WorkspaceOutcomeStatus::rejected && out.outcome.commit) { return false; }
    for (const auto& value : result["expired_history"]) {
        int64_t entry = 0;
        if (!signed_counter(value, entry) || std::ranges::find(out.outcome.expired_history, entry) != out.outcome.expired_history.end()) { return false; }
        out.outcome.expired_history.push_back(entry);
    }
    if (created) {
        const auto& value = j["created"];
        WorkspaceCreationHint hint;
        uint64_t area = 0;
        if (out.outcome.status != WorkspaceOutcomeStatus::committed || !out.outcome.commit
            || !fields(value, {"world", "generation", "area", "objects"})
            || !identity(value["world"], hint.world) || !hint.world
            || !counter(value["generation"], hint.generation)
            || !identity(value["area"], area) || !value["objects"].is_array()
            || value["objects"].empty() || value["objects"].size() > 128) { return false; }
        hint.area = ObjectHandle::from_ull(area);
        if (hint.area.id == object_invalid || hint.area.version == ObjectHandle::max_version
            || hint.area.type != ObjectType::area) { return false; }
        for (const auto& row : value["objects"]) {
            uint64_t encoded = 0;
            if (!identity(row, encoded)) { return false; }
            const auto object = ObjectHandle::from_ull(encoded);
            if (object.id == object_invalid || object.version == ObjectHandle::max_version
                || object.type <= ObjectType::invalid || object.type > ObjectType::player
                || object == hint.area || std::ranges::find(hint.objects, object) != hint.objects.end()) { return false; }
            hint.objects.push_back(object);
        }
        out.created = std::move(hint);
    }
    return true;
}

Json limits()
{
    return {{"operation_rows", workspace_edit_rows_limit}, {"text_bytes", workspace_text_limit},
        {"document_bytes", workspace_document_limit}, {"commit_documents", workspace_file_limit}, {"commit_bytes", workspace_commit_limit},
        {"change_bytes", workspace_change_bytes_limit}, {"change_rows", workspace_change_rows_limit}, {"chunk_bytes", browser_chunk_size}};
}
bool valid_limits(const Json& value)
{
    const auto expected = limits();
    if (!value.is_object() || value.size() != expected.size()) { return false; }
    for (const auto& [name, limit] : expected.items()) {
        uint32_t actual = 0;
        if (!value.contains(name) || !number(value[name], actual) || actual != limit.get<uint32_t>()) { return false; }
    }
    return true;
}
bool read_ready(const Json& j, WorkspaceReady& out)
{
    const bool typed = j.contains("typed_version");
    if (!envelope(j, "ready") || !(typed ? fields(j, {"protocol", "version", "kind", "context", "can_edit", "operations", "commit", "files_written", "limits", "typed_version"}) : fields(j, {"protocol", "version", "kind", "context", "can_edit", "operations", "commit", "files_written", "limits"}))
        || !context(j["context"], out.context) || !j["can_edit"].is_boolean() || !number(j["operations"], out.operations)
        || (out.operations & ~15u) || !signed_counter(j["commit"], out.commit, true)
        || !signed_counter(j["files_written"], out.files_written, true) || out.files_written > out.commit || !valid_limits(j["limits"])) { return false; }
    if (typed && (!number(j["typed_version"], out.typed_version) || out.typed_version != 1)) { return false; }
    out.can_edit = j["can_edit"].get<bool>();
    return out.can_edit == (out.operations != 0 || out.typed_version != 0);
}
bool read_acknowledgment(const Json& j, WorkspaceOutcomeAcknowledgment& out)
{
    return envelope(j, "outcomes_applied") && fields(j, {"protocol", "version", "kind", "store", "stream", "sequence"})
        && hash(j["store"], out.store_token) && signed_counter(j["stream"], out.applied.stream)
        && signed_counter(j["sequence"], out.applied.sequence, true);
}

bool read_query(const Json& j, WorkspaceRequest& out)
{
    return envelope(j, "query_outcome") && fields(j, {"protocol", "version", "kind", "request"}) && request_key(j["request"], out);
}
bool read_stream(const Json& j, WorkspaceStreamMessage& out)
{
    if (!j.is_object() || !j.contains("kind") || !j["kind"].is_string()) { return false; }
    const auto kind = std::ranges::find(stream_kinds, j["kind"].get<std::string>());
    if (kind == stream_kinds.end() || !envelope(j, *kind)) { return false; }
    out.kind = static_cast<WorkspaceStreamKind>(kind - stream_kinds.begin());
    if (out.kind == WorkspaceStreamKind::discover) { return fields(j, {"protocol", "version", "kind"}); }
    if (!j.contains("context") || !context(j["context"], out.context)) { return false; }
    if (out.kind == WorkspaceStreamKind::open) { return fields(j, {"protocol", "version", "kind", "context"}); }
    if (out.kind == WorkspaceStreamKind::resume) {
        return fields(j, {"protocol", "version", "kind", "context", "stream", "secret"})
            && signed_counter(j["stream"], out.stream) && hash(j["secret"], out.secret);
    }
    if (!fields(j, {"protocol", "version", "kind", "context", "stream", "secret", "status"})
        || !signed_counter(j["stream"], out.stream, true) || !string(j["secret"], out.secret, 64)
        || !j["status"].is_string()) { return false; }
    const auto status = std::ranges::find(stream_statuses, j["status"].get<std::string>());
    if (status == stream_statuses.end()) { return false; }
    out.status = static_cast<WorkspaceStreamStatus>(status - stream_statuses.begin());
    if (out.kind == WorkspaceStreamKind::resumed) { return out.stream > 0 && out.secret.empty(); }
    return out.status == WorkspaceStreamStatus::ok ? out.stream > 0 && digest(out.secret) : !out.stream && out.secret.empty();
}
bool read_client(const Json& j, WorkspaceClientMessage& out)
{
    if (!j.is_object() || !j.contains("kind") || !j["kind"].is_string()) { return false; }
    const auto& kind = j["kind"].get_ref<const std::string&>();
    if (kind == "discover" || kind == "open_stream" || kind == "resume_stream") {
        WorkspaceStreamMessage row;
        if (!read_stream(j, row)) { return false; }
        out = std::move(row);
    } else if (kind == "query_outcome") {
        WorkspaceRequest row;
        if (!read_query(j, row)) { return false; }
        out = std::move(row);
    } else if (kind == "outcomes_applied") {
        WorkspaceOutcomeAcknowledgment row;
        if (!read_acknowledgment(j, row)) { return false; }
        out = std::move(row);
    } else if (kind == "edit") {
        WorkspaceEditRequest row;
        if (!read_request(j, row)) { return false; }
        out = std::move(row);
    } else if (kind == "lifecycle_request") {
        WorkspaceLifecycleRequest row;
        if (!read_lifecycle_request(j, row)) { return false; }
        out = std::move(row);
    } else {
        return false;
    }
    return true;
}

bool read_changes(const Json& j, WorkspaceChanges& out)
{
    if (!fields(j, {"documents", "texts", "strrefs"}) || !j["documents"].is_array()
        || j["documents"].empty() || j["documents"].size() > workspace_file_limit
        || !texts(j["texts"], out.texts, workspace_change_rows_limit) || !strrefs(j["strrefs"], out.strrefs, workspace_change_rows_limit)
        || out.texts.size() + out.strrefs.size() > workspace_change_rows_limit || (out.texts.empty() && out.strrefs.empty())
        || !unique_targets(out.texts, out.strrefs)) { return false; }
    for (const auto& row : j["documents"]) {
        WorkspaceDocumentRevision value;
        if (!fields(row, {"id", "before", "after"}) || !number(row["id"], value.id) || !value.id || value.id > browser_catalog_limit
            || !counter(row["before"], value.before) || !counter(row["after"], value.after)
            || value.after != value.before + 1
            || std::ranges::any_of(out.documents, [&](const auto& existing) { return existing.id == value.id; })) { return false; }
        out.documents.push_back(value);
    }
    return true;
}
bool valid_part(const WorkspaceChangePart& row)
{
    return row.world && row.subscription && row.sequence && row.sequence < INT64_MAX && row.commit && row.commit <= INT64_MAX
        && row.total && row.total <= workspace_change_bytes_limit && row.offset < row.total
        && !row.bytes.empty() && row.bytes.size() <= browser_chunk_size && row.bytes.size() <= row.total - row.offset;
}
bool read_part(const Json& j, WorkspaceChangePart& out)
{
    if (!envelope(j, "changes_part") || !fields(j, {"protocol", "version", "kind", "delivery", "total", "offset", "data"})
        || !fields(j["delivery"], {"world", "subscription", "sequence", "commit"})
        || !identity(j["delivery"]["world"], out.world) || !identity(j["delivery"]["subscription"], out.subscription)
        || !counter(j["delivery"]["sequence"], out.sequence) || !counter(j["delivery"]["commit"], out.commit)
        || !number(j["total"], out.total) || !number(j["offset"], out.offset) || !j["data"].is_string()) { return false; }
    const auto& hex = j["data"].get_ref<const std::string&>();
    return hex.size() <= 2 * browser_chunk_size && detail::decode_hex_bytes(hex, out.bytes) && valid_part(out);
}

WorkspacePartStatus assemble(WorkspaceChangeBuffer& buffer, const WorkspaceChangePart& part, WorkspaceChanges& out)
{
    if (buffer.failed || !buffer.world || !buffer.subscription || !buffer.next_sequence || !valid_part(part)) { return WorkspacePartStatus::invalid; }
    // Late packets from a superseded view cannot invalidate its replacement.
    if (part.world != buffer.world || part.subscription != buffer.subscription) { return WorkspacePartStatus::stale; }
    if (part.sequence < buffer.next_sequence - 1) { return WorkspacePartStatus::stale; }
    const bool duplicate = part.sequence == buffer.next_sequence - 1;
    if (part.sequence > buffer.next_sequence || (duplicate && (buffer.last_digest.empty() || part.commit != buffer.last_commit))
        || (!duplicate && part.commit <= buffer.last_commit)) { return WorkspacePartStatus::invalid; }
    if (!buffer.active_sequence) {
        if (part.offset) { return WorkspacePartStatus::invalid; }
        buffer.active_sequence = part.sequence;
        buffer.active_commit = part.commit;
        buffer.total = part.total;
        buffer.bytes.clear();
        buffer.bytes.reserve(part.total);
    }
    if (part.sequence != buffer.active_sequence || part.commit != buffer.active_commit || part.total != buffer.total) { return WorkspacePartStatus::invalid; }
    if (part.offset < buffer.bytes.size()) {
        return part.bytes.size() <= buffer.bytes.size() - part.offset && buffer.bytes.compare(part.offset, part.bytes.size(), part.bytes) == 0
            ? WorkspacePartStatus::duplicate
            : WorkspacePartStatus::invalid;
    }
    if (part.offset != buffer.bytes.size()) { return WorkspacePartStatus::invalid; }
    buffer.bytes += part.bytes;
    if (buffer.bytes.size() != buffer.total) { return WorkspacePartStatus::incomplete; }
    const auto hash = detail::workspace_digest(buffer.bytes);
    if (duplicate) {
        if (hash != buffer.last_digest) { return WorkspacePartStatus::invalid; }
    } else {
        Json j;
        WorkspaceChanges complete;
        if (!detail::read_json(buffer.bytes, j, workspace_change_bytes_limit) || !read_changes(j, complete)) { return WorkspacePartStatus::invalid; }
        complete.world = part.world;
        complete.subscription = part.subscription;
        complete.sequence = part.sequence;
        complete.commit = part.commit;
        out = std::move(complete);
        buffer.last_commit = part.commit;
        buffer.last_digest = hash;
        ++buffer.next_sequence;
    }
    buffer.active_sequence = 0;
    buffer.active_commit = 0;
    buffer.total = 0;
    buffer.bytes.clear();
    return duplicate ? WorkspacePartStatus::duplicate : WorkspacePartStatus::complete;
}
} // namespace

bool valid_workspace_field(ObjectHandle object, WorkspaceTextField field)
{
    return valid_object_text_field(object, field);
}
bool decode_workspace_server_documents(std::span<const Json> input, std::span<WorkspaceServerMessage> output)
{
    return transform_rows(input, output, [](const Json& document, WorkspaceServerMessage& out) {
        if (!document.is_object() || !document.contains("kind") || !document["kind"].is_string()) { return false; }
        const auto& kind = document["kind"].get_ref<const std::string&>();
        if (kind == "ready") {
            WorkspaceReady row;
            if (!read_ready(document, row)) { return false; }
            out = std::move(row);
        } else if (kind == "stream_opened" || kind == "stream_resumed") {
            WorkspaceStreamMessage row;
            if (!read_stream(document, row)) { return false; }
            out = std::move(row);
        } else if (kind == "outcome") {
            WorkspaceOutcomeReply row;
            if (!read_outcome(document, row)) { return false; }
            out = std::move(row);
        } else if (kind == "outcomes_applied") {
            WorkspaceOutcomeAcknowledgment row;
            if (!read_acknowledgment(document, row)) { return false; }
            out = std::move(row);
        } else if (kind == "lifecycle_reply") {
            WorkspaceLifecycleReply row;
            if (!read_lifecycle_reply(document, row)) { return false; }
            out = std::move(row);
        } else {
            return false;
        }
        return true;
    });
}

bool encode_workspace_requests(std::span<const WorkspaceEditRequest> input, std::span<std::string> output)
{
    return transform_rows(input, output, write_request);
}
bool decode_workspace_requests(std::span<const std::string_view> input, std::span<WorkspaceEditRequest> output)
{
    return transform_rows(input, output, [](std::string_view text, WorkspaceEditRequest& out) { Json j; return detail::read_json(text, j) && read_request(j, out); });
}
bool identify_workspace_requests(std::span<const WorkspaceEditRequest> input, std::span<WorkspaceRequest> output)
{
    return transform_rows(input, output, [](const auto& request, auto& out) {
        std::string canonical;
        if (!write_request(request, canonical)) { return false; }
        out = {request.context.store_token, request.stream, request.sequence, detail::workspace_digest(canonical)};
        return true;
    });
}
bool encode_workspace_outcomes(std::span<const WorkspaceOutcomeReply> input, std::span<std::string> output)
{
    return transform_rows(input, output, [](const auto& row, auto& out) {
        const auto status = static_cast<size_t>(row.outcome.status);
        if (status >= outcomes.size() || row.outcome.expired_history.size() > 128 || row.outcome.diagnostic.size() > 512) { return false; }
        Json j = envelope("outcome");
        j["request"] = request_key(row.request);
        auto expired = Json::array();
        for (auto entry : row.outcome.expired_history) {
            expired.push_back(std::to_string(entry));
        }
        j["result"] = {{"status", outcomes[status]}, {"commit", std::to_string(row.outcome.commit)},
            {"diagnostic", row.outcome.diagnostic}, {"expired_history", std::move(expired)}};
        if (row.created) {
            if (row.created->objects.size() > 128) { return false; }
            j["version"] = uint32_t{2};
            auto objects = Json::array();
            for (const auto object : row.created->objects) {
                objects.push_back(std::to_string(object.to_ull()));
            }
            j["created"] = {{"world", std::to_string(row.created->world)}, {"generation", std::to_string(row.created->generation)},
                {"area", std::to_string(row.created->area.to_ull())}, {"objects", std::move(objects)}};
        }
        WorkspaceOutcomeReply checked;
        return read_outcome(j, checked) && write_strict(j, out);
    });
}
bool decode_workspace_outcomes(std::span<const std::string_view> input, std::span<WorkspaceOutcomeReply> output)
{
    return transform_rows(input, output, [](std::string_view text, auto& out) { Json j; return detail::read_json(text, j) && read_outcome(j, out); });
}
bool encode_workspace_queries(std::span<const WorkspaceRequest> input, std::span<std::string> output)
{
    return transform_rows(input, output, [](const auto& row, auto& out) {
        const auto key = request_key(row);
        WorkspaceRequest checked;
        if (!request_key(key, checked)) { return false; }
        Json j = envelope("query_outcome");
        j["request"] = key;
        return write_strict(j, out);
    });
}
bool decode_workspace_queries(std::span<const std::string_view> input, std::span<WorkspaceRequest> output)
{
    return transform_rows(input, output, [](std::string_view text, auto& out) {
        Json j;
        return detail::read_json(text, j) && read_query(j, out);
    });
}
bool encode_workspace_readiness(std::span<const WorkspaceReady> input, std::span<std::string> output)
{
    return transform_rows(input, output, [](const auto& row, auto& out) {
        Json j = envelope("ready");
        j["context"] = context(row.context);
        j["can_edit"] = row.can_edit;
        j["operations"] = row.operations;
        if (row.typed_version) { j["typed_version"] = row.typed_version; }
        j["commit"] = std::to_string(row.commit);
        j["files_written"] = std::to_string(row.files_written);
        j["limits"] = limits();
        WorkspaceReady checked;
        return read_ready(j, checked) && write_strict(j, out);
    });
}
bool decode_workspace_readiness(std::span<const std::string_view> input, std::span<WorkspaceReady> output)
{
    return transform_rows(input, output, [](std::string_view text, auto& out) { Json j; return detail::read_json(text, j) && read_ready(j, out); });
}
bool encode_workspace_acknowledgments(std::span<const WorkspaceOutcomeAcknowledgment> input, std::span<std::string> output)
{
    return transform_rows(input, output, [](const auto& row, auto& out) {
        Json j = envelope("outcomes_applied");
        j["store"] = row.store_token;
        j["stream"] = std::to_string(row.applied.stream);
        j["sequence"] = std::to_string(row.applied.sequence);
        WorkspaceOutcomeAcknowledgment checked;
        return read_acknowledgment(j, checked) && write_strict(j, out);
    });
}
bool decode_workspace_acknowledgments(std::span<const std::string_view> input, std::span<WorkspaceOutcomeAcknowledgment> output)
{
    return transform_rows(input, output, [](std::string_view text, auto& out) { Json j; return detail::read_json(text, j) && read_acknowledgment(j, out); });
}
bool encode_workspace_streams(std::span<const WorkspaceStreamMessage> input, std::span<std::string> output)
{
    return transform_rows(input, output, [](const auto& row, auto& out) {
        const auto kind = static_cast<size_t>(row.kind), status = static_cast<size_t>(row.status);
        if (kind >= stream_kinds.size() || status >= stream_statuses.size()) { return false; }
        Json j = envelope(stream_kinds[kind]);
        if (row.kind != WorkspaceStreamKind::discover) { j["context"] = context(row.context); }
        if (row.kind == WorkspaceStreamKind::resume || row.kind == WorkspaceStreamKind::opened || row.kind == WorkspaceStreamKind::resumed) {
            j["stream"] = std::to_string(row.stream);
            j["secret"] = row.secret;
        }
        if (row.kind == WorkspaceStreamKind::opened || row.kind == WorkspaceStreamKind::resumed) { j["status"] = stream_statuses[status]; }
        WorkspaceStreamMessage checked;
        return read_stream(j, checked) && checked == row && write_strict(j, out);
    });
}
bool decode_workspace_streams(std::span<const std::string_view> input, std::span<WorkspaceStreamMessage> output)
{
    return transform_rows(input, output, [](std::string_view text, auto& out) { Json j; return detail::read_json(text, j) && read_stream(j, out); });
}
bool encode_workspace_lifecycle_requests(std::span<const WorkspaceLifecycleRequest> input, std::span<std::string> output)
{
    return transform_rows(input, output, [](const WorkspaceLifecycleRequest& row, std::string& out) {
        const auto kind_idx = static_cast<size_t>(row.kind);
        if (!kind_idx || kind_idx > lifecycle_kinds.size()) { return false; }
        Json j = envelope("lifecycle_request");
        j["request"] = std::to_string(row.request);
        j["world"] = std::to_string(row.world);
        j["generation"] = std::to_string(row.catalog_generation);
        j["content_revision"] = std::to_string(row.content_revision);
        j["action"] = lifecycle_kinds[kind_idx - 1];
        switch (row.kind) {
        case WorkspaceLifecycleKind::create_areas: {
            auto rows = Json::array();
            for (const auto& r : row.areas) {
                rows.push_back({{"directory", r.directory}, {"resref", r.resref}, {"name", r.name},
                    {"tileset", r.tileset}, {"width", r.width}, {"height", r.height}});
            }
            j["rows"] = std::move(rows);
            break;
        }
        case WorkspaceLifecycleKind::delete_areas: {
            auto rows = Json::array();
            for (const auto& r : row.deletions) {
                rows.push_back({{"resource_id", r.resource_id}, {"expected_path", r.expected_path}});
            }
            j["rows"] = std::move(rows);
            break;
        }
        case WorkspaceLifecycleKind::create_blueprints: {
            auto rows = Json::array();
            for (const auto& r : row.blueprints) {
                rows.push_back({{"resource_type", r.resource_type}, {"directory", r.directory}, {"resref", r.resref},
                    {"name", r.name}, {"last_name", r.last_name}, {"race", r.race}, {"class_id", r.class_id}, {"base_item", r.base_item}});
            }
            j["rows"] = std::move(rows);
            break;
        }
        case WorkspaceLifecycleKind::save_as_blueprints: {
            auto rows = Json::array();
            for (const auto& r : row.save_as) {
                rows.push_back({{"source", std::to_string(r.source.to_ull())}, {"directory", r.directory}, {"resref", r.resref}});
            }
            j["rows"] = std::move(rows);
            break;
        }
        case WorkspaceLifecycleKind::update_blueprints: {
            auto rows = Json::array();
            for (const auto& r : row.updates) {
                rows.push_back({{"source", std::to_string(r.source.to_ull())}});
            }
            j["rows"] = std::move(rows);
            break;
        }
        case WorkspaceLifecycleKind::scan_blueprint_references:
            j["scan"] = {
                {"resref", row.reference_scan.resref},
                {"resource_type", row.reference_scan.resource_type},
                {"whole_module", row.reference_scan.whole_module},
                {"area_resource_id", row.reference_scan.area_resource_id},
            };
            break;
        case WorkspaceLifecycleKind::apply_blueprint_references:
        case WorkspaceLifecycleKind::cancel_blueprint_references:
        case WorkspaceLifecycleKind::restore_blueprint_references:
            j["operation_id"] = row.operation_id;
            break;
        case WorkspaceLifecycleKind::set_preview_test_actor:
            j["actor_path"] = row.actor_path;
            break;
        case WorkspaceLifecycleKind::get_preview_test_actor:
            break;
        }
        WorkspaceLifecycleRequest checked;
        return read_lifecycle_request(j, checked) && checked == row && write_strict(j, out);
    });
}
bool decode_workspace_lifecycle_requests(std::span<const std::string_view> input, std::span<WorkspaceLifecycleRequest> output)
{
    return transform_rows(input, output, [](std::string_view text, WorkspaceLifecycleRequest& out) {
        Json j;
        return detail::read_json(text, j) && read_lifecycle_request(j, out);
    });
}
bool encode_workspace_lifecycle_replies(std::span<const WorkspaceLifecycleReply> input, std::span<std::string> output)
{
    return transform_rows(input, output, [](const WorkspaceLifecycleReply& row, std::string& out) {
        const auto kind_idx = static_cast<size_t>(row.kind);
        if (!kind_idx || kind_idx > lifecycle_kinds.size()) { return false; }
        Json j = envelope("lifecycle_reply");
        j["request"] = std::to_string(row.request);
        j["world"] = std::to_string(row.world);
        j["generation"] = std::to_string(row.catalog_generation);
        j["content_revision"] = std::to_string(row.content_revision);
        j["action"] = lifecycle_kinds[kind_idx - 1];
        j["ok"] = row.ok;
        j["diagnostic"] = row.diagnostic;
        j["result"] = {
            {"paths", row.paths},
            {"operation_id", row.operation_id},
            {"stage", row.stage},
            {"instances", std::to_string(row.instances)},
            {"covered", std::to_string(row.covered)},
            {"reference_uses", std::to_string(row.reference_uses)},
            {"actor_path", row.actor_path},
        };
        WorkspaceLifecycleReply checked;
        return read_lifecycle_reply(j, checked) && checked == row && write_strict(j, out);
    });
}
bool decode_workspace_lifecycle_replies(std::span<const std::string_view> input, std::span<WorkspaceLifecycleReply> output)
{
    return transform_rows(input, output, [](std::string_view text, WorkspaceLifecycleReply& out) {
        Json j;
        return detail::read_json(text, j) && read_lifecycle_reply(j, out);
    });
}
bool decode_workspace_client_messages(std::span<const std::string_view> input, std::span<WorkspaceClientMessage> output)
{
    return transform_rows(input, output, [](std::string_view text, auto& out) { Json j; return detail::read_json(text, j) && read_client(j, out); });
}
bool split_workspace_changes(std::span<const WorkspaceChanges> input, std::span<std::vector<WorkspaceChangePart>> output)
{
    return transform_rows(input, output, [](const auto& row, auto& out) {
        if (!row.world || !row.subscription || !row.sequence || row.sequence >= INT64_MAX || !row.commit || row.commit > INT64_MAX
            || row.documents.size() > workspace_file_limit || row.texts.size() > workspace_change_rows_limit
            || row.strrefs.size() > workspace_change_rows_limit - row.texts.size()
            || !bounded_texts(row.texts, workspace_change_bytes_limit)) { return false; }
        auto documents = Json::array();
        for (const auto& doc : row.documents) {
            documents.push_back({{"id", doc.id}, {"before", std::to_string(doc.before)}, {"after", std::to_string(doc.after)}});
        }
        Json j{{"documents", std::move(documents)}, {"texts", texts(row.texts)}, {"strrefs", strrefs(row.strrefs)}};
        WorkspaceChanges checked;
        std::string bytes;
        if (!read_changes(j, checked) || !write_strict(j, bytes, workspace_change_bytes_limit)) { return false; }
        for (size_t offset = 0; offset < bytes.size(); offset += browser_chunk_size) {
            out.push_back({row.world, row.subscription, row.sequence, row.commit, static_cast<uint32_t>(bytes.size()), static_cast<uint32_t>(offset), bytes.substr(offset, browser_chunk_size)});
        }
        return true;
    });
}
bool encode_workspace_change_parts(std::span<const WorkspaceChangePart> input, std::span<std::string> output)
{
    return transform_rows(input, output, [](const auto& row, auto& out) {
        if (!valid_part(row)) { return false; }
        Json j = envelope("changes_part");
        j["delivery"] = {{"world", std::to_string(row.world)}, {"subscription", std::to_string(row.subscription)},
            {"sequence", std::to_string(row.sequence)}, {"commit", std::to_string(row.commit)}};
        j["total"] = row.total;
        j["offset"] = row.offset;
        j["data"] = detail::encode_hex_bytes(row.bytes);
        return write_strict(j, out);
    });
}
bool decode_workspace_change_parts(std::span<const std::string_view> input, std::span<WorkspaceChangePart> output)
{
    return transform_rows(input, output, [](std::string_view text, auto& out) { Json j; return detail::read_json(text, j) && read_part(j, out); });
}
bool assemble_workspace_changes(WorkspaceChangeBuffer& buffer, std::span<const WorkspaceChangePart> input,
    std::span<WorkspaceChanges> output, std::span<WorkspacePartStatus> results)
{
    if (input.size() != output.size() || input.size() != results.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = {};
        auto status = WorkspacePartStatus::invalid;
        try {
            status = assemble(buffer, input[i], output[i]);
        } catch (const std::exception&) {
        }
        if (status == WorkspacePartStatus::invalid) {
            output[i] = {};
            buffer.failed = true;
            buffer.bytes.clear();
            valid = false;
        }
        results[i] = status;
    }
    return valid;
}
} // namespace nw::server
