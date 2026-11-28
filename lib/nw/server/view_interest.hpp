#pragma once

#include "view_transfer.hpp"

namespace nw::server {

constexpr uint16_t view_interest_version = 1;
constexpr size_t view_interest_message_limit = 78 + object_inspection_batch_limit * (8 + 4 + 256 + 1 + 4);

enum ViewReadCapability : uint32_t { read_area_views = 1,
    // Bit 2 is retired; authored text uses read_information_views.
    read_toolset_views = 4,
    read_inspection_views = 8,
    read_list_views = 16,
    read_module_views = 32,
    read_variable_views = 64,
    // Bit 128 is retired; it is not a valid grant.
    read_propset_views = 256,
    read_information_views = 512,
    read_inventory_views = 1024,
    read_item_icons = 2048,
    read_rule_catalogues = 4096,
    read_object_views = 8192 };
constexpr uint32_t view_read_capabilities_mask = read_area_views | read_toolset_views
    | read_inspection_views | read_list_views | read_module_views | read_variable_views
    | read_propset_views | read_information_views | read_inventory_views
    | read_item_icons | read_rule_catalogues | read_object_views;

enum class ViewInterestOp : uint8_t {
    none = 0,
    open = 1,
    accepted = 2,
    applied = 3,
    close = 4,
    closed = 5,
    rejected = 6,
    resync = 7
};

enum class ViewInterestStatus : uint8_t {
    ok = 0,
    invalid = 1,
    denied = 2,
    stale = 3,
    busy = 4,
    unavailable = 5
};

struct ViewInterestMessage {
    ViewInterestOp op = ViewInterestOp::none;
    ViewTransferKey key;
    uint64_t request = 0;
    ObjectHandle area{};
    bool toolset = false;
    ViewInterestStatus status = ViewInterestStatus::ok;
    std::vector<ObjectInspectionSelection> inspections; // Open/inspection or module only.
    uint64_t source_sequence = 0;                       // Open/list, variables, inventory or baseline; exact source sequence (zero is valid).
    std::vector<ObjectListSelection> lists;             // Open/list only; no implicit member grants.
    ObjectHandle module{};                              // Module scope only; area/object must be empty.
    std::vector<ScalarVariableSelection> variables;     // Open/variables only; no implicit grants.
    uint64_t propset_generation = 0, manifest_subscription = 0;
    std::vector<PropsetRequestedField> propset_fields;        // Open/baseline only; exact granted fields/pages.
    std::vector<NamedInspectionSelection> information;        // Named inspection open only.
    std::vector<WorkspaceInventorySelection> inventory_pages; // Open/inventory only; host admits direct or installed-page owners.
    uint8_t icon_variant = 0;                                 // Open/icon and controls; materialized 0/1 variant.
    std::vector<ObjectHandle> icon_items;                     // Open/icon only; ordered page members or granted standalone Item root.
    uint64_t catalogue_generation = 0;                        // Catalogue identity or propset capture stamp (open zero accepts current).
    std::vector<RuleCatalogueRequest> catalogue_pages;        // Open/catalogue pages only; header world/generation.
    std::vector<InformationRecordSelection> records;          // Open/typed information only; complete selected results.
    ObjectHandle object{};                                    // Standalone scope only; Area/Module must be empty.
    bool spatial_updates = false;                             // Area-only opt-in to repeated spatial delivery.
    bool tile_updates = false;                                // Area-only opt-in, requires spatial_updates.
    bool membership_updates = false;                          // Area-only opt-in (combined membership/tile deltas), requires tile_updates.
    bool operator==(const ViewInterestMessage&) const = default;
};

// Call only after syntax validation when interpreting untrusted messages.
inline ObjectHandle view_scope(const ViewInterestMessage& value) noexcept
{
    return value.object != ObjectHandle{} ? value.object : value.module != ObjectHandle{} ? value.module
                                                                                          : value.area;
}

inline bool named_information(const ViewInterestMessage& value) noexcept
{
    return value.key.kind == ViewKind::inspections && value.propset_generation != 0;
}

inline bool rule_catalogue_kind(ViewKind kind) noexcept
{
    return kind == ViewKind::rule_catalogue_manifest || kind == ViewKind::rule_catalogue_pages;
}

// Both forms share information permissions and native scope; their data shapes
// and profile providers remain distinct. Neither audience is a host read grant.
inline bool derived_information(const ViewInterestMessage& value) noexcept
{
    return named_information(value) || value.key.kind == ViewKind::information_records;
}

// RNVI v1, little endian: magic("RNVI")/version(u16=1)/op(u8)/kind(u8);
// world/subscription/sequence/request/scope(u64 each); flags(u8)/status(u8);
// followed by kind-specific payload (source_sequence, generations, selections).
// Flags bits: 0=toolset, 1=spatial_updates, 2=tile_updates,
// 3=membership_updates, 4=named_information; upper bits must be 0.
// Scope (Area/Module/standalone/empty) is explicit in the scope handle.
// Open uses subscription=sequence=0; replies assign subscription/sequence.
// Request IDs are nonzero and <=INT64_MAX. Any version != 1 rejects.
// <=16 rows per call, atomic output, bounded before allocation. Syntax only.
bool valid_view_interest(const ViewInterestMessage& value, std::string& error);
bool encode_view_interests(std::span<const ViewInterestMessage> input, std::span<std::string> output, std::string& error);
bool decode_view_interests(std::span<const std::string_view> input, std::span<ViewInterestMessage> output, std::string& error);

} // namespace nw::server
