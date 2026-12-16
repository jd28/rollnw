#pragma once

#include "../objects/ObjectInspection.hpp"
#include "../objects/ObjectList.hpp"
#include "../objects/ScalarVariables.hpp"
#include "propset_replication.hpp"
#include "rule_catalogues.hpp"
#include "tile_bindings.hpp"
#include "view_data.hpp"

#include <span>

namespace nw::server {

constexpr uint16_t view_protocol_version = 1;
// Syntax only: one of the nine native standalone document types, valid full handle.
// Registration, liveness and permission are host admission checks.
bool standalone_view_scope(ObjectHandle value) noexcept;
constexpr size_t inventory_view_bytes_limit = 128 * 1024;
constexpr size_t item_icon_view_bytes_limit = 8 * 1024 * 1024;
constexpr size_t propset_manifest_view_bytes_limit = 32 + propset_manifest_bytes_limit;
constexpr size_t propset_baseline_view_bytes_limit = 32 + smalls::propset_snapshot_bytes_limit;
constexpr size_t rule_catalogue_view_bytes_limit = 1024 * 1024;
constexpr size_t information_records_bytes_limit = 1024 * 1024;
constexpr size_t object_view_bytes_limit = 52;

struct ViewContext {
    uint64_t world = 0, subscription = 0, sequence = 0;
    bool operator==(const ViewContext&) const = default;
};
struct ObjectVisualSnapshot {
    ViewContext context;
    ObjectHandle scope{};
    ViewObjectRows view;
    bool operator==(const ObjectVisualSnapshot&) const = default;
};
// RNWV v1 kind 19: context, scope:u64, existing selected object/model/light
// columns; flag 1 appends toolset overlays. Scope is Area or a placed object.
// 1..128 selected objects, <=16 MiB encoded/owned batch; existing range/asset
// bounds apply. Preserves requested order. No membership change or authority.
// <=16 aligned input/output rows, atomic publication; rejects trailing bytes.
bool validate_object_visuals(std::span<const ObjectVisualSnapshot> input, std::string& error);
bool encode_object_visuals(std::span<const ObjectVisualSnapshot>, std::span<std::string>, std::string& error);
bool decode_object_visuals(std::span<const std::string_view>, std::span<ObjectVisualSnapshot>, std::string& error);

struct AreaViewSnapshot {
    ViewContext context;
    ViewArea view;
    // Toolset-only area v2 extension; position + 1 is the public tile field ID.
    // Empty metadata keeps v1 bytes. Descriptions never grant edit permission.
    uint64_t tile_generation = 0;
    std::vector<TileFieldDescription> tile_fields;
};
struct AreaSpatialRow {
    ObjectHandle object{};
    glm::vec3 position{0.0f}, orientation{0.0f}, scale{1.0f};
    bool operator==(const AreaSpatialRow&) const = default;
};
struct AreaSpatialDelta {
    ViewContext context;
    uint64_t baseline = 0;
    ObjectHandle area{};
    std::vector<AreaSpatialRow> objects;
    bool operator==(const AreaSpatialDelta&) const = default;
};
constexpr size_t area_spatial_delta_rows_limit = 16;
struct AreaTileDeltaRow {
    uint32_t index = 0;
    AreaTile tile;
    bool operator==(const AreaTileDeltaRow&) const = default;
};
struct AreaMembershipDelta {
    ViewContext context;
    uint64_t baseline = 0;
    ObjectHandle area{};
    std::vector<ObjectHandle> removed;   // Sorted by packed handle; unique and disjoint from inserted.
    ViewObjectRows inserted;             // Selected display rows, never authored object archives.
    std::vector<AreaTileDeltaRow> tiles; // v2: same atomic cut, fixed grid; empty retains v1.
    bool operator==(const AreaMembershipDelta&) const = default;
};
constexpr size_t area_membership_delta_rows_limit = 128;
constexpr size_t area_membership_delta_bytes_limit = view_bytes_limit;
// RNWV v1 kind 18: context, baseline:u64, area:u64, removal count:u32 +
// handles:u64, then the existing Area object/model/light rows. Flag 1 adds
// existing toolset overlay buffers. No tiles, environment or profile rule data.
// v2 appends nonempty counted tile rows in the existing kind-17 layout.
// 1..128 total changed owners; atomic batch publication, no implicit permission.
bool encode_area_membership_deltas(std::span<const AreaMembershipDelta> input, std::span<std::string> output, std::string& error);
// Same bounded validation as encoding, without materializing wire bytes.
bool validate_area_membership_deltas(std::span<const AreaMembershipDelta> input, std::string& error);
bool decode_area_membership_deltas(std::span<const std::string_view> input, std::span<AreaMembershipDelta> output, std::string& error);
// Previously decoded installed snapshots plus exact correlated deltas. Preparation
// owns replacement display buffers only, preserves survivor order and appends
// inserted rows. <=16 batches, <=16 MiB aggregate staged owned storage. No tile
// grid/environment/metadata copying. Optional tile rows are validated against
// the installed grid before publication. Reject unknown removals, existing inserted
// handles, stale context and invalid ranges; every output stays unchanged on error.
// Owner-thread callers may prepare render resources before publishing these rows.
bool prepare_area_membership_deltas(std::span<const AreaMembershipDelta> input,
    std::span<const AreaViewSnapshot> installed, std::span<ViewObjectRows> output, std::string& error);
bool apply_area_membership_deltas(std::span<const AreaMembershipDelta> input,
    std::span<AreaViewSnapshot> output, std::string& error);
struct AreaTileDelta {
    ViewContext context;
    uint64_t baseline = 0;
    ObjectHandle area{};
    std::vector<AreaTileDeltaRow> tiles;
    bool operator==(const AreaTileDelta&) const = default;
};
constexpr size_t area_tile_delta_rows_limit = 2048;
constexpr size_t area_tile_delta_bytes_limit = 52 + 27 * area_tile_delta_rows_limit;
// RNWV v1 kind 17: context, baseline:u64, area:u64, count:u32, then
// sorted unique index:u32 + 19-byte tile rows. An optional liquid:u32 tail
// per tile is signaled by kind 17 bit 0, kind 18 bit 1 or kind 1 bit 4.
// All outputs remain unchanged on any failure. Publication needs explicit opt-in.
bool encode_area_tile_deltas(std::span<const AreaTileDelta> input, std::span<std::string> output, std::string& error);
bool decode_area_tile_deltas(std::span<const std::string_view> input, std::span<AreaTileDelta> output, std::string& error);
bool validate_area_tile_deltas(std::span<const AreaTileDelta> input, std::span<const AreaViewSnapshot> output, std::string& error);
bool apply_area_tile_deltas(std::span<const AreaTileDelta> input, std::span<AreaViewSnapshot> output, std::string& error);
constexpr size_t area_spatial_delta_bytes_limit = 52 + 44 * area_spatial_delta_rows_limit;
// RNWV v1 kind 16: header, baseline:u64, area:u64, count:u32, then 44-byte
// object:u64/position:3f32/orientation:3f32/scale:3f32 rows. Publication requires subscription opt-in.
bool encode_area_spatial_deltas(std::span<const AreaSpatialDelta> input, std::span<std::string> output, std::string& error);
bool decode_area_spatial_deltas(std::span<const std::string_view> input, std::span<AreaSpatialDelta> output, std::string& error);
// Previously validated baselines, exact cut and existing owners only. Rejects
// dependent toolset geometry. Every output stays unchanged on batch failure.
bool apply_area_spatial_deltas(std::span<const AreaSpatialDelta> input, std::span<AreaViewSnapshot> output, std::string& error);
// The same baseline/owner/geometry checks without modifying installed snapshots.
// Owner-thread consumers may preflight scene installation before applying rows.
bool validate_area_spatial_deltas(std::span<const AreaSpatialDelta> input, std::span<const AreaViewSnapshot> output, std::string& error);
// Root identity/lifetime only; properties and visuals use selected queries.
struct ObjectViewSnapshot {
    ViewContext context;
    ObjectHandle object{};
    uint32_t document = 0;
    uint64_t revision = 0;
    bool operator==(const ObjectViewSnapshot&) const = default;
};
// RNWV v1 kind 15: context (32 bytes), object:u64, document:u32, revision:u64.
// Standalone root types only, catalog ID 1..100000, revision 1..INT64_MAX.
// Equal <=16 input/output rows, atomic publication on validation/codec failure.
bool encode_object_views(std::span<const ObjectViewSnapshot> input, std::span<std::string> output, std::string& error);
bool decode_object_views(std::span<const std::string_view> input, std::span<ObjectViewSnapshot> output, std::string& error);
struct InspectionViewSnapshot {
    ViewContext context;
    ObjectHandle scope{};
    std::vector<ObjectInspection> views;
    uint64_t generation = 0, manifest_subscription = 0;
    std::vector<NamedInspection> information; // Named variant only; explicit Module, Area or standalone scope.
    bool operator==(const InspectionViewSnapshot&) const = default;
};
struct ModuleViewSnapshot {
    ViewContext context;
    std::string name;
    ObjectInspection view;
    bool operator==(const ModuleViewSnapshot&) const = default;
};
struct ListViewSnapshot {
    ViewContext context;
    ObjectHandle scope{};
    std::vector<ObjectListPage> pages;
    bool operator==(const ListViewSnapshot&) const = default;
};
struct VariableViewSnapshot {
    ViewContext context;
    ObjectHandle scope{}; // Module, Area or standalone; never an implicit descendant grant.
    std::vector<ScalarVariablePage> pages;
    bool operator==(const VariableViewSnapshot&) const = default;
};

struct InventoryPageSnapshot {
    ViewContext context;
    ObjectHandle scope{};
    std::vector<WorkspaceInventoryPage> pages;
    bool operator==(const InventoryPageSnapshot&) const = default;
};

struct ItemIconViewSnapshot {
    ViewContext context;
    ObjectHandle scope{};
    WorkspaceItemIcons icons;
};

struct PropsetManifestView {
    ViewContext context;
    PropsetManifest manifest;
    bool operator==(const PropsetManifestView&) const = default;
};
struct PropsetBaselineView {
    ViewContext context;
    PropsetBaseline baseline;
    bool operator==(const PropsetBaselineView&) const = default;
};

struct RuleCatalogueManifestView {
    ViewContext context;
    uint64_t generation = 0;
    std::vector<RuleCatalogue> catalogues;
    bool operator==(const RuleCatalogueManifestView&) const = default;
};
struct RuleCataloguePageValues {
    uint32_t catalogue = 0, page = 0;
    std::vector<int32_t> integers;
    std::vector<float> reals;
    std::vector<uint8_t> booleans;
    std::vector<std::string> strings;
    bool operator==(const RuleCataloguePageValues&) const = default;
};
struct RuleCataloguePagesView {
    ViewContext context;
    uint64_t generation = 0, manifest_subscription = 0;
    std::vector<RuleCataloguePageValues> pages;
    bool operator==(const RuleCataloguePagesView&) const = default;
};
struct InformationRecordPage {
    std::vector<int32_t> integers;
    std::vector<float> reals;
    std::vector<uint8_t> booleans;
    std::vector<std::string> strings;
    std::vector<ObjectHandle> objects; // Identity only; no implicit client grant.
    bool operator==(const InformationRecordPage&) const = default;
};
struct InformationRecordValues {
    InformationRecordSelection selection;
    uint32_t total = 0;
    std::vector<InformationRecordPage> pages; // Complete ordered 128-row pages; one page when empty.
    bool operator==(const InformationRecordValues&) const = default;
};
struct InformationRecordsView {
    ViewContext context;
    ObjectHandle scope{};
    uint64_t generation = 0, manifest_subscription = 0, catalogue_generation = 0;
    std::vector<InformationRecordValues> results;
    bool operator==(const InformationRecordsView&) const = default;
};
struct ViewInterestMessage;
// RNWV kind 14; 1..16 complete selections, <=65536 rows each, <=1 MiB wire/owned
// per response and <=16 MiB per codec batch. Pages contain typed buffers only.
// Syntax decoding is not installation: validate against the live manifest and
// exact pending request before exposing values. All failures preserve outputs.
bool encode_information_records(std::span<const InformationRecordsView> input, std::span<std::string> output, std::string& error);
bool decode_information_records(std::span<const std::string_view> input, std::span<InformationRecordsView> output, std::string& error);
bool validate_information_records(const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, std::string& error);

// RNWV v1 kinds 12/13. Manifest describes <=16 sorted (name,language)
// projections, <=64 flat scalar/fixed columns each. Pages carry only IDs and
// typed buffers; their exact lengths and keys require manifest validation.
// <=1 MiB wire/owned per view, <=16 views/16 MiB per atomic codec batch.
// No local rules, objects, TypeIDs or field offsets are needed by the receiver.
bool encode_rule_catalogue_manifests(std::span<const RuleCatalogueManifestView> input, std::span<std::string> output, std::string& error);
bool decode_rule_catalogue_manifests(std::span<const std::string_view> input, std::span<RuleCatalogueManifestView> output, std::string& error);
bool encode_rule_catalogue_pages(std::span<const RuleCataloguePagesView> input, std::span<std::string> output, std::string& error);
bool decode_rule_catalogue_pages(std::span<const std::string_view> input, std::span<RuleCataloguePagesView> output, std::string& error);
bool validate_rule_catalogue_manifests(std::span<const RuleCatalogueManifestView> input, std::string& error);
// One connection response contains a batch of requested pages, in exact order.
// Checks live manifest identity, page shapes and unique keys within each catalogue
// in this batch. Cache installation additionally checks previously acquired keys.
bool validate_rule_catalogue_pages(const RuleCatalogueManifestView& manifest,
    std::span<const RuleCatalogueRequest> requests, const RuleCataloguePagesView& input, std::string& error);

// Trusted server adapters. No new admission: page requests use the frozen store's
// exact host grants/audience checks. Output changes only after complete validation.
bool describe_rule_catalogue_manifests(std::span<const RuleCatalogues> input, std::span<const ViewContext> contexts,
    std::span<RuleCatalogueManifestView> output, std::string& error);
bool capture_rule_catalogue_pages(const RuleCatalogues& input, smalls::PropsetClient client,
    std::span<const uint32_t> admitted, std::span<const RuleCatalogueRequest> requests,
    ViewContext context, uint64_t manifest_subscription, RuleCataloguePagesView& output, std::string& error);

// RNWV v1 kinds 8/9: 32-byte context envelope + versioned RNPS/RNPB payload.
// Inner world must match; baseline source sequence equals context sequence.
// Structural receipt only. Installation also requires the advertised manifest,
// exact admitted key/request and a current connection, without local rule code.
bool encode_propset_manifest_views(std::span<const PropsetManifestView> input, std::span<std::string> output, std::string& error);
bool decode_propset_manifest_views(std::span<const std::string_view> input, std::span<PropsetManifestView> output, std::string& error);
bool encode_propset_baseline_views(std::span<const PropsetBaselineView> input, std::span<std::string> output, std::string& error);
bool decode_propset_baseline_views(std::span<const std::string_view> input, std::span<PropsetBaselineView> output, std::string& error);

// Complete shared snapshot payloads, before bounded frame compression/transport.
// World is any nonzero u64 (the host uses all 64 random bits). Subscription is
// nonzero and <= INT64_MAX; sequence is <= INT64_MAX and may be zero.
// Little-endian RNWV v1; no raw C++ layout or workspace persistence fields.
// Toolset overlays are a separate optional section, absent for ordinary drawing.
// This validates syntax and complete row relationships, not current interest,
// permissions, resource availability or sequence freshness.
// <=16 payloads and <=16 MiB wire/owned output per batch.
// Length/count checks precede allocation. All rows stage before
// atomic publication; any error leaves every old output intact and sets error.
// Inputs borrow caller storage; outputs own values, including after services die.
// Same schema and aggregate limits, without constructing wire payloads.
bool validate_area_views(std::span<const AreaViewSnapshot> input, std::string& error);

bool encode_area_views(std::span<const AreaViewSnapshot> input, std::span<std::string> output, std::string& error);
bool decode_area_views(std::span<const std::string_view> input, std::span<AreaViewSnapshot> output, std::string& error);

// RNWV v1 kind 3: context, area:u64, count:u32, then ordered selections
// (handle:u64/surface:u8/language:u32) and row count/u32-length UTF-8 strings.
// 1..16 selections, <=128 presented rows each, <=16 KiB per string, no NUL.
// Each snapshot's wire and owned storage <=1 MiB; batch <=16 / <=16 MiB.
// Callers additionally correlate area/selections with the admitted request.
// RNWV v2 kind 3: context/scope, generation:u64/manifest_subscription:u64, then
// named selections (handle:u64, u32-length name, client:u8, language:u32) and the
// same row cells. Mutually exclusive with v1 fixed views; same row/storage bounds.
bool encode_inspection_views(std::span<const InspectionViewSnapshot> input, std::span<std::string> output, std::string& error);
bool decode_inspection_views(std::span<const std::string_view> input, std::span<InspectionViewSnapshot> output, std::string& error);

// RNWV v1 kind 4: context, area:u64, page count:u32; each page carries
// owner:u64/surface:u8/language/first/count/total/row_count:u32, then member:u64
// and four u32-length UTF-8 cells per row. 1..16 pages, <=128 rows/page,
// <=16 KiB/cell, <=1 MiB wire/owned snapshot, <=16 MiB batch. Syntax only:
// consumers must correlate the exact requested selections and source sequence.
// Surface 1: Store/Item members, four cells. Surface 2: Encounter/invalid member,
// three cells; surface 3: Sound/invalid member, one cell. Unused cells empty.
// Value rows use first+index identity within that owner/surface/sequence only.
// Surface 4: Item/invalid member, then enabled_mask:u8 (bit 0 required; bits 1..3
// optional) before four cells. This tagged row variant leaves surfaces 1..3
// unchanged. Availability is presentation data, never an edit grant.
bool encode_list_views(std::span<const ListViewSnapshot> input, std::span<std::string> output, std::string& error);
bool decode_list_views(std::span<const std::string_view> input, std::span<ListViewSnapshot> output, std::string& error);

// RNWV v1 kind 5: context, u32-length authored name, one Module/details selection
// (handle:u64/surface:u8/language:u32), row count and existing inspection cells.
// Name/cells <=16 KiB UTF-8 without NUL, <=128 presented rows, <=1 MiB snapshot;
// <=16 snapshots / <=16 MiB batch. No area graph or duplicate dependency manifest.
bool validate_module_views(std::span<const ModuleViewSnapshot> input, std::string& error);
bool encode_module_views(std::span<const ModuleViewSnapshot> input, std::span<std::string> output, std::string& error);
bool decode_module_views(std::span<const std::string_view> input, std::span<ModuleViewSnapshot> output, std::string& error);

// RNWV v1 kind 6: context, scope:u64, page count:u32; each page carries
// owner:u64/first/count/total/row_count:u32. Rows: u32-length name, type:u8,
// present_types:u8, then only the selected i32/f32/u32-length string value.
// 1..16 pages, <=128 rows/page, <=16 KiB UTF-8/no-NUL text, <=1 MiB wire/owned
// snapshot; <=16 snapshots/16 MiB batch. Scope is Module or Area; Module pages
// belong to that Module only. Native area ownership and exact source sequence
// are admission/consumer checks. Values retain native scalar types and bits.
bool validate_variable_views(std::span<const VariableViewSnapshot> input, std::string& error);
bool encode_variable_views(std::span<const VariableViewSnapshot> input, std::span<std::string> output, std::string& error);
bool decode_variable_views(std::span<const std::string_view> input, std::span<VariableViewSnapshot> output, std::string& error);

// RNWV v2 kind 10: context, Area handle, 1..16 selected pages. Each page has
// owner:u64, selected/page_count/rows/columns:u8, 18 equipment handles:u64,
// then up to rows*columns cells (Item:u64, source_index:u32, row/column/width/
// height:u8, infinite:u8). Page world is the envelope world on decode.
// All-zero dimensions mean no native grid: selection 0, no cells, independently
// valid equipment. v1 positive grids remain readable; zero dimensions in v1 reject.
// <=128 KiB wire and owned storage per snapshot, <=16/16 MiB per batch.
// Syntax only: exact native membership, scope, source sequence, authorization
// and current subscription are checked by interest admission and installation.
bool validate_inventory_views(std::span<const InventoryPageSnapshot> input, std::string& error);
bool encode_inventory_views(std::span<const InventoryPageSnapshot> input, std::span<std::string> output, std::string& error);
bool decode_inventory_views(std::span<const std::string_view> input, std::span<InventoryPageSnapshot> output, std::string& error);

// RNWV v1 kind 11: context, Area handle, variant:u8, 1..128 ordered Item
// handle/range rows, then 0..768 contiguous layer rows. A layer carries two
// bounded resource names, ten PLT colors, part:i32 and flags:u8. No texture
// bytes or profile choice are serialized. <=8 MiB wire/owned per snapshot;
// existing <=16 snapshots/16 MiB aggregate bounds apply. Authorization,
// source sequence and page membership are enforced by the later interest path.
bool validate_item_icon_views(std::span<const ItemIconViewSnapshot> input, std::string& error);
bool encode_item_icon_views(std::span<const ItemIconViewSnapshot> input, std::span<std::string> output, std::string& error);
bool decode_item_icon_views(std::span<const std::string_view> input, std::span<ItemIconViewSnapshot> output, std::string& error);

} // namespace nw::server
