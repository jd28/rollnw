#include "client_preferences.hpp"
#include "live_play_runtime.hpp"
#include "live_session.hpp"
#include "play_preview_inventory.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/RenderManager.h>
#include <RmlUi/Core/Texture.h>
#include <SDL3/SDL.h>
#include <fmt/format.h>
#include <nlohmann/json.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/server/sim_world.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>
#include <bit>
#include <fstream>

namespace nw::toolset {
namespace {

uint16_t held_modifiers(uint16_t mods)
{
    return (mods & SDL_KMOD_SHIFT ? SDL_KMOD_SHIFT : 0)
        | (mods & SDL_KMOD_CTRL ? SDL_KMOD_CTRL : 0)
        | (mods & SDL_KMOD_ALT ? SDL_KMOD_ALT : 0)
        | (mods & SDL_KMOD_GUI ? SDL_KMOD_GUI : 0);
}

uint16_t read_modifier(const std::string& name)
{
    if (name == "None") { return 0; }
    if (name == "Shift") { return SDL_KMOD_SHIFT; }
    if (name == "Ctrl") { return SDL_KMOD_CTRL; }
    if (name == "Alt") { return SDL_KMOD_ALT; }
    throw std::runtime_error("unknown modifier");
}

QuickbarSettings read_layout(QuickbarSettings next, const nlohmann::json& input)
{
    if (!input.is_object()) { throw std::runtime_error("expected a JSON object"); }
    if (input.contains("keys")) {
        next.labels = input.at("keys").get<std::vector<std::string>>();
        if (next.labels.empty() || next.labels.size() > server::quickbar_columns) { throw std::runtime_error("expected 1 to 12 keys"); }
        next.keys.clear();
        for (const auto& label : next.labels) {
            const auto key = SDL_GetKeyFromName(label.c_str());
            if (!key || label.size() > 18 || std::ranges::find(next.keys, key) != next.keys.end()) { throw std::runtime_error("invalid or duplicate key"); }
            next.keys.push_back(key);
        }
    }
    if (input.contains("rows")) {
        next.row_labels = input.at("rows").get<std::vector<std::string>>();
        if (next.row_labels.empty() || next.row_labels.size() > 3 || next.row_labels.front() != "None") {
            throw std::runtime_error("expected 1 to 3 rows starting with None");
        }
        next.modifiers.clear();
        for (const auto& row : next.row_labels) {
            const auto mod = read_modifier(row);
            if (std::ranges::find(next.modifiers, mod) != next.modifiers.end()) { throw std::runtime_error("duplicate modifier"); }
            next.modifiers.push_back(mod);
        }
    }
    if (input.contains("preview_modifier")) { next.preview_modifier = read_modifier(input.at("preview_modifier")); }
    if (input.contains("preview_debug_key")) { next.preview_debug_key = SDL_GetKeyFromName(input.at("preview_debug_key").get<std::string>().c_str()); }
    if (input.contains("preview_exit_key")) { next.preview_exit_key = SDL_GetKeyFromName(input.at("preview_exit_key").get<std::string>().c_str()); }
    if (!next.preview_debug_key || !next.preview_exit_key || next.preview_debug_key == next.preview_exit_key) {
        throw std::runtime_error("invalid preview keys");
    }
    next.enabled = input.value("enabled", next.enabled);
    next.auto_hide = input.value("auto_hide", next.auto_hide);
    next.edge = input.value("edge", next.edge);
    next.reveal_dp = input.value("reveal_dp", next.reveal_dp);
    next.hide_ms = input.value("hide_ms", next.hide_ms);
    if ((next.edge != "bottom" && next.edge != "top" && next.edge != "left" && next.edge != "right")
        || next.reveal_dp < 1 || next.reveal_dp > 96 || next.hide_ms < 0 || next.hide_ms > 10000) {
        throw std::runtime_error("invalid edge or reveal timing");
    }
    return next;
}

void bind_item(PlayPreviewState& preview, size_t index, QuickbarBinding binding)
{
    auto& bar = preview.quickbar;
    if (bar.live) {
        if (bar.live->paused || bar.live->controlled_actor != bar.actor) { return; }
        const int32_t request = bar.request == INT32_MAX ? 1 : bar.request + 1;
        const LiveActionRequest change{.kind = server::SimCommandKind::bind_quickslot, .target = binding.item, .param0 = static_cast<int32_t>(index), .param1 = request};
        if (!enqueue_live_actions(*bar.live, {&change, 1}).enqueued) {
            LOG_F(INFO, "[quickbar] Could not change that shortcut.");
            return;
        }
        bar.request = request;
    }
    cancel_ability_targeting(bar);
    bar.ability_slots[index] = 0;
    bar.bindings[index] = std::move(binding);
    bar.items[index] = {};
    bar.revision = UINT64_MAX;
    bar.dirty = true;
}

std::string ability_icon(StringView profile, StringView hook, const Vector<smalls::Value>& args)
{
    if (profile.empty()) { return {}; }
    auto& rt = kernel::runtime();
    const auto result = rt.execute_script(profile, hook, args);
    const auto& value = result.value;
    if (!result.ok() || value.type_id != rt.string_type() || value.storage != smalls::ValueStorage::heap || !value.data.hptr.value) { return {}; }
    const auto name = rt.get_string_view(value.data.hptr);
    if (name.empty() || name.size() > Resref::maximum_size || name.find_first_of("/\\:.?#") != StringView::npos) { return {}; }
    return fmt::format("/{}.tga", Resref{name}.view());
}

void update_abilities(PlayQuickbar& bar, std::vector<server::QuickAbility> abilities)
{
    // Uses and item placements change without changing the ability art.
    const bool same_icons = std::ranges::equal(bar.abilities, abilities, [](const auto& a, const auto& b) {
        return a.domain == b.domain && a.ability == b.ability;
    });
    bar.abilities = std::move(abilities);
    if (same_icons) { return; }
    bar.ability_icons.assign(bar.abilities.size(), {});
    if (bar.abilities.empty()) { return; }
    const auto profile = kernel::runtime().profile_module_for_hook("quickbar_icon");
    for (size_t i = 0; i < bar.abilities.size(); ++i) {
        const auto& ability = bar.abilities[i];
        bar.ability_icons[i] = ability_icon(profile, "quickbar_icon",
            {smalls::Value::make_int(ability.domain), smalls::Value::make_int(ability.ability)});
    }
}

void sync_active_spells(PlayPreviewState& preview, std::span<const ActiveSpell> spells)
{
    auto& displayed = preview.quickbar.displayed_spells;
    if (std::ranges::equal(displayed, spells)) { return; }
    auto* doc = preview.inventory_document;
    auto* root = doc->GetElementById("active_spells");
    if (!root) { return; }

    // A spell received from someone else need not be on our quickbar.
    const bool rebuild = !std::ranges::equal(displayed, spells, {}, &ActiveSpell::spell, &ActiveSpell::spell);
    if (rebuild) {
        std::string markup;
        if (!spells.empty()) {
            const auto profile = kernel::runtime().profile_module_for_hook("active_spell_icon");
            for (const auto& row : spells) {
                const auto icon = ability_icon(profile, "active_spell_icon", {smalls::Value::make_int(row.spell)});
                markup += "<div class='active_spell'>";
                if (!icon.empty() && doc->GetRenderManager()->LoadTexture(icon).GetDimensions().x > 0) {
                    markup += fmt::format("<img src='{}'/>", Rml::StringUtilities::EncodeRml(icon));
                } else {
                    markup += fmt::format("<span>{}</span>", row.spell);
                }
                markup += "<div class='spell_track'><div class='spell_remaining'><div class='spell_tip'/></div></div></div>";
            }
        }
        root->SetInnerRML(markup);
    }
    for (size_t i = 0; i < spells.size(); ++i) {
        if (!rebuild && displayed[i] == spells[i]) { continue; }
        auto* tile = root->GetChild(static_cast<int>(i));
        if (!tile) { continue; }
        tile->SetClass("ending", spells[i].percent <= 20);
        if (auto* fill = tile->QuerySelector(".spell_remaining")) {
            fill->SetProperty("width", fmt::format("{}%", spells[i].percent));
        }
    }
    displayed.assign(spells.begin(), spells.end());
}

void update_shortcuts(PlayPreviewState& preview)
{
    auto& bar = preview.quickbar;
    if (bar.live) {
        const auto& update = bar.live->inventory;
        // A new actor can have spells before opening the pack or binding an item.
        // Request its private view once. Published sequences start at one.
        if (!update) {
            if (!bar.live->paused && !bar.request && bar.revision == UINT64_MAX) {
                const LiveActionRequest initial{.kind = server::SimCommandKind::inventory_page, .param0 = 0};
                if (enqueue_live_actions(*bar.live, {&initial, 1}).enqueued) { bar.revision = 0; }
            }
            return;
        }
        if (update->grid.scope != bar.actor || update->quickbar_request != bar.request
            || update->grid.context.sequence == bar.revision) { return; }
        const bool pending = bar.revision == UINT64_MAX;
        bar.revision = update->grid.context.sequence;
        if (!pending && bar.items == update->quick_items && bar.abilities == update->quick_abilities) { return; }
        update_abilities(bar, update->quick_abilities);
        bar.items = update->quick_items;
    } else {
        const auto revision = toolset_preview_item_world(preview.session).revision;
        if (revision == bar.revision) { return; }
        bar.revision = revision;
        std::array<ObjectHandle, server::quickbar_capacity> items;
        for (size_t i = 0; i < items.size(); ++i) {
            items[i] = bar.bindings[i].item;
        }
        server::project_quick_items(bar.actor, items, bar.items);
        update_abilities(bar, server::project_quick_abilities(bar.actor));
    }
    for (size_t i = 0; i < bar.items.size(); ++i) {
        auto& binding = bar.bindings[i];
        if (binding.item == bar.items[i].item) { continue; }
        if (binding.item != ObjectHandle{}) { LOG_F(INFO, "[quickbar] {} is unavailable. Shortcut cleared.", binding.name); }
        binding = {};
        bar.items[i] = {};
    }
    // Explicit item bindings win. Offer the profile's creature actions
    // in the first free cells of the configured rows, in profile order.
    cancel_ability_targeting(bar);
    bar.ability_slots.fill(0);
    size_t next = 0;
    for (size_t row = 0; row < bar.settings.modifiers.size() && next < bar.abilities.size(); ++row) {
        for (size_t col = 0; col < bar.settings.keys.size() && next < bar.abilities.size(); ++col) {
            const auto slot = row * server::quickbar_columns + col;
            if (!bar.items[slot].actions) { bar.ability_slots[slot] = static_cast<uint8_t>(++next); }
        }
    }
    bar.dirty = true;
}

void activate_shortcut(PlayPreviewState& preview, size_t index)
{
    auto& bar = preview.quickbar;
    if (bar.blocked || preview.inventory_dragging || preview.pending_item || preview.item_menu.item != ObjectHandle{}) { return; }
    if (bar.live && (bar.live->controlled_actor != bar.actor || bar.live->phase != LiveSessionPhase::ready || bar.live->paused || live_controlled_actor_dead(*bar.live) || live_conversation_active(*bar.live))) { return; }
    if (!bar.live && (!preview.session.active() || preview.session.actor() != bar.actor)) { return; }
    update_shortcuts(preview);
    if (const auto slot = bar.ability_slots[index]) {
        const auto& ability = bar.abilities[slot - 1];
        if (bar.targeting == index) {
            cancel_ability_targeting(bar);
        } else if (!ability.uses) {
            LOG_F(INFO, "[ability] No uses of {} remaining.", ability.name);
        } else {
            bar.targeting = index;
            bar.dirty = true;
        }
        return;
    }
    cancel_ability_targeting(bar);
    const auto& entry = bar.items[index];
    if (!entry.actions || entry.item != bar.bindings[index].item) { return; }
    PreviewItemRequest request{entry.item, -1, PreviewItemAction::use_item};
    if (entry.actions == server::item_action_stow) {
        request.action = PreviewItemAction::unequip;
        request.slot = entry.worn_slot;
    } else if (entry.actions & server::item_equip_mask) {
        request.action = PreviewItemAction::equip;
        request.slot = std::countr_zero(entry.actions);
    }
    if (bar.live) {
        PreviewInputSample sample;
        if (!set_preview_item_action(sample, request) || !enqueue_live_preview_inputs(*bar.live, {&sample, 1}).enqueued) {
            LOG_F(INFO, "[quickbar] Could not queue that action.");
            return;
        }
    } else {
        preview.pending_item = request;
    }
    bar.reveal_until = SDL_GetTicks() + bar.settings.hide_ms;
}

void render_row(PlayPreviewState& preview)
{
    auto& bar = preview.quickbar;
    const auto& settings = bar.settings;
    const auto escape = [](const std::string& value) { return Rml::StringUtilities::EncodeRml(value); };
    auto* doc = preview.inventory_document;
    auto* root = doc->GetElementById("play_quickbar");
    std::string markup;
    if (bar.row) {
        markup += fmt::format("<span class=\"quickbar_modifier\">{}</span>", escape(settings.row_labels[bar.row]));
    }
    for (size_t column = 0; column < settings.keys.size(); ++column) {
        const auto i = bar.row * server::quickbar_columns + column;
        if (const auto spell = bar.ability_slots[i]) {
            const auto& ability = bar.abilities[spell - 1];
            const auto label = escape(ability.name);
            const auto& icon = bar.ability_icons[spell - 1];
            markup += fmt::format("<button class=\"quickslot ability{}\" data-quickslot=\"{}\" title=\"{} · {} remaining\">",
                !ability.uses ? " spent" : bar.targeting == i ? " targeting"
                                                              : "",
                i, label, ability.uses);
            // Rml caches the same texture used by the image. A server-only
            // installation can list an icon but have no image bytes.
            if (!icon.empty() && doc->GetRenderManager()->LoadTexture(icon).GetDimensions().x > 0) {
                markup += fmt::format("<img class=\"quickslot_icon\" src=\"{}\"/>", escape(icon));
            } else {
                markup += fmt::format("<span class=\"quickslot_spell\">{}</span>", label);
            }
            markup += fmt::format("<span class=\"quickslot_key\">{}</span><span class=\"quickslot_count\">{}</span></button>",
                escape(settings.labels[column]), ability.uses);
            continue;
        }
        const auto& binding = bar.bindings[i];
        const auto& slot = bar.items[i];
        const auto action = slot.actions == server::item_action_stow ? "Unequip"
            : slot.actions == server::item_action_use                ? "Use"
            : slot.actions                                           ? "Equip"
                                                                     : "Pending";
        const bool bound = binding.item != ObjectHandle{};
        const auto title = bound ? fmt::format("{} · {} · Right-click to clear", binding.name, action) : "Drag a carried item here";
        markup += fmt::format("<button class=\"quickslot{}{}\" data-quickslot=\"{}\" title=\"{}\">",
            bound ? " bound" : "", slot.actions == server::item_action_stow ? " worn" : "", i, escape(title));
        if (!binding.icon.empty()) {
            const float scale = 32.0f / float(std::max({1, binding.width, binding.height}));
            markup += fmt::format("<img style=\"width:{}dp;height:{}dp\" src=\"{}\"/>",
                scale * float(binding.width), scale * float(binding.height), escape(binding.icon));
        } else if (bound) {
            markup += "<span class=\"quickslot_fallback\">" + escape(binding.name) + "</span>";
        }
        markup += "<span class=\"quickslot_key\">" + escape(settings.labels[column]) + "</span>";
        if (slot.stack > 1) { markup += fmt::format("<span class=\"quickslot_count\">{}</span>", slot.stack); }
        markup += "</button>";
    }
    root->SetInnerRML(markup);
    bar.dirty = false;
}

} // namespace

void load_quickbar_settings(QuickbarSettings& settings, const std::filesystem::path& defaults,
    const std::filesystem::path& overrides)
{
    settings = {};
    for (int i = 0; i < 12; ++i) {
        settings.keys.push_back(SDLK_F1 + i);
        settings.labels.push_back(fmt::format("F{}", i + 1));
    }
    settings.preview_modifier = SDL_KMOD_ALT;
    settings.preview_debug_key = SDLK_F8;
    settings.preview_exit_key = SDLK_F9;
    settings.modifiers = {0, SDL_KMOD_SHIFT, SDL_KMOD_CTRL};
    settings.row_labels = {"None", "Shift", "Ctrl"};
    for (const auto& path : {defaults, overrides}) {
        std::ifstream file{path};
        if (!file) { continue; }
        try {
            settings = read_layout(settings, nlohmann::json::parse(file));
        } catch (const std::exception& ex) {
            LOG_F(WARNING, "[quickbar] Ignoring {}: {}", path.string(), ex.what());
        }
    }
}

bool toggle_quickbar_auto_hide(PlayQuickbar& bar, const std::filesystem::path& overrides)
{
    if (overrides.empty()) { return false; }
    const bool enabled = !bar.settings.auto_hide;
    auto values = nlohmann::json::object();
    try {
        if (std::filesystem::exists(overrides)) {
            std::ifstream file{overrides};
            values = nlohmann::json::parse(file);
            // Refuse to overwrite an invalid layout that startup would ignore.
            (void)read_layout(bar.settings, values);
        }
        values["auto_hide"] = enabled;
        if (!write_client_preferences(overrides, values)) { return false; }
    } catch (const std::exception& ex) {
        LOG_F(WARNING, "[quickbar] Cannot update {}: {}", overrides.string(), ex.what());
        return false;
    }
    bar.settings.auto_hide = enabled;
    bar.reveal_until = 0;
    return true;
}

bool quickbar_owns_pointer(const PlayPreviewState& preview, Rml::Vector2f point)
{
    if (!preview.quickbar.visible || !preview.inventory_document) { return false; }
    auto* root = preview.inventory_document->GetElementById("play_quickbar");
    return root && (root->IsPseudoClassSet("active") || root->IsPointWithinElement(point));
}

void reset_play_quickbar(PlayPreviewState& preview)
{
    auto layout = std::move(preview.quickbar.settings);
    preview.quickbar = {};
    preview.quickbar.settings = std::move(layout);
    if (auto* doc = preview.inventory_document) {
        if (auto* edge = doc->GetElementById("quickbar_edge")) { edge->SetClass("visible", false); }
        if (auto* root = doc->GetElementById("play_quickbar")) { root->SetInnerRML(""); }
        if (auto* root = doc->GetElementById("active_spells")) { root->SetInnerRML(""); }
        if (!preview.inventory_visible) { doc->Hide(); }
    }
}

void sync_play_quickbar(PlayPreviewState& preview, LivePlaySession* live, Rml::Vector2f mouse,
    uint16_t modifiers, uint64_t now_ms, bool blocked)
{
    auto* doc = preview.inventory_document;
    if (!doc) { return; }
    auto& bar = preview.quickbar;
    const auto actor = live ? live->controlled_actor : preview.session.actor();
    if (bar.actor != actor || bar.live != live) {
        reset_play_quickbar(preview);
        auto* edge = doc->GetElementById("quickbar_edge");
        if (!edge || !doc->GetElementById("play_quickbar")) {
            LOG_F(WARNING, "[quickbar] Missing quickbar elements in preview_inventory.rml. Disabling shortcuts.");
            bar.settings.enabled = false;
        } else if (bar.settings.enabled) {
            doc->SetClass("quickbar_" + bar.settings.edge, true);
            edge->SetClass(bar.settings.edge, true);
        }
        bar.actor = actor;
        bar.live = live;
    }
    const auto& settings = bar.settings;
    const bool unavailable = blocked || actor == ObjectHandle{}
        || (live && (live->phase != LiveSessionPhase::ready || live_controlled_actor_dead(*live) || live_conversation_active(*live)));
    const auto& spells = live ? live->active_spells : preview.active_spells;
    sync_active_spells(preview, unavailable ? std::span<const ActiveSpell>{} : std::span{spells});
    bar.blocked = unavailable || !settings.enabled || settings.keys.empty();
    if (bar.blocked || (live && live->paused)) { cancel_ability_targeting(bar); }
    if (!bar.blocked) {
        update_shortcuts(preview);
        const auto held = std::ranges::find(settings.modifiers, held_modifiers(modifiers));
        const size_t row = held == settings.modifiers.end() ? 0 : size_t(held - settings.modifiers.begin());
        if (bar.row != row) {
            bar.row = row;
            bar.dirty = true;
        }
    }
    bool visible = !bar.blocked;
    if (visible && bar.dirty) { render_row(preview); }
    if (visible && settings.auto_hide) {
        const auto dimensions = doc->GetContext()->GetDimensions();
        const glm::ivec2 pixels{dimensions.x, dimensions.y};
        const float scale = doc->GetContext()->GetDensityIndependentPixelRatio();
        // A hidden F9 overlay skips the palette update. Lay out its actual
        // slots once on entry and again if the viewport or UI scale changes.
        if (pixels != bar.layout_pixels || scale != bar.layout_scale) {
            doc->UpdateDocument();
            bar.layout_pixels = pixels;
            bar.layout_scale = scale;
        }
        auto* root = doc->GetElementById("play_quickbar");
        const auto bounds = Rml::Rectanglef::FromPositionSize(root->GetAbsoluteOffset(Rml::BoxArea::Border),
            root->GetBox().GetSize(Rml::BoxArea::Border));
        const bool hovering = mouse.x >= 0 && mouse.y >= 0 && mouse.x < float(pixels.x) && mouse.y < float(pixels.y)
            && bounds.Extend(float(settings.reveal_dp) * scale).Contains(mouse);
        const bool reveal = hovering || bar.targeting || preview.inventory_dragging || bar.row != 0 || root->IsPseudoClassSet("active");
        if (reveal) { bar.reveal_until = now_ms + settings.hide_ms; }
        visible = reveal || now_ms < bar.reveal_until;
    }
    if (bar.visible != visible) {
        bar.visible = visible;
        if (auto* edge = doc->GetElementById("quickbar_edge")) { edge->SetClass("visible", visible); }
    }
    const bool show = visible || !bar.displayed_spells.empty();
    if (show && !doc->IsVisible()) {
        doc->GetElementById("preview_inventory")->SetClass("closed", !preview.inventory_visible);
        doc->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    } else if (!show && !preview.inventory_visible && doc->IsVisible()) {
        doc->Hide();
    }
}

bool cancel_ability_targeting(PlayQuickbar& bar)
{
    if (!bar.targeting) { return false; }
    bar.targeting.reset();
    bar.dirty = true;
    return true;
}

float targeted_ground_radius(const PlayQuickbar& bar)
{
    if (!bar.targeting || bar.blocked) { return 0.f; }
    const auto slot = bar.ability_slots[*bar.targeting];
    return slot && slot <= bar.abilities.size() ? bar.abilities[slot - 1].ground_radius : 0.f;
}

bool target_quickbar_ability(PlayPreviewState& preview, ObjectHandle target, std::optional<glm::vec3> point)
{
    auto& bar = preview.quickbar;
    if (!bar.targeting) { return false; }
    // Consume even misses so a targeting click cannot move, loot or attack.
    update_shortcuts(preview);
    if (!bar.targeting || bar.blocked) { return true; }
    const auto& ability = bar.abilities[bar.ability_slots[*bar.targeting] - 1];
    const bool ground = ability.ground_radius > 0.f;
    if (ground != point.has_value() || (ground ? target != ObjectHandle{} : target.type != ObjectType::creature)) { return true; }
    uint8_t flags = ability.hostile ? server::sim_command_flag_hostile : 0;
    if (ground) { flags |= server::sim_command_flag_has_point; }
    if (bar.live) {
        auto& live = *bar.live;
        if (live.controlled_actor != bar.actor || live.paused || live_controlled_actor_dead(live)
            || live_conversation_active(live) || live.phase != LiveSessionPhase::ready) {
            cancel_ability_targeting(bar);
            return true;
        }
        if (!ground) {
            const auto it = live.actor_index_by_handle.find(target.to_ull());
            if (it == live.actor_index_by_handle.end()) { return true; }
            const auto& pose = live.actors[it->second].current;
            if ((pose.pose_flags & server::pose_flag_dead) || (pose.hp_max > 0 && pose.hp_current <= 0)
                || ability.hostile != is_live_hostile(live, target)) { return true; }
        }
        const LiveActionRequest request{.kind = server::SimCommandKind::use_ability, .target = target, .point = point.value_or(glm::vec3{}), .param0 = ability.domain, .param1 = ability.ability, .param2 = ability.source, .flags = flags};
        if (!enqueue_live_actions(live, {&request, 1}).enqueued) { return true; }
    } else if (preview.session.actor() != bar.actor || !preview.session.queue_ability({.target = target, .point = point.value_or(glm::vec3{}), .param0 = ability.domain, .param1 = ability.ability, .param2 = ability.source, .kind = server::SimCommandKind::use_ability, .flags = flags})) {
        return true;
    }
    cancel_ability_targeting(bar);
    return true;
}

bool preview_shortcut_modifier(const QuickbarSettings& settings, uint16_t modifiers)
{
    return held_modifiers(modifiers) == settings.preview_modifier;
}

bool play_quickbar_key(PlayPreviewState& preview, uint32_t key, uint16_t modifiers)
{
    auto& bar = preview.quickbar;
    const auto& settings = bar.settings;
    if (bar.blocked || !settings.enabled || bar.actor == ObjectHandle{}) { return false; }
    const auto column = std::ranges::find(settings.keys, key);
    const auto row = std::ranges::find(settings.modifiers, held_modifiers(modifiers));
    if (row == settings.modifiers.end() || column == settings.keys.end()) { return false; }
    activate_shortcut(preview, (row - settings.modifiers.begin()) * server::quickbar_columns + (column - settings.keys.begin()));
    return true;
}

bool handle_quickbar_event(PlayPreviewState& preview, Rml::Event& event)
{
    auto* element = event.GetTargetElement();
    if (!element || !preview.quickbar.visible) { return false; }
    auto& bar = preview.quickbar;
    const auto& type = event.GetType();
    if (!element->IsClassSet("quickslot")) { return false; }
    const auto index = element->GetAttribute<int>("data-quickslot", -1);
    if (index < 0 || size_t(index) >= bar.items.size()) { return true; }
    if (type == "mouseup" && event.GetParameter<int>("button", -1) == 1 && !preview.inventory_dragging) {
        if (bar.bindings[index].item != ObjectHandle{}) { bind_item(preview, index, {}); }
    } else if (type == "click") {
        activate_shortcut(preview, index);
    } else if (type == "dragover" || type == "dragmove" || type == "dragout" || type == "dragdrop") {
        const auto& drag = preview.inventory_dragging;
        const bool accept = drag && !drag->from_loot() && drag->requested_page < 0 && !preview.pending_item
            && preview.inventory_actor == bar.actor && preview.live_inventory == bar.live;
        element->SetClass("inventory_drop_target", accept && (type == "dragover" || type == "dragmove"));
        if (type != "dragdrop" || !accept) { return true; }
        const auto& rows = preview.inventory_rows;
        const auto assign = [&](const auto& row) {
            bind_item(preview, index, {row.item, std::string{rows.text_view(row.name)}, drag->icon_source, row.width, row.height});
        };
        if (drag->slot >= 0 && size_t(drag->slot) < rows.equipment.size() && rows.equipment[drag->slot].item == drag->item) {
            assign(rows.equipment[drag->slot]);
        } else if (const auto row = std::ranges::find(rows.inventory, drag->item, &InventoryRow::item); row != rows.inventory.end()) {
            assign(*row);
        }
    } else {
        return false;
    }
    return true;
}

} // namespace nw::toolset
