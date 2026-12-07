#pragma once

#include "../../objects/ObjectAbilityEdits.hpp"
#include "../../smalls/propset_snapshot.hpp"
#include <nlohmann/json_fwd.hpp>

#include <span>
#include <string>

namespace nw {
struct Creature;
struct GffStruct;
class PreparedObjectFields;
} // namespace nw

namespace nwn1 {

// Cold legacy asset boundary: <=16 creature GFF structs, <=8 ClassList rows
// each, <=65536 aggregate known/prepared source rows. Produces owned canonical
// SpellEntry JSON arrays without touching objects. Duplicate classes merge as in
// the legacy importer; missing spell fields retain empty prepared slots.
// Matching output count; failure preserves every output. Source GFFs must remain
// alive for the call. Malformed/oversized input rejects with contextual errors.
bool read_legacy_creature_spellbooks(std::span<const nw::GffStruct> input,
    std::span<nlohmann::json> output, std::string& error);

// Cold compatibility for the local toolset and legacy exporter. These owned
// rows are snapshots, never a second live store. Capture <=16 owners / 65536
// aggregate rows; failure preserves outputs. Prepared local authoring uses the
// generic record CAS and its <=16384 combined-cell/1 MiB limits.
bool capture_creature_spellbooks(std::span<const nw::ObjectHandle> owners,
    std::span<nw::ObjectAbilityAssignment> output, std::string& error);
// Couple already-admitted primitive edits and spell records in one native token.
// Record-only callers supply current empty field bindings/snapshots. The caller
// must publish/discard before any script, GC, object or service mutation.
bool prepare_creature_spellbooks(std::span<const nw::ObjectAbilityAssignment> input,
    const nw::smalls::PropsetFieldBindings& fields,
    const nw::smalls::PropsetSnapshot& expected, const nw::smalls::PropsetSnapshot& desired,
    nw::PreparedObjectFields& output, std::string& error);

/// Import legacy NWN1 ClassList spellbook rows into the authoritative
/// profile propset. This is a GFF conversion boundary, not runtime ownership.
[[nodiscard]] bool import_creature_ability_loadout_from_gff(
    nw::Creature& creature,
    const nw::GffStruct& archive);

} // namespace nwn1
