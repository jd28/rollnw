#include <nw/server/browser_protocol.hpp>
#include <nw/server/protocol.hpp>
#include <nw/server/workspace_protocol.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>

namespace {
using namespace nw;
using namespace nw::server;
using Json = nlohmann::json;
ObjectHandle creature(uint32_t id = 0)
{
    ObjectHandle result;
    result.id = static_cast<ObjectID>(id);
    result.type = ObjectType::creature;
    result.version = 2;
    return result;
}
WorkspaceContext context() { return {std::string(64, 'a'), UINT64_MAX, 7, std::string(64, 'b')}; }
WorkspaceEditRequest request()
{
    WorkspaceEditRequest out;
    out.context = context();
    out.stream = 17;
    out.sequence = 1;
    out.texts = {{creature(), WorkspaceTextField::creature_first_name, 3, 0, false, true, "José"},
        {creature(), WorkspaceTextField::creature_last_name, 8, 0, false, true, "Smith"}};
    return out;
}
std::string encoded(const WorkspaceEditRequest& value)
{
    std::string out;
    EXPECT_TRUE(encode_workspace_requests(std::span{&value, 1}, std::span{&out, 1}));
    return out;
}
bool decoded(std::string_view text, WorkspaceEditRequest& out)
{
    return decode_workspace_requests(std::span{&text, 1}, std::span{&out, 1});
}
WorkspaceRequest identity(const WorkspaceEditRequest& value)
{
    WorkspaceRequest out;
    EXPECT_TRUE(identify_workspace_requests(std::span{&value, 1}, std::span{&out, 1}));
    return out;
}
WorkspaceChanges changes(size_t count = 1, size_t text_bytes = 5)
{
    WorkspaceChanges out{UINT64_MAX, 27, 1, 12, {{10, 8, 9}}, {}, {}};
    for (size_t i = 0; i < count; ++i) {
        out.texts.push_back({creature(static_cast<uint32_t>(i)), WorkspaceTextField::creature_first_name, 2, 0, false, true, std::string(text_bytes, 'x')});
    }
    return out;
}
std::vector<WorkspaceChangePart> split(const WorkspaceChanges& value)
{
    std::vector<WorkspaceChangePart> out;
    EXPECT_TRUE(split_workspace_changes(std::span{&value, 1}, std::span{&out, 1}));
    return out;
}
WorkspacePartStatus accept(WorkspaceChangeBuffer& buffer, const WorkspaceChangePart& part, WorkspaceChanges& output)
{
    WorkspacePartStatus status;
    const bool result = assemble_workspace_changes(buffer, std::span{&part, 1}, std::span{&output, 1}, std::span{&status, 1});
    EXPECT_EQ(result, status != WorkspacePartStatus::invalid);
    return status;
}

TEST(WorkspaceProtocol, NamesUseCompleteHandlesAndIndependentFieldVersions)
{
    const auto input = request();
    const auto wire = encoded(input);
    const auto json = Json::parse(wire);
    EXPECT_EQ(json["context"]["world"].get<std::string>(), std::to_string(UINT64_MAX));
    EXPECT_EQ(json["rows"][0]["object"].get<std::string>(), std::to_string(creature().to_ull()));
    WorkspaceEditRequest output;
    ASSERT_TRUE(decoded(wire, output));
    EXPECT_EQ(output, input);
    EXPECT_EQ(static_cast<uint32_t>(output.texts[0].object.id), 0u); // Slot zero is legal.
}

TEST(WorkspaceProtocol, CanonicalIdentityIgnoresWireFormattingButPreservesIntentOrder)
{
    const auto input = request();
    const auto canonical = identity(input).digest;
    WorkspaceEditRequest output;
    ASSERT_TRUE(decoded(Json::parse(encoded(input)).dump(2, ' ', true), output));
    EXPECT_EQ(identity(output).digest, canonical);
    std::swap(output.texts[0], output.texts[1]);
    EXPECT_NE(identity(output).digest, canonical);
    output = input;
    ++output.context.grant_generation;
    EXPECT_NE(identity(output).digest, canonical);
    output = input;
    ++output.texts[0].version;
    EXPECT_NE(identity(output).digest, canonical);
    output = input;
    output.texts[0].text = "Jose";
    EXPECT_NE(identity(output).digest, canonical);
}

TEST(WorkspaceProtocol, EmptyValueRemovalStrrefsAndHistoryAreDistinctOperations)
{
    auto input = request();
    input.texts.resize(1);
    input.texts[0].text.clear();
    const auto empty = encoded(input);
    input.texts[0].present = false;
    const auto removed = encoded(input);
    EXPECT_NE(empty, removed);
    WorkspaceEditRequest output;
    ASSERT_TRUE(decoded(removed, output));
    EXPECT_FALSE(output.texts[0].present);
    input.texts.clear();
    input.operation = WorkspaceOperation::text_strrefs;
    input.strrefs = {{creature(), WorkspaceTextField::creature_first_name, 3, UINT32_MAX}};
    ASSERT_TRUE(decoded(encoded(input), output));
    EXPECT_EQ(output, input);
    input.strrefs.clear();
    input.operation = WorkspaceOperation::undo;
    input.history = 12;
    ASSERT_TRUE(decoded(encoded(input), output));
    EXPECT_EQ(output, input);
    input.operation = WorkspaceOperation::redo;
    EXPECT_NE(identity(input).digest, identity(output).digest);
}

TEST(WorkspaceProtocol, RejectsUnknownFieldsDuplicateKeysAndNoncanonicalCounters)
{
    const auto original = Json::parse(encoded(request()));
    WorkspaceEditRequest out = request();
    auto check = [&](Json j) { EXPECT_FALSE(decoded(j.dump(), out)); EXPECT_TRUE(out.texts.empty()); EXPECT_EQ(out.stream, 0); };
    auto j = original;
    j["role"] = "admin";
    check(j);
    j = original;
    j["context"]["permissions"] = "all";
    check(j);
    j = original;
    j["rows"][0]["offset"] = 42;
    check(j);
    j = original;
    j["operation"] = "blueprint.update_all_references";
    check(j);
    j = original;
    j["version"] = 2;
    check(j);
    j = original;
    j["version"] = 1.0;
    check(j);
    for (auto invalid : {"0", "01", "-1", "1.0", "18446744073709551616", "9223372036854775807"}) {
        j = original;
        j["request"]["sequence"] = invalid;
        check(j);
    }
    j = original;
    j["request"]["stream"] = 17u;
    check(j);
    j = original;
    j["context"]["world"] = "0";
    check(j);
    auto duplicate = encoded(request());
    duplicate.insert(1, "\"version\":1,");
    EXPECT_FALSE(decoded(duplicate, out));
    EXPECT_FALSE(decoded(std::string(max_message_bytes + 1, ' '), out));
    EXPECT_FALSE(decoded(std::string(20, '[') + std::string(20, ']'), out));
}

TEST(WorkspaceProtocol, RejectsInvalidUtf8LanguagesTypesDuplicateFieldsAndInactivePayload)
{
    auto check = [](const WorkspaceEditRequest& input) {
        std::string output = "old";
        EXPECT_FALSE(encode_workspace_requests(std::span{&input, 1}, std::span{&output, 1}));
        EXPECT_TRUE(output.empty());
    };
    auto input = request();
    input.texts[0].text = std::string(1, static_cast<char>(0xff));
    check(input);
    input = request();
    input.texts[0].language = 127;
    check(input);
    input = request();
    input.texts[0].feminine = true;
    check(input); // English has no feminine variant.
    input = request();
    input.texts[0].object.type = ObjectType::area;
    check(input);
    input = request();
    input.texts[0].object.version = ObjectHandle::max_version;
    check(input);
    input = request();
    input.texts[0].object.id = object_invalid;
    check(input);
    input = request();
    input.texts[1] = input.texts[0];
    check(input);
    input = request();
    input.history = 1;
    check(input);
    input = request();
    input.texts[0].present = false;
    check(input);
    input = request();
    input.texts[0].text.assign(workspace_text_limit + 1, 'x');
    check(input);
    input = request();
    input.texts.resize(workspace_edit_rows_limit + 1);
    check(input);
    input = request();
    input.texts.resize(1);
    input.texts[0].text.assign(workspace_text_limit, '\1');
    check(input); // Escaping exceeds wire capacity.
}

TEST(WorkspaceProtocol, BatchCapacityMismatchDoesNotDestroyCallerOutput)
{
    const std::array input{request(), request()};
    std::array<std::string, 1> output{"preserved"};
    EXPECT_FALSE(encode_workspace_requests(input, output));
    EXPECT_EQ(output[0], "preserved");
    auto valid = encoded(request());
    const std::array<std::string_view, 2> messages{valid, "bad"};
    std::array<WorkspaceEditRequest, 2> requests;
    EXPECT_FALSE(decode_workspace_requests(messages, requests));
    EXPECT_EQ(requests[0], request());
    EXPECT_EQ(requests[1].stream, 0);
}

TEST(WorkspaceProtocol, ReadinessAdvertisesFixedBoundsAndExplicitOperationCapabilities)
{
    WorkspaceReady ready{context(), true, 3, 12, 11};
    std::string wire;
    ASSERT_TRUE(encode_workspace_readiness(std::span{&ready, 1}, std::span{&wire, 1}));
    auto j = Json::parse(wire);
    EXPECT_EQ(j["limits"]["document_bytes"], workspace_document_limit);
    EXPECT_EQ(j["limits"]["commit_documents"], workspace_file_limit);
    WorkspaceReady decoded;
    std::string_view view{wire};
    ASSERT_TRUE(decode_workspace_readiness(std::span{&view, 1}, std::span{&decoded, 1}));
    EXPECT_EQ(decoded, ready);
    j["limits"]["text_bytes"] = static_cast<double>(workspace_text_limit);
    wire = j.dump();
    view = wire;
    EXPECT_FALSE(decode_workspace_readiness(std::span{&view, 1}, std::span{&decoded, 1}));
    j["limits"]["text_bytes"] = 1000000u;
    wire = j.dump();
    view = wire;
    EXPECT_FALSE(decode_workspace_readiness(std::span{&view, 1}, std::span{&decoded, 1}));
    ready.can_edit = false;
    EXPECT_FALSE(encode_workspace_readiness(std::span{&ready, 1}, std::span{&wire, 1}));
    ready.operations = 0;
    EXPECT_TRUE(encode_workspace_readiness(std::span{&ready, 1}, std::span{&wire, 1}));
    ready.files_written = ready.commit + 1;
    EXPECT_FALSE(encode_workspace_readiness(std::span{&ready, 1}, std::span{&wire, 1}));
}

TEST(WorkspaceProtocol, CreationHintsAreBoundedVersionedAndPreserveSelectionOrder)
{
    WorkspaceOutcomeReply input{identity(request()), {WorkspaceOutcomeStatus::committed, 8}};
    input.created = WorkspaceCreationHint{UINT64_MAX, 7, {ObjectID{1000}, ObjectType::area, 2}, {}};
    for (uint32_t i = 128; i > 0; --i) {
        input.created->objects.push_back(creature(i));
    }
    std::string wire;
    ASSERT_TRUE(encode_workspace_outcomes({&input, 1}, {&wire, 1}));
    const auto document = Json::parse(wire);
    EXPECT_EQ(document["version"], 2);
    std::string_view view = wire;
    WorkspaceOutcomeReply output;
    ASSERT_TRUE(decode_workspace_outcomes({&view, 1}, {&output, 1}));
    EXPECT_EQ(output.created, input.created);
    WorkspaceServerMessage message;
    ASSERT_TRUE(decode_workspace_server_documents({&document, 1}, {&message, 1}));
    EXPECT_EQ(std::get<WorkspaceOutcomeReply>(message).created, input.created);
    for (int mode = 0; mode < 12; ++mode) {
        SCOPED_TRACE(mode);
        auto invalid = document;
        switch (mode) {
        case 0:
            invalid["version"] = 1;
            break;
        case 1:
            invalid["version"] = 3;
            break;
        case 2:
            invalid.erase("created");
            break;
        case 3:
            invalid["created"]["objects"] = Json::array();
            break;
        case 4:
            invalid["created"]["objects"].push_back(std::to_string(creature(129).to_ull()));
            break;
        case 5:
            invalid["created"]["objects"][1] = invalid["created"]["objects"][0];
            break;
        case 6:
            invalid["created"]["objects"][0] = std::to_string(ObjectHandle{}.to_ull());
            break;
        case 7:
            invalid["created"]["area"] = std::to_string(creature().to_ull());
            break;
        case 8:
            invalid["created"]["world"] = "0";
            break;
        case 9:
            invalid["created"]["generation"] = "0";
            break;
        case 10:
            invalid["result"]["status"] = "rejected";
            break;
        case 11:
            invalid["result"]["commit"] = "0";
            break;
        }
        wire = invalid.dump();
        view = wire;
        EXPECT_FALSE(decode_workspace_outcomes({&view, 1}, {&output, 1}));
        EXPECT_FALSE(output.created);
    }
    input.created->objects.push_back(creature(129));
    EXPECT_FALSE(encode_workspace_outcomes({&input, 1}, {&wire, 1}));
    input.created.reset();
    ASSERT_TRUE(encode_workspace_outcomes({&input, 1}, {&wire, 1}));
    EXPECT_EQ(Json::parse(wire)["version"], 1);
    EXPECT_FALSE(Json::parse(wire).contains("created"));
}

TEST(WorkspaceProtocol, OutcomesQueriesAndAcknowledgmentsNeedNoOldLiveHandle)
{
    const auto key = identity(request());
    for (auto status : {WorkspaceOutcomeStatus::unknown, WorkspaceOutcomeStatus::committed, WorkspaceOutcomeStatus::rejected,
             WorkspaceOutcomeStatus::not_committed, WorkspaceOutcomeStatus::expired}) {
        WorkspaceOutcomeReply input{key, {status, 0, {}, {}}};
        if (status == WorkspaceOutcomeStatus::committed) {
            input.outcome.commit = 8;
            input.outcome.expired_history = {1, 2};
        }
        std::string wire;
        ASSERT_TRUE(encode_workspace_outcomes(std::span{&input, 1}, std::span{&wire, 1}));
        std::string_view view{wire};
        WorkspaceOutcomeReply output;
        ASSERT_TRUE(decode_workspace_outcomes(std::span{&view, 1}, std::span{&output, 1}));
        EXPECT_EQ(output.request.digest, key.digest);
        EXPECT_EQ(output.outcome.status, status);
        EXPECT_EQ(output.outcome.commit, input.outcome.commit);
        EXPECT_EQ(output.outcome.expired_history, input.outcome.expired_history);
    }
    std::string wire;
    ASSERT_TRUE(encode_workspace_queries(std::span{&key, 1}, std::span{&wire, 1}));
    std::string_view view{wire};
    WorkspaceRequest query;
    ASSERT_TRUE(decode_workspace_queries(std::span{&view, 1}, std::span{&query, 1}));
    EXPECT_EQ(query.stream, key.stream);
    EXPECT_EQ(query.digest, key.digest);
    WorkspaceOutcomeAcknowledgment ack{key.store_token, {key.stream, key.sequence}}, output;
    ASSERT_TRUE(encode_workspace_acknowledgments(std::span{&ack, 1}, std::span{&wire, 1}));
    view = wire;
    ASSERT_TRUE(decode_workspace_acknowledgments(std::span{&view, 1}, std::span{&output, 1}));
    EXPECT_EQ(output.store_token, key.store_token);
    EXPECT_EQ(output.applied.sequence, key.sequence);
}

TEST(WorkspaceProtocol, StreamMessagesKeepSecretsOutOfDiscoveryAndResumeReplies)
{
    const std::array input{
        WorkspaceStreamMessage{},
        WorkspaceStreamMessage{WorkspaceStreamKind::open, context()},
        WorkspaceStreamMessage{WorkspaceStreamKind::resume, context(), 7, std::string(64, 'c')},
        WorkspaceStreamMessage{WorkspaceStreamKind::opened, context(), 7, std::string(64, 'c')},
        WorkspaceStreamMessage{WorkspaceStreamKind::resumed, context(), 7},
        WorkspaceStreamMessage{WorkspaceStreamKind::opened, context(), 0, {}, WorkspaceStreamStatus::unavailable},
        WorkspaceStreamMessage{WorkspaceStreamKind::resumed, context(), 7, {}, WorkspaceStreamStatus::denied},
        WorkspaceStreamMessage{WorkspaceStreamKind::resumed, context(), 7, {}, WorkspaceStreamStatus::busy}};
    std::array<std::string, input.size()> wires;
    ASSERT_TRUE(encode_workspace_streams(input, wires));
    for (size_t i = 0; i < input.size(); ++i) {
        const std::string_view view{wires[i]};
        WorkspaceStreamMessage decoded;
        ASSERT_TRUE(decode_workspace_streams(std::span{&view, 1}, std::span{&decoded, 1}));
        EXPECT_EQ(decoded, input[i]);
        WorkspaceClientMessage client;
        EXPECT_EQ(decode_workspace_client_messages(std::span{&view, 1}, std::span{&client, 1}), i < 3);
    }
    EXPECT_EQ(Json::parse(wires[0]).size(), 3u);
    EXPECT_FALSE(Json::parse(wires[1]).contains("secret"));
    EXPECT_EQ(Json::parse(wires[4])["secret"], "");
}

TEST(WorkspaceProtocol, InvalidStreamPayloadsAndInactiveFieldsReject)
{
    const WorkspaceStreamMessage original{WorkspaceStreamKind::resume, context(), 7, std::string(64, 'c')};
    std::string wire;
    ASSERT_TRUE(encode_workspace_streams(std::span{&original, 1}, std::span{&wire, 1}));
    const auto message = Json::parse(wire);
    for (int variation = 0; variation < 6; ++variation) {
        auto j = message;
        if (variation == 0) { j["role"] = "owner"; }
        if (variation == 1) { j["stream"] = "0"; }
        if (variation == 2) { j["stream"] = "07"; }
        if (variation == 3) { j["secret"] = std::string(65, 'c'); }
        if (variation == 4) { j["secret"] = std::string(64, 'G'); }
        if (variation == 5) { j["context"]["grant"] = "0"; }
        const auto bytes = j.dump();
        const std::string_view view{bytes};
        WorkspaceStreamMessage out = original;
        EXPECT_FALSE(decode_workspace_streams(std::span{&view, 1}, std::span{&out, 1}));
        EXPECT_TRUE(out.secret.empty());
        EXPECT_EQ(out.stream, 0);
    }
    for (auto kind : {WorkspaceStreamKind::discover, WorkspaceStreamKind::open, WorkspaceStreamKind::resumed}) {
        auto invalid = original;
        invalid.kind = kind;
        EXPECT_FALSE(encode_workspace_streams(std::span{&invalid, 1}, std::span{&wire, 1}));
        EXPECT_TRUE(wire.empty());
    }
    auto invalid = original;
    invalid.status = WorkspaceStreamStatus::denied;
    EXPECT_FALSE(encode_workspace_streams(std::span{&invalid, 1}, std::span{&wire, 1}));
}

TEST(WorkspaceProtocol, ClientDispatchAcceptsOnlyTypedClientDirections)
{
    const auto edit = request();
    const auto key = identity(edit);
    const WorkspaceOutcomeAcknowledgment ack{key.store_token, {key.stream, key.sequence}};
    const WorkspaceOutcomeReply reply{key, {WorkspaceOutcomeStatus::not_committed, 0, {}, {}}};
    std::array<std::string, 4> wire;
    ASSERT_TRUE(encode_workspace_requests(std::span{&edit, 1}, std::span{&wire[0], 1}));
    ASSERT_TRUE(encode_workspace_queries(std::span{&key, 1}, std::span{&wire[1], 1}));
    ASSERT_TRUE(encode_workspace_acknowledgments(std::span{&ack, 1}, std::span{&wire[2], 1}));
    ASSERT_TRUE(encode_workspace_outcomes(std::span{&reply, 1}, std::span{&wire[3], 1}));
    const std::array<std::string_view, 4> input{wire[0], wire[1], wire[2], wire[3]};
    std::array<WorkspaceClientMessage, 4> output;
    EXPECT_FALSE(decode_workspace_client_messages(input, output));
    ASSERT_TRUE(std::holds_alternative<WorkspaceEditRequest>(output[0]));
    EXPECT_EQ(std::get<WorkspaceEditRequest>(output[0]), edit);
    ASSERT_TRUE(std::holds_alternative<WorkspaceRequest>(output[1]));
    EXPECT_EQ(std::get<WorkspaceRequest>(output[1]).digest, key.digest);
    ASSERT_TRUE(std::holds_alternative<WorkspaceOutcomeAcknowledgment>(output[2]));
    EXPECT_EQ(std::get<WorkspaceOutcomeAcknowledgment>(output[2]).applied.sequence, key.sequence);
}

TEST(WorkspaceProtocol, LargeTypedChangesPublishOnlyAfterAllPartsValidate)
{
    const auto expected = changes(64, 4096);
    const auto parts = split(expected);
    ASSERT_GT(parts.size(), 2u);
    WorkspaceChangeBuffer buffer{expected.world, expected.subscription, 1, 11};
    for (size_t i = 0; i < parts.size(); ++i) {
        std::string wire;
        ASSERT_TRUE(encode_workspace_change_parts(std::span{&parts[i], 1}, std::span{&wire, 1}));
        EXPECT_LE(wire.size(), max_message_bytes);
        std::string_view view{wire};
        WorkspaceChangePart decoded;
        ASSERT_TRUE(decode_workspace_change_parts(std::span{&view, 1}, std::span{&decoded, 1}));
        EXPECT_EQ(decoded, parts[i]);
        WorkspaceChanges output;
        const auto status = accept(buffer, decoded, output);
        if (i + 1 == parts.size()) {
            EXPECT_EQ(status, WorkspacePartStatus::complete);
            EXPECT_EQ(output, expected);
        } else {
            EXPECT_EQ(status, WorkspacePartStatus::incomplete);
            EXPECT_TRUE(output.texts.empty());
        }
    }
    EXPECT_EQ(buffer.next_sequence, 2);
    EXPECT_TRUE(buffer.bytes.empty());
}

TEST(WorkspaceProtocol, ChangedRetransmissionsAndDeliveryGapsRequireResnapshot)
{
    auto expected = changes();
    auto parts = split(expected);
    ASSERT_EQ(parts.size(), 1u);
    WorkspaceChangeBuffer buffer{expected.world, expected.subscription, 1, 11};
    WorkspaceChanges output;
    EXPECT_EQ(accept(buffer, parts[0], output), WorkspacePartStatus::complete);
    EXPECT_EQ(accept(buffer, parts[0], output), WorkspacePartStatus::duplicate);
    EXPECT_TRUE(output.texts.empty());
    expected.texts[0].text = "changed";
    auto altered = split(expected);
    EXPECT_EQ(accept(buffer, altered[0], output), WorkspacePartStatus::invalid);
    EXPECT_TRUE(buffer.failed);
    EXPECT_TRUE(output.texts.empty());
    buffer = {expected.world, expected.subscription, 1, 11};
    parts[0].sequence = 2;
    EXPECT_EQ(accept(buffer, parts[0], output), WorkspacePartStatus::invalid);
}

TEST(WorkspaceProtocol, InterruptedWrongOffsetOrStaleIncarnationNeverPublishesPartialChanges)
{
    const auto expected = changes(8, 4096);
    auto parts = split(expected);
    ASSERT_EQ(parts.size(), 2u);
    for (int corruption = 0; corruption < 5; ++corruption) {
        WorkspaceChangeBuffer buffer{expected.world, expected.subscription, 1, 11};
        WorkspaceChanges output;
        EXPECT_EQ(accept(buffer, parts[0], output), WorkspacePartStatus::incomplete);
        EXPECT_EQ(accept(buffer, parts[0], output), WorkspacePartStatus::duplicate);
        auto bad = parts[1];
        if (corruption == 0) { ++bad.offset; }
        if (corruption == 1) { --bad.world; }
        if (corruption == 2) { ++bad.subscription; }
        if (corruption == 3) { ++bad.commit; }
        if (corruption == 4) { bad.bytes[0] = '\0'; }
        const bool stale = corruption == 1 || corruption == 2;
        EXPECT_EQ(accept(buffer, bad, output), stale ? WorkspacePartStatus::stale : WorkspacePartStatus::invalid) << corruption;
        EXPECT_TRUE(output.texts.empty());
        if (stale) {
            EXPECT_FALSE(buffer.failed);
            EXPECT_FALSE(buffer.bytes.empty());
            EXPECT_EQ(accept(buffer, parts[1], output), WorkspacePartStatus::complete);
            EXPECT_EQ(output, expected);
        } else {
            EXPECT_TRUE(buffer.failed);
            EXPECT_TRUE(buffer.bytes.empty());
        }
    }
}

TEST(WorkspaceProtocol, ChangeBoundsAndMalformedFinalPayloadReject)
{
    auto input = changes();
    std::vector<WorkspaceChangePart> output;
    input.texts.push_back(input.texts[0]);
    EXPECT_FALSE(split_workspace_changes(std::span{&input, 1}, std::span{&output, 1}));
    input = changes();
    input.documents[0].after = 100;
    EXPECT_FALSE(split_workspace_changes(std::span{&input, 1}, std::span{&output, 1}));
    input = changes(65, workspace_text_limit); // Combined payload budget, not only individual text size.
    EXPECT_FALSE(split_workspace_changes(std::span{&input, 1}, std::span{&output, 1}));
    auto part = split(changes())[0];
    part.total = workspace_change_bytes_limit + 1;
    std::string wire;
    EXPECT_FALSE(encode_workspace_change_parts(std::span{&part, 1}, std::span{&wire, 1}));
    part = split(changes())[0];
    part.bytes = "{}";
    part.total = 2;
    WorkspaceChangeBuffer buffer{part.world, part.subscription, 1, 11};
    WorkspaceChanges result;
    EXPECT_EQ(accept(buffer, part, result), WorkspacePartStatus::invalid);
}

TEST(WorkspaceProtocol, InvalidChangeFramesAndDuplicatePayloadKeysReject)
{
    auto part = split(changes())[0];
    std::string wire;
    ASSERT_TRUE(encode_workspace_change_parts(std::span{&part, 1}, std::span{&wire, 1}));
    const auto original = Json::parse(wire);
    auto check = [&](const Json& j) {
        const auto bytes = j.dump();
        const std::string_view view{bytes};
        WorkspaceChangePart decoded = part;
        EXPECT_FALSE(decode_workspace_change_parts(std::span{&view, 1}, std::span{&decoded, 1}));
        EXPECT_TRUE(decoded.bytes.empty());
    };
    auto j = original;
    j["data"] = "xx";
    check(j);
    j = original;
    j["data"] = "0";
    check(j);
    j = original;
    j["total"] = 0;
    check(j);
    j = original;
    j["offset"] = part.total;
    check(j);
    j = original;
    j["delivery"]["sequence"] = "9223372036854775807";
    check(j);
    j = original;
    j["delivery"]["world"] = "00";
    check(j);
    part.bytes.insert(1, "\"documents\":[],");
    part.total = static_cast<uint32_t>(part.bytes.size());
    WorkspaceChangeBuffer buffer{part.world, part.subscription, 1, 11};
    WorkspaceChanges output;
    EXPECT_EQ(accept(buffer, part, output), WorkspacePartStatus::invalid);
    EXPECT_TRUE(output.documents.empty());
}

TEST(WorkspaceProtocol, BatchedDeliveriesIgnoreStaleRowsWithoutSkippingNewChanges)
{
    auto first = changes();
    auto second = first;
    second.sequence = 2;
    second.commit = 14; // Unrelated commits need not appear in this subscription.
    second.documents[0] = {10, 9, 10};
    second.texts[0].version = 3;
    second.texts[0].text = "Next";
    const auto a = split(first)[0], b = split(second)[0];
    WorkspaceChangeBuffer buffer{first.world, first.subscription, 1, 11};
    const std::array parts{a, a, b, a};
    std::array<WorkspaceChanges, 4> output;
    std::array<WorkspacePartStatus, 4> status;
    ASSERT_TRUE(assemble_workspace_changes(buffer, parts, output, status));
    EXPECT_EQ(output[0], first);
    EXPECT_EQ(status[1], WorkspacePartStatus::duplicate);
    EXPECT_TRUE(output[1].texts.empty());
    EXPECT_EQ(output[2], second);
    EXPECT_EQ(status[3], WorkspacePartStatus::stale);
    EXPECT_TRUE(output[3].texts.empty());
    EXPECT_EQ(buffer.next_sequence, 3);
    EXPECT_FALSE(buffer.failed);
}

TEST(WorkspaceProtocol, LifecycleRequestsAndRepliesRoundTripAndRejectMalformed)
{
    const ObjectHandle source{ObjectID{42}, ObjectType::creature, 3};
    std::vector<WorkspaceLifecycleRequest> valid_requests;
    {
        WorkspaceLifecycleRequest r{.request = 1, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::create_areas};
        r.areas = {{"areas", "arena_01", "Arena", "ttr01", 4, 4}};
        valid_requests.push_back(std::move(r));
    }
    {
        WorkspaceLifecycleRequest r{.request = 2, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::delete_areas};
        r.deletions = {{3, "areas/arena_01.caf.json"}};
        valid_requests.push_back(std::move(r));
    }
    {
        WorkspaceLifecycleRequest r{.request = 3, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::create_blueprints};
        r.blueprints = {{static_cast<uint32_t>(ResourceType::utc), "blueprints/creatures", "hero_01", "Hero", "Smith", 6, 4, -1}};
        valid_requests.push_back(std::move(r));
    }
    {
        WorkspaceLifecycleRequest r{.request = 4, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::save_as_blueprints};
        r.save_as = {{source, "blueprints/creatures", "hero_copy"}};
        valid_requests.push_back(std::move(r));
    }
    {
        WorkspaceLifecycleRequest r{.request = 5, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::update_blueprints};
        r.updates = {{source}};
        valid_requests.push_back(std::move(r));
    }
    {
        WorkspaceLifecycleRequest r{.request = 6, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::scan_blueprint_references};
        r.reference_scan = {"hero_01", static_cast<uint32_t>(ResourceType::utc), false, 3};
        valid_requests.push_back(std::move(r));
    }
    {
        WorkspaceLifecycleRequest r{.request = 7, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::apply_blueprint_references};
        r.operation_id = "op_01_abcd";
        valid_requests.push_back(std::move(r));
    }
    {
        WorkspaceLifecycleRequest r{.request = 8, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::cancel_blueprint_references};
        r.operation_id = "op_01_abcd";
        valid_requests.push_back(std::move(r));
    }
    {
        WorkspaceLifecycleRequest r{.request = 9, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::restore_blueprint_references};
        r.operation_id = "";
        valid_requests.push_back(std::move(r));
    }
    {
        WorkspaceLifecycleRequest r{.request = 10, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::set_preview_test_actor};
        r.actor_path = "blueprints/creatures/hero_01.utc.json";
        valid_requests.push_back(std::move(r));
    }
    valid_requests.push_back({.request = 11, .world = 41, .catalog_generation = 2, .content_revision = 7, .kind = WorkspaceLifecycleKind::get_preview_test_actor});

    std::vector<std::string> encoded(valid_requests.size());
    ASSERT_TRUE(encode_workspace_lifecycle_requests(valid_requests, encoded));
    std::vector<std::string_view> views(encoded.begin(), encoded.end());
    std::vector<WorkspaceLifecycleRequest> decoded(valid_requests.size());
    ASSERT_TRUE(decode_workspace_lifecycle_requests(views, decoded));
    EXPECT_EQ(decoded, valid_requests);

    std::vector<WorkspaceClientMessage> client_msgs(views.size());
    ASSERT_TRUE(decode_workspace_client_messages(views, client_msgs));
    for (size_t i = 0; i < valid_requests.size(); ++i) {
        ASSERT_TRUE(std::holds_alternative<WorkspaceLifecycleRequest>(client_msgs[i]));
        EXPECT_EQ(std::get<WorkspaceLifecycleRequest>(client_msgs[i]), valid_requests[i]);
    }

    // Malformed requests must reject.
    {
        auto bad = valid_requests[1];
        bad.deletions[0].expected_path = "../escape.caf.json";
        std::string wire;
        EXPECT_FALSE(encode_workspace_lifecycle_requests({&bad, 1}, {&wire, 1}));
    }
    {
        auto bad = valid_requests[6];
        bad.operation_id = "../escape";
        std::string wire;
        EXPECT_FALSE(encode_workspace_lifecycle_requests({&bad, 1}, {&wire, 1}));
    }
    {
        auto bad = valid_requests[5];
        bad.reference_scan.whole_module = false;
        bad.reference_scan.area_resource_id = 0;
        std::string wire;
        EXPECT_FALSE(encode_workspace_lifecycle_requests({&bad, 1}, {&wire, 1}));
    }
    {
        auto bad_json = Json::parse(encoded[0]);
        bad_json["extra"] = 1;
        const auto wire = bad_json.dump();
        const std::string_view v{wire};
        WorkspaceLifecycleRequest out;
        EXPECT_FALSE(decode_workspace_lifecycle_requests({&v, 1}, {&out, 1}));
    }

    // Reply round-trip and decode_workspace_server_documents dispatch.
    WorkspaceLifecycleReply reply{
        .request = 6,
        .world = 41,
        .catalog_generation = 2,
        .content_revision = 8,
        .kind = WorkspaceLifecycleKind::scan_blueprint_references,
        .ok = true,
        .diagnostic = "",
        .paths = {"areas/one.caf.json"},
        .operation_id = "op_01_abcd",
        .stage = "ready",
        .instances = 3,
        .covered = 1,
        .reference_uses = 2,
        .actor_path = "",
    };
    std::string reply_wire;
    ASSERT_TRUE(encode_workspace_lifecycle_replies({&reply, 1}, {&reply_wire, 1}));
    const std::string_view reply_view{reply_wire};
    WorkspaceLifecycleReply reply_out;
    ASSERT_TRUE(decode_workspace_lifecycle_replies({&reply_view, 1}, {&reply_out, 1}));
    EXPECT_EQ(reply_out, reply);

    const auto reply_doc = Json::parse(reply_wire);
    WorkspaceServerMessage server_msg;
    ASSERT_TRUE(decode_workspace_server_documents({&reply_doc, 1}, {&server_msg, 1}));
    ASSERT_TRUE(std::holds_alternative<WorkspaceLifecycleReply>(server_msg));
    EXPECT_EQ(std::get<WorkspaceLifecycleReply>(server_msg), reply);
}
} // namespace
