#include "server_propset_fixtures.hpp"

#include <gtest/gtest.h>

#include <array>
#include <bit>

namespace {
using namespace nw;
using namespace nw::server;

class PropsetReplicaTest : public ::testing::Test {
protected:
    PropsetReplica replica;
    PropsetCaptureRequest request = propset_test::request();
    PropsetBaseline output;
    std::string error;

    void manifest(bool large = false)
    {
        const ViewSnapshot source = propset_test::manifest(large);
        const auto key = propset_test::manifest_key();
        ASSERT_TRUE(install_propset_manifests(std::span{&key, 1}, std::span{&source, 1}, std::span{&replica, 1}, error)) << error;
    }
    bool install(const PropsetBaselineView& source = propset_test::baseline())
    {
        const ViewSnapshot received = source;
        const ViewTransferKey key{ViewKind::propset_baseline, source.context};
        return install_propset_replicas(std::span{&key, 1}, std::span{&request, 1}, std::span{&received, 1}, std::span{&replica, 1}, error);
    }
    bool read(const PropsetCaptureRequest& query)
    {
        return read_propset_replicas(std::span{&replica, 1}, std::span{&query, 1}, std::span{&output, 1}, error);
    }
};

TEST_F(PropsetReplicaTest, RequiresManifestAndExplicitInstallation)
{
    EXPECT_FALSE(install());
    EXPECT_FALSE(read(request));
    manifest();
    EXPECT_FALSE(read(request)); // A descriptor alone contains no state.
    ASSERT_TRUE(install()) << error;
    ASSERT_TRUE(read(request)) << error;
    EXPECT_EQ(output, propset_test::baseline().baseline);
    EXPECT_EQ(std::bit_cast<uint32_t>(output.reals[0]), 0x80000000u);
    EXPECT_EQ(replica.key(), propset_test::baseline_key());
    EXPECT_LT(replica.retained_bytes(), propset_replica_bytes_limit);
    RecordProperty("small_retained_bytes", static_cast<int>(replica.retained_bytes()));
}

TEST_F(PropsetReplicaTest, ResourceArraysInstallReadAndRejectChangedReplay)
{
    auto metadata = propset_test::manifest();
    metadata.manifest.schemas[0].fields[1] = {"history", smalls::PropsetPrimitive::resref,
        smalls::PropsetFieldShape::dynamic_array, 0, 1024, {{PropsetTypeKind::primitive, "core.types.ResRef"}}};
    const ViewSnapshot received = metadata;
    const auto key = propset_test::manifest_key();
    ASSERT_TRUE(install_propset_manifests({&key, 1}, {&received, 1}, {&replica, 1}, error)) << error;
    auto source = propset_test::baseline();
    source.baseline.fields[1].primitive = smalls::PropsetPrimitive::resref;
    source.baseline.resources = {"bell", "wind", "bell"};
    source.baseline.integers.clear();
    ASSERT_TRUE(install(source)) << error;
    auto selection = request;
    selection.fields = {request.fields[1]};
    ASSERT_TRUE(read(selection)) << error;
    EXPECT_EQ(output.resources, source.baseline.resources);
    EXPECT_TRUE(output.integers.empty());
    const auto prior = output;
    source.baseline.resources[0] = "changed";
    EXPECT_FALSE(install(source));
    ASSERT_TRUE(read(selection)) << error;
    EXPECT_EQ(output, prior);
    source.baseline.resources.clear();
    EXPECT_EQ(output.resources, (std::vector<std::string>{"bell", "wind", "bell"}));
}

TEST_F(PropsetReplicaTest, RecordMetadataIsOwnedAccountedAndRequiresANewGenerationForChanges)
{
    auto source = propset_test::manifest();
    source.manifest.schemas.clear();
    source.manifest.views = {{"readings", {}}};
    auto& records = source.manifest.views[0].records;
    records.clients = 3;
    records.schema = "alternate.Readings";
    records.parameters = {"channel", "mode"};
    size_t text_bytes = 0;
    for (int i = 0; i < 32; ++i) {
        const auto name = std::to_string(i) + std::string(200, 'n');
        records.columns.push_back({name, std::string(200, 'd'), std::string(200, 'e'), smalls::DataValueType::string});
        text_bytes += name.size() + 400;
    }
    auto key = propset_test::manifest_key();
    ViewSnapshot received = source;
    ASSERT_TRUE(install_propset_manifests({&key, 1}, {&received, 1}, {&replica, 1}, error)) << error;
    const auto installed = replica.manifest();
    const auto retained = replica.retained_bytes();
    EXPECT_GE(retained, text_bytes); // Nested metadata storage must be included.
    RecordProperty("record_metadata_retained_bytes", int(retained));
    received = AreaViewSnapshot{};
    records.parameters[0] = "different";
    EXPECT_EQ(replica.manifest(), installed);
    ++key.context.subscription;
    source.context = key.context;
    received = source;
    EXPECT_FALSE(install_propset_manifests({&key, 1}, {&received, 1}, {&replica, 1}, error));
    EXPECT_EQ(replica.manifest(), installed);
    EXPECT_EQ(replica.retained_bytes(), retained);
    ++source.manifest.generation;
    received = source;
    ASSERT_TRUE(install_propset_manifests({&key, 1}, {&received, 1}, {&replica, 1}, error)) << error;
    EXPECT_EQ(replica.manifest().views[0].records.parameters[0], "different");
    reset_propset_replicas({&replica, 1});
    EXPECT_EQ(replica.retained_bytes(), 0);
    EXPECT_TRUE(replica.manifest().views.empty());
}

TEST_F(PropsetReplicaTest, InstalledNamedViewsSelectOwnedPagesWithoutRuntimeAndResetRemovesDiscovery)
{
    auto source = propset_test::manifest();
    source.manifest.views = {{"status", {{1, 1, smalls::PropsetClient::game}, {1, 2, smalls::PropsetClient::toolset}, {1, 3, smalls::PropsetClient::shared}}}};
    const auto key = propset_test::manifest_key();
    ViewSnapshot received = source;
    ASSERT_TRUE(install_propset_manifests({&key, 1}, {&received, 1}, {&replica, 1}, error)) << error;
    received = AreaViewSnapshot{};
    source = {};
    ASSERT_EQ(replica.manifest().views.size(), 1);
    EXPECT_EQ(replica.manifest().views[0].name, "status");
    PropsetViewSelection selected{request.fields[0].target.owner, 1, smalls::PropsetClient::game};
    ASSERT_TRUE(select_propset_views(replica.manifest(), 12, {&selected, 1}, request, error)) << error;
    ASSERT_EQ(request.fields.size(), 2);
    auto values = propset_test::baseline();
    values.baseline.fields.erase(values.baseline.fields.begin() + 1);
    values.baseline.integers.clear();
    ASSERT_TRUE(install(values)) << error;
    ASSERT_TRUE(read(request)) << error;
    EXPECT_TRUE(output.integers.empty());
    EXPECT_EQ(output.booleans, (std::vector<uint8_t>{1}));
    selected.client = smalls::PropsetClient::toolset;
    PropsetCaptureRequest toolset;
    ASSERT_TRUE(select_propset_views(replica.manifest(), 12, {&selected, 1}, toolset, error)) << error;
    EXPECT_FALSE(read(toolset)); // Metadata does not synthesize untransferred values.
    reset_propset_replicas({&replica, 1});
    EXPECT_TRUE(replica.manifest().views.empty());
    const auto prior = request;
    EXPECT_FALSE(select_propset_views(replica.manifest(), 12, {&selected, 1}, request, error));
    EXPECT_EQ(request, prior);
}

TEST_F(PropsetReplicaTest, ViewMembershipChangesRequireNewGenerationAndInvalidateInstalledValues)
{
    auto source = propset_test::manifest();
    source.manifest.views = {{"status", {{1, 1, smalls::PropsetClient::shared}}}};
    auto key = propset_test::manifest_key();
    ViewSnapshot received = source;
    ASSERT_TRUE(install_propset_manifests({&key, 1}, {&received, 1}, {&replica, 1}, error)) << error;
    ASSERT_TRUE(install()) << error;
    const auto before = replica.manifest();
    for (int mode = 0; mode < 3; ++mode) {
        auto changed = source;
        if (mode == 0) { changed.manifest.views[0].name = "renamed"; }
        if (mode == 1) { changed.manifest.views[0].fields[0].field = 2; }
        if (mode == 2) { changed.manifest.views[0].fields[0].clients = smalls::PropsetClient::toolset; }
        changed.context.subscription = key.context.subscription = 3;
        received = changed;
        EXPECT_FALSE(install_propset_manifests({&key, 1}, {&received, 1}, {&replica, 1}, error));
        EXPECT_EQ(replica.manifest(), before);
        ASSERT_TRUE(read(request)) << error;
    }
    ++source.manifest.generation;
    source.manifest.views[0].fields[0].clients = smalls::PropsetClient::toolset;
    source.context = key.context;
    received = source;
    ASSERT_TRUE(install_propset_manifests({&key, 1}, {&received, 1}, {&replica, 1}, error)) << error;
    EXPECT_FALSE(read(request));
    EXPECT_FALSE(install());
}

TEST_F(PropsetReplicaTest, ReturnsOnlyExactInstalledPagesInQueryOrder)
{
    manifest();
    ASSERT_TRUE(install()) << error;
    auto query = request;
    query.fields = {request.fields[2], request.fields[0]};
    ASSERT_TRUE(read(query)) << error;
    ASSERT_EQ(output.fields.size(), 2);
    EXPECT_EQ(output.fields[0].target, request.fields[2].target);
    EXPECT_EQ(output.fields[1].target, request.fields[0].target);
    EXPECT_TRUE(output.integers.empty());
    const auto before = output;
    for (int mode = 0; mode < 8; ++mode) {
        auto invalid = request;
        switch (mode) {
        case 0:
            ++invalid.world;
            break;
        case 1:
            ++invalid.generation;
            break;
        case 2:
            ++invalid.source_sequence;
            break;
        case 3:
            ++invalid.fields[0].target.owner.version;
            break;
        case 4:
            invalid.fields[0].target.field = 4;
            break;
        case 5:
            invalid.fields[1].first = 1;
            break;
        case 6:
            invalid.fields[1].count = 1;
            break;
        case 7:
            invalid.fields.push_back(invalid.fields[0]);
            break;
        }
        EXPECT_FALSE(read(invalid)) << mode;
        EXPECT_EQ(output, before);
    }
    query.fields.clear();
    ASSERT_TRUE(read(query)) << error;
    EXPECT_TRUE(output.fields.empty());
}

TEST_F(PropsetReplicaTest, ExactRepeatsAreHarmlessButConflictingBitsReject)
{
    manifest();
    ASSERT_TRUE(install()) << error;
    const auto bytes = replica.retained_bytes();
    manifest(); // Repeating the original descriptor must not clear the baseline.
    ASSERT_TRUE(install()) << error;
    EXPECT_EQ(bytes, replica.retained_bytes());
    auto changed = propset_test::baseline();
    changed.baseline.reals[0] = 0.0f;
    EXPECT_FALSE(install(changed));
    EXPECT_NE(error.find("Conflicting repeated"), std::string::npos) << error;
    ASSERT_TRUE(read(request)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(output.reals[0]), 0x80000000u);
}

TEST_F(PropsetReplicaTest, NewerBaselinesReplaceWholeCoverageAndOldOnesReject)
{
    manifest();
    ASSERT_TRUE(install()) << error;
    auto replacement = propset_test::baseline();
    replacement.context = {456, 3, 13};
    replacement.baseline.source_sequence = 13;
    replacement.baseline.fields.resize(1);
    replacement.baseline.integers.clear();
    replacement.baseline.reals.clear();
    request.source_sequence = 13;
    request.fields.resize(1);
    ASSERT_TRUE(install(replacement)) << error;
    ASSERT_TRUE(read(request)) << error;
    EXPECT_EQ(output.fields.size(), 1);
    auto missing = propset_test::request();
    missing.source_sequence = 13;
    EXPECT_FALSE(read(missing));
    const auto before = output;
    request = propset_test::request();
    EXPECT_FALSE(install());
    EXPECT_NE(error.find("Stale"), std::string::npos) << error;
    EXPECT_FALSE(read(request));
    EXPECT_EQ(output, before);
}

TEST_F(PropsetReplicaTest, ManifestReplacementInvalidatesAndWorldReplacementRequiresReset)
{
    manifest();
    ASSERT_TRUE(install()) << error;
    auto changed = propset_test::manifest();
    changed.manifest.schemas[0].fields[1].total_limit = 128;
    ViewSnapshot received = changed;
    auto key = propset_test::manifest_key();
    EXPECT_FALSE(install_propset_manifests(std::span{&key, 1}, std::span{&received, 1}, std::span{&replica, 1}, error));
    ASSERT_TRUE(read(request)) << error;
    changed.context.subscription = 3;
    changed.manifest.generation = 10;
    key.context = changed.context;
    received = changed;
    ASSERT_TRUE(install_propset_manifests(std::span{&key, 1}, std::span{&received, 1}, std::span{&replica, 1}, error)) << error;
    EXPECT_FALSE(read(request));
    EXPECT_EQ(replica.key().context.world, 0);
    EXPECT_FALSE(install()); // Old schema generation cannot repopulate it.
    changed.context.world = changed.manifest.world = 999;
    key.context = changed.context;
    received = changed;
    EXPECT_FALSE(install_propset_manifests(std::span{&key, 1}, std::span{&received, 1}, std::span{&replica, 1}, error));
    reset_propset_replicas(std::span{&replica, 1});
    EXPECT_EQ(replica.retained_bytes(), 0);
    EXPECT_EQ(replica.manifest().world, 0);
    ASSERT_TRUE(install_propset_manifests(std::span{&key, 1}, std::span{&received, 1}, std::span{&replica, 1}, error)) << error;
}

TEST_F(PropsetReplicaTest, AbsentEmptyAndEndPagesStayDistinct)
{
    for (int mode = 0; mode < 3; ++mode) {
        reset_propset_replicas(std::span{&replica, 1});
        manifest();
        auto source = propset_test::baseline();
        source.baseline.fields = {source.baseline.fields[1]};
        source.baseline.integers.clear();
        source.baseline.reals.clear();
        source.baseline.booleans.clear();
        auto& row = source.baseline.fields[0];
        row.present = mode != 0;
        row.total = mode == 2 ? 5u : 0u;
        row.first = mode == 1 ? 0u : 5u;
        row.count = 0;
        request.fields = {{row.target, row.first, 128}};
        ASSERT_TRUE(install(source)) << error;
        ASSERT_TRUE(read(request)) << error;
        EXPECT_EQ(output, source.baseline);
    }
}

TEST_F(PropsetReplicaTest, WrongKeysAndNonmonotonicReplacementsPreserveInstalledValues)
{
    manifest();
    ASSERT_TRUE(install()) << error;
    ASSERT_TRUE(read(request)) << error;
    const auto before = output;
    for (int mode = 0; mode < 7; ++mode) {
        auto changed = propset_test::baseline();
        changed.context.subscription = 3;
        auto key = ViewTransferKey{ViewKind::propset_baseline, changed.context};
        auto selection = request;
        switch (mode) {
        case 0:
            key.kind = ViewKind::propset_manifest;
            break;
        case 1:
            ++key.context.subscription;
            break;
        case 2:
            changed.context.subscription = key.context.subscription = 0;
            break;
        case 3:
            changed.context.sequence = key.context.sequence = changed.baseline.source_sequence = selection.source_sequence = 11;
            break;
        case 4:
            changed.context.subscription = key.context.subscription = 2;
            changed.context.sequence = key.context.sequence = changed.baseline.source_sequence = selection.source_sequence = 13;
            break;
        case 5:
            changed.context.world = key.context.world = 999;
            break;
        case 6:
            ++changed.baseline.generation;
            break;
        }
        const ViewSnapshot received = changed;
        EXPECT_FALSE(install_propset_replicas(std::span{&key, 1}, std::span{&selection, 1}, std::span{&received, 1}, std::span{&replica, 1}, error)) << mode;
        EXPECT_NE(error.find("[server/propset-replica]"), std::string::npos) << error;
        ASSERT_TRUE(read(request)) << error;
        EXPECT_EQ(output, before);
        EXPECT_EQ(replica.key(), propset_test::baseline_key());
    }
}

TEST_F(PropsetReplicaTest, SameGenerationReadvertisementClearsValuesButOlderManifestsReject)
{
    manifest();
    ASSERT_TRUE(install()) << error;
    auto changed = propset_test::manifest();
    changed.context.subscription = 3;
    auto key = ViewTransferKey{ViewKind::propset_manifest, changed.context};
    ViewSnapshot received = changed;
    ASSERT_TRUE(install_propset_manifests(std::span{&key, 1}, std::span{&received, 1}, std::span{&replica, 1}, error)) << error;
    EXPECT_FALSE(read(request));
    EXPECT_EQ(replica.key().context.world, 0);
    auto baseline = propset_test::baseline();
    baseline.context.subscription = 4;
    ASSERT_TRUE(install(baseline)) << error;
    changed.context.subscription = 5;
    --changed.manifest.generation;
    key.context = changed.context;
    received = changed;
    EXPECT_FALSE(install_propset_manifests(std::span{&key, 1}, std::span{&received, 1}, std::span{&replica, 1}, error));
    ASSERT_TRUE(read(request)) << error;
    EXPECT_EQ(output, baseline.baseline);
}

TEST_F(PropsetReplicaTest, MaximumPagesRemainBoundedAndReadCopiesOutliveReset)
{
    manifest(true);
    request = propset_test::request(true);
    ASSERT_TRUE(install(propset_test::baseline(true))) << error;
    ASSERT_TRUE(read(request)) << error;
    EXPECT_EQ(output, propset_test::baseline(true).baseline);
    EXPECT_LT(replica.retained_bytes(), propset_replica_bytes_limit);
    RecordProperty("large_retained_bytes", static_cast<int>(replica.retained_bytes()));
    const auto before = output;
    reset_propset_replicas(std::span{&replica, 1});
    EXPECT_FALSE(read(request));
    EXPECT_EQ(output, before);
    EXPECT_EQ(replica.retained_bytes(), 0);
}

TEST(PropsetReplicaBatch, ValidationAndReadsAreAtomicAcrossPeers)
{
    std::array<PropsetReplica, 2> replicas;
    std::array<ViewTransferKey, 2> keys{propset_test::manifest_key(), propset_test::manifest_key()};
    std::array<ViewSnapshot, 2> received{propset_test::manifest(), propset_test::manifest()};
    std::string error;
    auto& second = std::get<PropsetManifestView>(received[1]);
    second.manifest.world = 999;
    EXPECT_FALSE(install_propset_manifests(keys, received, replicas, error));
    EXPECT_EQ(replicas[0].manifest().world, 0);
    received[1] = propset_test::manifest();
    ASSERT_TRUE(install_propset_manifests(keys, received, replicas, error)) << error;
    keys.fill(propset_test::baseline_key());
    received.fill(propset_test::baseline());
    std::array<PropsetCaptureRequest, 2> requests{propset_test::request(), propset_test::request()};
    ++requests[1].fields[0].target.owner.version;
    EXPECT_FALSE(install_propset_replicas(keys, requests, received, replicas, error));
    EXPECT_EQ(replicas[0].key().context.world, 0);
    requests[1] = propset_test::request();
    ASSERT_TRUE(install_propset_replicas(keys, requests, received, replicas, error)) << error;
    std::array<PropsetBaseline, 2> output;
    ASSERT_TRUE(read_propset_replicas(replicas, requests, output, error)) << error;
    const auto before = output;
    requests[1].fields[1].first = 128;
    EXPECT_FALSE(read_propset_replicas(replicas, requests, output, error));
    EXPECT_EQ(output, before);
    EXPECT_FALSE(install_propset_replicas(keys, requests, received, std::span{replicas.data(), 1}, error));
    EXPECT_FALSE(read_propset_replicas(replicas, requests, std::span{output.data(), 1}, error));
    EXPECT_EQ(output, before);
    reset_propset_replicas(replicas);
    EXPECT_EQ(replicas[0].retained_bytes(), 0);
    EXPECT_EQ(replicas[1].retained_bytes(), 0);
    EXPECT_TRUE(install_propset_manifests({}, {}, {}, error));
    EXPECT_TRUE(install_propset_replicas({}, {}, {}, {}, error));
    EXPECT_TRUE(read_propset_replicas({}, {}, {}, error));
}

TEST(PropsetReplicaBatch, RejectsBatchesAbovePeerLimitBeforePublication)
{
    constexpr auto count = propset_baseline_batch_limit + 1;
    std::array<PropsetReplica, count> replicas;
    std::array<ViewTransferKey, count> keys;
    std::array<ViewSnapshot, count> received;
    keys.fill(propset_test::manifest_key());
    received.fill(propset_test::manifest());
    std::string error;
    EXPECT_FALSE(install_propset_manifests(keys, received, replicas, error));
    EXPECT_EQ(replicas[0].manifest().world, 0);
    keys.fill(propset_test::baseline_key());
    received.fill(propset_test::baseline());
    std::array<PropsetCaptureRequest, count> requests;
    requests.fill(propset_test::request());
    EXPECT_FALSE(install_propset_replicas(keys, requests, received, replicas, error));
    std::array<PropsetBaseline, count> output;
    EXPECT_FALSE(read_propset_replicas(replicas, requests, output, error));
    EXPECT_EQ(output[0].world, 0);
}
} // namespace

TEST_F(PropsetReplicaTest, RulesGenerationSurvivesSubsetReadsAndConflictingDuplicatesReject)
{
    manifest();
    auto source = propset_test::baseline();
    source.baseline.catalogue_generation = 42;
    ASSERT_TRUE(install(source)) << error;
    auto subset = request;
    subset.fields.resize(1);
    ASSERT_TRUE(read(subset)) << error;
    EXPECT_EQ(output.catalogue_generation, 42u);
    const auto retained = output;
    source.baseline.catalogue_generation = 43;
    EXPECT_FALSE(install(source));
    EXPECT_EQ(output, retained);
    ASSERT_TRUE(read(subset)) << error;
    EXPECT_EQ(output, retained);
}

TEST_F(PropsetReplicaTest, ResourcePreparationMetadataIsAccountedAndEnforcesReplicaBudget)
{
    auto source = propset_test::manifest();
    source.manifest.schemas[0].fields.push_back({"records", smalls::PropsetPrimitive::integer,
        smalls::PropsetFieldShape::record_array, 0, 1024, {}, 1});
    source.manifest.record_schemas.push_back({"test.Entry", {{"key", "int", "int", smalls::DataValueType::integer}}});
    source.manifest.schemas[0].fields[1] = {"history", smalls::PropsetPrimitive::resref,
        smalls::PropsetFieldShape::dynamic_array, 0, 1024, {{PropsetTypeKind::primitive, "core.types.ResRef"}}};
    auto key = propset_test::manifest_key();
    ViewSnapshot received = source;
    ASSERT_TRUE(install_propset_manifests({&key, 1}, {&received, 1}, {&replica, 1}, error)) << error;
    const auto base_bytes = replica.retained_bytes();

    auto with_action = source;
    ++with_action.context.subscription;
    ++with_action.manifest.generation;
    with_action.manifest.resource_preparations.push_back({std::string(256, 'a'), 1,
        static_cast<uint32_t>(source.manifest.schemas[0].fields.size())});
    auto action_key = ViewTransferKey{ViewKind::propset_manifest, with_action.context};
    ViewSnapshot action_received = with_action;
    PropsetReplica action_replica;
    ASSERT_TRUE(install_propset_manifests({&action_key, 1}, {&action_received, 1}, {&action_replica, 1}, error)) << error;
    const auto with_action_bytes = action_replica.retained_bytes();
    const auto delta = with_action_bytes - base_bytes;
    EXPECT_GE(delta, sizeof(PropsetManifest::ResourcePreparation) + 257u);
    RecordProperty("resource_preparation_delta_bytes", static_cast<int>(delta));

    // Verify the replica budget accounts for resource_preparations alongside a full baseline.
    auto make_payload = [&](uint64_t generation, size_t total_entries, size_t str_len) {
        PropsetCaptureRequest req{source.manifest.world, generation, 20, {}};
        PropsetBaselineView bv = propset_test::baseline();
        bv.context.subscription = 9;
        bv.context.sequence = 20;
        bv.baseline.world = source.manifest.world;
        bv.baseline.generation = generation;
        bv.baseline.source_sequence = 20;
        bv.baseline.fields.clear();
        bv.baseline.integers.clear();
        bv.baseline.reals.clear();
        bv.baseline.booleans.clear();
        bv.baseline.resources.clear();
        size_t left = total_entries;
        for (uint32_t owner_id = 1; left > 0; ++owner_id) {
            const uint32_t take = static_cast<uint32_t>(std::min<size_t>(128, left));
            const PropsetGrantedField target{ObjectHandle{static_cast<ObjectID>(owner_id), ObjectType::creature, 1}, 1, 2};
            req.fields.push_back({target, 0, take});
            bv.baseline.fields.push_back({target, smalls::PropsetPrimitive::resref, true, take, 0,
                static_cast<uint32_t>(bv.baseline.resources.size()), take});
            for (uint32_t j = 0; j < take; ++j) {
                bv.baseline.resources.emplace_back(str_len, 'r');
            }
            left -= take;
        }
        return std::pair{std::move(req), std::move(bv)};
    };
    auto heavy_base_manifest = source;
    heavy_base_manifest.context.subscription = 20;
    heavy_base_manifest.manifest.generation = 20;
    heavy_base_manifest.manifest.schemas[0].fields.clear();
    for (int i = 0; i < 64; ++i) {
        const auto suffix = (i < 10 ? "0" : "") + std::to_string(i);
        heavy_base_manifest.manifest.schemas[0].fields.push_back({"rec_" + suffix, smalls::PropsetPrimitive::integer,
            smalls::PropsetFieldShape::record_array, 0, 1024, {}, 1});
    }
    // Check that adding 64 resource_preparations with 256-char names increases retained_bytes() by >= 64 * (sizeof + 257).
    PropsetReplica heavy_before, heavy_after;
    auto heavy_key = ViewTransferKey{ViewKind::propset_manifest, heavy_base_manifest.context};
    ViewSnapshot hb_snap = heavy_base_manifest;
    ASSERT_TRUE(install_propset_manifests({&heavy_key, 1}, {&hb_snap, 1}, {&heavy_before, 1}, error)) << error;
    auto heavy_with_preps = heavy_base_manifest;
    for (uint32_t i = 0; i < 64; ++i) {
        const auto prefix = (i < 10 ? "a0" : "a") + std::to_string(i) + "_";
        heavy_with_preps.manifest.resource_preparations.push_back({prefix + std::string(256 - prefix.size(), 'p'), 1, i + 1});
    }
    ViewSnapshot ha_snap = heavy_with_preps;
    ASSERT_TRUE(install_propset_manifests({&heavy_key, 1}, {&ha_snap, 1}, {&heavy_after, 1}, error)) << error;
    EXPECT_GE(heavy_after.retained_bytes() - heavy_before.retained_bytes(),
        64u * (sizeof(PropsetManifest::ResourcePreparation) + 257u));
    // Verify the replica budget accounts for resource_preparations alongside a full baseline.
    auto [req_base, bv_base] = make_payload(source.manifest.generation, 1024, 16);
    const auto base_bkey = ViewTransferKey{ViewKind::propset_baseline, bv_base.context};
    ViewSnapshot bv_snap = bv_base;
    ASSERT_TRUE(install_propset_replicas({&base_bkey, 1}, {&req_base, 1}, {&bv_snap, 1}, {&replica, 1}, error)) << error;
    EXPECT_LE(replica.retained_bytes(), propset_replica_bytes_limit);
    auto [req_act, bv_act] = make_payload(with_action.manifest.generation, 1024, 16);
    const auto act_bkey = ViewTransferKey{ViewKind::propset_baseline, bv_act.context};
    ViewSnapshot act_bv_snap = bv_act;
    ASSERT_TRUE(install_propset_replicas({&act_bkey, 1}, {&req_act, 1}, {&act_bv_snap, 1}, {&action_replica, 1}, error)) << error;
    EXPECT_GE(action_replica.retained_bytes() - replica.retained_bytes(),
        sizeof(PropsetManifest::ResourcePreparation) + 257u);
}
