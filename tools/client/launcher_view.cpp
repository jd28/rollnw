#include "launcher_view.hpp"

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include <charconv>

namespace nw::toolset {
namespace {

[[nodiscard]] size_t hash_recents(std::span<const RecentProjectEntry> recents) noexcept
{
    size_t h = 1469598103934665603ULL ^ recents.size();
    auto mix = [&](std::string_view sv) {
        for (const unsigned char c : sv) {
            h ^= static_cast<size_t>(c);
            h *= 1099511628211ULL;
        }
        h ^= 0xffu;
        h *= 1099511628211ULL;
    };
    for (const auto& r : recents) {
        mix(r.name);
        mix(r.path);
        mix(r.error);
        h ^= static_cast<size_t>(r.kind);
        h *= 1099511628211ULL;
    }
    return h;
}

[[nodiscard]] Rml::Element* ancestor_with_id(Rml::Element* el, std::string_view id)
{
    for (auto* cursor = el; cursor; cursor = cursor->GetParentNode()) {
        if (cursor->GetId() == id) {
            return cursor;
        }
    }
    return nullptr;
}

[[nodiscard]] Rml::Element* ancestor_with_class(Rml::Element* el, const char* cls)
{
    for (auto* cursor = el; cursor; cursor = cursor->GetParentNode()) {
        if (cursor->IsClassSet(cls)) {
            return cursor;
        }
    }
    return nullptr;
}

[[nodiscard]] bool parse_size_t(std::string_view text, size_t& out) noexcept
{
    if (text.empty()) {
        return false;
    }
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && ptr == text.data() + text.size();
}

} // namespace

void sync_launcher_document(LauncherView& view, const LauncherState& state,
    std::span<const RecentProjectEntry> recents, std::string_view version, bool active)
{
    auto* doc = view.document;
    if (!doc) {
        view.visible = false;
        return;
    }

    if (!active) {
        if (view.visible || doc->IsVisible()) {
            doc->Hide();
        }
        view.visible = false;
        return;
    }

    const size_t recent_hash = hash_recents(recents);
    const bool needs_sync = !view.visible
        || !doc->IsVisible()
        || view.synced_revision != state.revision
        || view.synced_recent_hash != recent_hash;

    if (!view.visible || !doc->IsVisible()) {
        doc->Show();
        view.visible = true;
    }
    if (!needs_sync) {
        return;
    }

    if (auto* ver_el = doc->GetElementById("launcher_version")) {
        ver_el->SetInnerRML(Rml::StringUtilities::EncodeRml(Rml::String{version}));
    }

    if (auto* card_play = doc->GetElementById("launcher_card_play")) {
        card_play->SetClass("active", state.active_pane == LauncherPane::play);
    }
    if (auto* card_build = doc->GetElementById("launcher_card_build")) {
        card_build->SetClass("active", state.active_pane == LauncherPane::build);
    }
    if (auto* card_direct = doc->GetElementById("launcher_card_direct")) {
        card_direct->SetClass("active", state.active_pane == LauncherPane::direct);
    }

    if (auto* title = doc->GetElementById("launcher_panel_title")) {
        title->SetInnerRML(Rml::String{launcher_pane_title(state.active_pane, state.session_source)});
    }

    const bool is_live_pane = (state.active_pane == LauncherPane::play
        || state.active_pane == LauncherPane::direct);
    const bool is_build_pane = (state.active_pane == LauncherPane::build);
    const bool show_local = is_build_pane || (is_live_pane && state.session_source == LauncherSessionSource::local);
    const bool show_server = is_live_pane && state.session_source == LauncherSessionSource::server;

    if (auto* source_tabs = doc->GetElementById("launcher_source_tabs")) {
        source_tabs->SetClass("visible", is_live_pane);
    }
    if (auto* tab_local = doc->GetElementById("launcher_tab_local")) {
        tab_local->SetClass("active", state.session_source == LauncherSessionSource::local);
    }
    if (auto* tab_server = doc->GetElementById("launcher_tab_server")) {
        tab_server->SetClass("active", state.session_source == LauncherSessionSource::server);
    }

    if (auto* local_controls = doc->GetElementById("launcher_local_controls")) {
        local_controls->SetClass("visible", show_local);
    }
    if (auto* server_controls = doc->GetElementById("launcher_server_controls")) {
        server_controls->SetClass("visible", show_server);
    }
    if (auto* live_secondary = doc->GetElementById("launcher_live_secondary")) {
        live_secondary->SetClass("visible", is_live_pane && show_local);
    }
    if (auto* build_secondary = doc->GetElementById("launcher_build_secondary")) {
        build_secondary->SetClass("visible", is_build_pane);
    }

    if (show_local) {
        if (auto* cta = doc->GetElementById("launcher_launch_button")) {
            cta->SetInnerRML(Rml::String{launcher_pane_cta(state.active_pane, LauncherSessionSource::local)});
        }
        if (auto* dropdown = doc->GetElementById("launcher_module_dropdown")) {
            dropdown->SetClass("open", state.module_dropdown_open);
        }
        if (auto* label = doc->GetElementById("launcher_module_label")) {
            const std::string display = launcher_selected_module_label(state);
            label->SetInnerRML(Rml::StringUtilities::EncodeRml(display));
            label->SetClass("placeholder", active_launcher_target(state).empty());
        }
        if (auto* menu = doc->GetElementById("launcher_module_menu")) {
            menu->SetClass("visible", state.module_dropdown_open);
            if (state.module_dropdown_open) {
                menu->SetInnerRML(build_launcher_module_menu_markup(state));
            }
        }
    } else {
        if (auto* dropdown = doc->GetElementById("launcher_module_dropdown")) {
            dropdown->SetClass("open", false);
        }
        if (auto* menu = doc->GetElementById("launcher_module_menu")) {
            menu->SetClass("visible", false);
        }
    }

    if (show_server) {
        if (auto* connect_btn = doc->GetElementById("launcher_connect_button")) {
            connect_btn->SetInnerRML(Rml::String{launcher_pane_cta(state.active_pane, LauncherSessionSource::server)});
        }
        if (auto* server_input = dynamic_cast<Rml::ElementFormControlInput*>(
                doc->GetElementById("launcher_server_input"))) {
            if (server_input->GetValue() != state.server_target) {
                server_input->SetValue(state.server_target);
            }
        }
    }

    if (auto* status_el = doc->GetElementById("launcher_status")) {
        status_el->SetClass("visible", !state.status_message.empty());
        status_el->SetClass("error", state.status_is_error);
        status_el->SetInnerRML(Rml::StringUtilities::EncodeRml(state.status_message));
    }

    if (auto* recent_title = doc->GetElementById("launcher_recent_title")) {
        recent_title->SetInnerRML(Rml::String{launcher_recent_heading(state.active_pane, state.session_source)});
    }
    if (auto* recent_list = doc->GetElementById("launcher_recent_list")) {
        recent_list->SetInnerRML(build_launcher_recent_markup(recents, state.active_pane, state.session_source));
    }

    if (auto* overlay = doc->GetElementById("launcher_import_overlay")) {
        overlay->SetClass("visible", state.import_modal.open);
    }
    if (state.import_modal.open) {
        const auto& modal = state.import_modal;
        const std::string dest_preview = launcher_import_destination_preview(modal);
        const bool can_start = !modal.importing && !modal.source_path.empty() && !modal.destination_parent.empty();

        if (auto* source_el = doc->GetElementById("launcher_import_source_value")) {
            source_el->SetClass("placeholder", modal.source_path.empty());
            source_el->SetInnerRML(modal.source_path.empty()
                    ? "Select a .mod file..."
                    : Rml::StringUtilities::EncodeRml(modal.source_path));
        }
        if (auto* dest_el = doc->GetElementById("launcher_import_dest_value")) {
            dest_el->SetClass("placeholder", dest_preview.empty());
            dest_el->SetInnerRML(dest_preview.empty()
                    ? "Select a destination folder..."
                    : Rml::StringUtilities::EncodeRml(dest_preview));
        }
        if (auto* progress_el = doc->GetElementById("launcher_import_progress")) {
            progress_el->SetClass("visible", modal.importing);
        }
        if (auto* modal_status = doc->GetElementById("launcher_import_status")) {
            modal_status->SetClass("visible", !modal.status_message.empty());
            modal_status->SetClass("error", modal.status_is_error);
            modal_status->SetInnerRML(Rml::StringUtilities::EncodeRml(modal.status_message));
        }
        auto set_disabled = [&](const char* id, bool disabled) {
            if (auto* el = doc->GetElementById(id)) {
                el->SetClass("disabled", disabled);
                if (disabled) {
                    el->SetAttribute("disabled", "");
                } else {
                    el->RemoveAttribute("disabled");
                }
            }
        };
        set_disabled("launcher_import_browse_source", modal.importing);
        set_disabled("launcher_import_browse_dest", modal.importing);
        set_disabled("launcher_import_start", !can_start);
        set_disabled("launcher_import_close", modal.importing);
    }

    view.synced_revision = state.revision;
    view.synced_recent_hash = recent_hash;
}

std::string read_launcher_server_input(const LauncherView& view)
{
    if (!view.document) {
        return {};
    }
    if (auto* input = dynamic_cast<Rml::ElementFormControlInput*>(
            view.document->GetElementById("launcher_server_input"))) {
        return input->GetValue();
    }
    return {};
}

LauncherAction capture_launcher_click(Rml::Element* hit,
    const LauncherState& state, std::span<const RecentProjectEntry> recents)
{
    if (state.import_modal.open) {
        if (!hit) {
            return {};
        }
        if (ancestor_with_id(hit, "launcher_import_browse_source")) {
            return state.import_modal.importing
                ? LauncherAction{}
                : LauncherAction{.kind = LauncherActionKind::import_browse_source, .pane = state.active_pane};
        }
        if (ancestor_with_id(hit, "launcher_import_browse_dest")) {
            return state.import_modal.importing
                ? LauncherAction{}
                : LauncherAction{.kind = LauncherActionKind::import_browse_destination, .pane = state.active_pane};
        }
        if (ancestor_with_id(hit, "launcher_import_start")) {
            if (state.import_modal.importing
                || state.import_modal.source_path.empty()
                || state.import_modal.destination_parent.empty()) {
                return {};
            }
            return {.kind = LauncherActionKind::import_start, .pane = state.active_pane};
        }
        if (ancestor_with_id(hit, "launcher_import_close")
            || (!ancestor_with_id(hit, "launcher_import_card")
                && ancestor_with_id(hit, "launcher_import_overlay"))) {
            return state.import_modal.importing
                ? LauncherAction{}
                : LauncherAction{.kind = LauncherActionKind::import_close, .pane = state.active_pane};
        }
        return {};
    }

    if (!hit) {
        return state.module_dropdown_open
            ? LauncherAction{.kind = LauncherActionKind::close_module_dropdown, .pane = state.active_pane}
            : LauncherAction{};
    }

    if (auto* option = ancestor_with_class(hit, "launcher_select_option")) {
        size_t idx = SIZE_MAX;
        const Rml::String key = option->GetAttribute<Rml::String>("data-key", "");
        if (parse_size_t(key, idx) && idx < state.installed_modules.size()) {
            return {
                .kind = LauncherActionKind::select_installed_module,
                .pane = state.active_pane,
                .target = state.installed_modules[idx].path,
                .index = idx,
            };
        }
        return {.kind = LauncherActionKind::close_module_dropdown, .pane = state.active_pane};
    }

    if (ancestor_with_id(hit, "launcher_module_dropdown")) {
        return {.kind = LauncherActionKind::toggle_module_dropdown, .pane = state.active_pane};
    }

    if (ancestor_with_id(hit, "launcher_card_play")) {
        return {.kind = LauncherActionKind::select_pane, .pane = LauncherPane::play};
    }
    if (ancestor_with_id(hit, "launcher_card_build")) {
        return {.kind = LauncherActionKind::select_pane, .pane = LauncherPane::build};
    }
    if (ancestor_with_id(hit, "launcher_card_direct")) {
        return {.kind = LauncherActionKind::select_pane, .pane = LauncherPane::direct};
    }
    if (ancestor_with_id(hit, "launcher_tab_local")) {
        return {.kind = LauncherActionKind::select_source,
            .pane = state.active_pane,
            .source = LauncherSessionSource::local};
    }
    if (ancestor_with_id(hit, "launcher_tab_server")) {
        return {.kind = LauncherActionKind::select_source,
            .pane = state.active_pane,
            .source = LauncherSessionSource::server};
    }

    if (ancestor_with_id(hit, "launcher_launch_button")) {
        const auto kind = (state.active_pane == LauncherPane::direct) ? LauncherActionKind::launch_direct
            : (state.active_pane == LauncherPane::build)              ? LauncherActionKind::launch_build
                                                                      : LauncherActionKind::launch_play;
        return {
            .kind = kind,
            .pane = state.active_pane,
            .target = std::string{active_launcher_target(state)},
        };
    }
    if (ancestor_with_id(hit, "launcher_connect_button")) {
        return {
            .kind = LauncherActionKind::connect_server,
            .pane = state.active_pane,
            .target = state.server_target,
        };
    }
    if (ancestor_with_id(hit, "launcher_browse_module")) {
        return {.kind = LauncherActionKind::browse_module, .pane = state.active_pane};
    }
    if (ancestor_with_id(hit, "launcher_browse_project")) {
        return {.kind = LauncherActionKind::browse_project, .pane = state.active_pane};
    }

    if (ancestor_with_id(hit, "launcher_build_open_project")) {
        return {.kind = LauncherActionKind::open_build_project, .pane = LauncherPane::build};
    }
    if (ancestor_with_id(hit, "launcher_build_import_module")) {
        return {.kind = LauncherActionKind::open_build_import, .pane = LauncherPane::build};
    }

    if (auto* remove_btn = ancestor_with_class(hit, "launcher_recent_remove")) {
        size_t idx = SIZE_MAX;
        const Rml::String key = remove_btn->GetAttribute<Rml::String>("data-key", "");
        if (parse_size_t(key, idx) && idx < recents.size()) {
            return {
                .kind = LauncherActionKind::remove_recent,
                .pane = state.active_pane,
                .index = idx,
            };
        }
        return {};
    }

    if (auto* recent_item = ancestor_with_class(hit, "launcher_recent_item")) {
        size_t idx = SIZE_MAX;
        const Rml::String key = recent_item->GetAttribute<Rml::String>("data-key", "");
        if (parse_size_t(key, idx) && idx < recents.size()) {
            return {
                .kind = LauncherActionKind::open_recent,
                .pane = state.active_pane,
                .target = recents[idx].path,
                .index = idx,
            };
        }
        return {};
    }

    if (state.module_dropdown_open && !ancestor_with_id(hit, "launcher_module_menu")) {
        return {.kind = LauncherActionKind::close_module_dropdown, .pane = state.active_pane};
    }

    return {};
}

} // namespace nw::toolset
