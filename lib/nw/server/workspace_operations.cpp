#include "workspace_operations.hpp"

#include "../kernel/Config.hpp"
#include "../kernel/Kernel.hpp"
#include "../objects/Creature.hpp"
#include "../objects/Item.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "catalog_views.hpp"
#include "workspace_files.hpp"

#include <algorithm>
#include <array>
#include <tuple>

namespace nw::server {
namespace {

void current(smalls::Runtime& runtime, const PropsetBindings& propsets, const TextBindings& texts)
{
    std::string error;
    const bool valid = current_text_bindings(runtime, texts, error);
    require_with_context(valid, error);
    require_with_context(propsets.manifest().world == texts.world() && propsets.manifest().generation == texts.generation()
            && propsets.runtime_generation() == texts.runtime_generation(),
        "Workspace operation bindings have different epochs");
    const auto& profile = kernel::config().profile();
    require_with_context(profile && !profile->empty() && profile->size() <= 256, "Workspace operations require a bounded selected profile");
}

// Only temporary TypeIDs and index tables live here. Registration is read once
// per selected owner type; the retained operation contains names and UUIDs only.
struct SerializerFields {
    std::array<std::vector<smalls::TypeID>, static_cast<size_t>(ObjectType::player) + 1> registered;
    std::array<bool, static_cast<size_t>(ObjectType::player) + 1> loaded{};

    void check(smalls::Runtime& runtime, ObjectHandle owner, smalls::TypeID type,
        smalls::PropsetNativeStorage native_storage = smalls::PropsetNativeStorage::propset)
    {
        if (native_storage == smalls::PropsetNativeStorage::item_visuals) {
            ERRARE("[server/operations] serializer owner={} schema='{}'", owner.to_ull(), smalls::item_visuals_schema_name);
            require_with_context(owner.type == ObjectType::item
                    && kernel::objects().components().find_item_visuals(owner) != nullptr,
                "Durable item visual operation requires an Item with visual storage");
            return;
        }
        if (native_storage == smalls::PropsetNativeStorage::item_properties) {
            ERRARE("[server/operations] serializer owner={} schema='{}'", owner.to_ull(), smalls::item_properties_schema_name);
            require_with_context(owner.type == ObjectType::item,
                "Durable item property operation requires an Item owner");
            return;
        }
        if (native_storage == smalls::PropsetNativeStorage::area_fields) {
            ERRARE("[server/operations] serializer owner={} schema='{}'", owner.to_ull(), smalls::area_fields_schema_name);
            require_with_context(owner.type == ObjectType::area,
                "Durable Area field operation requires an Area owner");
            return;
        }
        if (native_storage == smalls::PropsetNativeStorage::module_fields) {
            ERRARE("[server/operations] serializer owner={} schema='{}'", owner.to_ull(), smalls::module_fields_schema_name);
            require_with_context(owner.type == ObjectType::module,
                "Durable Module field operation requires a Module owner");
            return;
        }
        ERRARE("[server/operations] serializer owner={} schema='{}'", owner.to_ull(), runtime.type_name(type));
        require_with_context(owner.type > ObjectType::invalid && owner.type <= ObjectType::player
                && owner.type != ObjectType::area && owner.type != ObjectType::module,
            "This workspace root does not serialize runtime propsets");
        const auto* definition = runtime.get_struct_def(type);
        require_with_context(definition && definition->is_propset && !definition->is_transient,
            "Durable operations require a non-transient propset");
        const auto index = static_cast<size_t>(owner.type);
        if (!loaded[index]) {
            runtime.object_propset_types(owner.type, registered[index]);
            loaded[index] = true;
        }
        require_with_context(std::ranges::find(registered[index], type) != registered[index].end(),
            "Workspace serializer does not include this propset");
    }
};

struct PrimitiveBinding {
    uint32_t schema = 0, field = 0;
    smalls::TypeID type{};
    smalls::PropsetNativeStorage native_storage = smalls::PropsetNativeStorage::propset;
};

std::vector<PrimitiveBinding> bind_primitives(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const WorkspacePrimitiveDescriptor> input)
{
    std::vector<PrimitiveBinding> result;
    std::vector<smalls::PropsetFieldRequest> requests;
    result.reserve(input.size());
    requests.reserve(input.size());
    for (const auto& row : input) {
        ERRARE("[server/operations] primitive schema='{}' field='{}'", std::string_view{row.schema}, std::string_view{row.field.name});
        const auto& schemas = bindings.manifest().schemas;
        const auto schema = std::ranges::lower_bound(schemas, row.schema, {}, &PropsetSchema::name);
        require_with_context(schema != schemas.end() && schema->name == row.schema && schema->object_type == row.object_type,
            "Workspace primitive schema is missing or changed");
        const auto field = std::ranges::lower_bound(schema->fields, row.field.name, {}, &PropsetSchemaField::name);
        require_with_context(field != schema->fields.end() && *field == row.field, "Workspace primitive field description changed");
        const auto schema_id = static_cast<uint32_t>(schema - schemas.begin()) + 1;
        const auto field_id = static_cast<uint32_t>(field - schema->fields.begin()) + 1;
        require_with_context(bindings.assignment_allowed(schema_id, field_id), "Workspace primitive is no longer assignable");
        smalls::PropsetFieldRequest native_request;
        if (smalls::resolve_native_propset_field(row.schema, row.field.name, native_request)) {
            const auto expected_type = native_request.native_storage == smalls::PropsetNativeStorage::area_fields
                ? ObjectType::area
                : native_request.native_storage == smalls::PropsetNativeStorage::module_fields ? ObjectType::module
                                                                                               : ObjectType::item;
            require_with_context(row.object_type == expected_type, "Workspace native primitive schema owner type mismatch");
            result.push_back({schema_id, field_id, smalls::invalid_type_id, native_request.native_storage});
            requests.push_back(native_request);
            continue;
        }
        const auto type = runtime.type_id(row.schema, false);
        const auto* definition = runtime.get_struct_def(type);
        require_with_context(definition && definition->is_propset && runtime.type_name(type) == row.schema
                && definition->propset_object_type == row.object_type,
            "Workspace primitive native schema changed");
        const auto index = definition->field_index(row.field.name);
        require_with_context(index < definition->field_count, "Workspace primitive native field is missing");
        result.push_back({schema_id, field_id, type});
        requests.push_back({type, index});
    }
    smalls::PropsetFieldBindings local;
    std::string error;
    const bool described = runtime.describe_propset_fields(requests, local, error);
    require_with_context(described, error);
    require_with_context(local.generation() == bindings.runtime_generation(), "Workspace primitive Runtime generation changed");
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& recorded = input[i].field;
        const auto& actual = local.fields()[i];
        ERRARE("[server/operations] native primitive schema='{}' field='{}'", std::string_view{input[i].schema}, std::string_view{recorded.name});
        require_with_context(actual.schema_name == input[i].schema && actual.field_name == recorded.name
                && actual.primitive == recorded.primitive && actual.shape == recorded.shape && actual.extent == recorded.extent,
            "Workspace primitive native shape changed");
        auto type = actual.element_type;
        size_t chain = 0;
        for (;;) {
            const auto* native = runtime.get_type(type);
            require_with_context(native && chain < recorded.types.size(), "Workspace primitive declared type chain changed");
            const auto kind = native->type_kind == smalls::TK_newtype ? PropsetTypeKind::newtype
                : native->type_kind == smalls::TK_alias               ? PropsetTypeKind::alias
                                                                      : PropsetTypeKind::primitive;
            const auto& expected = recorded.types[chain++];
            require_with_context(expected.kind == kind && runtime.type_name(type) == expected.name,
                "Workspace primitive declared type changed");
            if (kind == PropsetTypeKind::primitive) { break; }
            require_with_context(native->type_params[0].is<smalls::TypeID>(), "Workspace primitive type chain is invalid");
            type = native->type_params[0].as<smalls::TypeID>();
        }
        require_with_context(chain == recorded.types.size(), "Workspace primitive declared type chain has extra entries");
    }
    return result;
}

WorkspaceTextDescriptor describe_text(smalls::Runtime& runtime, const TextBindings& bindings,
    const TextFieldTarget& target, const ObjectLocStringTarget& native, SerializerFields& serializers)
{
    const auto& field = bindings.fields()[target.field - 1];
    WorkspaceTextDescriptor result{{field.name, field.storage, {}, {}}, field.object_type};
    switch (native.storage) {
    case ObjectTextStorage::object_name:
    case ObjectTextStorage::area_name:
    case ObjectTextStorage::module_name:
    case ObjectTextStorage::module_description:
        break;
    case ObjectTextStorage::propset_text_ref: {
        serializers.check(runtime, target.owner, native.propset_type);
        const auto* definition = runtime.get_struct_def(native.propset_type);
        require_with_context(definition && native.field_index < definition->field_count, "Workspace text destination is missing");
        result.declaration.schema = runtime.type_name(native.propset_type);
        result.declaration.field = definition->fields[native.field_index].name.view();
        break;
    }
    default:
        require_with_context(false, "Workspace text destination has no supported document identity");
    }
    return result;
}

std::vector<ObjectLocStringTarget> resolve_texts(smalls::Runtime& runtime, const TextBindings& bindings,
    std::span<const TextFieldTarget> targets)
{
    std::vector<ObjectLocStringTarget> result(targets.size());
    std::string error;
    const bool resolved = resolve_text_targets(runtime, bindings, targets, result, error);
    require_with_context(resolved, error);
    return result;
}

uint64_t primitive_version(const PropsetVersions& versions, PropsetGrantedField target, uint32_t element)
{
    const auto rows = versions.rows();
    const auto found = std::ranges::lower_bound(rows, std::tie(target, element), {},
        [](const auto& row) { return std::tie(row.target, row.element); });
    return found != rows.end() && found->target == target && found->element == element ? found->version : 1;
}

uint64_t text_version(const ObjectFieldVersions& versions, const TextFieldSelection& target)
{
    const auto rows = versions.rows();
    const auto found = std::ranges::lower_bound(rows, target, {}, &TextSlotVersion::target);
    return found != rows.end() && found->target == target ? found->version : 1;
}

void check_paths(const WorkspaceObjectOperations& input, std::span<const std::string> paths)
{
    require_with_context(!paths.empty() && paths.size() <= workspace_file_limit, "Invalid workspace operation path count");
    std::array<bool, smalls::propset_snapshot_objects_limit> written{};
    const auto mark = [&](const auto& rows) {
        for (const auto& row : rows) {
            written[row.owner] = true;
        }
    };
    mark(input.primitives);
    mark(input.arrays);
    mark(input.records);
    mark(input.localized);
    mark(input.strrefs);
    mark(input.strings);
    mark(input.spatial);
    mark(input.spawns);
    mark(input.variables);
    mark(input.placements);
    mark(input.memberships);
    for (const auto& row : input.tiles) {
        written[input.tile_grids[row.grid].owner] = true;
    }
    std::vector<std::string> keys;
    for (const auto& path : paths) {
        auto key = detail::workspace_path_key(path);
        require_with_context(std::ranges::find(keys, key) == keys.end(), "Duplicate workspace operation storage path");
        bool selected = false;
        for (size_t i = 0; i < input.owners.size(); ++i) {
            selected |= written[i] && input.owners[i].path == path;
        }
        require_with_context(selected, "Workspace operation storage path has no written owner");
        keys.push_back(std::move(key));
    }
    for (size_t i = 0; i < input.owners.size(); ++i) {
        require_with_context(!written[i] || std::ranges::find(paths, input.owners[i].path) != paths.end(),
            "Workspace operation written owner path is missing from storage membership");
    }
}

} // namespace

bool capture_workspace_operations(smalls::Runtime& runtime, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const WorkspaceDocumentIdentities> identities,
    const ObjectAssignmentEffects& input, WorkspaceObjectOperations& output, std::string& error, const TileBindings* tiles)
{
    ERRARE("[server/operations] capture primitive slots={} localized={} strrefs={}", input.propsets.fields.size(), input.localized.size(), input.strrefs.size());
    error.clear();
    try {
        current(runtime, propsets, texts);
        ObjectAssignmentBatch packed;
        const bool forwarded = forward_object_assignments(propsets, texts, input, packed, error, tiles);
        require_with_context(forwarded, error);
        WorkspaceObjectOperations staged;
        staged.profile = *kernel::config().profile();
        std::vector<ObjectHandle> owners;
        const auto owner_index = [&](ObjectHandle owner) {
            const auto found = std::ranges::find(owners, owner);
            if (found != owners.end()) { return static_cast<uint32_t>(found - owners.begin()); }
            require_with_context(owners.size() < smalls::propset_snapshot_objects_limit, "Workspace operations exceed 16 owners");
            owners.push_back(owner);
            return static_cast<uint32_t>(owners.size() - 1);
        };
        const auto primitive_index = [&](PropsetGrantedField target) {
            const auto& schema = propsets.manifest().schemas[target.schema - 1];
            WorkspacePrimitiveDescriptor descriptor{schema.name, schema.object_type, schema.fields[target.field - 1]};
            auto found = std::ranges::find(staged.primitive_fields, descriptor);
            const auto field = static_cast<uint32_t>(found - staged.primitive_fields.begin());
            if (found == staged.primitive_fields.end()) { staged.primitive_fields.push_back(std::move(descriptor)); }
            return field;
        };
        for (const auto& row : packed.propsets.fields) {
            staged.primitives.push_back({owner_index(row.target.owner), primitive_index(row.target), row.count});
        }
        for (const auto& row : packed.arrays.fields) {
            staged.arrays.push_back({owner_index(row.target.owner), primitive_index(row.target), row.before_count, row.after_count});
        }
        const auto& dependencies = packed.dependencies;
        if (dependencies != PropsetReadDependencies{}) {
            require_with_context(dependencies.world == texts.world() && dependencies.generation == texts.generation()
                    && !dependencies.fields.empty() && dependencies.fields.size() <= smalls::propset_snapshot_fields_limit
                    && dependencies.versions.size() <= propset_assignment_elements_limit,
                "Invalid durable dependency epochs or limits");
            size_t element = 0;
            std::array<size_t, 3> columns{};
            for (const auto& row : dependencies.fields) {
                const auto& schemas = propsets.manifest().schemas;
                require_with_context(row.target.schema && row.target.schema <= schemas.size()
                        && row.target.field && row.target.field <= schemas[row.target.schema - 1].fields.size(),
                    "Invalid durable dependency schema/field");
                const auto& descriptor = schemas[row.target.schema - 1].fields[row.target.field - 1];
                require_with_context(row.primitive == descriptor.primitive && row.count
                        && row.count <= dependencies.versions.size() - element,
                    "Invalid durable dependency primitive/count");
                staged.dependencies.fields.push_back({owner_index(row.target.owner), primitive_index(row.target), row.count});
                for (size_t j = 0; j < row.count; ++j) {
                    require_with_context(dependencies.versions[element + j] && dependencies.versions[element + j] <= INT64_MAX,
                        "Invalid durable dependency revision");
                    if (dependencies.elements.empty()) {
                        require_with_context(row.first < descriptor.extent && j < descriptor.extent - row.first,
                            "Dependency range exceeds field extent");
                        staged.dependencies.elements.push_back(row.first + uint32_t(j));
                    } else {
                        require_with_context(element + j < dependencies.elements.size(), "Missing dependency element index");
                        staged.dependencies.elements.push_back(dependencies.elements[element + j]);
                    }
                }
                const auto append_values = [&](const auto& source, auto& destination) {
                    require_with_context(row.offset == columns[static_cast<size_t>(row.primitive)]
                            && row.offset <= source.size() && row.count <= source.size() - row.offset,
                        "Invalid durable dependency value cut");
                    destination.insert(destination.end(), source.begin() + row.offset, source.begin() + row.offset + row.count);
                };
                switch (row.primitive) {
                case smalls::PropsetPrimitive::integer:
                    append_values(dependencies.expected.integers, staged.dependencies.expected.integers);
                    break;
                case smalls::PropsetPrimitive::real:
                    append_values(dependencies.expected.reals, staged.dependencies.expected.reals);
                    break;
                case smalls::PropsetPrimitive::boolean:
                    append_values(dependencies.expected.booleans, staged.dependencies.expected.booleans);
                    break;
                case smalls::PropsetPrimitive::resref:
                    break;
                }
                columns[static_cast<size_t>(row.primitive)] += row.count;
                element += row.count;
            }
            require_with_context(element == dependencies.versions.size()
                    && (dependencies.elements.empty() || dependencies.elements.size() == element)
                    && columns == std::array{dependencies.expected.integers.size(), dependencies.expected.reals.size(), dependencies.expected.booleans.size()},
                "Unused durable dependency columns");
        }
        SerializerFields serializers;
        const auto primitives = bind_primitives(runtime, propsets, staged.primitive_fields);
        for (const auto& row : staged.primitives) {
            serializers.check(runtime, owners[row.owner], primitives[row.field].type, primitives[row.field].native_storage);
        }
        for (const auto& row : staged.arrays) {
            serializers.check(runtime, owners[row.owner], primitives[row.field].type, primitives[row.field].native_storage);
        }
        for (const auto& row : staged.dependencies.fields) {
            serializers.check(runtime, owners[row.owner], primitives[row.field].type, primitives[row.field].native_storage);
        }
        for (auto& row : packed.records.fields) {
            const auto& schema = propsets.manifest().schemas[row.target.schema - 1];
            const auto& field = schema.fields[row.target.field - 1];
            const auto& record = propsets.manifest().record_schemas[field.record - 1];
            smalls::PropsetFieldRequest native_field;
            if (smalls::resolve_native_propset_field(schema.name, field.name, native_field)) {
                serializers.check(runtime, row.target.owner, native_field.schema, native_field.native_storage);
            } else {
                const auto type = runtime.type_id(schema.name, false);
                serializers.check(runtime, row.target.owner, type);
            }
            WorkspaceRecordDescriptor descriptor{schema.name, field.name, record.name, schema.object_type, field.total_limit, record.columns};
            const auto found = std::ranges::find(staged.record_fields, descriptor);
            const auto index = uint32_t(found - staged.record_fields.begin());
            if (found == staged.record_fields.end()) { staged.record_fields.push_back(std::move(descriptor)); }
            const auto values = [](smalls::RecordPage&& page) {
                return WorkspaceRecordValues{page.count, std::move(page.integers), std::move(page.reals), std::move(page.booleans), std::move(page.strings)};
            };
            staged.records.push_back({owner_index(row.target.owner), index, values(std::move(row.expected)), values(std::move(row.desired))});
        }
        std::vector<TextFieldTarget> targets;
        targets.reserve(packed.localized.size() + packed.strrefs.size());
        for (const auto& row : packed.localized) {
            targets.push_back({row.target.owner, row.target.field});
        }
        for (const auto& row : packed.strrefs) {
            targets.push_back(row.target);
        }
        const auto native = resolve_texts(runtime, texts, targets);
        const auto text_index = [&](size_t index) {
            auto descriptor = describe_text(runtime, texts, targets[index], native[index], serializers);
            const auto found = std::ranges::find(staged.text_fields, descriptor);
            const auto field = static_cast<uint32_t>(found - staged.text_fields.begin());
            if (found == staged.text_fields.end()) { staged.text_fields.push_back(std::move(descriptor)); }
            return field;
        };
        for (size_t i = 0; i < packed.localized.size(); ++i) {
            auto& row = packed.localized[i];
            staged.localized.push_back({owner_index(row.target.owner), text_index(i), row.target.translation,
                row.expected_present, row.desired_present, std::move(row.expected), std::move(row.desired)});
        }
        for (size_t i = 0; i < packed.strrefs.size(); ++i) {
            const auto& row = packed.strrefs[i];
            staged.strrefs.push_back({owner_index(row.target.owner), text_index(packed.localized.size() + i), row.expected, row.desired});
        }
        std::vector<TextFieldTarget> plain_targets;
        for (const auto& row : packed.strings) {
            plain_targets.push_back(row.target);
        }
        std::vector<ObjectStringTarget> plain_native(plain_targets.size());
        const bool plain_resolved = resolve_string_targets(runtime, texts, plain_targets, plain_native, error);
        require_with_context(plain_resolved, error);
        for (size_t i = 0; i < packed.strings.size(); ++i) {
            auto& row = packed.strings[i];
            const auto& field = texts.fields()[row.target.field - 1];
            WorkspaceTextDescriptor descriptor{{field.name, field.storage, {}, {}}, field.object_type};
            if (field.storage == ObjectTextStorage::propset_string || field.storage == ObjectTextStorage::propset_resref) {
                serializers.check(runtime, row.target.owner, plain_native[i].propset_type);
                const auto* definition = runtime.get_struct_def(plain_native[i].propset_type);
                require_with_context(definition && plain_native[i].field_index < definition->field_count,
                    "Workspace plain-string propset destination is missing");
                descriptor.declaration.schema = runtime.type_name(plain_native[i].propset_type);
                descriptor.declaration.field = definition->fields[plain_native[i].field_index].name.view();
            } else if (is_native_named_text_storage(field.storage)) {
                const auto member = native_string_field_name(field.storage, plain_native[i].field_index);
                require_with_context(!member.empty(), "Workspace native string destination is missing");
                descriptor.declaration.field = std::string{member};
            } else if (field.storage == ObjectTextStorage::object_comment) {
                require_with_context(row.target.owner.type != ObjectType::module,
                    "Module IFO does not serialize object comments");
            }
            const auto found = std::ranges::find(staged.text_fields, descriptor);
            const auto index = static_cast<uint32_t>(found - staged.text_fields.begin());
            if (found == staged.text_fields.end()) { staged.text_fields.push_back(std::move(descriptor)); }
            staged.strings.push_back({owner_index(row.target.owner), index, std::move(row.expected), std::move(row.desired)});
        }
        for (const auto& row : packed.variables) {
            staged.variables.push_back({owner_index(row.owner), row.values});
        }
        for (const auto& row : packed.spawns) {
            staged.spawns.push_back({owner_index(row.target), row.expected, row.desired});
        }
        for (const auto& row : packed.spatial) {
            staged.spatial.push_back({owner_index(row.target.owner), row.target.field, row.expected, row.desired});
        }
        if (!packed.placements.empty()) {
            std::array<InventoryPlacementTarget, inventory_placement_rows_limit> placement_targets;
            std::array<InventoryPlacementAssignment, inventory_placement_rows_limit> values;
            for (size_t i = 0; i < packed.placements.size(); ++i) {
                placement_targets[i] = packed.placements[i].target;
            }
            const bool captured = capture_inventory_placements(std::span{placement_targets}.first(packed.placements.size()),
                std::span{values}.first(packed.placements.size()), error);
            require_with_context(captured, error);
        }
        std::vector<ObjectHandle> placement_items;
        for (const auto& row : packed.placements) {
            const auto owner_idx = owner_index(row.target.owner);
            const bool standalone_owner = std::ranges::any_of(identities, [&](const auto& doc) {
                return doc.root() == row.target.owner && standalone_view_scope(doc.root());
            });
            if (standalone_owner) {
                const auto* item_obj = kernel::objects().get<Item>(row.target.item);
                require_with_context(item_obj && item_obj->resref.length(), "Standalone blueprint placement item requires a ResRef");
                uint32_t ref_index = UINT32_MAX;
                if (!row.expected.equipped()) {
                    const auto* owner_obj = kernel::objects().get_object_base(row.target.owner);
                    const auto* inv = owner_obj ? kernel::objects().components().find_inventory(*owner_obj) : nullptr;
                    require_with_context(inv != nullptr, "Standalone blueprint placement owner has no inventory");
                    for (size_t k = 0; k < inv->items.size(); ++k) {
                        if (inv->items[k].item.is<ObjectHandle>() && inv->items[k].item.as<ObjectHandle>() == row.target.item) {
                            ref_index = static_cast<uint32_t>(k);
                            break;
                        }
                    }
                    require_with_context(ref_index < inv->items.size(), "Standalone blueprint placement item is missing from inventory");
                }
                staged.placements.push_back({owner_idx, UINT32_MAX, row.expected, row.desired, ref_index, item_obj->resref});
            } else {
                staged.placements.push_back({owner_idx, static_cast<uint32_t>(placement_items.size()), row.expected, row.desired});
                placement_items.push_back(row.target.item);
            }
        }
        staged.placement_items.resize(placement_items.size());
        if (!placement_items.empty()) {
            const bool items_identified = identify_workspace_objects(kernel::objects(), texts.world(), identities, placement_items, staged.placement_items, error);
            require_with_context(items_identified, error);
        }
        if (!packed.tiles.fields.empty()) {
            std::vector<TileFieldTarget> tile_targets;
            for (const auto& row : packed.tiles.fields) {
                tile_targets.push_back(row.target);
            }
            std::vector<AreaTileFieldTarget> native_tiles(tile_targets.size());
            require_with_context(tiles, "Durable tile capture requires explicit tile bindings");
            const bool resolved = resolve_tile_fields(runtime, *tiles, tile_targets, native_tiles, error);
            require_with_context(resolved, error);
            for (const auto& grid : packed.tiles.grids) {
                staged.tile_grids.push_back({owner_index(grid.owner), grid.width, grid.height, grid.tileset});
            }
            for (size_t i = 0; i < packed.tiles.fields.size(); ++i) {
                const auto& row = packed.tiles.fields[i];
                const WorkspaceTileDescriptor descriptor{tiles->fields()[row.target.field - 1], native_tiles[i].field};
                const auto found = std::ranges::find(staged.tile_fields, descriptor);
                const auto field = uint32_t(found - staged.tile_fields.begin());
                if (found == staged.tile_fields.end()) { staged.tile_fields.push_back(descriptor); }
                const auto grid = std::ranges::lower_bound(packed.tiles.grids, row.target.owner, {}, &TileGridIdentity::owner);
                require_with_context(grid != packed.tiles.grids.end() && grid->owner == row.target.owner, "Durable tile grid is missing");
                staged.tiles.push_back({uint32_t(grid - packed.tiles.grids.begin()), row.target.tile, field, row.expected, row.desired});
            }
            std::ranges::sort(staged.tiles, {}, [](const auto& row) { return std::tie(row.grid, row.cell, row.field); });
        }
        staged.owners.resize(owners.size());
        const bool identified = identify_workspace_objects(kernel::objects(), texts.world(), identities, owners, staged.owners, error);
        require_with_context(identified, error);
        staged.elements = std::move(packed.propsets.elements);
        staged.before = std::move(packed.propsets.expected);
        staged.after = std::move(packed.propsets.desired);
        staged.array_before = std::move(packed.arrays.expected);
        staged.array_after = std::move(packed.arrays.desired);
        const bool valid = validate_workspace_operations(std::span{&staged, 1}, error);
        require_with_context(valid, error);
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_operations(smalls::Runtime& runtime, kernel::Strings& strings,
    const PropsetBindings& propsets, const TextBindings& texts,
    std::span<const WorkspaceDocumentIdentities> identities, PropsetVersions& primitives,
    ObjectFieldVersions& text_versions, const WorkspaceObjectOperations& input,
    std::span<const std::string> paths, PreparedObjectAssignments& output, std::string& error, const TileBindings* tiles, std::span<const ObjectHandle> removed_objects)
{
    ERRARE("[server/operations] prepare owners={} primitive groups={} localized={} strrefs={}",
        input.owners.size(), input.primitives.size(), input.localized.size(), input.strrefs.size());
    error.clear();
    try {
        const bool valid = validate_workspace_operations(std::span{&input, 1}, error);
        require_with_context(valid, error);
        require_with_context(input.memberships.empty(), "Membership operations require the lifecycle coordinator");
        check_paths(input, paths);
        current(runtime, propsets, texts);
        require_with_context(input.profile == *kernel::config().profile(), "Workspace operation profile differs from the selected profile");
        require_with_context(primitives.world() == texts.world() && primitives.generation() == texts.generation()
                && primitives.runtime_generation() == texts.runtime_generation() && text_versions.world() == texts.world()
                && text_versions.generation() == texts.generation() && text_versions.runtime_generation() == texts.runtime_generation(),
            "Workspace recovery version ledgers are stale");
        std::vector<ObjectHandle> owners(input.owners.size());
        const bool resolved = resolve_workspace_objects(kernel::objects(), texts.world(), identities, input.owners, owners, error);
        require_with_context(resolved, error);
        const auto bound = bind_primitives(runtime, propsets, input.primitive_fields);
        SerializerFields serializers;
        ObjectAssignmentBatch staged;
        staged.propsets.world = texts.world();
        staged.propsets.generation = texts.generation();
        std::vector<PropsetRequestedField> primitive_grants;
        std::array<uint32_t, 3> offsets{};
        size_t element = 0;
        for (const auto& row : input.primitives) {
            const auto& field = input.primitive_fields[row.field].field;
            const auto& binding = bound[row.field];
            PropsetGrantedField target{owners[row.owner], binding.schema, binding.field};
            serializers.check(runtime, target.owner, binding.type, binding.native_storage);
            auto& offset = offsets[static_cast<size_t>(field.primitive)];
            staged.propsets.fields.push_back({target, field.primitive, true, field.extent, 0, offset, row.count});
            offset += row.count;
            primitive_grants.push_back({target, 0, field.extent});
            for (uint32_t i = 0; i < row.count; ++i) {
                staged.propsets.versions.push_back(primitive_version(primitives, target, input.elements[element++]));
            }
        }
        if (!input.dependencies.fields.empty()) {
            auto& dependencies = staged.dependencies;
            dependencies.world = texts.world();
            dependencies.generation = texts.generation();
            std::array<uint32_t, 3> dependency_offsets{};
            size_t dependency_element = 0;
            for (const auto& row : input.dependencies.fields) {
                const auto& descriptor = input.primitive_fields[row.field].field;
                const auto& binding = bound[row.field];
                const PropsetGrantedField target{owners[row.owner], binding.schema, binding.field};
                serializers.check(runtime, target.owner, binding.type, binding.native_storage);
                auto& offset = dependency_offsets[static_cast<size_t>(descriptor.primitive)];
                dependencies.fields.push_back({target, descriptor.primitive, true, descriptor.extent, 0, offset, row.count});
                offset += row.count;
                primitive_grants.push_back({target, 0, descriptor.extent});
                for (uint32_t i = 0; i < row.count; ++i) {
                    dependencies.versions.push_back(primitive_version(primitives, target, input.dependencies.elements[dependency_element++]));
                }
            }
            dependencies.elements = input.dependencies.elements;
            dependencies.expected = input.dependencies.expected;
        }
        std::ranges::sort(primitive_grants, {}, &PropsetRequestedField::target);
        staged.propsets.elements = input.elements;
        staged.propsets.expected = input.before;
        staged.propsets.desired = input.after;

        std::vector<PropsetGrantedField> array_grants;
        if (!input.arrays.empty()) {
            staged.arrays.world = texts.world();
            staged.arrays.generation = texts.generation();
            std::array<uint32_t, 4> before_offsets{}, after_offsets{};
            for (const auto& row : input.arrays) {
                const auto& descriptor = input.primitive_fields[row.field].field;
                const auto& binding = bound[row.field];
                const PropsetGrantedField target{owners[row.owner], binding.schema, binding.field};
                serializers.check(runtime, target.owner, binding.type, binding.native_storage);
                const auto column = static_cast<size_t>(descriptor.primitive);
                staged.arrays.fields.push_back({target, descriptor.primitive,
                    before_offsets[column], row.before_count, after_offsets[column], row.after_count,
                    primitive_version(primitives, target, propset_array_version_element)});
                before_offsets[column] += row.before_count;
                after_offsets[column] += row.after_count;
                array_grants.push_back(target);
            }
            staged.arrays.expected = input.array_before;
            staged.arrays.desired = input.array_after;
            std::ranges::sort(array_grants);
        }

        std::vector<PropsetGrantedField> record_grants;
        if (!input.records.empty()) {
            staged.records.world = texts.world();
            staged.records.generation = texts.generation();
            const auto& manifest = propsets.manifest();
            for (const auto& row : input.records) {
                const auto& descriptor = input.record_fields[row.field];
                ERRARE("[server/operations] record schema='{}' field='{}' owner={}",
                    std::string_view{descriptor.schema}, std::string_view{descriptor.field}, owners[row.owner].to_ull());
                const auto schema = std::ranges::lower_bound(manifest.schemas, descriptor.schema, {}, &PropsetSchema::name);
                require_with_context(schema != manifest.schemas.end() && schema->name == descriptor.schema
                        && schema->object_type == descriptor.object_type,
                    "Workspace record schema is missing or changed");
                const auto field = std::ranges::lower_bound(schema->fields, descriptor.field, {}, &PropsetSchemaField::name);
                require_with_context(field != schema->fields.end() && field->name == descriptor.field
                        && field->shape == smalls::PropsetFieldShape::record_array
                        && field->total_limit == descriptor.total_limit && field->record && field->record <= manifest.record_schemas.size(),
                    "Workspace record field description changed");
                const auto& layout = manifest.record_schemas[field->record - 1];
                require_with_context(layout.name == descriptor.record_schema && layout.columns == descriptor.columns,
                    "Workspace record columns changed");
                const PropsetGrantedField target{owners[row.owner], uint32_t(schema - manifest.schemas.begin()) + 1,
                    uint32_t(field - schema->fields.begin()) + 1};
                require_with_context(propsets.assignment_allowed(target.schema, target.field), "Workspace record is no longer assignable");
                smalls::PropsetFieldRequest native_field;
                if (smalls::resolve_native_propset_field(descriptor.schema, descriptor.field, native_field)) {
                    serializers.check(runtime, target.owner, native_field.schema, native_field.native_storage);
                } else {
                    serializers.check(runtime, target.owner, runtime.type_id(descriptor.schema, false));
                }
                PropsetRecordAssignmentField assignment;
                assignment.target = target;
                assignment.version = primitive_version(primitives, target, propset_array_version_element);
                const std::array sources{&row.expected, &row.desired};
                const std::array destinations{&assignment.expected, &assignment.desired};
                for (size_t i = 0; i < sources.size(); ++i) {
                    const auto& source = *sources[i];
                    auto& destination = *destinations[i];
                    destination.schema = descriptor.record_schema;
                    destination.total = destination.count = source.count;
                    destination.columns = descriptor.columns;
                    std::array<uint32_t, 4> column_offsets{};
                    for (auto& column : destination.columns) {
                        const size_t index = column.type == smalls::DataValueType::integer ? 0
                            : column.type == smalls::DataValueType::floating               ? 1
                            : column.type == smalls::DataValueType::boolean                ? 2
                                                                                           : 3;
                        column.offset = column_offsets[index];
                        column_offsets[index] += source.count * column.extent;
                    }
                    destination.integers = source.integers;
                    destination.reals = source.reals;
                    destination.booleans = source.booleans;
                    destination.strings = source.strings;
                }
                staged.records.fields.push_back(std::move(assignment));
                record_grants.push_back(target);
            }
            std::ranges::sort(record_grants);
        }

        std::vector<uint32_t> text_ids;
        for (const auto& row : input.text_fields) {
            const auto fields = texts.fields();
            std::string_view name = row.declaration.name;
            auto found = std::ranges::lower_bound(fields, name, {}, &TextFieldDescription::name);
            std::string canonical;
            if ((found == fields.end() || found->name != name)
                && is_propset_text_storage(row.declaration.storage)) {
                // Durable descriptors retain the native destination. Only recovery
                // may rebind a retired alias to its currently declared canonical name.
                canonical = row.declaration.schema + "." + row.declaration.field;
                name = canonical;
                found = std::ranges::lower_bound(fields, name, {}, &TextFieldDescription::name);
            }
            require_with_context(found != fields.end() && found->name == name
                    && found->storage == row.declaration.storage && found->object_type == row.object_type,
                "Workspace text declaration is missing or changed");
            text_ids.push_back(static_cast<uint32_t>(found - fields.begin()) + 1);
        }
        std::vector<TextFieldTarget> targets;
        std::vector<uint32_t> descriptor_ids;
        for (const auto& row : input.localized) {
            targets.push_back({owners[row.owner], text_ids[row.field]});
            descriptor_ids.push_back(row.field);
        }
        for (const auto& row : input.strrefs) {
            targets.push_back({owners[row.owner], text_ids[row.field]});
            descriptor_ids.push_back(row.field);
        }
        const auto native = resolve_texts(runtime, texts, targets);
        for (size_t i = 0; i < targets.size(); ++i) {
            auto actual = describe_text(runtime, texts, targets[i], native[i], serializers);
            const auto& recorded = input.text_fields[descriptor_ids[i]];
            if (recorded.declaration.storage == ObjectTextStorage::propset_text_ref) {
                // Lookup above permits only the original or canonical name. Keep
                // every native identity check, normalizing only the retired alias.
                actual.declaration.name = recorded.declaration.name;
            }
            require_with_context(actual == recorded, "Workspace text declaration now selects a different destination");
        }
        std::vector<TextFieldSelection> text_grants;
        for (const auto& row : input.localized) {
            TextFieldSelection target{owners[row.owner], text_ids[row.field], row.translation};
            text_grants.push_back(target);
            staged.localized.push_back({target, text_version(text_versions, target), row.expected_present, row.desired_present, row.expected, row.desired});
        }
        for (const auto& row : input.strrefs) {
            TextFieldSelection target{owners[row.owner], text_ids[row.field], UINT32_MAX};
            text_grants.push_back(target);
            staged.strrefs.push_back({{target.owner, target.field}, text_version(text_versions, target), row.expected, row.desired});
        }
        std::vector<TextFieldTarget> plain_replay_targets;
        plain_replay_targets.reserve(input.strings.size());
        for (const auto& row : input.strings) {
            plain_replay_targets.push_back({owners[row.owner], text_ids[row.field]});
        }
        std::vector<ObjectStringTarget> plain_replay_native(plain_replay_targets.size());
        const bool plain_replay_ok = resolve_string_targets(runtime, texts, plain_replay_targets, plain_replay_native, error);
        require_with_context(plain_replay_ok, error);
        for (size_t i = 0; i < input.strings.size(); ++i) {
            const auto& row = input.strings[i];
            const auto& recorded = input.text_fields[row.field];
            const auto& field = texts.fields()[text_ids[row.field] - 1];
            WorkspaceTextDescriptor actual{{recorded.declaration.name, field.storage, {}, {}}, field.object_type};
            if (field.storage == ObjectTextStorage::propset_string || field.storage == ObjectTextStorage::propset_resref) {
                serializers.check(runtime, owners[row.owner], plain_replay_native[i].propset_type);
                const auto* definition = runtime.get_struct_def(plain_replay_native[i].propset_type);
                require_with_context(definition && plain_replay_native[i].field_index < definition->field_count,
                    "Workspace plain-string propset destination is missing");
                actual.declaration.schema = runtime.type_name(plain_replay_native[i].propset_type);
                actual.declaration.field = definition->fields[plain_replay_native[i].field_index].name.view();
            } else if (is_native_named_text_storage(field.storage)) {
                actual.declaration.field = std::string{native_string_field_name(field.storage, plain_replay_native[i].field_index)};
            } else if (field.storage == ObjectTextStorage::object_comment) {
                require_with_context(owners[row.owner].type != ObjectType::module,
                    "Module IFO does not serialize object comments");
            }
            require_with_context(actual == recorded, "Workspace plain-string declaration now selects a different destination");
            const TextFieldSelection target{owners[row.owner], text_ids[row.field], plain_text_selector};
            text_grants.push_back(target);
            staged.strings.push_back({{target.owner, target.field}, text_version(text_versions, target), row.expected, row.desired});
        }
        std::ranges::sort(text_grants);
        std::vector<ObjectSpatialTarget> spatial_grants;
        for (const auto& row : input.spatial) {
            const ObjectSpatialTarget target{owners[row.owner], row.field};
            const auto versions = text_versions.spatial_rows();
            const auto found = std::ranges::lower_bound(versions, target, {}, &SpatialSlotVersion::target);
            const auto version = found != versions.end() && found->target == target ? found->version : 1;
            spatial_grants.push_back(target);
            staged.spatial.push_back({target, version, row.expected, row.desired});
        }
        std::vector<ObjectHandle> spawn_grants;
        for (const auto& row : input.spawns) {
            const auto target = owners[row.owner];
            const auto versions = text_versions.spawn_rows();
            const auto found = std::ranges::lower_bound(versions, target, {}, &SpawnSlotVersion::target);
            const auto version = found != versions.end() && found->target == target ? found->version : 1;
            spawn_grants.push_back(target);
            staged.spawns.push_back({target, version, row.expected, row.desired});
        }
        std::vector<ScalarVariableTarget> variable_grants;
        for (const auto& row : input.variables) {
            ScalarVariableTarget target{owners[row.owner], row.values.expected.name, row.values.expected.type};
            const auto versions = text_versions.variable_rows();
            const auto found = std::ranges::lower_bound(versions, target, {}, &VariableSlotVersion::target);
            const auto version = found != versions.end() && found->target == target ? found->version : 1;
            variable_grants.push_back(std::move(target));
            staged.variables.push_back({owners[row.owner], version, row.values});
        }
        std::vector<ObjectHandle> placement_items(input.placement_items.size());
        if (!placement_items.empty()) {
            const bool items_resolved = resolve_workspace_objects(kernel::objects(), texts.world(), identities, input.placement_items, placement_items, error);
            require_with_context(items_resolved, error);
        }
        std::vector<InventoryPlacementTarget> placement_grants;
        for (const auto& row : input.placements) {
            ObjectHandle item_handle{};
            if (row.item != UINT32_MAX) {
                item_handle = placement_items[row.item];
            } else {
                const auto owner_handle = owners[row.owner];
                if (row.expected.equipped()) {
                    const auto* creature = kernel::objects().get<Creature>(owner_handle);
                    require_with_context(creature != nullptr, "Standalone blueprint equipment owner is stale");
                    const auto* item_obj = get_equipped_item(creature, static_cast<EquipIndex>(row.expected.equip_slot));
                    require_with_context(item_obj && item_obj->resref == row.ref_resref,
                        "Standalone blueprint equipped item does not match journal ResRef");
                    item_handle = item_obj->handle();
                } else {
                    const auto* owner_obj = kernel::objects().get_object_base(owner_handle);
                    const auto* inv = owner_obj ? kernel::objects().components().find_inventory(*owner_obj) : nullptr;
                    require_with_context(inv && row.ref_index < inv->items.size(),
                        "Standalone blueprint placement index is out of range");
                    const auto* item_obj = inventory_item_ptr(inv->items[row.ref_index]);
                    require_with_context(item_obj && item_obj->resref == row.ref_resref,
                        "Standalone blueprint inventory item does not match journal ResRef");
                    item_handle = item_obj->handle();
                }
            }
            InventoryPlacementTarget target{owners[row.owner], item_handle};
            const auto versions = text_versions.placement_rows();
            const auto found = std::ranges::lower_bound(versions, target, {}, &PlacementSlotVersion::target);
            const auto version = found != versions.end() && found->target == target ? found->version : 1;
            placement_grants.push_back(target);
            staged.placements.push_back({target, version, row.expected, row.desired});
        }
        std::vector<TileFieldTarget> tile_grants;
        if (!input.tiles.empty()) {
            require_with_context(tiles && tiles->world() == texts.world() && tiles->generation() == texts.generation(),
                "Durable tile recovery requires current explicit tile bindings");
            std::vector<TileFieldTarget> descriptors;
            for (const auto& descriptor : input.tile_fields) {
                const auto found = std::ranges::find_if(tiles->fields(), [&](const auto& field) {
                    return field.schema == descriptor.field.schema && field.field == descriptor.field.field;
                });
                require_with_context(found != tiles->fields().end() && *found == descriptor.field, "Durable tile field name or domain changed");
                descriptors.push_back({owners.front(), 0, uint32_t(found - tiles->fields().begin()) + 1});
            }
            std::vector<AreaTileFieldTarget> native_tiles(descriptors.size());
            const bool tiles_resolved = resolve_tile_fields(runtime, *tiles, descriptors, native_tiles, error);
            require_with_context(tiles_resolved, error);
            for (size_t i = 0; i < native_tiles.size(); ++i) {
                require_with_context(native_tiles[i].field == input.tile_fields[i].storage, "Durable tile native storage changed");
            }
            staged.tiles.world = texts.world();
            staged.tiles.generation = texts.generation();
            for (const auto& grid : input.tile_grids) {
                staged.tiles.grids.push_back({owners[grid.owner], grid.width, grid.height, grid.tileset});
            }
            for (const auto& row : input.tiles) {
                const auto owner = owners[input.tile_grids[row.grid].owner];
                const TileFieldTarget target{owner, row.cell, descriptors[row.field].field};
                const AreaTileFieldTarget local{owner, row.cell, native_tiles[row.field].field};
                const auto counters = text_versions.tile_rows();
                const auto found = std::ranges::lower_bound(counters, local, {}, &TileSlotVersion::target);
                const auto version = found != counters.end() && found->target == local ? found->version : 1;
                staged.tiles.fields.push_back({target, version, row.expected, row.desired});
                tile_grants.push_back(target);
            }
            std::ranges::sort(staged.tiles.grids, {}, &TileGridIdentity::owner);
            std::ranges::sort(staged.tiles.fields, {}, &TileAssignment::target);
            std::ranges::sort(tile_grants);
        }
        std::ranges::sort(placement_grants);
        std::ranges::sort(variable_grants);
        std::ranges::sort(spawn_grants);
        std::ranges::sort(spatial_grants);
        return prepare_object_assignments(runtime, strings, propsets, texts, primitive_grants, text_grants,
            primitives, text_versions, staged, output, error, nullptr, spatial_grants, spawn_grants, variable_grants, placement_grants, tiles, tile_grants, removed_objects, array_grants, ObjectAssignmentOrigin::durable_replay, record_grants);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
