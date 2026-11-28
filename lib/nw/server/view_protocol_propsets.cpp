#include "view_protocol_internal.hpp"

#include <type_traits>

namespace nw::server {
using namespace view_wire;

namespace view_wire {
void write(Writer& w, const PropsetSchemaField& field)
{
    ERRARE("[server/propset-wire] field '{}'", std::string_view{field.name});
    require_with_context(!field.name.empty(), "Empty propset field name");
    require_with_context(uint32_t(field.primitive) <= 3 && uint32_t(field.shape) <= 3, "Invalid propset primitive/shape tag");
    require_with_context(field.primitive != smalls::PropsetPrimitive::resref || field.shape == smalls::PropsetFieldShape::dynamic_array,
        "Resource-reference fields require dynamic arrays");
    if (field.shape == smalls::PropsetFieldShape::scalar) {
        require_with_context(field.extent == 1 && field.total_limit == 1, "Propset scalar extent/limit must be 1");
    } else if (field.shape == smalls::PropsetFieldShape::fixed_array) {
        require_with_context(field.extent <= smalls::propset_snapshot_array_limit && field.total_limit == field.extent,
            "Propset fixed extent/limit mismatch or exceeds 65536");
    } else {
        require_with_context(field.extent == 0 && field.total_limit > 0 && field.total_limit <= smalls::propset_snapshot_array_limit,
            "Propset dynamic extent must be 0 and total limit 1..65536");
    }
    const bool record = field.shape == smalls::PropsetFieldShape::record_array;
    require_with_context(record ? field.record && field.types.empty() && field.primitive == smalls::PropsetPrimitive::integer : !field.record,
        "Record field requires schema identity and no primitive type chain");
    if (!record) {
        require_with_context(!field.types.empty() && field.types.size() <= 8, "Propset type chain requires 1..8 entries");
        const auto primitive_name = field.primitive == smalls::PropsetPrimitive::integer ? "int"
            : field.primitive == smalls::PropsetPrimitive::real                          ? "float"
            : field.primitive == smalls::PropsetPrimitive::resref                        ? "core.types.ResRef"
                                                                                         : "bool";
        require_with_context(field.types.back().kind == PropsetTypeKind::primitive && field.types.back().name == primitive_name,
            "Propset type chain primitive mismatch");
        require_with_context(field.types.size() == 1 || field.primitive == smalls::PropsetPrimitive::integer,
            "Only integer propset wrappers are supported");
    }
    w.string(field.name, 256);
    w.u8(static_cast<uint8_t>(field.primitive));
    w.u8(static_cast<uint8_t>(field.shape));
    w.u32(field.extent);
    w.u32(field.total_limit);
    w.u32(field.record);
    w.rows(field.types);
    for (size_t i = 0; i < field.types.size(); ++i) {
        const auto& type = field.types[i];
        require_with_context(!type.name.empty(), "Empty propset type name");
        if (i + 1 < field.types.size()) {
            require_with_context(type.kind == PropsetTypeKind::newtype || type.kind == PropsetTypeKind::alias,
                "Invalid propset wrapper kind");
        }
        for (size_t prior = 0; prior < i; ++prior) {
            require_with_context(type.name != field.types[prior].name, "Repeated propset type chain identity");
        }
        w.u8(static_cast<uint8_t>(type.kind));
        w.string(type.name, 256);
    }
}

void read(Reader& r, PropsetSchemaField& field)
{
    r.string(field.name, 256);
    field.primitive = static_cast<smalls::PropsetPrimitive>(r.u8());
    field.shape = static_cast<smalls::PropsetFieldShape>(r.u8());
    field.extent = r.u32();
    field.total_limit = r.u32();
    field.record = r.u32();
    r.rows(field.types, 8, 5, [&](auto& type) {
        type.kind = static_cast<PropsetTypeKind>(r.u8());
        r.string(type.name, 256);
    });
}

void write(Writer& w, const PropsetManifest& manifest)
{
    ERRARE("[server/propset-wire] world {} generation {} schemas {} limit {}",
        manifest.world, manifest.generation, manifest.schemas.size(), propset_schemas_limit);
    require_with_context(manifest.world && manifest.generation, "Propset world/generation must be nonzero");
    require_with_context(manifest.schemas.size() <= propset_schemas_limit, "Propset schema count exceeds 256");
    require_with_context(manifest.views.size() <= smalls::propset_views_limit, "Propset manifest exceeds 256 views");
    w.integer(0x53504e52, 4); // RNPS
    w.integer(1, 2);
    w.integer(1, 2);
    w.u64(manifest.world);
    w.u64(manifest.generation);
    {
        require_with_context(manifest.record_schemas.size() <= propset_schemas_limit, "Record schema count exceeds 256");
        w.rows(manifest.record_schemas);
        std::string_view previous;
        for (const auto& record : manifest.record_schemas) {
            require_with_context(previous < record.name, "Record schemas require unique ascending nonempty names");
            previous = record.name;
            w.string(record.name, 256);
            for (const auto& column : record.columns) {
                require_with_context(column.type == smalls::DataValueType::integer || column.type == smalls::DataValueType::floating
                        || column.type == smalls::DataValueType::boolean || column.type == smalls::DataValueType::string
                        || column.type == smalls::DataValueType::resref,
                    "Unsupported authored record column");
            }
            write_record_columns(w, record.columns, smalls::DataValueType::resref);
        }
    }
    w.rows(manifest.schemas);
    size_t fields = 0;
    std::string_view previous_schema;
    for (const auto& schema : manifest.schemas) {
        ERRARE("[server/propset-wire] schema '{}' fields {} accumulated {} limit {}",
            std::string_view{schema.name}, schema.fields.size(), fields, propset_fields_limit);
        require_with_context(previous_schema < schema.name, "Propset schemas must have unique ascending nonempty names");
        previous_schema = schema.name;
        require_with_context(uint32_t(schema.object_type) <= uint32_t(ObjectType::player), "Invalid propset object restriction");
        require_with_context(!schema.fields.empty() && schema.fields.size() <= propset_fields_limit - fields,
            "Propset schema requires fields; manifest limit is 4096");
        fields += schema.fields.size();
        w.string(schema.name, 256);
        w.u8(static_cast<uint8_t>(schema.object_type));
        w.rows(schema.fields);
        std::string_view previous_field;
        for (const auto& field : schema.fields) {
            ERRARE("[server/propset-wire] field '{}' primitive {} shape {} extent {} total limit {} type count {}",
                std::string_view{field.name}, uint32_t(field.primitive), uint32_t(field.shape), field.extent, field.total_limit, field.types.size());
            require_with_context(previous_field < field.name, "Propset fields must have unique ascending nonempty names");
            previous_field = field.name;
            require_with_context(field.record <= manifest.record_schemas.size(), "Unknown record schema ID");
            write(w, field);
        }
    }
    w.rows(manifest.views);
    size_t members = 0;
    std::string_view previous_view;
    for (const auto& view : manifest.views) {
        ERRARE("[server/propset-wire] view '{}' members {} accumulated {} limit {} presentation clients {}",
            std::string_view{view.name}, view.fields.size(), members, propset_fields_limit, uint32_t(view.presentation_clients));
        require_with_context(previous_view < view.name, "Propset views require unique ascending nonempty names");
        previous_view = view.name;
        require_with_context((!view.fields.empty() || view.records.clients || view.presentation_clients) && view.fields.size() <= propset_fields_limit - members,
            "Information views require fields, records or presentation; field member limit is 4096");
        members += view.fields.size();
        w.string(view.name, 256);
        require_with_context(view.presentation_clients <= 3, "Invalid presentation audience mask");
        w.u8(view.presentation_clients);
        require_with_context(view.records.clients || (view.records.schema.empty() && view.records.columns.empty() && view.records.parameters.empty()),
            "Disabled record metadata must be empty");
        write(w, view.records);
        w.rows(view.fields);
        std::pair<uint32_t, uint32_t> previous_member{};
        for (const auto& member : view.fields) {
            ERRARE("[server/propset-wire] member schema {} field {} clients {}", member.schema, member.field, uint32_t(member.clients));
            require_with_context(member.schema && member.schema <= manifest.schemas.size(), "Unknown view member schema ID");
            require_with_context(member.field && member.field <= manifest.schemas[member.schema - 1].fields.size(), "Unknown view member field ID");
            const std::pair key{member.schema, member.field};
            require_with_context(previous_member < key, "View members require unique ascending schema/field IDs");
            previous_member = key;
            require_with_context(uint8_t(member.clients) >= 1 && uint8_t(member.clients) <= 3, "Invalid view member audience mask");
            w.u32(member.schema);
            w.u32(member.field);
            w.u8(static_cast<uint8_t>(member.clients));
        }
    }
    {
        require_with_context(manifest.resource_preparations.size() <= 256, "Resource preparation count exceeds 256");
        w.rows(manifest.resource_preparations);
        std::string_view previous;
        for (size_t i = 0; i < manifest.resource_preparations.size(); ++i) {
            const auto& action = manifest.resource_preparations[i];
            ERRARE("[server/propset-wire] resource action {} '{}' schema {} field {}", i,
                std::string_view{action.name}, action.schema, action.field);
            require_with_context(previous < action.name, "Resource preparation names must be unique ascending and nonempty");
            previous = action.name;
            require_with_context(action.schema && action.schema <= manifest.schemas.size(), "Unknown resource preparation schema");
            const auto& schema = manifest.schemas[action.schema - 1];
            require_with_context(action.field && action.field <= schema.fields.size(), "Unknown resource preparation field");
            require_with_context(schema.fields[action.field - 1].shape == smalls::PropsetFieldShape::record_array,
                "Resource preparation requires a record-array target");
            for (size_t j = 0; j < i; ++j) {
                const auto& prior = manifest.resource_preparations[j];
                require_with_context(prior.schema != action.schema || prior.field != action.field, "Repeated resource preparation target");
            }
            w.string(action.name, 256);
            w.u32(action.schema);
            w.u32(action.field);
        }
    }
}

void read(Reader& r, PropsetManifest& manifest)
{
    require_with_context(r.integer(4) == 0x53504e52, "Invalid propset manifest magic");
    require_with_context(r.integer(2) == 1 && r.integer(2) == 1, "Invalid propset manifest version/kind");
    manifest.world = r.u64();
    manifest.generation = r.u64();
    r.rows(manifest.record_schemas, propset_schemas_limit, 8, [&](auto& record) {
        r.string(record.name, 256);
        read_record_columns(r, record.columns, smalls::DataValueType::resref);
    });
    size_t fields = 0;
    r.rows(manifest.schemas, propset_schemas_limit, 9, [&](auto& schema) {
        r.string(schema.name, 256);
        schema.object_type = static_cast<ObjectType>(r.u8());
        r.rows(schema.fields, propset_fields_limit - fields, 22, [&](auto& field) { read(r, field); });
        fields += schema.fields.size();
    });
    size_t members = 0;
    r.rows(manifest.views, smalls::propset_views_limit, 10, [&](auto& view) {
        r.string(view.name, 256);
        view.presentation_clients = r.u8();
        auto& record = view.records;
        record.clients = r.u8();
        require_with_context(record.clients <= 3, "Invalid record audience mask");
        if (record.clients) {
            r.string(record.schema, 256);
            read_record_columns(r, record.columns, smalls::DataValueType::object);
            r.rows(record.parameters, smalls::profile_record_parameters_limit, 4, [&](auto& name) { r.string(name, 256); });
        }
        r.rows(view.fields, propset_fields_limit - members, 9, [&](auto& member) {
            member.schema = r.u32();
            member.field = r.u32();
            member.clients = static_cast<smalls::PropsetClient>(r.u8());
        });
        members += view.fields.size();
    });
    r.rows(manifest.resource_preparations, 256, 12, [&](auto& action) {
        r.string(action.name, 256);
        action.schema = r.u32();
        action.field = r.u32();
    });
    Writer check{{}, {0, propset_manifest_bytes_limit}, {0, propset_manifest_owned_limit}, true};
    check.owned.add(sizeof(PropsetManifest));
    write(check, manifest);
}

void write(Writer& w, const PropsetBaseline& value)
{
    ERRARE("[server/propset-wire] baseline world {} schema generation {} sequence {} catalogue generation {} fields {}",
        value.world, value.generation, value.source_sequence, value.catalogue_generation, value.fields.size());
    require_with_context(value.world && value.generation && value.source_sequence <= INT64_MAX, "Invalid propset baseline context");
    require_with_context(value.fields.size() <= smalls::propset_snapshot_fields_limit, "Propset baseline exceeds 128 fields");
    w.owned.add(value.integers.size(), sizeof(int32_t));
    w.owned.add(value.reals.size(), sizeof(float));
    w.owned.add(value.booleans.size(), sizeof(uint8_t));
    w.owned.add(value.resources.size(), sizeof(std::string));
    w.u32(0x42504e52); // RNPB
    w.integer(1, 2);
    w.integer(1, 2);
    w.u64(value.world);
    w.u64(value.generation);
    w.u64(value.source_sequence);
    w.u64(value.catalogue_generation);
    w.rows(value.fields);
    std::array<size_t, 4> cursors{};
    std::vector<ObjectHandle> owners;
    for (size_t i = 0; i < value.fields.size(); ++i) {
        const auto& row = value.fields[i];
        const auto& target = row.target;
        ERRARE("[server/propset-wire] row {} owner {} schema {} field {} primitive {} present {} total {} first {} count {} offset {}",
            i, target.owner.to_ull(), target.schema, target.field, uint32_t(row.primitive), row.present,
            row.total, row.first, row.count, row.offset);
        require_with_context(valid_handle(target.owner) && target.owner.type > ObjectType::invalid && target.owner.type <= ObjectType::player,
            "Invalid propset baseline owner");
        require_with_context(target.schema > 0 && target.schema <= propset_schemas_limit
                && target.field > 0 && target.field <= propset_fields_limit,
            "Invalid propset baseline schema/field ID");
        require_with_context(uint32_t(row.primitive) <= 3, "Invalid propset baseline primitive");
        require_with_context(row.total <= smalls::propset_snapshot_array_limit && row.first <= smalls::propset_snapshot_array_limit
                && row.count <= smalls::propset_snapshot_page_limit,
            "Propset baseline range exceeds limits");
        if (row.present) {
            require_with_context(row.first <= row.total && row.count <= row.total - row.first,
                "Propset baseline page exceeds total");
        } else {
            require_with_context(row.total == 0 && row.count == 0 && row.offset == 0, "Absent propset baseline contains data");
        }
        if (std::ranges::find(owners, target.owner) == owners.end()) {
            require_with_context(owners.size() < smalls::propset_snapshot_objects_limit, "Propset baseline exceeds 16 owners");
            owners.push_back(target.owner);
        }
        for (size_t j = 0; j < i; ++j) {
            const auto& prior = value.fields[j];
            if (prior.target.owner != target.owner || prior.target.schema != target.schema) { continue; }
            require_with_context(prior.present == row.present, "Conflicting propset presence");
            if (prior.target.field != target.field) { continue; }
            require_with_context(prior.primitive == row.primitive && prior.total == row.total, "Conflicting propset page metadata");
            require_with_context(prior.first != row.first
                    && (prior.first + prior.count <= row.first || row.first + row.count <= prior.first),
                "Overlapping propset baseline pages");
        }
        w.u64(target.owner.to_ull());
        w.u32(target.schema);
        w.u32(target.field);
        w.u8(static_cast<uint8_t>(row.primitive));
        w.boolean(row.present);
        w.u32(row.total);
        w.u32(row.first);
        w.u32(row.count);
        if (!row.present) { continue; }
        auto& cursor = cursors[static_cast<size_t>(row.primitive)];
        const auto values = [&](const auto& buffer, auto emit) {
            range({row.offset, row.count}, buffer.size(), cursor);
            for (size_t j = row.offset; j < cursor; ++j) {
                ERRARE("[server/propset-wire] element {}", j - row.offset);
                emit(buffer[j]);
            }
        };
        switch (row.primitive) {
        case smalls::PropsetPrimitive::integer:
            values(value.integers, [&](int32_t v) { w.i32(v); });
            break;
        case smalls::PropsetPrimitive::real:
            values(value.reals, [&](float v) { w.f32(v); });
            break;
        case smalls::PropsetPrimitive::boolean:
            values(value.booleans, [&](uint8_t v) {
                require_with_context(v <= 1, "Invalid propset boolean");
                w.u8(v);
            });
            break;
        case smalls::PropsetPrimitive::resref:
            values(value.resources, [&](const std::string& v) { w.string(v); });
            break;
        }
    }
    require_with_context(cursors[0] == value.integers.size() && cursors[1] == value.reals.size() && cursors[2] == value.booleans.size()
            && cursors[3] == value.resources.size(),
        "Unused propset baseline values");
}

void read(Reader& r, PropsetBaseline& value)
{
    require_with_context(r.u32() == 0x42504e52, "Invalid propset baseline magic");
    const auto version = r.integer(2);
    require_with_context(version == 1 && r.integer(2) == 1, "Invalid propset baseline version/kind");
    value.world = r.u64();
    value.generation = r.u64();
    value.source_sequence = r.u64();
    value.catalogue_generation = r.u64();
    r.rows(value.fields, smalls::propset_snapshot_fields_limit, 30, [&](auto& row) {
        row.target = {ObjectHandle::from_ull(r.u64()), r.u32(), r.u32()};
        row.primitive = static_cast<smalls::PropsetPrimitive>(r.u8());
        row.present = r.boolean();
        row.total = r.u32();
        row.first = r.u32();
        row.count = r.u32();
        require_with_context(uint32_t(row.primitive) <= 3, "Invalid propset baseline primitive");
        const size_t width = row.primitive == smalls::PropsetPrimitive::boolean ? 1 : 4;
        require_with_context(row.count <= smalls::propset_snapshot_page_limit && row.count <= r.remaining() / width,
            "Invalid propset baseline value count");
        require_with_context(row.present || (row.total == 0 && row.count == 0), "Absent propset baseline contains data");
        const auto values = [&](auto& buffer, auto consume) {
            using Element = typename std::remove_reference_t<decltype(buffer)>::value_type;
            row.offset = row.present ? static_cast<uint32_t>(buffer.size()) : 0;
            const size_t needed = buffer.size() + row.count;
            if (needed > buffer.capacity()) {
                r.budget.add(needed - buffer.capacity(), sizeof(Element));
                buffer.reserve(needed);
                r.budget.add(buffer.capacity() - needed, sizeof(Element));
            }
            for (size_t i = 0; i < row.count; ++i) {
                buffer.push_back(consume());
            }
        };
        switch (row.primitive) {
        case smalls::PropsetPrimitive::integer:
            values(value.integers, [&] { return r.i32(); });
            break;
        case smalls::PropsetPrimitive::real:
            values(value.reals, [&] { return r.f32(); });
            break;
        case smalls::PropsetPrimitive::boolean:
            values(value.booleans, [&] { return static_cast<uint8_t>(r.boolean()); });
            break;
        case smalls::PropsetPrimitive::resref:
            values(value.resources, [&] {
                std::string text;
                r.string(text);
                return text;
            });
            break;
        }
    });
    Writer check{{}, {0, smalls::propset_snapshot_bytes_limit}, {0, smalls::propset_snapshot_bytes_limit}, true};
    check.owned.add(sizeof(value));
    write(check, value);
}

void write(Writer& w, const PropsetManifestView& value)
{
    require_with_context(value.context.world == value.manifest.world, "Propset manifest world differs from envelope");
    header(w, 8, 0, value.context);
    write(w, value.manifest);
}

void read(Reader& r, PropsetManifestView& value)
{
    (void)header(r, 8, value.context);
    read(r, value.manifest);
    require_with_context(value.context.world == value.manifest.world, "Propset manifest world differs from envelope");
}

void write(Writer& w, const PropsetBaselineView& value)
{
    require_with_context(value.context.world == value.baseline.world && value.context.sequence == value.baseline.source_sequence,
        "Propset baseline world/sequence differs from envelope");
    header(w, 9, 0, value.context);
    write(w, value.baseline);
}

void read(Reader& r, PropsetBaselineView& value)
{
    (void)header(r, 9, value.context);
    read(r, value.baseline);
    require_with_context(value.context.world == value.baseline.world && value.context.sequence == value.baseline.source_sequence,
        "Propset baseline world/sequence differs from envelope");
}
} // namespace view_wire

} // namespace nw::server
