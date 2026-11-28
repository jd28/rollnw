#include "view_protocol_internal.hpp"

namespace nw::server {
using namespace view_wire;

namespace view_wire {
void selection(Writer& w, const ObjectInspectionSelection& value)
{
    w.u64(value.object.to_ull());
    w.u8(static_cast<uint8_t>(value.surface));
    w.u32(static_cast<uint32_t>(value.language));
}

void selection(Reader& r, ObjectInspectionSelection& value)
{
    value.object = ObjectHandle::from_ull(r.u64());
    value.surface = static_cast<ObjectInspectionSurface>(r.u8());
    value.language = static_cast<LanguageID>(r.u32());
    require_with_context(valid_object_inspection_selection(value), "Invalid inspection selection");
}

void selection(Writer& w, const NamedInspectionSelection& value)
{
    w.u64(value.object.to_ull());
    w.string(value.view, 256);
    w.u8(value.client);
    w.u32(static_cast<uint32_t>(value.language));
}

void selection(Reader& r, NamedInspectionSelection& value)
{
    value.object = ObjectHandle::from_ull(r.u64());
    r.string(value.view, 256);
    value.client = r.u8();
    value.language = static_cast<LanguageID>(r.u32());
    require_with_context(valid_named_inspection_selection(value), "Invalid named inspection selection");
}

void validate(const InspectionViewSnapshot& value)
{
    std::string error;
    if (value.generation) {
        require_with_context(valid_handle(value.scope) && (value.scope.type == ObjectType::area || value.scope.type == ObjectType::module || standalone_view_scope(value.scope)), "Invalid information scope");
        require_with_context(value.views.empty() && !value.information.empty() && value.manifest_subscription && value.manifest_subscription <= INT64_MAX,
            "Invalid named inspection metadata or mixed variants");
        const bool valid = validate_named_inspections(value.information, error);
        require_with_context(valid, error);
        for (const auto& row : value.information) {
            require_with_context(value.scope.type == ObjectType::module ? row.selection.object == value.scope : row.selection.object.type != ObjectType::module,
                "Named inspection owner does not match scope kind");
        }
    } else {
        require_with_context(value.information.empty() && !value.manifest_subscription, "Unexpected named inspection metadata");
        require_with_context(valid_handle(value.scope) && value.scope.type == ObjectType::area, "Invalid inspection area");
        require_with_context(!value.views.empty(), "Empty inspection snapshot");
        const bool valid = validate_object_inspections(value.views, error);
        require_with_context(valid, error);
    }
}

void write(Writer& w, const InspectionViewSnapshot& value)
{
    ERRARE("[server/view-wire] InspectionViewSnapshot world={} subscription={} sequence={}", value.context.world, value.context.subscription, value.context.sequence);
    validate(value);
    header(w, 3, value.generation ? 1 : 0, value.context);
    w.u64(value.scope.to_ull());
    if (value.generation) {
        w.u64(value.generation);
        w.u64(value.manifest_subscription);
        w.rows(value.information);
        for (const auto& view : value.information) {
            inspection(w, view);
        }
    } else {
        w.rows(value.views);
        for (const auto& view : value.views) {
            inspection(w, view);
        }
    }
}

void read(Reader& r, InspectionViewSnapshot& value)
{
    const auto flags = header(r, 3, value.context);
    value.scope = ObjectHandle::from_ull(r.u64());
    if (flags & 1) {
        value.generation = r.u64();
        value.manifest_subscription = r.u64();
        require_with_context(value.generation != 0, "Named inspection requires a generation");
        r.rows(value.information, object_inspection_batch_limit, 21, [&](auto& view) { inspection(r, view); });
    } else {
        r.rows(value.views, object_inspection_batch_limit, 17, [&](auto& view) { inspection(r, view); });
    }
    validate(value);
}

void validate(const ModuleViewSnapshot& value)
{
    require_with_context(value.view.selection.object.type == ObjectType::module
            && value.view.selection.surface == ObjectInspectionSurface::details,
        "Invalid module inspection selection");
    std::string error;
    if (!validate_object_inspections(std::span{&value.view, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
}

void write(Writer& w, const ModuleViewSnapshot& value)
{
    ERRARE("[server/view-wire] ModuleViewSnapshot world={} subscription={} sequence={}", value.context.world, value.context.subscription, value.context.sequence);
    validate(value);
    header(w, 5, 0, value.context);
    w.string(value.name, object_inspection_text_limit);
    inspection(w, value.view);
}

void read(Reader& r, ModuleViewSnapshot& value)
{
    (void)header(r, 5, value.context);
    r.string(value.name, object_inspection_text_limit);
    inspection(r, value.view);
    validate(value);
}

void selection(Writer& w, const ObjectListSelection& value)
{
    w.u64(value.owner.to_ull());
    w.u8(static_cast<uint8_t>(value.surface));
    w.u32(static_cast<uint32_t>(value.language));
    w.u32(value.first);
    w.u32(value.count);
}

void selection(Reader& r, ObjectListSelection& value)
{
    value.owner = ObjectHandle::from_ull(r.u64());
    value.surface = static_cast<ObjectListSurface>(r.u8());
    value.language = static_cast<LanguageID>(r.u32());
    value.first = r.u32();
    value.count = r.u32();
    require_with_context(valid_object_list_selection(value), "Invalid list selection");
}

void validate(const ListViewSnapshot& value)
{
    require_with_context(valid_handle(value.scope) && (value.scope.type == ObjectType::area || standalone_view_scope(value.scope)), "Invalid list scope");
    require_with_context(!value.pages.empty(), "Empty list snapshot");
    std::string error;
    if (!validate_object_lists(value.pages, error)) { throw std::runtime_error(error_with_context(error)); }
}

void write(Writer& w, const ListViewSnapshot& value)
{
    ERRARE("[server/view-wire] ListViewSnapshot world={} subscription={} sequence={}", value.context.world, value.context.subscription, value.context.sequence);
    validate(value);
    header(w, 4, 0, value.context);
    w.u64(value.scope.to_ull());
    w.rows(value.pages);
    for (const auto& page : value.pages) {
        selection(w, page.selection);
        w.u32(page.total);
        w.rows(page.rows);
        for (const auto& row : page.rows) {
            w.u64(row.member.to_ull());
            if (page.selection.surface == ObjectListSurface::item_properties) { w.u8(row.enabled_mask); }
            for (const auto& cell : row.cells) {
                w.string(cell, object_list_text_limit);
            }
        }
    }
}

void read(Reader& r, ListViewSnapshot& value)
{
    (void)header(r, 4, value.context);
    value.scope = ObjectHandle::from_ull(r.u64());
    r.rows(value.pages, object_list_batch_limit, 29, [&](auto& page) {
        selection(r, page.selection);
        page.total = r.u32();
        const bool properties = page.selection.surface == ObjectListSurface::item_properties;
        r.rows(page.rows, object_list_page_limit, properties ? 25 : 24, [&](auto& row) {
            row.member = ObjectHandle::from_ull(r.u64());
            if (properties) { row.enabled_mask = r.u8(); }
            for (auto& cell : row.cells) {
                r.string(cell, object_list_text_limit);
            }
        });
    });
    validate(value);
}

void selection(Writer& w, const ScalarVariableSelection& value)
{
    w.u64(value.owner.to_ull());
    w.u32(value.first);
    w.u32(value.count);
}

void selection(Reader& r, ScalarVariableSelection& value)
{
    value.owner = ObjectHandle::from_ull(r.u64());
    value.first = r.u32();
    value.count = r.u32();
    require_with_context(valid_scalar_variable_selection(value), "Invalid variable selection");
}

void validate(const VariableViewSnapshot& value)
{
    require_with_context(valid_handle(value.scope) && (value.scope.type == ObjectType::module || value.scope.type == ObjectType::area || standalone_view_scope(value.scope)), "Invalid variable scope");
    require_with_context(!value.pages.empty(), "Empty variable snapshot");
    std::string error;
    if (!validate_scalar_variable_pages(value.pages, error)) { throw std::runtime_error(error_with_context(error)); }
    for (const auto& page : value.pages) {
        require_with_context(value.scope.type == ObjectType::module ? page.selection.owner == value.scope
                                                                    : page.selection.owner.type != ObjectType::module,
            "Variable owner does not match scope kind");
    }
}

void write(Writer& w, const VariableViewSnapshot& value)
{
    ERRARE("[server/view-wire] VariableViewSnapshot world={} subscription={} sequence={}", value.context.world, value.context.subscription, value.context.sequence);
    validate(value);
    header(w, 6, 0, value.context);
    w.u64(value.scope.to_ull());
    w.rows(value.pages);
    for (const auto& page : value.pages) {
        selection(w, page.selection);
        w.u32(page.total);
        w.rows(page.rows);
        for (const auto& row : page.rows) {
            w.string(row.value.name, scalar_variable_text_limit);
            w.u8(static_cast<uint8_t>(row.value.type));
            w.u8(row.present_types);
            switch (row.value.type) {
            case ScalarVariableType::integer:
                w.i32(row.value.integer);
                break;
            case ScalarVariableType::floating:
                w.f32(row.value.floating);
                break;
            case ScalarVariableType::string:
                w.string(row.value.string, scalar_variable_text_limit);
                break;
            }
        }
    }
}

void read(Reader& r, VariableViewSnapshot& value)
{
    (void)header(r, 6, value.context);
    value.scope = ObjectHandle::from_ull(r.u64());
    r.rows(value.pages, scalar_variable_batch_limit, 24, [&](auto& page) {
        selection(r, page.selection);
        page.total = r.u32();
        r.rows(page.rows, scalar_variable_page_limit, 10, [&](auto& row) {
            r.string(row.value.name, scalar_variable_text_limit);
            row.value.type = static_cast<ScalarVariableType>(r.u8());
            row.present_types = r.u8();
            switch (row.value.type) {
            case ScalarVariableType::integer:
                row.value.integer = r.i32();
                break;
            case ScalarVariableType::floating:
                row.value.floating = r.f32();
                break;
            case ScalarVariableType::string:
                r.string(row.value.string, scalar_variable_text_limit);
                break;
            default:
                throw std::runtime_error(error_with_context("Invalid variable value type"));
            }
        });
    });
    validate(value);
}

void validate(const InventoryPageSnapshot& value)
{
    ERRARE("[server/view-wire] inventory scope={} pages={}", value.scope.to_ull(), value.pages.size());
    require_with_context(valid_handle(value.scope) && (value.scope.type == ObjectType::area || standalone_view_scope(value.scope)),
        "Invalid inventory scope");
    require_with_context(!value.pages.empty() && value.pages.size() <= view_batch_limit,
        "Invalid inventory page count");
    for (size_t i = 0; i < value.pages.size(); ++i) {
        const auto& page = value.pages[i];
        ERRARE("[server/view-wire] inventory selection={} owner={} page={} pages={} rows={} columns={} cells={}",
            i, page.selection.owner.to_ull(), uint32_t(page.selection.page), uint32_t(page.page_count),
            uint32_t(page.row_count), uint32_t(page.column_count), page.items.size());
        const auto owner = page.selection.owner;
        require_with_context(page.world == value.context.world && valid_handle(owner)
                && (owner.type == ObjectType::creature || owner.type == ObjectType::item || owner.type == ObjectType::placeable),
            "Invalid inventory page world or owner");
        const bool absent = page.page_count == 0 && page.row_count == 0 && page.column_count == 0
            && page.selection.page == 0 && page.items.empty();
        const bool grid = page.page_count > 0 && page.selection.page < page.page_count
            && page.row_count > 0 && page.row_count <= Inventory::max_rows
            && page.column_count > 0 && page.column_count <= Inventory::max_columns
            && page.items.size() <= size_t(page.row_count) * page.column_count;
        require_with_context(absent || grid,
            "Invalid inventory page dimensions or cell count");
        for (size_t previous = 0; previous < i; ++previous) {
            require_with_context(page.selection != value.pages[previous].selection,
                "Duplicate inventory page selection");
        }
        for (size_t slot = 0; slot < page.equipment.size(); ++slot) {
            const auto handle = page.equipment[slot];
            ERRARE("[server/view-wire] inventory equipment slot={} item={}", slot, handle.to_ull());
            require_with_context(handle == ObjectHandle{}
                    || (owner.type == ObjectType::creature && valid_handle(handle) && handle.type == ObjectType::item),
                "Invalid inventory equipment handle");
        }
        for (size_t j = 0; j < page.items.size(); ++j) {
            const auto& cell = page.items[j];
            ERRARE("[server/view-wire] inventory cell={} source={} item={} row={} column={} width={} height={}",
                j, cell.source_index, cell.item.to_ull(), uint32_t(cell.row), uint32_t(cell.column),
                uint32_t(cell.width), uint32_t(cell.height));
            require_with_context(valid_handle(cell.item) && cell.item.type == ObjectType::item
                    && (j == 0 || page.items[j - 1].source_index < cell.source_index)
                    && cell.row < page.row_count && cell.column < page.column_count
                    && cell.width > 0 && cell.width <= page.column_count
                    && cell.height > 0 && cell.height <= page.row_count
                    && cell.row >= cell.height - 1
                    && uint32_t(cell.column) + cell.width <= page.column_count,
                "Invalid inventory cell handle, order or footprint");
        }
    }
}

void write(Writer& w, const InventoryPageSnapshot& value)
{
    validate(value);
    header(w, 10, 0, value.context);
    w.u64(value.scope.to_ull());
    w.rows(value.pages);
    for (const auto& page : value.pages) {
        w.u64(page.selection.owner.to_ull());
        w.u8(page.selection.page);
        w.u8(page.page_count);
        w.u8(page.row_count);
        w.u8(page.column_count);
        for (auto equipped : page.equipment) {
            w.u64(equipped.to_ull());
        }
        w.rows(page.items);
        for (const auto& cell : page.items) {
            w.u64(cell.item.to_ull());
            w.u32(cell.source_index);
            w.u8(cell.row);
            w.u8(cell.column);
            w.u8(cell.width);
            w.u8(cell.height);
            w.boolean(cell.infinite);
        }
    }
}

void read(Reader& r, InventoryPageSnapshot& value)
{
    (void)header(r, 10, value.context);
    value.scope = ObjectHandle::from_ull(r.u64());
    r.rows(value.pages, view_batch_limit, 160, [&](auto& page) {
        page.world = value.context.world;
        page.selection.owner = ObjectHandle::from_ull(r.u64());
        page.selection.page = r.u8();
        page.page_count = r.u8();
        page.row_count = r.u8();
        page.column_count = r.u8();
        for (auto& equipped : page.equipment) {
            equipped = ObjectHandle::from_ull(r.u64());
        }
        const size_t cells = size_t(page.row_count) * page.column_count;
        r.rows(page.items, std::min(cells, size_t(Inventory::total_slots_per_page)), 17, [&](auto& cell) {
            cell.item = ObjectHandle::from_ull(r.u64());
            cell.source_index = r.u32();
            cell.row = r.u8();
            cell.column = r.u8();
            cell.width = r.u8();
            cell.height = r.u8();
            cell.infinite = r.boolean();
        });
    });
    validate(value);
}

void validate(const ItemIconViewSnapshot& value)
{
    ERRARE("[server/view-wire] icons scope={} items={} layers={} variant={}",
        value.scope.to_ull(), value.icons.items.size(), value.icons.layers.size(), uint32_t(value.icons.variant));
    require_with_context(valid_handle(value.scope) && (value.scope.type == ObjectType::area || standalone_view_scope(value.scope))
            && value.icons.world == value.context.world
            && value.icons.variant < ObjectItemIconState::variant_count,
        "Invalid icon scope, world or variant");
    require_with_context(!value.icons.items.empty() && value.icons.items.size() <= object_list_page_limit
            && value.icons.layers.size() <= value.icons.items.size() * ObjectItemIconState::max_layers_per_variant,
        "Invalid selected icon item/layer count");
    size_t cursor = 0;
    for (size_t i = 0; i < value.icons.items.size(); ++i) {
        const auto& item = value.icons.items[i];
        ERRARE("[server/view-wire] icon item={} handle={} first={} count={}",
            i, item.item.to_ull(), item.layers.first, item.layers.count);
        require_with_context(valid_handle(item.item) && item.item.type == ObjectType::item
                && item.layers.count <= ObjectItemIconState::max_layers_per_variant,
            "Invalid selected icon handle or layer count");
        range(item.layers, value.icons.layers.size(), cursor);
    }
    require_with_context(cursor == value.icons.layers.size(), "Unreferenced icon layers");
    for (size_t i = 0; i < value.icons.layers.size(); ++i) {
        const auto& layer = value.icons.layers[i];
        ERRARE("[server/view-wire] icon layer={} resource='{}' fallback='{}' part={} flags={}",
            i, std::string_view{layer.resource}, std::string_view{layer.fallback}, layer.part, uint32_t(layer.flags));
        require_with_context(layer.part >= 0 && layer.part < static_cast<int32_t>(ObjectItemVisualState::model_part_count)
                && (layer.flags & ~(ObjectItemIconFlags::plt | ObjectItemIconFlags::allow_default)) == 0
                && (!layer.resource.empty()
                    || ((layer.flags & ObjectItemIconFlags::allow_default) != 0 && !layer.fallback.empty())),
            "Invalid selected icon layer");
    }
}

void write(Writer& w, const ItemIconViewSnapshot& value)
{
    validate(value);
    header(w, 11, 0, value.context);
    w.u64(value.scope.to_ull());
    w.u8(value.icons.variant);
    w.rows(value.icons.items);
    for (const auto& item : value.icons.items) {
        w.u64(item.item.to_ull());
        w.range(item.layers);
    }
    w.rows(value.icons.layers);
    for (const auto& layer : value.icons.layers) {
        w.string(layer.resource);
        w.string(layer.fallback);
        w.colors(layer.plt_colors);
        w.i32(layer.part);
        w.u8(layer.flags);
    }
}

void read(Reader& r, ItemIconViewSnapshot& value)
{
    (void)header(r, 11, value.context);
    value.scope = ObjectHandle::from_ull(r.u64());
    value.icons.world = value.context.world;
    value.icons.variant = r.u8();
    r.rows(value.icons.items, object_list_page_limit, 16, [&](auto& item) {
        item.item = ObjectHandle::from_ull(r.u64());
        item.layers = r.range();
    });
    r.rows(value.icons.layers, object_list_page_limit * ObjectItemIconState::max_layers_per_variant, 23, [&](auto& layer) {
        r.string(layer.resource);
        r.string(layer.fallback);
        layer.plt_colors = r.colors();
        layer.part = r.i32();
        layer.flags = r.u8();
    });
    validate(value);
}
} // namespace view_wire

} // namespace nw::server
