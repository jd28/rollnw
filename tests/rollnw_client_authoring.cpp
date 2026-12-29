#include "browser_authoring.hpp"
#include "browser_record_candidates.hpp"
#include "browser_tile_edits.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <nw/formats/Tileset.hpp>
#include <nw/objects/AreaDoorHooks.hpp>
#include <nw/server/protocol_json.hpp>

#include <bit>
#include <utility>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::toolset;

BrowserRecordEdit record_gesture(ObjectHandle owner)
{
    smalls::RecordPage page;
    page.schema = "other.Entry";
    page.total = page.count = 1;
    page.columns = {{"key", "int", "int", smalls::DataValueType::integer},
        {"weight", "float", "float", smalls::DataValueType::floating},
        {"enabled", "bool", "bool", smalls::DataValueType::boolean},
        {"asset", "ResRef", "ResRef", smalls::DataValueType::resref}};
    page.integers = {3};
    page.reals = {0.0f};
    page.booleans = {1};
    page.strings = {"entry"};
    BrowserRecordEdit edit;
    edit.values.fields = {{{owner, 1, 2}, page, page, 999}};
    edit.values.fields[0].desired.integers = {4};
    return edit;
}

class BrowserAuthoringTest : public ::testing::Test {
protected:
    BrowserAuthoring state;
    WorkspaceContext context{std::string(64, 'a'), 11, 1, std::string(64, 'b')};
    ObjectHandle owner{ObjectID{1234}, ObjectType::item, 3};
    std::string error;
    std::string take() { return std::exchange(state.outgoing, {}); }
    template <typename T>
    bool receive(const T& message)
    {
        std::string wire;
        bool encoded = false;
        if constexpr (std::is_same_v<T, WorkspaceReady>) {
            encoded = encode_workspace_readiness({&message, 1}, {&wire, 1});
        } else if constexpr (std::is_same_v<T, WorkspaceStreamMessage>) {
            encoded = encode_workspace_streams({&message, 1}, {&wire, 1});
        } else if constexpr (std::is_same_v<T, WorkspaceOutcomeReply>) {
            encoded = encode_workspace_outcomes({&message, 1}, {&wire, 1});
        } else {
            encoded = encode_workspace_acknowledgments({&message, 1}, {&wire, 1});
        }
        EXPECT_TRUE(encoded);
        nlohmann::json document;
        EXPECT_TRUE(nw::server::detail::read_json(wire, document));
        WorkspaceServerMessage decoded;
        EXPECT_TRUE(decode_workspace_server_documents({&document, 1}, {&decoded, 1}));
        return accept_browser_authoring(state, {&decoded, 1}, 10, error);
    }
    WorkspaceStreamMessage stream_request()
    {
        const auto bytes = take();
        const std::string_view wire = bytes;
        WorkspaceStreamMessage decoded;
        EXPECT_TRUE(decode_workspace_streams({&wire, 1}, {&decoded, 1}));
        return decoded;
    }
    void open()
    {
        ASSERT_TRUE(begin_browser_authoring(state, 11, 13, 1, error)) << error;
        EXPECT_EQ(stream_request().kind, WorkspaceStreamKind::discover);
        ASSERT_TRUE(receive(WorkspaceReady{context, true, 0, 0, 0, 1})) << error;
        EXPECT_EQ(stream_request().kind, WorkspaceStreamKind::open);
        ASSERT_TRUE(receive(WorkspaceStreamMessage{WorkspaceStreamKind::opened, context, 7, std::string(64, 'c')})) << error;
        ASSERT_EQ(state.phase, BrowserAuthoringPhase::ready);
    }
    WorkspaceCaptureReply request_capture()
    {
        WorkspaceCaptureQuery query{0, 0, 0, {}, {{owner, "custom_title", 0}}};
        EXPECT_TRUE(request_browser_capture(state, query, 11, error)) << error;
        const auto bytes = take();
        const std::string_view wire = bytes;
        EXPECT_TRUE(decode_workspace_capture_queries({&wire, 1}, {&query, 1}, error)) << error;
        WorkspaceCaptureReply reply{query.request, WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = query.world;
        reply.assignments.propsets.generation = query.generation;
        reply.assignments.localized = {{{owner, 9, 0}, 1, true, true, "Before", "Before"}};
        return reply;
    }
    bool captured(const WorkspaceCaptureReply& input)
    {
        std::string bytes;
        EXPECT_TRUE(encode_workspace_capture_replies({&input, 1}, {&bytes, 1}, error)) << error;
        const std::string_view wire = bytes;
        WorkspaceCaptureReply decoded;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&decoded, 1}, error)) << error;
        return accept_browser_captures(state, {&decoded, 1}, 12, error);
    }
    void submit()
    {
        auto reply = request_capture();
        ASSERT_TRUE(captured(reply)) << error;
        WorkspaceIntent intent;
        intent.assignments = state.captured->assignments;
        intent.assignments.localized[0].desired = "After";
        ASSERT_TRUE(submit_browser_intent(state, std::move(intent), 13, error)) << error;
        const auto bytes = take();
        const std::string_view wire = bytes;
        WorkspaceIntent sent;
        ASSERT_TRUE(decode_workspace_intents({&wire, 1}, {&sent, 1}, error)) << error;
        EXPECT_EQ(sent.stream, 7);
        EXPECT_EQ(sent.sequence, 1);
        WorkspaceRequest key;
        ASSERT_TRUE(identify_workspace_intents({&sent, 1}, {&key, 1}, error)) << error;
        EXPECT_EQ(state.pending_key.digest, key.digest);
    }
    void resume()
    {
        suspend_browser_authoring(state);
        EXPECT_FALSE(state.captured);
        ASSERT_TRUE(begin_browser_authoring(state, 21, 23, 20, error)) << error;
        EXPECT_EQ(stream_request().kind, WorkspaceStreamKind::discover);
        context.world = 21;
        context.grant_generation = 2;
        ASSERT_TRUE(receive(WorkspaceReady{context, true, 0, 1, 0, 1})) << error;
        const auto request = stream_request();
        EXPECT_EQ(request.kind, WorkspaceStreamKind::resume);
        EXPECT_EQ(request.stream, 7);
        EXPECT_EQ(request.secret, std::string(64, 'c'));
        ASSERT_TRUE(receive(WorkspaceStreamMessage{WorkspaceStreamKind::resumed, context, 7, {}})) << error;
        ASSERT_EQ(state.phase, BrowserAuthoringPhase::reconciling);
        const auto bytes = take();
        const std::string_view wire = bytes;
        WorkspaceRequest query;
        ASSERT_TRUE(decode_workspace_queries({&wire, 1}, {&query, 1}));
        EXPECT_EQ(query.digest, state.pending_key.digest);
        EXPECT_EQ(query.sequence, 1);
    }
};

TEST_F(BrowserAuthoringTest, TileCaptureCorrelationRejectsWrongGridOrPublicTarget)
{
    open();
    WorkspaceCaptureQuery query;
    const ObjectHandle area{ObjectID{77}, ObjectType::area, 2};
    query.tile_grids = {{area, 2, 1, Resref{"test"}}};
    query.tiles = {{area, 0, 1}};
    ASSERT_TRUE(request_browser_capture(state, query, 11, error)) << error;
    take();
    query = *state.capture;
    WorkspaceCaptureReply reply;
    reply.request = query.request;
    reply.status = WorkspaceCaptureStatus::ready;
    reply.assignments.propsets = {query.world, query.generation};
    reply.assignments.tiles = {query.world, query.generation, query.tile_grids, {{query.tiles[0], 1, 3, 3}}};
    const auto pending = state;
    for (int mode = 0; mode < 4; ++mode) {
        state = pending;
        auto bad = reply;
        if (mode == 0) { bad.assignments.tiles.grids[0].width = 3; }
        if (mode == 1) { bad.assignments.tiles.grids[0].tileset = Resref{"other"}; }
        if (mode == 2) { bad.assignments.tiles.fields[0].target.tile = 1; }
        if (mode == 3) { bad.assignments.tiles.fields[0].target.field = 2; }
        EXPECT_FALSE(captured(bad)) << mode;
        EXPECT_FALSE(state.captured);
        EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
    }
    state = pending;
    ASSERT_TRUE(captured(reply)) << error;
    ASSERT_TRUE(state.captured);
    EXPECT_EQ(state.captured->assignments.tiles, reply.assignments.tiles);
}

TEST_F(BrowserAuthoringTest, IntegerGestureDropsStaleSelectionAndRejectsChangedCapture)
{
    open();
    const PropsetGrantedField target{owner, 1, 1};
    state.integer_edit = BrowserIntegerEdit{{{target, 0, 1}}, 1, 0};
    ASSERT_TRUE(advance_browser_integer_edits(state, false, 10, error));
    EXPECT_FALSE(state.integer_edit);
    EXPECT_FALSE(state.capture);
    state.integer_edit = BrowserIntegerEdit{{{target, 0, 1}}, 1, 0};
    ASSERT_TRUE(advance_browser_integer_edits(state, true, 11, error));
    ASSERT_TRUE(state.capture);
    take();
    WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
    auto& batch = reply.assignments.propsets;
    batch.world = state.world;
    batch.generation = state.generation;
    batch.fields = {{target, nw::smalls::PropsetPrimitive::integer, true, 1, 0, 0, 1}};
    batch.expected.integers = batch.desired.integers = {1};
    batch.versions = {1};
    ASSERT_TRUE(accept_browser_captures(state, {&reply, 1}, 12, error)) << error;
    EXPECT_FALSE(advance_browser_integer_edits(state, true, 13, error));
    EXPECT_FALSE(state.integer_edit);
    EXPECT_FALSE(state.pending);
    EXPECT_NE(error.find("changed on the server"), error.npos);
}

TEST_F(BrowserAuthoringTest, SelectedIntegerCandidateClosesBeforeCaptureAndRetainsCancellationOwnership)
{
    open();
    BrowserSession session;
    session.phase = BrowserPhase::ready;
    session.directory = "integer-candidate-session";
    session.generation = 8;
    session.dependencies.world = 11;
    session.sequence = 3;
    BrowserViews views;
    views.world = 11;
    views.generation = 8;
    views.discovered = true;
    views.capabilities = view_read_capabilities_mask;
    views.last_request = views.last_subscription = 3;
    PropsetManifest manifest{11, 13};
    manifest.schemas = {{"other.State", ObjectType::item, {{"a"}}}};
    manifest.schemas[0].fields[0].types = {{PropsetTypeKind::primitive, "int"}};
    std::vector<smalls::RecordColumn> columns;
    for (const auto name : {"property", "option", "current", "label", "schema", "field", "element", "expected", "desired"}) {
        const bool text = std::string_view{name} == "label" || std::string_view{name} == "schema" || std::string_view{name} == "field";
        columns.push_back({name, text ? "string" : "int", text ? "string" : "int",
            text ? smalls::DataValueType::string : smalls::DataValueType::integer});
    }
    manifest.views = {{"candidate", {}, 0, {2, "other.Candidate", columns, {"desired"}}}};
    const ObjectHandle area{ObjectID{1}, ObjectType::area, 2};
    views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, {11, 1, 3}}, 1, area}};
    PropsetManifestView metadata{{11, 2, 1}, manifest};
    ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, metadata.context}, 2};
    accepted.propset_generation = 13;
    views.rows[12] = {.phase = BrowserViewPhase::live, .kind = ViewKind::propset_manifest, .request = 2, .accepted = accepted, .snapshot = metadata};
    RuleCatalogueManifestView rules{{11, 3, 1}, 11, {}};
    const ViewTransferKey rules_key{ViewKind::rule_catalogue_manifest, rules.context};
    ViewSnapshot rules_snapshot = rules;
    ASSERT_TRUE(install_rule_catalogue_manifests({&rules_key, 1}, {&rules_snapshot, 1}, {&views.rule_catalogues, 1}, error)) << error;
    accepted = {ViewInterestOp::accepted, rules_key, 3};
    accepted.catalogue_generation = 11;
    views.rows[18] = {.phase = BrowserViewPhase::live, .kind = ViewKind::rule_catalogue_manifest, .request = 3, .accepted = accepted, .snapshot = rules_snapshot};
    BrowserIntegerEdit edit;
    edit.publication = 42;
    edit.choice = BrowserIntegerChoiceLease{1, 1, 3};
    edit.candidate = BrowserRecordCandidate{session.directory, 8, 1, 2, 3, 0, 0, {{owner, 1, 2, {4}}}};
    state.integer_edit = edit;
    ASSERT_TRUE(advance_browser_integer_candidates(session, views, state, true, 11, error)) << error;
    const auto request = state.integer_edit->candidate->request;
    ASSERT_GT(request, 3u);
    ASSERT_TRUE(advance_browser_integer_edits(state, false, 11, error));
    EXPECT_FALSE(state.capture); // Acquiring gestures belong to candidate cleanup.
    views.outgoing.clear();
    auto& received = views.rows[10];
    InformationRecordsView response{{11, 4, 3}, area, 13, 2, 11,
        {{edit.candidate->selections[0], 1, {{{1, 4, 3, 0, 3, 4}, {}, {}, {"Selected", "other.State", "a"}, {}}}}}};
    received.phase = BrowserViewPhase::ready;
    received.accepted = {ViewInterestOp::accepted, {ViewKind::information_records, response.context}, request, area};
    received.accepted.propset_generation = 13;
    received.accepted.manifest_subscription = 2;
    received.accepted.catalogue_generation = 11;
    received.snapshot = response;
    {
        auto cancelled = state;
        auto blocked = views;
        blocked.outgoing.resize(blocked.rows.size());
        ASSERT_TRUE(advance_browser_integer_candidates(session, blocked, cancelled, false, 12, error));
        ASSERT_TRUE(cancelled.integer_edit);
        EXPECT_TRUE(cancelled.integer_edit->candidate->cancelled);
        blocked.outgoing.clear();
        ASSERT_TRUE(advance_browser_integer_candidates(session, blocked, cancelled, true, 13, error));
        EXPECT_FALSE(cancelled.integer_edit);
        EXPECT_EQ(blocked.rows[10].phase, BrowserViewPhase::closing);
    }
    {
        auto stale = state;
        auto replacement = session;
        replacement.directory = "replacement";
        ASSERT_TRUE(advance_browser_integer_candidates(replacement, views, stale, true, 12, error));
        EXPECT_FALSE(stale.integer_edit);
        EXPECT_EQ(received.phase, BrowserViewPhase::ready);
    }
    ASSERT_TRUE(advance_browser_integer_candidates(session, views, state, true, 12, error)) << error;
    ASSERT_TRUE(state.integer_edit);
    EXPECT_FALSE(state.integer_edit->candidate);
    EXPECT_EQ(state.integer_edit->publication, 42u);
    EXPECT_EQ(received.phase, BrowserViewPhase::closing);
    ASSERT_TRUE(advance_browser_integer_edits(state, true, 13, error)) << error;
    ASSERT_TRUE(state.capture);
    take();
    WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
    auto& batch = reply.assignments.propsets;
    batch.world = 11;
    batch.generation = 13;
    batch.fields = {{{owner, 1, 1}, smalls::PropsetPrimitive::integer, true, 1, 0, 0, 1}};
    batch.expected.integers = batch.desired.integers = {3};
    batch.versions = {9};
    ASSERT_TRUE(accept_browser_captures(state, {&reply, 1}, 14, error)) << error;
    ASSERT_TRUE(advance_browser_integer_edits(state, true, 15, error)) << error;
    ASSERT_TRUE(state.pending);
    EXPECT_EQ(state.pending->assignments.propsets.desired.integers, std::vector<int32_t>{4});
    EXPECT_EQ(state.pending->assignments.propsets.versions, std::vector<uint64_t>{9});
}

TEST_F(BrowserAuthoringTest, IntegerGesturesSubmitMixedFieldsAtomicallyOrRejectEntireBatch)
{
    for (int mode = 0; mode < 3; ++mode) {
        SCOPED_TRACE(mode);
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        const PropsetGrantedField first{owner, 1, 1}, second{owner, 1, 2}, third{owner, 1, 3};
        state.integer_edit = BrowserIntegerEdit{{{first, 0, 1}, {second, 12, 18, 5}, {third, 1, mode == 2 ? 2 : 0}}, 1, 0};
        ASSERT_TRUE(advance_browser_integer_edits(state, true, 11, error)) << error;
        ASSERT_TRUE(state.capture);
        ASSERT_EQ(state.capture->primitives.size(), 3u);
        EXPECT_EQ(state.capture->primitives[1].first, 5u);
        take();
        WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
        auto& batch = reply.assignments.propsets;
        batch.world = state.world;
        batch.generation = state.generation;
        batch.fields = {{first, smalls::PropsetPrimitive::boolean, true, 1, 0, 0, 1},
            {second, smalls::PropsetPrimitive::integer, true, 6, 5, 0, 1},
            {third, smalls::PropsetPrimitive::boolean, true, 1, 0, 1, 1}};
        batch.expected.booleans = batch.desired.booleans = {0, static_cast<uint8_t>(mode == 1 ? 0 : 1)};
        batch.expected.integers = batch.desired.integers = {12};
        batch.versions = {1, 2, 3};
        ASSERT_TRUE(captured(reply)) << error;
        EXPECT_EQ(advance_browser_integer_edits(state, true, 13, error), mode == 0) << error;
        EXPECT_FALSE(state.integer_edit);
        if (mode == 0) {
            ASSERT_TRUE(state.pending);
            const auto bytes = take();
            const std::string_view wire = bytes;
            WorkspaceIntent sent;
            ASSERT_TRUE(decode_workspace_intents({&wire, 1}, {&sent, 1}, error)) << error;
            EXPECT_EQ(sent.sequence, 1);
            EXPECT_EQ(sent.assignments.propsets.fields.size(), 3u);
            EXPECT_EQ(sent.assignments.propsets.desired.integers, (std::vector<int32_t>{18}));
            EXPECT_EQ(sent.assignments.propsets.desired.booleans, (std::vector<uint8_t>{1, 0}));
            EXPECT_EQ(sent.assignments.propsets.versions, batch.versions);
        } else {
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
            EXPECT_EQ(state.next_sequence, 1);
        }
    }
}

TEST_F(BrowserAuthoringTest, IntegerGestureCapturesAndSubmitsOnlySelectedArrayElement)
{
    ASSERT_NO_FATAL_FAILURE(open());
    const PropsetGrantedField target{owner, 1, 1};
    state.integer_edit = BrowserIntegerEdit{{{target, 12, 18, 5}}, 1, 0};
    ASSERT_TRUE(advance_browser_integer_edits(state, true, 11, error));
    ASSERT_TRUE(state.capture);
    ASSERT_EQ(state.capture->primitives.size(), 1u);
    EXPECT_EQ(state.capture->primitives[0].first, 5u);
    EXPECT_EQ(state.capture->primitives[0].count, 1u);
    take();
    WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
    auto& batch = reply.assignments.propsets;
    batch.world = state.world;
    batch.generation = state.generation;
    batch.fields = {{target, nw::smalls::PropsetPrimitive::integer, true, 6, 5, 0, 1}};
    batch.expected.integers = batch.desired.integers = {12};
    batch.versions = {7};
    ASSERT_TRUE(accept_browser_captures(state, {&reply, 1}, 12, error)) << error;
    ASSERT_TRUE(advance_browser_integer_edits(state, true, 13, error)) << error;
    ASSERT_TRUE(state.pending);
    EXPECT_EQ(state.pending->assignments.propsets.fields, batch.fields);
    EXPECT_EQ(state.pending->assignments.propsets.versions, batch.versions);
    EXPECT_EQ(state.pending->assignments.propsets.expected.integers, (std::vector<int32_t>{12}));
    EXPECT_EQ(state.pending->assignments.propsets.desired.integers, (std::vector<int32_t>{18}));
}

TEST_F(BrowserAuthoringTest, IntegerGesturesRetainDependencyGuardsAndRejectChangedIdentity)
{
    const PropsetGrantedField target{owner, 1, 1}, dependency{owner, 1, 2};
    for (int mode = 0; mode < 4; ++mode) {
        SCOPED_TRACE(mode);
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.integer_edit = BrowserIntegerEdit{{{target, 20, 21, 3}}, 1, 0};
        state.integer_edit->dependencies = {{dependency, 10, 3}};
        ASSERT_TRUE(advance_browser_integer_edits(state, true, 11, error)) << error;
        const auto wire = take();
        const std::string_view bytes = wire;
        WorkspaceCaptureQuery query;
        ASSERT_TRUE(decode_workspace_capture_queries({&bytes, 1}, {&query, 1}, error)) << error;
        ASSERT_EQ(query.dependencies.size(), 1u);
        EXPECT_EQ(query.dependencies[0].target, dependency);
        EXPECT_EQ(query.dependencies[0].first, 3u);
        WorkspaceCaptureReply reply{query.request, WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets = {state.world, state.generation};
        auto& writes = reply.assignments.propsets;
        writes.fields = {{target, smalls::PropsetPrimitive::integer, true, 8, 3, 0, 1}};
        writes.expected.integers = writes.desired.integers = {20};
        writes.versions = {7};
        auto& reads = reply.assignments.dependencies;
        reads.world = state.world;
        reads.generation = state.generation;
        reads.fields = {{dependency, smalls::PropsetPrimitive::integer, true, 8, mode == 2 ? 2u : 3u, 0, 1}};
        reads.expected.integers = {mode == 1 ? 4 : 10};
        reads.versions = {5};
        if (mode == 3) { reads = {}; }
        const bool accepted = captured(reply);
        EXPECT_EQ(accepted, mode < 2) << error;
        if (mode >= 2) {
            EXPECT_FALSE(state.captured);
            EXPECT_FALSE(state.pending);
            continue;
        }
        EXPECT_EQ(advance_browser_integer_edits(state, true, 13, error), mode == 0) << error;
        EXPECT_FALSE(state.integer_edit);
        if (mode == 1) {
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
            continue;
        }
        ASSERT_TRUE(state.pending);
        EXPECT_EQ(state.pending->assignments.dependencies, reads);
        EXPECT_EQ(state.pending->assignments.propsets.desired.integers, (std::vector<int32_t>{21}));
        const auto submitted = take();
        const std::string_view encoded = submitted;
        WorkspaceIntent decoded;
        ASSERT_TRUE(decode_workspace_intents({&encoded, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(decoded.assignments.dependencies, reads);
    }
}

TEST_F(BrowserAuthoringTest, BooleanGesturesUseTheCapturedBooleanColumn)
{
    for (const uint32_t element : {0u, 5u}) {
        for (const int desired : {1, 2}) {
            state = {};
            ASSERT_NO_FATAL_FAILURE(open());
            const PropsetGrantedField target{owner, 1, 1};
            state.integer_edit = BrowserIntegerEdit{{{target, 0, desired, element}}, 1, 0};
            ASSERT_TRUE(advance_browser_integer_edits(state, true, 11, error));
            ASSERT_TRUE(state.capture);
            take();
            WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
            auto& batch = reply.assignments.propsets;
            batch.world = state.world;
            batch.generation = state.generation;
            batch.fields = {{target, nw::smalls::PropsetPrimitive::boolean, true, element + 1, element, 0, 1}};
            batch.expected.booleans = batch.desired.booleans = {0};
            batch.versions = {7};
            ASSERT_TRUE(accept_browser_captures(state, {&reply, 1}, 12, error)) << error;
            EXPECT_EQ(advance_browser_integer_edits(state, true, 13, error), desired == 1) << error;
            EXPECT_FALSE(state.integer_edit);
            if (desired == 2) {
                EXPECT_FALSE(state.pending);
                EXPECT_TRUE(state.outgoing.empty());
                EXPECT_NE(error.find("false or true"), error.npos);
                continue;
            }
            ASSERT_TRUE(state.pending);
            const auto& submitted = state.pending->assignments.propsets;
            EXPECT_EQ(submitted.fields, batch.fields);
            EXPECT_EQ(submitted.versions, batch.versions);
            EXPECT_TRUE(submitted.expected.integers.empty());
            EXPECT_TRUE(submitted.desired.integers.empty());
            EXPECT_EQ(submitted.expected.booleans, (std::vector<uint8_t>{0}));
            EXPECT_EQ(submitted.desired.booleans, (std::vector<uint8_t>{1}));
        }
    }
}

TEST_F(BrowserAuthoringTest, PlayPreviewLookupWaitsForFieldReadWithoutTreatingItAsASave)
{
    ASSERT_NO_FATAL_FAILURE(open());
    const auto reply = request_capture();
    ASSERT_EQ(state.phase, BrowserAuthoringPhase::capturing);
    EXPECT_FALSE(browser_edits_pending(state));
    WorkspaceLifecycleRequest lookup{.kind = WorkspaceLifecycleKind::get_preview_test_actor};
    ASSERT_TRUE(queue_browser_lifecycle(state, lookup, state.world, state.generation, 1, 11, error)) << error;
    ASSERT_TRUE(state.queued_lifecycle);
    EXPECT_FALSE(state.pending_lifecycle);

    ASSERT_TRUE(captured(reply)) << error;
    ASSERT_TRUE(state.capture);
    ASSERT_TRUE(state.captured);
    EXPECT_FALSE(browser_edits_pending(state));
    ASSERT_TRUE(advance_browser_lifecycle(state, 1, 13, error)) << error;
    ASSERT_TRUE(state.pending_lifecycle);
    EXPECT_EQ(state.pending_lifecycle->kind, WorkspaceLifecycleKind::get_preview_test_actor);
    EXPECT_EQ(state.captured->request, reply.request);
    EXPECT_EQ(state.next_sequence, 1);
}

TEST_F(BrowserAuthoringTest, ExplicitSetupCaptureSubmitConfirmAndAcknowledge)
{
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::disabled);
    EXPECT_TRUE(state.outgoing.empty());
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_NO_FATAL_FAILURE(submit());
    EXPECT_FALSE(state.captured);
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::submitting);
    EXPECT_TRUE(browser_edits_pending(state));
    EXPECT_EQ(browser_authoring_notice(state), "Saving edit on server...");
    const WorkspaceOutcomeReply committed{state.pending_key, {WorkspaceOutcomeStatus::committed, 1}};
    ASSERT_TRUE(receive(committed)) << error;
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::ready);
    EXPECT_FALSE(state.pending);
    EXPECT_EQ(state.next_sequence, 2);
    ASSERT_TRUE(state.outcome);
    EXPECT_EQ(state.outcome->outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(browser_authoring_notice(state), "Last edit saved on server");
    const auto bytes = take();
    const std::string_view wire = bytes;
    WorkspaceOutcomeAcknowledgment ack;
    ASSERT_TRUE(decode_workspace_acknowledgments({&wire, 1}, {&ack, 1}));
    EXPECT_EQ(ack.applied.sequence, 1);
    ASSERT_TRUE(receive(ack)) << error;
    EXPECT_FALSE(state.acknowledgment);
    ASSERT_TRUE(state.capture);
    EXPECT_FALSE(browser_edits_pending(state));
    WorkspaceLifecycleRequest lookup{.kind = WorkspaceLifecycleKind::get_preview_test_actor};
    ASSERT_TRUE(queue_browser_lifecycle(state, lookup, state.world, state.generation, 2, 14, error)) << error;
    ASSERT_TRUE(state.pending_lifecycle);
}

TEST_F(BrowserAuthoringTest, SessionNoticeDistinguishesRejectionAndUnconfirmedDisconnect)
{
    ASSERT_NO_FATAL_FAILURE(open());
    EXPECT_EQ(browser_authoring_notice(state), "Server workspace — edit enabled fields; other controls are read-only");
    ASSERT_NO_FATAL_FAILURE(submit());
    suspend_browser_authoring(state);
    EXPECT_EQ(browser_authoring_notice(state), "Disconnected — edit confirmation pending");
    EXPECT_TRUE(browser_edits_pending(state));
    ASSERT_NO_FATAL_FAILURE(resume());
    EXPECT_EQ(browser_authoring_notice(state), "Checking edit outcome with server...");
    EXPECT_TRUE(browser_edits_pending(state));
    WorkspaceOutcomeReply rejected{state.pending_key, {WorkspaceOutcomeStatus::rejected, 0}};
    ASSERT_TRUE(receive(rejected)) << error;
    EXPECT_FALSE(browser_edits_pending(state));
    EXPECT_EQ(browser_authoring_notice(state), "Last edit rejected by server");
    state.diagnostic = "Field changed by another editor <details>";
    EXPECT_EQ(browser_authoring_notice(state), state.diagnostic);
    suspend_browser_authoring(state);
    EXPECT_EQ(browser_authoring_notice(state), "Disconnected — editing unavailable");
}

TEST_F(BrowserAuthoringTest, ConfirmedTextUndoRedoAndRejectionKeepServerTransitions)
{
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_NO_FATAL_FAILURE(submit());
    const auto finish = [&](WorkspaceOutcomeStatus status) {
        const WorkspaceOutcomeReply reply{state.pending_key, {status, 1}};
        EXPECT_TRUE(receive(reply)) << error;
        (void)take();
        if (state.acknowledgment) {
            const auto ack = *state.acknowledgment;
            EXPECT_TRUE(receive(ack)) << error;
        }
    };
    finish(WorkspaceOutcomeStatus::committed);
    ASSERT_EQ(state.history.size(), 1u);
    EXPECT_EQ(state.history[0].reference.operation, 1);
    ASSERT_TRUE(submit_browser_history(state, false, 20, error)) << error;
    EXPECT_EQ(state.pending->kind, WorkspaceIntentKind::compensate);
    EXPECT_EQ(state.pending->compensation.transition, 1);
    (void)take();
    finish(WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(state.history[0].phase, ObjectHistoryPhase::applied);
    EXPECT_EQ(state.history[0].transition, 1);
    ASSERT_TRUE(submit_browser_history(state, false, 21, error)) << error;
    (void)take();
    finish(WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(state.history[0].phase, ObjectHistoryPhase::undone);
    EXPECT_EQ(state.history[0].transition, 3);
    ASSERT_TRUE(submit_browser_history(state, true, 22, error)) << error;
    EXPECT_EQ(state.pending->compensation.transition, 3);
    (void)take();
    finish(WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(state.history[0].phase, ObjectHistoryPhase::applied);
    EXPECT_EQ(state.history[0].transition, 4);
    EXPECT_FALSE(submit_browser_history(state, true, 23, error));
}

TEST_F(BrowserAuthoringTest, NoopTextHasNoHistoryAndRestartDoesNotRecreateOldHistory)
{
    ASSERT_NO_FATAL_FAILURE(open());
    auto reply = request_capture();
    ASSERT_TRUE(captured(reply));
    WorkspaceIntent intent;
    intent.assignments = reply.assignments;
    state.history.push_back({{7, 9}, 10, ObjectHistoryPhase::undone});
    ASSERT_TRUE(submit_browser_intent(state, intent, 13, error));
    EXPECT_TRUE(state.pending->discards.empty());
    (void)take();
    const WorkspaceOutcomeReply committed{state.pending_key, {WorkspaceOutcomeStatus::committed, 0}};
    ASSERT_TRUE(receive(committed));
    ASSERT_EQ(state.history.size(), 1u);
    EXPECT_EQ(state.history[0].phase, ObjectHistoryPhase::undone);
    EXPECT_FALSE(submit_browser_history(state, false, 14, error));
    suspend_browser_authoring(state);
    ASSERT_TRUE(begin_browser_authoring(state, 21, 23, 15, error));
    EXPECT_TRUE(state.history.empty());
}

TEST_F(BrowserAuthoringTest, NewEditsDiscardUndoneHistoryOnlyAfterConfirmation)
{
    ASSERT_NO_FATAL_FAILURE(open());
    state.history.push_back({{7, 9}, 10, ObjectHistoryPhase::undone});
    state.next_sequence = 11;
    auto capture = request_capture();
    ASSERT_TRUE(captured(capture));
    WorkspaceIntent intent;
    intent.assignments = capture.assignments;
    intent.assignments.localized[0].desired = "New branch";
    ASSERT_TRUE(submit_browser_intent(state, std::move(intent), 13, error)) << error;
    (void)take();
    ASSERT_EQ(state.pending->discards.size(), 1u);
    EXPECT_EQ(state.pending->discards[0].operation, 9);
    EXPECT_EQ(state.history.size(), 1u);
    const WorkspaceOutcomeReply committed{state.pending_key, {WorkspaceOutcomeStatus::committed, 1}};
    ASSERT_TRUE(receive(committed));
    ASSERT_EQ(state.history.size(), 1u);
    EXPECT_EQ(state.history[0].reference.operation, 11);
}

TEST_F(BrowserAuthoringTest, ReceiptExpiryRemovesOnlyNamedHistoryReferences)
{
    ASSERT_NO_FATAL_FAILURE(open());
    state.next_sequence = 4;
    state.history = {{{7, 1}, 1, ObjectHistoryPhase::applied}, {{7, 2}, 2, ObjectHistoryPhase::applied}};
    auto capture = request_capture();
    ASSERT_TRUE(captured(capture));
    WorkspaceIntent intent;
    intent.assignments = capture.assignments;
    intent.assignments.localized[0].desired = "New value";
    ASSERT_TRUE(submit_browser_intent(state, std::move(intent), 13, error));
    (void)take();
    const WorkspaceOutcomeReply committed{state.pending_key, {WorkspaceOutcomeStatus::committed, 4, {}, {1}}};
    ASSERT_TRUE(receive(committed));
    ASSERT_EQ(state.history.size(), 2u);
    EXPECT_EQ(state.history[0].reference.operation, 2);
    EXPECT_EQ(state.history[1].reference.operation, 4);
}

TEST_F(BrowserAuthoringTest, ReconnectQueriesExactOldIntentBeforeAnotherEdit)
{
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_NO_FATAL_FAILURE(submit());
    const auto digest = state.pending_key.digest;
    ASSERT_NO_FATAL_FAILURE(resume());
    EXPECT_EQ(state.pending_key.digest, digest);
    EXPECT_EQ(state.world, 21u);
    EXPECT_EQ(state.pending->assignments.propsets.world, 11u);
    ASSERT_TRUE(receive(WorkspaceOutcomeReply{state.pending_key, {WorkspaceOutcomeStatus::committed, 1}})) << error;
    EXPECT_FALSE(state.pending);
    EXPECT_EQ(state.next_sequence, 2);
}

TEST_F(BrowserAuthoringTest, ProvenNotCommittedRequiresNewCaptureWithoutConsumingSequence)
{
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_NO_FATAL_FAILURE(submit());
    ASSERT_NO_FATAL_FAILURE(resume());
    ASSERT_TRUE(receive(WorkspaceOutcomeReply{state.pending_key, {WorkspaceOutcomeStatus::not_committed, 0}})) << error;
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::ready);
    EXPECT_EQ(state.next_sequence, 1);
    EXPECT_FALSE(state.pending);
    EXPECT_FALSE(state.captured);
    EXPECT_FALSE(state.acknowledgment);
    EXPECT_TRUE(state.outgoing.empty());
    EXPECT_FALSE(state.diagnostic.empty());
}

TEST_F(BrowserAuthoringTest, DirectNotCommittedKeepsConnectionSequenceAndReason)
{
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_NO_FATAL_FAILURE(submit());
    WorkspaceOutcomeReply reply{state.pending_key, {WorkspaceOutcomeStatus::not_committed, 0}};
    reply.outcome.diagnostic = "Source changed on disk";
    ASSERT_TRUE(receive(reply)) << error;
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::ready);
    EXPECT_EQ(state.next_sequence, 1);
    EXPECT_FALSE(state.pending);
    EXPECT_FALSE(state.acknowledgment);
    EXPECT_EQ(state.diagnostic, reply.outcome.diagnostic);
}

TEST_F(BrowserAuthoringTest, ExpiredAndUnknownOutcomesRetainAmbiguousIntent)
{
    for (const auto status : {WorkspaceOutcomeStatus::expired, WorkspaceOutcomeStatus::unknown}) {
        state = {};
        context.world = 11;
        ASSERT_NO_FATAL_FAILURE(open());
        ASSERT_NO_FATAL_FAILURE(submit());
        const auto digest = state.pending_key.digest;
        ASSERT_TRUE(receive(WorkspaceOutcomeReply{state.pending_key, {status, 0}})) << error;
        EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
        ASSERT_TRUE(state.pending);
        EXPECT_EQ(browser_authoring_notice(state), state.diagnostic);
        EXPECT_NE(browser_authoring_notice(state).find("unknown or expired"), std::string_view::npos);
        EXPECT_EQ(state.pending_key.digest, digest);
        EXPECT_EQ(state.next_sequence, 1);
        EXPECT_TRUE(state.outgoing.empty());
    }
}

TEST_F(BrowserAuthoringTest, ChangedStoreAndMismatchedOutcomeNeverDiscardPendingIntent)
{
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_NO_FATAL_FAILURE(submit());
    auto key = state.pending_key;
    key.digest[0] = key.digest[0] == 'a' ? 'b' : 'a';
    EXPECT_FALSE(receive(WorkspaceOutcomeReply{key, {WorkspaceOutcomeStatus::committed, 1}}));
    ASSERT_TRUE(state.pending);
    suspend_browser_authoring(state);
    ASSERT_TRUE(begin_browser_authoring(state, 11, 13, 20, error));
    take();
    auto changed = context;
    changed.store_token = std::string(64, 'd');
    EXPECT_FALSE(receive(WorkspaceReady{changed, true, 0, 0, 0, 1}));
    EXPECT_TRUE(state.pending);
    EXPECT_EQ(state.context.store_token, context.store_token);
}

TEST_F(BrowserAuthoringTest, CaptureCorrelationAndSelectionsCannotReplaceAnotherField)
{
    for (int mode = 0; mode < 4; ++mode) {
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        auto reply = request_capture();
        if (mode == 0) { ++reply.request; }
        if (mode == 1) { ++reply.assignments.propsets.generation; }
        if (mode == 2) { reply.assignments.localized[0].target.owner.id = ObjectID{5678}; }
        if (mode == 3) { reply.assignments.localized[0].target.translation = 2; }
        EXPECT_FALSE(captured(reply)) << mode;
        EXPECT_FALSE(state.captured);
        EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
    }
}

TEST_F(BrowserAuthoringTest, ReadOnlyHostDoesNotOpenAStreamAndDeniedCaptureIsNotAnEdit)
{
    ASSERT_TRUE(begin_browser_authoring(state, 11, 13, 1, error));
    take();
    ASSERT_TRUE(receive(WorkspaceReady{context, false, 0, 0, 0, 0}));
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
    EXPECT_EQ(state.stream, 0);
    EXPECT_TRUE(state.outgoing.empty());
    state = {};
    ASSERT_NO_FATAL_FAILURE(open());
    auto reply = request_capture();
    reply.status = WorkspaceCaptureStatus::denied;
    reply.assignments.localized.clear();
    ASSERT_TRUE(captured(reply)) << error;
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::ready);
    EXPECT_EQ(state.next_sequence, 1);
    EXPECT_FALSE(state.pending);
    EXPECT_FALSE(state.diagnostic.empty());
}

TEST_F(BrowserAuthoringTest, InvalidSelectionsAndConcurrentEditsPreserveCurrentWork)
{
    ASSERT_NO_FATAL_FAILURE(open());
    WorkspaceCaptureQuery bad;
    EXPECT_FALSE(request_browser_capture(state, bad, 10, error));
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::ready);
    EXPECT_TRUE(state.outgoing.empty());
    ASSERT_NO_FATAL_FAILURE(submit());
    const auto digest = state.pending_key.digest;
    EXPECT_FALSE(submit_browser_intent(state, *state.pending, 15, error));
    EXPECT_FALSE(request_browser_capture(state, bad, 15, error));
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::submitting);
    EXPECT_EQ(state.pending_key.digest, digest);
}
TEST_F(BrowserAuthoringTest, TypedReadinessRejectsUnsupportedVersionAndClientDirection)
{
    const WorkspaceReady ready{context, true, 0, 0, 0, 1};
    std::string bytes;
    ASSERT_TRUE(encode_workspace_readiness({&ready, 1}, {&bytes, 1}));
    nlohmann::json document;
    ASSERT_TRUE(nw::server::detail::read_json(bytes, document));
    WorkspaceServerMessage result;
    ASSERT_TRUE(decode_workspace_server_documents({&document, 1}, {&result, 1}));
    EXPECT_EQ(std::get<WorkspaceReady>(result).typed_version, 1u);
    document["typed_version"] = 2;
    EXPECT_FALSE(decode_workspace_server_documents({&document, 1}, {&result, 1}));
    document["typed_version"] = 1;
    document["can_edit"] = false;
    EXPECT_FALSE(decode_workspace_server_documents({&document, 1}, {&result, 1}));
    const WorkspaceStreamMessage open{WorkspaceStreamKind::open, context};
    ASSERT_TRUE(encode_workspace_streams({&open, 1}, {&bytes, 1}));
    ASSERT_TRUE(nw::server::detail::read_json(bytes, document));
    EXPECT_FALSE(decode_workspace_server_documents({&document, 1}, {&result, 1}));
}

TEST_F(BrowserAuthoringTest, TextEditorFencesPublicationAndSubmitsCapturedVersion)
{
    open();
    BrowserTextEditor editor;
    BrowserTextSelection selection{owner, "custom_title", 0, 10};
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 11, error));
    EXPECT_FALSE(editor.editable);
    take();
    WorkspaceCaptureReply reply{editor.request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.localized = {{{owner, 9, 0}, 7, true, true, "Before", "Before"}};
    ASSERT_TRUE(captured(reply));
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 12, error));
    ASSERT_TRUE(editor.editable);
    auto stale = selection;
    ++stale.publication;
    EXPECT_FALSE(submit_browser_text_editor(state, editor, stale, "Before", "After", 13, error));
    EXPECT_FALSE(submit_browser_text_editor(state, editor, selection, "Wrong", "After", 13, error));
    EXPECT_FALSE(state.pending);
    ASSERT_TRUE(submit_browser_text_editor(state, editor, selection, "Before", "", 13, error)) << error;
    EXPECT_FALSE(editor.editable);
    ASSERT_TRUE(state.pending);
    EXPECT_EQ(state.pending->assignments.localized[0].version, 7);
    EXPECT_TRUE(state.pending->assignments.localized[0].desired_present);
    EXPECT_TRUE(state.pending->assignments.localized[0].desired.empty());
    ASSERT_TRUE(advance_browser_text_editor(state, stale, editor, 14, error));
    EXPECT_FALSE(editor.editable);
    EXPECT_EQ(editor.request, 0);
}

TEST_F(BrowserAuthoringTest, TextEditorIgnoresOldSelectionAndDoesNotRetryDeniedCapture)
{
    open();
    BrowserTextEditor editor;
    BrowserTextSelection selection{owner, "custom_title", 0, 10};
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 11, error));
    const auto old_request = editor.request;
    take();
    ++selection.publication;
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 12, error));
    EXPECT_EQ(editor.request, 0);
    WorkspaceCaptureReply reply{old_request, WorkspaceCaptureStatus::denied, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    ASSERT_TRUE(captured(reply));
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 13, error));
    EXPECT_GT(editor.request, old_request);
    EXPECT_FALSE(editor.editable);
    take();
    reply.request = editor.request;
    ASSERT_TRUE(captured(reply));
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 14, error));
    EXPECT_FALSE(editor.editable);
    EXPECT_TRUE(state.outgoing.empty());
    EXPECT_EQ(editor.request, reply.request);
    ASSERT_TRUE(advance_browser_text_editor(state, std::nullopt, editor, 15, error));
    EXPECT_FALSE(editor.selection);
}

TEST_F(BrowserAuthoringTest, TextEditorReferenceClearAndDisabledSession)
{
    BrowserTextEditor editor;
    BrowserTextSelection selection{owner, "custom_title", UINT32_MAX, 10};
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 1, error));
    EXPECT_FALSE(editor.editable);
    EXPECT_TRUE(state.outgoing.empty());
    open();
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 11, error));
    take();
    WorkspaceCaptureReply reply{editor.request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.strrefs = {{{owner, 9}, 2, 42, 42}};
    ASSERT_TRUE(captured(reply));
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 12, error));
    ASSERT_TRUE(editor.editable);
    EXPECT_FALSE(submit_browser_text_editor(state, editor, selection, "41", "", 13, error));
    EXPECT_FALSE(submit_browser_text_editor(state, editor, selection, "42", "invalid", 13, error));
    ASSERT_TRUE(submit_browser_text_editor(state, editor, selection, "42", "", 13, error)) << error;
    EXPECT_EQ(state.pending->assignments.strrefs[0].desired, UINT32_MAX);
}

} // namespace

TEST_F(BrowserAuthoringTest, PlainStringEditorUsesCapturedVersionAndPublication)
{
    open();
    BrowserTextEditor editor;
    BrowserTextSelection selection{owner, "custom_tag", plain_text_selector, 10};
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 11, error));
    take();
    WorkspaceCaptureReply reply{editor.request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.strings = {{{owner, 9}, 7, "Before", "Before"}};
    ASSERT_TRUE(captured(reply));
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 12, error));
    ASSERT_TRUE(editor.editable);
    auto stale = selection;
    ++stale.publication;
    EXPECT_FALSE(submit_browser_text_editor(state, editor, stale, "Before", "After", 13, error));
    EXPECT_FALSE(submit_browser_text_editor(state, editor, selection, "Wrong", "After", 13, error));
    EXPECT_FALSE(state.pending);
    ASSERT_TRUE(submit_browser_text_editor(state, editor, selection, "Before", "", 13, error)) << error;
    ASSERT_TRUE(state.pending);
    ASSERT_EQ(state.pending->assignments.strings.size(), 1u);
    EXPECT_EQ(state.pending->assignments.strings[0].version, 7u);
    EXPECT_TRUE(state.pending->assignments.strings[0].desired.empty());
    EXPECT_TRUE(state.pending->assignments.localized.empty());
    EXPECT_FALSE(editor.editable);
}

TEST_F(BrowserAuthoringTest, PlainStringCaptureRejectsWrongPartition)
{
    open();
    BrowserTextEditor editor;
    BrowserTextSelection selection{owner, "custom_tag", plain_text_selector, 10};
    ASSERT_TRUE(advance_browser_text_editor(state, selection, editor, 11, error));
    take();
    WorkspaceCaptureReply reply{editor.request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.localized = {{{owner, 9, 0}, 7, true, true, "Before", "Before"}};
    EXPECT_FALSE(captured(reply));
    EXPECT_FALSE(editor.editable);
    EXPECT_FALSE(state.pending);
}

TEST_F(BrowserAuthoringTest, PlainStringGestureCapturesSubmitsAndDropsStaleDraft)
{
    open();
    state.string_edit = BrowserStringEdit{owner, "notes", "Old", "New\nline", 10, 0};
    ASSERT_TRUE(advance_browser_string_edit(state, false, 11, error));
    EXPECT_FALSE(state.string_edit);
    state.string_edit = BrowserStringEdit{owner, "notes", "Old", "New\nline", 10, 0};
    ASSERT_TRUE(advance_browser_string_edit(state, true, 12, error));
    const auto request = state.string_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.strings = {{{owner, 9}, 7, "Old", "Old"}};
    ASSERT_TRUE(captured(reply));
    ASSERT_TRUE(advance_browser_string_edit(state, true, 13, error)) << error;
    EXPECT_FALSE(state.string_edit);
    ASSERT_TRUE(state.pending);
    EXPECT_EQ(state.pending->assignments.strings[0].desired, "New\nline");
    EXPECT_EQ(state.pending->assignments.strings[0].version, 7u);
}

TEST_F(BrowserAuthoringTest, SpatialGestureUsesCapturedVersionsAndRetainsSubmittedIntentOnDisconnect)
{
    open();
    const ObjectSpatialTarget target{owner, ObjectSpatialField::position};
    state.spatial_edit = BrowserSpatialEdit{{}, 10, 0, {{target, glm::vec3{0.0f}, {-0.0f, 0.0f, 0.0f}}}};
    ASSERT_TRUE(advance_browser_spatial_edit(state, true, 11, error)) << error;
    ASSERT_TRUE(state.capture);
    ASSERT_EQ(state.capture->spatial.size(), 1u);
    EXPECT_EQ(state.capture->spatial[0], target);
    const auto request = state.spatial_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.spatial = {{target, 7, glm::vec3{0.0f}, glm::vec3{0.0f}}};
    ASSERT_TRUE(captured(reply)) << error;
    state.history = {{{7, 1}, 2, ObjectHistoryPhase::undone}};
    state.next_sequence = 3;
    ASSERT_TRUE(advance_browser_spatial_edit(state, true, 13, error)) << error;
    EXPECT_FALSE(state.spatial_edit);
    ASSERT_TRUE(state.pending);
    ASSERT_EQ(state.pending->assignments.spatial.size(), 1u);
    EXPECT_EQ(state.pending->assignments.spatial[0].version, 7u);
    EXPECT_EQ(state.pending->assignments.spatial[0].desired, (glm::vec3{-0.0f, 0.0f, 0.0f}));
    EXPECT_EQ(std::bit_cast<uint32_t>(state.pending->assignments.spatial[0].desired.x), 0x80000000u);
    ASSERT_EQ(state.pending->discards.size(), 1u);
    EXPECT_EQ(state.pending->discards[0].operation, 1);
    const auto identity = state.pending_key.digest;
    suspend_browser_authoring(state);
    ASSERT_TRUE(state.pending);
    EXPECT_EQ(state.pending_key.digest, identity);
    EXPECT_FALSE(state.spatial_edit);
}

TEST_F(BrowserAuthoringTest, SpatialGestureDropsStaleDraftAndRejectsChangedBaseline)
{
    open();
    const ObjectSpatialTarget target{owner, ObjectSpatialField::position};
    const BrowserSpatialEdit gesture{{}, 10, 0, {{target, glm::vec3{0.0f}, glm::vec3{2.0f}}}};
    state.spatial_edit = gesture;
    ASSERT_TRUE(advance_browser_spatial_edit(state, false, 11, error));
    EXPECT_FALSE(state.spatial_edit);
    EXPECT_TRUE(state.outgoing.empty());
    state.spatial_edit = gesture;
    ASSERT_TRUE(advance_browser_spatial_edit(state, true, 12, error));
    const auto request = state.spatial_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.spatial = {{target, 8, glm::vec3{1.0f}, glm::vec3{1.0f}}};
    ASSERT_TRUE(captured(reply));
    EXPECT_FALSE(advance_browser_spatial_edit(state, true, 13, error));
    EXPECT_FALSE(state.pending);
    EXPECT_FALSE(state.spatial_edit);
    EXPECT_TRUE(state.outgoing.empty());
    state.spatial_edit = gesture;
    suspend_browser_authoring(state);
    EXPECT_FALSE(state.spatial_edit);
}

TEST_F(BrowserAuthoringTest, SpatialCaptureRejectsUnrequestedOrDifferentSlots)
{
    open();
    const ObjectSpatialTarget target{owner, ObjectSpatialField::position};
    state.spatial_edit = BrowserSpatialEdit{{}, 10, 0, {{target, glm::vec3{0.0f}, glm::vec3{2.0f}}}};
    ASSERT_TRUE(advance_browser_spatial_edit(state, true, 11, error));
    const auto request = state.spatial_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.spatial = {{{owner, ObjectSpatialField::orientation}, 1, glm::vec3{0.0f}, glm::vec3{0.0f}}};
    EXPECT_FALSE(captured(reply));
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
    EXPECT_FALSE(state.pending);
}

TEST_F(BrowserAuthoringTest, SpatialOrientationAndScalePreserveIndependentCapturedVersions)
{
    open();
    const ObjectSpatialTarget orientation{owner, ObjectSpatialField::orientation};
    const ObjectSpatialTarget scale{owner, ObjectSpatialField::scale};
    state.spatial_edit = BrowserSpatialEdit{{}, 10, 0,
        {{orientation, {1, 0, 0}, {0, 1, 0}}, {scale, {1, 2, 3}, {2, 4, 6}}}};
    ASSERT_TRUE(advance_browser_spatial_edit(state, true, 11, error)) << error;
    const auto request = state.spatial_edit->request;
    ASSERT_EQ(state.capture->spatial, (std::vector<ObjectSpatialTarget>{orientation, scale}));
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.spatial = {{orientation, 3, {1, 0, 0}, {1, 0, 0}}, {scale, 9, {1, 2, 3}, {1, 2, 3}}};
    ASSERT_TRUE(captured(reply)) << error;
    ASSERT_TRUE(advance_browser_spatial_edit(state, true, 12, error)) << error;
    ASSERT_TRUE(state.pending);
    ASSERT_EQ(state.pending->assignments.spatial.size(), 2u);
    EXPECT_EQ(state.pending->assignments.spatial[0].target, orientation);
    EXPECT_EQ(state.pending->assignments.spatial[0].version, 3u);
    EXPECT_EQ(state.pending->assignments.spatial[0].desired, (glm::vec3{0, 1, 0}));
    EXPECT_EQ(state.pending->assignments.spatial[1].target, scale);
    EXPECT_EQ(state.pending->assignments.spatial[1].version, 9u);
    EXPECT_EQ(state.pending->assignments.spatial[1].desired, (glm::vec3{2, 4, 6}));
}

TEST_F(BrowserAuthoringTest, SpatialDraftRefinementKeepsCaptureBaselineAndSubmittedRetryIdentity)
{
    open();
    const ObjectSpatialTarget target{owner, ObjectSpatialField::scale};
    state.spatial_edit = BrowserSpatialEdit{{}, 10, 0, {{target, {1, 2, 3}, {2, 4, 6}}}};
    ASSERT_TRUE(advance_browser_spatial_edit(state, true, 11, error));
    const auto request = state.spatial_edit->request;
    const auto query = take();
    state.spatial_edit->rows[0].desired = {4, 8, 12};
    EXPECT_EQ(state.spatial_edit->request, request);
    EXPECT_EQ(state.spatial_edit->rows[0].expected, (glm::vec3{1, 2, 3}));
    EXPECT_TRUE(state.outgoing.empty());
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.spatial = {{target, 5, {1, 2, 3}, {1, 2, 3}}};
    ASSERT_TRUE(captured(reply)) << error;
    ASSERT_TRUE(advance_browser_spatial_edit(state, true, 12, error));
    ASSERT_TRUE(state.pending);
    EXPECT_FALSE(state.spatial_edit);
    const auto& committed = state.pending->assignments.spatial[0];
    EXPECT_EQ(committed.version, 5u);
    EXPECT_EQ(committed.expected, (glm::vec3{1, 2, 3}));
    EXPECT_EQ(committed.desired, (glm::vec3{4, 8, 12}));
    const auto digest = state.pending_key.digest;
    const auto wire = take();
    ASSERT_FALSE(query.empty());
    ASSERT_FALSE(wire.empty());
    suspend_browser_authoring(state);
    ASSERT_TRUE(state.pending);
    EXPECT_EQ(state.pending_key.digest, digest);
    EXPECT_EQ(state.pending->assignments.spatial[0].desired, (glm::vec3{4, 8, 12}));
}

TEST_F(BrowserAuthoringTest, SpawnCaptureRequiresExactRequestedOwners)
{
    for (int mode = 0; mode < 3; ++mode) {
        state = {};
        open();
        WorkspaceCaptureQuery query;
        query.spawns = {owner};
        ASSERT_TRUE(request_browser_capture(state, query, 11, error)) << error;
        take();
        WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = 11;
        reply.assignments.propsets.generation = 13;
        reply.assignments.spawns = {{owner, 1, {}, {}}};
        const ObjectHandle different{ObjectID{5678}, ObjectType::item, 3};
        if (mode == 1) { reply.assignments.spawns[0].target = different; }
        if (mode == 2) { reply.assignments.spawns.push_back({different, 1, {}, {}}); }
        EXPECT_EQ(captured(reply), mode == 0) << error;
        if (mode == 0) {
            ASSERT_TRUE(state.captured);
            EXPECT_EQ(state.captured->assignments.spawns[0].target, owner);
        } else {
            EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
            EXPECT_FALSE(state.captured);
        }
    }
}

TEST_F(BrowserAuthoringTest, SpawnDraftUsesCapturedVersionAndRejectsStaleBaseline)
{
    for (int mode = 0; mode < 5; ++mode) {
        state = {};
        open();
        BrowserSpatialEdit edit;
        edit.spawns = {{owner, {{{-0.0f, 2, 3}, 0.5f}}, {{{4, 5, 6}, 1.5f}}}};
        if (mode == 3) { edit.spawns[0].expected.clear(); } // First point insertion.
        if (mode == 4) { edit.spawns[0].desired.clear(); }  // Last point removal.
        state.spatial_edit = edit;
        ASSERT_TRUE(advance_browser_spatial_edit(state, mode != 2, 11, error));
        if (mode == 2) {
            EXPECT_FALSE(state.spatial_edit);
            EXPECT_TRUE(state.outgoing.empty());
            continue;
        }
        ASSERT_TRUE(state.capture);
        EXPECT_EQ(state.capture->spawns, std::vector<ObjectHandle>{owner});
        const auto request = state.capture->request;
        if (mode == 0) {
            // A second wheel step refines only the unsent desired value.
            edit.spawns[0].desired[0].orientation = 2.5f;
            state.spatial_edit->spawns[0].desired = edit.spawns[0].desired;
            EXPECT_EQ(state.spatial_edit->request, request);
        }
        take();
        WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = 11;
        reply.assignments.propsets.generation = 13;
        reply.assignments.spawns = {{owner, 9, edit.spawns[0].expected, edit.spawns[0].expected}};
        if (mode == 1) {
            reply.assignments.spawns[0].expected[0].position.x = 0;
            reply.assignments.spawns[0].desired[0].position.x = 0;
        }
        ASSERT_TRUE(captured(reply)) << error;
        EXPECT_EQ(advance_browser_spatial_edit(state, true, 13, error), mode != 1);
        EXPECT_FALSE(state.spatial_edit);
        if (mode != 1) {
            const auto bytes = take();
            const std::string_view wire = bytes;
            WorkspaceIntent intent;
            ASSERT_TRUE(decode_workspace_intents({&wire, 1}, {&intent, 1}, error)) << error;
            ASSERT_EQ(intent.assignments.spawns.size(), 1u);
            EXPECT_EQ(intent.assignments.spawns[0].version, 9u);
            EXPECT_EQ(intent.assignments.spawns[0].desired, edit.spawns[0].desired);
            EXPECT_EQ(intent.assignments.spawns[0].expected, edit.spawns[0].expected);
            if (mode != 3) {
                EXPECT_EQ(std::bit_cast<uint32_t>(intent.assignments.spawns[0].expected[0].position.x), 0x80000000u);
            }
        } else {
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
        }
    }
}

TEST_F(BrowserAuthoringTest, SpawnChangesTrackHistoryAndDiscardRedoOnlyAfterCommit)
{
    for (int mode = 0; mode < 5; ++mode) {
        SCOPED_TRACE(mode);
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.history = {{{7, 9}, 10, ObjectHistoryPhase::undone}};
        state.next_sequence = 11;
        WorkspaceIntent intent;
        intent.assignments.propsets.world = 11;
        intent.assignments.propsets.generation = 13;
        intent.assignments.spawns = {{owner, 1, {{{-0.0f, 2, 3}, -0.0f}}, {{{-0.0f, 2, 3}, -0.0f}}}};
        auto& row = intent.assignments.spawns[0];
        if (mode == 1) { row.expected.clear(); }
        if (mode == 2) { row.desired.clear(); }
        if (mode == 3) { row.desired[0].position.x = 0.0f; }
        if (mode == 4) { row.desired[0].orientation = 0.0f; }
        ASSERT_TRUE(submit_browser_intent(state, std::move(intent), 13, error)) << error;
        EXPECT_EQ(state.pending->discards.size(), mode ? 1u : 0u);
        ASSERT_EQ(state.history.size(), 1u);
        EXPECT_EQ(state.history[0].reference.operation, 9u);
        (void)take();
        const WorkspaceOutcomeReply committed{state.pending_key, {WorkspaceOutcomeStatus::committed, mode ? 1u : 0u}};
        ASSERT_TRUE(receive(committed)) << error;
        ASSERT_EQ(state.history.size(), 1u);
        EXPECT_EQ(state.history[0].reference.operation, mode ? 11u : 9u);
        EXPECT_EQ(state.history[0].phase, mode ? ObjectHistoryPhase::applied : ObjectHistoryPhase::undone);
    }
}

TEST_F(BrowserAuthoringTest, SourceAndMembershipEditsTrackHistoryAndDiscardRedoOnlyAfterCommit)
{
    for (int mode = 0; mode < 8; ++mode) {
        const bool committed = mode & 1;
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.history = {{{7, 9}, 10, ObjectHistoryPhase::undone}};
        state.next_sequence = 11;
        WorkspaceIntent intent;
        intent.kind = mode < 2 ? WorkspaceIntentKind::remove_members
            : mode < 4         ? WorkspaceIntentKind::duplicate_members
            : mode < 6         ? WorkspaceIntentKind::place_members
                               : WorkspaceIntentKind::resource_records;
        intent.assignments.propsets = {11, 13};
        const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
        if (mode < 4) {
            intent.members = {{area, owner, 1, 0, std::string(64, 'a')}};
        } else if (mode < 6) {
            intent.drop = {19, area, {WorkspacePlacementPose{}}};
        } else {
            intent.resource_records = {{{owner, 1, 1}, 1, "append_source", 0, 1}};
            intent.resources = {{"source", uint32_t(ResourceType::utc)}};
        }
        ASSERT_TRUE(submit_browser_intent(state, std::move(intent), 13, error)) << error;
        ASSERT_EQ(state.pending->discards.size(), 1u);
        EXPECT_EQ(state.pending->discards[0], state.history[0].reference);
        EXPECT_EQ(state.history[0].phase, ObjectHistoryPhase::undone);
        const auto bytes = take();
        const std::string_view wire = bytes;
        WorkspaceIntent decoded;
        ASSERT_TRUE(decode_workspace_intents({&wire, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(decoded.kind, state.pending->kind);
        EXPECT_EQ(decoded.drop, state.pending->drop);
        EXPECT_EQ(decoded.resource_records, state.pending->resource_records);
        EXPECT_EQ(decoded.resources, state.pending->resources);
        EXPECT_EQ(decoded.discards, state.pending->discards);
        const WorkspaceOutcomeReply reply{state.pending_key,
            {committed ? WorkspaceOutcomeStatus::committed : WorkspaceOutcomeStatus::rejected, committed ? 1u : 0u}};
        ASSERT_TRUE(receive(reply)) << error;
        ASSERT_EQ(state.history.size(), 1u);
        EXPECT_EQ(state.history[0].reference.operation, committed ? 11u : 9u);
        EXPECT_EQ(state.history[0].phase, committed ? ObjectHistoryPhase::applied : ObjectHistoryPhase::undone);
    }
}

TEST_F(BrowserAuthoringTest, InvalidPlacementDropPreservesRedoAndSubmissionState)
{
    ASSERT_NO_FATAL_FAILURE(open());
    state.history = {{{7, 9}, 10, ObjectHistoryPhase::undone}};
    state.next_sequence = 11;
    WorkspaceIntent intent;
    intent.kind = WorkspaceIntentKind::place_members;
    intent.assignments.propsets = {11, 13};
    intent.drop = {19, ObjectHandle{ObjectID{100}, ObjectType::area, 1}, {WorkspacePlacementPose{}}};
    intent.drop.poses[0].scale.x = 0.0f;
    EXPECT_FALSE(submit_browser_intent(state, std::move(intent), 13, error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(state.pending);
    EXPECT_TRUE(state.outgoing.empty());
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::ready);
    EXPECT_EQ(state.next_sequence, 11);
    ASSERT_EQ(state.history.size(), 1u);
    EXPECT_EQ(state.history[0].reference.operation, 9u);
    EXPECT_EQ(state.history[0].phase, ObjectHistoryPhase::undone);
}

TEST_F(BrowserAuthoringTest, MemberGestureCapturesOnceAndDropsUnsentStaleDeniedOrDisconnectedTargets)
{
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    for (int variant = 0; variant < 12; ++variant) {
        const int mode = variant % 6;
        const bool duplicate = variant >= 6;
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.member_edit = BrowserMemberEdit{9, 0, {{area, owner}}, duplicate};
        if (mode == 5) {
            state.phase = BrowserAuthoringPhase::failed;
            state.diagnostic = "Connection protocol failed";
            EXPECT_FALSE(advance_browser_member_edits(state, true, 11, error));
            EXPECT_EQ(error, state.diagnostic);
            EXPECT_FALSE(state.member_edit);
            continue;
        }
        ASSERT_TRUE(advance_browser_member_edits(state, mode != 1, 11, error)) << error;
        if (mode == 1) {
            EXPECT_FALSE(state.member_edit);
            EXPECT_TRUE(state.outgoing.empty());
            continue;
        }
        ASSERT_TRUE(state.capture);
        const auto request = state.capture->request;
        (void)take();
        ASSERT_TRUE(advance_browser_member_edits(state, true, 12, error)) << error;
        EXPECT_TRUE(state.outgoing.empty()); // No duplicate request while capturing.
        if (mode == 2) {
            suspend_browser_authoring(state);
            EXPECT_FALSE(state.member_edit);
            EXPECT_FALSE(state.pending);
            continue;
        }
        WorkspaceCaptureReply reply{request, mode == 3 ? WorkspaceCaptureStatus::denied : WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets = {11, 13};
        if (mode != 3) { reply.removals = {{area, owner, 1, 0, std::string(64, 'a')}}; }
        ASSERT_TRUE(captured(reply)) << error;
        EXPECT_EQ(advance_browser_member_edits(state, mode != 4, 13, error), mode != 3) << error;
        EXPECT_FALSE(state.member_edit);
        if (mode == 0) {
            ASSERT_TRUE(state.pending);
            EXPECT_EQ(state.pending->kind, duplicate ? WorkspaceIntentKind::duplicate_members : WorkspaceIntentKind::remove_members);
            EXPECT_EQ(state.pending->members, reply.removals);
        } else {
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
        }
    }
}

TEST_F(BrowserAuthoringTest, DuplicateGesturePreservesSelectionOrderAndRejectsForeignCapture)
{
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    const ObjectHandle other{ObjectID{2000}, owner.type, 1};
    for (bool foreign : {false, true}) {
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.member_edit = BrowserMemberEdit{9, 0, {{area, other}, {area, owner}}, true};
        ASSERT_TRUE(advance_browser_member_edits(state, true, 11, error)) << error;
        ASSERT_TRUE(state.capture);
        const auto query = *state.capture;
        (void)take();
        WorkspaceCaptureReply reply{query.request, WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets = {11, 13};
        for (const auto& target : query.removals) {
            reply.removals.push_back({area, target.object, 1, 0, std::string(64, 'a')});
        }
        if (foreign) { reply.removals.back().object = ObjectHandle{ObjectID{2001}, owner.type, 1}; }
        ASSERT_TRUE(captured(reply)) << error;
        EXPECT_EQ(advance_browser_member_edits(state, true, 13, error), !foreign) << error;
        ASSERT_EQ(state.pending.has_value(), !foreign);
        if (state.pending) {
            ASSERT_EQ(state.pending->members.size(), 2u);
            EXPECT_EQ(state.pending->members[0].object, other);
            EXPECT_EQ(state.pending->members[1].object, owner);
        }
    }
}

TEST_F(BrowserAuthoringTest, VariableCaptureRequiresExactRequestedSlots)
{
    for (int mode = 0; mode < 5; ++mode) {
        state = {};
        open();
        WorkspaceCaptureQuery query;
        query.variables = {{owner, "score", ScalarVariableType::integer}};
        ASSERT_TRUE(request_browser_capture(state, query, 11, error)) << error;
        take();
        WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = 11;
        reply.assignments.propsets.generation = 13;
        ScalarVariableAssignment values;
        values.expected.name = values.desired.name = "score";
        reply.assignments.variables = {{owner, 1, values}};
        const ObjectHandle different{ObjectID{5678}, ObjectType::item, 3};
        if (mode == 1) { reply.assignments.variables[0].owner = different; }
        if (mode == 2) { reply.assignments.variables.push_back({different, 1, values}); }
        if (mode == 3) {
            reply.assignments.variables[0].values.expected.name = "other";
            reply.assignments.variables[0].values.desired.name = "other";
        }
        if (mode == 4) {
            reply.assignments.variables[0].values.expected.type = ScalarVariableType::floating;
            reply.assignments.variables[0].values.desired.type = ScalarVariableType::floating;
        }
        EXPECT_EQ(captured(reply), mode == 0) << error;
        EXPECT_EQ(state.captured.has_value(), mode == 0);
    }
}

TEST_F(BrowserAuthoringTest, VariableChangesTrackHistoryIncludingPresenceAndSignedZero)
{
    for (int mode = 0; mode < 4; ++mode) {
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.history = {{{7, 9}, 10, ObjectHistoryPhase::undone}};
        state.next_sequence = 11;
        WorkspaceIntent intent;
        intent.assignments.propsets.world = 11;
        intent.assignments.propsets.generation = 13;
        ScalarVariableAssignment values;
        values.expected.name = values.desired.name = "value";
        values.expected.type = values.desired.type = ScalarVariableType::floating;
        values.expected_present = values.desired_present = true;
        if (mode == 1) { values.expected_present = false; }
        if (mode == 2) { values.desired_present = false; }
        if (mode == 3) { values.desired.floating = -0.0f; }
        intent.assignments.variables = {{owner, 1, values}};
        ASSERT_TRUE(submit_browser_intent(state, std::move(intent), 13, error)) << error;
        EXPECT_EQ(state.pending->discards.size(), mode ? 1u : 0u);
        ASSERT_EQ(state.history.size(), 1u);
        EXPECT_EQ(state.history[0].reference.operation, 9u);
        (void)take();
        const WorkspaceOutcomeReply committed{state.pending_key, {WorkspaceOutcomeStatus::committed, mode ? 1u : 0u}};
        ASSERT_TRUE(receive(committed)) << error;
        ASSERT_EQ(state.history.size(), 1u);
        EXPECT_EQ(state.history[0].reference.operation, mode ? 11u : 9u);
    }
}

TEST_F(BrowserAuthoringTest, VariableDraftCapturesVersionsAndRejectsChangedBaseline)
{
    for (int mode = 0; mode < 3; ++mode) {
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        ScalarVariableAssignment row;
        row.expected.name = row.desired.name = "score";
        row.expected_present = row.desired_present = true;
        row.expected.integer = 7;
        row.desired.integer = 8;
        state.variable_edit = BrowserVariableEdit{owner, 23, 0, {row}};
        ASSERT_TRUE(advance_browser_variable_edits(state, true, 11, error)) << error;
        ASSERT_TRUE(state.capture);
        EXPECT_EQ(state.capture->variables, (std::vector<ScalarVariableTarget>{{owner, "score", ScalarVariableType::integer}}));
        take();
        WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = 11;
        reply.assignments.propsets.generation = 13;
        row.desired = row.expected;
        if (mode == 1) { row.expected.integer = row.desired.integer = 9; }
        reply.assignments.variables = {{owner, 17, row}};
        ASSERT_TRUE(captured(reply)) << error;
        EXPECT_EQ(advance_browser_variable_edits(state, mode != 2, 13, error), mode != 1) << error;
        EXPECT_FALSE(state.variable_edit);
        if (mode == 0) {
            ASSERT_TRUE(state.pending);
            ASSERT_EQ(state.pending->assignments.variables.size(), 1u);
            EXPECT_EQ(state.pending->assignments.variables[0].version, 17u);
            EXPECT_EQ(state.pending->assignments.variables[0].values.expected.integer, 7);
            EXPECT_EQ(state.pending->assignments.variables[0].values.desired.integer, 8);
            const auto identity = state.pending_key.digest;
            suspend_browser_authoring(state);
            ASSERT_TRUE(state.pending);
            EXPECT_EQ(state.pending_key.digest, identity);
        } else {
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
        }
    }
}

TEST_F(BrowserAuthoringTest, VariableRenameDraftKeepsRemovalAndInsertionAtomic)
{
    ASSERT_NO_FATAL_FAILURE(open());
    ScalarVariableAssignment removed, inserted;
    removed.expected.name = removed.desired.name = "old";
    removed.expected_present = true;
    removed.expected.integer = 7;
    inserted.expected.name = inserted.desired.name = "new";
    inserted.desired_present = true;
    inserted.desired.integer = 7;
    state.variable_edit = BrowserVariableEdit{owner, 23, 0, {removed, inserted}};
    ASSERT_TRUE(advance_browser_variable_edits(state, true, 11, error)) << error;
    EXPECT_EQ(state.capture->variable_new_names, (std::vector<uint8_t>{0, 1}));
    take();
    WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    removed.desired = removed.expected;
    removed.desired_present = true;
    inserted.expected.name = "new_2";
    inserted.desired = inserted.expected;
    inserted.desired_present = false;
    reply.assignments.variables = {{owner, 8, removed}, {owner, 1, inserted}};
    ASSERT_TRUE(captured(reply)) << error;
    ASSERT_TRUE(advance_browser_variable_edits(state, true, 13, error)) << error;
    ASSERT_TRUE(state.pending);
    ASSERT_EQ(state.pending->assignments.variables.size(), 2u);
    EXPECT_FALSE(state.pending->assignments.variables[0].values.desired_present);
    EXPECT_TRUE(state.pending->assignments.variables[1].values.desired_present);
    EXPECT_EQ(state.pending->assignments.variables[1].values.desired.integer, 7);
    EXPECT_EQ(state.pending->assignments.variables[0].version, 8u);
    EXPECT_EQ(state.pending->assignments.variables[0].values.expected.name, "old");
    EXPECT_EQ(state.pending->assignments.variables[1].values.desired.name, "new_2");
}

TEST_F(BrowserAuthoringTest, QueuedDraftsCannotBeOvertakenByUndoOrRedo)
{
    for (int kind = 0; kind < 9; ++kind) {
        for (bool redo : {false, true}) {
            state = {};
            ASSERT_NO_FATAL_FAILURE(open());
            state.history = {{{7, 1}, 1, redo ? ObjectHistoryPhase::undone : ObjectHistoryPhase::applied}};
            state.next_sequence = 2;
            if (kind == 0) { state.integer_edit.emplace(); }
            if (kind == 1) { state.string_edit.emplace(); }
            if (kind == 2) { state.spatial_edit.emplace(); }
            if (kind == 3) { state.variable_edit.emplace(); }
            if (kind == 4) { state.placement_edit.emplace(); }
            if (kind == 5) { state.tile_edit.emplace(); }
            if (kind == 6) { state.member_edit.emplace(); }
            if (kind == 7) { state.array_edit.emplace(); }
            if (kind == 8) { state.record_edit.emplace(); }
            EXPECT_TRUE(browser_edits_pending(state));
            EXPECT_FALSE(submit_browser_history(state, redo, 11, error));
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
            EXPECT_EQ(state.next_sequence, 2);
            EXPECT_EQ(state.history.size(), 1u);
        }
    }
}

TEST_F(BrowserAuthoringTest, VariableCreationUsesResolvedNameAndCapturedVersion)
{
    ASSERT_NO_FATAL_FAILURE(open());
    ScalarVariableAssignment inserted;
    inserted.expected.name = inserted.desired.name = "score";
    inserted.desired_present = true;
    inserted.desired.integer = 7;
    state.variable_edit = BrowserVariableEdit{owner, 23, 0, {inserted}};
    ASSERT_TRUE(advance_browser_variable_edits(state, true, 11, error)) << error;
    ASSERT_TRUE(state.capture);
    EXPECT_EQ(state.capture->variable_new_names, (std::vector<uint8_t>{1}));
    take();
    WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    ScalarVariableAssignment absent;
    absent.expected.name = absent.desired.name = "score_3";
    reply.assignments.variables = {{owner, 9, absent}};
    ASSERT_TRUE(captured(reply)) << error;
    ASSERT_TRUE(advance_browser_variable_edits(state, true, 13, error)) << error;
    ASSERT_TRUE(state.pending);
    const auto& row = state.pending->assignments.variables.at(0);
    EXPECT_EQ(row.version, 9u);
    EXPECT_EQ(row.values.expected.name, "score_3");
    EXPECT_EQ(row.values.desired.name, "score_3");
    EXPECT_EQ(row.values.desired.integer, 7);
    EXPECT_FALSE(row.values.expected_present);
    EXPECT_TRUE(row.values.desired_present);
}

TEST_F(BrowserAuthoringTest, NewVariableCaptureRejectsNonCanonicalNamesAndOccupiedSlots)
{
    for (const auto name : {"score", "score_2", "score_12", "score_1", "score_02", "score_-2", "score_+2", "score_2x", "other_2", "score_999999999999999999999999999999"}) {
        for (bool present : {false, true}) {
            state = {};
            ASSERT_NO_FATAL_FAILURE(open());
            WorkspaceCaptureQuery query;
            query.variables = {{owner, "score", ScalarVariableType::integer}};
            query.variable_new_names = {1};
            ASSERT_TRUE(request_browser_capture(state, query, 11, error)) << error;
            take();
            WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
            reply.assignments.propsets.world = 11;
            reply.assignments.propsets.generation = 13;
            ScalarVariableAssignment values;
            values.expected.name = values.desired.name = name;
            values.expected_present = values.desired_present = present;
            reply.assignments.variables = {{owner, 1, values}};
            const bool allowed = !present && (std::string_view{name} == "score" || std::string_view{name} == "score_2" || std::string_view{name} == "score_12");
            EXPECT_EQ(captured(reply), allowed) << name << " present=" << present << " " << error;
            EXPECT_EQ(state.captured.has_value(), allowed);
        }
    }
}

TEST_F(BrowserAuthoringTest, ReceivedTileRowsMapExplicitProfileIdentitiesAndPreserveAtomicOutput)
{
    const ObjectHandle area{ObjectID{2000}, ObjectType::area, 1};
    AreaViewSnapshot source;
    source.context = {11, 1, 1};
    source.view.area = area;
    source.view.width = 2;
    source.view.height = 1;
    source.view.tileset = "test";
    source.view.tiles.resize(2);
    source.tile_generation = 13;
    source.tile_fields = {{"custom.Grid", "a", {0, 9}}, {"custom.Grid", "z", {0, 9}}};
    const std::array<smalls::TileFieldDefinition, 2> declarations{{{"custom.Grid", "z", AreaTileField::id, {}},
        {"custom.Grid", "a", AreaTileField::height, {}}}};
    AreaTileEditBatch edits{area, {{0, source.view.tiles[0], source.view.tiles[0]}, {1, source.view.tiles[1], source.view.tiles[1]}}};
    for (auto& row : edits.rows) {
        row.after.id = 2;
        row.after.height = 3;
    }
    BrowserTileEdit result;
    ASSERT_TRUE(build_browser_tile_edits(source, declarations, edits, 23, result, error)) << error;
    ASSERT_EQ(result.rows.size(), 4u);
    EXPECT_EQ(result.publication, 23u);
    EXPECT_EQ(result.rows[0].target, (TileFieldTarget{area, 0, 1}));
    EXPECT_EQ(result.rows[0].desired, 3);
    EXPECT_EQ(result.rows[1].target, (TileFieldTarget{area, 0, 2}));
    EXPECT_EQ(result.rows[1].desired, 2);
    EXPECT_EQ(result.rows[2].target, (TileFieldTarget{area, 1, 1}));
    EXPECT_EQ(source.view.tiles[0].height, 0);
    for (int mode = 0; mode < 8; ++mode) {
        SCOPED_TRACE(mode);
        auto bad = edits;
        auto definitions = declarations;
        if (mode == 0) { bad.rows[1].before.height = 1; }
        if (mode == 1) { bad.rows[1].after.height = 10; }
        if (mode == 2) { bad.rows[1].after.mainlight1 = 1; }
        if (mode == 3) { bad.rows[1].tile_index = 0; }
        if (mode == 4) { definitions[1].schema = "another.Grid"; }
        if (mode == 5) { definitions[1].storage = AreaTileField::id; }
        if (mode == 6) { definitions[1].domain = smalls::TileIntegerDomain{0, 2}; }
        if (mode == 7) { ++bad.area.version; }
        EXPECT_FALSE(build_browser_tile_edits(source, definitions, bad, 23, result, error));
        ASSERT_EQ(result.rows.size(), 4u);
        EXPECT_EQ(result.rows[3].desired, 2);
        EXPECT_EQ(result.publication, 23u);
    }
    for (auto& row : edits.rows) {
        row.after = row.before;
    }
    ASSERT_TRUE(build_browser_tile_edits(source, declarations, edits, 24, result, error));
    EXPECT_TRUE(result.rows.empty());
}

TEST_F(BrowserAuthoringTest, ReceivedTileRowsRespectAtomicFieldLimitWithoutSplitting)
{
    const ObjectHandle area{ObjectID{2000}, ObjectType::area, 1};
    AreaViewSnapshot source;
    source.context = {11, 1, 1};
    source.view.area = area;
    source.view.width = 1025;
    source.view.height = 1;
    source.view.tileset = "test";
    source.view.tiles.resize(1025);
    source.tile_generation = 13;
    source.tile_fields = {{"custom.Grid", "a", {0, 9}}, {"custom.Grid", "z", {0, 9}}};
    const std::array<smalls::TileFieldDefinition, 2> declarations{{{"custom.Grid", "z", AreaTileField::id, {}}, {"custom.Grid", "a", AreaTileField::height, {}}}};
    AreaTileEditBatch edits{area, {}};
    for (uint32_t i = 0; i < 1024; ++i) {
        auto next = source.view.tiles[i];
        next.id = next.height = 1;
        edits.rows.push_back({i, source.view.tiles[i], next});
    }
    BrowserTileEdit result;
    ASSERT_TRUE(build_browser_tile_edits(source, declarations, edits, 23, result, error)) << error;
    ASSERT_EQ(result.rows.size(), tile_assignment_fields_limit);
    auto extra = edits.rows.back();
    extra.tile_index = 1024;
    edits.rows.push_back(extra);
    EXPECT_FALSE(build_browser_tile_edits(source, declarations, edits, 24, result, error));
    EXPECT_EQ(result.rows.size(), tile_assignment_fields_limit);
    EXPECT_EQ(result.publication, 23u);
}

TEST_F(BrowserAuthoringTest, TileGesturesCaptureVersionsAndRejectChangedBaselinesAtomically)
{
    const ObjectHandle area{ObjectID{2000}, ObjectType::area, 1};
    for (int mode = 0; mode < 5; ++mode) {
        SCOPED_TRACE(mode);
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.tile_edit = BrowserTileEdit{23, 0, {{area, 2, 1, Resref{"test"}}},
            {{{area, 0, 2}, 3, 4}, {{area, 1, 2}, 5, 6}}};
        EXPECT_EQ(browser_authoring_notice(state), "Preparing edit...");
        ASSERT_TRUE(advance_browser_tile_edits(state, true, 11, error)) << error;
        ASSERT_TRUE(state.capture);
        EXPECT_EQ(state.capture->tile_grids, state.tile_edit->grids);
        ASSERT_EQ(state.capture->tiles.size(), 2u);
        take();
        WorkspaceCaptureReply reply{state.tile_edit->request,
            mode == 3 ? WorkspaceCaptureStatus::denied : WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = 11;
        reply.assignments.propsets.generation = 13;
        if (mode != 3) {
            reply.assignments.tiles = {11, 13, state.tile_edit->grids,
                {{{area, 0, 2}, 7, 3, 3}, {{area, 1, 2}, 11, mode == 2 ? 9 : 5, mode == 2 ? 9 : 5}}};
        }
        ASSERT_TRUE(captured(reply)) << error;
        if (mode == 4) {
            suspend_browser_authoring(state);
        } else {
            EXPECT_EQ(advance_browser_tile_edits(state, mode != 1, 13, error), mode < 2) << error;
        }
        EXPECT_FALSE(state.tile_edit);
        if (mode == 0) {
            ASSERT_TRUE(state.pending);
            ASSERT_EQ(state.pending->assignments.tiles.fields.size(), 2u);
            EXPECT_EQ(state.pending->assignments.tiles.fields[0].version, 7u);
            EXPECT_EQ(state.pending->assignments.tiles.fields[1].version, 11u);
            EXPECT_EQ(state.pending->assignments.tiles.fields[0].desired, 4);
            EXPECT_EQ(state.pending->assignments.tiles.fields[1].desired, 6);
            const auto identity = state.pending_key.digest;
            suspend_browser_authoring(state);
            ASSERT_TRUE(state.pending);
            EXPECT_EQ(state.pending_key.digest, identity);
        } else {
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
        }
    }
}

TEST_F(BrowserAuthoringTest, CoupledTileGesturesCaptureAndSubmitBothHalvesOrNeither)
{
    const ObjectHandle area{ObjectID{2000}, ObjectType::area, 1};
    for (int mode = 0; mode < 6; ++mode) {
        SCOPED_TRACE(mode);
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.tile_edit = BrowserTileEdit{23, 0, {{area, 2, 1, Resref{"test"}}},
            {{{area, 0, 2}, 3, 4}, {{area, 1, 2}, 5, 6}}};
        state.tile_edit->removals = {{area, owner}};
        EXPECT_EQ(browser_authoring_notice(state), "Preparing edit...");
        ASSERT_TRUE(advance_browser_tile_edits(state, true, 11, error)) << error;
        ASSERT_TRUE(state.capture);
        EXPECT_EQ(state.capture->tile_grids, state.tile_edit->grids);
        ASSERT_EQ(state.capture->tiles.size(), 2u);
        EXPECT_EQ(state.capture->removals, state.tile_edit->removals);
        take();
        WorkspaceCaptureReply reply{state.tile_edit->request,
            mode == 3 ? WorkspaceCaptureStatus::denied : WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = 11;
        reply.assignments.propsets.generation = 13;
        if (mode != 3) {
            reply.removals = {{area, owner, 3, 0, std::string(64, 'a')}};
            if (mode == 5) { reply.removals[0].object.id = ObjectID{9999}; }
            reply.assignments.tiles = {11, 13, state.tile_edit->grids,
                {{{area, 0, 2}, 7, 3, 3}, {{area, 1, 2}, 11, mode == 2 ? 9 : 5, mode == 2 ? 9 : 5}}};
        }
        ASSERT_TRUE(captured(reply)) << error;
        if (mode == 4) {
            suspend_browser_authoring(state);
        } else {
            EXPECT_EQ(advance_browser_tile_edits(state, mode != 1, 13, error), mode < 2) << error;
        }
        EXPECT_FALSE(state.tile_edit);
        if (mode == 0) {
            ASSERT_TRUE(state.pending);
            EXPECT_EQ(state.pending->kind, WorkspaceIntentKind::remove_members);
            EXPECT_EQ(state.pending->members, reply.removals);
            ASSERT_EQ(state.pending->assignments.tiles.fields.size(), 2u);
            EXPECT_EQ(state.pending->assignments.tiles.fields[0].version, 7u);
            EXPECT_EQ(state.pending->assignments.tiles.fields[1].version, 11u);
            EXPECT_EQ(state.pending->assignments.tiles.fields[0].desired, 4);
            EXPECT_EQ(state.pending->assignments.tiles.fields[1].desired, 6);
            const auto identity = state.pending_key.digest;
            suspend_browser_authoring(state);
            ASSERT_TRUE(state.pending);
            EXPECT_EQ(state.pending_key.digest, identity);
        } else {
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
        }
    }
}

TEST_F(BrowserAuthoringTest, InvalidTileGesturePublishesNoCapture)
{
    const ObjectHandle area{ObjectID{2000}, ObjectType::area, 1};
    for (int mode = 0; mode < 4; ++mode) {
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.tile_edit = BrowserTileEdit{23, 0, {{area, 1, 1, Resref{"test"}}}, {{{area, 0, 1}, 0, 1}}};
        if (mode == 0) { state.tile_edit->rows.clear(); }
        if (mode == 1) { state.tile_edit->rows.push_back(state.tile_edit->rows[0]); }
        if (mode == 2) { state.tile_edit->rows[0].target.tile = 1; }
        if (mode == 3) { state.tile_edit->grids[0].width = 0; }
        EXPECT_FALSE(advance_browser_tile_edits(state, true, 11, error));
        EXPECT_FALSE(state.tile_edit);
        EXPECT_FALSE(state.capture);
        EXPECT_FALSE(state.pending);
        EXPECT_TRUE(state.outgoing.empty());
    }
}

TEST_F(BrowserAuthoringTest, PlacementBatchUsesCapturedVersionsAndRetainsSubmittedIntent)
{
    open();
    const ObjectHandle first{ObjectID{2000}, ObjectType::item, 1};
    const ObjectHandle second{ObjectID{2001}, ObjectType::item, 1};
    state.placement_edit = BrowserPlacementEdit{23, 0, {{{owner, first}, {0, 0}, {1, 0}}, {{owner, second}, {1, 0}, {0, 0}}}};
    ASSERT_TRUE(advance_browser_placement_edits(state, true, 11, error)) << error;
    ASSERT_TRUE(state.capture);
    ASSERT_EQ(state.capture->placements.size(), 2u);
    const auto request = state.placement_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.placements = {{{owner, first}, 7, {0, 0}, {0, 0}}, {{owner, second}, 11, {1, 0}, {1, 0}}};
    ASSERT_TRUE(captured(reply)) << error;
    state.history = {{{7, 1}, 2, ObjectHistoryPhase::undone}};
    state.next_sequence = 3;
    ASSERT_TRUE(advance_browser_placement_edits(state, true, 13, error)) << error;
    EXPECT_FALSE(state.placement_edit);
    ASSERT_TRUE(state.pending);
    ASSERT_EQ(state.pending->assignments.placements.size(), 2u);
    EXPECT_EQ(state.pending->assignments.placements[0].version, 7u);
    EXPECT_EQ(state.pending->assignments.placements[1].version, 11u);
    EXPECT_EQ(state.pending->assignments.placements[0].desired, (InventoryPosition{1, 0}));
    EXPECT_EQ(state.pending->assignments.placements[1].desired, (InventoryPosition{0, 0}));
    ASSERT_EQ(state.pending->discards.size(), 1u);
    EXPECT_EQ(state.pending->discards[0].operation, 1);
    const auto identity = state.pending_key.digest;
    suspend_browser_authoring(state);
    ASSERT_TRUE(state.pending);
    EXPECT_EQ(state.pending_key.digest, identity);
    EXPECT_FALSE(state.placement_edit);
}

TEST_F(BrowserAuthoringTest, PlacementDraftCancelsOnStalePublicationChangedBaselineAndDenial)
{
    const ObjectHandle member{ObjectID{2000}, ObjectType::item, 1};
    for (int mode = 0; mode < 4; ++mode) {
        state = {};
        ASSERT_NO_FATAL_FAILURE(open());
        state.placement_edit = BrowserPlacementEdit{23, 0, {{{owner, member}, {0, 0}, {1, 0}}}};
        ASSERT_TRUE(advance_browser_placement_edits(state, true, 11, error)) << error;
        const auto request = state.placement_edit->request;
        take();
        WorkspaceCaptureReply reply{request, mode == 2 ? WorkspaceCaptureStatus::denied : WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = 11;
        reply.assignments.propsets.generation = 13;
        const InventoryPosition position{uint16_t(mode == 1 ? 2 : 0), 0};
        if (mode != 2) { reply.assignments.placements = {{{owner, member}, 7, position, position}}; }
        ASSERT_TRUE(captured(reply)) << error;
        if (mode == 3) {
            suspend_browser_authoring(state);
        } else {
            EXPECT_EQ(advance_browser_placement_edits(state, mode != 0, 13, error), mode == 0);
        }
        EXPECT_FALSE(state.placement_edit);
        EXPECT_FALSE(state.pending);
        EXPECT_TRUE(state.outgoing.empty());
    }
}

TEST_F(BrowserAuthoringTest, PlacementCaptureRejectsUnrequestedMember)
{
    open();
    const ObjectHandle member{ObjectID{2000}, ObjectType::item, 1};
    const ObjectHandle other{ObjectID{2001}, ObjectType::item, 1};
    state.placement_edit = BrowserPlacementEdit{23, 0, {{{owner, member}, {0, 0}, {1, 0}}}};
    ASSERT_TRUE(advance_browser_placement_edits(state, true, 11, error));
    const auto request = state.placement_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.placements = {{{owner, other}, 7, {0, 0}, {0, 0}}};
    EXPECT_FALSE(captured(reply));
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
    EXPECT_FALSE(state.pending);
    EXPECT_TRUE(state.outgoing.empty());
}

TEST_F(BrowserAuthoringTest, UnchangedPlacementDoesNotDiscardRedo)
{
    open();
    const ObjectHandle member{ObjectID{2000}, ObjectType::item, 1};
    state.placement_edit = BrowserPlacementEdit{23, 0, {{{owner, member}, {0, 0}, {0, 0}}}};
    ASSERT_TRUE(advance_browser_placement_edits(state, true, 11, error));
    const auto request = state.placement_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.placements = {{{owner, member}, 7, {0, 0}, {0, 0}}};
    ASSERT_TRUE(captured(reply));
    state.history = {{{7, 1}, 2, ObjectHistoryPhase::undone}};
    state.next_sequence = 3;
    ASSERT_TRUE(advance_browser_placement_edits(state, true, 13, error));
    ASSERT_TRUE(state.pending);
    EXPECT_TRUE(state.pending->discards.empty());
    EXPECT_EQ(state.history.size(), 1u);
}

TEST_F(BrowserAuthoringTest, TilePreviewTracksItsOwnSubmissionThroughOutcome)
{
    BrowserTilePreview preview{7, 8};
    state.phase = BrowserAuthoringPhase::ready;
    state.tile_edit = BrowserTileEdit{.publication = 7};
    ASSERT_TRUE(retain_browser_tile_preview(state, preview));
    state.tile_edit->request = 12;
    ASSERT_TRUE(retain_browser_tile_preview(state, preview));
    EXPECT_EQ(preview.capture, 12u);
    state.capture = WorkspaceCaptureQuery{.request = 12};
    state.tile_edit.reset();
    state.pending.emplace();
    state.pending->assignments.tiles.fields.resize(1);
    state.pending_key = {std::string(64, 'a'), 4, 5, std::string(64, 'b')};
    ASSERT_TRUE(retain_browser_tile_preview(state, preview));
    ASSERT_TRUE(preview.submitted);
    state.pending.reset();
    state.outcome = WorkspaceOutcomeReply{.request = state.pending_key};
    state.outcome->outcome.status = WorkspaceOutcomeStatus::committed;
    EXPECT_TRUE(retain_browser_tile_preview(state, preview));
    ++state.outcome->request.sequence;
    EXPECT_FALSE(retain_browser_tile_preview(state, preview));
    state.outcome->request = state.pending_key;
    state.outcome->outcome.status = WorkspaceOutcomeStatus::rejected;
    EXPECT_FALSE(retain_browser_tile_preview(state, preview));
    state.outcome->outcome.status = WorkspaceOutcomeStatus::committed;
    state.phase = BrowserAuthoringPhase::disconnected;
    EXPECT_FALSE(retain_browser_tile_preview(state, preview));
}

TEST_F(BrowserAuthoringTest, TilePreviewDropsFailedCaptureDespiteOlderCommittedOutcome)
{
    BrowserTilePreview preview{7, 8};
    state.phase = BrowserAuthoringPhase::ready;
    state.tile_edit = BrowserTileEdit{.publication = 7, .request = 12};
    ASSERT_TRUE(retain_browser_tile_preview(state, preview));
    state.tile_edit.reset();
    state.outcome.emplace();
    state.outcome->outcome.status = WorkspaceOutcomeStatus::committed;
    EXPECT_FALSE(retain_browser_tile_preview(state, preview));
    state.pending.emplace();
    state.pending->assignments.tiles.fields.resize(1);
    state.capture = WorkspaceCaptureQuery{.request = 13};
    EXPECT_FALSE(retain_browser_tile_preview(state, preview));
    state.tile_edit = BrowserTileEdit{.publication = 9};
    EXPECT_FALSE(retain_browser_tile_preview(state, preview));
}

TEST_F(BrowserAuthoringTest, DestructiveTileSelectionUsesReceivedHookOccupantsOnly)
{
    const ObjectHandle area{ObjectID{2000}, ObjectType::area, 1};
    const ObjectHandle first{ObjectID{2001}, ObjectType::door, 1};
    const ObjectHandle second{ObjectID{2002}, ObjectType::door, 1};
    Tileset tileset;
    tileset.tile_height = 5;
    tileset.tiles.resize(1);
    tileset.tiles[0].door_slots = {{.position = {0, 0, 0}, .type = 1}};
    AreaViewSnapshot source;
    source.view.area = area;
    source.view.width = 2;
    source.view.height = 1;
    source.view.tiles.resize(2);
    nw::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nw::build_area_door_hooks({area, 2, 1, source.view.tiles, &tileset, {}}, hooks, error)) << error;
    ASSERT_EQ(hooks.hooks.size(), 2u);
    source.view.objects = {{.object = first, .position = hooks.hooks[0].position}, {.object = second, .position = hooks.hooks[1].position}};
    const std::array<uint32_t, 1> targets{0};
    AreaTileEditBatch edits{area, {{0, source.view.tiles[0], {.id = -1}}, {1, source.view.tiles[1], {.id = -1}}}};
    std::vector<WorkspaceAreaMemberGrant> selected;
    ASSERT_TRUE(build_browser_tile_removals(source, tileset, targets, edits, selected, error)) << error;
    EXPECT_EQ(selected, (std::vector<WorkspaceAreaMemberGrant>{{area, first}}));
    // The second changed cell is a fitted neighbor, not an explicitly erased cell.
    ++edits.rows[1].before.height;
    EXPECT_FALSE(build_browser_tile_removals(source, tileset, targets, edits, selected, error));
    EXPECT_EQ(selected, (std::vector<WorkspaceAreaMemberGrant>{{area, first}}));
    --edits.rows[1].before.height;
    edits.rows[0].after = edits.rows[0].before;
    ASSERT_TRUE(build_browser_tile_removals(source, tileset, targets, edits, selected, error)) << error;
    EXPECT_TRUE(selected.empty());
    edits.rows[0].after.id = -1;
    source.view.objects[0].position.z += 0.1f;
    ASSERT_TRUE(build_browser_tile_removals(source, tileset, targets, edits, selected, error)) << error;
    EXPECT_TRUE(selected.empty());
    const std::array<uint32_t, 2> duplicate{0, 0};
    EXPECT_FALSE(build_browser_tile_removals(source, tileset, duplicate, edits, selected, error));
}

TEST_F(BrowserAuthoringTest, BlueprintPreviewCaptureCorrelatesAreaWithoutSubmittingAnEdit)
{
    open();
    const auto sequence = state.next_sequence;
    WorkspaceCaptureQuery query;
    query.preview_area = ObjectHandle{ObjectID{777}, ObjectType::area, 1};
    query.preview_sources = {{"blueprint", ResourceType::uti}};
    ASSERT_TRUE(request_browser_capture(state, query, 11, error)) << error;
    const auto bytes = take();
    const std::string_view wire = bytes;
    ASSERT_TRUE(decode_workspace_capture_queries({&wire, 1}, {&query, 1}, error)) << error;
    WorkspaceCaptureReply reply{query.request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = query.world;
    reply.assignments.propsets.generation = query.generation;
    reply.preview_area = query.preview_area;
    reply.preview_sequence = 0;
    ASSERT_TRUE(captured(reply)) << error;
    ASSERT_TRUE(state.captured);
    EXPECT_EQ(state.captured->preview_area, query.preview_area);
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::ready);
    EXPECT_EQ(state.next_sequence, sequence);
    EXPECT_FALSE(state.pending);
    EXPECT_TRUE(state.outgoing.empty());
}

TEST_F(BrowserAuthoringTest, BlueprintPreviewRejectsWrongDestinationAndReplyFamily)
{
    for (int mode = 0; mode < 3; ++mode) {
        state = {};
        open();
        WorkspaceCaptureQuery query;
        const ObjectHandle area{ObjectID{777}, ObjectType::area, 1};
        WorkspaceCaptureReply reply;
        if (mode == 2) {
            reply = request_capture();
            reply.assignments.localized.clear();
            reply.preview_area = area;
        } else {
            query.preview_area = area;
            query.preview_sources = {{"blueprint", ResourceType::uti}};
            ASSERT_TRUE(request_browser_capture(state, query, 11, error)) << error;
            take();
            reply.request = state.capture->request;
            reply.status = WorkspaceCaptureStatus::ready;
            reply.assignments.propsets.world = 11;
            reply.assignments.propsets.generation = 13;
            if (mode == 0) {
                reply.preview_area = ObjectHandle{ObjectID{778}, ObjectType::area, 1};
            } else {
                reply.assignments.localized = {{{owner, 9, 0}, 1, true, true, "Before", "Before"}};
            }
        }
        EXPECT_FALSE(captured(reply));
        EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
        EXPECT_FALSE(state.captured);
        EXPECT_FALSE(state.pending);
        EXPECT_TRUE(state.outgoing.empty());
    }
}

TEST_F(BrowserAuthoringTest, BlueprintPreviewDenialDoesNotPublishPreviewMetadata)
{
    open();
    WorkspaceCaptureQuery query;
    query.preview_area = ObjectHandle{ObjectID{777}, ObjectType::area, 1};
    query.preview_sources = {{"blueprint", ResourceType::uti}};
    ASSERT_TRUE(request_browser_capture(state, query, 11, error)) << error;
    take();
    WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::denied, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    ASSERT_TRUE(captured(reply)) << error;
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::ready);
    ASSERT_TRUE(state.captured);
    EXPECT_EQ(state.captured->preview_area, ObjectHandle{});
    EXPECT_FALSE(state.pending);
}

TEST_F(BrowserAuthoringTest, ArrayGestureCapturesVersionsAndDiscardsRedoOnlyWhenChanged)
{
    open();
    BrowserArrayEdit edit;
    edit.values.fields = {{{owner, 1, 2}, smalls::PropsetPrimitive::integer, 0, 0, 0, 3, 0}};
    edit.values.desired.integers = {5, 2, 5};
    state.array_edit = edit;
    ASSERT_TRUE(advance_browser_array_edits(state, true, 11, error)) << error;
    const auto request = state.array_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = reply.assignments.arrays.world = 11;
    reply.assignments.propsets.generation = reply.assignments.arrays.generation = 13;
    reply.assignments.arrays.fields = {{{owner, 1, 2}, smalls::PropsetPrimitive::integer, 0, 0, 0, 0, 7}};
    ASSERT_TRUE(captured(reply)) << error;
    state.history = {{{7, 1}, 2, ObjectHistoryPhase::undone}};
    state.next_sequence = 3;
    ASSERT_TRUE(advance_browser_array_edits(state, true, 13, error)) << error;
    ASSERT_TRUE(state.pending);
    EXPECT_FALSE(state.array_edit);
    EXPECT_EQ(state.pending->assignments.arrays.fields[0].version, 7u);
    EXPECT_EQ(state.pending->assignments.arrays.desired.integers, (std::vector<int32_t>{5, 2, 5}));
    EXPECT_EQ(state.pending->discards.size(), 1u);
    suspend_browser_authoring(state);
    EXPECT_TRUE(state.pending);
}

TEST_F(BrowserAuthoringTest, ArrayGestureRejectsDifferentCaptureAndCancelsStaleSelection)
{
    open();
    BrowserArrayEdit edit;
    edit.values.fields = {{{owner, 1, 2}, smalls::PropsetPrimitive::integer, 0, 0, 0, 0, 0}};
    state.array_edit = edit;
    ASSERT_TRUE(advance_browser_array_edits(state, false, 11, error));
    EXPECT_FALSE(state.array_edit);
    EXPECT_TRUE(state.outgoing.empty());
    state.array_edit = edit;
    ASSERT_TRUE(advance_browser_array_edits(state, true, 12, error));
    const auto request = state.array_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = reply.assignments.arrays.world = 11;
    reply.assignments.propsets.generation = reply.assignments.arrays.generation = 13;
    reply.assignments.arrays.fields = {{{owner, 1, 3}, smalls::PropsetPrimitive::integer, 0, 0, 0, 0, 1}};
    EXPECT_FALSE(captured(reply));
    EXPECT_FALSE(state.pending);
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
    suspend_browser_authoring(state);
    EXPECT_FALSE(state.array_edit);
}

TEST_F(BrowserAuthoringTest, ArrayGestureRejectsChangedExpectedValues)
{
    open();
    BrowserArrayEdit edit;
    edit.values.fields = {{{owner, 1, 2}, smalls::PropsetPrimitive::real, 0, 1, 0, 1, 0}};
    edit.values.expected.reals = {0.0f};
    edit.values.desired.reals = {1.0f};
    state.array_edit = edit;
    ASSERT_TRUE(advance_browser_array_edits(state, true, 11, error));
    const auto request = state.array_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = reply.assignments.arrays.world = 11;
    reply.assignments.propsets.generation = reply.assignments.arrays.generation = 13;
    reply.assignments.arrays.fields = edit.values.fields;
    reply.assignments.arrays.fields[0].version = 7;
    reply.assignments.arrays.expected.reals = reply.assignments.arrays.desired.reals = {-0.0f};
    ASSERT_TRUE(captured(reply)) << error;
    EXPECT_FALSE(advance_browser_array_edits(state, true, 13, error));
    EXPECT_FALSE(state.pending);
    EXPECT_FALSE(state.array_edit);
    EXPECT_TRUE(state.outgoing.empty());
}

TEST_F(BrowserAuthoringTest, ResourceArrayGesturesCompareDisplayedOrderBeforeSubmitting)
{
    for (int mode = 0; mode < 4; ++mode) {
        SCOPED_TRACE(mode);
        const bool changed = mode == 3;
        state = {};
        open();
        BrowserArrayEdit edit;
        edit.values.fields = {{{owner, 1, 2}, smalls::PropsetPrimitive::resref, 0, 3, 0, 2, 0}};
        edit.values.expected.resources = {"wind", "bell", "wind"};
        edit.values.desired.resources = {"bell", "wind"};
        if (mode == 1) { edit.values.desired.resources = {"bell", "wind", "wind"}; }
        if (mode == 2) { edit.values.desired.resources = edit.values.expected.resources; }
        edit.values.fields[0].after_count = uint32_t(edit.values.desired.resources.size());
        state.array_edit = edit;
        ASSERT_TRUE(advance_browser_array_edits(state, true, 11, error)) << error;
        WorkspaceCaptureReply reply{state.array_edit->request, WorkspaceCaptureStatus::ready, {}};
        take();
        reply.assignments.propsets.world = reply.assignments.arrays.world = 11;
        reply.assignments.propsets.generation = reply.assignments.arrays.generation = 13;
        reply.assignments.arrays.fields = edit.values.fields;
        reply.assignments.arrays.fields[0].after_count = 3;
        reply.assignments.arrays.fields[0].version = 7;
        reply.assignments.arrays.expected.resources = edit.values.expected.resources;
        if (changed) {
            std::swap(reply.assignments.arrays.expected.resources[0], reply.assignments.arrays.expected.resources[1]);
        }
        reply.assignments.arrays.desired.resources = reply.assignments.arrays.expected.resources;
        ASSERT_TRUE(captured(reply)) << error;
        state.history = {{{7, 1}, 2, ObjectHistoryPhase::undone}};
        state.next_sequence = 3;
        EXPECT_EQ(advance_browser_array_edits(state, true, 13, error), !changed) << error;
        EXPECT_FALSE(state.array_edit);
        if (changed) {
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
            EXPECT_NE(error.find("Collection changed on the server"), std::string::npos);
        } else {
            ASSERT_TRUE(state.pending);
            EXPECT_EQ(state.pending->assignments.arrays.fields[0].version, 7u);
            EXPECT_EQ(state.pending->assignments.arrays.expected.resources, edit.values.expected.resources);
            EXPECT_EQ(state.pending->assignments.arrays.desired.resources, edit.values.desired.resources);
            EXPECT_EQ(state.pending->discards.size(), mode == 2 ? 0u : 1u);
            EXPECT_FALSE(state.outgoing.empty());
        }
    }
}

TEST_F(BrowserAuthoringTest, RecordGestureUsesCapturedRevisionAndRetainsAmbiguousIntent)
{
    open();
    BrowserSession session;
    session.phase = BrowserPhase::ready;
    session.directory = "candidate-session";
    session.generation = 8;
    session.dependencies.world = 11;
    session.sequence = 3;
    BrowserViews views;
    views.world = 11;
    views.generation = 8;
    views.discovered = true;
    views.capabilities = view_read_capabilities_mask;
    views.last_request = views.last_subscription = 3;
    state.record_edit = record_gesture(owner);
    state.record_edit->candidate = BrowserRecordCandidate{session.directory, session.generation, 1, 2, 3, 0, 0, {{owner, 1, 2, {}}}};
    ASSERT_TRUE(advance_browser_record_candidates(session, views, state, true, 11, error)) << error;
    EXPECT_EQ(state.phase, BrowserAuthoringPhase::capturing);
    EXPECT_TRUE(views.outgoing.empty());
    const auto request = state.record_edit->request;
    take();
    WorkspaceCaptureReply reply{request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = reply.assignments.records.world = 11;
    reply.assignments.propsets.generation = reply.assignments.records.generation = 13;
    reply.assignments.records.fields = state.record_edit->values.fields;
    auto& row = reply.assignments.records.fields[0];
    row.desired = row.expected;
    row.version = 7;
    ASSERT_TRUE(captured(reply)) << error;
    PropsetManifest manifest{11, 13};
    manifest.schemas = {{"other.State", ObjectType::item, {{"a"}, {"entries"}}}};
    manifest.schemas[0].fields[0].types = {{PropsetTypeKind::primitive, "int"}};
    auto& field = manifest.schemas[0].fields[1];
    field.shape = smalls::PropsetFieldShape::record_array;
    field.extent = 0;
    field.total_limit = smalls::record_snapshot_rows_limit;
    field.record = 1;
    auto columns = row.expected.columns;
    for (auto& column : columns) {
        column.offset = 0;
    }
    manifest.record_schemas = {{"other.Entry", columns}};
    manifest.views = {{"candidate", {}, 0, {2, "other.Entry", columns, {}}}};
    ViewInterestMessage query{ViewInterestOp::open, {ViewKind::information_records, {11, 0, 0}}, 2,
        {ObjectID{1}, ObjectType::area, 2}};
    query.source_sequence = 3;
    query.propset_generation = 13;
    query.manifest_subscription = 1;
    query.catalogue_generation = 11;
    query.records = {{owner, 1, 2, {}}};
    InformationRecordsView candidates{{11, 2, 3}, query.area, 13, 1, 11,
        {{query.records[0], 1, {{{4}, {0.0f}, {1}, {"entry"}, {}}}}}};
    BrowserRecordEdit converted;
    ASSERT_TRUE(build_browser_record_candidates(reply, manifest, query, candidates, 41, converted, error)) << error;
    EXPECT_EQ(converted.publication, 41u);
    EXPECT_EQ(converted.request, request);
    EXPECT_EQ(converted.values.fields[0].expected, row.expected);
    EXPECT_EQ(converted.values.fields[0].desired.integers, std::vector<int32_t>{4});
    state.record_edit = converted;
    for (int mode = 0; mode < 5; ++mode) {
        auto invalid = candidates;
        auto stale = reply;
        if (mode == 0) { ++invalid.generation; }
        if (mode == 1) { invalid.results[0].pages[0].integers.clear(); }
        if (mode == 2) { ++stale.assignments.records.fields[0].target.owner.version; }
        if (mode == 3) { stale.assignments.records.fields[0].expected.columns[0].name = "wrong"; }
        if (mode == 4) { stale.assignments.records.fields[0].expected.integers.resize(smalls::propset_edit_elements_limit); }
        EXPECT_FALSE(build_browser_record_candidates(stale, manifest, query, invalid, 99, converted, error));
        EXPECT_EQ(converted.publication, 41u);
        EXPECT_EQ(converted.values, state.record_edit->values);
    }
    views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, {11, 1, 3}}, 1, query.area}};
    PropsetManifestView metadata{{11, 2, 1}, manifest};
    ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, metadata.context}, 2};
    accepted.propset_generation = manifest.generation;
    views.rows[12] = {.phase = BrowserViewPhase::live, .kind = ViewKind::propset_manifest, .request = 2, .accepted = accepted, .snapshot = metadata};
    RuleCatalogueManifestView rules{{11, 3, 1}, 11, {}};
    const ViewTransferKey rules_key{ViewKind::rule_catalogue_manifest, rules.context};
    ViewSnapshot rules_snapshot = rules;
    ASSERT_TRUE(install_rule_catalogue_manifests({&rules_key, 1}, {&rules_snapshot, 1}, {&views.rule_catalogues, 1}, error)) << error;
    accepted = {ViewInterestOp::accepted, rules_key, 3};
    accepted.catalogue_generation = rules.generation;
    views.rows[18] = {.phase = BrowserViewPhase::live, .kind = ViewKind::rule_catalogue_manifest, .request = 3, .accepted = accepted, .snapshot = rules_snapshot};
    state.record_edit->candidate = BrowserRecordCandidate{session.directory, session.generation, 1, 2, 3, 0, 0, query.records};
    state.record_edit->origin = BrowserRecordOrigin::spells;
    state.record_edit->publication_generation = 17;
    views.rows[2].phase = BrowserViewPhase::opening;
    ASSERT_TRUE(advance_browser_record_candidates(session, views, state, true, 13, error)) << error;
    EXPECT_EQ(state.record_edit->candidate->request, 0u);
    EXPECT_TRUE(views.outgoing.empty());
    views.rows[2] = {};
    ASSERT_TRUE(advance_browser_record_candidates(session, views, state, true, 13, error)) << error;
    ASSERT_TRUE(state.record_edit->candidate);
    const auto candidate_request = state.record_edit->candidate->request;
    ASSERT_GT(candidate_request, 3u);
    EXPECT_FALSE(state.pending);
    {
        auto cancelled = state;
        auto opening = views;
        ASSERT_TRUE(advance_browser_record_candidates(session, opening, cancelled, false, 14, error)) << error;
        EXPECT_FALSE(cancelled.record_edit);
        EXPECT_FALSE(cancelled.pending);
        EXPECT_TRUE(opening.rows[10].cancelled);
    }
    // Ordinary submission must neither discard nor submit an acquiring candidate.
    ASSERT_TRUE(advance_browser_record_edits(state, false, 13, error)) << error;
    ASSERT_TRUE(state.record_edit);
    views.outgoing.clear();
    auto& received = views.rows[10];
    ASSERT_EQ(received.request, candidate_request);
    auto response = candidates;
    response.context = {11, 4, 3};
    response.manifest_subscription = 2;
    received.phase = BrowserViewPhase::ready;
    received.accepted = {ViewInterestOp::accepted, {ViewKind::information_records, response.context}, candidate_request, query.area};
    received.accepted.propset_generation = 13;
    received.accepted.manifest_subscription = 2;
    received.accepted.catalogue_generation = 11;
    received.snapshot = response;
    {
        auto cancelled = state;
        auto blocked = views;
        blocked.outgoing.resize(blocked.rows.size());
        ASSERT_TRUE(advance_browser_record_candidates(session, blocked, cancelled, false, 14, error)) << error;
        ASSERT_TRUE(cancelled.record_edit);
        EXPECT_TRUE(cancelled.record_edit->candidate->cancelled);
        blocked.outgoing.clear();
        ASSERT_TRUE(advance_browser_record_candidates(session, blocked, cancelled, true, 15, error)) << error;
        EXPECT_FALSE(cancelled.record_edit);
        EXPECT_FALSE(cancelled.pending);
        EXPECT_EQ(blocked.rows[10].phase, BrowserViewPhase::closing);
    }
    {
        auto stale = state;
        auto replacement = session;
        replacement.directory = "replacement-session";
        auto untouched = views;
        ASSERT_TRUE(advance_browser_record_candidates(replacement, untouched, stale, true, 14, error)) << error;
        EXPECT_FALSE(stale.record_edit);
        EXPECT_TRUE(untouched.outgoing.empty());
        EXPECT_EQ(untouched.rows[10].phase, BrowserViewPhase::ready);
    }
    {
        auto expired = state;
        auto cleanup = views;
        EXPECT_FALSE(advance_browser_record_candidates(session, cleanup, expired, true, 13 + view_transfer_lease_ms, error));
        ASSERT_TRUE(expired.record_edit);
        EXPECT_TRUE(expired.record_edit->candidate->cancelled);
        ASSERT_TRUE(advance_browser_record_candidates(session, cleanup, expired, true, 14 + view_transfer_lease_ms, error)) << error;
        EXPECT_FALSE(expired.record_edit);
        EXPECT_FALSE(expired.pending);
    }
    {
        auto cancelled = state;
        auto failed_session = session;
        failed_session.phase = BrowserPhase::failed;
        auto cleanup = views;
        ASSERT_TRUE(advance_browser_record_candidates(failed_session, cleanup, cancelled, true, 14, error)) << error;
        EXPECT_FALSE(cancelled.record_edit);
        EXPECT_EQ(cleanup.rows[10].phase, BrowserViewPhase::closing);
    }
    views.outgoing.resize(views.rows.size());
    ASSERT_TRUE(advance_browser_record_candidates(session, views, state, true, 14, error)) << error;
    ASSERT_TRUE(state.record_edit->candidate);
    views.outgoing.clear();
    ASSERT_TRUE(advance_browser_record_candidates(session, views, state, true, 15, error)) << error;
    ASSERT_TRUE(state.record_edit);
    EXPECT_FALSE(state.record_edit->candidate);
    EXPECT_EQ(state.record_edit->origin, BrowserRecordOrigin::spells);
    EXPECT_EQ(state.record_edit->publication_generation, 17u);
    EXPECT_FALSE(state.pending);
    EXPECT_EQ(views.rows[10].phase, BrowserViewPhase::closing);
    EXPECT_EQ(state.record_edit->request, request);
    // Repack page-local columns across the 128-row page boundary.
    auto wide = reply;
    auto& expected = wide.assignments.records.fields[0].expected;
    expected.columns[0] = {"key", "int[2]", "int", smalls::DataValueType::integer, true, 2, 0};
    expected.integers.push_back(8);
    manifest.record_schemas[0].columns[0] = expected.columns[0];
    manifest.views[0].records.columns[0] = expected.columns[0];
    expected.columns.push_back({"second", "int", "int", smalls::DataValueType::integer, false, 1, 2});
    expected.integers.push_back(7);
    auto extra = expected.columns.back();
    extra.offset = 0;
    manifest.record_schemas[0].columns.push_back(extra);
    manifest.views[0].records.columns.push_back(extra);
    candidates.results[0].total = 129;
    candidates.results[0].pages.clear();
    for (uint32_t first = 0; first < 129; first += 128) {
        auto& page = candidates.results[0].pages.emplace_back();
        const auto count = std::min(128u, 129u - first);
        for (uint32_t i = 0; i < count; ++i) {
            page.integers.insert(page.integers.end(), {int32_t(first + i), -int32_t(first + i)});
        }
        for (uint32_t i = 0; i < count; ++i) {
            page.integers.push_back(1000 + int32_t(first + i));
        }
        page.reals.resize(count, 1.5f);
        page.booleans.resize(count, 1);
        page.strings.resize(count, "entry");
    }
    ASSERT_TRUE(build_browser_record_candidates(wide, manifest, query, candidates, 42, converted, error)) << error;
    EXPECT_EQ(converted.values.fields[0].desired.columns.back().offset, 258u);
    ASSERT_EQ(converted.values.fields[0].desired.integers.size(), 387u);
    for (int32_t i = 0; i < 129; ++i) {
        EXPECT_EQ(converted.values.fields[0].desired.integers[2 * i], i);
        EXPECT_EQ(converted.values.fields[0].desired.integers[2 * i + 1], -i);
        EXPECT_EQ(converted.values.fields[0].desired.integers[258 + i], 1000 + i);
    }
    const auto preserved = converted.values;
    manifest.schemas[0].fields[1].total_limit = 128;
    EXPECT_FALSE(build_browser_record_candidates(wide, manifest, query, candidates, 99, converted, error));
    EXPECT_EQ(converted.values, preserved);
    manifest.schemas[0].fields[1].total_limit = smalls::record_snapshot_rows_limit;
    auto batch = wide;
    auto late = candidates;
    auto batch_query = query;
    batch.assignments.records.fields.push_back(batch.assignments.records.fields[0]);
    ++batch.assignments.records.fields.back().target.owner.version;
    batch.assignments.records.fields.back().expected.schema = "wrong.Schema";
    late.results.push_back(late.results[0]);
    late.results.back().selection.owner = batch.assignments.records.fields.back().target.owner;
    batch_query.records.push_back(late.results.back().selection);
    EXPECT_FALSE(build_browser_record_candidates(batch, manifest, batch_query, late, 99, converted, error));
    EXPECT_EQ(converted.values, preserved);
    EXPECT_EQ(converted.publication, 42u);
    candidates.results[0].total = 0;
    candidates.results[0].pages = {{}};
    ASSERT_TRUE(build_browser_record_candidates(wide, manifest, query, candidates, 43, converted, error)) << error;
    EXPECT_EQ(converted.values.fields[0].desired.count, 0u);
    EXPECT_TRUE(converted.values.fields[0].desired.integers.empty());
    state.history = {{{7, 1}, 2, ObjectHistoryPhase::undone}};
    state.next_sequence = 3;
    ASSERT_TRUE(advance_browser_record_edits(state, true, 16, error)) << error;
    ASSERT_TRUE(state.pending);
    EXPECT_FALSE(state.record_edit);
    EXPECT_EQ(state.pending->assignments.records.fields[0].version, 7u);
    EXPECT_EQ(state.pending->assignments.records.fields[0].desired.integers, std::vector<int32_t>{4});
    EXPECT_EQ(state.pending->discards.size(), 1u);
    suspend_browser_authoring(state);
    EXPECT_TRUE(state.pending);
}

TEST_F(BrowserAuthoringTest, RecordCaptureRejectsWrongOrUnsolicitedTargets)
{
    for (int mode = 0; mode < 3; ++mode) {
        state = {};
        open();
        auto edit = record_gesture(owner);
        WorkspaceCaptureQuery query;
        query.texts = {{owner, "custom_title", 0}};
        if (mode != 2) { query.records = {edit.values.fields[0].target}; }
        ASSERT_TRUE(request_browser_capture(state, query, 11, error)) << error;
        take();
        WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = 11;
        reply.assignments.propsets.generation = 13;
        reply.assignments.localized = {{{owner, 9, 0}, 1, true, true, "Before", "Before"}};
        if (mode != 0) {
            reply.assignments.records = edit.values;
            reply.assignments.records.world = 11;
            reply.assignments.records.generation = 13;
            auto& row = reply.assignments.records.fields[0];
            row.desired = row.expected;
            if (mode == 1) { ++row.target.field; }
        }
        EXPECT_FALSE(captured(reply));
        EXPECT_EQ(state.phase, BrowserAuthoringPhase::failed);
        EXPECT_FALSE(state.captured);
        EXPECT_FALSE(state.pending);
    }
}

TEST_F(BrowserAuthoringTest, ResourceRecordGesturesCaptureRevisionsWithoutSendingClientValues)
{
    for (int mode = 0; mode < 4; ++mode) {
        SCOPED_TRACE(mode);
        state = {};
        open();
        auto baseline = record_gesture(owner).values;
        BrowserRecordEdit edit;
        edit.publication = 10;
        edit.origin = BrowserRecordOrigin::lists;
        edit.resources = BrowserRecordResources{
            {{baseline.fields[0].target, 999, "other_append", 0, 2}},
            {{"source", uint32_t(ResourceType::utc)}, {"source", uint32_t(ResourceType::utc)}}};
        EXPECT_TRUE(current_browser_record_edits(edit, owner, 10));
        EXPECT_FALSE(current_browser_record_edits(edit, owner, 11));
        state.record_edit = edit;
        ASSERT_TRUE(advance_browser_record_edits(state, true, 11, error)) << error;
        ASSERT_TRUE(state.capture);
        ASSERT_EQ(state.capture->records.size(), 1u);
        EXPECT_EQ(state.capture->records[0], baseline.fields[0].target);
        take();
        if (mode == 1) {
            ASSERT_TRUE(advance_browser_record_edits(state, false, 12, error));
            EXPECT_FALSE(state.record_edit);
        }
        WorkspaceCaptureReply reply{state.capture->request, mode == 2 ? WorkspaceCaptureStatus::denied : WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = 11;
        reply.assignments.propsets.generation = 13;
        if (mode != 2) {
            reply.assignments.records = baseline;
            reply.assignments.records.world = 11;
            reply.assignments.records.generation = 13;
            auto& row = reply.assignments.records.fields[0];
            row.version = 7;
            row.desired = row.expected;
        }
        ASSERT_TRUE(captured(reply)) << error;
        if (mode == 3) { state.record_edit->resources->fields[0].count = 3; }
        EXPECT_EQ(advance_browser_record_edits(state, true, 13, error), mode < 2) << error;
        EXPECT_FALSE(state.record_edit);
        if (mode) {
            EXPECT_FALSE(state.pending);
            EXPECT_TRUE(state.outgoing.empty());
            continue;
        }
        ASSERT_TRUE(state.pending);
        EXPECT_EQ(state.pending->kind, WorkspaceIntentKind::resource_records);
        EXPECT_TRUE(state.pending->assignments.records.fields.empty());
        ASSERT_EQ(state.pending->resource_records.size(), 1u);
        EXPECT_EQ(state.pending->resource_records[0].version, 7u);
        EXPECT_EQ(state.pending->resources, edit.resources->sources);
        suspend_browser_authoring(state);
        EXPECT_TRUE(state.pending); // An ambiguous submitted operation must survive disconnect.
    }
}

TEST_F(BrowserAuthoringTest, RecordGesturesRejectChangedValuesAndCancelStalePublications)
{
    for (int mode = 0; mode < 5; ++mode) {
        state = {};
        open();
        state.record_edit = record_gesture(owner);
        ASSERT_TRUE(advance_browser_record_edits(state, false, 11, error));
        EXPECT_FALSE(state.record_edit);
        EXPECT_TRUE(state.outgoing.empty());
        state.record_edit = record_gesture(owner);
        ASSERT_TRUE(advance_browser_record_edits(state, true, 12, error)) << error;
        take();
        WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
        reply.assignments.propsets.world = reply.assignments.records.world = 11;
        reply.assignments.propsets.generation = reply.assignments.records.generation = 13;
        reply.assignments.records = state.record_edit->values;
        reply.assignments.records.world = 11;
        reply.assignments.records.generation = 13;
        auto& row = reply.assignments.records.fields[0];
        if (mode == 0) { row.expected.reals[0] = -0.0f; }
        if (mode == 1) { row.expected.strings[0] = "changed"; }
        if (mode == 2) { row.expected.booleans[0] = 0; }
        if (mode == 3) { row.expected.integers[0] = 10; }
        if (mode == 4) { row.expected.columns[0].name = "renamed"; }
        row.desired = row.expected;
        ASSERT_TRUE(captured(reply)) << error;
        EXPECT_FALSE(advance_browser_record_edits(state, true, 13, error));
        EXPECT_FALSE(state.record_edit);
        EXPECT_FALSE(state.pending);
        EXPECT_TRUE(state.outgoing.empty());
    }
}

TEST_F(BrowserAuthoringTest, RecordNoopPreservesRedoAndSuspensionDropsOnlyUnsentGesture)
{
    open();
    state.record_edit = record_gesture(owner);
    state.record_edit->values.fields[0].desired = state.record_edit->values.fields[0].expected;
    ASSERT_TRUE(advance_browser_record_edits(state, true, 11, error)) << error;
    take();
    WorkspaceCaptureReply reply{state.capture->request, WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 11;
    reply.assignments.propsets.generation = 13;
    reply.assignments.records = state.record_edit->values;
    reply.assignments.records.world = 11;
    reply.assignments.records.generation = 13;
    ASSERT_TRUE(captured(reply)) << error;
    state.history = {{{7, 1}, 2, ObjectHistoryPhase::undone}};
    state.next_sequence = 3;
    ASSERT_TRUE(advance_browser_record_edits(state, true, 13, error)) << error;
    ASSERT_TRUE(state.pending);
    EXPECT_TRUE(state.pending->discards.empty());
    state.record_edit = record_gesture(owner);
    suspend_browser_authoring(state);
    EXPECT_FALSE(state.record_edit);
    EXPECT_TRUE(state.pending);
}

TEST_F(BrowserAuthoringTest, RecordGesturesFollowSelectedObjectPublication)
{
    auto edit = record_gesture(owner);
    edit.publication = 17;
    EXPECT_TRUE(current_browser_record_edits(edit, owner, 17));
    EXPECT_FALSE(current_browser_record_edits(edit, owner, 18));
    EXPECT_FALSE(current_browser_record_edits(edit, ObjectHandle{}, 17));
    auto other = owner;
    ++other.version;
    EXPECT_FALSE(current_browser_record_edits(edit, other, 17));
    edit.values.fields.push_back(edit.values.fields[0]);
    ++edit.values.fields.back().target.field;
    EXPECT_TRUE(current_browser_record_edits(edit, owner, 17));
    edit.values.fields.back().target.owner = other;
    EXPECT_FALSE(current_browser_record_edits(edit, owner, 17));
    edit.values.fields.clear();
    EXPECT_FALSE(current_browser_record_edits(edit, owner, 17));
    edit = record_gesture(owner);
    EXPECT_FALSE(current_browser_record_edits(edit, owner, 0));
}
