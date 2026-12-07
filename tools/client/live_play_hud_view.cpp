#include "live_play_hud_view.hpp"
#include "client_input.hpp"

#include <RmlUi/Core.h>
#include <fmt/format.h>

#include <charconv>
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
        if (id == "live_hud_journal_toggle" || id == "live_hud_journal_close") {
            (void)toggle_live_play_hud_journal(hud_);
            event.StopPropagation();
            return;
        }
        if (id == "live_hud_conv_abort") {
            (void)abort_live_play_hud_conversation(session_, hud_);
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

void sync_live_play_hud_document(LivePlayHudView& view, const LivePlayHudState& hud, bool active)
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
    view.visible = true;
    if (!doc->IsVisible()) {
        doc->Show();
    }
    if (!newly_shown && view.synced_revision == hud.revision) {
        return;
    }
    view.synced_revision = hud.revision;

    if (auto* area = doc->GetElementById("live_hud_area")) {
        area->SetInnerRML(hud.area_resref.empty() ? "-" : encode_rml(hud.area_resref));
    }
    if (auto* vitals = doc->GetElementById("live_hud_vitals")) {
        if (hud.has_vitals) {
            vitals->SetInnerRML(fmt::format("{} / {}", hud.hp_current, hud.hp_max));
            const bool low_hp = hud.hp_max > 0 && hud.hp_current * 4 <= hud.hp_max;
            vitals->SetClass("low_hp", low_hp);
        } else {
            vitals->SetInnerRML("-- / --");
            vitals->SetClass("low_hp", false);
        }
    }
    if (auto* actors = doc->GetElementById("live_hud_actors")) {
        actors->SetInnerRML(fmt::format("{}", hud.actor_count));
    }
    if (auto* badge = doc->GetElementById("live_hud_status_badge")) {
        badge->SetInnerRML(encode_rml(hud.status_badge));
        const bool is_error = hud.session_phase == LiveSessionPhase::failed;
        const bool is_warning = !is_error
            && (hud.resync_in_progress || hud.paused
                || hud.session_phase != LiveSessionPhase::ready
                || hud.status_badge != "Connected");
        badge->SetClass("error", is_error);
        badge->SetClass("warning", is_warning);
    }
    if (auto* journal_btn = doc->GetElementById("live_hud_journal_toggle")) {
        journal_btn->SetClass("active", hud.journal_open);
    }
    if (auto* diag = doc->GetElementById("live_hud_diagnostic")) {
        diag->SetInnerRML(encode_rml(hud.diagnostic));
        diag->SetClass("visible", !hud.diagnostic.empty());
    }

    if (auto* conv = doc->GetElementById("live_hud_conversation")) {
        conv->SetClass("visible", hud.conversation_visible);
        if (hud.conversation_visible) {
            if (auto* speaker = doc->GetElementById("live_hud_speaker")) {
                speaker->SetInnerRML(encode_rml(hud.speaker_tag));
            }
            if (auto* role = doc->GetElementById("live_hud_role_badge")) {
                role->SetInnerRML(encode_rml(hud.conversation_role_badge));
                role->SetClass("observer", !hud.can_select_reply);
            }
            if (auto* entry = doc->GetElementById("live_hud_entry_text")) {
                entry->SetInnerRML(encode_rml(hud.entry_text));
            }
            if (auto* replies = doc->GetElementById("live_hud_replies")) {
                std::string markup;
                for (size_t i = 0; i < hud.replies.size(); ++i) {
                    const auto& row = hud.replies[i];
                    const std::string label = fmt::format("{}. {}", i + 1, row.text);
                    if (hud.can_select_reply) {
                        markup += fmt::format(
                            "<button class=\"live_hud_reply\" type=\"button\" data-reply=\"{}\">{}</button>",
                            row.reply_index, encode_rml(label));
                    } else {
                        markup += fmt::format(
                            "<button class=\"live_hud_reply disabled\" type=\"button\" disabled=\"disabled\" data-reply=\"{}\">{}</button>",
                            row.reply_index, encode_rml(label));
                    }
                }
                replies->SetInnerRML(markup);
            }
            if (auto* abort_btn = doc->GetElementById("live_hud_conv_abort")) {
                if (hud.can_select_reply) {
                    abort_btn->RemoveAttribute("disabled");
                    abort_btn->SetClass("disabled", false);
                } else {
                    abort_btn->SetAttribute("disabled", "disabled");
                    abort_btn->SetClass("disabled", true);
                }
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
                        markup += fmt::format(
                            "<div class=\"live_hud_journal_row{}\">"
                            "<div class=\"live_hud_journal_title\"><span>{}</span><span>#{}</span></div>"
                            "<div class=\"live_hud_journal_meta\">"
                            "<span class=\"{}\">{}</span>"
                            "<span>XP: {}</span>"
                            "</div></div>",
                            row.completed ? " completed" : "",
                            encode_rml(row.quest_tag),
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
    return point_within_element(view.document, "live_hud_status_bar", point)
        || point_within_element(view.document, "live_hud_conversation", point)
        || point_within_element(view.document, "live_hud_journal", point)
        || point_within_element(view.document, "live_hud_diagnostic", point);
}

} // namespace nw::toolset
