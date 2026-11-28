#include "broker.hpp"

#include <openssl/crypto.h>
#include <openssl/rand.h>

namespace nw::server {
namespace {

bool unique_credentials(std::span<const BrokerIdentity> rows)
{
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].id == 0 || rows[i].credential == AccessToken{}) { return false; }
        for (size_t j = 0; j < i; ++j) {
            if (rows[i].id == rows[j].id || rows[i].credential == rows[j].credential) { return false; }
        }
    }
    return true;
}

bool matches(const AccessToken& lhs, const AccessToken& rhs)
{
    return CRYPTO_memcmp(lhs.data(), rhs.data(), lhs.size()) == 0;
}

} // namespace

bool initialize_broker(Broker& broker, std::span<const BrokerPlayer> players,
    std::span<const BrokerInstance> instances, std::span<const BrokerGrant> grants)
{
    if (players.empty() || players.size() > max_broker_players
        || instances.empty() || instances.size() > max_broker_instances
        || grants.empty() || grants.size() > max_broker_grants
        || !unique_credentials(players) || !unique_credentials(instances)) { return false; }
    for (const auto& player : players) {
        for (const auto& instance : instances) {
            if (player.credential == instance.credential) { return false; }
        }
    }
    for (size_t i = 0; i < grants.size(); ++i) {
        const auto& grant = grants[i];
        if (grant.player >= players.size() || grant.instance >= instances.size()) { return false; }
        for (size_t j = 0; j < i; ++j) {
            if (grant.player == grants[j].player && grant.instance == grants[j].instance) { return false; }
        }
    }
    Broker next;
    next.players.assign(players.begin(), players.end());
    next.instances.assign(instances.begin(), instances.end());
    next.grants.assign(grants.begin(), grants.end());
    next.states.resize(instances.size());
    next.tickets.resize(grants.size());
    broker = std::move(next);
    return true;
}

bool register_members(Broker& broker, std::span<const MemberRegistration> input,
    std::span<MemberResult> output)
{
    if (input.size() != output.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& request = input[i];
        auto& result = output[i];
        result = {};
        if (request.world == 0 || request.port == 0) { continue; }
        result.status = Status::forbidden;
        for (size_t member = 0; member < broker.instances.size(); ++member) {
            if (!matches(request.credential, broker.instances[member].credential)) { continue; }
            auto& state = broker.states[member];
            if (state.world != 0) {
                result.status = Status::invalid_session;
            } else {
                state = {request.world, request.port};
                result.status = Status::ok;
                result.instance = static_cast<uint32_t>(member);
            }
            break;
        }
    }
    return true;
}

void unregister_members(Broker& broker, std::span<const MemberDisconnect> input)
{
    for (const auto& row : input) {
        if (row.instance >= broker.states.size() || broker.states[row.instance].world != row.world) { continue; }
        broker.states[row.instance] = {};
        for (size_t i = 0; i < broker.grants.size(); ++i) {
            if (broker.grants[i].instance == row.instance) { broker.tickets[i] = {}; }
        }
    }
}

bool issue_admissions(Broker& broker, std::span<const AdmissionRequest> input,
    uint64_t now, std::span<AdmissionResult> output)
{
    if (input.size() != output.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& request = input[i];
        auto& result = output[i];
        result = {};
        uint32_t player = UINT32_MAX;
        for (size_t j = 0; j < broker.players.size(); ++j) {
            if (matches(request.credential, broker.players[j].credential)) { player = static_cast<uint32_t>(j); }
        }
        result.status = Status::forbidden;
        if (player == UINT32_MAX) { continue; }
        for (size_t j = 0; j < broker.grants.size(); ++j) {
            const auto& grant = broker.grants[j];
            if (grant.player != player || broker.instances[grant.instance].id != request.instance) { continue; }
            const auto& state = broker.states[grant.instance];
            if (state.world == 0) {
                result.status = Status::unavailable;
                break;
            }
            AdmissionTicket ticket;
            if (now > UINT64_MAX - admission_lifetime_ms
                || RAND_bytes(ticket.token.data(), static_cast<int>(ticket.token.size())) != 1
                || ticket.token == AccessToken{}) {
                result.status = Status::capacity;
                break;
            }
            bool collision = false;
            for (const auto& retained : broker.tickets) {
                collision |= matches(ticket.token, retained.token);
            }
            if (collision) {
                result.status = Status::capacity;
                break;
            }
            ticket.world = state.world;
            ticket.expires = now + admission_lifetime_ms;
            broker.tickets[j] = ticket;
            result = {Status::ok, ticket.token, request.instance, state.world, state.port};
            break;
        }
    }
    return true;
}

bool redeem_admissions(Broker& broker, std::span<const RedemptionRequest> input,
    uint64_t now, std::span<RedemptionResult> output)
{
    if (input.size() != output.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& request = input[i];
        auto& result = output[i];
        result = {};
        result.attempt = request.attempt;
        if (request.instance >= broker.states.size() || request.attempt == 0 || request.ticket == AccessToken{}) { continue; }
        const auto& state = broker.states[request.instance];
        result.status = Status::forbidden;
        if (state.world == 0) {
            result.status = Status::unavailable;
            continue;
        }
        for (size_t j = 0; j < broker.grants.size(); ++j) {
            const auto& grant = broker.grants[j];
            auto& ticket = broker.tickets[j];
            if (grant.instance != request.instance || !matches(request.ticket, ticket.token)) { continue; }
            if (ticket.world != state.world) {
                result.status = Status::wrong_world;
            } else if (now >= ticket.expires) {
                result.status = Status::expired_admission;
            } else if (ticket.attempt != 0 && ticket.attempt != request.attempt) {
                result.status = Status::used_admission;
            } else {
                ticket.attempt = request.attempt;
                result = {Status::ok, request.attempt, broker.players[grant.player].id,
                    state.world};
            }
            break;
        }
    }
    return true;
}

} // namespace nw::server
