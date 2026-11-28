#include "creature_workbench_view.hpp"
#include "client_edit_trace.hpp"
#include "client_input.hpp"
#include "command_view.hpp"
#include "shell_controller.hpp"
#include "smalls_rmlui.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/smalls/runtime.hpp>

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

namespace nw::toolset {
namespace {
constexpr int kCreatureFeatRowHeightDp = 30;
constexpr int kCreatureFeatOverscanRows = 8;
constexpr int kCreatureSpellRowHeightDp = 30;
constexpr int kCreatureSpellOverscanRows = 8;
bool matches_class_presentation(const CreatureClassPresentationSnapshot& snapshot, ObjectWorkbenchTarget target)
{
    return target.matches_active_tab && snapshot.object == target.object && snapshot.status == ObjectDetailsStatus::ready;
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

std::optional<int32_t> control_integer(Rml::Element* element, const char* attribute)
{
    const auto text = element->GetAttribute<Rml::String>(attribute, "");
    int32_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) { return std::nullopt; }
    return value;
}

class CreatureFeatListAdapter final : public nw::toolset::VirtualListAdapter {
public:
    explicit CreatureFeatListAdapter(const nw::toolset::CreatureFeatViewSnapshot& snapshot)
        : snapshot_{snapshot}
    {
    }

    [[nodiscard]] int size() const override
    {
        return static_cast<int>(snapshot_.rows.size());
    }

    [[nodiscard]] int row_key(int index) const override
    {
        return static_cast<int>(snapshot_.rows[static_cast<size_t>(index)].feat_id);
    }

    [[nodiscard]] std::string_view row_extra_classes() const override
    {
        return "creature_feat_row";
    }

    [[nodiscard]] std::string render_row_inner(int index, bool /*selected*/) const override
    {
        if (index < 0 || static_cast<size_t>(index) >= snapshot_.rows.size()) {
            return {};
        }

        const auto& row = snapshot_.rows[static_cast<size_t>(index)];
        std::string markup;
        markup.reserve(160);
        markup += "<div class=\"creature_feat_cells";
        if (row.assigned) {
            markup += " assigned";
        }
        markup += "\"><span class=\"creature_feat_name\">";
        markup += escape_html(snapshot_.text_view(row.name));
        markup += "</span></div>";
        return markup;
    }

private:
    const nw::toolset::CreatureFeatViewSnapshot& snapshot_;
};

class CreatureSpellListAdapter final : public nw::toolset::VirtualListAdapter {
public:
    CreatureSpellListAdapter(const nw::toolset::CreatureSpellViewSnapshot& snapshot,
        const std::vector<uint32_t>& matches)
        : snapshot_{snapshot}
        , matches_{matches}
    {
    }

    [[nodiscard]] int size() const override
    {
        return static_cast<int>(matches_.size());
    }

    [[nodiscard]] int row_key(int index) const override
    {
        const auto row_index = matches_[static_cast<size_t>(index)];
        return snapshot_.rows[row_index].spell_id;
    }

    [[nodiscard]] std::string_view row_extra_classes() const override
    {
        return "creature_spell_row";
    }

    [[nodiscard]] std::string render_row_inner(int index, bool /*selected*/) const override
    {
        if (index < 0 || static_cast<size_t>(index) >= matches_.size()) {
            return {};
        }
        const auto row_index = matches_[static_cast<size_t>(index)];
        if (row_index >= snapshot_.rows.size()) {
            return {};
        }

        const auto& row = snapshot_.rows[row_index];
        std::string markup;
        markup.reserve(320);
        markup += "<div class=\"creature_spell_cells";
        if (snapshot_.memorizes ? row.uses > 0 : row.known) {
            markup += " assigned";
        }
        markup += "\"><span class=\"creature_spell_name\">";
        markup += escape_html(snapshot_.text_view(row.name));
        markup += "</span><span class=\"creature_spell_level\">";
        markup += std::to_string(row.level);
        markup += "</span>";
        if (snapshot_.memorizes) {
            markup += "<span class=\"quantity_stepper\"><button type=\"button\" "
                      "class=\"creature_spell_decrement\" data-spell=\"";
            markup += std::to_string(row.spell_id);
            markup += "\"";
            if ((snapshot_.read_only && !snapshot_.prepared_editable) || row.uses == 0) {
                markup += " disabled";
            }
            markup += ">-</button><span>";
            markup += std::to_string(row.uses);
            markup += "</span><button type=\"button\" class=\"creature_spell_increment\" "
                      "data-spell=\"";
            markup += std::to_string(row.spell_id);
            markup += (snapshot_.read_only && !snapshot_.prepared_editable) ? "\" disabled>+</button></span>" : "\">+</button></span>";
        } else {
            markup += "<span class=\"creature_spell_known\">";
            if (row.known) {
                markup += "Known";
            }
            markup += "</span>";
        }
        markup += "</div>";
        return markup;
    }

private:
    const nw::toolset::CreatureSpellViewSnapshot& snapshot_;
    const std::vector<uint32_t>& matches_;
};

void invalidate_creature_feat_render(CreatureWorkbenchViewState& state)
{
    configure_creature_feat_list(state);
    state.creature_feat_list.set_total_rows(static_cast<int>(state.creature_feats.rows.size()));
    state.creature_feat_rendered = false;
}

std::string creature_spell_choice_label(
    const nw::toolset::CreatureSpellViewSnapshot& snapshot,
    const std::vector<nw::toolset::CreatureSpellChoice>& choices,
    int32_t selected,
    std::string_view fallback)
{
    const auto choice = std::ranges::find(
        choices, selected, &nw::toolset::CreatureSpellChoice::value);
    if (choice == choices.end()) {
        return std::string{fallback};
    }
    return std::string{snapshot.text_view(choice->name)};
}

void append_creature_spell_filter_field(std::string& markup,
    const CreatureWorkbenchViewState& state,
    CreatureSpellFilterField field,
    std::string_view name,
    std::string_view value)
{
    const bool active = state.creature_spell_filter_field == field
        && state.creature_spell_combobox.is_active();
    markup += "<label><span>";
    markup += name;
    markup += "</span><div";
    if (active) {
        markup += " id=\"active_creature_spell_filter_field\" tabindex=\"0\"";
    }
    markup += " class=\"combobox_field creature_spell_filter_field";
    if (active && state.creature_spell_combobox.popup_visible()) {
        markup += " open";
    }
    markup += "\" data-filter=\"";
    if (field == CreatureSpellFilterField::class_) {
        markup += "class";
    } else if (field == CreatureSpellFilterField::level) {
        markup += "level";
    } else {
        markup += "metamagic";
    }
    markup += "\"><span class=\"combobox_value creature_spell_filter_value\">";
    markup += escape_html(value);
    markup += "</span><span class=\"combobox_arrow\">"
              "<span class=\"combobox_arrow_indicator\"></span></span>"
              "</div></label>";
}

} // namespace

void configure_creature_feat_list(CreatureWorkbenchViewState& state)
{
    if (state.creature_feat_list_configured) {
        return;
    }
    state.creature_feat_list.set_row_height(kCreatureFeatRowHeightDp);
    state.creature_feat_list.set_overscan(kCreatureFeatOverscanRows);
    state.creature_feat_list_configured = true;
}

void configure_creature_spell_list(CreatureWorkbenchViewState& state)
{
    if (state.creature_spell_list_configured) {
        return;
    }
    state.creature_spell_list.set_row_height(kCreatureSpellRowHeightDp);
    state.creature_spell_list.set_overscan(kCreatureSpellOverscanRows);
    state.creature_spell_list_configured = true;
}

bool active_creature_feats_match_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    return target.matches_active_tab
        && state.creature_feats.object == target.object
        && state.creature_feats.status == nw::toolset::CreatureFeatViewStatus::ready;
}

bool active_creature_feat_object_matches_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    return target.matches_active_tab
        && state.creature_feats.object == target.object
        && state.creature_feats.object.type == nw::ObjectType::creature;
}

void rebuild_active_creature_feats(CreatureWorkbenchViewState& state, nw::ObjectHandle object)
{
    if (state.creature_feats.read_only) { return; }
    const ScopedClientEditPhase trace{ClientEditPhase::feats};
    nw::toolset::build_creature_feat_rows(
        nw::kernel::runtime(), object, state.creature_feat_query, state.creature_feats);
    ++state.creature_feat_generation;
    invalidate_creature_feat_render(state);
}

void publish_creature_feats(CreatureWorkbenchViewState& state, CreatureFeatViewSnapshot snapshot)
{
    state.creature_feat_baseline.reset();
    state.creature_feats = std::move(snapshot);
    ++state.creature_feat_generation;
    invalidate_creature_feat_render(state);
}

void clear_active_creature_feats(CreatureWorkbenchViewState& state)
{
    ++state.creature_feat_generation;
    state.creature_feat_baseline.reset();
    state.creature_feats = {};
    configure_creature_feat_list(state);
    state.creature_feat_list.set_total_rows(0);
    state.creature_feat_list.set_scroll_top(0);
    state.creature_feat_rendered = false;
}

bool sync_creature_feat_window(Rml::ElementDocument* doc, CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, bool force)
{
    auto* list = find_el(doc, "creature_feat_rows");
    if (!list) {
        return false;
    }

    configure_creature_feat_list(state);
    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const int viewport_height = std::max(1,
        static_cast<int>(std::lround(std::max(list->GetClientHeight(), list->GetOffsetHeight()) / scale)));
    const int scroll_top = std::max(0, static_cast<int>(std::lround(list->GetScrollTop() / scale)));
    state.creature_feat_list.set_viewport_height(viewport_height);
    state.creature_feat_list.set_scroll_top(scroll_top);
    const auto range = state.creature_feat_list.compute_range();
    const int row_count = static_cast<int>(state.creature_feats.rows.size());
    if (!force && state.creature_feat_rendered
        && row_count == state.rendered_creature_feat_row_count
        && range.start == state.rendered_creature_feat_range.start
        && range.end == state.rendered_creature_feat_range.end) {
        return false;
    }

    std::string markup;
    if (active_creature_feat_object_matches_tab(state, target)
        && state.creature_feats.status != nw::toolset::CreatureFeatViewStatus::ready) {
        markup = "<div class=\"property_tree_empty error\">";
        markup += escape_html(state.creature_feats.diagnostic.empty()
                ? std::string_view{"Creature feat data is unavailable."}
                : std::string_view{state.creature_feats.diagnostic});
        markup += "</div>";
    } else if (!active_creature_feats_match_tab(state, target)) {
        markup = "<div class=\"property_tree_empty\">Waiting for a live Creature.</div>";
    } else if (state.creature_feats.rows.empty()) {
        markup = "<div class=\"property_tree_empty\">No feats match this filter.</div>";
    } else {
        markup = nw::toolset::render_virtual_list(
            state.creature_feat_list, CreatureFeatListAdapter{state.creature_feats});
    }

    if (state.creature_feats.read_only && !state.creature_feat_baseline && active_creature_feats_match_tab(state, target)) {
        list->SetAttribute("title", state.creature_feats.diagnostic.empty() ? std::string{"Read-only inspection"} : state.creature_feats.diagnostic);
    } else {
        list->RemoveAttribute("title");
    }
    list->SetInnerRML(markup);
    list->SetScrollTop(static_cast<float>(scroll_top) * scale);
    if (auto* count = find_el(doc, "creature_feat_count")) {
        count->SetInnerRML(active_creature_feats_match_tab(state, target)
                ? std::to_string(state.creature_feats.rows.size())
                : std::string{"0"});
    }
    state.rendered_creature_feat_range = range;
    state.rendered_creature_feat_row_count = row_count;
    state.creature_feat_rendered = true;
    return true;
}

bool active_creature_spells_match_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    return target.matches_active_tab
        && state.creature_spells.object == target.object
        && state.creature_spells.status == nw::toolset::CreatureSpellViewStatus::ready;
}

bool active_creature_spell_object_matches_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    return target.matches_active_tab
        && state.creature_spells.object == target.object
        && state.creature_spells.object.type == nw::ObjectType::creature;
}

bool active_creature_spell_filter_matches_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    return active_creature_spells_match_tab(state, target)
        && target.surface == ObjectWorkbenchSurface::spells
        && state.creature_spell_filter_field != CreatureSpellFilterField::none
        && state.creature_spell_combobox.is_active();
}

void clear_creature_spell_filter(CreatureWorkbenchViewState& state)
{
    state.creature_spell_combobox.close();
    state.creature_spell_filter_field = CreatureSpellFilterField::none;
    state.creature_spell_popup_placement.reset();
}

void filter_active_creature_spells(CreatureWorkbenchViewState& state)
{
    nw::toolset::filter_creature_spell_rows(state.creature_spells,
        state.creature_spell_query,
        state.creature_spell_level,
        state.creature_spell_matches);
    configure_creature_spell_list(state);
    state.creature_spell_list.set_total_rows(
        static_cast<int>(state.creature_spell_matches.size()));
    state.creature_spell_rendered = false;
}

void rebuild_active_creature_spells(CreatureWorkbenchViewState& state,
    nw::ObjectHandle object,
    int32_t selected_class,
    int32_t selected_metamagic)
{
    if (state.creature_spells.read_only) { return; }
    const ScopedClientEditPhase trace{ClientEditPhase::spells};
    CreatureSpellViewSnapshot snapshot;
    nw::toolset::build_creature_spell_rows(nw::kernel::runtime(),
        object,
        selected_class,
        selected_metamagic,
        snapshot);
    publish_creature_spells(state, std::move(snapshot));
}

void publish_creature_spells(CreatureWorkbenchViewState& state, CreatureSpellViewSnapshot snapshot)
{
    clear_creature_spell_filter(state);
    state.creature_spells = std::move(snapshot);
    ++state.creature_spell_generation;
    state.creature_spell_selection.reset();
    filter_active_creature_spells(state);
}

void clear_active_creature_spells(CreatureWorkbenchViewState& state)
{
    clear_creature_spell_filter(state);
    ++state.creature_spell_generation;
    state.creature_spell_selection.reset();
    state.creature_spells = {};
    state.creature_spell_matches.clear();
    configure_creature_spell_list(state);
    state.creature_spell_list.set_total_rows(0);
    state.creature_spell_list.set_scroll_top(0);
    state.creature_spell_rendered = false;
}

std::optional<CreatureSpellFilterField> creature_spell_filter_field_from_name(
    std::string_view value) noexcept
{
    if (value == "class") {
        return CreatureSpellFilterField::class_;
    }
    if (value == "level") {
        return CreatureSpellFilterField::level;
    }
    if (value == "metamagic") {
        return CreatureSpellFilterField::metamagic;
    }
    return std::nullopt;
}

bool open_creature_spell_filter(CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, CreatureSpellFilterField field)
{
    if (!active_creature_spells_match_tab(state, target)
        || field == CreatureSpellFilterField::none) {
        clear_creature_spell_filter(state);
        return false;
    }

    std::vector<nw::toolset::VirtualComboBoxItem> options;
    int32_t selected = -1;
    if (field == CreatureSpellFilterField::class_) {
        options.reserve(state.creature_spells.classes.size());
        for (const auto& choice : state.creature_spells.classes) {
            options.push_back({
                .key = choice.value,
                .label = std::string{state.creature_spells.text_view(choice.name)},
            });
        }
        selected = state.creature_spells.selected_class;
    } else if (field == CreatureSpellFilterField::level) {
        options.reserve(11);
        options.push_back({.key = -1, .label = "All"});
        for (int32_t level = 0; level <= 9; ++level) {
            options.push_back({.key = level, .label = std::to_string(level)});
        }
        selected = state.creature_spell_level;
    } else {
        options.reserve(state.creature_spells.metamagic.size());
        for (const auto& choice : state.creature_spells.metamagic) {
            options.push_back({
                .key = choice.value,
                .label = std::string{state.creature_spells.text_view(choice.name)},
            });
        }
        selected = state.creature_spells.selected_metamagic;
    }

    if (!state.creature_spell_combobox.open(std::move(options), selected)) {
        clear_creature_spell_filter(state);
        return false;
    }
    state.creature_spell_filter_field = field;
    state.creature_spell_popup_placement.reset();
    return true;
}

bool commit_creature_spell_filter(CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, int32_t value)
{
    if (!active_creature_spell_filter_matches_tab(state, target)) {
        return false;
    }

    const auto selection = state.creature_spell_selection.value_or(
        CreatureSpellSelection{state.creature_spells.selected_class, state.creature_spells.selected_metamagic});
    int32_t selected_class = selection.class_id;
    int32_t selected_metamagic = selection.modifier;
    if (state.creature_spell_filter_field == CreatureSpellFilterField::class_) {
        const auto choice = std::ranges::find(
            state.creature_spells.classes, value, &nw::toolset::CreatureSpellChoice::value);
        if (choice == state.creature_spells.classes.end()) {
            return false;
        }
        selected_class = value;
    } else if (state.creature_spell_filter_field == CreatureSpellFilterField::level) {
        if (value < -1 || value > 9) {
            return false;
        }
        state.creature_spell_level = value;
    } else {
        const auto choice = std::ranges::find(
            state.creature_spells.metamagic, value, &nw::toolset::CreatureSpellChoice::value);
        if (choice == state.creature_spells.metamagic.end()) {
            return false;
        }
        selected_metamagic = value;
    }

    if (state.creature_spell_filter_field == CreatureSpellFilterField::level) {
        filter_active_creature_spells(state);
    } else if (state.creature_spells.read_only) {
        state.creature_spell_selection = CreatureSpellSelection{selected_class, selected_metamagic};
    } else {
        rebuild_active_creature_spells(state,
            state.creature_spells.object,
            selected_class,
            selected_metamagic);
    }
    state.creature_spell_list.set_scroll_top(0);
    clear_creature_spell_filter(state);
    return true;
}

CreatureSpellFilterKeyStep begin_creature_spell_filter_key(const SDL_KeyboardEvent& key,
    Rml::Context* context, CreatureWorkbenchViewState& state,
    ObjectWorkbenchTarget target, bool palette_visible)
{
    if (key.type != SDL_EVENT_KEY_DOWN || palette_visible
        || !active_creature_spell_filter_matches_tab(state, target)
        || !focused_element_has_id(context, "active_creature_spell_filter_field")
        || (key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        return {};
    }
    if (key.key == SDLK_UP || key.key == SDLK_DOWN) {
        const bool show = !state.creature_spell_combobox.popup_visible();
        if (show) { (void)state.creature_spell_combobox.show_popup(); }
        return {key.key == SDLK_UP ? CreatureSpellFilterKeyKind::move_up : CreatureSpellFilterKeyKind::move_down, show};
    }
    if (!key.repeat && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER)) {
        if (!state.creature_spell_combobox.popup_visible()) {
            (void)state.creature_spell_combobox.show_popup();
            return {CreatureSpellFilterKeyKind::sync_filter, true};
        }
        if (const auto selected = state.creature_spell_combobox.selected_key();
            selected && commit_creature_spell_filter(state, target, *selected)) {
            return {CreatureSpellFilterKeyKind::sync_spells, true};
        }
        return {CreatureSpellFilterKeyKind::handled};
    }
    return {};
}

void finish_creature_spell_filter_key(CreatureSpellFilterKeyStep& step,
    Rml::ElementDocument* doc, CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    const auto kind = std::exchange(step, {}).kind;
    switch (kind) {
    case CreatureSpellFilterKeyKind::move_up:
    case CreatureSpellFilterKeyKind::move_down:
        (void)state.creature_spell_combobox.move_selection(kind == CreatureSpellFilterKeyKind::move_up ? -1 : 1);
        (void)sync_creature_spell_filter_window(doc, state, target, true);
        break;
    case CreatureSpellFilterKeyKind::sync_filter:
        (void)sync_creature_spell_filter_window(doc, state, target, true);
        break;
    case CreatureSpellFilterKeyKind::sync_spells:
        (void)sync_creature_spell_window(doc, state, target, true);
        break;
    case CreatureSpellFilterKeyKind::none:
    case CreatureSpellFilterKeyKind::handled:
    default:
        break;
    }
}

bool sync_creature_spell_window(Rml::ElementDocument* doc, CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, bool force)
{
    auto* list = find_el(doc, "creature_spell_rows");
    if (!list) {
        return false;
    }

    configure_creature_spell_list(state);
    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const int viewport_height = std::max(1,
        static_cast<int>(std::lround(std::max(list->GetClientHeight(), list->GetOffsetHeight()) / scale)));
    const int scroll_top = std::max(0, static_cast<int>(std::lround(list->GetScrollTop() / scale)));
    state.creature_spell_list.set_viewport_height(viewport_height);
    state.creature_spell_list.set_scroll_top(scroll_top);
    const auto range = state.creature_spell_list.compute_range();
    const int row_count = static_cast<int>(state.creature_spell_matches.size());
    if (!force && state.creature_spell_rendered
        && row_count == state.rendered_creature_spell_row_count
        && range.start == state.rendered_creature_spell_range.start
        && range.end == state.rendered_creature_spell_range.end) {
        return false;
    }

    std::string markup;
    if (active_creature_spell_object_matches_tab(state, target)
        && state.creature_spells.status != nw::toolset::CreatureSpellViewStatus::ready) {
        markup = "<div class=\"property_tree_empty error\">";
        markup += escape_html(state.creature_spells.diagnostic.empty()
                ? std::string_view{"Creature spell data is unavailable."}
                : std::string_view{state.creature_spells.diagnostic});
        markup += "</div>";
    } else if (!active_creature_spells_match_tab(state, target)) {
        markup = "<div class=\"property_tree_empty\">Waiting for a live Creature.</div>";
    } else if (state.creature_spells.classes.empty()) {
        markup = "<div class=\"property_tree_empty\">";
        markup += escape_html(state.creature_spells.diagnostic.empty()
                ? std::string_view{"Creature has no spellcasting classes."}
                : std::string_view{state.creature_spells.diagnostic});
        markup += "</div>";
    } else if (state.creature_spells.rows.empty()) {
        markup = "<div class=\"property_tree_empty\">Selected class has no configured spells.</div>";
    } else if (state.creature_spell_matches.empty()) {
        markup = "<div class=\"property_tree_empty\">No spells match this filter.</div>";
    } else {
        markup = nw::toolset::render_virtual_list(state.creature_spell_list,
            CreatureSpellListAdapter{state.creature_spells, state.creature_spell_matches});
    }

    if (state.creature_spells.read_only && (state.creature_spells.memorizes ? !state.creature_spells.prepared_editable : !state.creature_spells.known_editable) && active_creature_spells_match_tab(state, target)) {
        list->SetAttribute("title", "Read-only inspection");
    } else {
        list->RemoveAttribute("title");
    }
    list->SetInnerRML(markup);
    list->SetScrollTop(static_cast<float>(scroll_top) * scale);
    if (auto* count = find_el(doc, "creature_spell_count")) {
        count->SetInnerRML(active_creature_spells_match_tab(state, target)
                ? std::to_string(state.creature_spell_matches.size())
                : std::string{"0"});
    }
    if (auto* value_header = find_el(doc, "creature_spell_value_header")) {
        value_header->SetInnerRML(state.creature_spells.memorizes ? "Uses" : "Known");
    }
    state.rendered_creature_spell_range = range;
    state.rendered_creature_spell_row_count = row_count;
    state.creature_spell_rendered = true;
    return true;
}

bool sync_creature_spell_filter_window(
    Rml::ElementDocument* doc, CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, bool force)
{
    auto* list = find_el(doc, "creature_spell_filter_options");
    if (!list || !active_creature_spell_filter_matches_tab(state, target)
        || !state.creature_spell_combobox.popup_visible()) {
        return false;
    }

    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const int viewport_height = std::max(1,
        static_cast<int>(std::lround(std::max(list->GetClientHeight(), list->GetOffsetHeight()) / scale)));
    const int observed_scroll_top = std::max(0,
        static_cast<int>(std::lround(list->GetScrollTop() / scale)));
    auto update = state.creature_spell_combobox.update(
        viewport_height, observed_scroll_top, force);
    if (update.replace_markup) {
        list->SetInnerRML(update.markup);
    }
    if (update.set_scroll) {
        list->SetScrollTop(static_cast<float>(update.scroll_top) * scale);
    }

    bool positioned = false;
    auto* field = find_el(doc, "active_creature_spell_filter_field");
    auto* workbench = find_el(doc, "object_workbench");
    if (field && workbench) {
        const nw::toolset::VirtualComboBoxRect anchor{
            .x = static_cast<int>(std::lround((field->GetAbsoluteLeft() - workbench->GetAbsoluteLeft()) / scale)),
            .y = static_cast<int>(std::lround((field->GetAbsoluteTop() - workbench->GetAbsoluteTop()) / scale)),
            .width = static_cast<int>(std::lround(field->GetOffsetWidth() / scale)),
            .height = static_cast<int>(std::lround(field->GetOffsetHeight() / scale)),
        };
        const nw::toolset::VirtualComboBoxRect bounds{
            .width = static_cast<int>(std::lround(workbench->GetClientWidth() / scale)),
            .height = static_cast<int>(std::lround(workbench->GetClientHeight() / scale)),
        };
        const auto placement = state.creature_spell_combobox.place_popup(anchor, bounds);
        if (placement.width > 0 && placement.height > 0
            && (!state.creature_spell_popup_placement
                || *state.creature_spell_popup_placement != placement)) {
            list->SetProperty("left", std::to_string(placement.left) + "dp");
            list->SetProperty("top", std::to_string(placement.top) + "dp");
            list->SetProperty("width", std::to_string(placement.width) + "dp");
            list->SetProperty("height", std::to_string(placement.height) + "dp");
            state.creature_spell_popup_placement = placement;
            positioned = true;
        }
    }
    return update.replace_markup || update.set_scroll || positioned;
}

void append_creature_spell_markup(std::string& markup, const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    markup += "<div class=\"creature_spell_editor\"><div class=\"creature_spell_toolbar\">";
    markup += "<input id=\"creature_spell_search\" type=\"text\" placeholder=\"Filter spells...\" value=\"";
    markup += escape_html(state.creature_spell_query);
    markup += "\" />";
    if (active_creature_spells_match_tab(state, target) && state.creature_spell_selection
        && *state.creature_spell_selection != CreatureSpellSelection{state.creature_spells.selected_class, state.creature_spells.selected_metamagic}) {
        markup += "<span class=\"property_tree_count\">Loading spells...</span>";
    }
    markup += "</div><div class=\"creature_spell_header\">";
    markup += "<span class=\"creature_spell_header_name\">Spell</span>";
    markup += "<span class=\"creature_spell_header_level\">Level</span>";
    markup += "<span id=\"creature_spell_value_header\" class=\"creature_spell_header_value\">";
    markup += state.creature_spells.memorizes ? "Uses" : "Known";
    markup += "</span><span id=\"creature_spell_count\" class=\"property_tree_count\">";
    markup += active_creature_spells_match_tab(state, target)
        ? std::to_string(state.creature_spell_matches.size())
        : std::string{"0"};
    markup += "</span></div><div id=\"creature_spell_rows\" class=\"creature_spell_rows\">";
    markup += "<div class=\"property_tree_empty\">Waiting for a live Creature.</div></div>";
    markup += "<div class=\"creature_spell_filters\">";
    append_creature_spell_filter_field(markup,
        state,
        CreatureSpellFilterField::class_,
        "Class",
        creature_spell_choice_label(state.creature_spells,
            state.creature_spells.classes,
            state.creature_spells.selected_class,
            "None"));
    append_creature_spell_filter_field(markup,
        state,
        CreatureSpellFilterField::level,
        "Spell Level",
        state.creature_spell_level < 0 ? std::string{"All"}
                                       : std::to_string(state.creature_spell_level));
    append_creature_spell_filter_field(markup,
        state,
        CreatureSpellFilterField::metamagic,
        "Metamagic",
        creature_spell_choice_label(state.creature_spells,
            state.creature_spells.metamagic,
            state.creature_spells.selected_metamagic,
            "None"));
    markup += "</div></div>";
}

const CreatureClassPresentationRow* find_creature_class_row(const CreatureClassPresentationSnapshot& snapshot, int32_t slot)
{
    for (const auto* rows : {&snapshot.rows, &snapshot.available_slots}) {
        const auto found = std::ranges::find(*rows, slot, &CreatureClassPresentationRow::slot);
        if (found != rows->end()) { return &*found; }
    }
    return nullptr;
}

void append_creature_classes_markup(std::string& markup, const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    append_creature_classes_markup(markup, state.creature_class_presentation, target);
}

void append_creature_classes_markup(std::string& markup, const CreatureClassPresentationSnapshot& snapshot, ObjectWorkbenchTarget target)
{
    const bool editable_levels = snapshot.read_only && std::ranges::any_of(snapshot.rows, &CreatureClassPresentationRow::level_editable);
    markup += editable_levels
        ? "<div class=\"creature_classes_editor\" title=\"Class levels are editable; class choices and removal follow server policy\">"
        : snapshot.read_only ? "<div class=\"creature_classes_editor\" title=\"Read-only inspection\">"
                             : "<div class=\"creature_classes_editor\">";
    if (!matches_class_presentation(snapshot, target)) {
        markup += "<div class=\"property_tree_empty";
        if (snapshot.status
            == nw::toolset::ObjectDetailsStatus::invalid_data) {
            markup += " error";
        }
        markup += "\">";
        markup += escape_html(snapshot.diagnostic.empty()
                ? std::string_view{"Waiting for a live Creature."}
                : std::string_view{snapshot.diagnostic});
        markup += "</div></div>";
        return;
    }

    const bool read_only = snapshot.read_only;
    const auto available = std::ranges::find_if(snapshot.available_slots, [](const auto& row) { return row.choice_source && row.choice_property > 0; });
    markup += "<div class=\"creature_classes_toolbar\"><button type=\"button\" class=\"creature_class_add panel_action_button";
    if (read_only && available != snapshot.available_slots.end()) {
        markup += " creature_class_select\" id=\"creature_class_field_" + std::to_string(available->slot)
            + "\" data-slot=\"" + std::to_string(available->slot);
    }
    markup += "\" title=\"Add class at level 1\"";
    if (read_only ? available == snapshot.available_slots.end() : snapshot.rows.size() >= 8) { markup += " disabled"; }
    markup += ">Add Class</button></div>";
    markup += "<div class=\"creature_classes_header\"><span>Class</span><span>Level</span><span class=\"creature_class_actions\"></span></div>";
    if (snapshot.rows.empty()) {
        markup += "<div class=\"property_tree_empty\">No classes assigned.</div></div>";
        return;
    }
    size_t row_index = 0;
    for (const auto& row : snapshot.rows) {
        markup += "<div class=\"creature_class_row";
        if ((row_index & 1u) != 0) {
            markup += " alternate";
        }
        markup += "\"><button type=\"button\" class=\"combobox_field creature_class_name creature_class_select\" title=\"Change class\" id=\"creature_class_field_";
        markup += std::to_string(row.slot);
        markup += "\" data-row=\"";
        markup += std::to_string(row.slot);
        markup += "\" data-slot=\"";
        markup += std::to_string(row.slot);
        markup += read_only && !row.choice_source ? "\" disabled><span class=\"combobox_value\">" : "\"><span class=\"combobox_value\">";
        markup += escape_html(snapshot.text_view(row.label));
        markup += "</span><span class=\"combobox_arrow\"><span class=\"combobox_arrow_indicator\"></span></span></button><span class=\"quantity_stepper creature_class_level_controls\">"
                  "<button type=\"button\" class=\"creature_class_level_adjust\" data-slot=\"";
        markup += std::to_string(row.slot);
        markup += "\" data-delta=\"-1\"";
        if ((read_only && !row.level_editable) || row.level <= row.minimum_level) {
            markup += " disabled";
        }
        markup += ">-</button><span>";
        markup += read_only ? escape_html(snapshot.text_view(row.value)) : std::to_string(row.level);
        markup += "</span><button type=\"button\" class=\"creature_class_level_adjust\" data-slot=\"";
        markup += std::to_string(row.slot);
        markup += "\" data-delta=\"1\"";
        if ((read_only && !row.level_editable) || row.level >= row.maximum_level) {
            markup += " disabled";
        }
        markup += ">+</button></span><span class=\"creature_class_actions\"><button type=\"button\" class=\"creature_class_remove icon_button_x\" title=\"Remove class and its spells\" data-slot=\"";
        markup += std::to_string(row.slot);
        markup += read_only && !row.removable ? "\" disabled><span>&#215;</span></button></span></div>" : "\"><span>&#215;</span></button></span></div>";
        ++row_index;
    }
    markup += "</div>";
}

void append_creature_workbench_overlay_markup(
    std::string& markup, const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    if (active_creature_spell_filter_matches_tab(state, target)
        && state.creature_spell_combobox.popup_visible()) {
        markup += "<div id=\"creature_spell_filter_options\" "
                  "class=\"combobox_options combobox_popup creature_spell_filter_options\"";
        if (state.creature_spell_popup_placement) {
            const auto& placement = *state.creature_spell_popup_placement;
            markup += " style=\"left:";
            markup += std::to_string(placement.left);
            markup += "dp;top:";
            markup += std::to_string(placement.top);
            markup += "dp;width:";
            markup += std::to_string(placement.width);
            markup += "dp;height:";
            markup += std::to_string(placement.height);
            markup += "dp\"";
        }
        markup += "><div class=\"property_tree_empty\">"
                  "Loading choices...</div></div>";
    }
}

bool active_creature_class_presentation_matches_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    return matches_class_presentation(state.creature_class_presentation, target);
}

void rebuild_creature_class_presentation(CreatureWorkbenchViewState& state, nw::ObjectHandle object)
{
    if (state.creature_class_presentation.read_only) { return; }
    const ScopedClientEditPhase trace{ClientEditPhase::classes};
    auto& runtime = nw::kernel::runtime();
    if (object.type == nw::ObjectType::creature) {
        nw::toolset::build_creature_class_presentation(
            runtime, object, state.creature_class_presentation);
        if (state.creature_class_presentation.status
            == nw::toolset::ObjectDetailsStatus::invalid_data) {
            LOG_F(WARNING, "rollnw-client: %s",
                state.creature_class_presentation.diagnostic.c_str());
        }
    } else {
        state.creature_class_presentation = {};
    }
}

std::optional<CreatureWorkbenchCommandClick> capture_creature_workbench_command_click(
    Rml::Element* hit, const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, uint64_t module_generation)
{
    auto* control = find_ancestor_with_class(hit, "creature_class_level_adjust");
    auto kind = CreatureWorkbenchCommandKind::class_level;
    int32_t delta = 0;
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_class_add");
        kind = CreatureWorkbenchCommandKind::add_class;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_class_remove");
        kind = CreatureWorkbenchCommandKind::remove_class;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_spell_decrement");
        kind = CreatureWorkbenchCommandKind::memorized_spell;
        delta = -1;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_spell_increment");
        delta = 1;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_spell_row");
        kind = CreatureWorkbenchCommandKind::known_spell;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_feat_row");
        kind = CreatureWorkbenchCommandKind::feat;
    }
    if (!control) { return std::nullopt; }
    CreatureWorkbenchCommandClick click;
    click.release_phase = ClientRmlForwardPhase::before_native;
    const bool class_row = kind == CreatureWorkbenchCommandKind::class_level
        || kind == CreatureWorkbenchCommandKind::remove_class;
    const auto key = kind == CreatureWorkbenchCommandKind::add_class
        ? std::optional<int32_t>{0}
        : control_integer(control, class_row ? "data-slot" : kind == CreatureWorkbenchCommandKind::memorized_spell ? "data-spell"
                                                                                                                   : "data-key");
    if (!key || *key < 0 || !target.matches_active_tab || target.object.type != ObjectType::creature
        || !workspace.active_tab()) { return click; }
    click.key = *key;
    click.delta = delta;
    if (kind == CreatureWorkbenchCommandKind::add_class) {
        if (state.creature_class_presentation.read_only || !active_creature_class_presentation_matches_tab(state, target)
            || state.creature_class_presentation.rows.size() >= 8) { return click; }
    } else if (class_row) {
        if (!active_creature_class_presentation_matches_tab(state, target)) { return click; }
        const auto row = std::ranges::find(state.creature_class_presentation.rows, *key, &CreatureClassPresentationRow::slot);
        if (row == state.creature_class_presentation.rows.end()
            || (state.creature_class_presentation.read_only && (kind == CreatureWorkbenchCommandKind::class_level ? !row->level_editable : !row->removable))) { return click; }
        click.class_id = row->class_id;
        click.current = row->level;
        if (kind == CreatureWorkbenchCommandKind::class_level) {
            const auto adjustment = control_integer(control, "data-delta");
            if (!adjustment || (*adjustment != -1 && *adjustment != 1)
                || (*adjustment < 0 ? row->level <= row->minimum_level : row->level >= row->maximum_level)) { return click; }
            click.delta = *adjustment;
        }
    } else if (kind == CreatureWorkbenchCommandKind::feat) {
        if ((state.creature_feats.read_only && !state.creature_feat_baseline) || !active_creature_feats_match_tab(state, target) || state.creature_feats.object != target.object) { return click; }
        const auto row = std::ranges::find(state.creature_feats.rows, static_cast<uint32_t>(*key), &CreatureFeatRow::feat_id);
        if (row == state.creature_feats.rows.end()) { return click; }
        click.current = row->assigned ? 1 : 0;
    } else {
        if ((state.creature_spells.read_only && (kind == CreatureWorkbenchCommandKind::known_spell ? !state.creature_spells.known_editable : !state.creature_spells.prepared_editable)) || !active_creature_spells_match_tab(state, target) || state.creature_spells.object != target.object
            || state.creature_spells.memorizes != (kind == CreatureWorkbenchCommandKind::memorized_spell)) { return click; }
        const auto row = std::ranges::find(state.creature_spells.rows, *key, &CreatureSpellRow::spell_id);
        if (row == state.creature_spells.rows.end()
            || (kind == CreatureWorkbenchCommandKind::memorized_spell && delta < 0 && row->uses <= 0)) { return click; }
        click.current = kind == CreatureWorkbenchCommandKind::known_spell ? (row->known ? 1 : 0) : row->uses;
        click.class_id = state.creature_spells.selected_class;
        click.metamagic = state.creature_spells.selected_metamagic;
    }
    click.publication = class_row                    ? state.creature_class_publication
        : kind == CreatureWorkbenchCommandKind::feat ? state.creature_feat_generation
                                                     : state.creature_spell_generation;
    click.object = target.object;
    click.module_generation = module_generation;
    click.mutation_epoch = object_mutation_state().epoch;
    click.tab_id = workspace.active_tab_id();
    click.kind = kind;
    return click;
}

bool current_creature_class_edits(const BrowserIntegerEdit& edit, const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    if (!target.external || target.surface != ObjectWorkbenchSurface::classes || !active_creature_class_presentation_matches_tab(state, target)
        || !state.creature_class_presentation.read_only || edit.publication != state.creature_class_publication
        || edit.rows.empty()) { return false; }
    const auto& write = edit.rows[0];
    const auto* row = find_creature_class_row(state.creature_class_presentation, int32_t(write.element));
    if (!row) { return false; }
    if (edit.choice) {
        if (edit.rows.size() != 2 || !edit.dependencies.empty() || edit.choice->source != row->choice_source
            || edit.choice->property != row->choice_property || edit.choice->current != row->choice_current
            || edit.rows[0].target == edit.rows[1].target) { return false; }
        return std::ranges::all_of(edit.rows, [&](const auto& field) {
            return field.element == uint32_t(row->slot) && field.target.owner == target.object
                && field.target.schema == row->authored_schema
                && ((field.target.field == row->authored_identity_field && field.expected == row->class_id)
                    || (field.target.field == row->authored_level_field && field.expected == row->level));
        });
    }
    if (edit.rows.size() == 2 && edit.dependencies.empty()) {
        const auto& identity = edit.rows[1];
        return row->removable
            && write.target == server::PropsetGrantedField{target.object, row->authored_schema, row->authored_level_field}
        && identity.target == server::PropsetGrantedField{target.object, row->authored_schema, row->authored_identity_field}
        && identity.element == write.element && identity.expected == row->class_id && identity.desired == -1
            && write.expected == row->level && write.desired == 0;
    }
    if (edit.rows.size() != 1 || edit.dependencies.size() != 1) { return false; }
    const auto& dependency = edit.dependencies[0];
    if (write.target.field == row->authored_identity_field) {
        return row->choice_source && write.desired >= 0
            && write.target == server::PropsetGrantedField{target.object, row->authored_schema, row->authored_identity_field}
        && dependency.target == server::PropsetGrantedField{target.object, row->authored_schema, row->authored_level_field}
        && dependency.element == write.element && dependency.expected == row->level && write.expected == row->class_id;
    }
    const auto delta = int64_t(write.desired) - write.expected;
    return row->level_editable && write.target == server::PropsetGrantedField{target.object, row->authored_schema, row->authored_level_field}
    && dependency.target == server::PropsetGrantedField{target.object, row->authored_schema, row->authored_identity_field}
    && dependency.element == write.element && dependency.expected == row->class_id && write.expected == row->level
        && (delta == -1 || delta == 1) && write.desired >= row->minimum_level && write.desired <= row->maximum_level;
}

CommandResult submit_creature_class_level_commands(CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target,
    WorkspaceState& workspace, ToolsetBackend& backend, ShellController& shell,
    const CommandInvocation& invocation, CommandContext& context)
{
    const bool removal = invocation.command_id == "object.creature.remove_class";
    const bool replacement = invocation.command_id == "object.creature.set_class";
    const auto reject = [] { return CommandResult{CommandStatus::rejected, "Load the selected creature's Classes; use set_class <slot> <id>, remove_class <slot> or adjust_class_level <slot> <-1|1>; another edit may be pending", CommandOutputChannel::warn}; };
    if ((!removal && !replacement && invocation.command_id != "object.creature.adjust_class_level")
        || invocation.args.size() != (removal ? 1u : 2u) || !state.creature_class_presentation.read_only || !target.external) { return reject(); }
    const auto slot_text = command_arg_string(invocation.args, 0), delta_text = command_arg_string(invocation.args, 1);
    int32_t slot = -1;
    const auto parsed = std::from_chars(slot_text.data(), slot_text.data() + slot_text.size(), slot);
    if (parsed.ec != std::errc{} || parsed.ptr != slot_text.data() + slot_text.size() || slot < 0
        || (!removal && !replacement && delta_text != "-1" && delta_text != "1")) { return reject(); }
    const auto row = std::ranges::find(state.creature_class_presentation.rows, slot, &CreatureClassPresentationRow::slot);
    if (row == state.creature_class_presentation.rows.end()) { return reject(); }
    if (replacement) {
        int32_t desired = -1;
        const auto value = std::from_chars(delta_text.data(), delta_text.data() + delta_text.size(), desired);
        auto* authoring = backend.server_authoring();
        if (value.ec != std::errc{} || value.ptr != delta_text.data() + delta_text.size() || desired < 0
            || context.workspace != &workspace || context.active_tab_id != workspace.active_tab_id()
            || !active_creature_class_presentation_matches_tab(state, target) || !row->choice_source
            || !authoring || authoring->phase != BrowserAuthoringPhase::ready || authoring->pending
            || authoring->record_edit || authoring->array_edit || authoring->integer_edit || authoring->string_edit || authoring->spatial_edit
            || authoring->variable_edit || authoring->placement_edit || authoring->tile_edit || authoring->member_edit
            || !authoring->outgoing.empty()) { return reject(); }
        if (desired == row->class_id) { return {CommandStatus::noop, "Creature class is already set", CommandOutputChannel::none}; }
        BrowserIntegerEdit edit;
        edit.publication = state.creature_class_publication;
        edit.rows = {{{target.object, row->authored_schema, row->authored_identity_field}, row->class_id, desired, uint32_t(row->slot)}};
        edit.dependencies = {{{target.object, row->authored_schema, row->authored_level_field}, row->level, uint32_t(row->slot)}};
        if (!current_creature_class_edits(edit, state, target)) { return reject(); }
        authoring->integer_edit = std::move(edit);
        return {CommandStatus::pending, "", CommandOutputChannel::none};
    }
    CreatureWorkbenchCommandClick click;
    click.object = target.object;
    click.module_generation = backend.module_generation();
    click.mutation_epoch = object_mutation_state().epoch;
    click.publication = state.creature_class_publication;
    click.key = slot;
    click.current = row->level;
    click.class_id = row->class_id;
    click.delta = removal ? 0 : delta_text == "-1" ? -1
                                                   : 1;
    click.kind = removal ? CreatureWorkbenchCommandKind::remove_class : CreatureWorkbenchCommandKind::class_level;
    click.release_phase = ClientRmlForwardPhase::before_native;
    click.tab_id = workspace.active_tab_id();
    if (!execute_creature_workbench_command_click(click, state, target, workspace, backend, shell, context)) { return reject(); }
    return {CommandStatus::pending, "", CommandOutputChannel::none};
}

CommandResult submit_creature_feat_commands(CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target,
    WorkspaceState& workspace, ToolsetBackend& backend, ShellController& shell,
    const CommandInvocation& invocation, CommandContext& context)
{
    const auto reject = [] { return CommandResult{CommandStatus::rejected, "Load the selected creature's Feats list and provide <feat-id> <0|1>; another edit may be pending", CommandOutputChannel::warn}; };
    if (invocation.command_id != "object.creature.set_feat" || invocation.args.size() != 2
        || !state.creature_feats.read_only || !state.creature_feat_baseline
        || !active_creature_feats_match_tab(state, target) || context.workspace != &workspace
        || context.active_tab_id != workspace.active_tab_id()) { return reject(); }
    const auto id = command_arg_string(invocation.args, 0);
    const auto assigned = command_arg_string(invocation.args, 1);
    int32_t feat = -1;
    const auto parsed = std::from_chars(id.data(), id.data() + id.size(), feat);
    if (parsed.ec != std::errc{} || parsed.ptr != id.data() + id.size() || feat < 0
        || (assigned != "0" && assigned != "1")) { return reject(); }
    const auto row = std::ranges::find(state.creature_feats.rows, uint32_t(feat), &CreatureFeatRow::feat_id);
    if (row == state.creature_feats.rows.end()) { return reject(); }
    if (row->assigned == (assigned == "1")) { return {CommandStatus::noop, "Creature feat assignment is already set", CommandOutputChannel::none}; }
    CreatureWorkbenchCommandClick click;
    click.object = target.object;
    click.module_generation = backend.module_generation();
    click.mutation_epoch = object_mutation_state().epoch;
    click.publication = state.creature_feat_generation;
    click.key = feat;
    click.current = row->assigned ? 1 : 0;
    click.kind = CreatureWorkbenchCommandKind::feat;
    click.release_phase = ClientRmlForwardPhase::before_native;
    click.tab_id = workspace.active_tab_id();
    if (!execute_creature_workbench_command_click(click, state, target, workspace, backend, shell, context)) { return reject(); }
    return {CommandStatus::pending, "", CommandOutputChannel::none};
}

bool execute_creature_workbench_command_click(CreatureWorkbenchCommandClick& click,
    const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, ToolsetBackend& backend,
    ShellController& shell, const CommandContext& context)
{
    const auto kind = std::exchange(click.kind, CreatureWorkbenchCommandKind::none);
    if (kind == CreatureWorkbenchCommandKind::none || kind > CreatureWorkbenchCommandKind::memorized_spell
        || click.release_phase != ClientRmlForwardPhase::before_native || click.key < 0
        || !target.matches_active_tab || target.object != click.object || click.object.type != ObjectType::creature
        || backend.module_generation() != click.module_generation || object_mutation_state().epoch != click.mutation_epoch
        || !workspace.active_tab() || workspace.active_tab_id() != click.tab_id || context.active_tab_id != click.tab_id
        || context.workspace != &workspace
        || (!(kind == CreatureWorkbenchCommandKind::feat && state.creature_feats.read_only)
            && !((kind == CreatureWorkbenchCommandKind::class_level || kind == CreatureWorkbenchCommandKind::remove_class) && state.creature_class_presentation.read_only)
            && !((kind == CreatureWorkbenchCommandKind::known_spell || kind == CreatureWorkbenchCommandKind::memorized_spell) && state.creature_spells.read_only)
            && smalls_rmlui_host().active_object() != click.object)) { return false; }
    if ((kind == CreatureWorkbenchCommandKind::class_level || kind == CreatureWorkbenchCommandKind::remove_class) && state.creature_class_presentation.read_only) {
        auto* authoring = backend.server_authoring();
        if (!authoring || authoring->phase != BrowserAuthoringPhase::ready || authoring->pending
            || authoring->record_edit || authoring->array_edit || authoring->integer_edit || authoring->string_edit || authoring->spatial_edit
            || authoring->variable_edit || authoring->placement_edit || authoring->tile_edit || authoring->member_edit
            || !authoring->outgoing.empty() || click.publication != state.creature_class_publication
            || !active_creature_class_presentation_matches_tab(state, target) || (kind == CreatureWorkbenchCommandKind::class_level && click.delta != -1 && click.delta != 1)) { return false; }
        const auto row = std::ranges::find(state.creature_class_presentation.rows, click.key, &CreatureClassPresentationRow::slot);
        if (row == state.creature_class_presentation.rows.end() || row->level != click.current
            || row->class_id != click.class_id || !row->authored_schema || !row->authored_level_field || !row->authored_identity_field
            || (kind == CreatureWorkbenchCommandKind::class_level
                    ? !row->level_editable || (click.delta < 0 ? row->level <= row->minimum_level : row->level >= row->maximum_level)
                    : !row->removable)) { return false; }
        BrowserIntegerEdit edit;
        edit.publication = click.publication;
        edit.rows = {{{target.object, row->authored_schema, row->authored_level_field}, row->level, row->level + click.delta, uint32_t(row->slot)}};
        edit.dependencies = {{{target.object, row->authored_schema, row->authored_identity_field}, row->class_id, uint32_t(row->slot)}};
        if (kind == CreatureWorkbenchCommandKind::remove_class) {
            edit.rows[0].desired = 0;
            edit.rows.push_back({{target.object, row->authored_schema, row->authored_identity_field}, row->class_id, -1, uint32_t(row->slot)});
            edit.dependencies.clear();
        }
        if (!current_creature_class_edits(edit, state, target)) { return false; }
        authoring->integer_edit = std::move(edit);
        return true;
    }
    if (kind == CreatureWorkbenchCommandKind::feat && state.creature_feats.read_only) {
        auto* authoring = backend.server_authoring();
        if (!authoring || !state.creature_feat_baseline || click.publication != state.creature_feat_generation
            || !active_creature_feats_match_tab(state, target) || authoring->phase != BrowserAuthoringPhase::ready
            || authoring->pending || authoring->record_edit || authoring->array_edit || authoring->integer_edit || authoring->string_edit
            || authoring->spatial_edit || authoring->variable_edit || authoring->placement_edit
            || authoring->tile_edit || authoring->member_edit || !authoring->outgoing.empty()) { return false; }
        const auto row = std::ranges::find(state.creature_feats.rows, uint32_t(click.key), &CreatureFeatRow::feat_id);
        if (row == state.creature_feats.rows.end() || int(row->assigned) != click.current) { return false; }
        BrowserArrayEdit edit{*state.creature_feat_baseline, click.publication};
        auto& values = edit.values.desired.integers;
        const auto at = std::ranges::lower_bound(values, click.key);
        if (click.current) {
            if (at == values.end() || *at != click.key) { return false; }
            values.erase(at);
        } else {
            if (at != values.end() && *at == click.key) { return false; }
            values.insert(at, click.key);
        }
        edit.values.fields[0].after_count = static_cast<uint32_t>(values.size());
        authoring->array_edit = std::move(edit);
        return true;
    }
    if ((kind == CreatureWorkbenchCommandKind::known_spell || kind == CreatureWorkbenchCommandKind::memorized_spell) && state.creature_spells.read_only) {
        const bool prepared = kind == CreatureWorkbenchCommandKind::memorized_spell;
        if (!(prepared ? state.creature_spells.prepared_editable : state.creature_spells.known_editable) || state.creature_spell_selection
            || !active_creature_spells_match_tab(state, target) || click.publication != state.creature_spell_generation
            || click.class_id != state.creature_spells.selected_class || click.metamagic != state.creature_spells.selected_metamagic
            || state.creature_spells.memorizes != prepared) { return false; }
        const auto row = std::ranges::find(state.creature_spells.rows, click.key, &CreatureSpellRow::spell_id);
        if (row == state.creature_spells.rows.end()) { return false; }
        if (prepared ? (click.delta != -1 && click.delta != 1) || row->uses != click.current || (click.delta < 0 && row->uses <= 0)
                     : (click.current != 0 && click.current != 1) || int(row->known) != click.current) { return false; }
        CommandArgs arguments;
        for (const auto value : {click.class_id, click.key}) {
            arguments.push_back(CommandArg::positional_string(std::to_string(value)));
        }
        if (prepared) { arguments.push_back(CommandArg::positional_string(std::to_string(click.metamagic))); }
        arguments.push_back(CommandArg::positional_string(std::to_string(prepared ? click.delta : 1 - click.current)));
        const auto result = backend.execute_command({prepared ? "object.creature.adjust_memorized_spell" : "object.creature.set_known_spell", std::move(arguments)}, context);
        append_command_results(shell, {&result, 1});
        return result.ok() || result.status == CommandStatus::pending;
    }
    CommandArgs args;
    const auto append = [&](std::initializer_list<int32_t> values) {
        args.reserve(values.size());
        for (const auto value : values) {
            args.push_back(CommandArg::positional_string(std::to_string(value)));
        }
    };
    const char* command = nullptr;
    if (kind == CreatureWorkbenchCommandKind::add_class) {
        if (state.creature_class_presentation.read_only || !active_creature_class_presentation_matches_tab(state, target)) { return false; }
        command = "object.creature.add_class";
    } else if (kind == CreatureWorkbenchCommandKind::class_level
        || kind == CreatureWorkbenchCommandKind::remove_class) {
        if (state.creature_class_presentation.read_only || click.key >= 8 || !active_creature_class_presentation_matches_tab(state, target)) { return false; }
        CreatureClassPresentationSnapshot current;
        build_creature_class_presentation(nw::kernel::runtime(), click.object, current);
        const auto row = std::ranges::find(current.rows, click.key, &CreatureClassPresentationRow::slot);
        if (current.status != ObjectDetailsStatus::ready || row == current.rows.end() || row->level != click.current) { return false; }
        if (kind == CreatureWorkbenchCommandKind::class_level) {
            if ((click.delta != -1 && click.delta != 1)
                || (click.delta < 0 ? row->level <= row->minimum_level : row->level >= row->maximum_level)) { return false; }
            command = "object.creature.adjust_class_level";
            append({click.key, click.delta});
        } else {
            command = "object.creature.remove_class";
            append({click.key});
        }
    } else if (kind == CreatureWorkbenchCommandKind::feat) {
        if (state.creature_feats.read_only || (click.current != 0 && click.current != 1) || !active_creature_feats_match_tab(state, target)
            || state.creature_feats.object != click.object) { return false; }
        CreatureFeatViewSnapshot current;
        build_creature_feat_rows(nw::kernel::runtime(), click.object, {}, current);
        const auto row = std::ranges::find(current.rows, static_cast<uint32_t>(click.key), &CreatureFeatRow::feat_id);
        if (current.status != CreatureFeatViewStatus::ready || row == current.rows.end()
            || row->assigned != (click.current != 0)) { return false; }
        command = "object.creature.set_feat";
        append({click.key, 1 - click.current});
    } else {
        if (state.creature_spells.read_only || !active_creature_spells_match_tab(state, target) || state.creature_spells.object != click.object
            || state.creature_spells.selected_class != click.class_id || state.creature_spells.selected_metamagic != click.metamagic
            || state.creature_spells.memorizes != (kind == CreatureWorkbenchCommandKind::memorized_spell)) { return false; }
        CreatureSpellViewSnapshot current;
        build_creature_spell_rows(nw::kernel::runtime(), click.object, click.class_id, click.metamagic, current);
        const auto row = std::ranges::find(current.rows, click.key, &CreatureSpellRow::spell_id);
        if (current.status != CreatureSpellViewStatus::ready || row == current.rows.end()
            || current.selected_class != click.class_id || current.selected_metamagic != click.metamagic
            || current.memorizes != (kind == CreatureWorkbenchCommandKind::memorized_spell)) { return false; }
        if (kind == CreatureWorkbenchCommandKind::known_spell) {
            if ((click.current != 0 && click.current != 1) || row->known != (click.current != 0)) { return false; }
            command = "object.creature.set_known_spell";
            append({click.class_id, click.key, 1 - click.current});
        } else {
            if ((click.delta != -1 && click.delta != 1) || row->uses != click.current || row->uses < 0
                || (click.delta < 0 && row->uses == 0)) { return false; }
            command = "object.creature.adjust_memorized_spell";
            append({click.class_id, click.key, click.metamagic, click.delta});
        }
    }
    const auto result = backend.execute_command({command, std::move(args)}, context);
    append_command_results(shell, {&result, 1});
    return result.ok();
}

} // namespace nw::toolset
