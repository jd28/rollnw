#pragma once

#include <nlohmann/json_fwd.hpp>

#include <span>
#include <string>

namespace nwn1 {
// Cold compatibility transform, not a live component or authoring permission.
// <=16 legacy ability_loadout arrays, <=65536 aggregate rows. Each source row
// has exactly source/tier/slot/ability/modifier (i32) and flags (u32).
// Produces profile SpellEntry rows: class_id/spell_level/slot/spell_id/metamagic
// and signed flags preserving all 32 bits. Canonical source/tier/slot/ability
// order; duplicate known spells or prepared slots reject. Empty arrays stay empty.
// No runtime/objects/files touched. Matching output count, full batch atomicity;
// output owns its JSON and survives source destruction. Input/output may alias.
bool migrate_legacy_spellbook_rows(std::span<const nlohmann::json> input,
    std::span<nlohmann::json> output, std::string& error);
// Cold object-envelope adapter over already parsed, size/depth-bounded sources.
// The document loader owns those bounds (<=16 MiB/document, <=64 MiB batch).
// <=16 object envelopes; callers enumerate nested objects through their existing
// graph traversal, not by recursively applying this adapter to whole documents.
// Output null means unchanged: retain the original envelope. Otherwise output
// owns a replacement with components.ability_loadout removed and
// nwn1.propsets.CreatureSpellbook.entries installed. All unrelated data survives.
// Both old/new entries reject, even when empty. Unknown/malformed legacy rows
// reject through the row converter. New-only data uses ordinary deserialization.
// Old native creature envelopes (declaring nwn1.propsets.CreatureDescriptor)
// without either spellbook representation gain an empty entries array. Other
// object types stay unchanged; malformed existing new sections are not repaired.
// Failure preserves every output; no native/file mutation. Input/output may alias.
bool migrate_creature_spellbook_archives(std::span<const nlohmann::json> input,
    std::span<nlohmann::json> output, std::string& error);
} // namespace nwn1
