#include "propset_replication.hpp"

#include "../objects/ObjectManager.hpp"
#include "../smalls/propset_records.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "workspace_files.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <tuple>

namespace nw::server {
namespace {

smalls::PropsetFieldRequest resolve_field(smalls::Runtime& rt, std::string_view schema, std::string_view field)
{
    ERRARE("[server/propsets] resolve schema '{}' field '{}'", schema, field);
    require_with_context(!schema.empty() && schema.size() <= 256 && !field.empty() && field.size() <= 256,
        "Propset identifiers require 1..256 bytes");
    smalls::PropsetFieldRequest native;
    if (smalls::resolve_native_propset_field(schema, field, native)) { return native; }
    const auto type = rt.type_id(schema, false);
    const auto* def = rt.get_struct_def(type);
    require_with_context(def && def->is_propset, "Installed propset schema is unavailable");
    const uint32_t index = def->field_index(field);
    require_with_context(index < def->field_count, "Installed propset field is unavailable");
    return {type, index};
}

PropsetManifest describe_manifest(smalls::Runtime& rt, const smalls::PropsetFieldBindings& local,
    std::span<const uint32_t> limits, uint64_t world, uint64_t generation)
{
    PropsetManifest manifest{world, generation, {}};
    size_t record_bytes = 0;
    for (size_t i = 0; i < local.fields().size(); ++i) {
        const auto& field = local.fields()[i];
        ERRARE("[server/propsets] describe schema '{}' field '{}' total limit {}",
            std::string_view{field.schema_name}, std::string_view{field.field_name}, limits[i]);
        if (manifest.schemas.empty() || manifest.schemas.back().name != field.schema_name) {
            require_with_context(manifest.schemas.size() < propset_schemas_limit, "Propset manifest exceeds 256 schemas");
            const auto object_type = field.native_storage == smalls::PropsetNativeStorage::item_visuals
                    || field.native_storage == smalls::PropsetNativeStorage::item_properties
                ? ObjectType::item
                : field.native_storage == smalls::PropsetNativeStorage::area_fields   ? ObjectType::area
                : field.native_storage == smalls::PropsetNativeStorage::module_fields ? ObjectType::module
                                                                                      : rt.get_struct_def(field.schema)->propset_object_type;
            manifest.schemas.push_back({field.schema_name, object_type, {}});
        }
        PropsetSchemaField row{field.field_name, field.primitive, field.shape, field.extent,
            field.shape == smalls::PropsetFieldShape::dynamic_array || field.shape == smalls::PropsetFieldShape::record_array ? limits[i] : field.extent, {}};
        if (field.shape == smalls::PropsetFieldShape::record_array) {
            const auto name = field.native_storage == smalls::PropsetNativeStorage::item_properties
                ? smalls::item_properties_record_schema_name
                : rt.type_name(field.element_type);
            auto found = std::ranges::find(manifest.record_schemas, name, &PropsetManifest::RecordSchema::name);
            if (found == manifest.record_schemas.end()) {
                require_with_context(manifest.record_schemas.size() < propset_schemas_limit, "Record schema count exceeds 256");
                smalls::PropsetRecordBindings records;
                std::string error;
                const smalls::PropsetFieldRequest request{field.schema, field.field, field.native_storage};
                const bool described = rt.describe_propset_records({&request, 1}, records, error);
                require_with_context(described, error);
                const auto& layout = records.fields()[0].layout;
                size_t bytes = sizeof(PropsetManifest::RecordSchema) + layout.schema.size()
                    + layout.columns.size() * sizeof(smalls::RecordColumn);
                for (const auto& column : layout.columns) {
                    bytes += column.name.size() + column.declared_type.size() + column.element_type.size();
                }
                require_with_context(bytes <= propset_manifest_owned_limit - record_bytes, "Record schema metadata exceeds 1 MiB");
                record_bytes += bytes;
                manifest.record_schemas.push_back({layout.schema, layout.columns});
                found = manifest.record_schemas.end() - 1;
            }
            row.record = uint32_t(found - manifest.record_schemas.begin() + 1);
            manifest.schemas.back().fields.push_back(std::move(row));
            continue;
        }
        auto type_id = field.element_type;
        for (;;) {
            require_with_context(row.types.size() < 8, "Propset type chain exceeds 8");
            const auto* type = rt.get_type(type_id);
            require_with_context(type != nullptr, "Missing propset element type");
            const auto name = rt.type_name(type_id);
            require_with_context(!name.empty() && name.size() <= 256, "Propset type name requires 1..256 bytes");
            const auto kind = type->type_kind == smalls::TK_newtype ? PropsetTypeKind::newtype
                : type->type_kind == smalls::TK_alias               ? PropsetTypeKind::alias
                                                                    : PropsetTypeKind::primitive;
            row.types.push_back({kind, std::string{name}});
            if (kind == PropsetTypeKind::primitive) { break; }
            require_with_context(type->type_params[0].is<smalls::TypeID>(), "Invalid propset type chain");
            type_id = type->type_params[0].as<smalls::TypeID>();
        }
        manifest.schemas.back().fields.push_back(std::move(row));
    }
    auto sorted = manifest.record_schemas;
    std::ranges::sort(sorted, {}, &PropsetManifest::RecordSchema::name);
    for (auto& schema : manifest.schemas) {
        for (auto& field : schema.fields) {
            if (!field.record) { continue; }
            const auto found = std::ranges::find(sorted, manifest.record_schemas[field.record - 1].name, &PropsetManifest::RecordSchema::name);
            field.record = uint32_t(found - sorted.begin() + 1);
        }
    }
    manifest.record_schemas = std::move(sorted);
    return manifest;
}

std::string manifest_digest(const PropsetManifest& manifest)
{
    std::string encoded, error;
    const bool valid = encode_propset_manifests(std::span{&manifest, 1}, std::span{&encoded, 1}, error);
    require_with_context(valid, error);
    return detail::workspace_digest(encoded);
}

std::vector<uint32_t> field_offsets(const PropsetManifest& manifest)
{
    std::vector<uint32_t> result;
    result.reserve(manifest.schemas.size());
    uint32_t first = 0;
    for (const auto& schema : manifest.schemas) {
        result.push_back(first);
        first += static_cast<uint32_t>(schema.fields.size());
    }
    return result;
}

const PropsetSchema& check_target(const PropsetManifest& manifest, const PropsetGrantedField& target)
{
    require_with_context(target.schema > 0 && target.schema <= manifest.schemas.size(), "Unknown propset schema ID");
    const auto& schema = manifest.schemas[target.schema - 1];
    ERRARE("[server/propsets] schema '{}' fields {} owner type {} required type {}",
        std::string_view{schema.name}, schema.fields.size(), uint32_t(target.owner.type), uint32_t(schema.object_type));
    require_with_context(target.field > 0 && target.field <= schema.fields.size(), "Unknown propset field ID");
    require_with_context(kernel::objects().valid(target.owner), "Invalid or stale propset owner");
    require_with_context(schema.object_type == ObjectType::invalid || schema.object_type == target.owner.type
            || (schema.object_type == ObjectType::creature && target.owner.type == ObjectType::player),
        "Propset owner does not match schema restriction");
    return schema;
}

std::vector<uint8_t> view_clients(const PropsetManifest& manifest, std::span<const uint32_t> offsets)
{
    if (manifest.views.empty() || manifest.schemas.empty()) { return {}; }
    std::vector<uint8_t> result(offsets.back() + manifest.schemas.back().fields.size());
    for (const auto& view : manifest.views) {
        for (const auto& member : view.fields) {
            result[offsets[member.schema - 1] + member.field - 1] |= static_cast<uint8_t>(member.clients);
        }
    }
    return result;
}

} // namespace

uint8_t PropsetBindings::view_clients(uint32_t schema, uint32_t field) const noexcept
{
    if (view_clients_.empty() || !schema || schema > manifest_.schemas.size()
        || !field || field > manifest_.schemas[schema - 1].fields.size()) { return 0; }
    return view_clients_[first_fields_[schema - 1] + field - 1];
}

bool PropsetBindings::assignment_allowed(uint32_t schema, uint32_t field) const noexcept
{
    if (assignments_.empty() || !schema || schema > manifest_.schemas.size()
        || !field || field > manifest_.schemas[schema - 1].fields.size()) { return false; }
    return assignments_[first_fields_[schema - 1] + field - 1].allowed;
}

bool declare_propset_views(smalls::Runtime& rt, uint64_t world, uint64_t generation,
    std::span<const smalls::PropsetViewDefinition> input, PropsetViewBindings& output, std::string& error,
    std::span<const smalls::ProfileRecordView> records,
    std::span<const smalls::PropsetAssignmentDefinition> assignments)
{
    ERRARE("[server/information] declare world {} generation {} field views {} record views {} assignments {}", world, generation, input.size(), records.size(), assignments.size());
    ERRARE("[server/propsets] declare views world {} generation {} count {}", world, generation, input.size());
    try {
        const bool valid = smalls::validate_propset_views(input, error);
        require_with_context(valid, error);
        const bool valid_assignments = smalls::validate_propset_assignments(assignments, error);
        require_with_context(valid_assignments, error);
        require_with_context(records.size() <= smalls::propset_views_limit, "Information exceeds 256 record declarations");
        std::vector<PropsetExportField> exports;
        for (const auto& view : input) {
            for (const auto& field : view.fields) {
                exports.push_back({field.schema, field.field, field.maximum});
            }
        }
        const auto key = [](const auto& row) { return std::tie(row.schema, row.field); };
        std::ranges::sort(exports, {}, key);
        for (size_t i = 1; i < exports.size(); ++i) {
            ERRARE("[server/propsets] repeated schema '{}' field '{}' limits {} and {}",
                exports[i].schema, exports[i].field, exports[i - 1].total_limit, exports[i].total_limit);
            require_with_context(key(exports[i - 1]) != key(exports[i]) || exports[i - 1].total_limit == exports[i].total_limit,
                "Replication views disagree on field maximum");
        }
        exports.erase(std::unique(exports.begin(), exports.end(), [&](const auto& a, const auto& b) { return key(a) == key(b); }), exports.end());
        // Assignment capability does not imply membership in any read view.
        const auto read_fields = exports.size();
        for (const auto& assignment : assignments) {
            const auto end = exports.begin() + read_fields;
            const auto found = std::lower_bound(exports.begin(), end, key(assignment),
                [&](const auto& row, const auto& target) { return key(row) < target; });
            if (found != end && key(*found) == key(assignment)) { continue; }
            require_with_context(exports.size() < smalls::propset_bindings_fields_limit,
                "Combined view and assignment fields exceed 4096");
            exports.push_back({assignment.schema, assignment.field});
        }
        std::ranges::sort(exports, {}, key);
        PropsetViewBindings staged;
        const bool declared = declare_propset_fields(rt, world, generation, exports, staged.fields_, error);
        require_with_context(declared, error);
        const auto& schemas = staged.fields_.manifest().schemas;
        if (!assignments.empty()) { staged.fields_.assignments_.resize(staged.fields_.local_.fields().size()); }
        for (const auto& assignment : assignments) {
            ERRARE("[server/propsets] assignment schema '{}' field '{}'", std::string_view{assignment.schema}, std::string_view{assignment.field});
            const auto schema = std::ranges::lower_bound(schemas, assignment.schema, {}, &PropsetSchema::name);
            require_with_context(schema != schemas.end() && schema->name == assignment.schema, "Assignment schema is not exported");
            const auto field = std::ranges::lower_bound(schema->fields, assignment.field, {}, &PropsetSchemaField::name);
            require_with_context(field != schema->fields.end() && field->name == assignment.field, "Assignment field is not exported");
            const size_t schema_index = static_cast<size_t>(schema - schemas.begin());
            const size_t field_index = static_cast<size_t>(field - schema->fields.begin());
            require_with_context(field->shape != smalls::PropsetFieldShape::record_array
                    || (assignment.minimum == INT32_MIN && assignment.maximum == INT32_MAX),
                "Record assignments do not accept scalar bounds");
            require_with_context(field->primitive == smalls::PropsetPrimitive::integer
                    || (field->primitive == smalls::PropsetPrimitive::boolean && assignment.minimum == 0 && assignment.maximum == 1)
                    || (assignment.minimum == INT32_MIN && assignment.maximum == INT32_MAX),
                "Integer assignment bounds require an integer field");
            staged.fields_.assignments_[staged.fields_.first_fields_[schema_index] + field_index]
                = {assignment.minimum, assignment.maximum, true};
        }
        auto& views = staged.fields_.manifest_.views;
        views.reserve(input.size());
        for (const auto& view : input) {
            PropsetInformationView row{view.name, {}, view.presentation_clients};
            row.fields.reserve(view.fields.size());
            for (const auto& field : view.fields) {
                const auto schema = std::ranges::lower_bound(schemas, field.schema, {}, &PropsetSchema::name);
                const auto member = std::ranges::lower_bound(schema->fields, field.field, {}, &PropsetSchemaField::name);
                row.fields.push_back({static_cast<uint32_t>(schema - schemas.begin() + 1),
                    static_cast<uint32_t>(member - schema->fields.begin() + 1), field.clients});
            }
            std::ranges::sort(row.fields, [](const auto& a, const auto& b) { return std::tie(a.schema, a.field) < std::tie(b.schema, b.field); });
            views.push_back(std::move(row));
        }
        for (size_t i = 0; i < records.size(); ++i) {
            const auto& record = records[i];
            ERRARE("[server/information] record declaration {} '{}'", i, std::string_view{record.name});
            require_with_context(std::ranges::none_of(records.first(i), [&](const auto& prior) { return prior.name == record.name; }),
                "Repeated information record declaration");
            require_with_context(!record.schema.total && !record.schema.first && !record.schema.count
                    && record.schema.integers.empty() && record.schema.reals.empty()
                    && record.schema.booleans.empty() && record.schema.strings.empty() && record.schema.objects.empty(),
                "Information record declaration contains values");
            auto found = std::ranges::find(views, record.name, &PropsetInformationView::name);
            if (found == views.end()) {
                require_with_context(views.size() < smalls::propset_views_limit, "Information manifest exceeds 256 views");
                views.push_back({record.name, {}});
                found = views.end() - 1;
            }
            found->records = {uint8_t(record.clients), record.schema.schema, record.schema.columns, record.parameters};
        }
        std::ranges::sort(views, {}, &PropsetInformationView::name);
        auto& preparations = staged.fields_.manifest_.resource_preparations;
        for (const auto& action : rt.profile_resource_preparations()) {
            const auto schema = std::ranges::lower_bound(schemas, action.schema_name, {}, &PropsetSchema::name);
            if (schema == schemas.end() || schema->name != action.schema_name) { continue; }
            const auto field = std::ranges::lower_bound(schema->fields, action.field_name, {}, &PropsetSchemaField::name);
            if (field == schema->fields.end() || field->name != action.field_name) { continue; }
            const size_t s = schema - schemas.begin(), f = field - schema->fields.begin();
            if (!staged.fields_.assignment_allowed(uint32_t(s + 1), uint32_t(f + 1))) { continue; }
            preparations.push_back({action.name, uint32_t(s + 1), uint32_t(f + 1)});
        }
        std::ranges::sort(preparations, {}, &PropsetManifest::ResourcePreparation::name);
        staged.fields_.digest_ = manifest_digest(staged.fields_.manifest_);
        staged.fields_.view_clients_ = view_clients(staged.fields_.manifest_, staged.fields_.first_fields_);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool valid_record_selection(const InformationRecordSelection& selection) noexcept
{
    return selection.owner.id != object_invalid && selection.owner.version != ObjectHandle::max_version
        && selection.owner.type > ObjectType::invalid && selection.owner.type <= ObjectType::player
        && selection.view && selection.view <= smalls::propset_views_limit
        && (selection.client == 1 || selection.client == 2)
        && selection.arguments.size() <= smalls::profile_record_parameters_limit;
}

bool validate_record_selections(const PropsetManifest& manifest,
    std::span<const InformationRecordSelection> selections, std::string& error)
{
    ERRARE("[server/information] record selections {} world {} generation {}", selections.size(), manifest.world, manifest.generation);
    try {
        if (!validate_propset_manifests({&manifest, 1}, error)) { return false; }
        require_with_context(!selections.empty() && selections.size() <= smalls::record_snapshot_batch_limit, "Record requests require 1..16 selections");
        for (size_t i = 0; i < selections.size(); ++i) {
            const auto& selected = selections[i];
            ERRARE("[server/information] selection {} owner {} view {} client {} arguments {}", i,
                selected.owner.to_ull(), selected.view, selected.client, selected.arguments.size());
            require_with_context(valid_record_selection(selected) && selected.view <= manifest.views.size(), "Invalid or unknown record selection");
            const auto& record = manifest.views[selected.view - 1].records;
            require_with_context((record.clients & selected.client) && selected.arguments.size() == record.parameters.size(),
                "Record audience unavailable or argument count differs from declaration");
            require_with_context(std::find(selections.begin(), selections.begin() + i, selected) == selections.begin() + i, "Repeated record selection");
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_information_selections(const PropsetManifest& manifest,
    std::span<const NamedInspectionSelection> selections, std::string& error)
{
    ERRARE("[server/information] world {} generation {} selections {}", manifest.world, manifest.generation, selections.size());
    try {
        require_with_context(!selections.empty() && selections.size() <= object_inspection_batch_limit, "Information requires 1..16 selections");
        for (size_t i = 0; i < selections.size(); ++i) {
            const auto& selected = selections[i];
            ERRARE("[server/information] index {} owner {} view '{}' client {}", i, selected.object.to_ull(), std::string_view{selected.view}, selected.client);
            require_with_context(valid_named_inspection_selection(selected), "Invalid information selection");
            require_with_context(std::find(selections.begin(), selections.begin() + i, selected) == selections.begin() + i, "Repeated information selection");
            const auto view = std::ranges::lower_bound(manifest.views, selected.view, {}, &PropsetInformationView::name);
            require_with_context(view != manifest.views.end() && view->name == selected.view
                    && (view->presentation_clients & selected.client),
                "Presentation is not declared for this audience");
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool select_propset_views(const PropsetViewBindings& bindings, uint64_t source_sequence,
    std::span<const PropsetViewSelection> input, PropsetCaptureRequest& output, std::string& error)
{
    return select_propset_views(bindings.fields().manifest(), source_sequence, input, output, error);
}

bool select_propset_views(const PropsetManifest& manifest, uint64_t source_sequence,
    std::span<const PropsetViewSelection> input, PropsetCaptureRequest& output, std::string& error)
{
    ERRARE("[server/propsets] select views sequence {} count {}", source_sequence, input.size());
    try {
        const bool valid = validate_propset_manifests(std::span{&manifest, 1}, error);
        require_with_context(valid, error);
        require_with_context(manifest.world && manifest.generation && source_sequence <= INT64_MAX,
            "Missing view bindings or invalid source sequence");
        require_with_context(!input.empty() && input.size() <= smalls::propset_snapshot_objects_limit,
            "Replication view selection requires 1..16 rows");
        PropsetCaptureRequest staged{manifest.world, manifest.generation, source_sequence, {}};
        for (const auto& selection : input) {
            ERRARE("[server/propsets] owner {} view {} client {} first {} count {}", selection.owner.to_ull(), selection.view,
                uint32_t(selection.client), selection.first, selection.count);
            require_with_context(selection.view && selection.view <= manifest.views.size(), "Unknown replication view");
            require_with_context(selection.client == smalls::PropsetClient::game || selection.client == smalls::PropsetClient::toolset,
                "Select exactly one replication client audience");
            require_with_context(selection.owner.id != object_invalid && selection.owner.version != ObjectHandle::max_version
                    && selection.owner.type >= ObjectType::module && selection.owner.type <= ObjectType::player,
                "Invalid replication owner handle");
            require_with_context(selection.count && selection.count <= smalls::propset_snapshot_page_limit,
                "Replication array page count must be 1..128");
            const auto& view = manifest.views[selection.view - 1];
            ERRARE("[server/propsets] view '{}'", std::string_view{view.name});
            const auto before = staged.fields.size();
            for (const auto& member : view.fields) {
                if (!(uint8_t(member.clients) & uint8_t(selection.client))) { continue; }
                const auto& schema = manifest.schemas[member.schema - 1];
                const auto& field = schema.fields[member.field - 1];
                ERRARE("[server/propsets] schema '{}' field '{}'", std::string_view{schema.name}, std::string_view{field.name});
                require_with_context(schema.object_type == ObjectType::invalid || schema.object_type == selection.owner.type
                        || (schema.object_type == ObjectType::creature && selection.owner.type == ObjectType::player),
                    "Replication owner does not match schema restriction");
                require_with_context(staged.fields.size() < smalls::propset_snapshot_fields_limit, "Replication view expansion exceeds 128 field pages");
                const bool scalar = field.shape == smalls::PropsetFieldShape::scalar;
                const PropsetRequestedField page{{selection.owner, member.schema, member.field}, scalar ? 0 : selection.first, scalar ? 1 : selection.count};
                require_with_context(page.first <= field.total_limit, "Replication array page starts beyond declared maximum");
                for (const auto& prior : staged.fields) {
                    require_with_context(prior.target != page.target
                            || uint64_t(prior.first) + prior.count <= page.first || uint64_t(page.first) + page.count <= prior.first,
                        "Replication views request overlapping field pages");
                }
                staged.fields.push_back(page);
            }
            require_with_context(staged.fields.size() != before, "Replication view has no fields for this audience");
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool declare_propset_fields(smalls::Runtime& rt, uint64_t world, uint64_t generation,
    std::span<const PropsetExportField> input, PropsetBindings& output, std::string& error)
{
    ERRARE("[server/propsets] declare world {} generation {} fields {} limit {}", world, generation, input.size(), propset_fields_limit);
    try {
        require_with_context(world && generation, "Propset world/generation must be nonzero");
        require_with_context(input.size() <= propset_fields_limit, "Propset exports exceed 4096 fields");
        std::vector<PropsetExportField> sorted(input.begin(), input.end());
        std::ranges::sort(sorted, [](const auto& a, const auto& b) {
            return std::tie(a.schema, a.field) < std::tie(b.schema, b.field);
        });
        std::vector<smalls::PropsetFieldRequest> requests;
        std::vector<uint32_t> limits;
        requests.reserve(sorted.size());
        limits.reserve(sorted.size());
        for (const auto& field : sorted) {
            requests.push_back(resolve_field(rt, field.schema, field.field));
            limits.push_back(field.total_limit);
        }
        PropsetBindings staged;
        const bool described = rt.describe_propset_fields(requests, staged.local_, error);
        require_with_context(described, error);
        staged.manifest_ = describe_manifest(rt, staged.local_, limits, world, generation);
        staged.digest_ = manifest_digest(staged.manifest_);
        staged.first_fields_ = field_offsets(staged.manifest_);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool bind_propset_schemas(smalls::Runtime& rt, const PropsetManifest& manifest,
    PropsetBindings& output, std::string& error)
{
    ERRARE("[server/propsets] bind world {} generation {}", manifest.world, manifest.generation);
    try {
        // Validate counts/order/ownership budget before copying or resolving names.
        const bool valid = validate_propset_manifests(std::span{&manifest, 1}, error);
        require_with_context(valid, error);
        std::vector<smalls::PropsetFieldRequest> requests;
        std::vector<uint32_t> limits;
        for (const auto& schema : manifest.schemas) {
            for (const auto& field : schema.fields) {
                requests.push_back(resolve_field(rt, schema.name, field.name));
                limits.push_back(field.total_limit);
            }
        }
        PropsetBindings staged;
        const bool described = rt.describe_propset_fields(requests, staged.local_, error);
        require_with_context(described, error);
        staged.manifest_ = describe_manifest(rt, staged.local_, limits, manifest.world, manifest.generation);
        for (size_t s = 0; s < manifest.schemas.size(); ++s) {
            const auto& expected = manifest.schemas[s];
            const auto& actual = staged.manifest_.schemas[s];
            ERRARE("[server/propsets] bind schema '{}' object type expected {} actual {}",
                std::string_view{expected.name}, uint32_t(expected.object_type), uint32_t(actual.object_type));
            require_with_context(expected.object_type == actual.object_type, "Propset schema object restriction mismatch");
            for (size_t f = 0; f < expected.fields.size(); ++f) {
                const auto& remote = expected.fields[f];
                const auto& local = actual.fields[f];
                ERRARE("[server/propsets] bind field '{}' expected primitive {} shape {} extent {} type '{}' chain length {}",
                    std::string_view{remote.name}, uint32_t(remote.primitive), uint32_t(remote.shape), remote.extent,
                    remote.types.empty() ? std::string_view{} : std::string_view{remote.types.front().name}, remote.types.size());
                ERRARE("[server/propsets] installed primitive {} shape {} extent {} type '{}' chain length {}",
                    uint32_t(local.primitive), uint32_t(local.shape), local.extent,
                    local.types.empty() ? std::string_view{} : std::string_view{local.types.front().name}, local.types.size());
                require_with_context(remote == local, "Propset field structure mismatch");
            }
        }
        require_with_context(staged.manifest_.record_schemas == manifest.record_schemas, "Propset record schema structure mismatch");
        staged.manifest_.views = manifest.views;
        staged.manifest_.resource_preparations = manifest.resource_preparations;
        staged.digest_ = manifest_digest(staged.manifest_);
        staged.first_fields_ = field_offsets(staged.manifest_);
        staged.view_clients_ = view_clients(staged.manifest_, staged.first_fields_);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool grant_propset_fields(const PropsetBindings& bindings, uint64_t source_sequence,
    std::span<const PropsetGrantedField> input, PropsetReadGrant& output, std::string& error)
{
    ERRARE("[server/propsets] grant sequence {} fields {} limit {}", source_sequence, input.size(), propset_grants_limit);
    try {
        require_with_context(!bindings.digest_.empty(), "Missing propset bindings");
        require_with_context(source_sequence <= INT64_MAX, "Propset source sequence exceeds INT64_MAX");
        require_with_context(input.size() <= propset_grants_limit, "Propset grant exceeds 4096 fields");
        PropsetReadGrant staged;
        staged.sequence_ = source_sequence;
        staged.runtime_generation_ = bindings.local_.generation();
        staged.digest_ = bindings.digest_;
        staged.fields_.assign(input.begin(), input.end());
        for (const auto& field : staged.fields_) {
            ERRARE("[server/propsets] grant owner {} schema {} field {}", field.owner.to_ull(), field.schema, field.field);
            (void)check_target(bindings.manifest_, field);
        }
        std::ranges::sort(staged.fields_);
        require_with_context(std::ranges::adjacent_find(staged.fields_) == staged.fields_.end(), "Repeated propset grant");
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_granted_propsets(smalls::Runtime& rt, const PropsetBindings& bindings,
    const PropsetReadGrant& grant, const PropsetCaptureRequest& request, uint64_t current_sequence,
    smalls::PropsetSnapshot& output, std::string& error)
{
    ERRARE("[server/propsets] capture world {} generation {} sequence {} current {} selections {}",
        request.world, request.generation, request.source_sequence, current_sequence, request.fields.size());
    try {
        require_with_context(!bindings.digest_.empty() && grant.digest_ == bindings.digest_
                && grant.runtime_generation_ == bindings.local_.generation(),
            "Missing or stale propset field grant");
        require_with_context(request.world == bindings.manifest_.world && request.generation == bindings.manifest_.generation,
            "Stale propset world/schema generation");
        require_with_context(current_sequence <= INT64_MAX && request.source_sequence == current_sequence
                && grant.sequence_ == current_sequence,
            "Stale propset source sequence");
        require_with_context(request.fields.size() <= smalls::propset_snapshot_fields_limit, "Propset request exceeds 128 selections");
        std::vector<smalls::PropsetFieldSelection> selections;
        selections.reserve(request.fields.size());
        for (const auto& field : request.fields) {
            const auto& target = field.target;
            ERRARE("[server/propsets] request owner {} schema {} field {} first {} count {}",
                target.owner.to_ull(), target.schema, target.field, field.first, field.count);
            // No lookup of presence/values (including other admitted fields) until
            // the entire request passes permissions.
            require_with_context(std::ranges::binary_search(grant.fields_, target), "Propset field access denied");
            const auto& schema = check_target(bindings.manifest_, target);
            const auto limit = schema.fields[target.field - 1].total_limit;
            ERRARE("[server/propsets] export total limit {}", limit);
            require_with_context(field.first <= limit, "Propset page starts beyond export policy");
            selections.push_back({target.owner, bindings.first_fields_[target.schema - 1] + target.field - 1, field.first, field.count});
        }
        smalls::PropsetSnapshot staged;
        const bool captured = rt.capture_propset_fields(bindings.local_, selections, staged, error);
        require_with_context(captured, error);
        for (size_t i = 0; i < staged.fields.size(); ++i) {
            const auto& target = request.fields[i].target;
            const auto& schema = bindings.manifest_.schemas[target.schema - 1];
            const auto& field = schema.fields[target.field - 1];
            ERRARE("[server/propsets] owner {} schema '{}' field '{}' total {} policy limit {}",
                target.owner.to_ull(), std::string_view{schema.name}, std::string_view{field.name}, staged.fields[i].total, field.total_limit);
            require_with_context(!staged.fields[i].present || staged.fields[i].total <= field.total_limit,
                "Propset array exceeds export policy");
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_propset_baselines(smalls::Runtime& rt, const PropsetBindings& bindings,
    const PropsetReadGrant& grant, std::span<const PropsetCaptureRequest> requests, uint64_t current_sequence,
    std::span<PropsetBaseline> output, std::string& error)
{
    ERRARE("[server/propsets] baseline groups {} output {} limit {}", requests.size(), output.size(), propset_baseline_batch_limit);
    try {
        require_with_context(requests.size() == output.size() && requests.size() <= propset_baseline_batch_limit,
            "Invalid propset baseline batch capacity");
        std::array<PropsetBaseline, propset_baseline_batch_limit> staged;
        for (size_t i = 0; i < requests.size(); ++i) {
            ERRARE("[server/propsets] baseline group {}", i);
            const auto& request = requests[i];
            smalls::PropsetSnapshot snapshot;
            const bool captured = capture_granted_propsets(rt, bindings, grant, request, current_sequence, snapshot, error);
            require_with_context(captured, error);
            auto& baseline = staged[i];
            baseline.world = request.world;
            baseline.generation = request.generation;
            baseline.source_sequence = request.source_sequence;
            baseline.fields.reserve(snapshot.fields.size());
            for (size_t j = 0; j < snapshot.fields.size(); ++j) {
                const auto& field = snapshot.fields[j];
                baseline.fields.push_back({request.fields[j].target, field.primitive, field.present,
                    field.total, field.first, field.offset, field.count});
            }
            baseline.integers = std::move(snapshot.integers);
            baseline.reals = std::move(snapshot.reals);
            baseline.booleans = std::move(snapshot.booleans);
            baseline.resources = std::move(snapshot.resources);
        }
        const bool valid = validate_propset_baselines(bindings.manifest(), requests,
            std::span{staged.data(), requests.size()}, error);
        require_with_context(valid, error);
        for (size_t i = 0; i < requests.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
