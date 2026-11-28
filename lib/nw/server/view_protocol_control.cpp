#include "view_protocol_internal.hpp"

namespace nw::server {
using namespace view_wire;

namespace view_wire {
void validate(const ViewTransferMessage& v, size_t payload_size)
{
    context(v.key.context);
    require_with_context(v.key.kind >= ViewKind::area && v.key.kind <= ViewKind::object_visuals && static_cast<uint8_t>(v.key.kind) != 2 && static_cast<uint8_t>(v.key.kind) != 7, "Invalid transfer view kind");
    const size_t limit = v.key.kind == ViewKind::area_membership_delta ? area_membership_delta_bytes_limit : v.key.kind == ViewKind::area_tile_delta ? area_tile_delta_bytes_limit
        : v.key.kind == ViewKind::area_spatial_delta                                                                                                 ? area_spatial_delta_bytes_limit
        : v.key.kind == ViewKind::object                                                                                                             ? object_view_bytes_limit
        : (v.key.kind == ViewKind::area || v.key.kind == ViewKind::object_visuals)                                                                   ? view_bytes_limit
        : v.key.kind == ViewKind::lists                                                                                                              ? object_list_bytes_limit
        : v.key.kind == ViewKind::variables                                                                                                          ? scalar_variable_bytes_limit
        : v.key.kind == ViewKind::propset_manifest                                                                                                   ? propset_manifest_view_bytes_limit
        : v.key.kind == ViewKind::propset_baseline                                                                                                   ? propset_baseline_view_bytes_limit
        : v.key.kind == ViewKind::inventory_pages                                                                                                    ? inventory_view_bytes_limit
        : v.key.kind == ViewKind::item_icons                                                                                                         ? item_icon_view_bytes_limit
        : v.key.kind == ViewKind::information_records                                                                                                ? information_records_bytes_limit
        : v.key.kind == ViewKind::rule_catalogue_manifest || v.key.kind == ViewKind::rule_catalogue_pages                                            ? rule_catalogue_view_bytes_limit
                                                                                                                                                     : object_inspection_bytes_limit;
    require_with_context(v.total >= 32 && v.total <= limit, "Invalid transfer total");
    switch (v.op) {
    case ViewTransferOp::begin:
    case ViewTransferOp::cancel:
        require_with_context(v.offset == 0 && v.decoded == 0 && payload_size == 0, "Invalid transfer announcement/cancel");
        break;
    case ViewTransferOp::request:
        require_with_context(v.offset <= v.total && (v.offset == v.total || v.offset % workspace_frame_decoded_limit == 0)
                && v.decoded == 0 && payload_size == 0,
            "Invalid transfer request");
        break;
    case ViewTransferOp::part:
        require_with_context(v.offset < v.total && v.offset % workspace_frame_decoded_limit == 0
                && v.decoded == std::min<size_t>(workspace_frame_decoded_limit, v.total - v.offset)
                && payload_size != 0 && payload_size <= workspace_frame_wire_limit,
            "Invalid transfer part");
        break;
    default:
        require_with_context(false, "Invalid transfer operation");
    }
}

void write(Writer& w, const ViewTransferMessage& v)
{
    validate(v, v.payload.size());
    w.u32(0x54574e52); // RNWT
    w.integer(view_transfer_version, 2);
    w.u8(static_cast<uint8_t>(v.op));
    w.u8(static_cast<uint8_t>(v.key.kind));
    w.u64(v.key.context.world);
    w.u64(v.key.context.subscription);
    w.u64(v.key.context.sequence);
    w.u32(v.total);
    w.u32(v.offset);
    w.u32(v.decoded);
    w.u32(static_cast<uint32_t>(v.payload.size()));
    w.budget.add(v.payload.size());
    w.owned.add(v.payload.size());
    w.bytes.append(v.payload);
}

void read(Reader& r, ViewTransferMessage& v)
{
    require_with_context(r.u32() == 0x54574e52 && r.integer(2) == view_transfer_version, "Unsupported transfer header");
    v.op = static_cast<ViewTransferOp>(r.u8());
    v.key.kind = static_cast<ViewKind>(r.u8());
    require_with_context(v.key.kind >= ViewKind::area && v.key.kind <= ViewKind::object_visuals
            && static_cast<uint8_t>(v.key.kind) != 2 && static_cast<uint8_t>(v.key.kind) != 7,
        "Invalid or retired view kind");
    v.key.context = {r.u64(), r.u64(), r.u64()};
    v.total = r.u32();
    v.offset = r.u32();
    v.decoded = r.u32();
    const auto count = r.u32();
    require_with_context(count <= workspace_frame_wire_limit && count == r.remaining(), "Invalid transfer payload size");
    validate(v, count);
    r.budget.add(count);
    v.payload = std::string{r.bytes.substr(r.offset, count)};
    r.budget.add(v.payload.capacity() - count + 1);
    r.offset += count;
}

void selection(Writer& w, const InformationRecordSelection& selected)
{
    require_with_context(valid_record_selection(selected), "Invalid record selection syntax");
    w.u64(selected.owner.to_ull());
    w.u32(selected.view);
    w.u8(selected.client);
    w.rows(selected.arguments);
    for (auto argument : selected.arguments) {
        w.i32(argument);
    }
}

void selection(Reader& r, InformationRecordSelection& selected, size_t parameters_limit)
{
    selected.owner = ObjectHandle::from_ull(r.u64());
    selected.view = r.u32();
    selected.client = r.u8();
    r.rows(selected.arguments, parameters_limit, 4, [&](auto& argument) { argument = r.i32(); });
}

void validate(const ViewInterestMessage& v)
{
    require_with_context(v.key.context.world && v.request && v.request <= INT64_MAX, "Invalid view interest identity");
    const bool named = named_information(v);
    const bool records = v.key.kind == ViewKind::information_records;
    const bool propset = v.key.kind == ViewKind::propset_manifest || v.key.kind == ViewKind::propset_baseline;
    const bool catalogue = rule_catalogue_kind(v.key.kind);
    if (v.object != ObjectHandle{}) {
        ERRARE("[server/view-interest] standalone={} area={} module={} kind={}", v.object.to_ull(), v.area.to_ull(), v.module.to_ull(), uint32_t(v.key.kind));
        require_with_context(v.area == ObjectHandle{} && v.module == ObjectHandle{} && standalone_view_scope(v.object), "Invalid standalone interest scope");
        require_with_context(v.key.kind != ViewKind::area && v.key.kind != ViewKind::area_spatial_delta && v.key.kind != ViewKind::area_tile_delta && v.key.kind != ViewKind::area_membership_delta && v.key.kind != ViewKind::module && v.key.kind != ViewKind::propset_manifest && !catalogue,
            "Standalone scope is invalid for this interest kind");
        require_with_context(v.key.kind != ViewKind::inspections || named, "Standalone inspections require named information");
    } else if (v.key.kind == ViewKind::propset_manifest || catalogue) {
        require_with_context(v.area == ObjectHandle{} && v.module == ObjectHandle{}, "Connection metadata has no native scope");
    } else if (v.key.kind == ViewKind::module || ((v.key.kind == ViewKind::variables || propset || named || records) && v.module != ObjectHandle{})) {
        require_with_context(v.area == ObjectHandle{} && valid_handle(v.module) && v.module.type == ObjectType::module, "Invalid module interest scope");
    } else {
        require_with_context(v.module == ObjectHandle{} && valid_handle(v.area) && v.area.type == ObjectType::area, "Invalid view interest area");
    }
    require_with_context(v.key.kind >= ViewKind::area && v.key.kind <= ViewKind::area_membership_delta && static_cast<uint8_t>(v.key.kind) != 2 && static_cast<uint8_t>(v.key.kind) != 7, "Invalid view interest kind");
    require_with_context((v.key.kind != ViewKind::area_spatial_delta && v.key.kind != ViewKind::area_tile_delta && v.key.kind != ViewKind::area_membership_delta) || (v.op != ViewInterestOp::open && v.key.context.subscription != 0), "Area updates cannot open subscriptions");
    require_with_context(!v.membership_updates || (v.tile_updates && v.spatial_updates && v.key.kind == ViewKind::area), "Membership update opt-in requires a fully updating Area interest");
    require_with_context(!v.tile_updates || (v.spatial_updates && v.key.kind == ViewKind::area), "Tile update opt-in requires an updating Area interest");
    require_with_context(!v.spatial_updates || v.key.kind == ViewKind::area, "Spatial update opt-in requires an Area interest");
    require_with_context(v.key.kind != ViewKind::object || v.object != ObjectHandle{}, "Object-root interest requires standalone scope");
    require_with_context(!v.toolset || v.key.kind == ViewKind::area || v.key.kind == ViewKind::area_spatial_delta || v.key.kind == ViewKind::area_tile_delta || v.key.kind == ViewKind::area_membership_delta, "Unexpected view interest extension");
    require_with_context(v.op >= ViewInterestOp::open && v.op <= ViewInterestOp::resync
            && v.status <= ViewInterestStatus::unavailable,
        "Invalid view interest tag");
    if (v.op == ViewInterestOp::open || (v.op == ViewInterestOp::rejected && !v.key.context.subscription)) {
        require_with_context(v.key.context.subscription == 0 && v.key.context.sequence == 0, "Client cannot assign a subscription");
    } else {
        context(v.key.context);
    }
    const bool failure = v.op == ViewInterestOp::rejected || v.op == ViewInterestOp::resync;
    require_with_context(failure ? v.status != ViewInterestStatus::ok : v.status == ViewInterestStatus::ok, "Invalid view interest status");
    if (v.op == ViewInterestOp::open && ((v.key.kind == ViewKind::inspections && !named) || v.key.kind == ViewKind::module)) {
        require_with_context(!v.inspections.empty() && v.inspections.size() <= object_inspection_batch_limit, "Invalid inspection selection count");
        if (v.key.kind == ViewKind::module) {
            require_with_context(v.inspections.size() == 1 && v.inspections[0].object == v.module
                    && v.inspections[0].surface == ObjectInspectionSurface::details,
                "Module interest requires its own Details selection");
        }
        for (size_t i = 0; i < v.inspections.size(); ++i) {
            require_with_context(valid_object_inspection_selection(v.inspections[i]), "Invalid inspection selection");
            require_with_context(std::find(v.inspections.begin(), v.inspections.begin() + i, v.inspections[i]) == v.inspections.begin() + i,
                "Repeated inspection selection");
        }
    } else {
        require_with_context(v.inspections.empty(), "Unexpected inspection selections");
    }
    if (v.op == ViewInterestOp::open && named) {
        require_with_context(!v.information.empty() && v.information.size() <= object_inspection_batch_limit, "Invalid named inspection count");
        for (size_t i = 0; i < v.information.size(); ++i) {
            const auto& selected = v.information[i];
            ERRARE("[server/view-interest] named index {} owner {} view '{}' client {}", i, selected.object.to_ull(), std::string_view{selected.view}, selected.client);
            require_with_context(valid_named_inspection_selection(selected), "Invalid named inspection selection");
            require_with_context(string::valid_utf8(selected.view), "Named inspection view is not valid UTF-8");
            require_with_context(v.module != ObjectHandle{} ? selected.object == v.module : selected.object.type != ObjectType::module, "Information owner does not match scope kind");
            require_with_context(std::find(v.information.begin(), v.information.begin() + i, selected) == v.information.begin() + i, "Repeated information selection");
        }
    } else {
        require_with_context(v.information.empty(), "Unexpected information selections");
    }
    if (v.op == ViewInterestOp::open && v.key.kind == ViewKind::lists) {
        require_with_context(!v.lists.empty() && v.lists.size() <= object_list_batch_limit, "Invalid list selection count");
        for (size_t i = 0; i < v.lists.size(); ++i) {
            require_with_context(valid_object_list_selection(v.lists[i]), "Invalid list selection");
            require_with_context(std::find(v.lists.begin(), v.lists.begin() + i, v.lists[i]) == v.lists.begin() + i,
                "Repeated list selection");
        }
    } else {
        require_with_context(v.lists.empty(), "Unexpected list selections");
    }
    if (v.op == ViewInterestOp::open && v.key.kind == ViewKind::variables) {
        require_with_context(!v.variables.empty() && v.variables.size() <= scalar_variable_batch_limit, "Invalid variable selection count");
        for (size_t i = 0; i < v.variables.size(); ++i) {
            const auto& value = v.variables[i];
            require_with_context(valid_scalar_variable_selection(value), "Invalid variable selection");
            require_with_context(v.module != ObjectHandle{} ? value.owner == v.module : value.owner.type != ObjectType::module,
                "Variable owner does not match scope kind");
            require_with_context(std::find(v.variables.begin(), v.variables.begin() + i, value) == v.variables.begin() + i,
                "Repeated variable selection");
        }
    } else {
        require_with_context(v.variables.empty(), "Unexpected variable selections");
    }
    if (v.op == ViewInterestOp::open && v.key.kind == ViewKind::inventory_pages) {
        require_with_context(!v.inventory_pages.empty() && v.inventory_pages.size() <= view_batch_limit,
            "Invalid inventory page selection count");
        for (size_t i = 0; i < v.inventory_pages.size(); ++i) {
            const auto& selected = v.inventory_pages[i];
            ERRARE("[server/view-interest] inventory index={} owner={} page={} scope={}",
                i, selected.owner.to_ull(), uint32_t(selected.page), view_scope(v).to_ull());
            require_with_context(valid_handle(selected.owner)
                    && (selected.owner.type == ObjectType::creature || selected.owner.type == ObjectType::item
                        || selected.owner.type == ObjectType::placeable),
                "Invalid inventory page owner");
            require_with_context(std::find(v.inventory_pages.begin(), v.inventory_pages.begin() + i, selected) == v.inventory_pages.begin() + i,
                "Repeated inventory page selection");
        }
    } else {
        require_with_context(v.inventory_pages.empty(), "Unexpected inventory page selections");
    }
    if (v.key.kind == ViewKind::item_icons) {
        require_with_context(v.icon_variant < ObjectItemIconState::variant_count, "Invalid icon variant");
        if (v.op == ViewInterestOp::open) {
            require_with_context(!v.icon_items.empty() && v.icon_items.size() <= object_list_page_limit,
                "Invalid selected icon Item count");
            for (size_t i = 0; i < v.icon_items.size(); ++i) {
                ERRARE("[server/view-interest] icon index={} item={} area={} variant={}",
                    i, v.icon_items[i].to_ull(), v.area.to_ull(), uint32_t(v.icon_variant));
                require_with_context(valid_handle(v.icon_items[i]) && v.icon_items[i].type == ObjectType::item,
                    "Invalid selected icon Item");
            }
        } else {
            require_with_context(v.icon_items.empty(), "Unexpected icon Item selections");
        }
    } else {
        require_with_context(v.icon_variant == 0 && v.icon_items.empty(), "Unexpected icon interest data");
    }
    if (v.key.kind == ViewKind::propset_manifest) {
        const bool opening = v.op == ViewInterestOp::open || (v.op == ViewInterestOp::rejected && !v.key.context.subscription);
        require_with_context(opening ? v.propset_generation == 0 : v.propset_generation != 0, "Invalid manifest generation");
        require_with_context(v.manifest_subscription == 0, "Manifest cannot name a parent");
    } else if (v.key.kind == ViewKind::propset_baseline || named || records) {
        require_with_context(v.propset_generation && v.manifest_subscription && v.manifest_subscription <= INT64_MAX,
            "Propset baseline requires schema generation and manifest subscription");
    } else if (catalogue) {
        require_with_context(v.propset_generation == 0, "Unexpected propset generation in catalogue request");
        if (v.key.kind == ViewKind::rule_catalogue_manifest) {
            const bool opening = v.op == ViewInterestOp::open || (v.op == ViewInterestOp::rejected && !v.key.context.subscription);
            require_with_context(opening ? v.catalogue_generation == 0 : v.catalogue_generation != 0, "Invalid catalogue manifest generation");
            require_with_context(v.manifest_subscription == 0, "Catalogue manifest cannot name a parent");
        } else {
            require_with_context(v.catalogue_generation && v.manifest_subscription && v.manifest_subscription <= INT64_MAX,
                "Catalogue pages require a generation and manifest subscription");
        }
    } else {
        require_with_context(v.propset_generation == 0 && v.manifest_subscription == 0, "Unexpected propset metadata");
    }
    if (!catalogue && v.key.kind != ViewKind::propset_baseline && !records) { require_with_context(v.catalogue_generation == 0, "Unexpected catalogue generation"); }
    if (records) { require_with_context(v.catalogue_generation != 0, "Record requests require an exact rules generation"); }
    if (records && v.op == ViewInterestOp::open) {
        require_with_context(!v.records.empty() && v.records.size() <= smalls::record_snapshot_batch_limit, "Record requests require 1..16 selections");
        for (size_t i = 0; i < v.records.size(); ++i) {
            const auto& selected = v.records[i];
            ERRARE("[server/view-interest] record {} owner {} view {} client {} arguments {}", i, selected.owner.to_ull(), selected.view, selected.client, selected.arguments.size());
            require_with_context(valid_record_selection(selected), "Invalid record selection syntax");
            require_with_context(v.module != ObjectHandle{} ? selected.owner == v.module : selected.owner.type != ObjectType::module,
                "Record owner does not match scope kind");
            require_with_context(std::find(v.records.begin(), v.records.begin() + i, selected) == v.records.begin() + i, "Repeated record selection");
        }
    } else {
        require_with_context(v.records.empty(), "Unexpected record selections");
    }
    if (v.op == ViewInterestOp::open && v.key.kind == ViewKind::rule_catalogue_pages) {
        ERRARE("[server/view-interest] catalogue pages {} limit {} generation {}", v.catalogue_pages.size(), rule_catalogues_limit, v.catalogue_generation);
        require_with_context(!v.catalogue_pages.empty() && v.catalogue_pages.size() <= rule_catalogues_limit, "Invalid catalogue page count");
        for (size_t i = 0; i < v.catalogue_pages.size(); ++i) {
            const auto& page = v.catalogue_pages[i];
            ERRARE("[server/view-interest] index {} catalogue {} page {}", i, page.catalogue, page.page);
            require_with_context(page.world == v.key.context.world && page.generation == v.catalogue_generation
                    && page.catalogue && page.catalogue <= rule_catalogues_limit
                    && page.page < (smalls::record_snapshot_rows_limit + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit,
                "Invalid catalogue page identity or range");
            require_with_context(std::find(v.catalogue_pages.begin(), v.catalogue_pages.begin() + i, page) == v.catalogue_pages.begin() + i,
                "Repeated catalogue page");
        }
    } else {
        require_with_context(v.catalogue_pages.empty(), "Unexpected catalogue pages");
    }
    if (v.op == ViewInterestOp::open && v.key.kind == ViewKind::propset_baseline) {
        require_with_context(!v.propset_fields.empty() && v.propset_fields.size() <= smalls::propset_snapshot_fields_limit, "Invalid propset selection count");
        std::vector<ObjectHandle> owners;
        for (size_t i = 0; i < v.propset_fields.size(); ++i) {
            const auto& field = v.propset_fields[i];
            ERRARE("[server/view-interest] propset index {} owner {} schema {} field {} first {} count {}",
                i, field.target.owner.to_ull(), field.target.schema, field.target.field, field.first, field.count);
            require_with_context(valid_handle(field.target.owner) && field.target.owner.type > ObjectType::invalid
                    && field.target.owner.type <= ObjectType::player,
                "Invalid propset owner");
            require_with_context(v.module != ObjectHandle{} ? field.target.owner == v.module : field.target.owner.type != ObjectType::module,
                "Propset owner does not match scope kind");
            require_with_context(field.target.schema && field.target.schema <= propset_schemas_limit
                    && field.target.field && field.target.field <= propset_fields_limit,
                "Invalid propset schema/field ID");
            require_with_context(field.first <= smalls::propset_snapshot_array_limit && field.count
                    && field.count <= smalls::propset_snapshot_page_limit,
                "Invalid propset page range");
            if (std::ranges::find(owners, field.target.owner) == owners.end()) {
                require_with_context(owners.size() < smalls::propset_snapshot_objects_limit, "Propset interest exceeds 16 owners");
                owners.push_back(field.target.owner);
            }
            for (size_t j = 0; j < i; ++j) {
                const auto& prior = v.propset_fields[j];
                if (prior.target != field.target) { continue; }
                require_with_context(field.first >= prior.first + prior.count || prior.first >= field.first + field.count,
                    "Overlapping propset interest selections");
            }
        }
    } else {
        require_with_context(v.propset_fields.empty(), "Unexpected propset selections");
    }
    require_with_context(v.op == ViewInterestOp::open && (v.key.kind == ViewKind::lists || v.key.kind == ViewKind::variables || v.key.kind == ViewKind::inventory_pages || v.key.kind == ViewKind::item_icons || v.key.kind == ViewKind::propset_baseline || named || records)
            ? v.source_sequence <= INT64_MAX
            : v.source_sequence == 0,
        "Invalid view source sequence");
}

constexpr uint8_t interest_flag_toolset = 1u << 0;
constexpr uint8_t interest_flag_spatial_updates = 1u << 1;
constexpr uint8_t interest_flag_tile_updates = 1u << 2;
constexpr uint8_t interest_flag_membership_updates = 1u << 3;
constexpr uint8_t interest_flag_named_information = 1u << 4;
constexpr uint8_t interest_flags_mask = 0x1fu;

void write(Writer& w, const ViewInterestMessage& v)
{
    validate(v);
    w.u32(0x49564e52); // RNVI
    w.integer(view_interest_version, 2);
    w.u8(static_cast<uint8_t>(v.op));
    w.u8(static_cast<uint8_t>(v.key.kind));
    w.u64(v.key.context.world);
    w.u64(v.key.context.subscription);
    w.u64(v.key.context.sequence);
    w.u64(v.request);
    w.u64(view_scope(v).to_ull());
    const uint8_t flags = (v.toolset ? interest_flag_toolset : 0)
        | (v.spatial_updates ? interest_flag_spatial_updates : 0)
        | (v.tile_updates ? interest_flag_tile_updates : 0)
        | (v.membership_updates ? interest_flag_membership_updates : 0)
        | (named_information(v) ? interest_flag_named_information : 0);
    w.u8(flags);
    w.u8(static_cast<uint8_t>(v.status));
    if (rule_catalogue_kind(v.key.kind)) {
        w.u64(v.catalogue_generation);
        w.u64(v.manifest_subscription);
        w.rows(v.catalogue_pages);
        for (const auto& page : v.catalogue_pages) {
            w.u32(page.catalogue);
            w.u32(page.page);
        }
    } else if (v.key.kind == ViewKind::information_records) {
        w.u64(v.source_sequence);
        w.u64(v.propset_generation);
        w.u64(v.manifest_subscription);
        w.u64(v.catalogue_generation);
        w.rows(v.records);
        for (const auto& row : v.records) {
            selection(w, row);
        }
    } else if (named_information(v)) {
        w.u64(v.source_sequence);
        w.u64(v.propset_generation);
        w.u64(v.manifest_subscription);
        w.rows(v.information);
        for (const auto& value : v.information) {
            selection(w, value);
        }
    } else if (v.key.kind == ViewKind::propset_manifest || v.key.kind == ViewKind::propset_baseline) {
        w.u64(v.source_sequence);
        w.u64(v.propset_generation);
        w.u64(v.manifest_subscription);
        if (v.key.kind == ViewKind::propset_baseline) { w.u64(v.catalogue_generation); }
        w.rows(v.propset_fields);
        for (const auto& value : v.propset_fields) {
            w.u64(value.target.owner.to_ull());
            w.u32(value.target.schema);
            w.u32(value.target.field);
            w.u32(value.first);
            w.u32(value.count);
        }
    } else if (v.key.kind == ViewKind::inventory_pages) {
        w.u64(v.source_sequence);
        w.rows(v.inventory_pages);
        for (const auto& selected : v.inventory_pages) {
            w.u64(selected.owner.to_ull());
            w.u8(selected.page);
        }
    } else if (v.key.kind == ViewKind::item_icons) {
        w.u64(v.source_sequence);
        w.u8(v.icon_variant);
        w.rows(v.icon_items);
        for (const auto item : v.icon_items) {
            w.u64(item.to_ull());
        }
    } else if (v.key.kind == ViewKind::variables) {
        w.u64(v.source_sequence);
        w.rows(v.variables);
        for (const auto& value : v.variables) {
            selection(w, value);
        }
    } else if (v.key.kind == ViewKind::lists) {
        w.u64(v.source_sequence);
        w.rows(v.lists);
        for (const auto& value : v.lists) {
            selection(w, value);
        }
    } else if (v.key.kind == ViewKind::inspections || v.key.kind == ViewKind::module) {
        w.rows(v.inspections);
        for (const auto& value : v.inspections) {
            selection(w, value);
        }
    } else {
        w.u32(0); // Area and object-root controls carry no selections.
    }
}

void read(Reader& r, ViewInterestMessage& v)
{
    require_with_context(r.u32() == 0x49564e52, "Unsupported view interest header");
    require_with_context(r.integer(2) == view_interest_version, "Unsupported view interest version");
    v.op = static_cast<ViewInterestOp>(r.u8());
    v.key.kind = static_cast<ViewKind>(r.u8());
    require_with_context(v.key.kind >= ViewKind::area && v.key.kind <= ViewKind::area_membership_delta
            && static_cast<uint8_t>(v.key.kind) != 2 && static_cast<uint8_t>(v.key.kind) != 7,
        "Invalid or retired view kind");
    v.key.context = {r.u64(), r.u64(), r.u64()};
    v.request = r.u64();
    const auto scope = ObjectHandle::from_ull(r.u64());
    const auto flags = r.u8();
    require_with_context((flags & ~interest_flags_mask) == 0, "Invalid view interest flags");
    v.toolset = (flags & interest_flag_toolset) != 0;
    v.spatial_updates = (flags & interest_flag_spatial_updates) != 0;
    v.tile_updates = (flags & interest_flag_tile_updates) != 0;
    v.membership_updates = (flags & interest_flag_membership_updates) != 0;
    const bool named = (flags & interest_flag_named_information) != 0;
    require_with_context(!named || v.key.kind == ViewKind::inspections, "Named information flag requires inspection kind");
    v.status = static_cast<ViewInterestStatus>(r.u8());
    if (standalone_view_scope(scope)) {
        v.object = scope;
    } else if (scope.type == ObjectType::module) {
        v.module = scope;
    } else {
        v.area = scope;
    }
    if (rule_catalogue_kind(v.key.kind)) {
        v.catalogue_generation = r.u64();
        v.manifest_subscription = r.u64();
        r.rows(v.catalogue_pages, rule_catalogues_limit, 8, [&](auto& page) {
            page = {v.key.context.world, v.catalogue_generation, r.u32(), r.u32()};
        });
    } else if (v.key.kind == ViewKind::information_records) {
        v.source_sequence = r.u64();
        v.propset_generation = r.u64();
        v.manifest_subscription = r.u64();
        v.catalogue_generation = r.u64();
        r.rows(v.records, smalls::record_snapshot_batch_limit, 17, [&](auto& row) { selection(r, row, smalls::profile_record_parameters_limit); });
    } else if (named) {
        v.source_sequence = r.u64();
        v.propset_generation = r.u64();
        v.manifest_subscription = r.u64();
        require_with_context(v.propset_generation != 0, "Named inspection requires a generation");
        r.rows(v.information, object_inspection_batch_limit, 17, [&](auto& value) { selection(r, value); });
    } else if (v.key.kind == ViewKind::propset_manifest || v.key.kind == ViewKind::propset_baseline) {
        v.source_sequence = r.u64();
        v.propset_generation = r.u64();
        v.manifest_subscription = r.u64();
        if (v.key.kind == ViewKind::propset_baseline) { v.catalogue_generation = r.u64(); }
        r.rows(v.propset_fields, smalls::propset_snapshot_fields_limit, 24, [&](auto& value) {
            value.target.owner = ObjectHandle::from_ull(r.u64());
            value.target.schema = r.u32();
            value.target.field = r.u32();
            value.first = r.u32();
            value.count = r.u32();
        });
    } else if (v.key.kind == ViewKind::inventory_pages) {
        v.source_sequence = r.u64();
        r.rows(v.inventory_pages, view_batch_limit, 9, [&](auto& selected) {
            selected.owner = ObjectHandle::from_ull(r.u64());
            selected.page = r.u8();
        });
    } else if (v.key.kind == ViewKind::item_icons) {
        v.source_sequence = r.u64();
        v.icon_variant = r.u8();
        r.rows(v.icon_items, object_list_page_limit, 8, [&](auto& item) { item = ObjectHandle::from_ull(r.u64()); });
    } else if (v.key.kind == ViewKind::variables) {
        v.source_sequence = r.u64();
        r.rows(v.variables, scalar_variable_batch_limit, 16, [&](auto& value) { selection(r, value); });
    } else if (v.key.kind == ViewKind::lists) {
        v.source_sequence = r.u64();
        r.rows(v.lists, object_list_batch_limit, 21, [&](auto& value) { selection(r, value); });
    } else if (v.key.kind == ViewKind::inspections || v.key.kind == ViewKind::module) {
        r.rows(v.inspections, object_inspection_batch_limit, 13, [&](auto& value) { selection(r, value); });
    } else {
        require_with_context(r.u32() == 0, "Unexpected view selections");
    }
    validate(v);
}
} // namespace view_wire

} // namespace nw::server
