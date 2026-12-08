#include "Journal.hpp"

#include "../log.hpp"
#include "../serialization/Gff.hpp"

#include <nlohmann/json.hpp>

namespace nw {

Journal::Journal(const GffStruct gff)
{
    if (!gff.valid()) {
        is_valid_ = false;
        return;
    }

    const size_t sz = gff["Categories"].size();
    categories.reserve(sz);
    for (size_t i = 0; i < sz; ++i) {
        JournalCategory jc;
        auto cat = gff["Categories"][i];
        cat.get_to("Comment", jc.comment);
        cat.get_to("Name", jc.name);
        cat.get_to("Picture", jc.picture);
        cat.get_to("Priority", jc.priority);
        cat.get_to("Tag", jc.tag);
        cat.get_to("XP", jc.xp);

        const auto entry_sz = cat["EntryList"].size();
        jc.entries.reserve(entry_sz);
        for (size_t j = 0; j < entry_sz; ++j) {
            JournalEntry je;
            auto ent = cat["EntryList"][j];
            if (!ent.get_to("End", je.end)
                || !ent.get_to("ID", je.id)
                || !ent.get_to("Text", je.text)) {
                LOG_F(ERROR, "[journal] malformed entry in category {}, entry {}", i, j);
                break;
            }
            jc.entries.push_back(std::move(je));
        }

        categories.push_back(std::move(jc));
    }
    is_valid_ = true;
}

Journal::Journal(const nlohmann::json& archive)
{
    is_valid_ = deserialize(archive, *this);
}

void serialize(nlohmann::json& archive, const Journal& journal)
{
    archive = nlohmann::json::object();
    archive["$type"] = "JRL";
    archive["$version"] = Journal::json_archive_version;

    auto cats = nlohmann::json::array();
    for (const auto& cat : journal.categories) {
        nlohmann::json jcat = nlohmann::json::object();
        jcat["tag"] = cat.tag;
        jcat["name"] = cat.name;
        jcat["comment"] = cat.comment;
        jcat["priority"] = cat.priority;
        jcat["xp"] = cat.xp;
        jcat["picture"] = cat.picture;

        auto entries = nlohmann::json::array();
        for (const auto& ent : cat.entries) {
            nlohmann::json jent = nlohmann::json::object();
            jent["id"] = ent.id;
            jent["end"] = ent.end;
            jent["text"] = ent.text;
            entries.push_back(std::move(jent));
        }
        jcat["entries"] = std::move(entries);
        cats.push_back(std::move(jcat));
    }
    archive["categories"] = std::move(cats);
}

bool deserialize(const nlohmann::json& archive, Journal& journal)
{
    if (!archive.is_object()) {
        return false;
    }
    journal.categories.clear();
    const auto it = archive.find("categories");
    if (it == archive.end()) {
        return true;
    }
    if (!it->is_array()) {
        return false;
    }

    journal.categories.reserve(it->size());
    for (const auto& jcat : *it) {
        if (!jcat.is_object()) {
            return false;
        }
        JournalCategory jc;
        if (jcat.contains("tag") && jcat["tag"].is_string()) {
            jc.tag = jcat["tag"].get<String>();
        }
        if (jcat.contains("name")) {
            jcat["name"].get_to(jc.name);
        }
        if (jcat.contains("comment") && jcat["comment"].is_string()) {
            jc.comment = jcat["comment"].get<String>();
        }
        if (jcat.contains("priority") && jcat["priority"].is_number_unsigned()) {
            jc.priority = jcat["priority"].get<uint32_t>();
        }
        if (jcat.contains("xp") && jcat["xp"].is_number_unsigned()) {
            jc.xp = jcat["xp"].get<uint32_t>();
        }
        if (jcat.contains("picture") && jcat["picture"].is_number_unsigned()) {
            jc.picture = jcat["picture"].get<uint16_t>();
        }
        if (const auto eit = jcat.find("entries"); eit != jcat.end()) {
            if (!eit->is_array()) {
                return false;
            }
            jc.entries.reserve(eit->size());
            for (const auto& jent : *eit) {
                if (!jent.is_object()) {
                    return false;
                }
                JournalEntry je;
                if (jent.contains("id") && jent["id"].is_number_unsigned()) {
                    je.id = jent["id"].get<uint32_t>();
                }
                if (jent.contains("end") && jent["end"].is_number_unsigned()) {
                    je.end = jent["end"].get<uint16_t>();
                }
                if (jent.contains("text")) {
                    jent["text"].get_to(je.text);
                }
                jc.entries.push_back(std::move(je));
            }
        }
        journal.categories.push_back(std::move(jc));
    }
    return true;
}

} // namespace nw
