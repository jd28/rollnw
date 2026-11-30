#include "browser_view.hpp"
#include "client_input.hpp"
#include "shell_controller.hpp"
#include "workspace_view.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <nw/kernel/Kernel.hpp>
#include <nw/resources/ResourceManager.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace nw::toolset {
namespace {

constexpr float kVirtualTreeRowHeightDp = 26.0f;
constexpr float kVirtualAreaRowHeightDp = 56.0f;
constexpr size_t kVirtualTreeOverscanRows = 8;
constexpr size_t kInvalidVirtualIndex = std::numeric_limits<size_t>::max();
constexpr int kHomeAreaRowHeightDp = 190;
constexpr int kHomeAreaOverscanRows = 2;
constexpr int kHomeAreaMinimumCardWidthDp = 240;
constexpr int kHomeAreaCardGapDp = 8;
constexpr int kHomeAreaMaximumColumns = 4;

struct VirtualRowWindow {
    size_t start = 0;
    size_t end = 0;
};

Rml::Element* find_el(Rml::ElementDocument* doc, const char* id)
{
    return doc ? doc->GetElementById(id) : nullptr;
}

std::string escape_html(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 16);
    for (const char ch : text) {
        switch (ch) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    return out;
}

std::string get_input_value(Rml::ElementDocument* doc, const char* id)
{
    if (!doc) {
        return {};
    }
    if (auto* input = doc->GetElementById(id)) {
        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(input)) {
            return control->GetValue();
        }
        return input->GetAttribute<Rml::String>("value", "");
    }
    return {};
}

Rml::Element* home_control_ancestor(Rml::Element* hit, const Rml::String& class_name)
{
    for (; hit; hit = hit->GetParentNode()) {
        if (hit->IsClassSet(class_name)) { return hit; }
    }
    return nullptr;
}

} // namespace

Rml::Element* recent_item_at_point(Rml::ElementDocument* doc, Rml::Vector2f point)
{
    if (!doc) {
        return nullptr;
    }

    auto* list = doc->GetElementById("recent_list");
    if (!list) {
        return nullptr;
    }

    if (auto* search = doc->GetElementById("recent_search");
        search && search->IsVisible(true)
        && search->IsPointWithinElement(point)) {
        return nullptr;
    }

    if (!list->IsVisible(true) || !list->IsPointWithinElement(point)) {
        return nullptr;
    }

    return find_recent_item_at(list, point);
}

Rml::Element* find_recent_item_at(Rml::Element* list, Rml::Vector2f point)
{
    if (!list) {
        return nullptr;
    }

    const auto visit = [&](auto&& self, Rml::Element* element) -> Rml::Element* {
        if (!element || !element->IsVisible(true)) {
            return nullptr;
        }
        if (element->IsClassSet("recent_item")) {
            return element->IsPointWithinElement(point) ? element : nullptr;
        }
        const int child_count = element->GetNumChildren();
        for (int i = 0; i < child_count; ++i) {
            if (auto* found = self(self, element->GetChild(i))) {
                return found;
            }
        }
        return nullptr;
    };

    return visit(visit, list);
}

void set_recent_hover(Rml::ElementDocument* doc, BrowserViewState& state, int hovered_index)
{
    if (!doc) {
        return;
    }
    if (state.hovered_recent_index == hovered_index) {
        return;
    }

    auto* list = doc->GetElementById("recent_list");
    if (!list) {
        state.hovered_recent_index = hovered_index;
        return;
    }

    list->SetProperty("cursor", hovered_index >= 0 ? "pointer" : "auto");

    const std::string target_key = hovered_index >= 0 ? std::to_string(hovered_index) : std::string();

    const auto visit = [&](auto&& self, Rml::Element* element) -> void {
        if (!element) {
            return;
        }
        if (element->IsClassSet("recent_item")) {
            const bool active = (hovered_index >= 0 && element->GetAttribute<Rml::String>("data-key", "") == target_key);
            element->SetClass("hovered", active);
            return;
        }
        const int child_count = element->GetNumChildren();
        for (int i = 0; i < child_count; ++i) {
            self(self, element->GetChild(i));
        }
    };

    visit(visit, list);
    state.hovered_recent_index = hovered_index;
}

void set_recent_selected(Rml::ElementDocument* doc, BrowserViewState& state, int selected_index)
{
    if (!doc) {
        return;
    }

    auto* list = doc->GetElementById("recent_list");
    if (!list) {
        state.selected_recent_index = selected_index;
        return;
    }

    const std::string target_key = selected_index >= 0 ? std::to_string(selected_index) : std::string();

    const auto visit = [&](auto&& self, Rml::Element* element) -> void {
        if (!element) {
            return;
        }
        if (element->IsClassSet("recent_item")) {
            const bool active = (selected_index >= 0 && element->GetAttribute<Rml::String>("data-key", "") == target_key);
            element->SetClass("selected", active);
            return;
        }
        const int child_count = element->GetNumChildren();
        for (int i = 0; i < child_count; ++i) {
            self(self, element->GetChild(i));
        }
    };

    visit(visit, list);
    state.selected_recent_index = selected_index;
}

void reset_project_tree_render_state(BrowserViewState& state)
{
    state.rendered_project_row_start = kInvalidVirtualIndex;
    state.rendered_project_row_end = kInvalidVirtualIndex;
    state.rendered_project_row_count = 0;
}

void reset_sidebar_area_render_state(BrowserViewState& state)
{
    state.rendered_sidebar_area_start = kInvalidVirtualIndex;
    state.rendered_sidebar_area_end = kInvalidVirtualIndex;
    state.rendered_sidebar_area_count = 0;
}

BrowserRowClick prepare_browser_row_click(Rml::ElementDocument* doc, Rml::Element* row,
    BrowserViewState& state, const ToolsetBackend& backend, ShellController& shell,
    bool selecting_preview_actor)
{
    BrowserRowClick click;
    const auto index = client_row_key(row);
    if (!index || *index < 0 || *index != state.pressed_recent_index) { return click; }
    set_recent_selected(doc, state, *index);
    click.index = *index;
    click.module_generation = backend.module_generation();
    click.resource_generation = nw::kernel::resman().generation();
    click.project_dir = backend.current_project_dir();
    click.query = state.last_recent_query;
    click.selecting_preview_actor = selecting_preview_actor;
    if (shell.showing_project_tree) {
        if (static_cast<size_t>(*index) >= state.project_rows.size()) { return click; }
        const auto& source = state.project_rows[static_cast<size_t>(*index)].node;
        if (source.is_container()) {
            if (state.collapsed_project_nodes.erase(source.id) == 0) {
                state.collapsed_project_nodes.insert(source.id);
            }
            state.selected_recent_index = -1;
            refresh_browser_view(doc, state, backend, shell, true, selecting_preview_actor);
            return click;
        }
        click.row_id = source.id;
        click.resource_path = source.relative_path;
        if (!selecting_preview_actor) {
            click.kind = BrowserRowClickKind::open_resource;
        } else if (nw::Resource::from_path(click.resource_path, false).type != nw::ResourceType::utc) {
            shell.append_output("warn", "Choose a Creature blueprint for play preview");
        } else if (backend.server_workspace()) {
            click.kind = BrowserRowClickKind::preview_actor;
        } else if (backend.read_only()) {
            shell.append_output("warn", "Read only — preview settings cannot be changed");
        } else {
            const auto saved = save_project_preview_test_actor(click.project_dir, click.resource_path);
            shell.append_output(saved.ok ? "info" : "error", saved.message);
            if (saved.ok) {
                click.kind = BrowserRowClickKind::preview_actor;
            } else {
                shell.set_output_panel_visible(true);
                click.output_changed = true;
            }
        }
    } else if (shell.showing_areas) {
        click.area_resref = row->GetAttribute<Rml::String>("data-resref", "");
        if (!click.area_resref.empty()) { click.kind = BrowserRowClickKind::select_area; }
    }
    return click;
}

BrowserRowClickKind consume_browser_row_click(BrowserRowClick& click,
    const BrowserViewState& state, const ToolsetBackend& backend,
    const ShellController& shell, bool selecting_preview_actor)
{
    const auto kind = std::exchange(click.kind, BrowserRowClickKind::none);
    if (kind == BrowserRowClickKind::none || click.index < 0
        || click.index != state.pressed_recent_index
        || click.module_generation != backend.module_generation()
        || click.resource_generation != nw::kernel::resman().generation()
        || click.project_dir != backend.current_project_dir() || click.query != state.last_recent_query
        || click.selecting_preview_actor != selecting_preview_actor) { return BrowserRowClickKind::none; }
    if (kind == BrowserRowClickKind::open_resource || kind == BrowserRowClickKind::preview_actor) {
        if (!shell.showing_project_tree || static_cast<size_t>(click.index) >= state.project_rows.size()) { return BrowserRowClickKind::none; }
        const auto& source = state.project_rows[static_cast<size_t>(click.index)].node;
        if (source.is_container() || source.id != click.row_id || source.relative_path != click.resource_path) { return BrowserRowClickKind::none; }
        return kind;
    }
    if (kind == BrowserRowClickKind::select_area && !shell.showing_project_tree && shell.showing_areas) {
        if (!state.sidebar_areas.empty()) {
            if (static_cast<size_t>(click.index) < state.sidebar_areas.size()
                && state.sidebar_areas[static_cast<size_t>(click.index)].resref == click.area_resref) {
                return kind;
            }
            return BrowserRowClickKind::none;
        }
        const auto areas = backend.list_areas(click.query);
        if (std::ranges::any_of(areas, [&](const LoadedAreaEntry& area) { return area.resref == click.area_resref; })) { return kind; }
    }
    return BrowserRowClickKind::none;
}

std::optional<HomeWorkspaceClick> capture_home_workspace_click(Rml::Element* hit,
    BrowserViewState& state, const ToolsetBackend& backend)
{
    auto kind = HomeWorkspaceClickKind::select_area;
    auto* row = home_control_ancestor(hit, "home_area_card");
    if (!row) {
        kind = HomeWorkspaceClickKind::remove_project;
        row = home_control_ancestor(hit, "home_project_remove");
    }
    if (!row) {
        kind = HomeWorkspaceClickKind::open_project;
        row = home_control_ancestor(hit, "home_project_item");
    }
    if (!row) { return std::nullopt; }
    HomeWorkspaceClick click;
    // RmlUi keeps the pressed ancestry active until its mouse-up is forwarded.
    // A scrollbar drag ending over this card must not become a Home action.
    if (!row->IsPseudoClassSet("active")) { return click; }
    const auto index = client_row_key(row);
    if (!index || *index < 0) { return click; }
    click.index = *index;
    click.module_generation = backend.module_generation();
    click.resource_generation = nw::kernel::resman().generation();
    if (kind == HomeWorkspaceClickKind::select_area) {
        if (static_cast<size_t>(*index) >= state.home_areas.size()) { return click; }
        click.area_generation = state.home_area_generation;
        click.area_resref = state.home_areas[static_cast<size_t>(*index)].resref;
    } else {
        if (static_cast<size_t>(*index) >= state.recent_projects.size()) { return click; }
        if (kind == HomeWorkspaceClickKind::open_project) { refresh_recent_projects(state.recent_projects); }
        click.project = state.recent_projects[static_cast<size_t>(*index)];
    }
    click.kind = kind;
    return click;
}

HomeWorkspaceClickKind consume_home_workspace_click(HomeWorkspaceClick& click,
    const BrowserViewState& state, const ToolsetBackend& backend)
{
    const auto kind = std::exchange(click.kind, HomeWorkspaceClickKind::none);
    if (kind < HomeWorkspaceClickKind::select_area || kind > HomeWorkspaceClickKind::open_project
        || click.index < 0 || click.module_generation != backend.module_generation()
        || click.resource_generation != nw::kernel::resman().generation()) { return HomeWorkspaceClickKind::none; }
    const auto index = static_cast<size_t>(click.index);
    if (kind == HomeWorkspaceClickKind::select_area) {
        if (index >= state.home_areas.size() || click.area_generation != state.home_area_generation
            || click.area_generation != backend.module_generation() || click.area_resref.empty()
            || state.home_areas[index].resref != click.area_resref) { return HomeWorkspaceClickKind::none; }
    } else if (index >= state.recent_projects.size() || click.project.path.empty()
        || state.recent_projects[index].path != click.project.path
        || state.recent_projects[index].kind != click.project.kind) {
        return HomeWorkspaceClickKind::none;
    }
    return kind;
}

void append_project_tree_rows(BrowserViewState& state,
    const nw::toolset::ProjectTreeNode& node,
    int depth,
    bool force_expanded)
{
    const bool is_container = node.is_container();
    const bool collapsed = is_container
        && !force_expanded
        && state.collapsed_project_nodes.find(node.id) != state.collapsed_project_nodes.end();

    auto row = node;
    row.children.clear();
    state.project_rows.push_back(ProjectTreeRow{std::move(row), depth, collapsed});

    if (is_container && !collapsed) {
        for (const auto& child : node.children) {
            append_project_tree_rows(state, child, depth + 1, force_expanded);
        }
    }
}

VirtualRowWindow virtual_row_window_for(Rml::Element* list, size_t row_count, float row_height_dp = kVirtualTreeRowHeightDp)
{
    VirtualRowWindow window;
    if (!list || row_count == 0) {
        return window;
    }

    const float client_height = std::max(list->GetClientHeight(), list->GetOffsetHeight());
    const float scroll_top = std::max(0.0f, list->GetScrollTop());
    const float row_height_px = row_height_dp * Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const size_t first_visible = std::min(row_count, static_cast<size_t>(scroll_top / row_height_px));
    const size_t visible_count = static_cast<size_t>(std::ceil(client_height / row_height_px)) + 1;
    window.start = first_visible > kVirtualTreeOverscanRows ? first_visible - kVirtualTreeOverscanRows : 0;
    window.end = std::min(row_count, first_visible + visible_count + kVirtualTreeOverscanRows);
    return window;
}

void append_project_tree_row_markup(const ProjectTreeRow& row,
    size_t row_index,
    std::string& markup)
{
    const auto& node = row.node;
    const bool is_container = node.is_container();
    const bool collapsed = is_container && row.collapsed;
    markup += "<div class=\"recent_row tree_row\"><div class=\"recent_item tree_item";
    switch (node.kind) {
    case nw::toolset::ProjectTreeNodeKind::directory:
        markup += " tree_directory";
        break;
    case nw::toolset::ProjectTreeNodeKind::area:
        markup += " tree_area";
        break;
    case nw::toolset::ProjectTreeNodeKind::resource:
        markup += " tree_resource";
        break;
    case nw::toolset::ProjectTreeNodeKind::file:
        markup += " tree_file";
        break;
    }
    if (!is_container) {
        markup += " tree_leaf";
    }
    if (collapsed) {
        markup += " collapsed";
    }
    markup += "\" data-key=\"";
    markup += std::to_string(row_index);
    markup += "\" style=\"padding-left: ";
    markup += std::to_string(6 + std::max(0, row.depth) * 12);
    markup += "dp;\">";
    markup += "<span class=\"tree_twisty";
    markup += is_container ? (collapsed ? " collapsed" : " expanded") : " leaf";
    markup += "\"></span>";
    markup += "<span class=\"tree_label\">";
    markup += escape_html(node.label);
    markup += "</span>";
    if (!node.resource_type.empty() && node.kind != nw::toolset::ProjectTreeNodeKind::directory) {
        markup += "<span class=\"tree_meta\">";
        markup += escape_html(node.resource_type);
        markup += "</span>";
    }
    markup += "</div></div>";
}

bool render_project_tree_window(Rml::ElementDocument* doc, BrowserViewState& state, bool force)
{
    auto* list = find_el(doc, "recent_list");
    if (!list) {
        return false;
    }

    const size_t row_count = state.project_rows.size();
    const VirtualRowWindow window = virtual_row_window_for(list, row_count);
    if (!force
        && row_count == state.rendered_project_row_count
        && window.start == state.rendered_project_row_start
        && window.end == state.rendered_project_row_end) {
        return false;
    }

    const float scroll_top = list->GetScrollTop();
    std::string markup;
    if (row_count == 0) {
        markup = "<div class=\"nw_list_empty\">No results.</div>";
    } else {
        if (window.start > 0) {
            markup += "<div class=\"tree_spacer\" style=\"height: ";
            markup += std::to_string(static_cast<int>(std::lround(static_cast<float>(window.start) * kVirtualTreeRowHeightDp)));
            markup += "dp;\"></div>";
        }

        for (size_t i = window.start; i < window.end; ++i) {
            append_project_tree_row_markup(state.project_rows[i], i, markup);
        }

        if (window.end < row_count) {
            markup += "<div class=\"tree_spacer\" style=\"height: ";
            markup += std::to_string(static_cast<int>(std::lround(static_cast<float>(row_count - window.end) * kVirtualTreeRowHeightDp)));
            markup += "dp;\"></div>";
        }
    }

    list->SetInnerRML(markup);
    list->SetScrollTop(scroll_top);
    state.rendered_project_row_start = window.start;
    state.rendered_project_row_end = window.end;
    state.rendered_project_row_count = row_count;
    state.hovered_recent_index = -1;
    state.pressed_recent_index = -1;
    set_recent_selected(doc, state, state.selected_recent_index);
    return true;
}

bool render_sidebar_area_window(Rml::ElementDocument* doc, BrowserViewState& state, bool force)
{
    auto* list = find_el(doc, "recent_list");
    if (!list) {
        return false;
    }

    const size_t row_count = state.sidebar_areas.size();
    const VirtualRowWindow window = virtual_row_window_for(list, row_count, kVirtualAreaRowHeightDp);
    if (!force
        && row_count == state.rendered_sidebar_area_count
        && window.start == state.rendered_sidebar_area_start
        && window.end == state.rendered_sidebar_area_end) {
        return false;
    }

    const float scroll_top = list->GetScrollTop();
    std::string markup;
    if (row_count == 0) {
        markup = "<div class=\"nw_list_empty\">No areas.</div>";
    } else {
        if (window.start > 0) {
            markup += "<div class=\"tree_spacer\" style=\"height: ";
            markup += std::to_string(static_cast<int>(std::lround(static_cast<float>(window.start) * kVirtualAreaRowHeightDp)));
            markup += "dp;\"></div>";
        }

        for (size_t i = window.start; i < window.end; ++i) {
            const auto& area = state.sidebar_areas[i];
            const auto& title = area.name.empty() ? area.resref : area.name;
            markup += "<div class=\"recent_row area_sidebar_row\"><div class=\"recent_item\" data-key=\"";
            markup += std::to_string(i);
            markup += "\" data-resref=\"";
            markup += escape_html(area.resref);
            markup += "\"><div class=\"recent_title_plain\">";
            markup += escape_html(title);
            markup += "</div><div class=\"recent_path\">";
            markup += area.resref.empty() ? "(no resref)" : escape_html(area.resref);
            markup += "</div></div></div>";
        }

        if (window.end < row_count) {
            markup += "<div class=\"tree_spacer\" style=\"height: ";
            markup += std::to_string(static_cast<int>(std::lround(static_cast<float>(row_count - window.end) * kVirtualAreaRowHeightDp)));
            markup += "dp;\"></div>";
        }
    }

    list->SetInnerRML(markup);
    list->SetScrollTop(scroll_top);
    state.rendered_sidebar_area_start = window.start;
    state.rendered_sidebar_area_end = window.end;
    state.rendered_sidebar_area_count = row_count;
    state.hovered_recent_index = -1;
    state.pressed_recent_index = -1;
    set_recent_selected(doc, state, state.selected_recent_index);
    return true;
}

bool update_visible_project_tree_label(BrowserViewState& state,
    std::string_view relative_path, std::string_view label)
{
    const std::filesystem::path path{relative_path};
    for (auto& row : state.project_rows) {
        const bool relabelable = row.node.kind == ProjectTreeNodeKind::resource
            || row.node.kind == ProjectTreeNodeKind::area;
        if (!relabelable
            || row.node.relative_path != path) { continue; }
        if (row.node.label == label) { return false; }
        row.node.label = label;
        return true;
    }
    return false;
}

void refresh_browser_view(Rml::ElementDocument* doc, BrowserViewState& state,
    const ToolsetBackend& backend, const ShellController& shell, bool backend_ready, bool selecting_preview_actor)
{
    if (!doc) {
        return;
    }

    const std::string query = get_input_value(doc, "recent_search");
    state.last_recent_query = query;
    state.project_resource_generation = backend_ready ? nw::kernel::resman().generation() : 0;
    std::string markup;

    state.project_rows.clear();
    state.sidebar_areas.clear();
    bool virtual_list_rendered = false;

    if (shell.showing_project_tree) {
        reset_project_tree_render_state(state);
        reset_sidebar_area_render_state(state);
        const auto tree = backend.list_project_tree(query);
        if (tree.ok) {
            const bool force_expanded = !query.empty();
            for (const auto& child : tree.root.children) {
                append_project_tree_rows(state, child, 0, force_expanded);
            }
            if (state.selected_recent_index >= static_cast<int>(state.project_rows.size())) {
                state.selected_recent_index = -1;
            }
            (void)render_project_tree_window(doc, state, true);
            virtual_list_rendered = true;
        } else {
            markup = "<div class=\"nw_list_empty\">" + escape_html(tree.message) + "</div>";
        }
    } else if (shell.showing_areas) {
        reset_project_tree_render_state(state);
        reset_sidebar_area_render_state(state);
        state.sidebar_areas = backend.list_areas(query);
        if (state.selected_recent_index >= static_cast<int>(state.sidebar_areas.size())) {
            state.selected_recent_index = -1;
        }
        (void)render_sidebar_area_window(doc, state, true);
        virtual_list_rendered = true;
    } else {
        reset_project_tree_render_state(state);
        reset_sidebar_area_render_state(state);
    }

    if (!virtual_list_rendered && markup.empty()) {
        markup = shell.showing_areas
            ? "<div class=\"nw_list_empty\">No areas.</div>"
            : "";
    }

    if (!virtual_list_rendered) {
        if (auto* list = doc->GetElementById("recent_list")) {
            list->SetInnerRML(markup);
            state.hovered_recent_index = -1;
            state.pressed_recent_index = -1;
            set_recent_selected(doc, state, state.selected_recent_index);
        }
    }

    if (auto* panel = doc->GetElementById("panel")) {
        panel->SetClass("area_mode", shell.showing_areas);
        panel->SetClass("project_mode", shell.showing_project_tree);
    }
    if (auto* areas_title = doc->GetElementById("title_areas")) {
        areas_title->SetClass("visible", shell.showing_areas);
    }
    if (auto* project_title = doc->GetElementById("title_project")) {
        project_title->SetClass("visible", shell.showing_project_tree);
        if (shell.showing_project_tree) {
            const auto project_dir = backend.current_project_dir();
            const std::string title = selecting_preview_actor
                ? std::string{"Choose Preview Creature"}
                : project_dir.empty()
                ? std::string{"Project"}
                : backend.server_workspace() ? backend.workspace_target().name
                                             : nw::toolset::project_display_name(project_dir);
            project_title->SetInnerRML(escape_html(title));
        }
    }
    if (auto* new_resource = doc->GetElementById("project_new_resource")) {
        new_resource->SetClass("hidden", selecting_preview_actor);
    }
}

void refresh_home_area_query(Rml::ElementDocument* doc, BrowserViewState& state, const ToolsetBackend& backend, bool home_active)
{
    if (!home_active || (backend.server_workspace() ? backend.server_session().phase != BrowserPhase::ready : backend.module_object().type != ObjectType::module)) { return; }
    const auto query = get_input_value(doc, "home_area_search");
    const bool changed = query != state.home_area_query;
    if (changed) {
        state.home_area_query = query;
        refresh_home_area_catalog(state, backend, true);
    }
    (void)sync_home_area_window(doc, state, home_active, changed);
}

void refresh_home_area_catalog(BrowserViewState& state, const ToolsetBackend& backend, bool force)
{
    const uint64_t generation = backend.module_generation();
    if (!force && generation == state.home_area_generation) {
        return;
    }

    const bool changed_generation = generation != state.home_area_generation;
    if (changed_generation) { state.home_area_query.clear(); }

    state.home_areas = backend.list_areas(state.home_area_query);
    state.home_area_generation = generation;
    state.home_area_list.set_row_height(kHomeAreaRowHeightDp);
    state.home_area_list.set_overscan(kHomeAreaOverscanRows);
    if (changed_generation) { state.home_area_list.set_scroll_top(0); }
    state.rendered_home_area_count = kInvalidVirtualIndex;
    state.rendered_home_area_columns = 0;
}

std::string rml_file_source(const std::filesystem::path& path)
{
    std::string result = path.generic_string();
    std::replace(result.begin(), result.end(), ':', '|');
    if (path.is_absolute()) {
        result.insert(0, result.starts_with('/') ? "file://" : "file:///");
    }
    return result;
}

void release_area_map_textures(
    std::span<const std::filesystem::path> paths)
{
    for (const auto& path : paths) {
        if (!path.empty()) {
            (void)Rml::ReleaseTexture(rml_file_source(path));
        }
    }
}

namespace {
void append_home_area_map_markup(const LoadedAreaEntry& area, bool visible, std::string& markup)
{
    if (visible && !area.map_path.empty()) {
        markup += "<img src=\"";
        markup += escape_html(rml_file_source(area.map_path));
        markup += "\"/>";
    } else if (area.map_pending || !area.map_path.empty()) {
        markup += "<div class=\"home_area_map_loading\">Loading map…</div>";
    } else {
        markup += "<div class=\"home_area_map_missing\">Map unavailable</div>";
    }
}

bool home_area_row_visible(size_t row, float scroll_top, float viewport_height)
{
    const float top = static_cast<float>(row) * kHomeAreaRowHeightDp;
    const float bottom = top + kHomeAreaRowHeightDp - kHomeAreaCardGapDp;
    return viewport_height > 0 && top < scroll_top + viewport_height && bottom > scroll_top;
}

bool sync_visible_home_area_maps(Rml::Element* list, const BrowserViewState& state)
{
    if (!list || state.rendered_home_area_columns <= 0) { return false; }
    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const float top = list->GetScrollTop() / scale;
    const float height = list->GetClientHeight() / scale;
    Rml::ElementList cards;
    list->GetElementsByClassName(cards, "home_area_card");
    bool changed = false;
    for (auto* card : cards) {
        if (card->IsPseudoClassSet("active")) { continue; }
        const auto key = client_row_key(card);
        if (!key || *key < 0 || static_cast<size_t>(*key) >= state.home_areas.size()) { continue; }
        const auto index = static_cast<size_t>(*key);
        if (!home_area_row_visible(index / static_cast<size_t>(state.rendered_home_area_columns), top, height)) { continue; }
        auto* map = card->QuerySelector(".home_area_map");
        if (!map) { continue; }
        const auto& area = state.home_areas[index];
        if (!area.map_path.empty()) {
            const auto* image = map->QuerySelector("img");
            if (image && image->GetAttribute<Rml::String>("src", "") == rml_file_source(area.map_path)) { continue; }
        } else if (map->QuerySelector(area.map_pending ? ".home_area_map_loading" : ".home_area_map_missing")) {
            continue;
        }
        std::string markup;
        append_home_area_map_markup(area, true, markup);
        map->SetInnerRML(markup);
        changed = true;
    }
    return changed;
}
} // namespace

std::span<const LoadedAreaEntry> visible_home_areas(Rml::ElementDocument* doc, const BrowserViewState& state)
{
    auto* list = find_el(doc, "home_area_list");
    if (!list || state.rendered_home_area_columns <= 0) { return {}; }
    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const float top = list->GetScrollTop() / scale;
    const float height = list->GetClientHeight() / scale;
    const auto columns = static_cast<size_t>(state.rendered_home_area_columns);
    auto first = std::min(state.home_areas.size(), static_cast<size_t>(std::max(0, state.rendered_home_area_range.start)) * columns);
    auto last = std::min(state.home_areas.size(), static_cast<size_t>(std::max(0, state.rendered_home_area_range.end)) * columns);
    if (first >= last) { return {}; }
    while (first < last && !home_area_row_visible(first / columns, top, height)) {
        ++first;
    }
    while (first < last && !home_area_row_visible((last - 1) / columns, top, height)) {
        --last;
    }
    return std::span{state.home_areas}.subspan(first, last - first);
}

void update_home_area_maps(Rml::ElementDocument* doc, BrowserViewState& state,
    std::span<const AreaMapUpdate> maps)
{
    bool changed = false;
    for (const auto& map : maps) {
        if (map.resref.empty()) { continue; }
        const auto area = std::ranges::find(state.home_areas, map.resref, &LoadedAreaEntry::resref);
        if (area == state.home_areas.end() || (!area->map_pending && area->map_path == map.map_path)) { continue; }
        area->map_path = map.map_path;
        area->map_pending = false;
        changed = true;
    }
    if (changed) { (void)sync_visible_home_area_maps(find_el(doc, "home_area_list"), state); }
}

void append_home_area_card_markup(const nw::toolset::LoadedAreaEntry& area,
    size_t index, bool visible,
    std::string& markup)
{
    markup += "<div class=\"home_area_card\" data-key=\"";
    markup += std::to_string(index);
    markup += "\"><div class=\"home_area_map\">";
    append_home_area_map_markup(area, visible, markup);
    markup += "</div><div class=\"home_area_name\">";
    markup += escape_html(area.name.empty() ? area.resref : area.name);
    markup += "</div><div class=\"home_area_resref\">";
    markup += escape_html(area.resref);
    markup += "</div></div>";
}

void append_home_area_row_cards_markup(const BrowserViewState& state,
    int row, int columns, bool visible, std::string& markup)
{
    for (int column = 0; column < columns; ++column) {
        const size_t index = static_cast<size_t>(row * columns + column);
        if (index < state.home_areas.size()) {
            append_home_area_card_markup(state.home_areas[index], index, visible, markup);
        } else {
            markup += "<div class=\"home_area_card home_area_card_filler\"></div>";
        }
    }
}

bool sync_home_area_window(Rml::ElementDocument* doc, BrowserViewState& state, bool home_active, bool force)
{
    if (!doc || !home_active) {
        return false;
    }
    auto* list = find_el(doc, "home_area_list");
    if (!list) {
        return false;
    }

    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const int list_width = std::max(1, static_cast<int>(std::lround(std::max(list->GetClientWidth(), list->GetOffsetWidth()) / scale)));
    const int columns = std::clamp(
        (list_width + kHomeAreaCardGapDp)
            / (kHomeAreaMinimumCardWidthDp + kHomeAreaCardGapDp),
        1,
        kHomeAreaMaximumColumns);
    const int logical_rows = static_cast<int>((state.home_areas.size()
                                                  + static_cast<size_t>(columns) - 1)
        / static_cast<size_t>(columns));
    const auto previous_scroll = state.home_area_list.scroll_top();
    const auto previous_height = state.home_area_list.viewport_height();
    state.home_area_list.set_total_rows(logical_rows);
    state.home_area_list.set_viewport_height(std::max(0,
        static_cast<int>(std::lround(std::max(list->GetClientHeight(), list->GetOffsetHeight()) / scale))));
    state.home_area_list.set_scroll_top(std::max(0,
        static_cast<int>(std::lround(list->GetScrollTop() / scale))));
    const auto range = state.home_area_list.compute_range();
    if (!force
        && state.rendered_home_area_count == state.home_areas.size()
        && state.rendered_home_area_columns == columns
        && state.rendered_home_area_range.start == range.start
        && state.rendered_home_area_range.end == range.end) {
        return (previous_scroll != state.home_area_list.scroll_top()
                   || previous_height != state.home_area_list.viewport_height())
            && sync_visible_home_area_maps(list, state);
    }

    const float scroll_top = list->GetScrollTop();
    const float scroll_top_dp = scroll_top / scale;
    const float viewport_height_dp = static_cast<float>(state.home_area_list.viewport_height());

    // Incremental scroll path: keep surviving row elements (and their GPU map textures) intact.
    if (!force && !state.home_areas.empty()
        && state.rendered_home_area_count == state.home_areas.size()
        && state.rendered_home_area_columns == columns
        && list->GetNumChildren() >= 2) {
        auto* top_spacer = list->GetChild(0);
        auto* bottom_spacer = list->GetChild(list->GetNumChildren() - 1);
        int old_start = state.rendered_home_area_range.start;
        int old_end = state.rendered_home_area_range.end;
        const int expected_children = (old_end - old_start) + 2;
        if (top_spacer && bottom_spacer
            && top_spacer->GetAttribute<Rml::String>("data-home-spacer", "") == "top"
            && bottom_spacer->GetAttribute<Rml::String>("data-home-spacer", "") == "bottom"
            && list->GetNumChildren() == expected_children
            && std::max(old_start, range.start) < std::min(old_end, range.end)) {
            top_spacer->SetProperty("height", std::to_string(range.top_spacer_px) + "dp");
            bottom_spacer->SetProperty("height", std::to_string(range.bottom_spacer_px) + "dp");
            while (old_start < range.start && list->GetNumChildren() > 2) {
                list->RemoveChild(list->GetChild(1));
                ++old_start;
            }
            while (old_end > range.end && list->GetNumChildren() > 2) {
                list->RemoveChild(list->GetChild(list->GetNumChildren() - 2));
                --old_end;
            }
            auto make_row = [&](int row) {
                auto element = doc->CreateElement("div");
                element->SetClass("home_area_grid_row", true);
                std::string row_markup;
                const bool visible = home_area_row_visible(static_cast<size_t>(row), scroll_top_dp, viewport_height_dp);
                append_home_area_row_cards_markup(state, row, columns, visible, row_markup);
                element->SetInnerRML(row_markup);
                return element;
            };
            if (range.start < old_start) {
                auto* anchor = list->GetChild(1);
                for (int row = range.start; row < old_start; ++row) {
                    list->InsertBefore(make_row(row), anchor);
                }
            }
            for (int row = old_end; row < range.end; ++row) {
                list->InsertBefore(make_row(row), bottom_spacer);
            }
            state.rendered_home_area_range = range;
            (void)sync_visible_home_area_maps(list, state);
            return true;
        }
    }

    std::string markup;
    if (state.home_areas.empty()) {
        markup = "<div class=\"home_empty\">No matching areas.</div>";
    } else {
        markup += "<div class=\"home_area_spacer\" data-home-spacer=\"top\" style=\"height:";
        markup += std::to_string(range.top_spacer_px);
        markup += "dp;\"></div>";
        for (int row = range.start; row < range.end; ++row) {
            const bool visible = home_area_row_visible(static_cast<size_t>(row), scroll_top_dp, viewport_height_dp);
            markup += "<div class=\"home_area_grid_row\">";
            append_home_area_row_cards_markup(state, row, columns, visible, markup);
            markup += "</div>";
        }
        markup += "<div class=\"home_area_spacer\" data-home-spacer=\"bottom\" style=\"height:";
        markup += std::to_string(range.bottom_spacer_px);
        markup += "dp;\"></div>";
    }

    list->SetInnerRML(markup);
    list->SetScrollTop(scroll_top);
    if (auto* count = find_el(doc, "home_area_count")) {
        count->SetInnerRML(std::to_string(state.home_areas.size()));
    }
    state.rendered_home_area_range = range;
    state.rendered_home_area_count = state.home_areas.size();
    state.rendered_home_area_columns = columns;
    return true;
}

} // namespace nw::toolset
