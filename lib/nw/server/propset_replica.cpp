#include "propset_replica.hpp"

#include "../util/error_context.hpp"

#include <algorithm>
#include <array>
#include <bit>

namespace nw::server {
namespace {

void check_key(const ViewTransferKey& expected, ViewKind kind, const ViewContext& actual)
{
    ERRARE("[server/propset-replica] expected kind {} world {} subscription {} sequence {}; actual world {} subscription {} sequence {}",
        uint32_t(expected.kind), expected.context.world, expected.context.subscription, expected.context.sequence,
        actual.world, actual.subscription, actual.sequence);
    std::string error;
    const bool valid = valid_view_transfer_message({ViewTransferOp::begin, expected, 32}, error);
    require_with_context(valid, error);
    require_with_context(expected.kind == kind && expected.context == actual, "Unrequested propset replica transfer");
}

void check_newer(const ViewTransferKey& next, const ViewTransferKey& prior)
{
    ERRARE("[server/propset-replica] next world {} subscription {} sequence {}; prior world {} subscription {} sequence {}",
        next.context.world, next.context.subscription, next.context.sequence,
        prior.context.world, prior.context.subscription, prior.context.sequence);
    if (!prior.context.world) { return; }
    require_with_context(next.context.world == prior.context.world, "Propset replica world changed; reset required");
    require_with_context(next.context.subscription > prior.context.subscription && next.context.sequence >= prior.context.sequence,
        "Stale propset replica subscription/sequence");
}

size_t storage_bytes(const PropsetManifest& manifest, const PropsetCaptureRequest& request, const PropsetBaseline& baseline)
{
    size_t bytes = sizeof(PropsetReplica);
    const auto add = [&](size_t count, size_t width = 1) {
        ERRARE("[server/propset-replica] storage {} adding {} width {} limit {}", bytes, count, width, propset_replica_bytes_limit);
        require_with_context(count <= (propset_replica_bytes_limit - bytes) / width, "Propset replica exceeds 4 MiB");
        bytes += count * width;
    };
    add(manifest.schemas.capacity(), sizeof(PropsetSchema));
    for (const auto& schema : manifest.schemas) {
        add(schema.name.capacity() + 1);
        add(schema.fields.capacity(), sizeof(PropsetSchemaField));
        for (const auto& field : schema.fields) {
            add(field.name.capacity() + 1);
            add(field.types.capacity(), sizeof(PropsetSchemaType));
            for (const auto& type : field.types) {
                add(type.name.capacity() + 1);
            }
        }
    }
    add(manifest.views.capacity(), sizeof(PropsetInformationView));
    for (const auto& view : manifest.views) {
        add(view.name.capacity() + 1);
        add(view.fields.capacity(), sizeof(PropsetViewMember));
        add(view.records.schema.capacity() + 1);
        add(view.records.columns.capacity(), sizeof(smalls::RecordColumn));
        for (const auto& column : view.records.columns) {
            add(column.name.capacity() + 1);
            add(column.declared_type.capacity() + 1);
            add(column.element_type.capacity() + 1);
        }
        add(view.records.parameters.capacity(), sizeof(std::string));
        for (const auto& parameter : view.records.parameters) {
            add(parameter.capacity() + 1);
        }
    }
    add(manifest.record_schemas.capacity(), sizeof(PropsetManifest::RecordSchema));
    for (const auto& record : manifest.record_schemas) {
        add(record.name.capacity() + 1);
        add(record.columns.capacity(), sizeof(smalls::RecordColumn));
        for (const auto& column : record.columns) {
            add(column.name.capacity() + 1);
            add(column.declared_type.capacity() + 1);
            add(column.element_type.capacity() + 1);
        }
    }
    add(manifest.resource_preparations.capacity(), sizeof(PropsetManifest::ResourcePreparation));
    for (const auto& action : manifest.resource_preparations) {
        add(action.name.capacity() + 1);
    }
    add(request.fields.capacity(), sizeof(PropsetRequestedField));
    add(baseline.fields.capacity(), sizeof(PropsetBaselineField));
    add(baseline.integers.capacity(), sizeof(int32_t));
    add(baseline.reals.capacity(), sizeof(float));
    add(baseline.booleans.capacity());
    add(baseline.resources.capacity(), sizeof(std::string));
    for (const auto& resource : baseline.resources) {
        add(resource.capacity() + 1);
    }
    return bytes;
}

bool same_baseline(const PropsetBaseline& left, const PropsetBaseline& right)
{
    return left.world == right.world && left.generation == right.generation && left.source_sequence == right.source_sequence
        && left.catalogue_generation == right.catalogue_generation
        && left.fields == right.fields && left.integers == right.integers && left.booleans == right.booleans
        && left.resources == right.resources
        && left.reals.size() == right.reals.size()
        && std::equal(left.reals.begin(), left.reals.end(), right.reals.begin(), [](float a, float b) {
               return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
           });
}
} // namespace

bool install_propset_manifests(std::span<const ViewTransferKey> expected,
    std::span<const ViewSnapshot> received, std::span<PropsetReplica> output, std::string& error)
{
    ERRARE("[server/propset-replica] manifests expected {} received {} output {}", expected.size(), received.size(), output.size());
    try {
        require_with_context(expected.size() == received.size() && expected.size() == output.size() && expected.size() <= propset_baseline_batch_limit,
            "Invalid propset manifest install batch capacity");
        std::array<PropsetReplica, propset_baseline_batch_limit> staged;
        std::array<bool, propset_baseline_batch_limit> replace{};
        for (size_t i = 0; i < received.size(); ++i) {
            ERRARE("[server/propset-replica] manifest peer {}", i);
            const auto* view = std::get_if<PropsetManifestView>(&received[i]);
            require_with_context(view != nullptr, "Expected propset manifest view");
            check_key(expected[i], ViewKind::propset_manifest, view->context);
            require_with_context(view->context.world == view->manifest.world, "Propset manifest world differs from envelope");
            const bool valid = validate_propset_manifests(std::span{&view->manifest, 1}, error);
            require_with_context(valid, error);
            const auto& prior = output[i];
            ERRARE("[server/propset-replica] manifest world {} generation {}; prior world {} generation {}",
                view->manifest.world, view->manifest.generation, prior.manifest_.world, prior.manifest_.generation);
            if (prior.manifest_.world) {
                require_with_context(prior.manifest_.world == view->manifest.world, "Propset replica world changed; reset required");
                require_with_context(view->manifest.generation >= prior.manifest_.generation, "Stale propset manifest generation");
                if (view->manifest.generation == prior.manifest_.generation) {
                    require_with_context(view->manifest == prior.manifest_, "Propset manifest changed without a new generation");
                }
                if (expected[i] == prior.manifest_key_) {
                    require_with_context(view->manifest == prior.manifest_, "Conflicting repeated propset manifest");
                    continue;
                }
                check_newer(expected[i], prior.manifest_key_);
                check_newer(expected[i], prior.baseline_key_);
            }
            auto& next = staged[i];
            next.manifest_key_ = expected[i];
            next.manifest_ = view->manifest;
            next.retained_bytes_ = storage_bytes(next.manifest_, next.request_, next.baseline_);
            replace[i] = true;
        }
        for (size_t i = 0; i < output.size(); ++i) {
            if (replace[i]) { output[i] = std::move(staged[i]); }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_propset_replicas(std::span<const ViewTransferKey> expected,
    std::span<const PropsetCaptureRequest> requests, std::span<const ViewSnapshot> received,
    std::span<PropsetReplica> output, std::string& error)
{
    ERRARE("[server/propset-replica] baselines expected {} requests {} received {} output {}",
        expected.size(), requests.size(), received.size(), output.size());
    try {
        require_with_context(expected.size() == requests.size() && expected.size() == received.size()
                && expected.size() == output.size() && expected.size() <= propset_baseline_batch_limit,
            "Invalid propset replica install batch capacity");
        std::array<PropsetBaseline, propset_baseline_batch_limit> baselines;
        std::array<PropsetCaptureRequest, propset_baseline_batch_limit> selections;
        std::array<size_t, propset_baseline_batch_limit> sizes{};
        for (size_t i = 0; i < received.size(); ++i) {
            ERRARE("[server/propset-replica] baseline peer {}", i);
            const auto* view = std::get_if<PropsetBaselineView>(&received[i]);
            require_with_context(view != nullptr, "Expected propset baseline view");
            check_key(expected[i], ViewKind::propset_baseline, view->context);
            require_with_context(view->context.sequence == view->baseline.source_sequence, "Propset baseline sequence differs from envelope");
            auto& prior = output[i];
            require_with_context(prior.manifest_.world, "Propset replica has no installed manifest");
            const bool valid = validate_propset_baselines(prior.manifest_, requests.subspan(i, 1), std::span{&view->baseline, 1}, error);
            require_with_context(valid, error);
            if (expected[i] == prior.baseline_key_) {
                require_with_context(requests[i] == prior.request_ && same_baseline(view->baseline, prior.baseline_),
                    "Conflicting repeated propset baseline");
                continue;
            }
            check_newer(expected[i], prior.manifest_key_);
            check_newer(expected[i], prior.baseline_key_);
            selections[i] = requests[i];
            baselines[i] = view->baseline;
            sizes[i] = storage_bytes(prior.manifest_, selections[i], baselines[i]);
        }
        for (size_t i = 0; i < output.size(); ++i) {
            if (!sizes[i]) { continue; }
            output[i].baseline_key_ = expected[i];
            output[i].request_ = std::move(selections[i]);
            output[i].baseline_ = std::move(baselines[i]);
            output[i].retained_bytes_ = sizes[i];
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool read_propset_replicas(std::span<const PropsetReplica> input,
    std::span<const PropsetCaptureRequest> requests, std::span<PropsetBaseline> output, std::string& error)
{
    ERRARE("[server/propset-replica] read peers {} requests {} output {}", input.size(), requests.size(), output.size());
    try {
        require_with_context(input.size() == requests.size() && input.size() == output.size() && input.size() <= propset_baseline_batch_limit,
            "Invalid propset replica read batch capacity");
        std::array<PropsetBaseline, propset_baseline_batch_limit> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& replica = input[i];
            const auto& request = requests[i];
            ERRARE("[server/propset-replica] read peer {} world {} generation {} sequence {} fields {}",
                i, request.world, request.generation, request.source_sequence, request.fields.size());
            require_with_context(replica.baseline_key_.context.world && request.world == replica.baseline_.world
                    && request.generation == replica.baseline_.generation && request.source_sequence == replica.baseline_.source_sequence,
                "Missing or stale propset replica baseline");
            require_with_context(request.fields.size() <= smalls::propset_snapshot_fields_limit, "Propset replica read exceeds 128 selections");
            auto& next = staged[i];
            next.world = request.world;
            next.generation = request.generation;
            next.source_sequence = request.source_sequence;
            next.catalogue_generation = replica.baseline_.catalogue_generation;
            std::array<bool, smalls::propset_snapshot_fields_limit> used{};
            for (const auto& selected : request.fields) {
                ERRARE("[server/propset-replica] read owner {} schema {} field {} first {} count {}",
                    selected.target.owner.to_ull(), selected.target.schema, selected.target.field, selected.first, selected.count);
                const auto found = std::ranges::find(replica.request_.fields, selected);
                require_with_context(found != replica.request_.fields.end(), "Propset replica page is not installed");
                const auto index = static_cast<size_t>(found - replica.request_.fields.begin());
                require_with_context(!used[index], "Duplicate propset replica read selection");
                used[index] = true;
                auto row = replica.baseline_.fields[index];
                const auto append = [&](const auto& source, auto& values) {
                    if (!row.present) { return; }
                    const auto first = source.begin() + row.offset;
                    row.offset = static_cast<uint32_t>(values.size());
                    values.insert(values.end(), first, first + row.count);
                };
                switch (row.primitive) {
                case smalls::PropsetPrimitive::integer:
                    append(replica.baseline_.integers, next.integers);
                    break;
                case smalls::PropsetPrimitive::real:
                    append(replica.baseline_.reals, next.reals);
                    break;
                case smalls::PropsetPrimitive::boolean:
                    append(replica.baseline_.booleans, next.booleans);
                    break;
                case smalls::PropsetPrimitive::resref:
                    append(replica.baseline_.resources, next.resources);
                    break;
                }
                next.fields.push_back(row);
            }
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void reset_propset_replicas(std::span<PropsetReplica> states)
{
    for (auto& state : states) {
        state = PropsetReplica{};
    }
}

} // namespace nw::server
