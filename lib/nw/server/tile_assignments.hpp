#pragma once

#include "admission.hpp"
#include "tile_bindings.hpp"

namespace nw::server {

class ObjectFieldVersions;
struct TileSlotVersion {
    AreaTileFieldTarget target;
    uint64_t version = 0;
    bool operator==(const TileSlotVersion&) const = default;
};

constexpr size_t tile_assignment_fields_limit = 2048;

struct TileGridIdentity {
    ObjectHandle owner{};
    int32_t width = 0, height = 0;
    Resref tileset;
    bool operator==(const TileGridIdentity&) const = default;
};
struct TileAssignment {
    TileFieldTarget target;
    uint64_t version = 0;
    int32_t expected = 0, desired = 0;
    bool operator==(const TileAssignment&) const = default;
};
struct TileAssignmentBatch {
    uint64_t world = 0, generation = 0;
    std::vector<TileGridIdentity> grids;
    std::vector<TileAssignment> fields;
    bool operator==(const TileAssignmentBatch&) const = default;
};

// Exact sorted unique grants <=4096, requests <=2048, grids <=16. Every grid
// must be used and match live storage (<=65536 cells). Grants precede native
// reads. Public field order is preserved; version 1 denotes an unretained slot.
// No native/counter writes. Failure preserves output. The caller separately
// checks the peer's requested world/schema epoch against these bindings.
bool capture_tile_assignments(smalls::Runtime& runtime, const TileBindings& bindings,
    const ObjectFieldVersions& versions, std::span<const TileFieldTarget> grants,
    std::span<const TileGridIdentity> grids, std::span<const TileFieldTarget> requests,
    TileAssignmentBatch& output, std::string& error, AdmissionFailure* failure = nullptr);

struct TileAssignmentEffect {
    TileFieldTarget target;
    uint64_t before_version = 0, after_version = 0;
    int32_t expected = 0, desired = 0;
    bool operator==(const TileAssignmentEffect&) const = default;
};
struct TileAssignmentEffects {
    uint64_t world = 0, generation = 0;
    std::vector<TileGridIdentity> grids;
    std::vector<TileAssignmentEffect> fields;
    bool operator==(const TileAssignmentEffects&) const = default;
};

// Internal authoring partition: same exclusive owner-thread interval as
// PreparedObjectAssignments. No network entry point. Native rows and effects are
// owned; Runtime/ledger identity borrows must outlive publication. Failed prepare
// preserves output and logical counters. Capacity may grow before commit.
class PreparedTileAssignments {
public:
    PreparedTileAssignments() = default;
    PreparedTileAssignments(const PreparedTileAssignments&) = delete;
    PreparedTileAssignments& operator=(const PreparedTileAssignments&) = delete;
    PreparedTileAssignments(PreparedTileAssignments&&) noexcept = default;
    PreparedTileAssignments& operator=(PreparedTileAssignments&&) noexcept = default;
    bool ready() const noexcept { return native_.ready(); }
    const TileAssignmentEffects& effects() const noexcept { return effects_; }
    // Borrowed complete candidates; valid only until publication or discard.
    std::span<const AreaTileFieldRow> tile_rows() const noexcept { return native_.rows(); }

private:
    friend class PreparedObjectAssignments;
    friend bool prepare_tile_assignments(smalls::Runtime&, const TileBindings&, ObjectFieldVersions&,
        std::span<const TileFieldTarget>, const TileAssignmentBatch&, PreparedTileAssignments&, std::string&, AdmissionFailure*, std::span<const ObjectHandle>);
    friend bool publish_tile_assignments(smalls::Runtime&, ObjectFieldVersions&, PreparedTileAssignments&&, TileAssignmentEffects&) noexcept;
    void prepare(smalls::Runtime&, const TileBindings&, ObjectFieldVersions&, std::span<const TileFieldTarget>,
        const TileAssignmentBatch&, std::string&, AdmissionFailure&, std::span<const ObjectHandle>);
    bool publish(smalls::Runtime&, ObjectFieldVersions&) noexcept;
    struct Update {
        size_t index;
        uint64_t version;
    };
    PreparedAreaTileFields native_;
    TileAssignmentEffects effects_;
    std::vector<TileSlotVersion> guards_, inserted_;
    std::vector<Update> updates_;
    const smalls::Runtime* runtime_ = nullptr;
    const ObjectFieldVersions* versions_ = nullptr;
    uint64_t runtime_generation_ = 0;
    size_t previous_size_ = 0, previous_total_ = 0;
};

// <=2048 sorted unique fields, <=16 grids, <=4096 exact grants. Both expected
// and desired obey compiled domains. Only changed fields advance counters.
// Profile validation consumes complete candidate rows before publication.
bool prepare_tile_assignments(smalls::Runtime& runtime, const TileBindings& bindings,
    ObjectFieldVersions& versions, std::span<const TileFieldTarget> grants,
    const TileAssignmentBatch& input, PreparedTileAssignments& output,
    std::string& error, AdmissionFailure* failure = nullptr, std::span<const ObjectHandle> removed_objects = {});
// All checks precede native writes; reserved counter merge and effect move cannot
// fail afterwards. Successful publication consumes the token; failure preserves
// native rows, counters and output. Never yield between prepare/commit/publish.
bool publish_tile_assignments(smalls::Runtime& runtime, ObjectFieldVersions& versions,
    PreparedTileAssignments&& prepared, TileAssignmentEffects& output) noexcept;

// Metadata-only selected-field packing. No live reads or grants. Both directions
// validate epochs, grid use, domains and consecutive changed version effects.
bool forward_tile_assignments(const TileBindings& bindings, const TileAssignmentEffects& input,
    TileAssignmentBatch& output, std::string& error);
bool reverse_tile_assignments(const TileBindings& bindings, const TileAssignmentEffects& input,
    TileAssignmentBatch& output, std::string& error);

} // namespace nw::server
