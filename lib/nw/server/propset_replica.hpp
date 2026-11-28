#pragma once

#include "view_transfer.hpp"

namespace nw::server {

constexpr size_t propset_replica_bytes_limit = 4 * 1024 * 1024;

// One connection's advertised schema and one complete selected baseline group.
// Read-only owned storage: no Runtime, objects, local rules or retained borrows.
// Metadata accessors are singleton reads; all state transforms operate in batches.
class PropsetReplica {
public:
    const PropsetManifest& manifest() const noexcept { return manifest_; }
    const ViewTransferKey& key() const noexcept { return baseline_key_; }
    size_t retained_bytes() const noexcept { return retained_bytes_; }

private:
    friend bool install_propset_manifests(std::span<const ViewTransferKey>, std::span<const ViewSnapshot>, std::span<PropsetReplica>, std::string&);
    friend bool install_propset_replicas(std::span<const ViewTransferKey>, std::span<const PropsetCaptureRequest>, std::span<const ViewSnapshot>, std::span<PropsetReplica>, std::string&);
    friend bool read_propset_replicas(std::span<const PropsetReplica>, std::span<const PropsetCaptureRequest>, std::span<PropsetBaseline>, std::string&);
    ViewTransferKey manifest_key_, baseline_key_;
    PropsetManifest manifest_;
    PropsetCaptureRequest request_;
    PropsetBaseline baseline_;
    size_t retained_bytes_ = 0;
};

// <=16 independent peers. Expected keys come from host-admitted interests;
// received snapshots must have completed the paced receiver. Receipt is NOT
// installation. Capacity/validation errors preserve the entire old batch.
// New manifest installations clear selected values. Same-generation descriptors
// cannot change; world changes require reset. Exact repeated installs are no-ops;
// changed data under one key and older subscriptions/sequences reject.
// Each replacement needs a greater subscription and a nondecreasing sequence.
bool install_propset_manifests(std::span<const ViewTransferKey> expected,
    std::span<const ViewSnapshot> received, std::span<PropsetReplica> output, std::string& error);
bool install_propset_replicas(std::span<const ViewTransferKey> expected,
    std::span<const PropsetCaptureRequest> requests, std::span<const ViewSnapshot> received,
    std::span<PropsetReplica> output, std::string& error);

// Exact installed pages only, in requested order (subset/reorder allowed).
// Missing/unrequested ranges or stale world/schema/source sequence fail, never
// default to zero. Outputs copy owned values and retain explicit presence/total.
// <=16 peers and <=128 selections each; atomic batch publication.
bool read_propset_replicas(std::span<const PropsetReplica> input,
    std::span<const PropsetCaptureRequest> requests, std::span<PropsetBaseline> output, std::string& error);

// Owner-thread lifecycle release. Any number of local states; no input allocation.
// Caller resets on close/disconnect/restart before admitting new world data.
void reset_propset_replicas(std::span<PropsetReplica> states);

} // namespace nw::server
