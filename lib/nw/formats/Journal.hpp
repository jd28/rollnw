#pragma once

#include "../i18n/LocString.hpp"
#include "../resources/assets.hpp"
#include "../serialization/Serialization.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>

namespace nw {

struct JournalEntry {
    LocString text;
    uint32_t id = 0;
    uint16_t end = 0; // Non-zero marks quest completion entry.
};

struct JournalCategory {
    String comment;
    Vector<JournalEntry> entries;
    LocString name;
    String tag;
    uint32_t priority = 0;
    uint32_t xp = 0;
    uint16_t picture = 0;
};

struct Journal {
    Journal() = default;
    explicit Journal(const GffStruct gff);
    explicit Journal(const nlohmann::json& archive);

    static constexpr int json_archive_version = 1;
    static constexpr ResourceType::type restype = ResourceType::jrl;

    [[nodiscard]] bool valid() const noexcept { return is_valid_; }

    Vector<JournalCategory> categories;

private:
    bool is_valid_ = true;
};

void serialize(nlohmann::json& archive, const Journal& journal);
bool deserialize(const nlohmann::json& archive, Journal& journal);

} // namespace nw
