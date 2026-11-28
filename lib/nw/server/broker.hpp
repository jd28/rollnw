#pragma once

#include "protocol.hpp"

namespace nw::server {

constexpr uint64_t admission_lifetime_ms = 30000;
constexpr size_t max_broker_players = 1024;
constexpr size_t max_broker_instances = 64;
constexpr size_t max_broker_grants = 4096;

struct BrokerIdentity {
    uint64_t id = 0;
    AccessToken credential{};
};

// The same cold identity layout is stored in distinct player/member tables.
using BrokerPlayer = BrokerIdentity;
using BrokerInstance = BrokerIdentity;

// Trusted membership provisioning. Indices select the broker player/member
// tables. Membership admits a session, never grants access to native objects.
struct BrokerGrant {
    uint32_t player = UINT32_MAX;
    uint32_t instance = UINT32_MAX;
};

struct BrokerInstanceState {
    uint64_t world = 0; // zero: offline
    uint16_t port = 0;  // this development host advertises loopback only
};

struct AdmissionTicket {
    AccessToken token{};
    uint64_t world = 0;
    uint64_t expires = 0; // broker monotonic milliseconds
    uint64_t attempt = 0; // zero: unredeemed; otherwise destination connection ID
};

// One owner; no kernel, filesystem, or native object references. Ticket row i
// belongs to grant i, so repeated requests cannot grow retained history.
struct Broker {
    std::vector<BrokerPlayer> players;
    std::vector<BrokerInstance> instances;
    std::vector<BrokerGrant> grants;
    std::vector<BrokerInstanceState> states;
    std::vector<AdmissionTicket> tickets;
};

struct MemberRegistration {
    AccessToken credential{};
    uint64_t world = 0;
    uint16_t port = 0;
};

struct MemberResult {
    Status status = Status::invalid_input;
    uint32_t instance = UINT32_MAX; // trusted transport output, never client input
};

struct MemberDisconnect {
    uint32_t instance = UINT32_MAX;
    uint64_t world = 0;
};

struct AdmissionRequest {
    AccessToken credential{};
    uint64_t instance = 0;
};

struct AdmissionResult {
    Status status = Status::invalid_input;
    AccessToken ticket{};
    uint64_t instance = 0;
    uint64_t world = 0;
    uint16_t port = 0;
};

struct RedemptionRequest {
    uint32_t instance = UINT32_MAX; // supplied by authenticated member connection
    AccessToken ticket{};
    uint64_t attempt = 0;
};

struct RedemptionResult {
    Status status = Status::invalid_input;
    uint64_t attempt = 0;
    uint64_t player = 0;
    uint64_t world = 0;
};

// Cold singleton lifecycle. Reject empty/oversized tables, zero/duplicate IDs or
// credentials, invalid indices and duplicate player/destination grants. Failed
// validation leaves the existing broker unchanged; allocation failure propagates.
bool initialize_broker(Broker& broker, std::span<const BrokerPlayer> players,
    std::span<const BrokerInstance> instances, std::span<const BrokerGrant> grants);

// Batch outputs parallel the inputs. Span mismatch rejects before mutation;
// otherwise each row is independent. Broker owns all retained value records.
// Registration rejects an already-online member. Disconnect is incarnation-checked.
bool register_members(Broker& broker, std::span<const MemberRegistration> input,
    std::span<MemberResult> output);
void unregister_members(Broker& broker, std::span<const MemberDisconnect> input);

// now is monotonic broker time, not a client clock. Issuance replaces that
// grant's previous ticket. Crypto/clock exhaustion reports capacity. Redemption
// retries are idempotent only for the same member incarnation/attempt before
// expiry. Other attempts cannot consume an already-used ticket.
bool issue_admissions(Broker& broker, std::span<const AdmissionRequest> input,
    uint64_t now, std::span<AdmissionResult> output);
bool redeem_admissions(Broker& broker, std::span<const RedemptionRequest> input,
    uint64_t now, std::span<RedemptionResult> output);

} // namespace nw::server
