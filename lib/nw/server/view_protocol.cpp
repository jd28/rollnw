#include "view_protocol_internal.hpp"

namespace nw::server {
using namespace view_wire;

namespace view_wire {
void context(const ViewContext& value)
{
    ERRARE("[server/view-wire] world={} subscription={} sequence={}", value.world, value.subscription, value.sequence);
    require_with_context(value.world && value.subscription && value.subscription <= INT64_MAX && value.sequence <= INT64_MAX,
        "Invalid view context");
}

void header(Writer& w, uint8_t kind, uint8_t flags, const ViewContext& value)
{
    context(value);
    w.u32(0x56574e52); // RNWV
    w.integer(view_protocol_version, 2);
    w.u8(kind);
    w.u8(flags);
    w.u64(value.world);
    w.u64(value.subscription);
    w.u64(value.sequence);
}

uint8_t header(Reader& r, uint8_t kind, ViewContext& value)
{
    require_with_context(r.u32() == 0x56574e52, "Unsupported view header");
    require_with_context(r.integer(2) == view_protocol_version && r.u8() == kind,
        "Unsupported view header version/kind");
    const auto flags = r.u8();
    const uint8_t max_flags = kind == 1 ? 31 : kind == 18 ? 3
                                                          : (kind == 3 || kind == 17 || kind == 19 ? 1 : 0);
    require_with_context(flags <= max_flags, "Unsupported view flags");
    value = {r.u64(), r.u64(), r.u64()};
    context(value);
    return flags;
}

bool valid_handle(ObjectHandle value)
{
    return value.id != object_invalid && value.version != ObjectHandle::max_version;
}

bool placed_type(ObjectType type)
{
    return type == ObjectType::creature || type == ObjectType::door || type == ObjectType::encounter
        || type == ObjectType::item || type == ObjectType::placeable || type == ObjectType::sound
        || type == ObjectType::store || type == ObjectType::trigger || type == ObjectType::waypoint;
}
} // namespace view_wire

bool standalone_view_scope(ObjectHandle value) noexcept
{
    return valid_handle(value) && placed_type(value.type);
}

bool validate_workspace_operations(std::span<const WorkspaceObjectOperations> input, std::string& error)
{
    ERRARE("[server/operation-wire] validate records={} limit={}", input.size(), workspace_operations_batch_limit);
    error.clear();
    try {
        require_with_context(input.size() <= workspace_operations_batch_limit, "Invalid workspace operation batch capacity");
        Budget wire{0, batch_bytes_limit<WorkspaceObjectOperations>}, owned{0, batch_bytes_limit<WorkspaceObjectOperations>};
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/operation-wire] validate record={}", i);
            Writer writer{{}, {0, workspace_operation_limit, &wire}, {0, workspace_operation_limit, &owned}, true};
            writer.owned.add(sizeof(WorkspaceObjectOperations));
            write(writer, input[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_workspace_operations(std::span<const WorkspaceObjectOperations> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_workspace_operations(std::span<const std::string_view> input, std::span<WorkspaceObjectOperations> output, std::string& error) { return decode(input, output, error); }

bool encode_object_views(std::span<const ObjectViewSnapshot> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool encode_object_visuals(std::span<const ObjectVisualSnapshot> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }
bool decode_object_visuals(std::span<const std::string_view> input, std::span<ObjectVisualSnapshot> output, std::string& error) { return decode(input, output, error); }

bool decode_object_views(std::span<const std::string_view> input, std::span<ObjectViewSnapshot> output, std::string& error) { return decode(input, output, error); }

bool encode_propset_baselines(std::span<const PropsetBaseline> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_propset_baselines(std::span<const std::string_view> input, std::span<PropsetBaseline> output, std::string& error) { return decode(input, output, error); }

bool encode_propset_manifest_views(std::span<const PropsetManifestView> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_propset_manifest_views(std::span<const std::string_view> input, std::span<PropsetManifestView> output, std::string& error) { return decode(input, output, error); }

bool encode_propset_baseline_views(std::span<const PropsetBaselineView> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_propset_baseline_views(std::span<const std::string_view> input, std::span<PropsetBaselineView> output, std::string& error) { return decode(input, output, error); }

bool validate_propset_baselines(const PropsetManifest& manifest, std::span<const PropsetCaptureRequest> requests,
    std::span<const PropsetBaseline> input, std::string& error)
{
    ERRARE("[server/propset-wire] validate requests {} baselines {} limit {}", requests.size(), input.size(), propset_baseline_batch_limit);
    static_assert(propset_baseline_batch_limit == view_batch_limit);
    try {
        require_with_context(requests.size() == input.size() && input.size() <= propset_baseline_batch_limit,
            "Invalid propset baseline validation batch capacity");
        const bool valid = validate_propset_manifests(std::span{&manifest, 1}, error);
        require_with_context(valid, error);
        Budget wire, owned;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& value = input[i];
            const auto& request = requests[i];
            ERRARE("[server/propset-wire] validate group {} request world {} generation {} sequence {} fields {}",
                i, request.world, request.generation, request.source_sequence, request.fields.size());
            require_with_context(value.world == manifest.world && value.generation == manifest.generation
                    && request.world == value.world && request.generation == value.generation
                    && request.source_sequence == value.source_sequence,
                "Stale propset baseline world/generation/sequence");
            require_with_context(request.fields.size() == value.fields.size(), "Propset baseline field count differs from request");
            Writer check{{}, {0, smalls::propset_snapshot_bytes_limit, &wire}, {0, smalls::propset_snapshot_bytes_limit, &owned}, true};
            check.owned.add(sizeof(value));
            write(check, value);
            for (size_t j = 0; j < value.fields.size(); ++j) {
                const auto& row = value.fields[j];
                const auto& selected = request.fields[j];
                ERRARE("[server/propset-wire] validate field {} owner {} schema {} field {} requested first {} count {}",
                    j, selected.target.owner.to_ull(), selected.target.schema, selected.target.field, selected.first, selected.count);
                require_with_context(row.target == selected.target && row.first == selected.first, "Unrequested propset baseline field/page");
                require_with_context(row.target.schema <= manifest.schemas.size(), "Unknown propset baseline schema ID");
                const auto& schema = manifest.schemas[row.target.schema - 1];
                require_with_context(row.target.field <= schema.fields.size(), "Unknown propset baseline field ID");
                const auto& field = schema.fields[row.target.field - 1];
                ERRARE("[server/propset-wire] declared schema '{}' field '{}' primitive {} shape {} extent {} limit {}",
                    std::string_view{schema.name}, std::string_view{field.name}, uint32_t(field.primitive), uint32_t(field.shape), field.extent, field.total_limit);
                require_with_context(schema.object_type == ObjectType::invalid || schema.object_type == row.target.owner.type
                        || (schema.object_type == ObjectType::creature && row.target.owner.type == ObjectType::player),
                    "Propset baseline owner type differs from schema");
                require_with_context(field.shape != smalls::PropsetFieldShape::record_array,
                    "Record arrays require record baselines, not primitive baselines");
                require_with_context(row.primitive == field.primitive, "Propset baseline primitive differs from schema");
                require_with_context(selected.count > 0 && selected.count <= smalls::propset_snapshot_page_limit
                        && selected.first <= field.total_limit,
                    "Invalid requested propset page range");
                if (field.shape == smalls::PropsetFieldShape::scalar) {
                    require_with_context(selected.first == 0 && selected.count == 1, "Propset scalar request requires first=0 count=1");
                }
                if (row.present) {
                    require_with_context(field.shape == smalls::PropsetFieldShape::dynamic_array
                            ? row.total <= field.total_limit
                            : row.total == field.extent,
                        "Propset baseline total differs from schema");
                    require_with_context(row.count == std::min(selected.count, row.total - row.first), "Incomplete propset baseline page");
                }
                for (size_t prior = 0; prior < j; ++prior) {
                    const auto& other = request.fields[prior];
                    if (other.target != selected.target) { continue; }
                    require_with_context(selected.first >= other.first + other.count || other.first >= selected.first + selected.count,
                        "Overlapping requested propset pages");
                }
            }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_object_visuals(std::span<const ObjectVisualSnapshot> input, std::string& error)
{
    ERRARE("[server/view-wire] validate object visuals count={} limit={}", input.size(), view_batch_limit);
    error.clear();
    try {
        require_with_context(input.size() <= view_batch_limit, "Invalid view batch capacity");
        Budget total, owned;
        for (const auto& snapshot : input) {
            Writer writer{{}, {0, view_bytes_limit, &total}, {0, view_bytes_limit, &owned}, true};
            writer.owned.add(sizeof(snapshot));
            write(writer, snapshot);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_area_views(std::span<const AreaViewSnapshot> input, std::string& error)
{
    ERRARE("[server/view-wire] validate areas count={} limit={}", input.size(), view_batch_limit);
    error.clear();
    try {
        require_with_context(input.size() <= view_batch_limit, "Invalid view batch capacity");
        Budget total, owned;
        for (const auto& snapshot : input) {
            Writer writer{{}, {0, view_bytes_limit, &total}, {0, view_bytes_limit, &owned}, true};
            writer.owned.add(sizeof(snapshot));
            write(writer, snapshot);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_area_membership_deltas(std::span<const AreaMembershipDelta> input, std::string& error)
{
    ERRARE("[server/view-wire] validate memberships count={} limit={}", input.size(), view_batch_limit);
    error.clear();
    try {
        require_with_context(input.size() <= view_batch_limit, "Invalid view batch capacity");
        Budget total, owned;
        for (const auto& snapshot : input) {
            Writer writer{{}, {0, view_bytes_limit, &total}, {0, view_bytes_limit, &owned}, true};
            writer.owned.add(sizeof(snapshot));
            write(writer, snapshot);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_area_views(std::span<const AreaViewSnapshot> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_area_views(std::span<const std::string_view> input, std::span<AreaViewSnapshot> output, std::string& error) { return decode(input, output, error); }

bool encode_area_membership_deltas(std::span<const AreaMembershipDelta> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }
bool decode_area_membership_deltas(std::span<const std::string_view> input, std::span<AreaMembershipDelta> output, std::string& error) { return decode(input, output, error); }

bool encode_area_spatial_deltas(std::span<const AreaSpatialDelta> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_area_spatial_deltas(std::span<const std::string_view> input, std::span<AreaSpatialDelta> output, std::string& error) { return decode(input, output, error); }

bool encode_area_tile_deltas(std::span<const AreaTileDelta> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }
bool decode_area_tile_deltas(std::span<const std::string_view> input, std::span<AreaTileDelta> output, std::string& error) { return decode(input, output, error); }

bool validate_area_tile_deltas(std::span<const AreaTileDelta> input, std::span<const AreaViewSnapshot> output, std::string& error)
{
    try {
        require_with_context(input.size() == output.size() && input.size() <= view_batch_limit, "Invalid tile delta batch capacity");
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& delta = input[i];
            const auto& prior = output[i];
            ERRARE("[server/tile-delta] batch={} area={} baseline={} installed={} next={}", i, delta.area.to_ull(), delta.baseline, prior.context.sequence, delta.context.sequence);
            validate(delta);
            require_with_context(prior.context.world == delta.context.world && prior.context.subscription == delta.context.subscription
                    && prior.context.sequence == delta.baseline && prior.view.area == delta.area,
                "Tile delta baseline differs from installed snapshot");
            validate_tile_delta_grid(delta.tiles, prior.view);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool apply_area_tile_deltas(std::span<const AreaTileDelta> input, std::span<AreaViewSnapshot> output, std::string& error)
{
    if (!validate_area_tile_deltas(input, output, error)) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        for (const auto& row : input[i].tiles) {
            output[i].view.tiles[row.index] = row.tile;
        }
        output[i].context = input[i].context;
    }
    return true;
}

namespace view_wire {
using AreaSpatialIndices = std::array<std::array<uint32_t, area_spatial_delta_rows_limit>, view_batch_limit>;

void resolve_area_spatial_deltas(std::span<const AreaSpatialDelta> input,
    std::span<const AreaViewSnapshot> output, AreaSpatialIndices& indices)
{
    require_with_context(input.size() == output.size() && input.size() <= view_batch_limit, "Invalid area delta batch capacity");
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& delta = input[i];
        const auto& prior = output[i];
        ERRARE("[server/area-delta] batch={} area={} baseline={} installed={} next={}", i,
            delta.area.to_ull(), delta.baseline, prior.context.sequence, delta.context.sequence);
        validate(delta);
        require_with_context(prior.context.world == delta.context.world && prior.context.subscription == delta.context.subscription
                && prior.context.sequence == delta.baseline && prior.view.area == delta.area,
            "Area delta baseline differs from installed snapshot");
        require_with_context(prior.view.objects.size() <= view_objects_limit, "Installed area object count exceeds limit");
        for (size_t j = 0; j < delta.objects.size(); ++j) {
            const auto& row = delta.objects[j];
            ERRARE("[server/area-delta] row={} owner={}", j, row.object.to_ull());
            const auto found = std::ranges::find(prior.view.objects, row.object, &ViewObject::object);
            require_with_context(found != prior.view.objects.end(), "Area delta owner is absent from installed snapshot");
            const auto index = static_cast<uint32_t>(found - prior.view.objects.begin());
            const auto overlay = std::ranges::find(prior.view.toolset.objects, index, &ViewToolsetObject::object);
            require_with_context(overlay == prior.view.toolset.objects.end()
                    || (!overlay->spawns.count && (!overlay->points.count || (row.orientation == found->orientation && row.scale == found->scale))),
                "Area spatial delta requires dependent geometry updates");
            indices[i][j] = index;
        }
    }
}
} // namespace view_wire

bool validate_area_spatial_deltas(std::span<const AreaSpatialDelta> input, std::span<const AreaViewSnapshot> output, std::string& error)
{
    ERRARE("[server/area-delta] validate input={} output={}", input.size(), output.size());
    try {
        AreaSpatialIndices indices{};
        resolve_area_spatial_deltas(input, output, indices);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool apply_area_spatial_deltas(std::span<const AreaSpatialDelta> input, std::span<AreaViewSnapshot> output, std::string& error)
{
    ERRARE("[server/area-delta] apply input={} output={}", input.size(), output.size());
    try {
        AreaSpatialIndices indices{};
        resolve_area_spatial_deltas(input, output, indices);
        for (size_t i = 0; i < input.size(); ++i) {
            for (size_t j = 0; j < input[i].objects.size(); ++j) {
                const auto& row = input[i].objects[j];
                auto& destination = output[i].view.objects[indices[i][j]];
                destination.position = row.position;
                destination.orientation = row.orientation;
                destination.scale = row.scale;
            }
            output[i].context = input[i].context;
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool valid_view_transfer_message(const ViewTransferMessage& message, std::string& error)
{
    ERRARE("[server/view-wire] transfer operation={} world={} subscription={} sequence={} offset={} decoded={}", static_cast<int>(message.op), message.key.context.world, message.key.context.subscription, message.key.context.sequence, message.offset, message.decoded);
    error.clear();
    try {
        validate(message, message.payload.size());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_view_transfers(std::span<const ViewTransferMessage> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_view_transfers(std::span<const std::string_view> input, std::span<ViewTransferMessage> output, std::string& error) { return decode(input, output, error); }

bool valid_view_interest(const ViewInterestMessage& value, std::string& error)
{
    ERRARE("[server/view-wire] interest operation={} kind={} request={} world={} subscription={}", static_cast<int>(value.op), static_cast<int>(value.key.kind), value.request, value.key.context.world, value.key.context.subscription);
    error.clear();
    try {
        validate(value);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_inspection_views(std::span<const InspectionViewSnapshot> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_inspection_views(std::span<const std::string_view> input, std::span<InspectionViewSnapshot> output, std::string& error) { return decode(input, output, error); }

bool validate_module_views(std::span<const ModuleViewSnapshot> input, std::string& error)
{
    ERRARE("[server/view-wire] validate modules count={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= view_batch_limit, "Invalid module view batch capacity");
        Budget total, owned;
        for (const auto& snapshot : input) {
            Writer writer{{}, {0, object_inspection_bytes_limit, &total}, {0, object_inspection_bytes_limit, &owned}, true};
            writer.owned.add(sizeof(snapshot));
            write(writer, snapshot);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_module_views(std::span<const ModuleViewSnapshot> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_module_views(std::span<const std::string_view> input, std::span<ModuleViewSnapshot> output, std::string& error) { return decode(input, output, error); }

bool encode_list_views(std::span<const ListViewSnapshot> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_list_views(std::span<const std::string_view> input, std::span<ListViewSnapshot> output, std::string& error) { return decode(input, output, error); }

bool validate_variable_views(std::span<const VariableViewSnapshot> input, std::string& error)
{
    ERRARE("[server/view-wire] validate variables count={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= view_batch_limit, "Invalid variable view batch capacity");
        Budget total, owned;
        for (const auto& snapshot : input) {
            Writer writer{{}, {0, scalar_variable_bytes_limit, &total}, {0, scalar_variable_bytes_limit, &owned}, true};
            writer.owned.add(sizeof(snapshot));
            write(writer, snapshot);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_variable_views(std::span<const VariableViewSnapshot> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_variable_views(std::span<const std::string_view> input, std::span<VariableViewSnapshot> output, std::string& error) { return decode(input, output, error); }

bool validate_inventory_views(std::span<const InventoryPageSnapshot> input, std::string& error)
{
    ERRARE("[server/view-wire] validate inventory snapshots count={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= view_batch_limit, "Invalid inventory view batch capacity");
        Budget total, owned;
        for (const auto& snapshot : input) {
            Writer writer{{}, {0, inventory_view_bytes_limit, &total}, {0, inventory_view_bytes_limit, &owned}, true};
            writer.owned.add(sizeof(snapshot));
            write(writer, snapshot);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_inventory_views(std::span<const InventoryPageSnapshot> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_inventory_views(std::span<const std::string_view> input, std::span<InventoryPageSnapshot> output, std::string& error) { return decode(input, output, error); }

bool validate_item_icon_views(std::span<const ItemIconViewSnapshot> input, std::string& error)
{
    ERRARE("[server/view-wire] validate icon snapshots count={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= view_batch_limit, "Invalid icon view batch capacity");
        Budget total, owned;
        for (const auto& snapshot : input) {
            Writer writer{{}, {0, item_icon_view_bytes_limit, &total}, {0, item_icon_view_bytes_limit, &owned}, true};
            writer.owned.add(sizeof(snapshot));
            write(writer, snapshot);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_item_icon_views(std::span<const ItemIconViewSnapshot> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_item_icon_views(std::span<const std::string_view> input, std::span<ItemIconViewSnapshot> output, std::string& error) { return decode(input, output, error); }

bool encode_information_records(std::span<const InformationRecordsView> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_information_records(std::span<const std::string_view> input, std::span<InformationRecordsView> output, std::string& error) { return decode(input, output, error); }

bool validate_information_records(const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, std::string& error)
{
    ERRARE("[server/record-wire] validate request {} results {}", request.request, input.results.size());
    try {
        require_with_context(request.op == ViewInterestOp::open && request.key.kind == ViewKind::information_records, "Expected a record open request");
        validate(request);
        if (!validate_record_selections(manifest, request.records, error)) { return false; }
        Writer check{{}, {0, information_records_bytes_limit}, {0, information_records_bytes_limit}, true};
        check.owned.add(sizeof(input));
        write(check, input);
        require_with_context(input.context.world == manifest.world && input.context.world == request.key.context.world
                && input.context.sequence == request.source_sequence && input.generation == manifest.generation
                && input.generation == request.propset_generation && input.manifest_subscription == request.manifest_subscription
                && input.catalogue_generation == request.catalogue_generation
                && input.scope == view_scope(request),
            "Record response identity differs from the installed manifest or request");
        require_with_context(input.results.size() == request.records.size(), "Record response count differs from request");
        for (size_t i = 0; i < input.results.size(); ++i) {
            const auto& result = input.results[i];
            require_with_context(result.selection == request.records[i], "Record response selection/order differs from request");
            const auto& descriptor = manifest.views[result.selection.view - 1].records;
            for (uint32_t p = 0; p < result.pages.size(); ++p) {
                ERRARE("[server/record-wire] result {} page {} rows {}", i, p, result.total);
                const auto count = std::min(smalls::record_snapshot_page_limit, result.total - p * smalls::record_snapshot_page_limit);
                validate_record_values(descriptor.columns, count, result.pages[p]);
            }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_rule_catalogue_manifests(std::span<const RuleCatalogueManifestView> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_rule_catalogue_manifests(std::span<const std::string_view> input, std::span<RuleCatalogueManifestView> output, std::string& error) { return decode(input, output, error); }

bool encode_rule_catalogue_pages(std::span<const RuleCataloguePagesView> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_rule_catalogue_pages(std::span<const std::string_view> input, std::span<RuleCataloguePagesView> output, std::string& error) { return decode(input, output, error); }

bool validate_rule_catalogue_manifests(std::span<const RuleCatalogueManifestView> input, std::string& error)
{
    ERRARE("[server/rule-wire] validate manifests {}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= view_batch_limit, "Rule manifest validation batch exceeds 16");
        Budget wire, owned;
        for (const auto& manifest : input) {
            Writer check{{}, {0, rule_catalogue_view_bytes_limit, &wire}, {0, rule_catalogue_view_bytes_limit, &owned}, true};
            check.owned.add(sizeof(manifest));
            write(check, manifest);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_rule_catalogue_pages(const RuleCatalogueManifestView& manifest,
    std::span<const RuleCatalogueRequest> requests, const RuleCataloguePagesView& input, std::string& error)
{
    ERRARE("[server/rule-wire] validate page requests {} received {} generation {}", requests.size(), input.pages.size(), input.generation);
    error.clear();
    try {
        const bool valid_manifest = validate_rule_catalogue_manifests({&manifest, 1}, error);
        require_with_context(valid_manifest, error);
        Writer check{{}, {0, rule_catalogue_view_bytes_limit}, {0, rule_catalogue_view_bytes_limit}, true};
        check.owned.add(sizeof(input));
        write(check, input);
        require_with_context(input.context.world == manifest.context.world && input.generation == manifest.generation
                && input.manifest_subscription == manifest.context.subscription && input.context.sequence >= manifest.context.sequence,
            "Rule pages do not match the current manifest world, generation, subscription or sequence");
        require_with_context(requests.size() == input.pages.size(), "Rule page response count differs from requests");
        std::vector<std::pair<uint32_t, int32_t>> keys;
        keys.reserve(requests.size() * smalls::record_snapshot_page_limit);
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& request = requests[i];
            const auto& page = input.pages[i];
            ERRARE("[server/rule-wire] requested world {} generation {} catalogue {} page {}; received catalogue {} page {}",
                request.world, request.generation, request.catalogue, request.page, page.catalogue, page.page);
            require_with_context(request.world == manifest.context.world && request.generation == manifest.generation
                    && request.catalogue == page.catalogue && request.page == page.page && page.catalogue <= manifest.catalogues.size(),
                "Unrequested or unknown rule catalogue page");
            const auto& descriptor = manifest.catalogues[page.catalogue - 1];
            const auto pages = std::max(1u, (descriptor.total + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit);
            ERRARE("[server/rule-wire] catalogue '{}' total {} pages {}", std::string_view{descriptor.name}, descriptor.total, pages);
            require_with_context(page.page < pages, "Rule page exceeds its declared catalogue");
            const auto count = std::min(smalls::record_snapshot_page_limit, descriptor.total - page.page * smalls::record_snapshot_page_limit);
            validate_record_values(descriptor.columns, count, page);
            for (uint32_t row = 0; row < count; ++row) {
                keys.emplace_back(page.catalogue, page.integers[row]);
            }
        }
        std::ranges::sort(keys);
        const auto duplicate = std::ranges::adjacent_find(keys);
        ERRARE("[server/rule-wire] duplicate catalogue {} key {}", duplicate == keys.end() ? 0 : duplicate->first, duplicate == keys.end() ? 0 : duplicate->second);
        require_with_context(duplicate == keys.end(), "Repeated rule catalogue key across requested pages");
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_propset_manifests(std::span<const PropsetManifest> input, std::string& error)
{
    ERRARE("[server/propset-wire] validate manifests count {} limit {}", input.size(), view_batch_limit);
    try {
        require_with_context(input.size() <= view_batch_limit, "Propset manifest batch exceeds 16");
        Budget wire, owned;
        for (const auto& manifest : input) {
            Writer check{{}, {0, propset_manifest_bytes_limit, &wire}, {0, propset_manifest_owned_limit, &owned}, true};
            check.owned.add(sizeof(PropsetManifest));
            write(check, manifest);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_propset_manifests(std::span<const PropsetManifest> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_propset_manifests(std::span<const std::string_view> input, std::span<PropsetManifest> output, std::string& error) { return decode(input, output, error); }

bool encode_view_interests(std::span<const ViewInterestMessage> input, std::span<std::string> output, std::string& error) { return encode(input, output, error); }

bool decode_view_interests(std::span<const std::string_view> input, std::span<ViewInterestMessage> output, std::string& error) { return decode(input, output, error); }

} // namespace nw::server
