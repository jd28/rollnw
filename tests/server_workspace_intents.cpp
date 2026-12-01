#include <nw/resources/assets.hpp>
#include <nw/server/workspace_intents.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <limits>

namespace {
using namespace nw;
using namespace nw::server;

ObjectHandle target(uint32_t id = 0x12345678)
{
    ObjectHandle result;
    result.id = static_cast<ObjectID>(id);
    result.type = ObjectType::item;
    result.version = 3;
    return result;
}

WorkspaceIntent empty_intent()
{
    WorkspaceIntent result;
    result.store_token = std::string(64, 'a');
    result.stream = 7;
    result.sequence = 9;
    result.assignments.propsets.world = 11;
    result.assignments.propsets.generation = 13;
    return result;
}

WorkspaceIntent mixed_intent()
{
    auto result = empty_intent();
    auto& primitives = result.assignments.propsets;
    primitives.fields = {{{target(), 101, 1}, smalls::PropsetPrimitive::integer, true, 4, 1, 0, 2},
        {{target(), 101, 2}, smalls::PropsetPrimitive::real, true, 1, 0, 0, 1},
        {{target(), 101, 3}, smalls::PropsetPrimitive::boolean, true, 1, 0, 0, 1}};
    primitives.expected = {{-1, 5}, {-0.0f}, {0}};
    primitives.desired = {{7, 8}, {1.5f}, {1}};
    primitives.versions = {2, 3, 4, 5};
    result.assignments.localized = {{{target(), 77, 0}, 6, true, true, "Before", "After"}};
    result.assignments.strrefs = {{{target(), 77}, 7, UINT32_MAX, 42}};
    result.discards = {{7, 1}, {7, 2}};
    return result;
}

std::string identify(const WorkspaceIntent& input)
{
    WorkspaceRequest result;
    std::string error;
    EXPECT_TRUE(identify_workspace_intents({&input, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.store_token, input.store_token);
    EXPECT_EQ(result.stream, input.stream);
    EXPECT_EQ(result.sequence, input.sequence);
    EXPECT_EQ(result.digest.size(), 64u);
    return result.digest;
}

void reject(const WorkspaceIntent& input)
{
    WorkspaceRequest result{"sentinel", 91, 92, "unchanged"};
    std::string error;
    EXPECT_FALSE(identify_workspace_intents({&input, 1}, {&result, 1}, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(result.store_token, "sentinel");
    EXPECT_EQ(result.stream, 91);
    EXPECT_EQ(result.sequence, 92);
    EXPECT_EQ(result.digest, "unchanged");
}

TEST(WorkspaceIntents, EmptyAssignmentsHaveStableVersionedIdentity)
{
    const auto input = empty_intent();
    // Independently generated from RNWI + LE(version=1,kind=0,token length=64),
    // 64 'a' bytes, four u64 identity values, then thirty-five empty u32 counts.
    EXPECT_EQ(identify(input), "d6602e919cb912b25d3e6f962c24afdb972ac32e6b19c37eacfd31f74b46ff76");
    EXPECT_EQ(identify(input), identify(input));
}

TEST(WorkspaceIntents, MembershipRemovalRoundTripsBoundedTargetsAndIncludesEveryComparisonInIdentity)
{
    auto input = empty_intent();
    input.kind = WorkspaceIntentKind::remove_members;
    auto area = target(1);
    area.type = ObjectType::area;
    for (uint32_t i = 0; i < 128; ++i) {
        input.members.push_back({area, target(i + 10), UINT64_MAX - 1, i, std::string(64, 'a')});
    }
    input.discards = {{7, 1}};
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<unsigned char>(wire[4]), 1);
    EXPECT_LT(wire.size(), 16u * 1024);
    const std::string_view bytes{wire};
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.members, input.members);
    EXPECT_EQ(decoded.kind, input.kind);
    EXPECT_EQ(decoded.discards, input.discards);
    EXPECT_EQ(identify(decoded), identify(input));
    input.members.resize(1);
    const auto digest = identify(input);
    std::array<WorkspaceIntent, 5> changed;
    changed.fill(input);
    changed[0].members[0].area.id = ObjectID{2};
    changed[1].members[0].object.id = ObjectID{11};
    --changed[2].members[0].version;
    ++changed[3].members[0].index;
    changed[4].members[0].digest[0] = 'b';
    for (const auto& row : changed) {
        EXPECT_NE(identify(row), digest);
    }
    for (size_t length = 0; length < wire.size(); ++length) {
        const std::string_view truncated{wire.data(), length};
        WorkspaceIntent untouched = input;
        ASSERT_FALSE(decode_workspace_intents({&truncated, 1}, {&untouched, 1}, error)) << length;
        ASSERT_EQ(untouched.members, input.members);
    }
}

TEST(WorkspaceIntents, CoupledTilesAndMembershipUseVersionNineAndOneRequestIdentity)
{
    auto input = empty_intent();
    input.kind = WorkspaceIntentKind::remove_members;
    auto area = target(1);
    area.type = ObjectType::area;
    input.members = {{area, target(10), 1, 0, std::string(64, 'a')}};
    input.assignments.tiles = {11, 13, {{area, 1, 1, Resref{"terrain"}}}, {{{area, 0, 1}, 2, 0, 1}}};
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<unsigned char>(wire[4]), 1);
    const std::string_view bytes{wire};
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments.tiles, input.assignments.tiles);
    EXPECT_EQ(decoded.members, input.members);
    EXPECT_EQ(identify(decoded), identify(input));
    auto changed = input;
    changed.assignments.tiles.fields[0].desired = 2;
    EXPECT_NE(identify(changed), identify(input));
    changed = input;
    changed.assignments.localized = mixed_intent().assignments.localized;
    reject(changed);
    for (size_t length = 0; length < wire.size(); ++length) {
        const std::string_view truncated{wire.data(), length};
        EXPECT_FALSE(decode_workspace_intents({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.assignments.tiles, input.assignments.tiles);
        EXPECT_EQ(decoded.members, input.members);
    }
    wire[4] = 2;
    const std::string_view wrong_version{wire};
    EXPECT_FALSE(decode_workspace_intents({&wrong_version, 1}, {&decoded, 1}, error));
}

TEST(WorkspaceIntents, MembershipRemovalRejectsInvalidShapesWithoutPublishing)
{
    auto input = empty_intent();
    input.kind = WorkspaceIntentKind::remove_members;
    auto area = target(1);
    area.type = ObjectType::area;
    input.members = {{area, target(10), 1, 0, std::string(64, 'a')}};
    std::array<WorkspaceIntent, 10> invalid;
    invalid.fill(input);
    invalid[0].members.clear();
    invalid[1].members.resize(129, input.members[0]);
    invalid[2].members[0].version = 0;
    invalid[3].members[0].version = UINT64_MAX;
    invalid[4].members[0].digest[0] = 'A';
    invalid[5].members[0].area.type = ObjectType::item;
    invalid[6].members[0].object.type = ObjectType::area;
    invalid[7].kind = WorkspaceIntentKind::assign;
    invalid[8].assignments = mixed_intent().assignments;
    invalid[9].members.push_back(input.members[0]);
    for (const auto& row : invalid) {
        reject(row);
    }
    auto different_area = area;
    different_area.id = ObjectID{2};
    auto duplicate = input;
    duplicate.members.push_back({different_area, target(10), 1, 0, std::string(64, 'b')});
    reject(duplicate);
    auto excess = input;
    excess.members.clear();
    for (uint32_t i = 0; i < 17; ++i) {
        area.id = static_cast<ObjectID>(i);
        excess.members.push_back({area, target(i + 20), 1, 0, std::string(64, 'a')});
    }
    reject(excess);
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    for (const auto version : {0, 2, 9}) {
        auto wrong = wire;
        wrong[4] = static_cast<char>(version);
        const std::string_view bytes{wrong};
        WorkspaceIntent output = input;
        EXPECT_FALSE(decode_workspace_intents({&bytes, 1}, {&output, 1}, error));
        EXPECT_EQ(output.members, input.members);
    }
}

TEST(WorkspaceIntents, MembershipCapturesRoundTripAndRejectMixedOrFailedComparisons)
{
    WorkspaceCaptureQuery query{1, 11, 13};
    auto area = target(1);
    area.type = ObjectType::area;
    WorkspaceCaptureReply reply;
    reply.request = 1;
    reply.status = WorkspaceCaptureStatus::ready;
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    for (uint32_t i = 0; i < 128; ++i) {
        query.removals.push_back({area, target(i + 10)});
        reply.removals.push_back({area, target(i + 10), 1, i, std::string(64, 'b')});
    }
    std::string query_bytes, reply_bytes, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&query_bytes, 1}, error)) << error;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&reply_bytes, 1}, error)) << error;
    EXPECT_EQ(query_bytes.size(), 96u + 128u * 16);
    EXPECT_EQ(reply_bytes.size(), 189u + 128u * 96);
    EXPECT_EQ(query_bytes[4], 1);
    EXPECT_EQ(reply_bytes[4], 1);
    const std::string_view query_wire{query_bytes}, reply_wire{reply_bytes};
    WorkspaceCaptureQuery decoded_query;
    WorkspaceCaptureReply decoded_reply;
    ASSERT_TRUE(decode_workspace_capture_queries({&query_wire, 1}, {&decoded_query, 1}, error)) << error;
    ASSERT_TRUE(decode_workspace_capture_replies({&reply_wire, 1}, {&decoded_reply, 1}, error)) << error;
    EXPECT_EQ(decoded_query, query);
    EXPECT_EQ(decoded_reply, reply);
    auto mixed = query;
    mixed.spawns.push_back(target());
    std::string untouched = "unchanged";
    EXPECT_FALSE(encode_workspace_capture_queries({&mixed, 1}, {&untouched, 1}, error));
    EXPECT_EQ(untouched, "unchanged");
    reply.status = WorkspaceCaptureStatus::denied;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&untouched, 1}, error));
    EXPECT_EQ(untouched, "unchanged");
    for (size_t length = 0; length < query_bytes.size(); ++length) {
        const std::string_view truncated{query_bytes.data(), length};
        EXPECT_FALSE(decode_workspace_capture_queries({&truncated, 1}, {&decoded_query, 1}, error));
        EXPECT_EQ(decoded_query, query);
    }
    reply.status = WorkspaceCaptureStatus::ready;
    for (size_t length = 0; length < reply_bytes.size(); ++length) {
        const std::string_view truncated{reply_bytes.data(), length};
        EXPECT_FALSE(decode_workspace_capture_replies({&truncated, 1}, {&decoded_reply, 1}, error));
        EXPECT_EQ(decoded_reply, reply);
    }
}

TEST(WorkspaceIntents, IdentityDoesNotRequireLiveHandlesOrCurrentSchemas)
{
    auto input = mixed_intent();
    const auto original = identify(input);
    for (auto& field : input.assignments.propsets.fields) {
        field.target.schema = UINT32_MAX;
    }
    input.assignments.propsets.generation = UINT64_MAX;
    EXPECT_NE(identify(input), original);
    input.assignments.localized[0].target.field = UINT32_MAX;
    input.assignments.strrefs[0].target.field = UINT32_MAX;
    EXPECT_EQ(identify(input), identify(input));
}

TEST(WorkspaceIntents, EveryRequestPartitionContributesToIdentity)
{
    const auto original = mixed_intent();
    const auto digest = identify(original);
    std::array<WorkspaceIntent, 18> changed;
    changed.fill(original);
    changed[0].store_token[0] = 'b';
    ++changed[1].stream;
    for (auto& row : changed[1].discards) {
        ++row.stream;
    }
    ++changed[2].sequence;
    ++changed[3].assignments.propsets.world;
    ++changed[4].assignments.propsets.generation;
    changed[5].assignments.propsets.fields[0].target.owner = target(123);
    ++changed[6].assignments.propsets.fields[0].target.schema;
    changed[7].assignments.propsets.fields[0].target.field = 99;
    ++changed[8].assignments.propsets.versions[0];
    ++changed[9].assignments.propsets.expected.integers[0];
    ++changed[10].assignments.propsets.desired.integers[0];
    changed[11].assignments.propsets.desired.booleans[0] = 0;
    changed[12].assignments.localized[0].expected += "!";
    changed[13].assignments.localized[0].desired += "!";
    ++changed[14].assignments.localized[0].version;
    ++changed[15].assignments.strrefs[0].desired;
    ++changed[16].assignments.strrefs[0].version;
    changed[17].discards[1].operation = 3;
    for (const auto& value : changed) {
        EXPECT_NE(identify(value), digest);
    }
}

TEST(WorkspaceIntents, ExactFloatBitsAndOrderedPackingSurvive)
{
    const auto original = mixed_intent();
    const auto digest = identify(original);
    auto changed = original;
    changed.assignments.propsets.expected.reals[0] = 0.0f;
    EXPECT_NE(identify(changed), digest);
    changed = original;
    changed.assignments.propsets.desired.reals[0] = std::bit_cast<float>(std::bit_cast<uint32_t>(1.5f) + 1);
    EXPECT_NE(identify(changed), digest);
    changed = original;
    changed.assignments.propsets.fields[0].first = 0;
    changed.assignments.propsets.elements = {1, 2, 0, 0};
    EXPECT_NE(identify(changed), digest); // Equivalent values, different explicit packing.
    changed = original;
    std::swap(changed.assignments.propsets.fields[0], changed.assignments.propsets.fields[1]);
    changed.assignments.propsets.versions = {4, 2, 3, 5};
    EXPECT_NE(identify(changed), digest);
    changed = original;
    std::swap(changed.discards[0], changed.discards[1]);
    EXPECT_NE(identify(changed), digest);
}

TEST(WorkspaceIntents, CompensationHasOneExplicitSelectionAndEpoch)
{
    auto input = empty_intent();
    const auto assignment = identify(input);
    input.kind = WorkspaceIntentKind::compensate;
    input.compensation = {{input.stream, 2}, 4, ObjectHistoryPhase::applied};
    const auto digest = identify(input);
    EXPECT_NE(digest, assignment);
    auto changed = input;
    changed.compensation.phase = ObjectHistoryPhase::undone;
    EXPECT_NE(identify(changed), digest);
    changed = input;
    ++changed.compensation.reference.operation;
    EXPECT_NE(identify(changed), digest);
    changed = input;
    ++changed.compensation.transition;
    EXPECT_NE(identify(changed), digest);
    changed = input;
    ++changed.assignments.propsets.generation;
    EXPECT_NE(identify(changed), digest);
    changed = input;
    changed.discards = {{7, 1}};
    reject(changed);
    changed = input;
    changed.assignments = mixed_intent().assignments;
    reject(changed);
    changed = input;
    changed.compensation.reference.stream = 8;
    reject(changed);
    changed = input;
    changed.compensation.transition = changed.sequence;
    reject(changed);
    changed = input;
    changed.compensation.phase = static_cast<ObjectHistoryPhase>(2);
    reject(changed);
    changed = empty_intent();
    changed.compensation = input.compensation;
    reject(changed);
}

TEST(WorkspaceIntents, AbsentAndPresentEmptyTextHaveDistinctIdentities)
{
    auto input = empty_intent();
    input.assignments.localized = {{{target(), 1, 0}, 1, false, false, "", ""}};
    const auto absent = identify(input);
    input.assignments.localized[0].expected_present = true;
    const auto expected_present = identify(input);
    EXPECT_NE(expected_present, absent);
    input.assignments.localized[0].desired_present = true;
    EXPECT_NE(identify(input), expected_present);
    EXPECT_NE(identify(input), absent);
}

TEST(WorkspaceIntents, BatchFailurePreservesEveryOutputAndValidatesCapacities)
{
    std::array<WorkspaceIntent, 8> input;
    input.fill(empty_intent());
    std::array<WorkspaceRequest, 8> output;
    output.fill({"old", 8, 9, "old digest"});
    input.back().assignments.propsets.world = 0;
    std::string error;
    EXPECT_FALSE(identify_workspace_intents(input, output, error));
    for (const auto& row : output) {
        EXPECT_EQ(row.digest, "old digest");
    }
    input.back().assignments.propsets.world = 11;
    ASSERT_TRUE(identify_workspace_intents(input, output, error)) << error;
    for (const auto& row : output) {
        EXPECT_EQ(row.digest, output.front().digest);
    }
    EXPECT_FALSE(identify_workspace_intents(input, std::span{output}.first(7), error));
    std::array<WorkspaceIntent, 9> oversized;
    std::array<WorkspaceRequest, 9> oversized_output;
    EXPECT_FALSE(identify_workspace_intents(oversized, oversized_output, error));
    EXPECT_TRUE(identify_workspace_intents({}, {}, error)) << error;
}

TEST(WorkspaceIntents, RejectsMalformedPrimitiveShapesAndValues)
{
    const auto original = mixed_intent();
    std::array<WorkspaceIntent, 17> invalid;
    invalid.fill(original);
    invalid[0].assignments.propsets.fields[0].present = false;
    invalid[1].assignments.propsets.fields[0].target.owner = ObjectHandle{};
    invalid[2].assignments.propsets.fields[0].target.schema = 0;
    invalid[3].assignments.propsets.fields[0].target.field = 0;
    invalid[4].assignments.propsets.fields[0].offset = 1;
    invalid[5].assignments.propsets.fields[0].count = 0;
    invalid[6].assignments.propsets.fields[0].first = UINT32_MAX;
    invalid[7].assignments.propsets.expected.integers.push_back(9);
    invalid[8].assignments.propsets.versions.pop_back();
    invalid[9].assignments.propsets.versions[0] = 0;
    invalid[10].assignments.propsets.versions[0] = UINT64_MAX;
    invalid[11].assignments.propsets.desired.reals[0] = std::numeric_limits<float>::infinity();
    invalid[12].assignments.propsets.expected.reals[0] = std::numeric_limits<float>::quiet_NaN();
    invalid[13].assignments.propsets.desired.booleans[0] = 2;
    invalid[14].assignments.propsets.fields[0].primitive = static_cast<smalls::PropsetPrimitive>(3);
    invalid[15].assignments.propsets.elements = {1, 1, 0, 0};
    invalid[15].assignments.propsets.fields[0].first = 0;
    invalid[16].assignments.propsets.elements = {1, 4, 0, 0};
    invalid[16].assignments.propsets.fields[0].first = 0;
    for (const auto& value : invalid) {
        reject(value);
    }
}

TEST(WorkspaceIntents, RejectsMalformedTextIdentityAndHistoryShapes)
{
    const auto original = mixed_intent();
    std::array<WorkspaceIntent, 15> invalid;
    invalid.fill(original);
    invalid[0].store_token[0] = 'A';
    invalid[1].stream = 0;
    invalid[2].sequence = INT64_MAX;
    invalid[3].kind = static_cast<WorkspaceIntentKind>(2);
    invalid[4].assignments.localized[0].desired = std::string("a\0b", 3);
    invalid[5].assignments.localized[0].desired = "\xc0\xaf";
    invalid[6].assignments.localized[0].desired_present = false;
    invalid[7].assignments.localized[0].target.translation = UINT32_MAX;
    invalid[8].assignments.localized[0].target.field = 0;
    invalid[9].assignments.localized[0].desired.assign(object_locstring_text_limit + 1, 'x');
    invalid[10].assignments.localized.push_back(invalid[10].assignments.localized[0]);
    invalid[11].assignments.strrefs[0].version = 0;
    invalid[12].discards[0].stream = 8;
    invalid[13].discards[0].operation = original.sequence;
    invalid[14].discards.push_back(invalid[14].discards[0]);
    for (const auto& value : invalid) {
        reject(value);
    }
}

TEST(WorkspaceIntents, BoundedLargePrimitiveAndTextRequestsRemainIdentifiable)
{
    auto input = empty_intent();
    auto& primitives = input.assignments.propsets;
    for (uint32_t i = 0; i < smalls::propset_snapshot_fields_limit; ++i) {
        primitives.fields.push_back({{target(), 1, i + 1}, smalls::PropsetPrimitive::integer, true,
            smalls::propset_snapshot_page_limit, 0, i * smalls::propset_snapshot_page_limit, smalls::propset_snapshot_page_limit});
    }
    primitives.expected.integers.assign(propset_assignment_elements_limit, 1);
    primitives.desired.integers.assign(propset_assignment_elements_limit, 2);
    primitives.versions.assign(propset_assignment_elements_limit, 1);
    EXPECT_EQ(identify(input), identify(input));
    primitives.fields.push_back(primitives.fields.back());
    reject(input);

    input = empty_intent();
    for (uint32_t i = 0; i < object_locstring_bytes_limit / object_locstring_text_limit; ++i) {
        input.assignments.localized.push_back({{target(), i + 1, 0}, 1, true, true,
            std::string(object_locstring_text_limit, 'a'), std::string(object_locstring_text_limit, 'b')});
    }
    EXPECT_EQ(identify(input), identify(input));
    input.assignments.localized.push_back({{target(), 99, 0}, 1, true, true, "a", "b"});
    reject(input);
}

TEST(WorkspaceIntents, OwnerLimitCombinesPrimitiveAndTextPartitions)
{
    auto input = empty_intent();
    for (uint32_t i = 0; i < smalls::propset_snapshot_objects_limit; ++i) {
        input.assignments.strrefs.push_back({{target(i), 1}, 1, 1, 2});
    }
    EXPECT_EQ(identify(input), identify(input));
    input.assignments.localized.push_back({{target(100), 1, 0}, 1, true, true, "a", "b"});
    reject(input);
}

TEST(WorkspaceIntents, WireRoundtripsMixedIndexedAndCompensationWithExactIdentity)
{
    std::array<WorkspaceIntent, 4> input{empty_intent(), mixed_intent(), mixed_intent(), empty_intent()};
    input[2].assignments.propsets.fields[0].first = 0;
    input[2].assignments.propsets.elements = {1, 2, 0, 0};
    input[3].kind = WorkspaceIntentKind::compensate;
    input[3].compensation = {{7, 1}, 2, ObjectHistoryPhase::undone};
    std::array<std::string, 4> encoded;
    std::string error;
    ASSERT_TRUE(encode_workspace_intents(input, encoded, error)) << error;
    std::array<std::string_view, 4> views;
    for (size_t i = 0; i < views.size(); ++i) {
        views[i] = encoded[i];
    }
    std::array<WorkspaceIntent, 4> decoded;
    ASSERT_TRUE(decode_workspace_intents(views, decoded, error)) << error;
    std::array<std::string, 4> repeated;
    ASSERT_TRUE(encode_workspace_intents(decoded, repeated, error)) << error;
    EXPECT_EQ(encoded, repeated);
    for (size_t i = 0; i < input.size(); ++i) {
        EXPECT_EQ(identify(input[i]), identify(decoded[i]));
        EXPECT_EQ(input[i].assignments, decoded[i].assignments);
    }
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded[1].assignments.propsets.expected.reals[0]),
        std::bit_cast<uint32_t>(-0.0f));
}

TEST(WorkspaceIntents, WireRejectsEveryTruncationAndPreservesWholeBatch)
{
    const auto input = mixed_intent();
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error)) << error;
    for (size_t length = 0; length < bytes.size(); ++length) {
        const std::array<std::string_view, 2> truncated{bytes, std::string_view{bytes}.substr(0, length)};
        std::array<WorkspaceIntent, 2> output{empty_intent(), empty_intent()};
        output[0].sequence = 101;
        output[1].sequence = 102;
        EXPECT_FALSE(decode_workspace_intents(truncated, output, error)) << length;
        EXPECT_EQ(output[0].sequence, 101);
        EXPECT_EQ(output[1].sequence, 102);
    }
}

TEST(WorkspaceIntents, WireRejectsMalformedHeaderCountsFlagsAndTrailingBytes)
{
    const auto input = mixed_intent();
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error)) << error;
    std::array<std::string, 9> invalid;
    invalid.fill(bytes);
    invalid[0][0] = 'X';
    invalid[1][4] = 2;           // Unsupported version.
    invalid[2][8] = 2;           // Unsupported kind.
    invalid[3][9] = 65;          // Store token length.
    invalid[4][109] = char(255); // Field group count >128.
    invalid[5][130] = 2;         // Primitive presence is not a canonical bool.
    invalid[6][129] = 3;         // Unknown primitive.
    invalid[7].push_back('\0');
    invalid[8].resize(65537, '\0');
    for (const auto& value : invalid) {
        const std::string_view view = value;
        auto output = empty_intent();
        output.sequence = 99;
        EXPECT_FALSE(decode_workspace_intents({&view, 1}, {&output, 1}, error));
        EXPECT_EQ(output.sequence, 99);
    }
}

TEST(WorkspaceIntents, WireLimitDoesNotSplitAtomicEditsOrLimitHostIdentity)
{
    auto input = empty_intent();
    for (uint32_t i = 0; i < 2; ++i) {
        input.assignments.localized.push_back({{target(), i + 1, 0}, 1, true, true,
            std::string(object_locstring_text_limit, 'a'), std::string(object_locstring_text_limit, 'b')});
    }
    EXPECT_EQ(identify(input), identify(input));
    std::array<WorkspaceIntent, 2> batch{empty_intent(), input};
    std::array<std::string, 2> output{"first", "second"};
    std::string error;
    EXPECT_FALSE(encode_workspace_intents(batch, output, error));
    EXPECT_EQ(output[0], "first");
    EXPECT_EQ(output[1], "second");
    // The exact cap is accepted; one more byte rejects without publishing.
    input.assignments.localized.back().desired.resize(object_locstring_text_limit - 317);
    std::string bytes;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error)) << error;
    ASSERT_EQ(bytes.size(), 65536u);
    input.assignments.localized.back().desired.push_back('b');
    EXPECT_FALSE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes.size(), 65536u);
}

TEST(WorkspaceIntents, WireBatchCapsAndEmptyBatches)
{
    std::string error;
    EXPECT_TRUE(encode_workspace_intents({}, {}, error));
    EXPECT_TRUE(decode_workspace_intents({}, {}, error));
    std::array<WorkspaceIntent, 9> intents;
    intents.fill(empty_intent());
    std::array<std::string, 9> bytes;
    std::array<std::string_view, 9> views;
    EXPECT_FALSE(encode_workspace_intents(intents, bytes, error));
    EXPECT_FALSE(decode_workspace_intents(views, intents, error));
    EXPECT_FALSE(encode_workspace_intents({intents.data(), 1}, {}, error));
    EXPECT_FALSE(decode_workspace_intents({views.data(), 1}, {}, error));
}

WorkspaceCaptureQuery capture_query()
{
    return {17, 11, 13, {{{target(), 101, 1}, 1, 2}}, {{target(), "chronicle_title", 0}, {target(), "chronicle_title", UINT32_MAX}}};
}
WorkspaceCaptureReply capture_reply()
{
    WorkspaceCaptureReply result{17, WorkspaceCaptureStatus::ready, mixed_intent().assignments};
    result.assignments.propsets.desired = result.assignments.propsets.expected;
    for (auto& row : result.assignments.localized) {
        row.desired_present = row.expected_present;
        row.desired = row.expected;
    }
    for (auto& row : result.assignments.strrefs) {
        row.desired = row.expected;
    }
    return result;
}

TEST(WorkspaceIntents, CaptureQueriesAndBaselinesRoundtripWithoutDurableIdentity)
{
    const auto query = capture_query();
    const auto reply = capture_reply();
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    std::string_view view = bytes;
    WorkspaceCaptureQuery decoded;
    ASSERT_TRUE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error)) << error;
    view = bytes;
    WorkspaceCaptureReply received;
    ASSERT_TRUE(decode_workspace_capture_replies({&view, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, reply);
    EXPECT_EQ(std::bit_cast<uint32_t>(received.assignments.propsets.expected.reals[0]), std::bit_cast<uint32_t>(-0.0f));
    EXPECT_EQ(std::bit_cast<uint32_t>(received.assignments.propsets.desired.reals[0]), std::bit_cast<uint32_t>(-0.0f));
    WorkspaceCaptureReply denied{17, WorkspaceCaptureStatus::denied, {}};
    denied.assignments.propsets.world = 11;
    denied.assignments.propsets.generation = 13;
    ASSERT_TRUE(encode_workspace_capture_replies({&denied, 1}, {&bytes, 1}, error)) << error;
    view = bytes;
    ASSERT_TRUE(decode_workspace_capture_replies({&view, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, denied);
}

TEST(WorkspaceIntents, CaptureTruncationsAndMalformedFramesPreserveEntireBatches)
{
    const auto query = capture_query();
    const auto reply = capture_reply();
    std::string query_bytes, reply_bytes, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&query_bytes, 1}, error));
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&reply_bytes, 1}, error));
    for (size_t n = 0; n < query_bytes.size(); ++n) {
        const std::array<std::string_view, 2> input{query_bytes, std::string_view{query_bytes}.substr(0, n)};
        std::array<WorkspaceCaptureQuery, 2> output;
        output[0].request = 100;
        output[1].request = 101;
        EXPECT_FALSE(decode_workspace_capture_queries(input, output, error)) << n;
        EXPECT_EQ(output[0].request, 100u);
        EXPECT_EQ(output[1].request, 101u);
    }
    for (size_t n = 0; n < reply_bytes.size(); ++n) {
        const std::array<std::string_view, 2> input{reply_bytes, std::string_view{reply_bytes}.substr(0, n)};
        std::array<WorkspaceCaptureReply, 2> output;
        output[0].request = 100;
        output[1].request = 101;
        EXPECT_FALSE(decode_workspace_capture_replies(input, output, error)) << n;
        EXPECT_EQ(output[0].request, 100u);
        EXPECT_EQ(output[1].request, 101u);
    }
    for (int mode = 0; mode < 4; ++mode) {
        auto bytes = query_bytes;
        if (mode == 0) { bytes[4] = 2; }
        if (mode == 1) { bytes[48] = char(255); }
        if (mode == 2) { bytes.push_back('x'); }
        if (mode == 3) { bytes.resize(65537); }
        const std::string_view input = bytes;
        WorkspaceCaptureQuery output;
        output.request = 100;
        EXPECT_FALSE(decode_workspace_capture_queries({&input, 1}, {&output, 1}, error));
        EXPECT_EQ(output.request, 100u);
    }
}

TEST(WorkspaceIntents, CaptureQueryLimitsAndDuplicatesRejectBeforeOutput)
{
    const auto valid = capture_query();
    for (int mode = 0; mode < 10; ++mode) {
        auto bad = valid;
        if (mode == 0) { bad.request = 0; }
        if (mode == 1) { bad.generation = 0; }
        if (mode == 2) { bad.texts[0].field.assign(257, 'x'); }
        if (mode == 3) { bad.texts[0].field = "\xc0\xaf"; }
        if (mode == 4) { bad.texts.push_back(bad.texts[0]); }
        if (mode == 5) { bad.primitives.push_back(bad.primitives[0]); }
        if (mode == 6) { bad.primitives[0].count = 129; }
        if (mode == 7) { bad.texts[0].translation = 99; }
        if (mode == 8) {
            bad.texts.clear();
            bad.primitives.clear();
        }
        if (mode == 9) {
            for (uint32_t n = 0; n < 17; ++n) {
                bad.texts.push_back({target(n), "other", 0});
            }
        }
        const std::array input{valid, bad};
        std::array<std::string, 2> output{"first", "second"};
        std::string error;
        EXPECT_FALSE(encode_workspace_capture_queries(input, output, error)) << mode;
        EXPECT_EQ(output[0], "first");
        EXPECT_EQ(output[1], "second");
    }
}

TEST(WorkspaceIntents, CaptureRepliesRejectChangesAndOversizedValues)
{
    const auto valid = capture_reply();
    for (int mode = 0; mode < 7; ++mode) {
        auto bad = valid;
        if (mode == 0) { bad.status = WorkspaceCaptureStatus::denied; }
        if (mode == 1) { bad.assignments.propsets.desired.reals[0] = 0.0f; }
        if (mode == 2) { bad.assignments.localized[0].desired = "changed"; }
        if (mode == 3) { bad.assignments.strrefs[0].desired = 1; }
        if (mode == 4) { bad.assignments.propsets.desired.integers[0] = 20; }
        if (mode == 5) { bad.assignments.propsets.desired.booleans[0] = 1; }
        if (mode == 6) {
            bad.assignments.localized.clear();
            for (uint32_t n = 0; n < 2; ++n) {
                bad.assignments.localized.push_back({{target(), n + 1, 0}, 1, true, true,
                    std::string(object_locstring_text_limit, 'a'), std::string(object_locstring_text_limit, 'a')});
            }
        }
        const std::array input{valid, bad};
        std::array<std::string, 2> output{"first", "second"};
        std::string error;
        EXPECT_FALSE(encode_workspace_capture_replies(input, output, error)) << mode;
        EXPECT_EQ(output[0], "first");
        EXPECT_EQ(output[1], "second");
    }
}

TEST(WorkspaceIntents, CaptureCodecPreservesCanonicalV1IntentIdentity)
{
    EXPECT_EQ(identify(empty_intent()), "d6602e919cb912b25d3e6f962c24afdb972ac32e6b19c37eacfd31f74b46ff76");
}

TEST(WorkspaceIntents, CaptureBatchBoundsAndInvalidReplyHeadersPreserveOutput)
{
    std::array<WorkspaceCaptureQuery, 9> queries;
    queries.fill(capture_query());
    std::array<WorkspaceCaptureReply, 9> replies;
    replies.fill(capture_reply());
    std::array<std::string, 9> bytes;
    std::array<std::string_view, 9> views;
    std::string error;
    EXPECT_TRUE(encode_workspace_capture_queries({}, {}, error));
    EXPECT_TRUE(decode_workspace_capture_queries({}, {}, error));
    EXPECT_TRUE(encode_workspace_capture_replies({}, {}, error));
    EXPECT_TRUE(decode_workspace_capture_replies({}, {}, error));
    EXPECT_FALSE(encode_workspace_capture_queries(queries, bytes, error));
    EXPECT_FALSE(decode_workspace_capture_queries(views, queries, error));
    EXPECT_FALSE(encode_workspace_capture_replies(replies, bytes, error));
    EXPECT_FALSE(decode_workspace_capture_replies(views, replies, error));
    EXPECT_FALSE(encode_workspace_capture_queries(std::span{queries}.first(1), {}, error));
    EXPECT_FALSE(decode_workspace_capture_queries(std::span{views}.first(1), {}, error));
    EXPECT_FALSE(encode_workspace_capture_replies(std::span{replies}.first(1), {}, error));
    EXPECT_FALSE(decode_workspace_capture_replies(std::span{views}.first(1), {}, error));
    ASSERT_TRUE(encode_workspace_capture_queries(std::span{queries}.first(8), std::span{bytes}.first(8), error));
    for (size_t i = 0; i < 8; ++i) {
        views[i] = bytes[i];
    }
    EXPECT_TRUE(decode_workspace_capture_queries(std::span{views}.first(8), std::span{queries}.first(8), error));
    ASSERT_TRUE(encode_workspace_capture_replies(std::span{replies}.first(8), std::span{bytes}.first(8), error));
    for (size_t i = 0; i < 8; ++i) {
        views[i] = bytes[i];
    }
    EXPECT_TRUE(decode_workspace_capture_replies(std::span{views}.first(8), std::span{replies}.first(8), error));
    const auto valid = bytes[0];
    for (int mode = 0; mode < 4; ++mode) {
        bytes[0] = valid;
        if (mode == 0) { bytes[0][4] = 2; }
        if (mode == 1) { bytes[0][16] = 3; }
        if (mode == 2) { bytes[0][53] = char(255); }
        if (mode == 3) { bytes[0].push_back('x'); }
        views[0] = bytes[0];
        replies[0].request = 100;
        EXPECT_FALSE(decode_workspace_capture_replies(std::span{views}.first(1), std::span{replies}.first(1), error));
        EXPECT_EQ(replies[0].request, 100u);
    }
}

TEST(WorkspaceIntents, PlainStringsRoundTripAndKeepLegacyIdentities)
{
    auto input = mixed_intent();
    const auto legacy = identify(input);
    input.assignments.strings = {{{target(), 90}, 3, "Before", "After"}};
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes[4], 1);
    const std::string_view view = bytes;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
    EXPECT_EQ(identify(decoded), identify(input));
    EXPECT_NE(identify(input), legacy);
    auto changed = input;
    changed.assignments.strings[0].desired = "Another";
    EXPECT_NE(identify(changed), identify(input));
    input.assignments.strings.clear();
    EXPECT_EQ(identify(input), legacy);
}

TEST(WorkspaceIntents, PlainStringsRejectInvalidRowsAndTruncatedFramesAtomically)
{
    auto input = empty_intent();
    input.assignments.strings = {{{target(), 90}, 3, "Before", "After"}};
    for (int mode = 0; mode < 10; ++mode) {
        auto bad = input;
        auto& row = bad.assignments.strings[0];
        if (mode == 0) { row.version = 0; }
        if (mode == 1) { row.target.field = 0; }
        if (mode == 2) { row.expected = std::string("a\0b", 3); }
        if (mode == 3) { row.desired = std::string(1, char(0xff)); }
        if (mode == 4) { row.desired.resize(object_locstring_text_limit + 1, 'x'); }
        if (mode == 5) { bad.assignments.strings.push_back(row); }
        if (mode == 6) { bad.assignments.localized = {{{target(), 90, 0}, 3, true, true, "A", "B"}}; }
        if (mode == 7) { bad.assignments.strrefs = {{{target(), 90}, 3, 1, 2}}; }
        if (mode == 8) { bad.kind = WorkspaceIntentKind::compensate; }
        if (mode == 9) { bad.assignments.strings.resize(object_locstring_batch_limit + 1, row); }
        reject(bad);
    }
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error)) << error;
    for (size_t n = 0; n < bytes.size(); ++n) {
        const std::array<std::string_view, 2> views{bytes, std::string_view{bytes}.substr(0, n)};
        std::array<WorkspaceIntent, 2> output;
        output[0].stream = 100;
        output[1].stream = 101;
        EXPECT_FALSE(decode_workspace_intents(views, output, error)) << n;
        EXPECT_EQ(output[0].stream, 100);
        EXPECT_EQ(output[1].stream, 101);
    }
}

TEST(WorkspaceIntents, PlainCaptureSelectorsAndBaselinesUseVersionTwo)
{
    auto query = capture_query();
    query.texts.push_back({target(), "notes", plain_text_selector});
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes[4], 1);
    std::string_view view = bytes;
    WorkspaceCaptureQuery decoded;
    ASSERT_TRUE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
    bytes[4] = 2;
    EXPECT_FALSE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error));
    auto reply = capture_reply();
    reply.assignments.strings = {{{target(), 90}, 3, "Notes", "Notes"}};
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes[4], 1);
    view = bytes;
    WorkspaceCaptureReply decoded_reply;
    ASSERT_TRUE(decode_workspace_capture_replies({&view, 1}, {&decoded_reply, 1}, error)) << error;
    EXPECT_EQ(decoded_reply, reply);
    reply.assignments.strings[0].desired = "Changed";
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error));
    reply.assignments.strings[0].desired = "Notes";
    reply.status = WorkspaceCaptureStatus::denied;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error));
}

} // namespace

TEST(WorkspaceIntents, SpatialIntentsAndCapturesRoundtripExactVersionThreeIdentity)
{
    auto input = mixed_intent();
    input.assignments.spatial.push_back({{target(), ObjectSpatialField::position}, 1, glm::vec3{0.0f}, {-0.0f, 1.0f, 2.0f}});
    const auto digest = identify(input);
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes[4], 1);
    std::string_view view = bytes;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
    EXPECT_EQ(identify(decoded), digest);
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.assignments.spatial[0].desired.x), 0x80000000u);
    decoded.assignments.spatial[0].desired.x = 0.0f;
    EXPECT_NE(identify(decoded), digest);
    for (size_t count = 0; count < bytes.size(); ++count) {
        view = std::string_view{bytes}.substr(0, count);
        WorkspaceIntent output = input;
        EXPECT_FALSE(decode_workspace_intents({&view, 1}, {&output, 1}, error));
        EXPECT_EQ(output.assignments, input.assignments);
    }
    auto query = capture_query();
    query.spatial = {{target(), ObjectSpatialField::position}};
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes[4], 1);
    view = bytes;
    WorkspaceCaptureQuery captured;
    ASSERT_TRUE(decode_workspace_capture_queries({&view, 1}, {&captured, 1}, error)) << error;
    EXPECT_EQ(captured, query);
    for (size_t count = 0; count < bytes.size(); ++count) {
        view = std::string_view{bytes}.substr(0, count);
        EXPECT_FALSE(decode_workspace_capture_queries({&view, 1}, {&captured, 1}, error));
        EXPECT_EQ(captured, query);
    }
    auto reply = capture_reply();
    reply.assignments.spatial = input.assignments.spatial;
    reply.assignments.spatial[0].expected = reply.assignments.spatial[0].desired;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes[4], 1);
    view = bytes;
    WorkspaceCaptureReply received;
    ASSERT_TRUE(decode_workspace_capture_replies({&view, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, reply);
    EXPECT_EQ(std::bit_cast<uint32_t>(received.assignments.spatial[0].expected.x), 0x80000000u);
    for (size_t count = 0; count < bytes.size(); ++count) {
        view = std::string_view{bytes}.substr(0, count);
        EXPECT_FALSE(decode_workspace_capture_replies({&view, 1}, {&received, 1}, error));
        EXPECT_EQ(received, reply);
    }
    reply.assignments.spatial[0].desired.x = 0.0f;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error));
}

TEST(WorkspaceIntents, SpatialInputsRejectMalformedSlotsAndCombinedOwnerOverflow)
{
    auto valid = empty_intent();
    valid.assignments.spatial.push_back({{target(), ObjectSpatialField::position}, 1, glm::vec3{0.0f}, glm::vec3{1.0f}});
    for (int mode = 0; mode < 8; ++mode) {
        auto invalid = valid;
        auto& row = invalid.assignments.spatial[0];
        if (mode == 0) { row.target.field = ObjectSpatialField(255); }
        if (mode == 1) { row.version = 0; }
        if (mode == 2) { row.expected.x = std::numeric_limits<float>::infinity(); }
        if (mode == 3) { row.target.field = ObjectSpatialField::scale; }
        if (mode == 4) { invalid.assignments.spatial.push_back(row); }
        if (mode == 5) { invalid.assignments.spatial.resize(49, row); }
        if (mode == 6) { row.target.owner = ObjectHandle{}; }
        if (mode == 7) {
            for (uint32_t i = 0; i < 16; ++i) {
                invalid.assignments.strrefs.push_back({{target(i), 1}, 1, 0, 1});
            }
        }
        reject(invalid);
    }
    auto query = capture_query();
    query.spatial = {{target(), ObjectSpatialField(255)}};
    std::string bytes = "preserved", error;
    EXPECT_FALSE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "preserved");
    query.spatial = {{target(), ObjectSpatialField::position}, {target(), ObjectSpatialField::position}};
    EXPECT_FALSE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "preserved");
}

TEST(WorkspaceIntents, SpawnWireRoundtripsBitsIdentityAndCaptureSelectors)
{
    auto input = mixed_intent();
    input.assignments.spawns.push_back({target(), 1, {{{0, 2, 3}, 0}}, {{{-0.0f, 2, 3}, 0}}});
    const auto digest = identify(input);
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes[4], 1);
    std::string_view view = bytes;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(identify(decoded), digest);
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.assignments.spawns[0].desired[0].position.x), 0x80000000u);
    decoded.assignments.spawns[0].desired[0].position.x = 0;
    EXPECT_NE(identify(decoded), digest);
    for (size_t count = 0; count < bytes.size(); ++count) {
        view = std::string_view{bytes}.substr(0, count);
        auto output = input;
        EXPECT_FALSE(decode_workspace_intents({&view, 1}, {&output, 1}, error));
        EXPECT_EQ(output.assignments, input.assignments);
    }
    WorkspaceCaptureQuery query{1, 11, 13};
    query.spawns = {target()};
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    view = bytes;
    WorkspaceCaptureQuery restored;
    ASSERT_TRUE(decode_workspace_capture_queries({&view, 1}, {&restored, 1}, error)) << error;
    EXPECT_EQ(restored, query);
    WorkspaceCaptureReply reply;
    reply.request = 1;
    reply.status = WorkspaceCaptureStatus::ready;
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.spawns = input.assignments.spawns;
    reply.assignments.spawns[0].expected = reply.assignments.spawns[0].desired;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error)) << error;
    view = bytes;
    WorkspaceCaptureReply received;
    ASSERT_TRUE(decode_workspace_capture_replies({&view, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(received.assignments.spawns[0].expected[0].position.x), 0x80000000u);
    bytes = "retained";
    reply.assignments.spawns[0].desired[0].position.x = 0;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error));
    reply.status = WorkspaceCaptureStatus::denied;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "retained");
}

TEST(WorkspaceIntents, SpawnWireRejectsMalformedAndOversizedAtomicBatches)
{
    auto input = empty_intent();
    input.assignments.spawns.push_back({target(), 1, {{{0, 2, 3}, 0}}, {}});
    std::string bytes, error;
    for (int mode = 0; mode < 7; ++mode) {
        auto invalid = input;
        auto& row = invalid.assignments.spawns[0];
        if (mode == 0) { row.version = 0; }
        if (mode == 1) { row.target = ObjectHandle{}; }
        if (mode == 2) { row.expected[0].orientation = std::numeric_limits<float>::infinity(); }
        if (mode == 3) { invalid.assignments.spawns.push_back(row); }
        if (mode == 4) { row.expected.resize(object_spawn_points_limit + 1); }
        if (mode == 5) { invalid.kind = WorkspaceIntentKind::compensate; }
        if (mode == 6) {
            row.expected.resize(object_spawn_points_limit);
            row.desired = row.expected;
            auto second = row;
            second.target = target(7);
            invalid.assignments.spawns.push_back(std::move(second));
        }
        bytes = "retained";
        EXPECT_FALSE(encode_workspace_intents({&invalid, 1}, {&bytes, 1}, error)) << mode;
        EXPECT_EQ(bytes, "retained");
    }
    WorkspaceCaptureQuery query{1, 11, 13};
    query.spawns = {target(), target()};
    EXPECT_FALSE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "retained");
}

TEST(WorkspaceIntents, VariableCaptureQueriesPreserveTypedSlotsAndRejectEveryTruncation)
{
    auto query = capture_query();
    query.variables = {{target(), "same", ScalarVariableType::integer},
        {target(), "same", ScalarVariableType::floating},
        {target(), "", ScalarVariableType::string}};
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(bytes[4]), 1);
    std::string_view view = bytes;
    WorkspaceCaptureQuery result;
    ASSERT_TRUE(decode_workspace_capture_queries({&view, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result, query);
    for (size_t length = 0; length < bytes.size(); ++length) {
        view = std::string_view{bytes}.substr(0, length);
        EXPECT_FALSE(decode_workspace_capture_queries({&view, 1}, {&result, 1}, error)) << length;
        EXPECT_EQ(result, query);
    }
    bytes[bytes.size() - 29] = 4;
    view = bytes;
    EXPECT_FALSE(decode_workspace_capture_queries({&view, 1}, {&result, 1}, error));
    EXPECT_EQ(result, query);
}

TEST(WorkspaceIntents, VariableCaptureQueryLimitsPreservePriorOutput)
{
    WorkspaceCaptureQuery query{1, 11, 13};
    query.variables = {{target(), "name", ScalarVariableType::integer}};
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    for (int mode = 0; mode < 8; ++mode) {
        auto invalid = query;
        auto& row = invalid.variables[0];
        if (mode == 0) { invalid.variables.push_back(row); }
        if (mode == 1) { row.type = static_cast<ScalarVariableType>(0); }
        if (mode == 2) { row.name = std::string("a\0b", 3); }
        if (mode == 3) { row.name = std::string(1, char(0xff)); }
        if (mode == 4) { row.name.resize(scalar_variable_text_limit + 1, 'a'); }
        if (mode == 5) { row.owner = ObjectHandle{}; }
        if (mode == 6) {
            for (unsigned i = 0; i < 16; ++i) {
                invalid.variables.push_back({target(i), "name", ScalarVariableType::integer});
            }
        }
        if (mode == 7) {
            row.name.assign(scalar_variable_text_limit, 'a');
            const auto name = row.name;
            for (unsigned i = 0; i < 4; ++i) {
                invalid.variables.push_back({target(i), name, ScalarVariableType::integer});
            }
        }
        bytes = "retained";
        EXPECT_FALSE(encode_workspace_capture_queries({&invalid, 1}, {&bytes, 1}, error)) << mode;
        EXPECT_EQ(bytes, "retained");
    }
}

TEST(WorkspaceIntents, VariableValuesRoundtripWithExactReceiptAndCaptureFloatBits)
{
    auto input = mixed_intent();
    ScalarVariableAssignment integer;
    integer.expected.name = integer.desired.name = "same";
    integer.desired_present = true;
    integer.desired.integer = -42;
    ScalarVariableAssignment real;
    real.expected.name = real.desired.name = "same";
    real.expected.type = real.desired.type = ScalarVariableType::floating;
    real.expected_present = real.desired_present = true;
    real.expected.floating = -0.0f;
    real.desired.floating = 1.25f;
    ScalarVariableAssignment text;
    text.expected.name = text.desired.name = "";
    text.expected.type = text.desired.type = ScalarVariableType::string;
    text.expected_present = true;
    text.expected.string = "before";
    input.assignments.variables = {{target(), 1, integer}, {target(), 2, real}, {target(), 3, text}};
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(bytes[4]), 1);
    std::string_view view = bytes;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
    EXPECT_EQ(identify(decoded), identify(input));
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.assignments.variables[1].values.expected.floating), 0x80000000u);
    for (size_t length = 0; length < bytes.size(); ++length) {
        view = std::string_view{bytes}.substr(0, length);
        EXPECT_FALSE(decode_workspace_intents({&view, 1}, {&decoded, 1}, error)) << length;
        EXPECT_EQ(decoded.assignments, input.assignments);
    }
    auto changed = input;
    changed.assignments.variables[0].values.desired.integer++;
    EXPECT_NE(identify(changed), identify(input));
    WorkspaceCaptureReply reply{1, WorkspaceCaptureStatus::ready};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.variables = input.assignments.variables;
    for (auto& row : reply.assignments.variables) {
        row.values.desired = row.values.expected;
        row.values.desired_present = row.values.expected_present;
    }
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error)) << error;
    view = bytes;
    WorkspaceCaptureReply captured;
    ASSERT_TRUE(decode_workspace_capture_replies({&view, 1}, {&captured, 1}, error)) << error;
    EXPECT_EQ(captured, reply);
    reply.assignments.variables[1].values.desired.floating = 0.0f;
    bytes = "retained";
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "retained");
}

TEST(WorkspaceIntents, InvalidVariableValuesRejectBeforePublication)
{
    auto input = empty_intent();
    ScalarVariableAssignment values;
    values.expected.name = values.desired.name = "slot";
    values.desired_present = true;
    values.desired.integer = 7;
    input.assignments.variables = {{target(), 1, values}};
    for (int mode = 0; mode < 9; ++mode) {
        auto invalid = input;
        auto& row = invalid.assignments.variables[0];
        if (mode == 0) { row.version = 0; }
        if (mode == 1) { row.values.desired.name = "other"; }
        if (mode == 2) { row.values.desired.type = ScalarVariableType::floating; }
        if (mode == 3) { row.values.expected.integer = 1; }
        if (mode == 4) { row.values.desired.floating = 1; }
        if (mode == 5) { row.values.desired.string = "inactive"; }
        if (mode == 6) { invalid.assignments.variables.push_back(row); }
        if (mode == 7) { row.values.expected.name = row.values.desired.name = std::string(1, char(0xff)); }
        if (mode == 8) { invalid.kind = WorkspaceIntentKind::compensate; }
        std::string bytes = "retained", error;
        EXPECT_FALSE(encode_workspace_intents({&invalid, 1}, {&bytes, 1}, error)) << mode;
        EXPECT_EQ(bytes, "retained");
        reject(invalid);
    }
}

TEST(WorkspaceIntents, VariableRepliesRejectTruncationChangedAndFailedBaselines)
{
    WorkspaceCaptureReply reply{1, WorkspaceCaptureStatus::ready};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    ScalarVariableAssignment values;
    values.expected.name = values.desired.name = "v";
    values.expected_present = values.desired_present = true;
    values.expected.integer = values.desired.integer = 10;
    reply.assignments.variables = {{target(), 1, values}};
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error)) << error;
    WorkspaceCaptureReply output = reply;
    for (size_t length = 0; length < bytes.size(); ++length) {
        const std::string_view view{bytes.data(), length};
        EXPECT_FALSE(decode_workspace_capture_replies({&view, 1}, {&output, 1}, error));
        EXPECT_EQ(output, reply);
    }
    // Desired integer precedes the 76 trailing empty section bytes; corrupt a complete frame.
    bytes[bytes.size() - 80] = 11;
    std::string_view view = bytes;
    EXPECT_FALSE(decode_workspace_capture_replies({&view, 1}, {&output, 1}, error));
    EXPECT_EQ(output, reply);
    reply.status = WorkspaceCaptureStatus::denied;
    bytes = "retained";
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "retained");
}

TEST(WorkspaceIntents, NewVariableDestinationsUseVersionSixAndRejectMalformedFlags)
{
    WorkspaceCaptureQuery query{1, 11, 13};
    query.variables = {{target(), "existing", ScalarVariableType::integer},
        {target(), "destination", ScalarVariableType::integer}};
    query.variable_new_names = {0, 1};
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(bytes[4]), 1);
    std::string_view view = bytes;
    WorkspaceCaptureQuery decoded;
    ASSERT_TRUE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
    for (size_t length = 0; length < bytes.size(); ++length) {
        view = std::string_view{bytes}.substr(0, length);
        EXPECT_FALSE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error)) << length;
        EXPECT_EQ(decoded, query);
    }
    for (const uint8_t flag : {uint8_t{0}, uint8_t{2}, uint8_t{255}}) {
        auto invalid = bytes;
        invalid[invalid.size() - 25] = static_cast<char>(flag);
        view = invalid;
        EXPECT_FALSE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, query);
    }
    for (const auto& flags : {std::vector<uint8_t>{1}, std::vector<uint8_t>{0, 0}, std::vector<uint8_t>{0, 2}}) {
        auto invalid = query;
        invalid.variable_new_names = flags;
        std::string retained = "retained";
        EXPECT_FALSE(encode_workspace_capture_queries({&invalid, 1}, {&retained, 1}, error));
        EXPECT_EQ(retained, "retained");
    }
    query.variables[1].name.clear();
    EXPECT_FALSE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error));
}

TEST(WorkspaceIntents, PlacementVersionSixRoundtripAndAtomicMalformedRejection)
{
    auto input = empty_intent();
    input.assignments.placements.push_back({{target(1), target(2)}, 7, {1, 2}, {3, 4}});
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1u);
    const std::string_view bytes = wire;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
    EXPECT_EQ(identify(decoded), identify(input));
    for (size_t count = 0; count < bytes.size(); ++count) {
        const auto truncated = bytes.substr(0, count);
        auto output = empty_intent();
        EXPECT_FALSE(decode_workspace_intents({&truncated, 1}, {&output, 1}, error)) << count;
        EXPECT_EQ(output.assignments, empty_intent().assignments);
    }
    for (int mode = 0; mode < 6; ++mode) {
        auto invalid = input;
        if (mode == 0) { invalid.assignments.placements[0].target.item = target(1); }
        if (mode == 1) { invalid.assignments.placements[0].version = 0; }
        if (mode == 2) { invalid.assignments.placements.push_back(invalid.assignments.placements[0]); }
        if (mode == 3) { invalid.assignments.placements[0].target.owner.type = ObjectType::area; }
        if (mode == 4) { invalid.assignments.placements.resize(129, invalid.assignments.placements[0]); }
        if (mode == 5) { invalid.assignments.strings.push_back({{target(), 1}, 1, "", "mixed"}); }
        reject(invalid);
    }
    auto changed = input;
    changed.assignments.placements[0].desired.x++;
    EXPECT_NE(identify(changed), identify(input));
    WorkspaceCaptureReply reply{1, WorkspaceCaptureStatus::ready, input.assignments};
    wire = "retained";
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&wire, 1}, error));
    EXPECT_EQ(wire, "retained");
    reply.assignments.placements[0].desired = reply.assignments.placements[0].expected;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1u);
    const std::string_view baseline = wire;
    WorkspaceCaptureReply captured;
    ASSERT_TRUE(decode_workspace_capture_replies({&baseline, 1}, {&captured, 1}, error)) << error;
    EXPECT_EQ(captured, reply);
    reply.status = WorkspaceCaptureStatus::denied;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&wire, 1}, error));
}

TEST(WorkspaceIntents, PlacementCaptureVersionSevenRejectsMalformedBatchesAtomically)
{
    WorkspaceCaptureQuery query{1, 11, 13};
    query.placements = {{target(1), target(2)}};
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(bytes[4]), 1);
    EXPECT_EQ(bytes.size(), 112u); // Header, preview/empty counts, placement count, pair, trailing empty counts.
    std::string_view view = bytes;
    WorkspaceCaptureQuery decoded;
    ASSERT_TRUE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
    for (size_t length = 0; length < bytes.size(); ++length) {
        view = std::string_view{bytes}.substr(0, length);
        EXPECT_FALSE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, query);
    }
    for (int mode = 0; mode < 6; ++mode) {
        auto invalid = query;
        if (mode == 0) { invalid.placements[0].item = target(1); }
        if (mode == 1) { invalid.placements[0].owner.type = ObjectType::area; }
        if (mode == 2) { invalid.placements.push_back(invalid.placements[0]); }
        if (mode == 3) { invalid.placements.resize(129, invalid.placements[0]); }
        if (mode == 4) { invalid.spawns.push_back(target(1)); }
        if (mode == 5) { invalid.placements[0].item.id = object_invalid; }
        std::string retained = "retained";
        EXPECT_FALSE(encode_workspace_capture_queries({&invalid, 1}, {&retained, 1}, error));
        EXPECT_EQ(retained, "retained");
    }
    for (const uint8_t count : {uint8_t{0}, uint8_t{129}, uint8_t{255}}) {
        auto invalid = bytes;
        invalid[72] = static_cast<char>(count);
        view = invalid;
        EXPECT_FALSE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, query);
    }
}

TEST(WorkspaceIntents, PlacementCaptureBoundsCountGridOwnersNotMembers)
{
    WorkspaceCaptureQuery query{1, 11, 13};
    for (uint32_t i = 0; i < 128; ++i) {
        query.placements.push_back({target(1 + i / 8), target(100 + i)});
    }
    std::string bytes, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    const std::string_view view = bytes;
    WorkspaceCaptureQuery decoded;
    ASSERT_TRUE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
    query.placements.back().owner = target(17);
    bytes = "retained";
    EXPECT_FALSE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "retained");
}

TEST(WorkspaceIntents, CoupledCaptureRoundTripsAndRejectsPartialOrMixedBatches)
{
    auto area = target(1);
    area.type = ObjectType::area;
    WorkspaceCaptureQuery query{1, 11, 13};
    query.removals = {{area, target(10)}};
    query.tile_grids = {{area, 1, 1, Resref{"terrain"}}};
    query.tiles = {{area, 0, 1}};
    WorkspaceCaptureReply reply{1, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets = {11, 13};
    reply.assignments.tiles = {11, 13, query.tile_grids, {{{area, 0, 1}, 2, 0, 0}}};
    reply.removals = {{area, target(10), 1, 0, std::string(64, 'a')}};
    std::string q, r, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&q, 1}, error)) << error;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&r, 1}, error)) << error;
    EXPECT_EQ(q[4], 1);
    EXPECT_EQ(r[4], 1);
    const std::string_view qw = q, rw = r;
    WorkspaceCaptureQuery decoded_query;
    WorkspaceCaptureReply decoded_reply;
    ASSERT_TRUE(decode_workspace_capture_queries({&qw, 1}, {&decoded_query, 1}, error)) << error;
    ASSERT_TRUE(decode_workspace_capture_replies({&rw, 1}, {&decoded_reply, 1}, error)) << error;
    EXPECT_EQ(decoded_query, query);
    EXPECT_EQ(decoded_reply, reply);
    for (size_t n = 0; n < q.size(); ++n) {
        const std::string_view truncated{q.data(), n};
        EXPECT_FALSE(decode_workspace_capture_queries({&truncated, 1}, {&decoded_query, 1}, error));
        EXPECT_EQ(decoded_query, query);
    }
    for (size_t n = 0; n < r.size(); ++n) {
        const std::string_view truncated{r.data(), n};
        EXPECT_FALSE(decode_workspace_capture_replies({&truncated, 1}, {&decoded_reply, 1}, error));
        EXPECT_EQ(decoded_reply, reply);
    }
    for (int mode = 0; mode < 4; ++mode) {
        auto invalid = query;
        if (mode == 0) { invalid.spawns = {target(11)}; }
        if (mode == 1) { invalid.tiles.clear(); }
        if (mode == 2) {
            invalid.tile_grids[0].owner.id = ObjectID{2};
            invalid.tiles[0].owner = invalid.tile_grids[0].owner;
        }
        if (mode == 3) { invalid.removals.push_back(invalid.removals[0]); }
        std::string retained = "unchanged";
        EXPECT_FALSE(encode_workspace_capture_queries({&invalid, 1}, {&retained, 1}, error));
        EXPECT_EQ(retained, "unchanged");
    }
    reply.assignments.tiles.fields[0].desired = 1;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&r, 1}, error));
    reply.assignments.tiles.fields[0].desired = 0;
    reply.status = WorkspaceCaptureStatus::denied;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&r, 1}, error));
}

TEST(WorkspaceIntents, DuplicatePreservesSelectionOrderAndVersionTenIdentity)
{
    auto input = empty_intent();
    input.kind = WorkspaceIntentKind::duplicate_members;
    auto area = target(1);
    area.type = ObjectType::area;
    for (uint32_t i = 0; i < 128; ++i) {
        input.members.push_back({area, target(200 - i), 1, i, std::string(64, 'a')});
    }
    input.discards = {{7, 1}};
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1);
    EXPECT_EQ(static_cast<uint8_t>(wire[8]), 3);
    EXPECT_LT(wire.size(), 16u * 1024);
    const std::string_view bytes = wire;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.kind, input.kind);
    EXPECT_EQ(decoded.members, input.members);
    EXPECT_EQ(decoded.discards, input.discards);
    EXPECT_EQ(identify(decoded), identify(input));
    auto reordered = input;
    std::ranges::reverse(reordered.members);
    EXPECT_NE(identify(reordered), identify(input));
    for (const auto version : {0, 2, 9, 11}) {
        auto wrong = wire;
        wrong[4] = static_cast<char>(version);
        const std::string_view bad = wrong;
        EXPECT_FALSE(decode_workspace_intents({&bad, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.members, input.members);
    }
    for (const auto kind : {0, 1, 2, 4}) {
        auto wrong = wire;
        wrong[8] = static_cast<char>(kind);
        const std::string_view bad = wrong;
        EXPECT_FALSE(decode_workspace_intents({&bad, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.members, input.members);
    }
}

TEST(WorkspaceIntents, DuplicateRejectsMixedPayloadsAndMalformedSources)
{
    auto input = empty_intent();
    input.kind = WorkspaceIntentKind::duplicate_members;
    auto area = target(1);
    area.type = ObjectType::area;
    input.members = {{area, target(10), 1, 0, std::string(64, 'a')}};
    std::array<WorkspaceIntent, 10> invalid;
    invalid.fill(input);
    invalid[0].members.clear();
    invalid[1].members.resize(129, input.members[0]);
    invalid[2].members.push_back(input.members[0]);
    invalid[3].members.push_back({area, target(11), 1, 1, std::string(64, 'b')});
    invalid[3].members[1].area.id = ObjectID{2};
    invalid[4].members[0].version = 0;
    invalid[5].members[0].digest[0] = 'A';
    invalid[6].assignments = mixed_intent().assignments;
    invalid[7].compensation.reference = {7, 1};
    invalid[8].members[0].object.type = ObjectType::area;
    invalid[9].assignments.tiles.grids.push_back({area, 1, 1, Resref{"tiles"}});
    for (const auto& value : invalid) {
        reject(value);
    }
}

TEST(WorkspaceIntents, PreviewCapturesRoundTripAndRejectMalformedOrMixedBatches)
{
    WorkspaceCaptureQuery query{7, 11, 13};
    query.preview_area = target();
    query.preview_area.type = ObjectType::area;
    query.preview_sources = {{"blueprint_a", 2027}, {"blueprint_b", 2025}};
    WorkspaceCaptureReply reply{7, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.preview_area = query.preview_area;
    reply.preview_sequence = 17;
    std::string q, r, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&q, 1}, error)) << error;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&r, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(q[4]), 1);
    EXPECT_EQ(static_cast<uint8_t>(r[4]), 1);
    WorkspaceCaptureQuery decoded_query;
    WorkspaceCaptureReply decoded_reply;
    std::string_view qw = q, rw = r;
    ASSERT_TRUE(decode_workspace_capture_queries({&qw, 1}, {&decoded_query, 1}, error)) << error;
    ASSERT_TRUE(decode_workspace_capture_replies({&rw, 1}, {&decoded_reply, 1}, error)) << error;
    EXPECT_EQ(decoded_query, query);
    EXPECT_EQ(decoded_reply, reply);
    for (size_t i = 0; i < q.size(); ++i) {
        const std::string_view truncated{q.data(), i};
        EXPECT_FALSE(decode_workspace_capture_queries({&truncated, 1}, {&decoded_query, 1}, error));
        EXPECT_EQ(decoded_query, query);
    }
    for (size_t i = 0; i < r.size(); ++i) {
        const std::string_view truncated{r.data(), i};
        EXPECT_FALSE(decode_workspace_capture_replies({&truncated, 1}, {&decoded_reply, 1}, error));
        EXPECT_EQ(decoded_reply, reply);
    }
    for (int failure = 0; failure < 10; ++failure) {
        auto invalid = query;
        switch (failure) {
        case 0:
            invalid.preview_sources.clear();
            break;
        case 1:
            invalid.preview_sources.resize(5, invalid.preview_sources[0]);
            break;
        case 2:
            invalid.preview_area.type = ObjectType::creature;
            break;
        case 3:
            invalid.preview_sources[0].name = "../source";
            break;
        case 4:
            invalid.preview_sources[0].name = "dir\\source";
            break;
        case 5:
            invalid.preview_sources[0].name = std::string("a\0b", 3);
            break;
        case 6:
            invalid.preview_sources[0].name = std::string(Resref::maximum_size + 1, 'a');
            break;
        case 7:
            invalid.preview_sources[0].name = "\xff";
            break;
        case 8:
            invalid.spawns.push_back(target());
            break;
        case 9:
            invalid.request = UINT64_MAX;
            break;
        }
        const std::array inputs{query, invalid};
        std::array<std::string, 2> output{"retained-a", "retained-b"};
        EXPECT_FALSE(encode_workspace_capture_queries(inputs, output, error));
        EXPECT_EQ(output[0], "retained-a");
        EXPECT_EQ(output[1], "retained-b");
    }
    for (int failure = 0; failure < 5; ++failure) {
        auto invalid = reply;
        switch (failure) {
        case 0:
            invalid.preview_area = ObjectHandle{};
            invalid.preview_sequence = 0;
            break;
        case 1:
            invalid.preview_sequence = UINT64_MAX;
            break;
        case 2:
            invalid.status = WorkspaceCaptureStatus::denied;
            break;
        case 3:
            invalid.preview_area.type = ObjectType::item;
            break;
        case 4:
            invalid.assignments = mixed_intent().assignments;
            break;
        }
        const std::array inputs{reply, invalid};
        std::array<std::string, 2> output{"retained-a", "retained-b"};
        EXPECT_FALSE(encode_workspace_capture_replies(inputs, output, error));
        EXPECT_EQ(output[0], "retained-a");
        EXPECT_EQ(output[1], "retained-b");
    }
    q += 'x';
    r += 'x';
    qw = q;
    rw = r;
    EXPECT_FALSE(decode_workspace_capture_queries({&qw, 1}, {&decoded_query, 1}, error));
    EXPECT_FALSE(decode_workspace_capture_replies({&rw, 1}, {&decoded_reply, 1}, error));
    EXPECT_EQ(decoded_query, query);
    EXPECT_EQ(decoded_reply, reply);
    reply.preview_sequence = 0;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&r, 1}, error)) << error;
    rw = r;
    ASSERT_TRUE(decode_workspace_capture_replies({&rw, 1}, {&decoded_reply, 1}, error)) << error;
    EXPECT_EQ(decoded_reply, reply);
    query.preview_sources = {{std::string(Resref::maximum_size, 'a'), UINT32_MAX}};
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&q, 1}, error)) << error;
    qw = q;
    ASSERT_TRUE(decode_workspace_capture_queries({&qw, 1}, {&decoded_query, 1}, error)) << error;
    EXPECT_EQ(decoded_query, query); // Resource type support is decided by the host.
}

TEST(WorkspaceIntents, PlacementDropsPreservePoseBitsOrderAndVersionElevenIdentity)
{
    auto input = empty_intent();
    input.kind = WorkspaceIntentKind::place_members;
    input.drop.preview = 29;
    input.drop.area = target(1);
    input.drop.area.type = ObjectType::area;
    for (int i = 0; i < 4; ++i) {
        input.drop.poses.push_back({{float(i), -0.0f, 1.5f}, {0, 1, 0}, {1, 2, 3}});
    }
    input.discards = {{7, 1}};
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1);
    EXPECT_EQ(static_cast<uint8_t>(wire[8]), 4);
    EXPECT_LT(wire.size(), 512u);
    const std::string_view bytes = wire;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.drop, input.drop);
    EXPECT_EQ(decoded.discards, input.discards);
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.drop.poses[0].position.y), 0x80000000u);
    EXPECT_EQ(identify(decoded), identify(input));
    auto changed = input;
    ++changed.drop.preview;
    EXPECT_NE(identify(changed), identify(input));
    changed = input;
    std::ranges::reverse(changed.drop.poses);
    EXPECT_NE(identify(changed), identify(input));
    for (size_t size = 0; size < wire.size(); ++size) {
        const auto truncated = bytes.substr(0, size);
        EXPECT_FALSE(decode_workspace_intents({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.drop, input.drop);
    }
    for (const auto [offset, value] : {std::pair{4u, 2}, std::pair{8u, 1}}) {
        auto wrong = wire;
        wrong[offset] = static_cast<char>(value);
        const std::string_view invalid = wrong;
        EXPECT_FALSE(decode_workspace_intents({&invalid, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.drop, input.drop);
    }
    const auto trailing = wire + 'x';
    const std::array<std::string_view, 2> batch{wire, trailing};
    std::array<WorkspaceIntent, 2> outputs{input, input};
    EXPECT_FALSE(decode_workspace_intents(batch, outputs, error));
    EXPECT_EQ(outputs[0].drop, input.drop);
    EXPECT_EQ(outputs[1].drop, input.drop);
}

TEST(WorkspaceIntents, PlacementPolygonsUseVersionTwelveAndRejectMalformedBatches)
{
    auto input = empty_intent();
    input.kind = WorkspaceIntentKind::place_members;
    input.drop = {1, target(1), {WorkspacePlacementPose{}, WorkspacePlacementPose{}}};
    input.drop.area.type = ObjectType::area;
    input.drop.poses[1].points = {{-0.0f, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1);
    const std::string_view bytes = wire;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.drop, input.drop);
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.drop.poses[1].points[0].x), 0x80000000u);
    EXPECT_EQ(identify(decoded), identify(input));
    auto changed = input;
    changed.drop.poses[1].points[1].x = 2;
    EXPECT_NE(identify(changed), identify(input));
    for (size_t size = 0; size < bytes.size(); ++size) {
        const auto truncated = bytes.substr(0, size);
        EXPECT_FALSE(decode_workspace_intents({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.drop, input.drop);
    }
    for (const size_t count : {1u, 2u, 1025u}) {
        auto invalid = input;
        invalid.drop.poses[1].points.resize(count);
        reject(invalid);
        const std::array batch{input, invalid};
        std::array<std::string, 2> output{"first", "second"};
        EXPECT_FALSE(encode_workspace_intents(batch, output, error));
        EXPECT_EQ(output[0], "first");
        EXPECT_EQ(output[1], "second");
    }
    changed = input;
    changed.drop.poses[1].points[0].z = std::numeric_limits<float>::infinity();
    reject(changed);
    changed = input;
    changed.drop.poses.resize(4);
    for (auto& pose : changed.drop.poses) {
        pose.points.resize(1024, {0, 0, 0});
    }
    ASSERT_TRUE(encode_workspace_intents({&changed, 1}, {&wire, 1}, error)) << error;
    EXPECT_LT(wire.size(), 64u * 1024);
    const std::string_view maximum = wire;
    ASSERT_TRUE(decode_workspace_intents({&maximum, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.drop, changed.drop);
}

TEST(WorkspaceIntents, PlacementDropsRejectInvalidPosesAndMixedFamilies)
{
    auto input = empty_intent();
    input.kind = WorkspaceIntentKind::place_members;
    input.drop = {1, target(1), {{{1, 2, 3}, {1, 0, 0}, {1, 1, 1}}}};
    input.drop.area.type = ObjectType::area;
    std::array<WorkspaceIntent, 10> invalid;
    invalid.fill(input);
    invalid[0].drop.preview = 0;
    invalid[1].drop.preview = UINT64_MAX;
    invalid[2].drop.area = target();
    invalid[3].drop.poses.clear();
    invalid[4].drop.poses.resize(5);
    invalid[5].drop.poses[0].position.x = std::numeric_limits<float>::quiet_NaN();
    invalid[6].drop.poses[0].orientation.z = std::numeric_limits<float>::infinity();
    invalid[7].drop.poses[0].scale.y = 0;
    invalid[8].assignments = mixed_intent().assignments;
    invalid[9].kind = WorkspaceIntentKind::assign;
    for (const auto& value : invalid) {
        reject(value);
        const std::array batch{input, value};
        std::array<std::string, 2> wire{"first", "second"};
        std::string error;
        EXPECT_FALSE(encode_workspace_intents(batch, wire, error));
        EXPECT_EQ(wire[0], "first");
        EXPECT_EQ(wire[1], "second");
    }
}

TEST(WorkspaceIntents, UnusedArrayEpochAndUnsupportedCaptureCannotBeSilentlyOmitted)
{
    auto input = empty_intent();
    input.assignments.arrays.world = 11;
    reject(input);
    std::string bytes = "untouched", error;
    EXPECT_FALSE(encode_workspace_intents({&input, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "untouched");
    WorkspaceCaptureReply reply;
    reply.request = 1;
    reply.status = WorkspaceCaptureStatus::ready;
    reply.assignments = input.assignments;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "untouched");
}

namespace {
WorkspaceIntent array_intent()
{
    auto input = mixed_intent();
    auto& arrays = input.assignments.arrays;
    arrays.world = input.assignments.propsets.world;
    arrays.generation = input.assignments.propsets.generation;
    arrays.fields = {{{target(), 101, 11}, smalls::PropsetPrimitive::integer, 0, 0, 0, 3, 1},
        {{target(), 101, 12}, smalls::PropsetPrimitive::real, 0, 1, 0, 1, 2},
        {{target(), 101, 13}, smalls::PropsetPrimitive::boolean, 0, 2, 0, 0, 3}};
    arrays.expected = {{}, {-0.0f}, {0, 1}};
    arrays.desired = {{7, 2, 7}, {0.0f}, {}};
    return input;
}
}

TEST(WorkspaceIntents, WholeArraysRoundTripMixedValuesAndPreserveIdentity)
{
    const auto input = array_intent();
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    ASSERT_GT(wire.size(), 8u);
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1);
    const std::string_view bytes{wire};
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.assignments.arrays.expected.reals[0]), 0x80000000u);
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.assignments.arrays.desired.reals[0]), 0u);
    EXPECT_EQ(identify(decoded), identify(input));
    std::string encoded;
    ASSERT_TRUE(encode_workspace_intents({&decoded, 1}, {&encoded, 1}, error)) << error;
    EXPECT_EQ(encoded, wire);
    auto changed = input;
    changed.assignments.arrays.desired.integers[1] = 9;
    EXPECT_NE(identify(changed), identify(input));
    changed = input;
    changed.assignments.arrays.expected.reals[0] = 0.0f;
    EXPECT_NE(identify(changed), identify(input));
    changed = input;
    ++changed.assignments.arrays.fields[0].version;
    EXPECT_NE(identify(changed), identify(input));
    for (size_t size = 0; size < wire.size(); ++size) {
        const auto truncated = bytes.substr(0, size);
        auto preserved = input;
        EXPECT_FALSE(decode_workspace_intents({&truncated, 1}, {&preserved, 1}, error));
        EXPECT_EQ(preserved.assignments, input.assignments);
        EXPECT_EQ(preserved.store_token, input.store_token);
        EXPECT_EQ(preserved.sequence, input.sequence);
    }
    wire.push_back('\0');
    const std::string_view trailing{wire};
    EXPECT_FALSE(decode_workspace_intents({&trailing, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded.assignments, input.assignments);
}

TEST(WorkspaceIntents, ResourceArraysUseVersionSeventeenAndOwnOrderedValues)
{
    auto input = array_intent();
    auto& arrays = input.assignments.arrays;
    arrays.fields.push_back({{target(), 101, 14}, smalls::PropsetPrimitive::resref, 0, 2, 0, 3, 4});
    arrays.expected.resources = {"wind", "bell"};
    arrays.desired.resources = {"bell", "", "bell"};
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(uint8_t(wire[4]), 1);
    const std::string_view bytes{wire};
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
    EXPECT_EQ(identify(decoded), identify(input));
    auto changed = input;
    changed.assignments.arrays.desired.resources[1] = "bell";
    EXPECT_NE(identify(changed), identify(input));
    changed = input;
    std::swap(changed.assignments.arrays.expected.resources[0], changed.assignments.arrays.expected.resources[1]);
    EXPECT_NE(identify(changed), identify(input));
    for (size_t size = 0; size < wire.size(); ++size) {
        const auto truncated = bytes.substr(0, size);
        EXPECT_FALSE(decode_workspace_intents({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.assignments, input.assignments);
    }
    for (const auto version : {13, 15, 16}) {
        auto old = wire;
        old[4] = static_cast<char>(version);
        const std::string_view downgraded{old};
        EXPECT_FALSE(decode_workspace_intents({&downgraded, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.assignments, input.assignments);
    }
    auto malformed = wire;
    malformed[malformed.rfind("bell")] = '\0';
    const std::string_view malformed_bytes{malformed};
    EXPECT_FALSE(decode_workspace_intents({&malformed_bytes, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded.assignments, input.assignments);
    for (const auto& value : {std::string(Resref::maximum_size + 1, 'x'), std::string("a\0b", 3), std::string(1, char(0xff))}) {
        changed = input;
        changed.assignments.arrays.desired.resources[0] = value;
        reject(changed);
        const std::array batch{input, changed};
        std::array<std::string, 2> output{"first", "second"};
        EXPECT_FALSE(encode_workspace_intents(batch, output, error));
        EXPECT_EQ(output, (std::array<std::string, 2>{"first", "second"}));
    }
    changed = input;
    changed.assignments.arrays.desired.resources.assign(256, std::string(Resref::maximum_size, 'x'));
    changed.assignments.arrays.fields.back().after_count = 256;
    reject(changed);
    changed = input;
    changed.assignments.arrays.desired.resources.assign(15, std::string(Resref::maximum_size, 'x'));
    changed.assignments.arrays.fields.back().after_count = 15;
    std::string bounded;
    ASSERT_TRUE(encode_workspace_intents({&changed, 1}, {&bounded, 1}, error)) << error;
    changed.assignments.arrays.desired.resources.push_back(std::string(Resref::maximum_size, 'x'));
    changed.assignments.arrays.fields.back().after_count = 16;
    EXPECT_EQ(identify(changed).size(), 64u); // Valid canonical data, too large for one peer frame.
    bounded = "untouched";
    EXPECT_FALSE(encode_workspace_intents({&changed, 1}, {&bounded, 1}, error));
    EXPECT_EQ(bounded, "untouched");
    arrays.expected.resources.clear();
    arrays.desired.resources.clear();
    arrays.fields.back().before_count = arrays.fields.back().after_count = 0;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(uint8_t(wire[4]), 1);
    const std::string_view empty{wire};
    ASSERT_TRUE(decode_workspace_intents({&empty, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
}

TEST(WorkspaceIntents, ResourceArrayCaptureRequiresVersionFourteenAndEqualValues)
{
    WorkspaceCaptureReply input;
    input.request = 7;
    input.status = WorkspaceCaptureStatus::ready;
    input.assignments.propsets.world = input.assignments.arrays.world = 11;
    input.assignments.propsets.generation = input.assignments.arrays.generation = 13;
    input.assignments.arrays.fields = {{{target(), 101, 11}, smalls::PropsetPrimitive::resref, 0, 3, 0, 3, 4}};
    input.assignments.arrays.expected.resources = {"wind", "bell", "wind"};
    input.assignments.arrays.desired = input.assignments.arrays.expected;
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_capture_replies({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(uint8_t(wire[4]), 1);
    const std::string_view bytes{wire};
    WorkspaceCaptureReply output;
    ASSERT_TRUE(decode_workspace_capture_replies({&bytes, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    for (size_t size = 0; size < wire.size(); ++size) {
        const auto truncated = bytes.substr(0, size);
        EXPECT_FALSE(decode_workspace_capture_replies({&truncated, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    wire[4] = 13;
    const std::string_view old{wire};
    EXPECT_FALSE(decode_workspace_capture_replies({&old, 1}, {&output, 1}, error));
    EXPECT_EQ(output, input);
    input.assignments.arrays.desired.resources[0] = "other";
    wire = "untouched";
    EXPECT_FALSE(encode_workspace_capture_replies({&input, 1}, {&wire, 1}, error));
    EXPECT_EQ(wire, "untouched");
}

TEST(WorkspaceIntents, WholeArraysRejectMalformedAndOverlappingBatchesAtomically)
{
    const auto input = array_intent();
    std::array<WorkspaceIntent, 12> invalid;
    invalid.fill(input);
    ++invalid[0].assignments.arrays.world;
    invalid[1].assignments.arrays.fields[0].before_count = 1;
    invalid[2].assignments.arrays.fields[1].after_offset = 1;
    invalid[3].assignments.arrays.fields[0].version = 0;
    invalid[4].assignments.arrays.fields[0].target = input.assignments.propsets.fields[0].target;
    invalid[5].assignments.arrays.fields[1].target = input.assignments.arrays.fields[0].target;
    invalid[6].assignments.arrays.desired.integers.push_back(99);
    invalid[7].assignments.arrays.desired.reals[0] = std::numeric_limits<float>::infinity();
    invalid[8].assignments.arrays.expected.booleans[0] = 2;
    invalid[9].assignments.arrays.fields[0].primitive = static_cast<smalls::PropsetPrimitive>(255);
    invalid[10].assignments.arrays.desired.resources = {"wind"};
    invalid[11].assignments.propsets.expected.resources = {"unused"};
    for (const auto& value : invalid) {
        reject(value);
        const std::array batch{input, value};
        std::array<std::string, 2> wire{"first", "second"};
        std::string error;
        EXPECT_FALSE(encode_workspace_intents(batch, wire, error));
        EXPECT_EQ(wire[0], "first");
        EXPECT_EQ(wire[1], "second");
    }
}

TEST(WorkspaceIntents, WholeArraysRespectCombinedValuesAndFrameBudgets)
{
    auto input = empty_intent();
    auto& arrays = input.assignments.arrays;
    arrays.world = input.assignments.propsets.world;
    arrays.generation = input.assignments.propsets.generation;
    arrays.fields = {{{target(), 101, 1}, smalls::PropsetPrimitive::boolean, 0, 8192, 0, 8192, 1}};
    arrays.expected.booleans.resize(8192, 0);
    arrays.desired.booleans.resize(8192, 1);
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    const std::string_view bytes{wire};
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
    ++arrays.fields[0].after_count;
    arrays.desired.booleans.push_back(1);
    reject(input);
    arrays.fields[0].after_count = 8192;
    arrays.desired.booleans.pop_back();
    arrays.fields[0].primitive = smalls::PropsetPrimitive::integer;
    arrays.expected = {};
    arrays.desired = {};
    arrays.expected.integers.resize(8192);
    arrays.desired.integers.resize(8192, 1);
    EXPECT_EQ(identify(input).size(), 64u); // Durable identity allows a larger encoding.
    wire = "preserved";
    EXPECT_FALSE(encode_workspace_intents({&input, 1}, {&wire, 1}, error));
    EXPECT_EQ(wire, "preserved");
}

TEST(WorkspaceIntents, WholeArrayCaptureQueriesAndBaselinesRoundTrip)
{
    WorkspaceCaptureQuery query;
    query.request = 7;
    query.world = 11;
    query.generation = 13;
    query.arrays = {{target(), 101, 11}, {target(), 101, 12}};
    query.primitives = {{{target(), 101, 1}, 0, 1}};
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1);
    const std::string_view bytes{wire};
    WorkspaceCaptureQuery decoded;
    ASSERT_TRUE(decode_workspace_capture_queries({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
    for (size_t size = 0; size < wire.size(); ++size) {
        const auto truncated = bytes.substr(0, size);
        EXPECT_FALSE(decode_workspace_capture_queries({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, query);
    }
    WorkspaceCaptureReply reply;
    reply.request = query.request;
    reply.status = WorkspaceCaptureStatus::ready;
    reply.assignments.propsets.world = query.world;
    reply.assignments.propsets.generation = query.generation;
    auto& arrays = reply.assignments.arrays;
    arrays.world = query.world;
    arrays.generation = query.generation;
    arrays.fields = {{query.arrays[0], smalls::PropsetPrimitive::integer, 0, 0, 0, 0, 3},
        {query.arrays[1], smalls::PropsetPrimitive::real, 0, 1, 0, 1, 4}};
    arrays.expected.reals = {-0.0f};
    arrays.desired = arrays.expected;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1);
    const std::string_view baseline{wire};
    WorkspaceCaptureReply captured;
    ASSERT_TRUE(decode_workspace_capture_replies({&baseline, 1}, {&captured, 1}, error)) << error;
    EXPECT_EQ(captured, reply);
    EXPECT_EQ(std::bit_cast<uint32_t>(captured.assignments.arrays.expected.reals[0]), 0x80000000u);
    for (size_t size = 0; size < wire.size(); ++size) {
        const auto truncated = baseline.substr(0, size);
        EXPECT_FALSE(decode_workspace_capture_replies({&truncated, 1}, {&captured, 1}, error));
        EXPECT_EQ(captured, reply);
    }
    arrays.desired.reals[0] = 0.0f;
    std::string preserved = "unchanged";
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&preserved, 1}, error));
    EXPECT_EQ(preserved, "unchanged");
    arrays.desired = arrays.expected;
    reply.status = WorkspaceCaptureStatus::unavailable;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&preserved, 1}, error));
    EXPECT_EQ(preserved, "unchanged");
}

TEST(WorkspaceIntents, WholeArrayCaptureRejectsOverlapsDuplicatesAndExclusiveMixtures)
{
    WorkspaceCaptureQuery query;
    query.request = 1;
    query.world = 11;
    query.generation = 13;
    query.arrays = {{target(), 101, 11}};
    std::array<WorkspaceCaptureQuery, 5> invalid;
    invalid.fill(query);
    invalid[0].arrays.push_back(query.arrays[0]);
    invalid[1].primitives = {{query.arrays[0], 0, 1}};
    invalid[2].arrays[0].schema = 0;
    invalid[3].placements = {{target(), target(9)}};
    invalid[4].preview_area = target(1);
    invalid[4].preview_area.type = ObjectType::area;
    for (const auto& value : invalid) {
        const std::array batch{query, value};
        std::array<std::string, 2> output{"first", "second"};
        std::string error;
        EXPECT_FALSE(encode_workspace_capture_queries(batch, output, error));
        EXPECT_EQ(output[0], "first");
        EXPECT_EQ(output[1], "second");
    }
}

TEST(WorkspaceIntents, ReadDependenciesRoundTripAndRejectInvalidPartitions)
{
    auto input = mixed_intent();
    auto& reads = input.assignments.dependencies;
    const auto& writes = input.assignments.propsets;
    reads.world = writes.world;
    reads.generation = writes.generation;
    reads.fields = writes.fields;
    for (auto& row : reads.fields) {
        row.target.field += 10;
    }
    reads.expected = writes.expected;
    reads.versions = writes.versions;
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire[4], 1);
    WorkspaceIntent decoded;
    std::string_view view{wire};
    ASSERT_TRUE(decode_workspace_intents({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
    EXPECT_EQ(identify(decoded), identify(input));
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.assignments.dependencies.expected.reals[0]), 0x80000000u);
    const auto digest = identify(input);
    auto bad = input;
    ++bad.assignments.dependencies.versions[0];
    EXPECT_NE(identify(bad), digest);
    bad = input;
    ++bad.assignments.dependencies.expected.integers[0];
    EXPECT_NE(identify(bad), digest);
    for (size_t count = 0; count < wire.size(); ++count) {
        const std::string_view truncated{wire.data(), count};
        decoded = input;
        EXPECT_FALSE(decode_workspace_intents({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.assignments, input.assignments);
        EXPECT_EQ(identify(decoded), identify(input));
    }
    bad = input;
    bad.assignments.dependencies.fields[0].target = writes.fields[0].target;
    reject(bad);
    bad = input;
    bad.assignments.dependencies.versions[0] = 0;
    reject(bad);
    bad = input;
    bad.assignments.dependencies.expected.booleans[0] = 2;
    reject(bad);
    bad = input;
    bad.assignments.dependencies.fields[0].offset = 1;
    reject(bad);
    bad = input;
    bad.assignments.dependencies.generation++;
    reject(bad);
    bad = input;
    bad.assignments.dependencies.versions.resize(propset_assignment_elements_limit + 1);
    reject(bad);
    auto baseline = capture_reply();
    baseline.assignments.dependencies = reads;
    ASSERT_TRUE(encode_workspace_capture_replies({&baseline, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire[4], 1);
    view = wire;
    WorkspaceCaptureReply received;
    ASSERT_TRUE(decode_workspace_capture_replies({&view, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, baseline);
    for (size_t count = 0; count < wire.size(); ++count) {
        const std::string_view truncated{wire.data(), count};
        received = baseline;
        EXPECT_FALSE(decode_workspace_capture_replies({&truncated, 1}, {&received, 1}, error));
        EXPECT_EQ(received, baseline);
    }
    baseline.status = WorkspaceCaptureStatus::denied;
    EXPECT_FALSE(encode_workspace_capture_replies({&baseline, 1}, {&wire, 1}, error));
}

TEST(WorkspaceIntents, DependencyCaptureQueriesPreserveSelectorsAndRejectInvalidBatches)
{
    WorkspaceCaptureQuery query;
    query.request = 1;
    query.world = 2;
    query.generation = 3;
    query.primitives = {{{target(), 1, 1}, 0, 1}};
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&wire, 1}, error)) << error;
    const auto legacy = wire;
    query.dependencies = {{{target(), 1, 2}, 3, 2}};
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire[4], 1);
    std::string_view view{wire};
    WorkspaceCaptureQuery decoded;
    ASSERT_TRUE(decode_workspace_capture_queries({&view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
    for (size_t count = 0; count < wire.size(); ++count) {
        const std::string_view truncated{wire.data(), count};
        decoded = query;
        EXPECT_FALSE(decode_workspace_capture_queries({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, query);
    }
    const auto rejects = [&](const WorkspaceCaptureQuery& bad) {
        std::string retained = "unchanged";
        EXPECT_FALSE(encode_workspace_capture_queries({&bad, 1}, {&retained, 1}, error));
        EXPECT_EQ(retained, "unchanged");
    };
    auto bad = query;
    bad.dependencies[0].target = query.primitives[0].target;
    rejects(bad);
    bad = query;
    bad.dependencies.push_back(bad.dependencies[0]);
    rejects(bad);
    bad = query;
    bad.dependencies[0].count = 129;
    rejects(bad);
    bad = query;
    bad.dependencies[0].first = UINT32_MAX;
    rejects(bad);
    bad = query;
    bad.dependencies.resize(smalls::propset_snapshot_fields_limit);
    rejects(bad);
    bad = query;
    bad.arrays.push_back({target(), 1, 3});
    rejects(bad);
    bad = query;
    bad.primitives.clear();
    rejects(bad); // Reads accompany an actual edit selection.
    query.dependencies.clear();
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire, legacy);
}

TEST(WorkspaceIntents, EmptyRecordMetadataCannotDisappearFromIdentityOrWire)
{
    std::string error;
    for (int mode = 0; mode < 2; ++mode) {
        std::array input{empty_intent(), empty_intent()};
        auto& records = input.back().assignments.records;
        if (mode == 0) { records.world = 11; }
        if (mode == 1) { records.generation = 13; }
        std::array<WorkspaceRequest, 2> identities;
        identities.fill({"old", 8, 9, "old digest"});
        EXPECT_FALSE(identify_workspace_intents(input, identities, error));
        EXPECT_NE(error.find("Empty record assignments"), std::string::npos);
        for (const auto& row : identities) {
            EXPECT_EQ(row.digest, "old digest");
        }
        std::array<std::string, 2> wire{"first", "second"};
        EXPECT_FALSE(encode_workspace_intents(input, wire, error));
        EXPECT_EQ(wire[0], "first");
        EXPECT_EQ(wire[1], "second");
        std::array<WorkspaceCaptureReply, 2> replies;
        for (size_t i = 0; i < replies.size(); ++i) {
            replies[i] = capture_reply();
            replies[i].request = i + 1;
            replies[i].assignments.records = input[i].assignments.records;
        }
        EXPECT_FALSE(encode_workspace_capture_replies(replies, wire, error));
        EXPECT_NE(error.find("Empty record assignments"), std::string::npos);
        EXPECT_EQ(wire[0], "first");
        EXPECT_EQ(wire[1], "second");
    }
}

TEST(WorkspaceIntents, RecordCaptureQueriesRoundTripAndRejectPartialOrOverlappingSelectors)
{
    auto query = capture_query();
    std::string legacy, wire, error;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&legacy, 1}, error)) << error;
    query.records = {{target(), 101, 90}, {target(8), 102, 4}};
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire[4], 1);
    WorkspaceCaptureQuery decoded;
    std::string_view input = wire;
    ASSERT_TRUE(decode_workspace_capture_queries({&input, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
    for (size_t size = 0; size < wire.size(); ++size) {
        input = std::string_view{wire}.substr(0, size);
        EXPECT_FALSE(decode_workspace_capture_queries({&input, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, query);
    }
    for (int mode = 0; mode < 6; ++mode) {
        auto invalid = query;
        if (mode == 0) { invalid.records.push_back(invalid.records[0]); }
        if (mode == 1) { invalid.records[0].field = 0; }
        if (mode == 2) { invalid.records[0] = invalid.primitives[0].target; }
        if (mode == 3) { invalid.arrays = {invalid.records[0]}; }
        if (mode == 4) { invalid.placements = {{target(), target(9)}}; }
        if (mode == 5) { invalid.records.resize(17, invalid.records[0]); }
        std::array batch{query, invalid};
        std::array<std::string, 2> unchanged{"first", "second"};
        EXPECT_FALSE(encode_workspace_capture_queries(batch, unchanged, error));
        EXPECT_EQ(unchanged[0], "first");
        EXPECT_EQ(unchanged[1], "second");
    }
    query.records.clear();
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire, legacy);
    query = {};
    query.request = 1;
    query.world = 11;
    query.generation = 13;
    query.records = {{target(), 1, 1}};
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&wire, 1}, error)) << error;
    input = wire;
    ASSERT_TRUE(decode_workspace_capture_queries({&input, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
}

TEST(WorkspaceIntents, RecordPayloadsRoundTripExactIdentityAndBaselineBits)
{
    auto input = mixed_intent();
    auto& records = input.assignments.records;
    records.world = input.assignments.propsets.world;
    records.generation = input.assignments.propsets.generation;
    PropsetRecordAssignmentField row;
    row.target = {target(), 101, 90};
    row.version = 8;
    row.expected.schema = row.desired.schema = "other.Entry";
    row.expected.columns = row.desired.columns = {
        {"key", "int", "int", smalls::DataValueType::integer},
        {"weight", "float", "float", smalls::DataValueType::floating},
        {"active", "bool", "bool", smalls::DataValueType::boolean},
        {"asset", "ResRef", "ResRef", smalls::DataValueType::resref}};
    row.desired.count = row.desired.total = 2;
    row.desired.integers = {9, 12};
    row.desired.reals = {-0.0f, 2.5f};
    row.desired.booleans = {0, 1};
    row.desired.strings = {"asset", ""};
    records.fields.push_back(row);
    const auto digest = identify(input);
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire[4], 1);
    WorkspaceIntent decoded;
    std::string_view bytes = wire;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments, input.assignments);
    EXPECT_EQ(identify(decoded), digest);
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.assignments.records.fields[0].desired.reals[0]), 0x80000000u);
    for (size_t size = 0; size < wire.size(); ++size) {
        bytes = std::string_view{wire}.substr(0, size);
        EXPECT_FALSE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.assignments, input.assignments);
    }
    auto changed = input;
    changed.assignments.records.fields[0].desired.reals[0] = 0.0f;
    EXPECT_NE(identify(changed), digest);
    changed = input;
    ++changed.assignments.records.fields[0].version;
    EXPECT_NE(identify(changed), digest);
    auto large = input;
    auto& page = large.assignments.records.fields[0].desired;
    page.count = page.total = 16;
    page.integers.resize(16);
    page.reals.resize(16);
    page.booleans.resize(16);
    page.strings.assign(16, std::string(Resref::maximum_size, 'a'));
    EXPECT_FALSE(encode_workspace_intents({&large, 1}, {&wire, 1}, error));
    EXPECT_EQ(identify(large).size(), 64u); // Host identity can cover a larger bounded batch.
    page.count = page.total = 4096;
    page.integers.resize(4096);
    page.reals.resize(4096);
    page.booleans.resize(4096);
    page.strings.assign(4096, "");
    reject(large); // 16384 record cells plus the mixed primitive cells exceeds the shared cap.
    for (int mode = 0; mode < 9; ++mode) {
        auto bad = input;
        auto& record = bad.assignments.records.fields[0];
        if (mode == 0) { record.desired.columns[0].offset = 1; }
        if (mode == 1) { record.desired.strings[0] = "UPPER"; }
        if (mode == 2) { record.desired.booleans[0] = 2; }
        if (mode == 3) { record.desired.integers.push_back(7); }
        if (mode == 4) { record.desired.first = 1; }
        if (mode == 5) { record.desired.reals[0] = std::numeric_limits<float>::infinity(); }
        if (mode == 6) { record.desired.columns[0].name = "wrong"; }
        if (mode == 7) { record.target = bad.assignments.propsets.fields[0].target; }
        if (mode == 8) { bad.assignments.records.fields.push_back(record); }
        reject(bad);
        std::array batch{input, bad};
        std::array<std::string, 2> output{"first", "second"};
        EXPECT_FALSE(encode_workspace_intents(batch, output, error));
        EXPECT_EQ(output[0], "first");
        EXPECT_EQ(output[1], "second");
    }
    auto reply = capture_reply();
    reply.assignments.records = records;
    reply.assignments.records.fields[0].expected = row.desired;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire[4], 1);
    bytes = wire;
    WorkspaceCaptureReply baseline;
    ASSERT_TRUE(decode_workspace_capture_replies({&bytes, 1}, {&baseline, 1}, error)) << error;
    EXPECT_EQ(baseline, reply);
    reply.assignments.records.fields[0].desired.reals[0] = 0.0f;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&wire, 1}, error));
}

TEST(WorkspaceIntents, ResourcePreparationsRoundTripAndRejectMalformedPartitions)
{
    WorkspaceIntent input;
    input.store_token = std::string(64, 'a');
    input.stream = 7;
    input.sequence = 3;
    input.kind = WorkspaceIntentKind::resource_records;
    input.assignments.propsets.world = 41;
    input.assignments.propsets.generation = 5;
    input.resource_records = {{{target(), 1, 2}, 9, "append_source", 0, 2}};
    input.resources = {{"blueprint", static_cast<uint32_t>(ResourceType::utc)}, {"blueprint", static_cast<uint32_t>(ResourceType::utc)}};
    const auto digest = identify(input);
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire[4], 1);
    std::string_view bytes = wire;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.resource_records, input.resource_records);
    EXPECT_EQ(decoded.resources, input.resources);
    EXPECT_EQ(identify(decoded), digest);
    for (size_t size = 0; size < wire.size(); ++size) {
        bytes = std::string_view{wire}.substr(0, size);
        EXPECT_FALSE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded.resource_records, input.resource_records);
    }
    wire[4] = 15;
    bytes = wire;
    EXPECT_FALSE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error));
    for (unsigned mutation = 0; mutation < 10; ++mutation) {
        auto bad = input;
        switch (mutation) {
        case 0:
            bad.resource_records[0].count = 1;
            break;
        case 1:
            bad.resource_records[0].first = 1;
            break;
        case 2:
            bad.resource_records[0].count = UINT32_MAX;
            break;
        case 3:
            bad.resource_records[0].version = 0;
            break;
        case 4:
            bad.resource_records[0].action.clear();
            break;
        case 5:
            bad.resources[0].name = "../blueprint";
            break;
        case 6:
            bad.resource_records.push_back(bad.resource_records[0]);
            break;
        case 7:
            bad.kind = WorkspaceIntentKind::assign;
            break;
        case 8:
            bad.assignments.records.world = 41;
            break;
        case 9:
            bad.resources.clear();
            break;
        }
        reject(bad);
    }
    auto changed = input;
    ++changed.resource_records[0].version;
    EXPECT_NE(identify(changed), digest);
    changed = input;
    changed.resources[1].name = "other";
    EXPECT_NE(identify(changed), digest);
}

TEST(WorkspaceIntents, ContainerRemovalAndPlacementRoundTripAndRejectMalformed)
{
    const ObjectHandle container{ObjectID{10}, ObjectType::creature, 1};
    const ObjectHandle item{ObjectID{11}, ObjectType::item, 1};
    const ObjectHandle store{ObjectID{12}, ObjectType::store, 1};
    const std::string tok(64, 'a');

    WorkspaceIntent remove_intent;
    remove_intent.store_token = tok;
    remove_intent.stream = 4;
    remove_intent.sequence = 7;
    remove_intent.kind = WorkspaceIntentKind::remove_container_items;
    remove_intent.assignments.propsets.world = 41;
    remove_intent.assignments.propsets.generation = 5;
    remove_intent.container_removals = {
        {container, item, WorkspaceCollection::inventory, 1, 2, inventory_slot_grid},
        {store, ObjectHandle{ObjectID{13}, ObjectType::item, 1}, WorkspaceCollection::root, 0, 0, inventory_slot_grid},
    };
    const auto remove_digest = identify(remove_intent);
    std::string wire, error;
    ASSERT_TRUE(encode_workspace_intents({&remove_intent, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire[4], 1);
    std::string_view bytes = wire;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.kind, WorkspaceIntentKind::remove_container_items);
    EXPECT_EQ(decoded.container_removals, remove_intent.container_removals);
    EXPECT_EQ(identify(decoded), remove_digest);
    for (size_t size = 0; size < wire.size(); ++size) {
        bytes = std::string_view{wire}.substr(0, size);
        EXPECT_FALSE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error));
    }
    auto bad_remove = remove_intent;
    bad_remove.container_removals.push_back(bad_remove.container_removals[0]);
    reject(bad_remove);
    bad_remove = remove_intent;
    bad_remove.container_removals[0].collection = WorkspaceCollection::store_weapons;
    reject(bad_remove);

    WorkspaceIntent place_intent;
    place_intent.store_token = tok;
    place_intent.stream = 4;
    place_intent.sequence = 8;
    place_intent.kind = WorkspaceIntentKind::place_container_items;
    place_intent.assignments.propsets.world = 41;
    place_intent.assignments.propsets.generation = 5;
    place_intent.container_placements = {
        {container, WorkspaceCollection::inventory, 2, 1, inventory_slot_grid, false, "placed_leaf"},
        {container, WorkspaceCollection::equipment, 0, 0, 4, false, "placed_leaf"},
        {store, WorkspaceCollection::store_weapons, UINT16_MAX, UINT16_MAX, inventory_slot_grid, true, "placed_leaf"},
    };
    const auto place_digest = identify(place_intent);
    ASSERT_TRUE(encode_workspace_intents({&place_intent, 1}, {&wire, 1}, error)) << error;
    bytes = wire;
    decoded = {};
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.kind, WorkspaceIntentKind::place_container_items);
    EXPECT_EQ(decoded.container_placements, place_intent.container_placements);
    EXPECT_EQ(identify(decoded), place_digest);
    for (size_t size = 0; size < wire.size(); ++size) {
        bytes = std::string_view{wire}.substr(0, size);
        EXPECT_FALSE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error));
    }
    auto bad_place = place_intent;
    bad_place.container_placements[0].resref = "INVALID_UPPER";
    reject(bad_place);
    bad_place = place_intent;
    bad_place.container_placements[1].equip_slot = 18;
    reject(bad_place);
    bad_place = place_intent;
    bad_place.container_placements[0].infinite = true;
    reject(bad_place);
}
