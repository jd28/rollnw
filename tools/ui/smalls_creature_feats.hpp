#pragma once

#include <nw/objects/ObjectHandle.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::smalls {
struct Runtime;
}

namespace nw::toolset {

struct CreatureFeatTextSlice {
    uint32_t offset = 0;
    uint32_t length = 0;
};

struct CreatureFeatRow {
    uint32_t feat_id = 0;
    CreatureFeatTextSlice name;
    bool assigned = false;
};

enum class CreatureFeatViewStatus : uint8_t {
    empty,
    ready,
    invalid_object,
    invalid_data,
};

struct CreatureFeatViewSnapshot {
    ObjectHandle object{};
    CreatureFeatViewStatus status = CreatureFeatViewStatus::empty;
    std::vector<CreatureFeatRow> rows;
    std::string text;
    std::string diagnostic;
    uint32_t assigned_count = 0;
    bool read_only = false;

    [[nodiscard]] std::string_view text_view(CreatureFeatTextSlice slice) const noexcept;
};

struct CreatureFeatDefinition {
    int32_t id = 0, name_strref = 0;
};

// Complete sorted/unique definitions and assignments -> owned visible rows.
// No native object or Runtime lookup. <=65536 rows/assignments, <=16 MiB row/text
// storage; failure preserves output. Names use the installed string service.
bool build_creature_feat_rows(std::span<const CreatureFeatDefinition> definitions,
    std::span<const uint32_t> assigned, ObjectHandle object, std::string_view query,
    bool read_only, CreatureFeatViewSnapshot& output, std::string& error);

// Builds the visible rules projection from the live CreatureStats feat array.
// The query is ASCII case-insensitive; an empty query includes every valid rule.
void build_creature_feat_rows(smalls::Runtime& runtime,
    ObjectHandle active_object,
    std::string_view query,
    CreatureFeatViewSnapshot& output);

} // namespace nw::toolset
