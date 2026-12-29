#include "live_play_hud_view.hpp"
#include "client_input.hpp"
#include "dialogue_text.hpp"

#include <nw/gameplay/actions.hpp>
#include <nw/rules/combat.hpp>

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementText.h>
#include <fmt/format.h>

#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

namespace nw::toolset {
namespace {

std::string encode_rml(std::string_view text)
{
    return Rml::StringUtilities::EncodeRml(std::string{text});
}

std::optional<uint32_t> parse_u32_attribute(Rml::Element& element, const char* attribute)
{
    const auto text = element.GetAttribute<Rml::String>(attribute, "");
    if (text.empty()) {
        return std::nullopt;
    }
    uint32_t value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

void sync_damage_numbers(Rml::ElementDocument& doc, std::span<const LiveDamageNumber> damage)
{
    auto* layer = doc.GetElementById("live_hud_damage");
    if (!layer) { return; }
    int count = 0;
    for (const auto& hit : damage) {
        if (!std::isfinite(hit.pixel.x) || !std::isfinite(hit.pixel.y)
            || !(hit.progress >= 0 && hit.progress < 1) || hit.amount < 0) { continue; }
        auto* label = layer->GetChild(count);
        if (!label) {
            label = layer->AppendChild(doc.CreateElement("div"));
            label->AppendChild(doc.CreateTextNode(""));
        }
        ++count;
        auto* text = static_cast<Rml::ElementText*>(label->GetFirstChild());
        const auto number = std::to_string(hit.amount);
        if (text->GetText() != number) { text->SetText(number); }
        label->SetClass("incoming", hit.incoming);
        label->SetClass("critical", hit.critical);
        label->SetProperty(Rml::PropertyId::Left, Rml::Property(std::round(hit.pixel.x), Rml::Unit::PX));
        label->SetProperty(Rml::PropertyId::Top, Rml::Property(std::round(hit.pixel.y), Rml::Unit::PX));
        const float alpha = std::min(1.0f, (1.0f - hit.progress) * 3.0f);
        label->SetProperty(Rml::PropertyId::Opacity, Rml::Property(alpha, Rml::Unit::NUMBER));
    }
    while (layer->GetNumChildren() > count) {
        layer->RemoveChild(layer->GetLastChild());
    }
}

} // namespace

void LivePlayHudListener::ProcessEvent(Rml::Event& event)
{
    if (!view_.visible || !view_.document || event.GetType() != "click") {
        return;
    }
    auto* target = event.GetTargetElement();
    if (!target || target->GetOwnerDocument() != view_.document) {
        return;
    }

    for (auto* el = target; el; el = el->GetParentNode()) {
        const auto& id = el->GetId();
        if (id == "live_hud_respawn" || id == "live_hud_wait") {
            event.StopPropagation();
            if (!hud_.show_respawn || !live_controlled_actor_dead(session_)
                || session_.respawn == LiveRespawnState::pending) { return; }
            if (id == "live_hud_wait") {
                session_.respawn = LiveRespawnState::waiting;
            } else {
                const LiveActionRequest request{.kind = server::SimCommandKind::respawn};
                if (!enqueue_live_actions(session_, {&request, 1}).enqueued) {
                    session_.respawn = LiveRespawnState::rejected;
                }
            }
            return;
        }
        if (id == "live_hud_return_launcher") {
            view_.return_to_launcher_requested = true;
            event.StopPropagation();
            return;
        }
        if (id == "live_hud_journal_close") {
            (void)toggle_live_play_hud_journal(hud_);
            event.StopPropagation();
            return;
        }
        if (id == "live_hud_history_toggle") {
            (void)toggle_live_play_hud_history(session_, hud_);
            event.StopPropagation();
            return;
        }
        if (id == "live_hud_conv_abort") {
            (void)leave_live_play_hud_conversation(session_, hud_);
            event.StopPropagation();
            return;
        }
        if (el->IsClassSet("live_hud_reply")) {
            event.StopPropagation();
            if (const auto reply_index = parse_u32_attribute(*el, "data-reply")) {
                (void)select_live_play_hud_reply(session_, hud_, *reply_index);
            }
            return;
        }
    }
}

void sync_live_play_hud_document(LivePlayHudView& view, const LivePlayHudState& hud, bool active,
    int left_offset_px, int bottom_offset_px, std::span<const LiveDamageNumber> damage)
{
    auto* doc = view.document;
    if (!doc) {
        view.visible = false;
        return;
    }
    if (!active) {
        view.visible = false;
        if (doc->IsVisible()) {
            doc->Hide();
        }
        return;
    }

    const bool newly_shown = !view.visible || !doc->IsVisible();
    left_offset_px = std::max(0, left_offset_px);
    bottom_offset_px = std::max(0, bottom_offset_px);
    if (newly_shown || view.synced_left_offset_px != left_offset_px || view.synced_bottom_offset_px != bottom_offset_px) {
        if (auto* root = doc->GetElementById("live_play_hud_root")) {
            root->SetProperty("left", std::to_string(left_offset_px) + "px");
            root->SetProperty("bottom", std::to_string(bottom_offset_px) + "px");
        }
        view.synced_left_offset_px = left_offset_px;
        view.synced_bottom_offset_px = bottom_offset_px;
    }
    view.visible = true;
    if (!doc->IsVisible()) {
        doc->Show();
    }
    // Shaped paragraphs report their final height on first layout. Flush that
    // change once before positioning the reader at the most recent line.
    if (view.scroll_history_to_end) {
        doc->UpdateDocument();
        if (auto* history = doc->GetElementById("live_hud_history")) {
            history->SetScrollTop(history->GetScrollHeight());
        }
        view.scroll_history_to_end = false;
    }
    sync_damage_numbers(*doc, damage);
    if (!newly_shown && view.synced_revision == hud.revision) {
        return;
    }
    view.synced_revision = hud.revision;

    if (auto* panel = doc->GetElementById("live_hud_death")) {
        panel->SetClass("visible", hud.show_respawn && hud.diagnostic.empty());
        if (hud.show_respawn) {
            const bool waiting = hud.respawn == LiveRespawnState::waiting;
            const bool pending = hud.respawn == LiveRespawnState::pending;
            panel->SetClass("waiting", waiting);
            panel->SetClass("pending", pending);
            panel->SetClass("rejected", hud.respawn == LiveRespawnState::rejected);
            doc->GetElementById("live_hud_death_title")->SetInnerRML(waiting ? "Waiting for resurrection" : pending ? "Respawning…"
                                                                                                                    : "You have fallen");
        }
    }
    if (auto* combat = doc->GetElementById("live_hud_combat")) {
        const bool visible = !hud.show_respawn && hud.has_vitals && hud.hp_max > 0 && hud.diagnostic.empty()
            && !hud.conversation_visible && hud.history.empty() && !hud.journal_open;
        combat->SetClass("visible", visible);
        if (visible) {
            std::string markup;
            auto bar = [&](const char* label, int hp, int maximum, const char* style) {
                const int percent = static_cast<int>(100.0 * std::clamp(hp, 0, maximum) / maximum);
                markup += fmt::format("<div class='health_header'><span>{}</span><span>{} / {}</span></div>"
                                      "<div class='health_track'><div class='{}' style='width: {}%'></div></div>",
                    label, std::max(hp, 0), maximum, style, percent);
            };
            bar(hud.hp_current <= 0 ? "Defeated" : "Health", hud.hp_current, hud.hp_max, "health_self");
            if (hud.opponent_max > 0) { bar("Target", hud.opponent_hp, hud.opponent_max, "health_target"); }
            for (const auto& ev : hud.outcomes) {
                if (ev.kind == server::SimEventKind::item_transferred) {
                    markup += ev.value0 == static_cast<int32_t>(gameplay::ActionKind::pickup)
                        ? "<div class='loot'>Item recovered</div>"
                        : "<div class='loot'>Item dropped</div>";
                } else if (ev.kind == server::SimEventKind::attack_resolved) {
                    const bool outgoing = ev.source == hud.controlled_actor;
                    const auto result = static_cast<AttackResult>(ev.value1);
                    const auto text = is_attack_type_miss(result)
                        ? std::string{outgoing ? "You missed" : "Enemy missed"}
                        : fmt::format("{}{} for {}{}", outgoing ? "You hit" : "Enemy hit",
                              result == AttackResult::hit_by_critical ? " critically" : "",
                              ev.value0, ev.value2 ? (outgoing ? " · Defeated" : " · You fell") : "");
                    markup += fmt::format("<div class='{}'>{}</div>", outgoing ? "dealt" : "taken", text);
                }
            }
            markup += "<div class='gear_keys'>[I] Inventory   ·   [J] Journal</div>";
            combat->SetInnerRML(markup);
        }
    }

    if (auto* diag = doc->GetElementById("live_hud_diagnostic")) {
        const bool loading = hud.loading && hud.diagnostic.empty();
        const auto& message = loading ? hud.status_badge : hud.diagnostic;
        if (auto* text = doc->GetElementById("live_hud_diagnostic_text")) {
            text->SetInnerRML(encode_rml(message));
        } else {
            diag->SetInnerRML(encode_rml(message));
        }
        diag->SetClass("loading", loading);
        diag->SetClass("visible", !message.empty());
    }

    if (auto* conv = doc->GetElementById("live_hud_conversation")) {
        const bool reading = !hud.history.empty();
        const bool history_changed = reading != conv->IsClassSet("reading");
        conv->SetClass("visible", hud.conversation_visible || reading);
        conv->SetClass("reading", reading);
        if (history_changed || newly_shown) {
            if (auto* toggle = doc->GetElementById("live_hud_history_toggle")) {
                toggle->SetInnerRML(reading ? "Back <span>Esc</span>" : "History <span>H</span>");
            }
            if (auto* history = doc->GetElementById("live_hud_history")) {
                std::string markup;
                for (const auto& line : hud.history) {
                    markup += fmt::format(
                        "<div class=\"live_hud_line{}\"><div class=\"live_hud_attribution\">{}</div>"
                        "<div>{}</div></div>",
                        line.reply ? " reply" : "", dialogue_text(line.speaker), dialogue_text(line.text));
                }
                history->SetInnerRML(markup);
                view.scroll_history_to_end = reading;
            }
        }
        conv->SetClass("with_journal", hud.journal_open);
        if (hud.conversation_visible && (newly_shown || view.synced_conversation_revision != hud.conversation_revision)) {
            view.synced_conversation_revision = hud.conversation_revision;
            if (auto* turn = doc->GetElementById("live_hud_turn")) {
                turn->SetScrollTop(0.0f);
            }
            if (auto* speaker = doc->GetElementById("live_hud_speaker")) {
                speaker->SetClass("shaped", needs_dialogue_layout(hud.speaker_tag));
                speaker->SetInnerRML(dialogue_text(hud.speaker_tag));
            }
            if (auto* role = doc->GetElementById("live_hud_role_badge")) {
                role->SetInnerRML(encode_rml(hud.conversation_role_badge));
                role->SetClass("observer", !hud.can_select_reply);
            }
            if (auto* previous = doc->GetElementById("live_hud_observed_reply")) {
                previous->SetClass("visible", !hud.observed_reply.empty());
                previous->SetInnerRML(dialogue_text(hud.observed_reply));
            }
            if (auto* entry = doc->GetElementById("live_hud_entry_text")) {
                entry->SetInnerRML(dialogue_text(hud.entry_text));
            }
            if (auto* replies = doc->GetElementById("live_hud_replies")) {
                std::string markup;
                for (size_t i = 0; i < hud.replies.size(); ++i) {
                    const auto& row = hud.replies[i];
                    std::string label;
                    for (const auto* badge : {&row.tag, &row.check}) {
                        if (badge->empty()) { continue; }
                        label += fmt::format("<span class=\"live_hud_choice_tag{}\">{}</span> ",
                            needs_dialogue_layout(*badge) ? " shaped" : "", dialogue_text(*badge));
                    }
                    label += dialogue_text(row.text);
                    if (!row.locked_reason.empty()) {
                        label += fmt::format(" <span class=\"live_hud_choice_locked{}\">{}</span>",
                            needs_dialogue_layout(row.locked_reason) ? " shaped" : "", dialogue_text(row.locked_reason));
                    }
                    const bool disabled = !hud.can_select_reply || !row.locked_reason.empty();
                    markup += fmt::format(
                        "<button class=\"live_hud_reply\" type=\"button\" data-reply=\"{}\"{}>"
                        "<span class=\"live_hud_choice_number\">{}</span><span class=\"live_hud_choice_text\">{}</span></button>",
                        row.reply_index, disabled ? " disabled=\"disabled\"" : "", i + 1, label);
                }
                replies->SetInnerRML(markup);
            }
            if (auto* abort_btn = doc->GetElementById("live_hud_conv_abort")) {
                abort_btn->SetInnerRML(hud.can_select_reply ? "Leave <span>Esc</span>" : "Stop listening <span>Esc</span>");
            }
        }
    }

    if (auto* journal = doc->GetElementById("live_hud_journal")) {
        journal->SetClass("visible", hud.journal_open);
        if (hud.journal_open) {
            if (auto* entries = doc->GetElementById("live_hud_journal_entries")) {
                if (hud.journal_entries.empty()) {
                    entries->SetInnerRML("<div class=\"live_hud_empty\">No journal entries yet.</div>");
                } else {
                    std::string markup;
                    for (const auto& row : hud.journal_entries) {
                        const auto& objective = row.objective;
                        if (!objective.name.empty()) {
                            constexpr std::array scopes{"Personal", "Party", "World"};
                            constexpr std::array outcomes{"Active", "Completed", "Failed", "Abandoned"};
                            if (!objective.valid()) { continue; }
                            markup += fmt::format(
                                "<div class=\"live_hud_journal_row{}\">"
                                "<div class=\"live_hud_journal_title\"><span>{}</span><span>{}</span></div>"
                                "<div class=\"live_hud_objective\">{}{}</div>"
                                "<div class=\"live_hud_journal_meta\"><span>{}</span><span>{} / {}</span></div></div>",
                                row.completed ? " completed" : "", dialogue_text(row.quest_tag), scopes[size_t(objective.scope)],
                                objective.optional ? "Optional · " : "", dialogue_text(objective.name),
                                outcomes[size_t(objective.outcome)], objective.progress, objective.target);
                            continue;
                        }
                        markup += fmt::format(
                            "<div class=\"live_hud_journal_row{}\">"
                            "<div class=\"live_hud_journal_title\"><span>{}</span><span>#{}</span></div>"
                            "<div class=\"live_hud_journal_meta\">"
                            "<span class=\"{}\">{}</span>"
                            "<span>XP: {}</span>"
                            "</div></div>",
                            row.completed ? " completed" : "",
                            dialogue_text(row.quest_tag),
                            row.entry_id,
                            row.completed ? "live_hud_journal_completed" : "",
                            row.completed ? "Completed" : "Active",
                            row.xp_awarded);
                    }
                    entries->SetInnerRML(markup);
                }
            }
        }
    }
}

bool live_play_hud_contains_point(const LivePlayHudView& view, Rml::Vector2f point)
{
    if (!view.visible || !view.document || !view.document->IsVisible()) {
        return false;
    }
    return point_within_element(view.document, "live_hud_death", point)
        || point_within_element(view.document, "live_hud_conversation", point)
        || point_within_element(view.document, "live_hud_journal", point)
        || point_within_element(view.document, "live_hud_diagnostic", point);
}

} // namespace nw::toolset
