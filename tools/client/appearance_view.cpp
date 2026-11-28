#include "appearance_view.hpp"
#include "client_input.hpp"
#include "command_view.hpp"
#include "creature_body_part_editor.hpp"
#include "object_edits.hpp"
#include "rml_managed_list.hpp"
#include "shell_controller.hpp"
#include "smalls_rmlui.hpp"
#include "toolset_backend.hpp"
#include "ui_v1.hpp"
#include "workspace.hpp"
#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>
#include <utility>

namespace nw::toolset {
namespace {
constexpr int kAppearanceRowHeightDp = 30;
constexpr int kAppearanceOverscanRows = 4;
constexpr int kSoundCatalogRowHeightDp = 34;
constexpr int kSoundCatalogOverscanRows = 4;
constexpr std::array<std::string_view, 2> appearance_part_lists{
    "creature.appearance.body_parts", "creature.appearance.body_part_options"};
constexpr std::string_view item_model_list = "item.appearance.models";
constexpr std::string_view read_only_note = "<div class=\"property_tree_empty\">Server appearance is read-only.</div>";

const AppearanceFieldValue* received_field(const AppearanceViewState& state, AppearanceEditorField field)
{
    const auto index = size_t(field);
    if (!state.external || !state.received || index >= state.received->fields.size() || !state.received->fields[index]) { return nullptr; }
    return &*state.received->fields[index];
}

bool editable_appearance(const AppearanceViewState& state, AppearanceEditorField field = AppearanceEditorField::appearance)
{
    return !state.external || (state.received && field <= AppearanceEditorField::tail && (field == AppearanceEditorField::appearance ? state.received->candidate_source : state.received->accessory_candidate_source) && state.received->options_sources[size_t(field)] && received_field(state, field));
}

bool editable_colors(const AppearanceViewState& state)
{
    return !state.external || (state.received && state.received->color_candidate_source);
}

std::vector<CreatureColorEditorRow> color_editor_rows(const AppearanceViewState& state, ObjectHandle object)
{
    if (!state.external) { return creature_color_editor_rows(kernel::runtime(), object); }
    std::vector<CreatureColorEditorRow> rows;
    if (!state.received || state.received->object != object) { return rows; }
    rows.reserve(state.received->colors.size());
    for (const auto& row : state.received->colors) {
        rows.push_back({uint32_t(row.color), row.value, row.palette, row.label});
    }
    return rows;
}

void release_appearance_lists(AppearanceViewState& state)
{
    auto& host = ui_v1_host();
    if (state.parts_publication && host.generation() == state.parts_host_generation) {
        const std::array<std::string_view, 3> lists{
            appearance_part_lists[0], appearance_part_lists[1], item_model_list};
        for (const auto id : lists) {
            if (host.publication(id) == state.parts_publication) {
                host.release_lists({&id, 1});
                host.set_visible(id, false);
            }
        }
    }
    state.parts_publication = state.parts_host_generation = 0;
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

Rml::Element* find_el(Rml::ElementDocument* doc, const char* id)
{
    return doc ? doc->GetElementById(id) : nullptr;
}

Rml::Element* find_ancestor_with_class(Rml::Element* hit, const char* name)
{
    for (auto* element = hit; element; element = element->GetParentNode()) {
        if (element->IsClassSet(name)) { return element; }
    }
    return nullptr;
}

Rml::Element* find_ancestor_with_id(Rml::Element* hit, const char* id)
{
    for (auto* element = hit; element; element = element->GetParentNode()) {
        if (element->GetId() == id) { return element; }
    }
    return nullptr;
}

nw::toolset::AppearanceCatalog& appearance_catalog(
    AppearanceViewState& state, nw::toolset::AppearanceCatalogKind kind);
const nw::toolset::AppearanceCatalog& appearance_catalog(
    const AppearanceViewState& state, nw::toolset::AppearanceCatalogKind kind);
nw::toolset::AppearanceCatalogKind appearance_catalog_kind(
    const AppearanceViewState& state, AppearanceEditorField field);
std::optional<int32_t> appearance_editor_value(
    const AppearanceViewState& state, AppearanceEditorField field);
void reset_appearance_catalogs_for_module(AppearanceViewState& state, uint64_t module_generation);
void configure_appearance_list(AppearanceViewState& state);
void select_live_appearance(AppearanceViewState& state);
std::string_view creature_color_palette_asset(int32_t palette) noexcept;
void configure_sound_catalog_list(AppearanceViewState& state);
std::string appearance_editor_label(
    const AppearanceViewState& state, AppearanceEditorField field, int32_t current);
std::string appearance_editor_label(
    const AppearanceViewState& state, AppearanceEditorField field);
std::string_view appearance_editor_field_name(AppearanceEditorField field) noexcept;
std::string_view appearance_editor_field_label(AppearanceEditorField field) noexcept;
class AppearanceListAdapter final : public nw::toolset::VirtualListAdapter {
public:
    AppearanceListAdapter(const nw::toolset::AppearanceCatalog& catalog,
        const std::vector<uint32_t>& matches)
        : catalog_{catalog}
        , matches_{matches}
    {
    }

    [[nodiscard]] int size() const override
    {
        return static_cast<int>(matches_.size());
    }

    [[nodiscard]] int row_key(int index) const override
    {
        return row(index).id;
    }

    [[nodiscard]] std::string_view row_extra_classes() const override
    {
        return "appearance_row";
    }

    [[nodiscard]] std::string render_row_inner(int index, bool /*selected*/) const override
    {
        const auto& value = row(index);
        std::string markup;
        markup.reserve(value.name.size() + 96);
        markup += "<div class=\"appearance_name\">";
        markup += escape_html(value.name);
        markup += "</div><div class=\"appearance_id\">";
        markup += std::to_string(value.id);
        markup += "</div>";
        return markup;
    }

private:
    [[nodiscard]] const nw::toolset::AppearanceCatalogRow& row(int index) const
    {
        return catalog_.rows[matches_[static_cast<size_t>(index)]];
    }

    const nw::toolset::AppearanceCatalog& catalog_;
    const std::vector<uint32_t>& matches_;
};

class SoundCatalogListAdapter final : public nw::toolset::VirtualListAdapter {
public:
    SoundCatalogListAdapter(const nw::toolset::SoundCatalog& catalog,
        const std::vector<uint32_t>& matches)
        : catalog_{catalog}
        , matches_{matches}
    {
    }

    [[nodiscard]] int size() const override
    {
        return static_cast<int>(matches_.size());
    }

    [[nodiscard]] int row_key(int index) const override
    {
        return static_cast<int>(matches_[static_cast<size_t>(index)]);
    }

    [[nodiscard]] std::string_view row_extra_classes() const override
    {
        return "sound_catalog_row";
    }

    [[nodiscard]] std::string render_row_inner(
        int index, bool /*selected*/) const override
    {
        const auto& value = row(index);
        std::string markup;
        markup.reserve(value.name.size() + value.resource.length() + 96);
        markup += "<div class=\"sound_catalog_name\">";
        markup += escape_html(value.name);
        markup += "</div><div class=\"sound_catalog_resref\">";
        markup += escape_html(value.resource.view());
        markup += "</div>";
        return markup;
    }

private:
    [[nodiscard]] const nw::toolset::SoundCatalogRow& row(int index) const
    {
        return catalog_.rows[matches_[static_cast<size_t>(index)]];
    }

    const nw::toolset::SoundCatalog& catalog_;
    const std::vector<uint32_t>& matches_;
};

nw::toolset::AppearanceCatalog& appearance_catalog(
    AppearanceViewState& state, nw::toolset::AppearanceCatalogKind kind)
{
    switch (kind) {
    case nw::toolset::AppearanceCatalogKind::creature:
        return state.creature_appearance_catalog;
    case nw::toolset::AppearanceCatalogKind::placeable:
        return state.placeable_appearance_catalog;
    case nw::toolset::AppearanceCatalogKind::door:
        return state.door_appearance_catalog;
    case nw::toolset::AppearanceCatalogKind::wing:
        return state.wing_appearance_catalog;
    case nw::toolset::AppearanceCatalogKind::tail:
        return state.tail_appearance_catalog;
    }
    std::abort();
}

const nw::toolset::AppearanceCatalog& appearance_catalog(
    const AppearanceViewState& state, nw::toolset::AppearanceCatalogKind kind)
{
    switch (kind) {
    case nw::toolset::AppearanceCatalogKind::creature:
        return state.creature_appearance_catalog;
    case nw::toolset::AppearanceCatalogKind::placeable:
        return state.placeable_appearance_catalog;
    case nw::toolset::AppearanceCatalogKind::door:
        return state.door_appearance_catalog;
    case nw::toolset::AppearanceCatalogKind::wing:
        return state.wing_appearance_catalog;
    case nw::toolset::AppearanceCatalogKind::tail:
        return state.tail_appearance_catalog;
    }
    std::abort();
}

nw::toolset::AppearanceCatalogKind appearance_catalog_kind(
    const AppearanceViewState& state, AppearanceEditorField field)
{
    if (field == AppearanceEditorField::wings) {
        return nw::toolset::AppearanceCatalogKind::wing;
    }
    if (field == AppearanceEditorField::tail) {
        return nw::toolset::AppearanceCatalogKind::tail;
    }
    if (state.appearance_object.type == nw::ObjectType::placeable) {
        return nw::toolset::AppearanceCatalogKind::placeable;
    }
    if (state.appearance_object.type == nw::ObjectType::door) {
        return nw::toolset::AppearanceCatalogKind::door;
    }
    return nw::toolset::AppearanceCatalogKind::creature;
}

std::optional<int32_t> appearance_editor_value(
    const AppearanceViewState& state, AppearanceEditorField field)
{
    if (state.external) {
        const auto* value = received_field(state, field);
        return value ? std::optional{value->value} : std::nullopt;
    }
    if (field == AppearanceEditorField::appearance) {
        if (state.appearance_object.type == nw::ObjectType::door) {
            const auto selectors = nw::toolset::door_appearance(
                nw::kernel::runtime(), state.appearance_object);
            return selectors && selectors->appearance == 0
                ? std::optional<int32_t>{selectors->generic_type}
                : std::nullopt;
        }
        return nw::toolset::object_appearance(
            nw::kernel::runtime(), state.appearance_object);
    }
    if (state.appearance_object.type != nw::ObjectType::creature) {
        return std::nullopt;
    }
    const auto values = nw::toolset::editable_creature_accessories(
        nw::kernel::runtime(), state.appearance_object);
    const size_t index = field == AppearanceEditorField::wings ? 0 : 1;
    if (index >= values.size()) {
        return std::nullopt;
    }
    return values[index];
}

void reset_appearance_catalogs_for_module(AppearanceViewState& state, uint64_t module_generation)
{
    const uint64_t generation = module_generation;
    if (generation == state.appearance_catalog_generation) {
        return;
    }

    state.creature_appearance_catalog = {
        .kind = nw::toolset::AppearanceCatalogKind::creature,
    };
    state.placeable_appearance_catalog = {
        .kind = nw::toolset::AppearanceCatalogKind::placeable,
    };
    state.door_appearance_catalog = {
        .kind = nw::toolset::AppearanceCatalogKind::door,
    };
    state.wing_appearance_catalog = {
        .kind = nw::toolset::AppearanceCatalogKind::wing,
    };
    state.tail_appearance_catalog = {
        .kind = nw::toolset::AppearanceCatalogKind::tail,
    };
    state.appearance_catalog_generation = generation;
    state.appearance_query.clear();
    state.appearance_matches.clear();
    state.appearance_object = nw::ObjectHandle{};
    state.appearance_editor_scroll_top = 0.0f;
    state.appearance_selector_open = false;
    state.appearance_editor_field = AppearanceEditorField::appearance;
    clear_color_editor(state);
}

void configure_appearance_list(AppearanceViewState& state)
{
    if (state.appearance_list_configured) {
        return;
    }
    state.appearance_list.set_row_height(kAppearanceRowHeightDp);
    state.appearance_list.set_overscan(kAppearanceOverscanRows);
    state.appearance_list_configured = true;
}

void select_live_appearance(AppearanceViewState& state)
{
    int selected = -1;
    const auto current = appearance_editor_value(
        state, state.appearance_editor_field);
    if (current) {
        const auto& catalog = active_appearance_catalog(state);
        for (size_t index = 0; index < state.appearance_matches.size(); ++index) {
            const uint32_t row_index = state.appearance_matches[index];
            if (row_index < catalog.rows.size() && catalog.rows[row_index].id == *current) {
                selected = static_cast<int>(index);
                break;
            }
        }
    }
    state.appearance_list.set_selected(selected);
}

std::string_view creature_color_palette_asset(int32_t palette) noexcept
{
    if (palette == 0) {
        return "mvpal_skin.png";
    }
    if (palette == 1) {
        return "mvpal_hair.png";
    }
    return {};
}

void configure_sound_catalog_list(AppearanceViewState& state)
{
    if (state.sound_catalog_list_configured) {
        return;
    }
    state.sound_catalog_list.set_row_height(kSoundCatalogRowHeightDp);
    state.sound_catalog_list.set_overscan(kSoundCatalogOverscanRows);
    state.sound_catalog_list_configured = true;
}

std::string appearance_editor_label(
    const AppearanceViewState& state, AppearanceEditorField field, int32_t current)
{
    if (state.external) {
        if (const auto* value = received_field(state, field); value && !value->name.empty()) { return value->name; }
        return "Appearance " + std::to_string(current);
    }
    const auto* row = nw::toolset::find_appearance_catalog_row(
        appearance_catalog(state, appearance_catalog_kind(state, field)), current);
    if (row) {
        return row->name;
    }
    if (field == AppearanceEditorField::wings) {
        return "Wings " + std::to_string(current);
    }
    if (field == AppearanceEditorField::tail) {
        return "Tail " + std::to_string(current);
    }
    return "Appearance " + std::to_string(current);
}

std::string appearance_editor_label(
    const AppearanceViewState& state, AppearanceEditorField field)
{
    const auto current = appearance_editor_value(state, field);
    if (!current) {
        return state.external && !state.received && state.appearance_diagnostic.empty() ? "Loading appearance..." : "Unavailable";
    }
    return appearance_editor_label(state, field, *current);
}

std::string_view appearance_editor_field_name(AppearanceEditorField field) noexcept
{
    if (field == AppearanceEditorField::wings) {
        return "wings";
    }
    if (field == AppearanceEditorField::tail) {
        return "tail";
    }
    return "appearance";
}

std::string_view appearance_editor_field_label(AppearanceEditorField field) noexcept
{
    if (field == AppearanceEditorField::wings) {
        return "Wings";
    }
    if (field == AppearanceEditorField::tail) {
        return "Tail";
    }
    return "Appearance";
}

} // namespace

std::optional<nw::toolset::AppearanceCatalogKind> appearance_catalog_kind(nw::ObjectType type)
{
    if (type == nw::ObjectType::creature) {
        return nw::toolset::AppearanceCatalogKind::creature;
    }
    if (type == nw::ObjectType::placeable) {
        return nw::toolset::AppearanceCatalogKind::placeable;
    }
    if (type == nw::ObjectType::door) {
        return nw::toolset::AppearanceCatalogKind::door;
    }
    return std::nullopt;
}

const nw::toolset::AppearanceCatalog& active_appearance_catalog(const AppearanceViewState& state)
{
    return appearance_catalog(
        state, appearance_catalog_kind(state, state.appearance_editor_field));
}

void clear_color_editor(AppearanceViewState& state)
{
    state.color_editor_object = nw::ObjectHandle{};
    state.color_editor_channel = -1;
}

void close_appearance_selector(AppearanceViewState& state)
{
    state.appearance_selector_open = false;
    state.appearance_editor_field = AppearanceEditorField::appearance;
    state.appearance_query.clear();
}

void rebuild_active_appearances(AppearanceViewState& state, uint64_t module_generation, nw::ObjectHandle object)
{
    if (state.external) {
        configure_appearance_list(state);
        state.appearance_catalog_generation = module_generation;
        filter_appearance_catalog(active_appearance_catalog(state), state.appearance_query, state.appearance_matches);
        state.appearance_list.set_total_rows(static_cast<int>(state.appearance_matches.size()));
        select_live_appearance(state);
        state.appearance_scroll_to_selection = true;
        state.appearance_rendered = false;
        return;
    }
    configure_appearance_list(state);
    reset_appearance_catalogs_for_module(state, module_generation);
    const auto kind = appearance_catalog_kind(object.type);
    if (!kind) {
        clear_active_appearances(state);
        return;
    }
    state.appearance_object = object;

    auto& catalog = appearance_catalog(state, *kind);
    if (catalog.status == nw::toolset::AppearanceCatalogStatus::empty) {
        (void)nw::toolset::build_appearance_catalog(*kind, catalog);
    }
    if (object.type == nw::ObjectType::creature) {
        for (const auto accessory_kind : {
                 nw::toolset::AppearanceCatalogKind::wing,
                 nw::toolset::AppearanceCatalogKind::tail,
             }) {
            auto& accessory_catalog = appearance_catalog(state, accessory_kind);
            if (accessory_catalog.status == nw::toolset::AppearanceCatalogStatus::empty) {
                (void)nw::toolset::build_appearance_catalog(
                    accessory_kind, accessory_catalog);
            }
        }
    } else {
        state.appearance_editor_field = AppearanceEditorField::appearance;
    }

    const auto& active_catalog = active_appearance_catalog(state);
    nw::toolset::filter_appearance_catalog(
        active_catalog, state.appearance_query, state.appearance_matches);
    state.appearance_list.set_total_rows(static_cast<int>(state.appearance_matches.size()));
    select_live_appearance(state);
    state.appearance_scroll_to_selection = true;
    state.appearance_rendered = false;
}

void publish_appearance_options(AppearanceViewState& state, AppearanceCatalog options)
{
    appearance_catalog(state, options.kind) = std::move(options);
    rebuild_active_appearances(state, state.appearance_catalog_generation, state.appearance_object);
}

void clear_active_appearances(AppearanceViewState& state)
{
    if (state.external) {
        for (const auto kind : {AppearanceCatalogKind::creature, AppearanceCatalogKind::door, AppearanceCatalogKind::placeable,
                 AppearanceCatalogKind::wing, AppearanceCatalogKind::tail}) {
            appearance_catalog(state, kind) = {.kind = kind};
        }
    }
    release_appearance_lists(state);
    state.body_part = -1;
    state.body_options_ready = false;
    state.body_options.clear();
    state.item_model_part = -1;
    state.item_model_axis = 0;
    state.item_model_popup_open = false;
    state.item_model_options_ready = false;
    state.item_model_options.clear();
    state.item_color_part = -2;
    state.item_color_channel = 0;
    ++state.item_ui_revision;
    state.received.reset();
    state.appearance_diagnostic.clear();
    state.external = false;
    clear_color_editor(state);
    state.appearance_query.clear();
    state.appearance_matches.clear();
    state.appearance_object = nw::ObjectHandle{};
    state.appearance_editor_scroll_top = 0.0f;
    configure_appearance_list(state);
    state.appearance_list.set_total_rows(0);
    state.appearance_list.set_scroll_top(0);
    state.appearance_rendered = false;
    state.appearance_scroll_to_selection = false;
    state.appearance_selector_open = false;
    state.appearance_editor_field = AppearanceEditorField::appearance;
}

void release_appearance_presentations(AppearanceViewState& state)
{
    const auto object = state.appearance_object;
    const bool external = state.external;
    clear_active_appearances(state);
    state.appearance_object = object;
    state.external = external;
}

bool appearance_presentations_current(const AppearanceViewState& state)
{
    if (!state.external || !state.received || state.received->object != state.appearance_object) { return false; }
    if (state.appearance_object.type == ObjectType::item) {
        const auto& host = ui_v1_host();
        return state.parts_publication && state.parts_host_generation == host.generation()
            && host.publication(item_model_list) == state.parts_publication;
    }
    if (state.appearance_object.type != ObjectType::creature) { return true; }
    const auto& host = ui_v1_host();
    return state.parts_publication && state.parts_host_generation == host.generation()
        && std::ranges::all_of(appearance_part_lists, [&](const auto id) { return host.publication(id) == state.parts_publication; });
}

bool publish_appearance_presentations(std::span<const WorkbenchAppearance> input,
    AppearanceViewState& state, ObjectWorkbenchTarget target, std::string& error)
{
    ERRARE("[client/appearance] publish owner {} presentations {}", target.object.to_ull(), input.size());
    try {
        require_with_context(input.size() <= 1 && target.external && target.matches_active_tab && target.details_ready
                && target.surface == ObjectWorkbenchSurface::appearance,
            "Appearance publication requires the selected external Appearance workbench");
        require_with_context(state.external && state.appearance_object == target.object, "Appearance owner changed before publication");
        require_with_context(state.appearance_publication != UINT64_MAX, "Appearance publication counter exhausted");
        if (!validate_workbench_appearances(input, error)) { return false; }
        require_with_context(input.empty() || input.front().object == target.object, "Appearance response belongs to another owner");
        std::optional<WorkbenchAppearance> staged;
        if (!input.empty()) { staged = input.front(); }
        auto& host = ui_v1_host();
        uint64_t publication = 0;
        const bool same_item = state.external && state.appearance_object == target.object && target.object.type == ObjectType::item;
        const int32_t retained_color_part = same_item ? state.item_color_part : -2;
        const int32_t retained_color_channel = same_item ? state.item_color_channel : 0;
        if (staged && target.object.type == ObjectType::creature) {
            for (const auto id : appearance_part_lists) {
                ERRARE("[client/appearance] list '{}' generation {} publication {} expected generation {} publication {}",
                    id, host.generation(), host.publication(id), state.parts_host_generation, state.parts_publication);
                require_with_context(!host.externally_owned(id) || (state.parts_host_generation == host.generation() && state.parts_publication == host.publication(id)),
                    "Appearance list belongs to another publisher");
            }
            require_with_context(ensure_creature_body_part_lists(host), "Unable to configure Appearance lists");
            std::vector<UiListItem> parts;
            parts.reserve(staged->parts.size());
            for (const auto& part : staged->parts) {
                parts.push_back({.key = std::to_string(part.part), .cells = {part.label, std::to_string(part.value)}, .cell_count = 2, .enabled_mask = 3});
            }
            const std::array publications{UiListPublication{appearance_part_lists[0], "", parts, !parts.empty()}, UiListPublication{appearance_part_lists[1], "", {}, false}};
            if (!host.publish_lists(publications, error)) { return false; }
            publication = host.publication(appearance_part_lists[0]);
        } else if (staged && target.object.type == ObjectType::item) {
            require_with_context(!host.externally_owned(item_model_list)
                    || (state.parts_host_generation == host.generation() && state.parts_publication == host.publication(item_model_list)),
                "Item appearance list belongs to another publisher");
            if (!host.contains(item_model_list)) {
                const UiListConfig model_config{.row_height = 30, .overscan = 6, .columns = 1};
                require_with_context(host.create(std::string{item_model_list}, model_config)
                        && host.set_visible(item_model_list, false)
                        && host.set_callback(item_model_list, UiListEventType::activate, "toolset.item_editor.on_model_activate"),
                    "Unable to configure Item model list");
            }
            const std::array publications{UiListPublication{item_model_list, "", {}, false}};
            if (!host.publish_lists(publications, error)) { return false; }
            publication = host.publication(item_model_list);
        }
        // Publication already owns its copies; clearing the old token cannot
        // release the newly installed list or another publisher's replacement.
        clear_active_appearances(state);
        state.external = true;
        state.appearance_object = target.object;
        state.received = std::move(staged);
        state.parts_host_generation = host.generation();
        state.parts_publication = publication;
        if (state.received && target.object.type == ObjectType::item && retained_color_part >= -1) {
            const auto found = std::ranges::find_if(state.received->item_colors, [&](const auto& row) {
                return row.part == retained_color_part && row.color == retained_color_channel;
            });
            if (found != state.received->item_colors.end()) {
                state.item_color_part = retained_color_part;
                state.item_color_channel = retained_color_channel;
            }
        }
        ++state.appearance_publication;
        ++state.item_ui_revision;
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_appearance_body_options(AppearanceViewState& state, int32_t part,
    std::span<const AppearanceBodyOption> options, bool ready, std::string& error)
{
    try {
        require_with_context(appearance_presentations_current(state) && state.received
                && state.received->body_candidate_source && state.received->body_options_source,
            "Body list publication is unavailable");
        const auto selected = std::ranges::find(state.received->parts, part, &AppearancePartValue::part);
        require_with_context(part == -1 || selected != state.received->parts.end(), "Body part is not in the current publication");
        require_with_context(options.size() <= 256 && (part >= 0 || options.empty()) && (ready || options.empty()), "Invalid body option publication");
        std::vector<AppearanceBodyOption> copied(options.begin(), options.end());
        std::vector<UiListItem> parts, rows;
        for (const auto& value : state.received->parts) {
            parts.push_back({.key = std::to_string(value.part), .cells = {value.label, std::to_string(value.value)}, .cell_count = 2, .enabled_mask = 3});
        }
        for (const auto& value : options) {
            rows.push_back({.key = std::to_string(value.id), .cells = {value.label, value.detail}, .cell_count = 2, .enabled_mask = 3});
        }
        auto& host = ui_v1_host();
        const std::array publications{UiListPublication{appearance_part_lists[0], "", parts, !parts.empty()},
            UiListPublication{appearance_part_lists[1], ready ? "Body Part Models" : "Loading body part models...", rows, part >= 0}};
        if (!host.publish_lists(publications, error)) { return false; }
        state.parts_publication = host.publication(appearance_part_lists[0]);
        state.body_part = part;
        state.body_options = std::move(copied);
        state.body_options_ready = ready;
        if (part >= 0) {
            host.set_selected(appearance_part_lists[0], {std::string{appearance_part_lists[0]}, std::to_string(part), int(selected - state.received->parts.begin()), -1}, false);
            const auto option = std::ranges::find(state.body_options, selected->value, &AppearanceBodyOption::id);
            if (option != state.body_options.end()) { host.set_selected(appearance_part_lists[1], {std::string{appearance_part_lists[1]}, std::to_string(option->id), int(option - state.body_options.begin()), -1}, false); }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_appearance_item_model_options(AppearanceViewState& state, int32_t part, int32_t axis,
    std::span<const ItemEditorModelOption> options, bool ready, bool visible, std::string& error)
{
    try {
        require_with_context(appearance_presentations_current(state) && state.received
                && state.appearance_object.type == ObjectType::item
                && state.received->item_model_options_source && state.received->item_model_candidate_source,
            "Item model list publication is unavailable");
        const auto selected = std::ranges::find(state.received->item_parts, part, &ItemEditorPart::part);
        require_with_context(part == -1
                || (selected != state.received->item_parts.end()
                    && (axis == 0 || (axis == 1 && selected->split_model_variation))),
            "Item model part or axis is not in the current publication");
        require_with_context(options.size() <= 256 && (part >= 0 || (options.empty() && !visible))
                && (ready || options.empty()),
            "Invalid Item model option publication");
        std::vector<ItemEditorModelOption> copied(options.begin(), options.end());
        std::vector<UiListItem> rows;
        rows.reserve(options.size());
        int selected_index = -1;
        for (size_t i = 0; i < options.size(); ++i) {
            const auto& row = options[i];
            rows.push_back(UiListItem{
                .key = std::to_string(row.value),
                .cells = {row.label, row.detail, {}, {}},
                .cell_count = static_cast<uint8_t>(row.detail.empty() ? 1 : 2),
                .enabled_mask = static_cast<uint8_t>(row.detail.empty() ? 1 : 3),
            });
            if (part >= 0 && row.packed_value == selected->value) {
                selected_index = static_cast<int>(i);
            }
        }
        std::string title;
        if (part >= 0) {
            if (!ready) {
                title = "Loading models...";
            } else {
                title = selected->label;
                if (selected->split_model_variation) {
                    title += axis == 0 ? " Model" : " Variation";
                }
            }
        }
        auto& host = ui_v1_host();
        const std::array publications{UiListPublication{item_model_list, title, rows, visible}};
        if (!host.publish_lists(publications, error)) { return false; }
        state.parts_publication = host.publication(item_model_list);
        state.item_model_part = part;
        state.item_model_axis = part >= 0 ? axis : 0;
        state.item_model_popup_open = visible;
        state.item_model_options = std::move(copied);
        state.item_model_options_ready = ready;
        ++state.item_ui_revision;
        if (selected_index >= 0) {
            host.set_selected(item_model_list,
                {std::string{item_model_list}, std::to_string(state.item_model_options[size_t(selected_index)].value), selected_index, -1},
                false);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

std::optional<bool> activate_received_body_part_lists(Rml::Element* hit, AppearanceViewState& state,
    ObjectWorkbenchTarget target, ToolsetBackend& backend, ShellController& shell, const CommandContext& context)
{
    auto* row = find_ancestor_with_class(hit, "managed_list_row");
    if (!state.external || !row) { return std::nullopt; }
    const auto id = row->GetAttribute<Rml::String>("data-list-id", "");
    const bool item_models = id == item_model_list;
    if (!item_models && id != appearance_part_lists[0] && id != appearance_part_lists[1]) { return std::nullopt; }
    auto& host = ui_v1_host();
    const bool matches_owner = item_models
        ? (target.matches_active_tab && target.object.type == ObjectType::item && state.appearance_object == target.object)
        : active_appearances_match_tab(state, target);
    if (!target.external || target.surface != ObjectWorkbenchSurface::appearance || !matches_owner
        || !appearance_presentations_current(state) || row->GetAttribute<Rml::String>("data-list-generation", "") != std::to_string(host.generation())
        || row->GetAttribute<Rml::String>("data-list-publication", "") != std::to_string(state.parts_publication)) { return false; }
    const auto key = row->GetAttribute<Rml::String>("data-key", "");
    const auto index = row->GetAttribute<Rml::String>("data-index", "");
    const std::string_view command_id = item_models ? "toolset.item.appearance.model.activate"
        : id == appearance_part_lists[0]            ? "toolset.creature.body_parts.activate"
                                                    : "toolset.creature.body_parts.option.activate";
    const auto result = backend.execute_command(command_id, {id, key, index}, context);
    append_command_results(shell, {&result, 1});
    return result.ok() || result.status == CommandStatus::pending;
}

std::optional<bool> cycle_received_body_part_lists(Rml::Element* element, int delta, AppearanceViewState& state,
    ObjectWorkbenchTarget target, ToolsetBackend& backend, ShellController& shell, const CommandContext& context)
{
    auto* list = find_ancestor_with_class(element, "managed_list_cycle");
    if (!state.external || !list) { return std::nullopt; }
    const auto id = list->GetAttribute<Rml::String>("data-list-id", "");
    const bool item_models = id == item_model_list;
    if (!item_models && id != appearance_part_lists[0] && id != appearance_part_lists[1]) { return std::nullopt; }
    auto& host = ui_v1_host();
    const bool matches_owner = item_models
        ? (target.matches_active_tab && target.object.type == ObjectType::item && state.appearance_object == target.object)
        : active_appearances_match_tab(state, target);
    const bool ready = item_models ? state.item_model_options_ready : state.body_options_ready;
    if (!target.external || !matches_owner || target.surface != ObjectWorkbenchSurface::appearance
        || !appearance_presentations_current(state) || !ready
        || !cycle_managed_list_element(element, host, delta)) { return false; }
    const auto selected = host.get_selected(item_models ? item_model_list : appearance_part_lists[1]);
    if (!selected) { return false; }
    const auto index = std::to_string(selected->index);
    const std::string_view command_id = item_models ? "toolset.item.appearance.model.activate"
                                                    : "toolset.creature.body_parts.option.activate";
    const auto result = backend.execute_command(command_id, {selected->list_id, selected->key, index}, context);
    append_command_results(shell, {&result, 1});
    return result.ok() || result.status == CommandStatus::pending;
}

bool active_appearances_match_tab(const AppearanceViewState& state, ObjectWorkbenchTarget target)
{
    return target.matches_active_tab
        && state.appearance_object == target.object
        && appearance_catalog_kind(state.appearance_object.type).has_value();
}

bool active_color_editor_matches_tab(const AppearanceViewState& state, ObjectWorkbenchTarget target)
{
    return state.external == target.external && editable_colors(state) && active_appearances_match_tab(state, target)
        && target.surface == ObjectWorkbenchSurface::appearance
        && state.color_editor_object == target.object
        && state.color_editor_channel >= 0;
}

bool open_color_editor(AppearanceViewState& state, nw::ObjectHandle object, uint32_t color)
{
    if (!editable_colors(state)) { return false; }
    if (state.external && state.body_part >= 0) {
        std::string error;
        if (!publish_appearance_body_options(state, -1, {}, false, error)) { return false; }
    }
    const auto rows = color_editor_rows(state, object);
    const auto row = std::ranges::find(rows, color,
        &nw::toolset::CreatureColorEditorRow::color);
    if (row == rows.end() || row->value < 0
        || row->value >= kPltPaletteColumns * kPltPaletteRows
        || creature_color_palette_asset(row->palette).empty()) {
        clear_color_editor(state);
        return false;
    }

    state.color_editor_object = object;
    state.color_editor_channel = static_cast<int32_t>(color);
    return true;
}

std::optional<ColorEditorClick> capture_color_editor_click(Rml::Element* hit, Rml::Vector2f point,
    const AppearanceViewState& state, ObjectWorkbenchTarget target, const WorkspaceState& workspace,
    uint64_t module_generation, uint64_t resource_generation)
{
    auto* control = find_ancestor_with_id(hit, "creature_color_selector_close");
    auto kind = ColorEditorClickKind::close;
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_color_channel");
        kind = ColorEditorClickKind::channel;
    }
    if (!control) {
        control = find_ancestor_with_id(hit, "creature_color_palette");
        kind = ColorEditorClickKind::select;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_color_field");
        kind = ColorEditorClickKind::field;
    }
    if (!control) {
        control = find_ancestor_with_id(hit, "creature_color_selector");
        kind = ColorEditorClickKind::selector;
    }
    if (!control) { return std::nullopt; }
    ColorEditorClick click;
    if (state.external != target.external || !editable_colors(state) || !target.matches_active_tab || target.object.type != ObjectType::creature
        || target.surface != ObjectWorkbenchSurface::appearance || !workspace.active_tab()
        || (!state.external && !kernel::objects().valid(target.object))) { return click; }
    if (kind == ColorEditorClickKind::channel || kind == ColorEditorClickKind::field) {
        const auto text = control->GetAttribute<Rml::String>("data-color", "");
        int32_t channel = -1;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), channel);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || channel < 0) { return click; }
        click.channel = static_cast<uint32_t>(channel);
    }
    if (kind == ColorEditorClickKind::field || kind == ColorEditorClickKind::select) {
        if (!active_appearances_match_tab(state, target)) { return click; }
        if (kind == ColorEditorClickKind::select) {
            if (!active_color_editor_matches_tab(state, target)) { return click; }
            click.channel = static_cast<uint32_t>(state.color_editor_channel);
            const float width = control->GetClientWidth();
            const float height = control->GetClientHeight();
            const float left = control->GetAbsoluteLeft() + control->GetClientLeft();
            const float top = control->GetAbsoluteTop() + control->GetClientTop();
            const float x = point.x - left;
            const float y = point.y - top;
            if (!std::isfinite(width) || !std::isfinite(height) || !std::isfinite(x) || !std::isfinite(y)
                || width <= 0 || height <= 0 || x < 0 || x >= width || y < 0 || y >= height) { return click; }
            const float scaled_x = x * kPltPaletteColumns / width;
            const float scaled_y = y * kPltPaletteRows / height;
            if (!std::isfinite(scaled_x) || !std::isfinite(scaled_y)) { return click; }
            const int column = static_cast<int>(std::min(float(kPltPaletteColumns - 1), scaled_x));
            const int row = static_cast<int>(std::min(float(kPltPaletteRows - 1), scaled_y));
            click.selected = row * kPltPaletteColumns + column;
        }
        const auto rows = color_editor_rows(state, target.object);
        const auto row = std::ranges::find(rows, click.channel, &CreatureColorEditorRow::color);
        if (row == rows.end() || row->value < 0 || row->value >= kPltPaletteColumns * kPltPaletteRows
            || creature_color_palette_asset(row->palette).empty()) { return click; }
        click.source_value = row->value;
        click.palette = row->palette;
    }
    click.kind = kind;
    click.release_phase = kind == ColorEditorClickKind::channel
        ? ClientRmlForwardPhase::after_native
        : ClientRmlForwardPhase::before_native;
    click.object = target.object;
    click.editor_object = state.color_editor_object;
    click.editor_channel = state.color_editor_channel;
    click.tab_id = workspace.active_tab_id();
    click.module_generation = module_generation;
    click.resource_generation = resource_generation;
    click.mutation_epoch = object_mutation_state().epoch;
    click.publication = state.appearance_publication;
    return click;
}

bool apply_color_editor_click(ColorEditorClick& click, AppearanceViewState& state,
    ObjectWorkbenchTarget target, const WorkspaceState& workspace, ToolsetBackend& backend,
    ShellController& shell, const CommandContext& context)
{
    const auto kind = std::exchange(click.kind, ColorEditorClickKind::none);
    const auto phase = kind == ColorEditorClickKind::channel
        ? ClientRmlForwardPhase::after_native
        : ClientRmlForwardPhase::before_native;
    if (state.external != target.external || !editable_colors(state) || click.publication != state.appearance_publication || kind == ColorEditorClickKind::none || kind > ColorEditorClickKind::selector || click.release_phase != phase
        || !target.matches_active_tab || target.object != click.object || target.object.type != ObjectType::creature
        || target.surface != ObjectWorkbenchSurface::appearance || !workspace.active_tab()
        || workspace.active_tab_id() != click.tab_id || context.active_tab_id != click.tab_id
        || context.workspace != &workspace || (!state.external && smalls_rmlui_host().active_object() != click.object)
        || backend.module_generation() != click.module_generation || kernel::resman().generation() != click.resource_generation
        || (!state.external && (object_mutation_state().epoch != click.mutation_epoch || !kernel::objects().valid(click.object)))
        || state.color_editor_object != click.editor_object || state.color_editor_channel != click.editor_channel) { return false; }
    if (kind == ColorEditorClickKind::selector) { return false; }
    if (kind == ColorEditorClickKind::close) {
        clear_color_editor(state);
        return true;
    }
    if (kind == ColorEditorClickKind::channel) { return open_color_editor(state, click.object, click.channel); }
    if (!active_appearances_match_tab(state, target)) { return false; }
    const auto rows = color_editor_rows(state, click.object);
    const auto row = std::ranges::find(rows, click.channel, &CreatureColorEditorRow::color);
    if (row == rows.end() || row->value != click.source_value || row->palette != click.palette
        || row->value < 0 || row->value >= kPltPaletteColumns * kPltPaletteRows
        || creature_color_palette_asset(row->palette).empty()) { return false; }
    if (kind == ColorEditorClickKind::select) {
        return active_color_editor_matches_tab(state, target) && click.channel == static_cast<uint32_t>(state.color_editor_channel)
            && click.selected >= 0 && click.selected < kPltPaletteColumns * kPltPaletteRows
            && commit_active_color_selection(state, target, backend, shell, context, click.selected);
    }
    close_appearance_selector(state);
    return open_color_editor(state, click.object, click.channel);
}

bool sync_appearance_window(Rml::ElementDocument* doc, AppearanceViewState& state, ObjectWorkbenchTarget target, bool force)
{
    auto* list = find_el(doc, "appearance_rows");
    if (!list) {
        return false;
    }

    configure_appearance_list(state);
    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const int viewport_height = std::max(1,
        static_cast<int>(std::lround(std::max(list->GetClientHeight(), list->GetOffsetHeight()) / scale)));
    const int observed_scroll_top = std::max(0,
        static_cast<int>(std::lround(list->GetScrollTop() / scale)));
    int scroll_top = observed_scroll_top;
    state.appearance_list.set_viewport_height(viewport_height);
    state.appearance_list.set_scroll_top(scroll_top);
    bool request_scroll = false;
    if (state.appearance_scroll_to_selection) {
        scroll_top = state.appearance_list.scroll_top_for_index(state.appearance_list.selected());
        state.appearance_list.set_scroll_top(scroll_top);
        request_scroll = scroll_top != observed_scroll_top;
        state.appearance_scroll_to_selection = request_scroll;
    }
    const auto range = state.appearance_list.compute_range();
    const int row_count = static_cast<int>(state.appearance_matches.size());
    const bool stable_markup = !force && state.appearance_rendered
        && row_count == state.rendered_appearance_row_count
        && range.start == state.rendered_appearance_range.start
        && range.end == state.rendered_appearance_range.end;
    if (stable_markup) {
        if (request_scroll) {
            list->SetScrollTop(static_cast<float>(scroll_top) * scale);
        }
    } else {
        std::string markup;
        const auto& catalog = active_appearance_catalog(state);
        if (!active_appearances_match_tab(state, target)) {
            markup = "<div class=\"property_tree_empty\">Waiting for a live Creature or Placeable.</div>";
        } else if (state.external && catalog.status == AppearanceCatalogStatus::empty) {
            markup = "<div class=\"property_tree_empty\">Loading options...</div>";
        } else if (catalog.status != nw::toolset::AppearanceCatalogStatus::ready) {
            markup = "<div class=\"property_tree_empty error\">";
            markup += escape_html(catalog.diagnostic.empty()
                    ? std::string_view{"Appearance data is unavailable."}
                    : std::string_view{catalog.diagnostic});
            markup += "</div>";
        } else if (state.appearance_matches.empty()) {
            markup = "<div class=\"property_tree_empty\">No appearances match this filter.</div>";
        } else {
            markup = nw::toolset::render_virtual_list(
                state.appearance_list, AppearanceListAdapter{catalog, state.appearance_matches});
        }

        list->SetInnerRML(markup);
        list->SetScrollTop(static_cast<float>(scroll_top) * scale);
        state.rendered_appearance_range = range;
        state.rendered_appearance_row_count = row_count;
        state.appearance_rendered = true;
    }

    return !stable_markup || request_scroll;
}

void close_sound_resource_selector(AppearanceViewState& state)
{
    state.sound_resource_selector_open = false;
    state.sound_catalog_query.clear();
}

void clear_active_sound_catalog(AppearanceViewState& state)
{
    close_sound_resource_selector(state);
    if (!state.sound_catalog_sources.empty()) {
        state.sound_catalog_sources.clear();
        state.sound_catalog = {};
    }
    state.sound_catalog_matches.clear();
    configure_sound_catalog_list(state);
    state.sound_catalog_list.set_total_rows(0);
    state.sound_catalog_list.set_scroll_top(0);
    state.sound_catalog_rendered = false;
}

bool active_sound_resource_selector_matches_tab(const AppearanceViewState& state, ObjectWorkbenchTarget target)
{
    return state.sound_resource_selector_open
        && target.surface == ObjectWorkbenchSurface::sounds
        && target.object.type == nw::ObjectType::sound
        && (target.matches_active_tab && target.object.type != nw::ObjectType::invalid);
}

void rebuild_sound_catalog(AppearanceViewState& state, uint64_t resource_generation, bool reset_selection)
{
    configure_sound_catalog_list(state);
    const uint64_t generation = resource_generation;
    if (generation != state.sound_catalog_generation) {
        state.sound_catalog = {};
        state.sound_catalog_generation = generation;
    }
    if (state.sound_catalog.status == nw::toolset::SoundCatalogStatus::empty) {
        (void)nw::toolset::build_sound_catalog(state.sound_catalog, state.sound_catalog_sources);
    }

    nw::toolset::filter_sound_catalog(state.sound_catalog,
        state.sound_catalog_query, state.sound_catalog_matches);
    state.sound_catalog_list.set_total_rows(
        static_cast<int>(state.sound_catalog_matches.size()));
    if (reset_selection
        || state.sound_catalog_list.selected() < 0
        || static_cast<size_t>(state.sound_catalog_list.selected())
            >= state.sound_catalog_matches.size()) {
        state.sound_catalog_list.set_selected(
            state.sound_catalog_matches.empty() ? -1 : 0);
    }
    state.sound_catalog_rendered = false;
}

bool sync_sound_catalog_window(
    Rml::ElementDocument* doc, AppearanceViewState& state, ObjectWorkbenchTarget target, uint64_t resource_generation, bool force)
{
    auto* list = find_el(doc, "sound_catalog_rows");
    if (!list || !active_sound_resource_selector_matches_tab(state, target)) {
        return false;
    }

    const uint64_t generation = resource_generation;
    if (generation != state.sound_catalog_generation) {
        rebuild_sound_catalog(state, resource_generation, true);
        force = true;
    }

    configure_sound_catalog_list(state);
    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const int viewport_height = std::max(1,
        static_cast<int>(std::lround(std::max(
                                         list->GetClientHeight(), list->GetOffsetHeight())
            / scale)));
    const int scroll_top = std::max(0,
        static_cast<int>(std::lround(list->GetScrollTop() / scale)));
    state.sound_catalog_list.set_viewport_height(viewport_height);
    state.sound_catalog_list.set_scroll_top(scroll_top);
    const auto range = state.sound_catalog_list.compute_range();
    const int row_count = static_cast<int>(state.sound_catalog_matches.size());
    const bool stable_markup = !force && state.sound_catalog_rendered
        && row_count == state.rendered_sound_catalog_row_count
        && range.start == state.rendered_sound_catalog_range.start
        && range.end == state.rendered_sound_catalog_range.end;
    if (stable_markup) {
        return false;
    }

    std::string markup;
    if (state.sound_catalog.status
        != nw::toolset::SoundCatalogStatus::ready) {
        markup = "<div class=\"property_tree_empty error\">";
        markup += escape_html(state.sound_catalog.diagnostic.empty()
                ? std::string_view{"Sound data is unavailable."}
                : std::string_view{state.sound_catalog.diagnostic});
        markup += "</div>";
    } else if (state.sound_catalog_matches.empty()) {
        markup = "<div class=\"property_tree_empty\">"
                 "No sound resources match this filter.</div>";
    } else {
        markup = nw::toolset::render_virtual_list(state.sound_catalog_list,
            SoundCatalogListAdapter{
                state.sound_catalog, state.sound_catalog_matches});
    }

    list->SetInnerRML(markup);
    list->SetScrollTop(static_cast<float>(scroll_top) * scale);
    state.rendered_sound_catalog_range = range;
    state.rendered_sound_catalog_row_count = row_count;
    state.sound_catalog_rendered = true;
    return true;
}

bool commit_sound_catalog_selection(AppearanceViewState& state, ObjectWorkbenchTarget target, ToolsetBackend& backend, ShellController& shell, const CommandContext& context, uint32_t row_index)
{
    if (!active_sound_resource_selector_matches_tab(state, target)
        || row_index >= state.sound_catalog.rows.size()) {
        return false;
    }

    const std::vector<std::string_view> additions{state.sound_catalog.rows[row_index].resource.view()};
    auto result = backend.execute_command("toolset.sound.resources.add", additions, context);
    const bool committed = result.ok() || result.status == CommandStatus::pending;
    append_command_results(shell, {&result, 1});
    return committed;
}

std::optional<SoundResourceClick> capture_sound_resource_click(
    Rml::Element* hit, const AppearanceViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, uint64_t module_generation, uint64_t resource_generation)
{
    auto* control = find_ancestor_with_id(hit, "sound_resource_add");
    auto kind = SoundResourceClickKind::open;
    if (!control) {
        control = find_ancestor_with_id(hit, "sound_resource_selector_back");
        kind = SoundResourceClickKind::close;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "sound_catalog_row");
        kind = SoundResourceClickKind::select;
    }
    if (!control) { return std::nullopt; }
    SoundResourceClick click;
    if (!target.matches_active_tab || target.object.type != ObjectType::sound
        || target.surface != ObjectWorkbenchSurface::sounds || !workspace.active_tab()) { return click; }
    if (kind != SoundResourceClickKind::open && !active_sound_resource_selector_matches_tab(state, target)) { return click; }
    if (kind == SoundResourceClickKind::select) {
        const auto text = control->GetAttribute<Rml::String>("data-key", "");
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), click.row);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || click.row < 0
            || static_cast<size_t>(click.row) >= state.sound_catalog.rows.size()
            || state.sound_catalog.status != SoundCatalogStatus::ready
            || state.sound_catalog_generation != resource_generation
            || std::find(state.sound_catalog_matches.begin(), state.sound_catalog_matches.end(),
                   static_cast<uint32_t>(click.row))
                == state.sound_catalog_matches.end()) { return click; }
        click.resource = state.sound_catalog.rows[static_cast<size_t>(click.row)].resource;
        click.query = state.sound_catalog_query;
    }
    click.kind = kind;
    click.object = target.object;
    click.tab_id = workspace.active_tab_id();
    click.module_generation = module_generation;
    click.resource_generation = resource_generation;
    click.mutation_epoch = object_mutation_state().epoch;
    return click;
}

SoundResourceClickEffect apply_sound_resource_click(SoundResourceClick& click,
    AppearanceViewState& state, ObjectWorkbenchTarget target, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context)
{
    const auto kind = std::exchange(click.kind, SoundResourceClickKind::none);
    if (kind == SoundResourceClickKind::none || kind > SoundResourceClickKind::select
        || click.release_phase != ClientRmlForwardPhase::before_native
        || !target.matches_active_tab || target.object != click.object || target.object.type != ObjectType::sound
        || target.surface != ObjectWorkbenchSurface::sounds || !workspace.active_tab()
        || workspace.active_tab_id() != click.tab_id || context.active_tab_id != click.tab_id
        || context.workspace != &workspace || (!target.external && smalls_rmlui_host().active_object() != click.object)
        || backend.module_generation() != click.module_generation
        || kernel::resman().generation() != click.resource_generation
        || object_mutation_state().epoch != click.mutation_epoch) { return SoundResourceClickEffect::none; }
    if (kind == SoundResourceClickKind::open) {
        close_appearance_selector(state);
        state.sound_resource_selector_open = true;
        state.sound_catalog_query.clear();
        std::vector<Resource> sources;
        if (backend.server_workspace()) {
            for (const auto& row : backend.server_session().catalog) {
                const auto type = static_cast<ResourceType::type>(row.type);
                if (type == ResourceType::wav || type == ResourceType::bmu) {
                    const std::string_view path = row.path;
                    const auto slash = path.find_last_of('/');
                    const auto resource = Resource::from_filename(path.substr(slash == path.npos ? 0 : slash + 1));
                    if (resource.valid() && resource.type == type) { sources.push_back(resource); }
                }
            }
        }
        if (sources != state.sound_catalog_sources) {
            state.sound_catalog_sources = std::move(sources);
            state.sound_catalog = {};
        }
        rebuild_sound_catalog(state, click.resource_generation, true);
        state.sound_catalog_list.set_scroll_top(0);
        return SoundResourceClickEffect::opened;
    }
    if (!active_sound_resource_selector_matches_tab(state, target)) { return SoundResourceClickEffect::none; }
    if (kind == SoundResourceClickKind::select) {
        if (click.row < 0 || static_cast<size_t>(click.row) >= state.sound_catalog.rows.size()
            || state.sound_catalog.status != SoundCatalogStatus::ready
            || state.sound_catalog_generation != click.resource_generation || state.sound_catalog_query != click.query
            || state.sound_catalog.rows[static_cast<size_t>(click.row)].resource != click.resource
            || std::find(state.sound_catalog_matches.begin(), state.sound_catalog_matches.end(),
                   static_cast<uint32_t>(click.row))
                == state.sound_catalog_matches.end()
            || !commit_sound_catalog_selection(state, target, backend, shell, context,
                static_cast<uint32_t>(click.row))) { return SoundResourceClickEffect::none; }
    }
    close_sound_resource_selector(state);
    return SoundResourceClickEffect::closed;
}

namespace {

std::optional<std::array<int32_t, 2>> appearance_click_values(const AppearanceViewState& state, AppearanceEditorField field)
{
    if (state.external) {
        const auto* value = received_field(state, field);
        return value ? std::optional{std::array{value->value, -1}} : std::nullopt;
    }
    if (state.appearance_object.type == ObjectType::door) {
        const auto selectors = door_appearance(kernel::runtime(), state.appearance_object);
        if (selectors) { return std::array{selectors->appearance, selectors->generic_type}; }
        return std::nullopt;
    }
    const auto value = appearance_editor_value(state, field);
    return value ? std::optional{std::array{*value, -1}} : std::nullopt;
}

bool appearance_id_is_matched(const AppearanceViewState& state, int32_t id)
{
    const auto& catalog = active_appearance_catalog(state);
    return catalog.status == AppearanceCatalogStatus::ready
        && std::ranges::any_of(state.appearance_matches, [&](uint32_t index) {
               return index < catalog.rows.size() && catalog.rows[index].id == id;
           });
}

AppearanceCatalogClick capture_appearance_control(Rml::Element& control, AppearanceCatalogClickKind kind,
    const AppearanceViewState& state, ObjectWorkbenchTarget target, const WorkspaceState& workspace,
    uint64_t module_generation, uint64_t resource_generation)
{
    AppearanceCatalogClick click;
    if (state.external != target.external || !target.matches_active_tab || !workspace.active_tab() || (!state.external && !kernel::objects().valid(target.object))
        || target.surface != ObjectWorkbenchSurface::appearance || !active_appearances_match_tab(state, target)
        || (!state.external && state.appearance_catalog_generation != module_generation)) { return click; }
    click.field = state.appearance_editor_field;
    if (kind == AppearanceCatalogClickKind::open) {
        const auto field = appearance_editor_field_from_name(control.GetAttribute<Rml::String>("data-field", ""));
        if (!field || (*field != AppearanceEditorField::appearance && target.object.type != ObjectType::creature)) { return click; }
        click.field = *field;
    }
    click.source_values = appearance_click_values(state, click.field);
    if (!editable_appearance(state, click.field)) { return click; }
    if (kind == AppearanceCatalogClickKind::previous || kind == AppearanceCatalogClickKind::next) {
        if ((target.object.type != ObjectType::placeable && target.object.type != ObjectType::door)
            || click.field != AppearanceEditorField::appearance || !click.source_values) { return click; }
        const auto& catalog = active_appearance_catalog(state);
        if (catalog.status != AppearanceCatalogStatus::ready || catalog.rows.empty()) { return click; }
        const auto& values = *click.source_values;
        const auto current = state.external || target.object.type != ObjectType::door ? std::optional{values[0]}
            : values[0] == 0                                                          ? std::optional{values[1]}
                                                                                      : std::nullopt;
        const auto found = current ? std::ranges::find(catalog.rows, *current, &AppearanceCatalogRow::id) : catalog.rows.end();
        size_t next = kind == AppearanceCatalogClickKind::previous ? catalog.rows.size() - 1 : 0;
        if (found != catalog.rows.end()) {
            const auto index = static_cast<size_t>(found - catalog.rows.begin());
            next = kind == AppearanceCatalogClickKind::previous
                ? (index == 0 ? catalog.rows.size() - 1 : index - 1)
                : (index + 1 == catalog.rows.size() ? 0 : index + 1);
        }
        click.selected = catalog.rows[next].id;
    }
    if (kind == AppearanceCatalogClickKind::select) {
        const auto text = control.GetAttribute<Rml::String>("data-key", "");
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), click.selected);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || click.selected < 0
            || !state.appearance_selector_open || !appearance_id_is_matched(state, click.selected)) { return click; }
    }
    click.kind = kind;
    click.object = target.object;
    click.previous_field = state.appearance_editor_field;
    click.selector_open = state.appearance_selector_open;
    click.query = state.appearance_query;
    click.tab_id = workspace.active_tab_id();
    click.module_generation = module_generation;
    click.resource_generation = resource_generation;
    click.mutation_epoch = object_mutation_state().epoch;
    click.publication = state.appearance_publication;
    return click;
}

} // namespace

std::optional<AppearanceCatalogClick> capture_appearance_back_click(Rml::Element* hit,
    const AppearanceViewState& state, ObjectWorkbenchTarget target, const WorkspaceState& workspace,
    uint64_t module_generation, uint64_t resource_generation)
{
    auto* control = find_ancestor_with_id(hit, "appearance_selector_back");
    if (!control) { return std::nullopt; }
    return capture_appearance_control(*control, AppearanceCatalogClickKind::back, state, target, workspace,
        module_generation, resource_generation);
}

std::optional<AppearanceCatalogClick> capture_appearance_catalog_click(Rml::Element* hit,
    const AppearanceViewState& state, ObjectWorkbenchTarget target, const WorkspaceState& workspace,
    uint64_t module_generation, uint64_t resource_generation)
{
    auto* control = find_ancestor_with_id(hit, "placeable_appearance_previous");
    auto kind = AppearanceCatalogClickKind::previous;
    if (!control) {
        control = find_ancestor_with_id(hit, "placeable_appearance_next");
        kind = AppearanceCatalogClickKind::next;
    }
    if (!control) {
        control = find_ancestor_with_id(hit, "door_appearance_previous");
        kind = AppearanceCatalogClickKind::previous;
    }
    if (!control) {
        control = find_ancestor_with_id(hit, "door_appearance_next");
        kind = AppearanceCatalogClickKind::next;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "appearance_catalog_field");
        kind = AppearanceCatalogClickKind::open;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "appearance_row");
        kind = AppearanceCatalogClickKind::select;
    }
    if (!control) { return std::nullopt; }
    return capture_appearance_control(*control, kind, state, target, workspace, module_generation, resource_generation);
}

AppearanceCatalogClickEffect apply_appearance_catalog_click(AppearanceCatalogClick& click,
    AppearanceViewState& state, ObjectWorkbenchTarget target, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context)
{
    const auto kind = std::exchange(click.kind, AppearanceCatalogClickKind::none);
    if (state.external != target.external || !editable_appearance(state, click.field) || kind == AppearanceCatalogClickKind::none || kind > AppearanceCatalogClickKind::select
        || click.field > AppearanceEditorField::tail || click.previous_field > AppearanceEditorField::tail
        || click.release_phase != ClientRmlForwardPhase::before_native || !target.matches_active_tab
        || target.object != click.object || target.surface != ObjectWorkbenchSurface::appearance
        || !active_appearances_match_tab(state, target) || !workspace.active_tab()
        || workspace.active_tab_id() != click.tab_id || context.active_tab_id != click.tab_id
        || context.workspace != &workspace || (!state.external && smalls_rmlui_host().active_object() != click.object)
        || backend.module_generation() != click.module_generation || kernel::resman().generation() != click.resource_generation
        || (!state.external && state.appearance_catalog_generation != click.module_generation) || object_mutation_state().epoch != click.mutation_epoch
        || (!state.external && !kernel::objects().valid(click.object)) || state.appearance_publication != click.publication || state.appearance_editor_field != click.previous_field
        || state.appearance_selector_open != click.selector_open || state.appearance_query != click.query
        || appearance_click_values(state, click.field) != click.source_values) { return AppearanceCatalogClickEffect::none; }
    if (kind == AppearanceCatalogClickKind::open) {
        if (click.field != AppearanceEditorField::appearance && target.object.type != ObjectType::creature) { return AppearanceCatalogClickEffect::none; }
        if (state.external && state.body_part >= 0) {
            std::string error;
            if (!publish_appearance_body_options(state, -1, {}, false, error)) { return AppearanceCatalogClickEffect::none; }
        }
        clear_color_editor(state);
        state.appearance_editor_field = click.field;
        state.appearance_selector_open = true;
        state.appearance_query.clear();
        rebuild_active_appearances(state, click.module_generation, click.object);
        state.appearance_scroll_to_selection = true;
        return AppearanceCatalogClickEffect::opened;
    }
    if (kind != AppearanceCatalogClickKind::back) {
        const bool cycle = kind == AppearanceCatalogClickKind::previous || kind == AppearanceCatalogClickKind::next;
        if (click.field != click.previous_field || click.selected < 0
            || (cycle && (target.object.type != ObjectType::placeable && target.object.type != ObjectType::door))
            || (!cycle && (!click.selector_open || !appearance_id_is_matched(state, click.selected)))
            || (cycle && (active_appearance_catalog(state).status != AppearanceCatalogStatus::ready || !find_appearance_catalog_row(active_appearance_catalog(state), click.selected)))
            || !commit_active_appearance_selection(state, backend, shell, context, click.selected)) { return AppearanceCatalogClickEffect::none; }
        // Existing cycles retain the current selector; row selection closes it.
        if (!cycle) { close_appearance_selector(state); }
    } else {
        close_appearance_selector(state);
    }
    rebuild_active_appearances(state, click.module_generation, click.object);
    return AppearanceCatalogClickEffect::refresh;
}

std::optional<AppearanceEditorField> appearance_editor_field_from_name(
    std::string_view field) noexcept
{
    if (field == "appearance") {
        return AppearanceEditorField::appearance;
    }
    if (field == "wings") {
        return AppearanceEditorField::wings;
    }
    if (field == "tail") {
        return AppearanceEditorField::tail;
    }
    return std::nullopt;
}

void append_appearance_catalog_field_markup(std::string& content_markup,
    const AppearanceViewState& state,
    AppearanceEditorField field,
    std::optional<int32_t> current)
{
    if (state.external && !editable_appearance(state, field) && field == AppearanceEditorField::appearance) {
        content_markup += read_only_note;
        if (!state.appearance_diagnostic.empty()) {
            content_markup += "<div class=\"property_tree_empty error\">" + escape_html(state.appearance_diagnostic) + "</div>";
        }
    }
    content_markup += "<div class=\"appearance_catalog_editor\"><div class=\"appearance_field_label\">";
    content_markup += appearance_editor_field_label(field);
    content_markup += "</div><div class=\"combobox_field appearance_field appearance_catalog_field\" data-field=\"";
    content_markup += appearance_editor_field_name(field);
    content_markup += !editable_appearance(state, field) ? "\" disabled=\"disabled\" title=\"Read-only server appearance\"><span class=\"combobox_value\">"
                                                         : "\"><span class=\"combobox_value\">";
    content_markup += escape_html(current
            ? appearance_editor_label(state, field, *current)
            : appearance_editor_label(state, field));
    content_markup += "</span><span class=\"combobox_arrow\">"
                      "<span class=\"combobox_arrow_indicator\"></span></span></div>";
    content_markup += "</div>";
}

void append_appearance_selector_markup(std::string& content_markup, const AppearanceViewState& state)
{
    if (!editable_appearance(state, state.appearance_editor_field)) { return; }
    const auto label = appearance_editor_field_label(state.appearance_editor_field);
    content_markup += "<div class=\"appearance_selector\">"
                      "<div class=\"appearance_selector_header\">"
                      "<button id=\"appearance_selector_back\" "
                      "class=\"appearance_selector_back panel_back_button\" title=\"Back\">"
                      "<span class=\"panel_back_icon\"><span class=\"panel_back_head\"></span>"
                      "<span class=\"panel_back_shaft\"></span></span></button>"
                      "<div class=\"appearance_selector_title\">";
    content_markup += label;
    content_markup += "</div></div><div class=\"appearance_selector_filter\">"
                      "<input id=\"appearance_search\" type=\"text\" placeholder=\"Filter ";
    content_markup += label;
    content_markup += "...\" value=\"";
    content_markup += escape_html(state.appearance_query);
    content_markup += "\" /></div><div id=\"appearance_rows\" class=\"appearance_selector_rows\">"
                      "<div class=\"property_tree_empty\">Loading options...</div></div></div>";
}

void append_sound_resource_selector_markup(
    std::string& content_markup, const AppearanceViewState& state)
{
    content_markup += "<div class=\"sound_resource_selector appearance_selector\">"
                      "<div class=\"appearance_selector_header\">"
                      "<button id=\"sound_resource_selector_back\" "
                      "class=\"appearance_selector_back panel_back_button\" title=\"Back\">"
                      "<span class=\"panel_back_icon\"><span class=\"panel_back_head\"></span>"
                      "<span class=\"panel_back_shaft\"></span></span></button>"
                      "<div class=\"appearance_selector_title\">Add Sound</div></div>"
                      "<div class=\"appearance_selector_filter\">"
                      "<input id=\"sound_catalog_search\" type=\"text\" "
                      "placeholder=\"Filter sounds...\" value=\"";
    content_markup += escape_html(state.sound_catalog_query);
    content_markup += "\" /></div><div id=\"sound_catalog_rows\" "
                      "class=\"appearance_selector_rows sound_catalog_rows\">"
                      "<div class=\"property_tree_empty\">Loading sounds...</div>"
                      "</div></div>";
}

void append_placeable_appearance_markup(
    std::string& content_markup, const AppearanceViewState& state)
{
    std::optional<AppearanceFieldValue> value;
    if (state.external) {
        if (const auto* received = received_field(state, AppearanceEditorField::appearance)) { value = *received; }
    } else if (const auto current = appearance_editor_value(state, AppearanceEditorField::appearance)) {
        const auto* row = find_appearance_catalog_row(state.placeable_appearance_catalog, *current);
        value = AppearanceFieldValue{*current, row ? row->name : "Unavailable", row ? row->model : "", "", row != nullptr};
    }

    content_markup += "<div class=\"placeable_appearance_editor active\">";
    if (!value) {
        if (state.external && !state.appearance_diagnostic.empty()) {
            content_markup += "<div class=\"property_tree_empty error\">" + escape_html(state.appearance_diagnostic) + "</div>";
        } else {
            content_markup += state.external && !state.received
                ? "<div class=\"property_tree_empty\">Loading appearance...</div>"
                : "<div class=\"property_tree_empty error\">Placeable appearance is unavailable.</div>";
        }
    } else {
        content_markup += "<div class=\"placeable_appearance_summary\">"
                          "<div class=\"placeable_appearance_row\">"
                          "<span class=\"placeable_appearance_label\">Name</span>"
                          "<span class=\"placeable_appearance_value\">";
        content_markup += escape_html(value->name.empty() ? std::string_view{"Unavailable"} : std::string_view{value->name});
        content_markup += "</span></div><div class=\"placeable_appearance_row\">"
                          "<span class=\"placeable_appearance_label\">Model</span>"
                          "<span class=\"placeable_appearance_value\">";
        content_markup += escape_html(value->model);
        content_markup += "</span></div></div>";
        if (!value->available) {
            content_markup += "<div class=\"property_tree_empty error\">"
                              "Appearance ";
            content_markup += std::to_string(value->value);
            content_markup += " is unavailable.</div>";
        }
    }
    if (!editable_appearance(state)) { content_markup += read_only_note; }
    content_markup += "<div class=\"placeable_appearance_actions\">"
                      "<button id=\"placeable_appearance_previous\" ";
    if (!editable_appearance(state) || (state.external && active_appearance_catalog(state).status != AppearanceCatalogStatus::ready)) { content_markup += "disabled=\"disabled\" "; }
    content_markup += "class=\"placeable_appearance_cycle_button\" type=\"button\" "
                      "title=\"Previous appearance\">&#x2039;</button>"
                      "<button id=\"placeable_appearance_open\" ";
    if (!editable_appearance(state)) { content_markup += "disabled=\"disabled\" "; }
    content_markup += "class=\"placeable_appearance_open appearance_catalog_field\" "
                      "data-field=\"appearance\" type=\"button\">Choose Appearance</button>"
                      "<button id=\"placeable_appearance_next\" ";
    if (!editable_appearance(state) || (state.external && active_appearance_catalog(state).status != AppearanceCatalogStatus::ready)) { content_markup += "disabled=\"disabled\" "; }
    content_markup += "class=\"placeable_appearance_cycle_button\" type=\"button\" "
                      "title=\"Next appearance\">&#x203a;</button></div></div>";
}

void append_door_appearance_markup(
    std::string& content_markup, const AppearanceViewState& state)
{
    std::optional<AppearanceFieldValue> value;
    if (state.external) {
        if (const auto* received = received_field(state, AppearanceEditorField::appearance)) { value = *received; }
    } else {
        const auto selectors = nw::toolset::door_appearance(
            nw::kernel::runtime(), state.appearance_object);
        const nw::DoorTypeInfo* door_type = nullptr;
        const nw::GenericDoorInfo* generic_door = nullptr;
        if (selectors) {
            if (selectors->appearance == 0) {
                generic_door = nw::kernel::rules().genericdoors.get(
                    nw::GenericDoor::make(selectors->generic_type));
            } else {
                door_type = nw::kernel::rules().doortypes.get(
                    nw::DoorType::make(selectors->appearance));
            }
        }
        const bool generic = selectors && selectors->appearance == 0;
        const auto model = generic && generic_door
            ? generic_door->model
            : door_type ? door_type->model
                        : nw::Resref{};
        const bool available = (generic
                                       ? generic_door && generic_door->valid()
                                       : door_type && door_type->valid())
            && nw::kernel::resman().contains(
                {model, nw::ResourceType::mdl});
        const auto name = generic && generic_door
            ? generic_door->editor_name()
            : door_type ? door_type->editor_name()
                        : nw::String{};

        if (selectors) {
            value = AppearanceFieldValue{generic ? selectors->generic_type : selectors->appearance,
                std::string{name}, std::string{model.view()}, generic ? "Generic Door" : "Tileset Door", available};
        }
    }

    content_markup += "<div class=\"door_appearance_editor active\">";
    if (!value) {
        if (state.external && !state.appearance_diagnostic.empty()) {
            content_markup += "<div class=\"property_tree_empty error\">" + escape_html(state.appearance_diagnostic) + "</div>";
        } else {
            content_markup += state.external && !state.received
                ? "<div class=\"property_tree_empty\">Loading appearance...</div>"
                : "<div class=\"property_tree_empty error\">Door appearance is unavailable.</div>";
        }
    } else {
        content_markup += "<div class=\"door_appearance_summary\">"
                          "<div class=\"door_appearance_row\"><span "
                          "class=\"door_appearance_label\">Source</span><span "
                          "class=\"door_appearance_value\">";
        content_markup += escape_html(value->source);
        content_markup += "</span></div><div class=\"door_appearance_row\"><span "
                          "class=\"door_appearance_label\">Name</span><span "
                          "class=\"door_appearance_value\">";
        content_markup += escape_html(value->name);
        content_markup += "</span></div><div class=\"door_appearance_row\"><span "
                          "class=\"door_appearance_label\">Model</span><span "
                          "class=\"door_appearance_value\">";
        content_markup += escape_html(value->model);
        content_markup += "</span></div></div>";
        if (!value->available) {
            content_markup += "<div class=\"property_tree_empty error\">"
                              "Selected Door appearance is unavailable.</div>";
        }
    }
    if (!editable_appearance(state)) { content_markup += read_only_note; }
    content_markup += "<div class=\"door_appearance_actions\">"
                      "<button id=\"door_appearance_previous\" ";
    if (!editable_appearance(state) || (state.external && active_appearance_catalog(state).status != AppearanceCatalogStatus::ready)) { content_markup += "disabled=\"disabled\" "; }
    content_markup += "class=\"door_appearance_cycle_button\" type=\"button\" "
                      "title=\"Previous appearance\">&#x2039;</button>"
                      "<button id=\"door_appearance_open\" ";
    if (!editable_appearance(state)) { content_markup += "disabled=\"disabled\" "; }
    content_markup += "class=\"door_appearance_open appearance_catalog_field\" "
                      "data-field=\"appearance\" type=\"button\">Choose Appearance</button>"
                      "<button id=\"door_appearance_next\" ";
    if (!editable_appearance(state) || (state.external && active_appearance_catalog(state).status != AppearanceCatalogStatus::ready)) { content_markup += "disabled=\"disabled\" "; }
    content_markup += "class=\"door_appearance_cycle_button\" type=\"button\" "
                      "title=\"Next appearance\">&#x203a;</button></div></div>";
}

void append_creature_accessories_markup(
    std::string& content_markup, const AppearanceViewState& state, ObjectWorkbenchTarget target)
{
    std::vector<int32_t> values;
    if (state.external) {
        const auto* wings = received_field(state, AppearanceEditorField::wings);
        const auto* tail = received_field(state, AppearanceEditorField::tail);
        if (wings && tail) { values = {wings->value, tail->value}; }
    } else if (!target.external) {
        values = editable_creature_accessories(kernel::runtime(), target.object);
    }
    if (values.size() != 2) {
        return;
    }

    content_markup += "<div class=\"creature_accessory_editor\"><div class=\"creature_accessory_title\">Accessories</div>";
    append_appearance_catalog_field_markup(
        content_markup, state, AppearanceEditorField::wings, values[0]);
    append_appearance_catalog_field_markup(
        content_markup, state, AppearanceEditorField::tail, values[1]);
    content_markup += "</div>";
}

void append_creature_colors_markup(std::string& content_markup, const AppearanceViewState& state, ObjectWorkbenchTarget target)
{
    const auto append_rows = [&](const auto& rows) {
        if (rows.empty()) {
            return;
        }
        for (const auto& row : rows) {
            if (creature_color_palette_asset(row.palette).empty()
                || row.value < 0
                || row.value >= kPltPaletteColumns * kPltPaletteRows) {
                return;
            }
        }

        content_markup += "<div class=\"creature_color_editor\"><div class=\"creature_color_title\">Colors</div>";
        content_markup += "<div class=\"creature_color_fields\">";
        for (const auto& row : rows) {
            const auto asset = creature_color_palette_asset(row.palette);
            const int source_x = (row.value % kPltPaletteColumns) * 32;
            const int source_y = (row.value / kPltPaletteColumns) * 32;
            content_markup += "<div class=\"creature_color_field\" data-color=\"";
            content_markup += std::to_string(row.color);
            content_markup += !editable_colors(state) ? "\" disabled=\"disabled\" title=\"Read-only server appearance\"><img class=\"creature_color_swatch\" src=\""
                                                      : "\"><img class=\"creature_color_swatch\" src=\"";
            content_markup += asset;
            content_markup += "\" rect=\"";
            content_markup += std::to_string(source_x);
            content_markup += " ";
            content_markup += std::to_string(source_y);
            content_markup += " 32 32\"/><span>";
            content_markup += escape_html(row.label);
            content_markup += "</span></div>";
        }
        content_markup += "</div></div>";
    };
    if (state.external) {
        if (state.received) { append_rows(state.received->colors); }
    } else if (!target.external) {
        append_rows(creature_color_editor_rows(kernel::runtime(), target.object));
    }
}

void append_creature_color_selector_markup(std::string& content_markup, const AppearanceViewState& state, ObjectWorkbenchTarget target)
{
    if (!active_color_editor_matches_tab(state, target)) {
        return;
    }

    const auto rows = color_editor_rows(state, state.color_editor_object);
    const auto selected = std::ranges::find(rows, state.color_editor_channel,
        &nw::toolset::CreatureColorEditorRow::color);
    if (selected == rows.end() || selected->value < 0
        || selected->value >= kPltPaletteColumns * kPltPaletteRows) {
        return;
    }
    const auto asset = creature_color_palette_asset(selected->palette);
    if (asset.empty()) {
        return;
    }

    content_markup += "<div id=\"creature_color_selector\" "
                      "class=\"appearance_selector creature_color_selector\">"
                      "<div class=\"appearance_selector_header\">"
                      "<button id=\"creature_color_selector_close\" "
                      "class=\"appearance_selector_back panel_back_button\" title=\"Back\">"
                      "<span class=\"panel_back_icon\"><span class=\"panel_back_head\"></span>"
                      "<span class=\"panel_back_shaft\"></span></span></button>"
                      "<div class=\"appearance_selector_title\">Colors</div></div>"
                      "<div class=\"creature_color_channels\">";
    for (const auto& row : rows) {
        content_markup += "<div class=\"creature_color_channel";
        if (row.color == selected->color) {
            content_markup += " active";
        }
        content_markup += "\" data-color=\"";
        content_markup += std::to_string(row.color);
        content_markup += "\">";
        content_markup += escape_html(row.label);
        content_markup += "</div>";
    }
    content_markup += "</div><div class=\"creature_color_palette_body\">"
                      "<div id=\"creature_color_palette\" class=\"creature_color_palette\" data-color=\"";
    content_markup += std::to_string(selected->color);
    content_markup += "\"><img src=\"";
    content_markup += asset;
    content_markup += "\"/><div class=\"creature_color_selection\" style=\"left:";
    content_markup += std::to_string(
        (selected->value % kPltPaletteColumns) * kPltPaletteCellPx);
    content_markup += "dp;top:";
    content_markup += std::to_string(
        (selected->value / kPltPaletteColumns) * kPltPaletteCellPx);
    content_markup += "dp\"></div></div></div></div>";
}

bool commit_active_appearance_selection(AppearanceViewState& state, ToolsetBackend& backend, ShellController& shell, const CommandContext& context, int32_t value)
{
    if (!editable_appearance(state, state.appearance_editor_field)) { return false; }
    const std::string selected = std::to_string(value);
    nw::toolset::CommandResult result;
    if (state.appearance_editor_field == AppearanceEditorField::appearance) {
        if (state.appearance_object.type == nw::ObjectType::door) {
            result = backend.execute_command(
                "object.door.set_appearance",
                {std::string_view{"0"}, std::string_view{selected}},
                context);
        } else {
            result = backend.execute_command(
                "object.set_appearance",
                {std::string_view{selected}},
                context);
        }
    } else {
        const std::string_view accessory = appearance_editor_field_name(
            state.appearance_editor_field);
        result = backend.execute_command(
            "object.creature.set_accessory",
            {accessory, std::string_view{selected}},
            context);
    }
    append_command_results(shell, {&result, 1});
    return result.ok() || (state.external && result.status == CommandStatus::pending);
}

bool cycle_active_appearance(AppearanceViewState& state, ObjectWorkbenchTarget target, ToolsetBackend& backend, ShellController& shell, const CommandContext& context, int direction)
{
    if (state.external != target.external || !editable_appearance(state) || direction == 0 || !active_appearances_match_tab(state, target)
        || (state.appearance_object.type != nw::ObjectType::placeable
            && state.appearance_object.type != nw::ObjectType::door)) {
        return false;
    }

    const auto& catalog = active_appearance_catalog(state);
    if (catalog.status != nw::toolset::AppearanceCatalogStatus::ready
        || catalog.rows.empty()) {
        return false;
    }
    const auto current = appearance_editor_value(
        state, AppearanceEditorField::appearance);
    const auto& rows = catalog.rows;
    auto selected = current
        ? std::ranges::find(rows, *current,
              &nw::toolset::AppearanceCatalogRow::id)
        : rows.end();
    size_t next = direction < 0 ? rows.size() - 1 : 0;
    if (selected != rows.end()) {
        const size_t index = static_cast<size_t>(selected - rows.begin());
        next = direction < 0
            ? (index == 0 ? rows.size() - 1 : index - 1)
            : (index + 1 == rows.size() ? 0 : index + 1);
    }
    return commit_active_appearance_selection(state, backend, shell, context, rows[next].id);
}

bool commit_active_color_selection(AppearanceViewState& state, ObjectWorkbenchTarget target, ToolsetBackend& backend, ShellController& shell, const CommandContext& context, int32_t value)
{
    if (!active_color_editor_matches_tab(state, target)) {
        return false;
    }

    const std::string color = std::to_string(state.color_editor_channel);
    const std::string selected = std::to_string(value);
    const auto result = backend.execute_command(
        "object.creature.set_color",
        {std::string_view{color}, std::string_view{selected}},
        context);
    append_command_results(shell, {&result, 1});
    return result.ok() || (state.external && result.status == CommandStatus::pending);
}

bool update_appearance_preview_rows(nw::ObjectHandle object, bool equipment_visible)
{
    if (object.type != nw::ObjectType::creature || !nw::kernel::objects().valid(object)) {
        return false;
    }

    auto& runtime = nw::kernel::runtime();
    auto object_value = nw::smalls::Value::make_object(object);
    object_value.type_id = runtime.object_subtype_for_tag(object.type);
    const auto result = runtime.execute_script("nwn1.creature", "update_appearance_preview",
        {object_value, nw::smalls::Value::make_bool(equipment_visible)});
    return result.ok() && result.value.type_id == runtime.bool_type() && result.value.data.bval;
}

bool close_appearance_selector_for_escape(AppearanceViewState& state, ObjectWorkbenchTarget target,
    uint64_t module_generation)
{
    if (state.color_editor_channel >= 0) {
        clear_color_editor(state);
        return true;
    }
    if (state.appearance_selector_open) {
        close_appearance_selector(state);
        rebuild_active_appearances(state, module_generation, target.object);
        return true;
    }
    if (state.sound_resource_selector_open) {
        close_sound_resource_selector(state);
        return true;
    }
    return false;
}

AppearanceSelectorKeyEffect handle_appearance_selector_key(const SDL_KeyboardEvent& key,
    Rml::Context* context, Rml::ElementDocument* doc, AppearanceViewState& state,
    ObjectWorkbenchTarget target, uint64_t resource_generation, ToolsetBackend& backend,
    ShellController& shell, const CommandContext& command)
{
    if (state.external != target.external || (state.external && !editable_appearance(state, state.appearance_editor_field))) { return AppearanceSelectorKeyEffect::none; }
    const bool appearance_search_focused = target.surface == ObjectWorkbenchSurface::appearance
        && state.appearance_selector_open
        && focused_element_has_id(context, "appearance_search")
        && !(key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI));
    if (appearance_search_focused
        && (key.key == SDLK_UP || key.key == SDLK_DOWN)) {
        const int selected = state.appearance_list.move_selection(
            key.key == SDLK_UP ? -1 : 1);
        const int scroll_top = state.appearance_list.scroll_top_for_index(selected);
        state.appearance_list.set_scroll_top(scroll_top);
        if (auto* list = find_el(doc, "appearance_rows")) {
            list->SetScrollTop(static_cast<float>(scroll_top) * Rml::ElementUtilities::GetDensityIndependentPixelRatio(list));
        }
        state.appearance_rendered = false;
        sync_appearance_window(doc, state, target, true);
        return AppearanceSelectorKeyEffect::handled;
    }
    if (!key.repeat && appearance_search_focused
        && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER)) {
        const int selected = state.appearance_list.selected();
        const auto& catalog = active_appearance_catalog(state);
        if (selected >= 0
            && static_cast<size_t>(selected) < state.appearance_matches.size()) {
            const uint32_t row_index = state.appearance_matches[static_cast<size_t>(selected)];
            if (row_index < catalog.rows.size()) {
                if (commit_active_appearance_selection(
                        state, backend, shell, command, catalog.rows[row_index].id)) {
                    close_appearance_selector(state);
                    rebuild_active_appearances(state, backend.module_generation(), target.object);
                    return AppearanceSelectorKeyEffect::content_changed;
                }
            }
        }
        return AppearanceSelectorKeyEffect::handled;
    }

    const bool sound_catalog_search_focused
        = active_sound_resource_selector_matches_tab(state, target)
        && focused_element_has_id(context, "sound_catalog_search")
        && !(key.mod
            & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI));
    if (sound_catalog_search_focused
        && (key.key == SDLK_UP
            || key.key == SDLK_DOWN)) {
        const int selected = state.sound_catalog_list.move_selection(
            key.key == SDLK_UP ? -1 : 1);
        const int scroll_top
            = state.sound_catalog_list.scroll_top_for_index(selected);
        state.sound_catalog_list.set_scroll_top(scroll_top);
        if (auto* list = find_el(doc, "sound_catalog_rows")) {
            list->SetScrollTop(static_cast<float>(scroll_top) * Rml::ElementUtilities::GetDensityIndependentPixelRatio(list));
        }
        state.sound_catalog_rendered = false;
        sync_sound_catalog_window(doc, state, target, resource_generation, true);
        return AppearanceSelectorKeyEffect::handled;
    }
    if (!key.repeat && sound_catalog_search_focused
        && (key.key == SDLK_RETURN
            || key.key == SDLK_KP_ENTER)) {
        const int selected = state.sound_catalog_list.selected();
        if (selected >= 0
            && static_cast<size_t>(selected)
                < state.sound_catalog_matches.size()) {
            const uint32_t row_index
                = state.sound_catalog_matches[static_cast<size_t>(selected)];
            if (commit_sound_catalog_selection(state, target, backend, shell, command, row_index)) {
                close_sound_resource_selector(state);
                return AppearanceSelectorKeyEffect::content_changed;
            }
        }
        return AppearanceSelectorKeyEffect::handled;
    }

    return AppearanceSelectorKeyEffect::none;
}

} // namespace nw::toolset
