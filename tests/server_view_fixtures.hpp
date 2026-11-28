#pragma once

#include <nw/server/view_transfer.hpp>

namespace view_test {
inline nw::server::AreaViewSnapshot area(bool large = false)
{
    using namespace nw;
    using namespace nw::server;
    AreaViewSnapshot result{{456, 1, 12}, {}};
    auto& v = result.view;
    v.area = ObjectHandle::from_ull((static_cast<uint64_t>(ObjectType::area) << 56) | (uint64_t{1} << 32) | 1);
    v.width = v.height = large ? 256 : 1;
    v.tileset = "t";
    v.tiles.resize(static_cast<size_t>(v.width * v.height));
    if (large) {
        ViewObject row;
        row.object = ObjectHandle::from_ull((static_cast<uint64_t>(ObjectType::placeable) << 56) | (uint64_t{1} << 32) | 2);
        row.models.count = 4096;
        v.objects.push_back(row);
        v.models.resize(row.models.count);
        uint32_t random = 7;
        for (auto& model : v.models) {
            model.model.resize(1024);
            for (auto& c : model.model) {
                random ^= random << 13;
                random ^= random >> 17;
                random ^= random << 5;
                c = static_cast<char>('!' + random % 90);
            }
        }
    }
    return result;
}
inline nw::server::ObjectVisualSnapshot object_visuals(bool large = false)
{
    using namespace nw;
    using namespace nw::server;
    ObjectVisualSnapshot result{{456, 19, 12}, ObjectHandle{ObjectID{1}, ObjectType::area, 1}, {}};
    ViewObject object;
    object.object = ObjectHandle{ObjectID{2}, ObjectType::placeable, 1};
    object.models.count = large ? 4096 : 1;
    result.view.objects.push_back(object);
    result.view.models.resize(object.models.count);
    uint32_t random = 7;
    for (auto& model : result.view.models) {
        model.model.resize(large ? 1024 : 8);
        for (auto& c : model.model) {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            c = static_cast<char>('a' + random % 26);
        }
    }
    object = {};
    object.object = ObjectHandle{ObjectID{3}, ObjectType::sound, 1};
    object.models.first = static_cast<uint32_t>(result.view.models.size());
    result.view.objects.push_back(object);
    ViewToolsetObject overlay;
    overlay.object = 1;
    overlay.sound = 0;
    result.view.toolset.objects.push_back(overlay);
    result.view.toolset.sounds.push_back({1.0f, 5.0f, 2.0f, true, false});
    return result;
}
inline nw::server::ObjectViewSnapshot object_root()
{
    using namespace nw;
    return {{456, 2, 12}, ObjectHandle{ObjectID{2}, ObjectType::creature, 1}, 1, 1};
}
inline nw::server::InspectionViewSnapshot inspections(bool large = false)
{
    using namespace nw;
    using namespace nw::server;
    InspectionViewSnapshot result{{456, 3, 12}, area().view.area, {}};
    ObjectInspection creature;
    creature.selection = {ObjectHandle::from_ull((static_cast<uint64_t>(ObjectType::creature) << 56) | (uint64_t{1} << 32) | 2),
        ObjectInspectionSurface::creature_sheet, LanguageID::french};
    creature.rows = {{"Summary", "Name", "José"}, {"Summary", "Hit Points", "11 / 20"}};
    if (large) {
        for (int i = 0; i < 8; ++i) {
            creature.rows.push_back({"Text", "Entry " + std::to_string(i), std::string(8192, 'x')});
        }
    }
    result.views.push_back(std::move(creature));
    result.views.push_back({{result.scope}, {{"Identity", "Name", "Test area"}}});
    return result;
}
inline nw::server::ListViewSnapshot lists(bool large = false)
{
    using namespace nw;
    using namespace nw::server;
    ListViewSnapshot result{{456, 4, 12}, area().view.area, {}};
    ObjectListPage page;
    page.selection.owner = ObjectHandle::from_ull((static_cast<uint64_t>(ObjectType::store) << 56) | (uint64_t{1} << 32) | 2);
    page.selection.language = LanguageID::french;
    page.selection.first = 3;
    page.selection.count = large ? 128 : 2;
    page.total = page.selection.first + page.selection.count;
    for (uint32_t i = 0; i < page.selection.count; ++i) {
        const auto member = ObjectHandle::from_ull((static_cast<uint64_t>(ObjectType::item) << 56) | (uint64_t{1} << 32) | (i + 3));
        page.rows.push_back({member, {"Stock", large ? std::string(600, 'a') : "Épée", "sword", "1"}});
    }
    result.pages.push_back(std::move(page));
    return result;
}
inline nw::server::ListViewSnapshot value_lists()
{
    using namespace nw;
    nw::server::ListViewSnapshot result{{456, 4, 12}, area().view.area, {}};
    const ObjectHandle encounter{ObjectID{20}, ObjectType::encounter, 1};
    const ObjectHandle sound{ObjectID{21}, ObjectType::sound, 1};
    result.pages = {
        {{encounter, ObjectListSurface::encounter_spawns, LanguageID::english, 130, 2}, 132,
            {{ObjectHandle{}, {"duplicate", "1.5", "0", ""}}, {ObjectHandle{}, {"duplicate", "1.5", "0", ""}}}},
        {{sound, ObjectListSurface::sound_resources, LanguageID::english, 128, 2}, 129,
            {{ObjectHandle{}, {"sound", "", "", ""}}}}};
    return result;
}
inline nw::server::ListViewSnapshot property_lists(bool large = false)
{
    using namespace nw;
    nw::server::ListViewSnapshot result{{456, 4, 12}, area().view.area, {}};
    ObjectListPage page;
    page.selection = {ObjectHandle{ObjectID{22}, ObjectType::item, 1}, ObjectListSurface::item_properties,
        LanguageID::english, 128, large ? 128u : 2u};
    page.total = page.selection.first + page.selection.count;
    page.rows.resize(page.selection.count, {ObjectHandle{}, {large ? std::string(600, 'a') : "Property", "-", "-", "-"}, 1});
    // Same text can have different cell availability: the profile owns the mask.
    page.rows.back().enabled_mask = 15;
    result.pages.push_back(std::move(page));
    return result;
}
inline nw::server::InventoryPageSnapshot inventory_pages(bool maximal = false)
{
    using namespace nw;
    using namespace nw::server;
    const auto owner = ObjectHandle{ObjectID{30}, ObjectType::creature, 1};
    InventoryPageSnapshot result{{456, 10, 12}, area().view.area, {}};
    const size_t pages = maximal ? 16 : 2;
    for (size_t p = 0; p < pages; ++p) {
        WorkspaceInventoryPage page;
        page.world = result.context.world;
        page.selection = {owner, static_cast<uint8_t>(p)};
        page.page_count = 16;
        page.row_count = page.column_count = 10;
        page.equipment[0] = ObjectHandle{ObjectID{31}, ObjectType::item, 1};
        const size_t cells = maximal ? 100 : (p == 0 ? 2 : 0);
        for (size_t i = 0; i < cells; ++i) {
            page.items.push_back({ObjectHandle{ObjectID{static_cast<uint32_t>(100 + p * 100 + i)}, ObjectType::item, 1},
                static_cast<uint32_t>(p * 100 + i), static_cast<uint8_t>(i / 10), static_cast<uint8_t>(i % 10), 1, 1, i == 1});
        }
        result.pages.push_back(std::move(page));
    }
    return result;
}
inline nw::server::ItemIconViewSnapshot item_icons(bool maximal = false)
{
    using namespace nw;
    using namespace nw::server;
    ItemIconViewSnapshot result{{456, 11, 12}, area().view.area, {456, 0, {}, {}}};
    const size_t count = maximal ? object_list_page_limit : 2;
    for (size_t i = 0; i < count; ++i) {
        const auto layers = maximal ? uint32_t{6} : (i == 0 ? uint32_t{1} : uint32_t{0});
        result.icons.items.push_back({ObjectHandle{ObjectID{static_cast<uint32_t>(100 + i)}, ObjectType::item, 1},
            {static_cast<uint32_t>(result.icons.layers.size()), layers}});
        for (uint32_t j = 0; j < layers; ++j) {
            WorkspaceItemIconLayer layer;
            layer.resource = maximal ? std::string(Resref::maximum_size, 'r') : "biorgba";
            layer.fallback = maximal ? std::string(Resref::maximum_size, 'f') : "fallback_icon";
            layer.plt_colors.data[plt_layer_cloth1] = 17;
            layer.part = 3;
            layer.flags = ObjectItemIconFlags::allow_default;
            result.icons.layers.push_back(std::move(layer));
        }
    }
    return result;
}
inline nw::server::ModuleViewSnapshot module(bool large = false)
{
    using namespace nw;
    using namespace nw::server;
    const auto object = ObjectHandle::from_ull((static_cast<uint64_t>(ObjectType::module) << 56) | (uint64_t{1} << 32) | 7);
    ModuleViewSnapshot result{{456, 5, 12}, "Module", {{object, ObjectInspectionSurface::details, LanguageID::french}, {{"Identity", "Name", "Module français"}}}};
    if (large) {
        for (int i = 0; i < 8; ++i) {
            result.view.rows.push_back({"Text", "Entry " + std::to_string(i), std::string(8192, 'x')});
        }
    }
    return result;
}
inline nw::server::VariableViewSnapshot variables(bool large = false, bool module_scope = false)
{
    using namespace nw;
    using namespace nw::server;
    const auto scope = module_scope ? module().view.selection.object : area().view.area;
    VariableViewSnapshot result{{456, 6, 12}, scope, {}};
    ScalarVariablePage page;
    page.selection.owner = scope;
    page.rows = {{{"", ScalarVariableType::integer, INT32_MIN}, 1},
        {{"dup", ScalarVariableType::integer, INT32_MAX}, 7},
        {{"dup", ScalarVariableType::floating, 0, -0.0f}, 7},
        {{"dup", ScalarVariableType::string, 0, 0, "1.5"}, 7},
        {{"label", ScalarVariableType::string, 0, 0, "café <&>"}, 4}};
    if (large) {
        for (int i = 0; i < 16; ++i) {
            page.rows.push_back({{"payload" + std::to_string(100 + i), ScalarVariableType::string, 0, 0, std::string(8192, 'x')}, 4});
        }
    }
    page.total = static_cast<uint32_t>(page.rows.size());
    result.pages.push_back(std::move(page));
    return result;
}
} // namespace view_test
