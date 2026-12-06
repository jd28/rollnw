#pragma once

namespace nwn1 {

// Explicitly registers NWN1 legacy compatibility and asset adapters (GFF
// object/blueprint import-export, creature spellbook archive migration, and
// NWN1 model-name body-part catalog resolution) with nw-core. Idempotent.
bool register_profile_support() noexcept;

} // namespace nwn1
