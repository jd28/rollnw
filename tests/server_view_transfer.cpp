#include "server_information_record_fixtures.hpp"
#include "server_propset_fixtures.hpp"
#include "server_rule_catalogue_fixtures.hpp"
#include "server_view_fixtures.hpp"

#include <nw/server/view_interest.hpp>

#include <gtest/gtest.h>

#include <array>

namespace {
using namespace nw::server;

class ViewTransfer : public ::testing::Test {
protected:
    ViewSendState sender;
    ViewReceiveState receiver;
    ViewSnapshot installed = view_test::object_root();
    std::string error;
    uint64_t now = 100;

    void start(bool large = false)
    {
        const ViewSnapshot source = view_test::area(large);
        ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error)) << error;
        ASSERT_TRUE(expect_view_receives(std::span{&sender.begin.key, 1}, std::span{&receiver, 1}, now, error)) << error;
        EXPECT_EQ(receive(sender.begin), ViewTransferStatus::ok);
    }
    ViewTransferStatus receive(const ViewTransferMessage& message)
    {
        ViewTransferStatus status;
        EXPECT_TRUE(receive_view_parts(std::span{&receiver, 1}, std::span{&message, 1}, std::span{&installed, 1}, std::span{&status, 1}, now));
        return status;
    }
    ViewTransferMessage next()
    {
        ViewTransferMessage message;
        ViewTransferStatus status;
        EXPECT_TRUE(next_view_requests(std::span{&receiver, 1}, std::span{&message, 1}, std::span{&status, 1}, now));
        return message;
    }
    ViewTransferStatus serve(const ViewTransferMessage& message, ViewTransferMessage& reply)
    {
        ViewTransferStatus status;
        EXPECT_TRUE(handle_view_requests(std::span{&sender, 1}, std::span{&message, 1}, std::span{&reply, 1}, std::span{&status, 1}, now));
        return status;
    }
    ViewTransferMessage part()
    {
        ViewTransferMessage reply;
        EXPECT_EQ(serve(next(), reply), ViewTransferStatus::ok);
        return reply;
    }
    ViewTransferMessage wire(const ViewTransferMessage& message)
    {
        std::string bytes;
        EXPECT_TRUE(encode_view_transfers(std::span{&message, 1}, std::span{&bytes, 1}, error)) << error;
        EXPECT_LE(bytes.size(), view_transfer_message_limit);
        const std::string_view input = bytes;
        ViewTransferMessage output;
        EXPECT_TRUE(decode_view_transfers(std::span{&input, 1}, std::span{&output, 1}, error)) << error;
        EXPECT_EQ(message, output);
        return output;
    }
};

TEST_F(ViewTransfer, ObjectVisualsUsePacedCompressedTransfersWithoutAreaMembership)
{
    const auto visuals = view_test::object_visuals(true);
    const ViewSnapshot source = visuals;
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
    EXPECT_EQ(sender.begin.key.kind, ViewKind::object_visuals);
    EXPECT_GT(sender.begin.total, 4u * 1024 * 1024);
    ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
    ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    const auto first = wire(part());
    auto stale = first;
    ++stale.key.context.subscription;
    EXPECT_EQ(receive(stale), ViewTransferStatus::stale);
    ASSERT_EQ(receive(first), ViewTransferStatus::ok);
    EXPECT_EQ(receive(first), ViewTransferStatus::ok); // Duplicate packet is inert.
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    size_t frames = 1, compressed_bytes = first.payload.size();
    while (receiver.phase == ViewTransferPhase::active) {
        const auto message = wire(part());
        ++frames;
        compressed_bytes += message.payload.size();
        const auto status = receive(message);
        ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
    }
    ASSERT_TRUE(std::holds_alternative<ObjectVisualSnapshot>(installed));
    EXPECT_EQ(std::get<ObjectVisualSnapshot>(installed), visuals);
    EXPECT_EQ(frames, (sender.begin.total + workspace_frame_decoded_limit - 1) / workspace_frame_decoded_limit);
    EXPECT_LT(compressed_bytes, sender.begin.total);
    RecordProperty("encoded_bytes", std::to_string(sender.begin.total));
    RecordProperty("compressed_frame_bytes", std::to_string(compressed_bytes));
    RecordProperty("frames", std::to_string(frames));
    ViewTransferMessage ignored;
    EXPECT_EQ(serve(wire(next()), ignored), ViewTransferStatus::complete);
    ViewInterestMessage interest;
    interest.op = ViewInterestOp::open;
    interest.key = {ViewKind::area, {visuals.context.world, 0, 0}};
    interest.request = 1;
    interest.area = visuals.scope;
    std::string rejected;
    ASSERT_TRUE(encode_view_interests({&interest, 1}, {&rejected, 1}, error)) << error;
    interest.key.kind = ViewKind::object_visuals;
    EXPECT_FALSE(encode_view_interests({&interest, 1}, {&rejected, 1}, error));
}

TEST_F(ViewTransfer, ObjectVisualCancellationPreservesTheInstalledSnapshot)
{
    const ViewSnapshot source = view_test::object_visuals(true);
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
    ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
    ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    ASSERT_EQ(receive(wire(part())), ViewTransferStatus::ok);
    auto cancel = sender.begin;
    cancel.op = ViewTransferOp::cancel;
    ViewTransferMessage ignored;
    EXPECT_EQ(serve(wire(cancel), ignored), ViewTransferStatus::cancelled);
    EXPECT_EQ(receive(wire(cancel)), ViewTransferStatus::cancelled);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    EXPECT_TRUE(sender.bytes.empty());
    EXPECT_TRUE(receiver.bytes.empty());
}

TEST_F(ViewTransfer, RootIdentityUsesTheSameReceiptAndBoundedTransferPath)
{
    const ObjectViewSnapshot identity{{456, 7, 12}, view_test::item_icons().icons.items[0].item, 3, 1};
    const ViewSnapshot source = identity;
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
    EXPECT_EQ(sender.begin.key.kind, ViewKind::object);
    EXPECT_EQ(sender.begin.total, object_view_bytes_limit);
    ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
    ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    ASSERT_EQ(receive(wire(part())), ViewTransferStatus::complete);
    ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    EXPECT_EQ(std::get<ObjectViewSnapshot>(installed), identity);
    ViewTransferMessage ignored;
    EXPECT_EQ(serve(wire(next()), ignored), ViewTransferStatus::complete);
    auto oversized = sender.begin;
    ++oversized.total;
    EXPECT_FALSE(valid_view_transfer_message(oversized, error));
}

TEST_F(ViewTransfer, RetiredKindsRejectsWithoutReplacingExistingBatches)
{
    for (const auto kind : {uint8_t{2}, uint8_t{7}}) {
        const ViewTransferMessage valid{ViewTransferOp::cancel, {ViewKind::object, {456, 7, 12}}, 32};
        auto retired = valid;
        retired.key.kind = static_cast<ViewKind>(kind);
        const std::array input{valid, retired};
        const std::array<std::string, 2> previous{"first", "second"};
        auto encoded = previous;
        EXPECT_FALSE(encode_view_transfers(input, encoded, error));
        EXPECT_EQ(encoded, previous);
        std::string bytes;
        ASSERT_TRUE(encode_view_transfers({&valid, 1}, {&bytes, 1}, error)) << error;
        auto bad = bytes;
        bad[7] = static_cast<char>(kind);
        const std::array<std::string_view, 2> wire{bytes, bad};
        const std::array saved{valid, valid};
        auto output = saved;
        EXPECT_FALSE(decode_view_transfers(wire, output, error));
        EXPECT_EQ(output, saved);
        bad.resize(8); // Reject the kind before reading an extent or allocating chunks.
        const std::array<std::string_view, 2> header_only{bytes, bad};
        EXPECT_FALSE(decode_view_transfers(header_only, output, error));
        EXPECT_EQ(output, saved);
        EXPECT_NE(error.find("retired view kind"), error.npos) << error;
        start();
        const auto expected = receiver.expected;
        const auto phase = receiver.phase;
        EXPECT_FALSE(expect_view_receives({&retired.key, 1}, {&receiver, 1}, now, error));
        EXPECT_EQ(receiver.expected, expected);
        EXPECT_EQ(receiver.phase, phase);
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    }
}

TEST_F(ViewTransfer, MoreThanFourMiBPublishesOnceAndReleasesOnlyAfterValidatedReceipt)
{
    start(true);
    ASSERT_GT(sender.bytes.size(), 4 * 1024 * 1024u);
    wire(sender.begin);
    const auto total = sender.bytes.size();
    EXPECT_LE(sender.bytes.capacity(), view_bytes_limit);
    EXPECT_LE(receiver.bytes.capacity(), view_bytes_limit);
    size_t frames = 0;
    while (receiver.phase == ViewTransferPhase::active) {
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        const auto message = wire(next());
        EXPECT_EQ(next().op, ViewTransferOp::none);
        ViewTransferMessage reply;
        ASSERT_EQ(serve(message, reply), ViewTransferStatus::ok);
        const auto status = receive(wire(reply));
        ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        ++now;
        ++frames;
    }
    ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(installed));
    EXPECT_EQ(std::get<AreaViewSnapshot>(installed).view.models.size(), 4096u);
    EXPECT_EQ(frames, (total + workspace_frame_decoded_limit - 1) / workspace_frame_decoded_limit);
    EXPECT_TRUE(receiver.bytes.empty());
    EXPECT_EQ(sender.bytes.size(), total);
    const auto receipt = wire(next());
    EXPECT_EQ(receipt.offset, total);
    ViewTransferMessage reply;
    EXPECT_EQ(serve(receipt, reply), ViewTransferStatus::complete);
    EXPECT_EQ(reply.op, ViewTransferOp::none);
    EXPECT_TRUE(sender.bytes.empty());
    EXPECT_EQ(serve(receipt, reply), ViewTransferStatus::complete);
    EXPECT_EQ(next().op, ViewTransferOp::none);
}

TEST_F(ViewTransfer, SelectedInventoryPagesUseTheExistingPacedTransfer)
{
    const ViewSnapshot source = view_test::inventory_pages(true);
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
    EXPECT_EQ(sender.begin.key.kind, ViewKind::inventory_pages);
    ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
    ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    while (receiver.phase == ViewTransferPhase::active) {
        const auto reply = part();
        const auto status = receive(wire(reply));
        ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        ++now;
    }
    ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(installed));
    EXPECT_EQ(std::get<InventoryPageSnapshot>(installed), std::get<InventoryPageSnapshot>(source));
}

TEST_F(ViewTransfer, RuleCatalogueMetadataAndPagesUsePacedCompleteOnlyPublication)
{
    const std::array<ViewSnapshot, 2> snapshots{rule_test::manifest(), rule_test::pages(0, true)};
    for (const auto& source : snapshots) {
        installed = view_test::object_root();
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
        ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
        size_t frames = 0;
        while (receiver.phase == ViewTransferPhase::active) {
            EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
            const auto status = receive(wire(part()));
            ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
            ++frames;
            ++now;
        }
        if (const auto* metadata = std::get_if<RuleCatalogueManifestView>(&source)) {
            ASSERT_TRUE(std::holds_alternative<RuleCatalogueManifestView>(installed));
            EXPECT_EQ(std::get<RuleCatalogueManifestView>(installed), *metadata);
        } else {
            EXPECT_GT(frames, 1u);
            ASSERT_TRUE(std::holds_alternative<RuleCataloguePagesView>(installed));
            EXPECT_EQ(std::get<RuleCataloguePagesView>(installed), std::get<RuleCataloguePagesView>(source));
        }
        ViewTransferMessage reply;
        EXPECT_EQ(serve(wire(next()), reply), ViewTransferStatus::complete);
        EXPECT_TRUE(sender.bytes.empty());
        EXPECT_TRUE(receiver.bytes.empty());
    }
}

TEST_F(ViewTransfer, InterruptedOrWrongContextCatalogueTransferPreservesPreviousSnapshot)
{
    const ViewSnapshot source = rule_test::pages(0, true);
    for (bool cancel : {false, true}) {
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
        if (!cancel) { sender.bytes[8] ^= 1; } // Complete payload belongs to a different world.
        ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
        ASSERT_EQ(receive(wire(part())), ViewTransferStatus::ok);
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        if (cancel) {
            const ViewTransferMessage message{ViewTransferOp::cancel, sender.begin.key, sender.begin.total};
            EXPECT_EQ(receive(wire(message)), ViewTransferStatus::cancelled);
        } else {
            while (receiver.phase == ViewTransferPhase::active) {
                const auto status = receive(wire(part()));
                EXPECT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::invalid);
            }
        }
        EXPECT_EQ(receiver.phase, ViewTransferPhase::failed);
        EXPECT_TRUE(receiver.bytes.empty());
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    }
}

TEST_F(ViewTransfer, SelectedItemIconsUsePacedTransferAndPublishOnlyOnCompletion)
{
    const ViewSnapshot source = view_test::item_icons(true);
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
    ASSERT_GT(sender.bytes.size(), workspace_frame_decoded_limit);
    EXPECT_EQ(sender.begin.key.kind, ViewKind::item_icons);
    ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
    ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    size_t frames = 0;
    while (receiver.phase == ViewTransferPhase::active) {
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        const auto reply = part();
        const auto status = receive(wire(reply));
        ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        ++frames;
        ++now;
    }
    EXPECT_GT(frames, 1u);
    ASSERT_TRUE(std::holds_alternative<ItemIconViewSnapshot>(installed));
    const auto& result = std::get<ItemIconViewSnapshot>(installed);
    const auto& expected = std::get<ItemIconViewSnapshot>(source);
    EXPECT_EQ(result.context, expected.context);
    EXPECT_EQ(result.scope, expected.scope);
    EXPECT_EQ(result.icons.items.size(), expected.icons.items.size());
    EXPECT_EQ(result.icons.layers.size(), expected.icons.layers.size());
    EXPECT_EQ(result.icons.layers.back().resource, expected.icons.layers.back().resource);
}

TEST_F(ViewTransfer, ExactDuplicatesDoNotAdvanceOrRenewAndFinalPartCanRepeatReceipt)
{
    start();
    const auto request = next();
    ViewTransferMessage reply, duplicate;
    ASSERT_EQ(serve(request, reply), ViewTransferStatus::ok);
    ++now;
    EXPECT_EQ(serve(request, duplicate), ViewTransferStatus::ok);
    EXPECT_EQ(reply, duplicate);
    EXPECT_EQ(sender.progress_ms, 100u);
    ASSERT_EQ(receive(reply), ViewTransferStatus::complete);
    const auto receipt = next();
    const auto progress = receiver.progress_ms;
    ++now;
    EXPECT_EQ(receive(reply), ViewTransferStatus::ok);
    EXPECT_EQ(receiver.progress_ms, progress);
    EXPECT_EQ(next(), receipt);
    EXPECT_EQ(serve(receipt, duplicate), ViewTransferStatus::complete);
    EXPECT_TRUE(std::holds_alternative<AreaViewSnapshot>(installed));
}

TEST_F(ViewTransfer, OldContextsCannotDisturbActiveOrInstalledViews)
{
    start();
    const auto reply = part();
    for (size_t field = 0; field < 4; ++field) {
        auto stale = reply;
        if (field == 0) { ++stale.key.context.world; }
        if (field == 1) { ++stale.key.context.subscription; }
        if (field == 2) { ++stale.key.context.sequence; }
        if (field == 3) { stale.key.kind = ViewKind::object; }
        EXPECT_EQ(receive(stale), ViewTransferStatus::stale);
        EXPECT_TRUE(receiver.bytes.empty());
        EXPECT_EQ(receiver.phase, ViewTransferPhase::active);
        stale.op = ViewTransferOp::request;
        stale.payload.clear();
        stale.decoded = 0;
        ViewTransferMessage ignored;
        EXPECT_EQ(serve(stale, ignored), ViewTransferStatus::stale);
        EXPECT_EQ(sender.phase, ViewTransferPhase::active);
    }
    EXPECT_EQ(receive(reply), ViewTransferStatus::complete);
}

TEST_F(ViewTransfer, CorruptCompressedPartKeepsOldViewAndDropsStaging)
{
    start();
    auto reply = part();
    reply.payload.back() ^= 1;
    EXPECT_EQ(receive(reply), ViewTransferStatus::codec_failure);
    EXPECT_EQ(receiver.phase, ViewTransferPhase::failed);
    EXPECT_TRUE(receiver.bytes.empty());
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    EXPECT_EQ(next().op, ViewTransferOp::none);
}

TEST_F(ViewTransfer, InnerContextAndDecodedLengthMustMatchTheEnvelope)
{
    for (int mode = 0; mode < 3; ++mode) {
        start();
        auto reply = part();
        auto bytes = sender.bytes;
        if (mode == 0) { bytes.at(16) = 3; } // Valid inner payload, wrong subscription.
        if (mode == 1) { bytes.pop_back(); }
        if (mode == 2) { bytes.at(6) = 2; } // Wrong inner kind.
        const std::string_view input = bytes;
        WorkspaceFrameStatus status;
        ASSERT_TRUE(encode_workspace_frames(std::span{&input, 1}, std::span{&reply.payload, 1}, std::span{&status, 1}));
        EXPECT_EQ(receive(reply), mode == 1 ? ViewTransferStatus::codec_failure : ViewTransferStatus::invalid);
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    }
}

TEST_F(ViewTransfer, ChangedDuplicateSkippedAndUnsolicitedPartsFailClosed)
{
    start(true);
    const auto first = part();
    ASSERT_EQ(receive(first), ViewTransferStatus::ok);
    auto changed = first;
    changed.payload.back() ^= 1;
    EXPECT_EQ(receive(changed), ViewTransferStatus::invalid);
    start(true);
    auto skipped = part();
    skipped.offset += workspace_frame_decoded_limit;
    EXPECT_EQ(receive(skipped), ViewTransferStatus::invalid);
    start();
    receiver.pending = false;
    EXPECT_EQ(receive(first), ViewTransferStatus::invalid); // Different total.
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    start();
    const auto unsolicited = part();
    receiver.pending = false;
    EXPECT_EQ(receive(unsolicited), ViewTransferStatus::invalid);
}

TEST_F(ViewTransfer, PrematureReceiptAndChangedRequestTotalsReleaseSender)
{
    for (int mode = 0; mode < 3; ++mode) {
        start(true);
        auto message = next();
        if (mode == 0) { message.offset = message.total; }
        if (mode == 1) { ++message.total; }
        if (mode == 2) { message.offset = workspace_frame_decoded_limit; }
        ViewTransferMessage reply;
        EXPECT_EQ(serve(message, reply), ViewTransferStatus::invalid);
        EXPECT_TRUE(sender.bytes.empty());
        EXPECT_EQ(reply.op, ViewTransferOp::none);
    }
}

TEST_F(ViewTransfer, CancellationExpiryAndClockReversalReleaseWithoutReplacing)
{
    start();
    auto cancel = sender.begin;
    cancel.op = ViewTransferOp::cancel;
    ViewTransferMessage reply;
    EXPECT_EQ(serve(wire(cancel), reply), ViewTransferStatus::cancelled);
    EXPECT_EQ(receive(cancel), ViewTransferStatus::cancelled);
    EXPECT_TRUE(sender.bytes.empty());
    EXPECT_TRUE(receiver.bytes.empty());
    EXPECT_EQ(sender.bytes.capacity(), std::string{}.capacity());
    EXPECT_EQ(receiver.bytes.capacity(), std::string{}.capacity());
    EXPECT_EQ(sender.last.payload.capacity(), std::string{}.capacity());
    for (int mode = 0; mode < 2; ++mode) {
        now = 100;
        start();
        now = mode == 0 ? 100 + view_transfer_lease_ms : 99;
        ViewTransferStatus status;
        EXPECT_TRUE(expire_view_sends(std::span{&sender, 1}, std::span{&status, 1}, now));
        EXPECT_EQ(status, ViewTransferStatus::expired);
        EXPECT_TRUE(next_view_requests(std::span{&receiver, 1}, std::span{&reply, 1}, std::span{&status, 1}, now));
        EXPECT_EQ(status, ViewTransferStatus::expired);
        EXPECT_EQ(reply.op, ViewTransferOp::none);
        EXPECT_TRUE(sender.bytes.empty());
        EXPECT_TRUE(receiver.bytes.empty());
    }
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
}

TEST_F(ViewTransfer, BatchFailuresAreIsolatedAndInitializationIsAtomic)
{
    start();
    const std::array<ViewSnapshot, 2> source{view_test::area(), view_test::object_root()};
    std::array<ViewSendState, 2> senders;
    ASSERT_TRUE(prepare_view_sends(source, senders, now, error));
    const std::array keys{senders[0].begin.key, senders[1].begin.key};
    std::array<ViewReceiveState, 2> receivers;
    ASSERT_TRUE(expect_view_receives(keys, receivers, now, error));
    std::array<ViewSnapshot, 2> outputs;
    const std::array begin{senders[0].begin, senders[1].begin};
    std::array<ViewTransferStatus, 2> status;
    ASSERT_TRUE(receive_view_parts(receivers, begin, outputs, status, now));
    std::array<ViewTransferMessage, 2> requests, replies;
    ASSERT_TRUE(next_view_requests(receivers, requests, status, now));
    ASSERT_TRUE(handle_view_requests(senders, requests, replies, status, now));
    replies[0].payload.back() ^= 1;
    ASSERT_TRUE(receive_view_parts(receivers, replies, outputs, status, now));
    EXPECT_EQ(status[0], ViewTransferStatus::codec_failure);
    EXPECT_EQ(status[1], ViewTransferStatus::complete);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(outputs[0]));
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(outputs[1]));
    const auto old = senders[0].bytes;
    auto invalid = source;
    invalid[1] = std::monostate{};
    EXPECT_FALSE(prepare_view_sends(invalid, senders, now, error));
    EXPECT_EQ(senders[0].bytes, old);
    auto bad_keys = keys;
    bad_keys[1].context.world = 0;
    EXPECT_FALSE(expect_view_receives(bad_keys, receivers, now, error));
    EXPECT_EQ(receivers[1].phase, ViewTransferPhase::complete);
    EXPECT_FALSE(handle_view_requests(senders, requests, std::span{replies}.first(1), status, now));
    EXPECT_FALSE(receive_view_parts(receivers, begin, std::span{outputs}.first(1), status, now));
    EXPECT_FALSE(next_view_requests(receivers, std::span{requests}.first(1), status, now));
    EXPECT_FALSE(expire_view_sends(senders, std::span{status}.first(1), now));
    EXPECT_EQ(senders[0].bytes, old);
}

TEST_F(ViewTransfer, WaitingAndRepeatedAnnouncementsExpireWithoutReceivingUnsolicitedBytes)
{
    start();
    const auto begin = sender.begin;
    ++now;
    EXPECT_EQ(receive(begin), ViewTransferStatus::ok);
    EXPECT_EQ(receiver.progress_ms, 100u);
    now = 100 + view_transfer_lease_ms;
    EXPECT_EQ(receive(begin), ViewTransferStatus::expired);
    now = 100;
    start();
    const auto reply = part();
    ASSERT_TRUE(expect_view_receives(std::span{&receiver.expected, 1}, std::span{&receiver, 1}, now, error));
    EXPECT_EQ(receiver.expected, begin.key); // Reset may borrow the old expected key.
    EXPECT_EQ(next().op, ViewTransferOp::none);
    EXPECT_EQ(receive(reply), ViewTransferStatus::invalid);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
}

TEST_F(ViewTransfer, MaximumWireFrameAndFullUnsignedWorldAreBounded)
{
    start(true);
    auto message = part();
    message.key.context.world = UINT64_MAX;
    message.payload.assign(workspace_frame_wire_limit, '\xff');
    EXPECT_EQ(wire(message), message); // Syntax only; frame validation happens at receipt.
    message.total = static_cast<uint32_t>(view_bytes_limit + 1);
    EXPECT_FALSE(valid_view_transfer_message(message, error));
    message.total = static_cast<uint32_t>(view_bytes_limit);
    message.key.kind = ViewKind::object;
    EXPECT_FALSE(valid_view_transfer_message(message, error));
    message.key.kind = ViewKind::area;
    message.key.context.subscription = uint64_t{INT64_MAX} + 1;
    EXPECT_FALSE(valid_view_transfer_message(message, error));
}

TEST_F(ViewTransfer, WireRejectsMalformedHeadersExtentsAndUnknownValuesAtomically)
{
    start();
    const auto message = part();
    std::string bytes;
    ASSERT_TRUE(encode_view_transfers(std::span{&message, 1}, std::span{&bytes, 1}, error));
    EXPECT_EQ(bytes.substr(0, 4), "RNWT");
    EXPECT_EQ(bytes.size(), 48 + message.payload.size());
    ViewTransferMessage output = sender.begin;
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto input = std::string_view{bytes}.substr(0, length);
        EXPECT_FALSE(decode_view_transfers(std::span{&input, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, sender.begin);
    }
    for (size_t offset : {size_t{0}, size_t{4}, size_t{6}, size_t{7}, size_t{32}, size_t{36}, size_t{40}, size_t{44}}) {
        auto bad = bytes;
        bad[offset] = static_cast<char>(255);
        const std::string_view input = bad;
        EXPECT_FALSE(decode_view_transfers(std::span{&input, 1}, std::span{&output, 1}, error)) << offset;
        EXPECT_EQ(output, sender.begin);
    }
    const auto good = bytes;
    bytes += 'x';
    const std::array<std::string_view, 2> inputs{good, bytes};
    std::array<ViewTransferMessage, 2> outputs{sender.begin, sender.begin};
    EXPECT_FALSE(decode_view_transfers(inputs, outputs, error));
    EXPECT_EQ(outputs[0], sender.begin);
    auto invalid = message;
    invalid.payload.resize(workspace_frame_wire_limit + 1);
    std::string retained = "retained";
    EXPECT_FALSE(encode_view_transfers(std::span{&invalid, 1}, std::span{&retained, 1}, error));
    EXPECT_EQ(retained, "retained");
}
TEST_F(ViewTransfer, PropsetDescriptorsAndBaselinesUsePacedFramesBeforeExplicitInstallation)
{
    PropsetReplica replica;
    const auto selections = propset_test::request(true);
    PropsetBaseline queried;
    for (bool descriptor : {true, false}) {
        const ViewSnapshot source = descriptor ? ViewSnapshot{propset_test::manifest(true)} : ViewSnapshot{propset_test::baseline(true)};
        ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error)) << error;
        ASSERT_TRUE(expect_view_receives(std::span{&sender.begin.key, 1}, std::span{&receiver, 1}, now, error)) << error;
        ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
        const size_t raw_bytes = sender.bytes.size();
        ASSERT_GT(raw_bytes, workspace_frame_decoded_limit);
        size_t frames = 0, compressed_bytes = 0;
        while (receiver.phase == ViewTransferPhase::active) {
            const auto message = wire(next());
            EXPECT_EQ(next().op, ViewTransferOp::none);
            ViewTransferMessage reply;
            ASSERT_EQ(serve(message, reply), ViewTransferStatus::ok);
            compressed_bytes += reply.payload.size();
            EXPECT_LE(reply.decoded, workspace_frame_decoded_limit);
            const auto result = receive(wire(reply));
            ASSERT_TRUE(result == ViewTransferStatus::ok || result == ViewTransferStatus::complete);
            ++frames;
            ++now;
            EXPECT_FALSE(read_propset_replicas(std::span{&replica, 1}, std::span{&selections, 1}, std::span{&queried, 1}, error));
        }
        ASSERT_EQ(receiver.phase, ViewTransferPhase::complete);
        EXPECT_EQ(frames, (raw_bytes + workspace_frame_decoded_limit - 1) / workspace_frame_decoded_limit);
        ViewTransferMessage ignored;
        ASSERT_EQ(serve(wire(next()), ignored), ViewTransferStatus::complete);
        EXPECT_TRUE(sender.bytes.empty());
        EXPECT_TRUE(receiver.bytes.empty());
        if (descriptor) {
            ASSERT_EQ(std::get<PropsetManifestView>(installed), std::get<PropsetManifestView>(source));
            ASSERT_TRUE(install_propset_manifests(std::span{&receiver.expected, 1}, std::span{&installed, 1}, std::span{&replica, 1}, error)) << error;
        } else {
            ASSERT_EQ(std::get<PropsetBaselineView>(installed), std::get<PropsetBaselineView>(source));
            ASSERT_TRUE(install_propset_replicas(std::span{&receiver.expected, 1}, std::span{&selections, 1}, std::span{&installed, 1}, std::span{&replica, 1}, error)) << error;
        }
        RecordProperty(descriptor ? "manifest_raw_bytes" : "baseline_raw_bytes", std::to_string(raw_bytes));
        RecordProperty(descriptor ? "manifest_frames" : "baseline_frames", std::to_string(frames));
        RecordProperty(descriptor ? "manifest_compressed_bytes" : "baseline_compressed_bytes", std::to_string(compressed_bytes));
    }
    ASSERT_TRUE(read_propset_replicas(std::span{&replica, 1}, std::span{&selections, 1}, std::span{&queried, 1}, error)) << error;
    EXPECT_EQ(queried, propset_test::baseline(true).baseline);
}

TEST_F(ViewTransfer, PropsetInnerContextsAndCorruptFramesCannotPublish)
{
    for (bool descriptor : {true, false}) {
        for (int mode = 0; mode < 4; ++mode) {
            const ViewSnapshot source = descriptor ? ViewSnapshot{propset_test::manifest()} : ViewSnapshot{propset_test::baseline()};
            installed = view_test::object_root();
            ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error)) << error;
            ASSERT_TRUE(expect_view_receives(std::span{&sender.begin.key, 1}, std::span{&receiver, 1}, now, error)) << error;
            ASSERT_EQ(receive(sender.begin), ViewTransferStatus::ok);
            auto reply = part();
            if (mode == 0) {
                reply.payload.back() ^= 1;
            } else {
                auto bytes = sender.bytes;
                if (mode == 1) { bytes[16] ^= 1; } // Outer subscription vs expected key.
                if (mode == 2) { bytes[40] ^= 1; } // Inner world vs envelope world.
                if (mode == 3) { bytes[6] = 99; }  // Unsupported wrapper kind.
                const std::string_view input = bytes;
                WorkspaceFrameStatus status;
                ASSERT_TRUE(encode_workspace_frames(std::span{&input, 1}, std::span{&reply.payload, 1}, std::span{&status, 1}));
            }
            EXPECT_EQ(receive(reply), mode == 0 ? ViewTransferStatus::codec_failure : ViewTransferStatus::invalid);
            EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
            EXPECT_TRUE(receiver.bytes.empty());
        }
    }
}

TEST_F(ViewTransfer, PropsetInterestsRequireTheirOwnMetadataAndScope)
{
    for (const auto kind : {ViewKind::propset_manifest, ViewKind::propset_baseline}) {
        ViewInterestMessage interest{ViewInterestOp::open, {kind, {456, 0, 0}}, 1, view_test::area().view.area};
        EXPECT_FALSE(valid_view_interest(interest, error));
        EXPECT_FALSE(error.empty());
    }
    auto baseline = propset_test::baseline();
    ++baseline.baseline.source_sequence;
    const ViewSnapshot source = baseline;
    EXPECT_FALSE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error));
    EXPECT_NE(error.find("differs from envelope"), std::string::npos) << error;
}

TEST(ViewInterest, SpatialControlsRequireDedicatedVersionAndCannotOpenInterests)
{
    std::string error;
    for (const bool toolset : {false, true}) {
        for (const auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close,
                 ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
            ViewInterestMessage message{op, {ViewKind::area_spatial_delta, {456, 7, 13}}, 3, view_test::area().view.area, toolset};
            if (op == ViewInterestOp::rejected || op == ViewInterestOp::resync) { message.status = ViewInterestStatus::stale; }
            std::string wire;
            ASSERT_TRUE(encode_view_interests({&message, 1}, {&wire, 1}, error)) << error;
            ASSERT_EQ(wire.size(), 54u);
            EXPECT_EQ(static_cast<uint8_t>(wire[4]), view_interest_version);
            const std::string_view bytes = wire;
            ViewInterestMessage decoded;
            ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&decoded, 1}, error)) << error;
            EXPECT_EQ(decoded, message);
            for (size_t size = 0; size < wire.size(); ++size) {
                const std::string_view partial{wire.data(), size};
                EXPECT_FALSE(decode_view_interests({&partial, 1}, {&decoded, 1}, error));
                EXPECT_EQ(decoded, message);
            }
            for (const uint8_t version : {uint8_t{0}, uint8_t{2}, uint8_t{16}}) {
                auto invalid = wire;
                invalid[4] = static_cast<char>(version);
                const std::string_view bad = invalid;
                EXPECT_FALSE(decode_view_interests({&bad, 1}, {&decoded, 1}, error));
                EXPECT_EQ(decoded, message);
            }
            message.op = ViewInterestOp::open;
            message.status = ViewInterestStatus::ok;
            message.key.context.subscription = message.key.context.sequence = 0;
            const auto prior = wire;
            EXPECT_FALSE(encode_view_interests({&message, 1}, {&wire, 1}, error));
            EXPECT_EQ(wire, prior);
        }
    }
}

TEST(ViewInterest, UpdatingAreasNegotiateByVersionWithoutChangingLegacyMessages)
{
    ViewInterestMessage message{ViewInterestOp::open, {ViewKind::area, {456, 0, 0}}, 3, view_test::area().view.area};
    std::string error, wire;
    for (const bool enabled : {false, true}) {
        message.spatial_updates = enabled;
        ASSERT_TRUE(encode_view_interests({&message, 1}, {&wire, 1}, error)) << error;
        ASSERT_EQ(wire.size(), 54u);
        EXPECT_EQ(static_cast<uint8_t>(wire[4]), view_interest_version);
        EXPECT_EQ(static_cast<uint8_t>(wire[48]), enabled ? 2u : 0u);
        const std::string_view bytes = wire;
        ViewInterestMessage decoded;
        ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(decoded, message);
    }
    message.key.kind = ViewKind::area_spatial_delta;
    message.key.context.subscription = 7;
    message.key.context.sequence = 9;
    message.op = ViewInterestOp::applied;
    const auto prior = wire;
    EXPECT_FALSE(encode_view_interests({&message, 1}, {&wire, 1}, error)); // No duplicate opt-in on delta controls.
    EXPECT_EQ(wire, prior);
    auto invalid = wire;
    invalid[7] = static_cast<char>(ViewKind::area_spatial_delta);
    const std::string_view wrong_kind = invalid;
    ViewInterestMessage output;
    EXPECT_FALSE(decode_view_interests({&wrong_kind, 1}, {&output, 1}, error));
}

} // namespace

TEST_F(ViewTransfer, InspectionUsesPacedCompressedFramesAndPublishesOnlyCompleteRows)
{
    const auto expected = view_test::inspections(true);
    const ViewSnapshot source = expected;
    ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error)) << error;
    ASSERT_GT(sender.bytes.size(), workspace_frame_decoded_limit);
    const auto raw_bytes = sender.bytes.size();
    ASSERT_TRUE(expect_view_receives(std::span{&sender.begin.key, 1}, std::span{&receiver, 1}, now, error));
    EXPECT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    EXPECT_LE(receiver.bytes.capacity(), nw::object_inspection_bytes_limit);
    size_t frames = 0, encoded_bytes = 0;
    while (receiver.phase == ViewTransferPhase::active) {
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        const auto request = next();
        EXPECT_EQ(next().op, ViewTransferOp::none);
        ViewTransferMessage reply, duplicate;
        ASSERT_EQ(serve(wire(request), reply), ViewTransferStatus::ok);
        ASSERT_EQ(serve(request, duplicate), ViewTransferStatus::ok);
        EXPECT_EQ(reply, duplicate);
        encoded_bytes += 48 + reply.payload.size();
        const auto status = receive(wire(reply));
        ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        ++frames;
        ++now;
    }
    ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(installed));
    EXPECT_EQ(std::get<InspectionViewSnapshot>(installed), expected);
    EXPECT_EQ(frames, (raw_bytes + workspace_frame_decoded_limit - 1) / workspace_frame_decoded_limit);
    EXPECT_LT(encoded_bytes, raw_bytes); // Deterministic repetitive fixture, not a production ratio.
    RecordProperty("raw_inspection_bytes", static_cast<int>(raw_bytes));
    RecordProperty("framed_inspection_bytes", static_cast<int>(encoded_bytes));
    RecordProperty("inspection_frames", static_cast<int>(frames));
    EXPECT_TRUE(receiver.bytes.empty());
    ViewTransferMessage reply;
    EXPECT_EQ(serve(wire(next()), reply), ViewTransferStatus::complete);
    EXPECT_TRUE(sender.bytes.empty());
}

TEST_F(ViewTransfer, InvalidInspectionContextLimitCancelAndLeasePreservePreviousOutput)
{
    const ViewSnapshot source = view_test::inspections();
    const auto start_inspection = [&] {
        ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error));
        ASSERT_TRUE(expect_view_receives(std::span{&sender.begin.key, 1}, std::span{&receiver, 1}, now, error));
        ASSERT_EQ(receive(sender.begin), ViewTransferStatus::ok);
    };
    start_inspection();
    auto oversized = sender.begin;
    oversized.total = static_cast<uint32_t>(nw::object_inspection_bytes_limit + 1);
    EXPECT_EQ(receive(oversized), ViewTransferStatus::invalid);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    start_inspection();
    auto stale = part();
    ++stale.key.context.world;
    EXPECT_EQ(receive(stale), ViewTransferStatus::stale);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    auto cancel = sender.begin;
    cancel.op = ViewTransferOp::cancel;
    EXPECT_EQ(receive(cancel), ViewTransferStatus::cancelled);
    EXPECT_TRUE(receiver.bytes.empty());
    start_inspection();
    now += view_transfer_lease_ms;
    EXPECT_EQ(receive(sender.begin), ViewTransferStatus::expired);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    start_inspection();
    // Corrupt inner sequence while leaving the transport context valid.
    sender.bytes[24] = char(static_cast<unsigned char>(sender.bytes[24]) + 1);
    EXPECT_EQ(receive(part()), ViewTransferStatus::invalid);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    EXPECT_TRUE(receiver.bytes.empty());
}

TEST_F(ViewTransfer, ListUsesPacedCompressedFramesAndPublishesOnlyCompleteRows)
{
    for (const auto& expected : std::array{view_test::lists(true), view_test::property_lists(true)}) {
        sender = {};
        receiver = {};
        installed = view_test::object_root();
        const std::string prefix = expected.pages[0].selection.surface == nw::ObjectListSurface::item_properties ? "property_" : "store_";
        const ViewSnapshot source = expected;
        ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error)) << error;
        ASSERT_GT(sender.bytes.size(), workspace_frame_decoded_limit);
        const auto raw_bytes = sender.bytes.size();
        ASSERT_TRUE(expect_view_receives(std::span{&sender.begin.key, 1}, std::span{&receiver, 1}, now, error));
        EXPECT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
        EXPECT_LE(receiver.bytes.capacity(), nw::object_list_bytes_limit);
        size_t frames = 0, encoded_bytes = 0;
        while (receiver.phase == ViewTransferPhase::active) {
            EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
            const auto request = next();
            EXPECT_EQ(next().op, ViewTransferOp::none);
            ViewTransferMessage reply, duplicate;
            ASSERT_EQ(serve(wire(request), reply), ViewTransferStatus::ok);
            ASSERT_EQ(serve(request, duplicate), ViewTransferStatus::ok);
            EXPECT_EQ(reply, duplicate);
            encoded_bytes += 48 + reply.payload.size();
            const auto status = receive(wire(reply));
            ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
            ++frames;
            ++now;
        }
        ASSERT_TRUE(std::holds_alternative<ListViewSnapshot>(installed));
        EXPECT_EQ(std::get<ListViewSnapshot>(installed), expected);
        EXPECT_EQ(frames, (raw_bytes + workspace_frame_decoded_limit - 1) / workspace_frame_decoded_limit);
        EXPECT_LT(encoded_bytes, raw_bytes); // Deterministic repetitive fixture, not a production ratio.
        RecordProperty(prefix + "raw_list_bytes", static_cast<int>(raw_bytes));
        RecordProperty(prefix + "framed_list_bytes", static_cast<int>(encoded_bytes));
        RecordProperty(prefix + "list_frames", static_cast<int>(frames));
        EXPECT_TRUE(receiver.bytes.empty());
        ViewTransferMessage reply;
        EXPECT_EQ(serve(wire(next()), reply), ViewTransferStatus::complete);
        EXPECT_TRUE(sender.bytes.empty());
    }
}

TEST_F(ViewTransfer, InvalidListContextLimitCancelAndLeasePreservePreviousOutput)
{
    const ViewSnapshot source = view_test::lists();
    const auto start_list = [&] {
        ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error));
        ASSERT_TRUE(expect_view_receives(std::span{&sender.begin.key, 1}, std::span{&receiver, 1}, now, error));
        ASSERT_EQ(receive(sender.begin), ViewTransferStatus::ok);
    };
    start_list();
    auto oversized = sender.begin;
    oversized.total = static_cast<uint32_t>(nw::object_list_bytes_limit + 1);
    EXPECT_EQ(receive(oversized), ViewTransferStatus::invalid);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    start_list();
    auto stale = part();
    ++stale.key.context.world;
    EXPECT_EQ(receive(stale), ViewTransferStatus::stale);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    auto cancel = sender.begin;
    cancel.op = ViewTransferOp::cancel;
    EXPECT_EQ(receive(cancel), ViewTransferStatus::cancelled);
    EXPECT_TRUE(receiver.bytes.empty());
    start_list();
    now += view_transfer_lease_ms;
    EXPECT_EQ(receive(sender.begin), ViewTransferStatus::expired);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    start_list();
    // Corrupt inner sequence while leaving the transport context valid.
    sender.bytes[24] = char(static_cast<unsigned char>(sender.bytes[24]) + 1);
    EXPECT_EQ(receive(part()), ViewTransferStatus::invalid);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    EXPECT_TRUE(receiver.bytes.empty());
}

TEST_F(ViewTransfer, ModuleUsesPacedCompressedFramesAndPublishesOnlyCompleteRows)
{
    const auto expected = view_test::module(true);
    const ViewSnapshot source = expected;
    ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error)) << error;
    ASSERT_GT(sender.bytes.size(), workspace_frame_decoded_limit);
    const auto raw_bytes = sender.bytes.size();
    ASSERT_TRUE(expect_view_receives(std::span{&sender.begin.key, 1}, std::span{&receiver, 1}, now, error));
    EXPECT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    EXPECT_LE(receiver.bytes.capacity(), nw::object_inspection_bytes_limit);
    size_t frames = 0, encoded_bytes = 0;
    while (receiver.phase == ViewTransferPhase::active) {
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        const auto request = next();
        EXPECT_EQ(next().op, ViewTransferOp::none);
        ViewTransferMessage reply, duplicate;
        ASSERT_EQ(serve(wire(request), reply), ViewTransferStatus::ok);
        ASSERT_EQ(serve(request, duplicate), ViewTransferStatus::ok);
        EXPECT_EQ(reply, duplicate);
        encoded_bytes += 48 + reply.payload.size();
        const auto status = receive(wire(reply));
        ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        ++frames;
        ++now;
    }
    ASSERT_TRUE(std::holds_alternative<ModuleViewSnapshot>(installed));
    EXPECT_EQ(std::get<ModuleViewSnapshot>(installed), expected);
    EXPECT_EQ(frames, (raw_bytes + workspace_frame_decoded_limit - 1) / workspace_frame_decoded_limit);
    EXPECT_LT(encoded_bytes, raw_bytes); // Deterministic repetitive fixture, not a production ratio.
    RecordProperty("raw_module_bytes", static_cast<int>(raw_bytes));
    RecordProperty("framed_module_bytes", static_cast<int>(encoded_bytes));
    RecordProperty("module_frames", static_cast<int>(frames));
    EXPECT_TRUE(receiver.bytes.empty());
    ViewTransferMessage reply;
    EXPECT_EQ(serve(wire(next()), reply), ViewTransferStatus::complete);
    EXPECT_TRUE(sender.bytes.empty());
}

TEST_F(ViewTransfer, InvalidModuleContextLimitCancelAndLeasePreservePreviousOutput)
{
    const ViewSnapshot source = view_test::module();
    const auto start_module = [&] {
        ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error));
        ASSERT_TRUE(expect_view_receives(std::span{&sender.begin.key, 1}, std::span{&receiver, 1}, now, error));
        ASSERT_EQ(receive(sender.begin), ViewTransferStatus::ok);
    };
    start_module();
    auto oversized = sender.begin;
    oversized.total = static_cast<uint32_t>(nw::object_inspection_bytes_limit + 1);
    EXPECT_EQ(receive(oversized), ViewTransferStatus::invalid);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    start_module();
    auto stale = part();
    ++stale.key.context.world;
    EXPECT_EQ(receive(stale), ViewTransferStatus::stale);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    auto cancel = sender.begin;
    cancel.op = ViewTransferOp::cancel;
    EXPECT_EQ(receive(cancel), ViewTransferStatus::cancelled);
    EXPECT_TRUE(receiver.bytes.empty());
    start_module();
    now += view_transfer_lease_ms;
    EXPECT_EQ(receive(sender.begin), ViewTransferStatus::expired);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    start_module();
    // Corrupt inner sequence while leaving the transport context valid.
    sender.bytes[24] = char(static_cast<unsigned char>(sender.bytes[24]) + 1);
    EXPECT_EQ(receive(part()), ViewTransferStatus::invalid);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    EXPECT_TRUE(receiver.bytes.empty());
}

TEST_F(ViewTransfer, VariablesUsePacedCompressedFramesAndPreserveTypedValues)
{
    for (bool module : {false, true}) {
        installed = view_test::object_root();
        const auto expected = view_test::variables(true, module);
        const ViewSnapshot source = expected;
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        const auto raw_bytes = sender.bytes.size();
        ASSERT_GT(raw_bytes, workspace_frame_decoded_limit);
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error));
        ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
        size_t frames = 0, framed_bytes = 0;
        while (receiver.phase == ViewTransferPhase::active) {
            EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
            const auto request = next();
            EXPECT_EQ(next().op, ViewTransferOp::none);
            ViewTransferMessage reply, duplicate;
            ASSERT_EQ(serve(wire(request), reply), ViewTransferStatus::ok);
            ASSERT_EQ(serve(request, duplicate), ViewTransferStatus::ok);
            EXPECT_EQ(reply, duplicate);
            framed_bytes += 48 + reply.payload.size();
            const auto status = receive(wire(reply));
            ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
            ++frames;
            ++now;
        }
        ASSERT_TRUE(std::holds_alternative<VariableViewSnapshot>(installed));
        EXPECT_EQ(std::get<VariableViewSnapshot>(installed), expected);
        EXPECT_EQ(frames, (raw_bytes + workspace_frame_decoded_limit - 1) / workspace_frame_decoded_limit);
        EXPECT_LT(framed_bytes, raw_bytes); // Repetitive fixture only; no production ratio.
        if (module) {
            RecordProperty("raw_variable_bytes", static_cast<int>(raw_bytes));
            RecordProperty("framed_variable_bytes", static_cast<int>(framed_bytes));
            RecordProperty("variable_frames", static_cast<int>(frames));
        }
        EXPECT_TRUE(receiver.bytes.empty());
        ViewTransferMessage reply;
        EXPECT_EQ(serve(wire(next()), reply), ViewTransferStatus::complete);
        EXPECT_TRUE(sender.bytes.empty());
    }
}

TEST_F(ViewTransfer, VariableFailuresPreserveThePreviousSnapshot)
{
    const ViewSnapshot source = view_test::variables();
    const auto start = [&] {
        EXPECT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error));
        EXPECT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error));
        EXPECT_EQ(receive(sender.begin), ViewTransferStatus::ok);
    };
    start();
    auto oversized = sender.begin;
    oversized.total = static_cast<uint32_t>(nw::scalar_variable_bytes_limit + 1);
    EXPECT_EQ(receive(oversized), ViewTransferStatus::invalid);
    start();
    auto stale = part();
    ++stale.key.context.world;
    EXPECT_EQ(receive(stale), ViewTransferStatus::stale);
    auto cancel = sender.begin;
    cancel.op = ViewTransferOp::cancel;
    EXPECT_EQ(receive(cancel), ViewTransferStatus::cancelled);
    start();
    now += view_transfer_lease_ms;
    EXPECT_EQ(receive(sender.begin), ViewTransferStatus::expired);
    start();
    ++sender.bytes[24]; // Inner sequence no longer matches the transfer key.
    EXPECT_EQ(receive(part()), ViewTransferStatus::invalid);
    EXPECT_TRUE(receiver.bytes.empty());
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
}

namespace {
TEST_F(ViewTransfer, TypedRecordsUsePacedTransferAndCompleteOnlyPublication)
{
    const auto values = record_test::values(257, 1024);
    const ViewSnapshot source = values;
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
    EXPECT_EQ(sender.begin.key.kind, ViewKind::information_records);
    EXPECT_GT(sender.bytes.size(), workspace_frame_decoded_limit);
    ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
    ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    size_t frames = 0;
    while (receiver.phase == ViewTransferPhase::active) {
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        const auto status = receive(wire(part()));
        ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        ++frames;
        ++now;
    }
    ASSERT_TRUE(std::holds_alternative<InformationRecordsView>(installed));
    EXPECT_EQ(std::get<InformationRecordsView>(installed), values);
    EXPECT_TRUE(validate_information_records(record_test::manifest(), record_test::request(), std::get<InformationRecordsView>(installed), error)) << error;
    EXPECT_GT(frames, 1u);
    ViewTransferMessage reply;
    EXPECT_EQ(serve(wire(next()), reply), ViewTransferStatus::complete);
    EXPECT_TRUE(sender.bytes.empty());
    EXPECT_TRUE(receiver.bytes.empty());
}

TEST_F(ViewTransfer, TypedRecordCancellationAndWrongContextPreservePriorView)
{
    const ViewSnapshot source = record_test::values(257, 1024);
    for (bool cancel : {false, true}) {
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
        if (!cancel) { sender.bytes[8] ^= 1; }
        ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
        ASSERT_EQ(receive(wire(part())), ViewTransferStatus::ok);
        if (cancel) {
            EXPECT_EQ(receive({ViewTransferOp::cancel, sender.begin.key, sender.begin.total}), ViewTransferStatus::cancelled);
        } else {
            while (receiver.phase == ViewTransferPhase::active) {
                const auto status = receive(wire(part()));
                ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::invalid);
            }
        }
        EXPECT_EQ(receiver.phase, ViewTransferPhase::failed);
        EXPECT_TRUE(receiver.bytes.empty());
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    }
}

AreaSpatialDelta spatial_delta(size_t count = 1)
{
    AreaSpatialDelta result{{456, 7, 13}, 12, view_test::area().view.area, {}};
    for (size_t i = 0; i < count; ++i) {
        result.objects.push_back({nw::ObjectHandle{nw::ObjectID{static_cast<uint32_t>(i + 2)}, nw::ObjectType::placeable, 1},
            {1, 2, 3}, {0, 1, 0}, {1, 1, 1}});
    }
    return result;
}

TEST_F(ViewTransfer, SpatialDeltasUseBoundedTransferAndFinalReceipt)
{
    for (const auto count : {size_t{1}, area_spatial_delta_rows_limit}) {
        const auto delta = spatial_delta(count);
        const ViewSnapshot source = delta;
        installed = view_test::object_root();
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        EXPECT_EQ(sender.begin.key.kind, ViewKind::area_spatial_delta);
        EXPECT_EQ(sender.begin.total, 52 + 44 * count);
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
        ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
        EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        const auto packet = wire(part());
        ASSERT_EQ(receive(packet), ViewTransferStatus::complete);
        ASSERT_TRUE(std::holds_alternative<AreaSpatialDelta>(installed));
        EXPECT_EQ(std::get<AreaSpatialDelta>(installed), delta);
        EXPECT_EQ(receive(packet), ViewTransferStatus::ok); // Duplicate final part is idempotent.
        EXPECT_EQ(std::get<AreaSpatialDelta>(installed), delta);
        ViewTransferMessage ignored;
        EXPECT_EQ(serve(wire(next()), ignored), ViewTransferStatus::complete);
        auto oversized = sender.begin;
        oversized.total = area_spatial_delta_bytes_limit + 1;
        EXPECT_FALSE(valid_view_transfer_message(oversized, error));
    }
}

TEST_F(ViewTransfer, SpatialDeltaFailuresPreserveInstalledOutputAndDoNotGrantInterest)
{
    for (int mode = 0; mode < 5; ++mode) {
        SCOPED_TRACE(mode);
        const ViewSnapshot source = spatial_delta();
        const auto prior = view_test::object_root();
        installed = prior;
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
        if (mode == 2) { sender.bytes[8] ^= 1; } // Inner context differs from admitted transfer.
        auto begin = sender.begin;
        if (mode == 4) {
            begin.total = area_spatial_delta_bytes_limit + 1;
            EXPECT_EQ(receive(begin), ViewTransferStatus::invalid);
        } else {
            ASSERT_EQ(receive(wire(begin)), ViewTransferStatus::ok);
            if (mode == 0) {
                EXPECT_EQ(receive({ViewTransferOp::cancel, begin.key, begin.total}), ViewTransferStatus::cancelled);
            } else {
                auto packet = wire(part());
                if (mode == 1) { now += view_transfer_lease_ms; }
                if (mode == 3) { packet.key.context.sequence++; }
                EXPECT_EQ(receive(packet), mode == 1 ? ViewTransferStatus::expired : mode == 3 ? ViewTransferStatus::stale
                                                                                               : ViewTransferStatus::invalid);
            }
        }
        ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        EXPECT_EQ(std::get<ObjectViewSnapshot>(installed), prior);
        if (mode != 3) { EXPECT_TRUE(receiver.bytes.empty()); }
    }
    ViewInterestMessage interest{ViewInterestOp::open, {ViewKind::area, {456, 0, 0}}, 1, view_test::area().view.area};
    std::string encoded;
    ASSERT_TRUE(encode_view_interests({&interest, 1}, {&encoded, 1}, error)) << error;
    interest.key.kind = ViewKind::area_spatial_delta;
    const auto prior = encoded;
    EXPECT_FALSE(encode_view_interests({&interest, 1}, {&encoded, 1}, error));
    EXPECT_EQ(encoded, prior);
}

TEST_F(ViewTransfer, TileDeltasUseBoundedTransferAndFinalReceipt)
{
    for (const auto count : {size_t{1}, area_tile_delta_rows_limit}) {
        AreaTileDelta delta{{456, 7, 13}, 12, view_test::area().view.area, {}};
        for (size_t i = 0; i < count; ++i) {
            delta.tiles.push_back({static_cast<uint32_t>(i), {3, -2, 1, 1, 2, 3, 4, 5, 6, 7}});
        }
        const ViewSnapshot source = delta;
        installed = view_test::object_root();
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        EXPECT_EQ(sender.begin.key.kind, ViewKind::area_tile_delta);
        EXPECT_EQ(sender.begin.total, 52 + 23 * count);
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
        ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
        ViewTransferMessage packet;
        do {
            EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
            packet = wire(part());
            const auto status = receive(packet);
            ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        } while (receiver.phase != ViewTransferPhase::complete);
        ASSERT_TRUE(std::holds_alternative<AreaTileDelta>(installed));
        EXPECT_EQ(std::get<AreaTileDelta>(installed), delta);
        EXPECT_EQ(receive(packet), ViewTransferStatus::ok);
        EXPECT_EQ(std::get<AreaTileDelta>(installed), delta);
        ViewTransferMessage ignored;
        EXPECT_EQ(serve(wire(next()), ignored), ViewTransferStatus::complete);
        auto oversized = sender.begin;
        oversized.total = area_tile_delta_bytes_limit + 1;
        EXPECT_FALSE(valid_view_transfer_message(oversized, error));
    }
}

TEST_F(ViewTransfer, TileDeltaFailuresPreserveInstalledOutputAndDoNotGrantInterest)
{
    for (int mode = 0; mode < 5; ++mode) {
        SCOPED_TRACE(mode);
        const ViewSnapshot source = AreaTileDelta{{456, 7, 13}, 12, view_test::area().view.area,
            {{0, {3, -2, 1, 1, 2, 3, 4, 5, 6, 7}}}};
        const auto prior = view_test::object_root();
        installed = prior;
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
        if (mode == 2) { sender.bytes[8] ^= 1; }
        auto begin = sender.begin;
        if (mode == 4) {
            begin.total = area_tile_delta_bytes_limit + 1;
            EXPECT_EQ(receive(begin), ViewTransferStatus::invalid);
        } else {
            ASSERT_EQ(receive(wire(begin)), ViewTransferStatus::ok);
            if (mode == 0) {
                EXPECT_EQ(receive({ViewTransferOp::cancel, begin.key, begin.total}), ViewTransferStatus::cancelled);
            } else {
                auto packet = wire(part());
                if (mode == 1) { now += view_transfer_lease_ms; }
                if (mode == 3) { packet.key.context.sequence++; }
                EXPECT_EQ(receive(packet), mode == 1 ? ViewTransferStatus::expired : mode == 3 ? ViewTransferStatus::stale
                                                                                               : ViewTransferStatus::invalid);
            }
        }
        ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        EXPECT_EQ(std::get<ObjectViewSnapshot>(installed), prior);
        if (mode != 3) { EXPECT_TRUE(receiver.bytes.empty()); }
    }
    ViewInterestMessage interest{ViewInterestOp::open, {ViewKind::area_tile_delta, {456, 0, 0}}, 1, view_test::area().view.area};
    std::string encoded = "preserved";
    EXPECT_FALSE(encode_view_interests({&interest, 1}, {&encoded, 1}, error));
    EXPECT_EQ(encoded, "preserved");
}

TEST_F(ViewTransfer, MembershipControlsAndAreaOptInUseExplicitVersions)
{
    for (const auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close, ViewInterestOp::closed, ViewInterestOp::resync}) {
        ViewInterestMessage message{op, {ViewKind::area_membership_delta, {456, 7, 13}}, 3, view_test::area().view.area};
        if (op == ViewInterestOp::resync) { message.status = ViewInterestStatus::stale; }
        std::string bytes;
        ASSERT_TRUE(encode_view_interests({&message, 1}, {&bytes, 1}, error)) << error;
        EXPECT_EQ(uint8_t(bytes[4]), view_interest_version);
        const std::string_view wire = bytes;
        ViewInterestMessage decoded;
        ASSERT_TRUE(decode_view_interests({&wire, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(decoded, message);
    }
    ViewInterestMessage open{ViewInterestOp::open, {ViewKind::area, {456, 0, 0}}, 1, view_test::area().view.area};
    open.spatial_updates = open.tile_updates = open.membership_updates = true;
    std::string bytes;
    ASSERT_TRUE(encode_view_interests({&open, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[4]), view_interest_version);
    EXPECT_EQ(uint8_t(bytes[48]), 0x0eu);
    const std::string_view wire = bytes;
    ViewInterestMessage decoded;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, open);
    open.tile_updates = false;
    EXPECT_FALSE(valid_view_interest(open, error));
    open.tile_updates = true;
    open.key.kind = ViewKind::area_membership_delta;
    EXPECT_FALSE(valid_view_interest(open, error));
}

TEST_F(ViewTransfer, MembershipDeltasUseBoundedTransferAndFinalReceipt)
{
    for (const bool large : {false, true}) {
        AreaMembershipDelta delta{{456, 7, 13}, 12, view_test::area().view.area};
        delta.removed = {nw::ObjectHandle{nw::ObjectID{2}, nw::ObjectType::item, 1}};
        if (large) {
            auto& object = delta.inserted.objects.emplace_back();
            object.object = nw::ObjectHandle{nw::ObjectID{3}, nw::ObjectType::placeable, 1};
            object.models.count = 2048;
            delta.inserted.models.resize(object.models.count);
            for (auto& model : delta.inserted.models) {
                model.model = "a_model_resource";
            }
        }
        const ViewSnapshot source = delta;
        installed = view_test::object_root();
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        EXPECT_EQ(sender.begin.key.kind, ViewKind::area_membership_delta);
        if (large) {
            EXPECT_GT(sender.begin.total, workspace_frame_decoded_limit);
        } else {
            EXPECT_EQ(sender.begin.total, 76u);
        }
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
        ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
        ViewTransferMessage packet;
        do {
            EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
            packet = wire(part());
            const auto status = receive(packet);
            ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        } while (receiver.phase != ViewTransferPhase::complete);
        ASSERT_TRUE(std::holds_alternative<AreaMembershipDelta>(installed));
        EXPECT_EQ(std::get<AreaMembershipDelta>(installed), delta);
        EXPECT_EQ(receive(packet), ViewTransferStatus::ok);
        EXPECT_EQ(std::get<AreaMembershipDelta>(installed), delta);
        ViewTransferMessage ignored;
        EXPECT_EQ(serve(wire(next()), ignored), ViewTransferStatus::complete);
        auto oversized = sender.begin;
        oversized.total = area_membership_delta_bytes_limit + 1;
        EXPECT_FALSE(valid_view_transfer_message(oversized, error));
    }
}

TEST_F(ViewTransfer, MembershipDeltaFailuresPreserveInstalledOutputAndDoNotGrantInterest)
{
    for (int mode = 0; mode < 5; ++mode) {
        SCOPED_TRACE(mode);
        const ViewSnapshot source = AreaMembershipDelta{{456, 7, 13}, 12, view_test::area().view.area,
            {nw::ObjectHandle{nw::ObjectID{2}, nw::ObjectType::item, 1}}};
        const auto prior = view_test::object_root();
        installed = prior;
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
        if (mode == 2) { sender.bytes[8] ^= 1; }
        auto begin = sender.begin;
        if (mode == 4) {
            begin.total = area_membership_delta_bytes_limit + 1;
            EXPECT_EQ(receive(begin), ViewTransferStatus::invalid);
        } else {
            ASSERT_EQ(receive(wire(begin)), ViewTransferStatus::ok);
            if (mode == 0) {
                EXPECT_EQ(receive({ViewTransferOp::cancel, begin.key, begin.total}), ViewTransferStatus::cancelled);
            } else {
                auto packet = wire(part());
                if (mode == 1) { now += view_transfer_lease_ms; }
                if (mode == 3) { packet.key.context.sequence++; }
                EXPECT_EQ(receive(packet), mode == 1 ? ViewTransferStatus::expired : mode == 3 ? ViewTransferStatus::stale
                                                                                               : ViewTransferStatus::invalid);
            }
        }
        ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
        EXPECT_EQ(std::get<ObjectViewSnapshot>(installed), prior);
        if (mode != 3) { EXPECT_TRUE(receiver.bytes.empty()); }
    }
    ViewInterestMessage interest{ViewInterestOp::open, {ViewKind::area_membership_delta, {456, 0, 0}}, 1, view_test::area().view.area};
    std::string encoded = "preserved";
    EXPECT_FALSE(encode_view_interests({&interest, 1}, {&encoded, 1}, error));
    EXPECT_EQ(encoded, "preserved");
}

TEST(ViewInterest, TileControlsRequireDedicatedVersionAndAreaScope)
{
    std::string error;
    for (const bool toolset : {false, true}) {
        for (const auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close,
                 ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
            ViewInterestMessage message{op, {ViewKind::area_tile_delta, {456, 7, 13}}, 3, view_test::area().view.area, toolset};
            if (op == ViewInterestOp::rejected || op == ViewInterestOp::resync) { message.status = ViewInterestStatus::stale; }
            std::string wire;
            ASSERT_TRUE(encode_view_interests({&message, 1}, {&wire, 1}, error)) << error;
            ASSERT_EQ(wire.size(), 54u);
            EXPECT_EQ(static_cast<uint8_t>(wire[4]), view_interest_version);
            const std::string_view bytes = wire;
            ViewInterestMessage decoded;
            ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&decoded, 1}, error)) << error;
            EXPECT_EQ(decoded, message);
            for (size_t size = 0; size < wire.size(); ++size) {
                const std::string_view partial{wire.data(), size};
                EXPECT_FALSE(decode_view_interests({&partial, 1}, {&decoded, 1}, error));
                EXPECT_EQ(decoded, message);
            }
            for (const uint8_t version : {uint8_t{0}, uint8_t{2}, uint8_t{18}}) {
                auto invalid = wire;
                invalid[4] = static_cast<char>(version);
                const std::string_view bad = invalid;
                EXPECT_FALSE(decode_view_interests({&bad, 1}, {&decoded, 1}, error));
                EXPECT_EQ(decoded, message);
            }
            auto invalid = message;
            invalid.object = view_test::object_root().object;
            invalid.area = nw::ObjectHandle{};
            EXPECT_FALSE(valid_view_interest(invalid, error));
            invalid = message;
            invalid.spatial_updates = invalid.tile_updates = true;
            EXPECT_FALSE(valid_view_interest(invalid, error));
        }
    }
}

TEST_F(ViewTransfer, StreamingWindowPushesSmallAndLargeSnapshotsWithoutStopAndWait)
{
    // 1. Small snapshot (<= window) completes in a single push burst with zero mid-transfer requests.
    const ObjectViewSnapshot identity{{456, 7, 12}, view_test::item_icons().icons.items[0].item, 3, 1};
    const ViewSnapshot small_source = identity;
    ASSERT_TRUE(prepare_view_sends({&small_source, 1}, {&sender, 1}, now, error)) << error;
    sender.window_bytes = view_transfer_stream_window_bytes;
    ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
    receiver.window_bytes = view_transfer_stream_window_bytes;
    ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    ViewTransferMessage pushed;
    ViewTransferStatus status;
    ASSERT_TRUE(advance_view_sends({&sender, 1}, {&pushed, 1}, {&status, 1}, now));
    ASSERT_EQ(status, ViewTransferStatus::ok);
    ASSERT_EQ(pushed.op, ViewTransferOp::part);
    ASSERT_EQ(receive(wire(pushed)), ViewTransferStatus::complete);
    ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(installed));
    EXPECT_EQ(std::get<ObjectViewSnapshot>(installed), identity);
    // Final receipt completes sender.
    const auto small_receipt = wire(next());
    EXPECT_EQ(small_receipt.op, ViewTransferOp::request);
    EXPECT_EQ(small_receipt.offset, small_receipt.total);
    ViewTransferMessage ignored;
    EXPECT_EQ(serve(small_receipt, ignored), ViewTransferStatus::complete);
    EXPECT_EQ(ignored.op, ViewTransferOp::none);
    EXPECT_TRUE(sender.bytes.empty());

    // 2. Multi-MiB snapshot streams in sliding windows and emits credit only every window/2.
    const auto visuals = view_test::object_visuals(true);
    const ViewSnapshot large_source = visuals;
    installed = std::monostate{};
    ASSERT_TRUE(prepare_view_sends({&large_source, 1}, {&sender, 1}, now, error)) << error;
    sender.window_bytes = view_transfer_stream_window_bytes;
    ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
    receiver.window_bytes = view_transfer_stream_window_bytes;
    ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);

    size_t parts = 0;
    size_t credit_messages = 0;
    while (receiver.phase == ViewTransferPhase::active) {
        size_t burst = 0;
        while (true) {
            ASSERT_TRUE(advance_view_sends({&sender, 1}, {&pushed, 1}, {&status, 1}, now));
            ASSERT_EQ(status, ViewTransferStatus::ok);
            if (pushed.op == ViewTransferOp::none) { break; }
            ++burst;
            ++parts;
            const auto rstatus = receive(wire(pushed));
            ASSERT_TRUE(rstatus == ViewTransferStatus::ok || rstatus == ViewTransferStatus::complete);
            if (rstatus == ViewTransferStatus::complete) { break; }
        }
        ASSERT_GT(burst, 0u);
        if (receiver.phase == ViewTransferPhase::active) {
            const auto credit = wire(next());
            ASSERT_EQ(credit.op, ViewTransferOp::request);
            EXPECT_LT(credit.offset, credit.total);
            ++credit_messages;
            EXPECT_EQ(serve(credit, ignored), ViewTransferStatus::ok);
            EXPECT_EQ(ignored.op, ViewTransferOp::none);
        }
    }
    ASSERT_TRUE(std::holds_alternative<ObjectVisualSnapshot>(installed));
    EXPECT_EQ(std::get<ObjectVisualSnapshot>(installed), visuals);
    EXPECT_GT(parts, 100u);
    EXPECT_LT(credit_messages * 2u, parts); // At most 1 credit per 4+ chunks instead of 1 per chunk.
    const auto final_receipt = wire(next());
    EXPECT_EQ(final_receipt.offset, final_receipt.total);
    EXPECT_EQ(serve(final_receipt, ignored), ViewTransferStatus::complete);
    EXPECT_TRUE(sender.bytes.empty());

    // 3. Out-of-window push, premature receipt, and regressive credit fail closed.
    ASSERT_TRUE(prepare_view_sends({&large_source, 1}, {&sender, 1}, now, error)) << error;
    sender.window_bytes = view_transfer_stream_window_bytes;
    ASSERT_TRUE(expect_view_receives({&sender.begin.key, 1}, {&receiver, 1}, now, error)) << error;
    receiver.window_bytes = view_transfer_stream_window_bytes;
    ASSERT_EQ(receive(wire(sender.begin)), ViewTransferStatus::ok);
    ASSERT_TRUE(advance_view_sends({&sender, 1}, {&pushed, 1}, {&status, 1}, now));
    ASSERT_EQ(pushed.op, ViewTransferOp::part);
    // Premature receipt before full stream was sent fails sender.
    ViewTransferMessage premature = sender.begin;
    premature.op = ViewTransferOp::request;
    premature.offset = premature.total;
    EXPECT_EQ(serve(premature, ignored), ViewTransferStatus::invalid);
    EXPECT_TRUE(sender.bytes.empty());
}

TEST(ViewInterest, CombinedAreaUpdatesRequireExplicitFlags)
{
    std::string error;
    for (const auto op : {ViewInterestOp::open, ViewInterestOp::accepted, ViewInterestOp::applied,
             ViewInterestOp::close, ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
        ViewInterestMessage message{op, {ViewKind::area, {456, 7, 13}}, 3, view_test::area().view.area};
        if (op == ViewInterestOp::open) { message.key.context.subscription = message.key.context.sequence = 0; }
        if (op == ViewInterestOp::rejected || op == ViewInterestOp::resync) { message.status = ViewInterestStatus::stale; }
        message.spatial_updates = message.tile_updates = true;
        std::string wire;
        ASSERT_TRUE(encode_view_interests({&message, 1}, {&wire, 1}, error)) << error;
        ASSERT_EQ(wire.size(), 54u);
        EXPECT_EQ(static_cast<uint8_t>(wire[4]), view_interest_version);
        EXPECT_EQ(static_cast<uint8_t>(wire[48]), 0x06u);
        const std::string_view bytes = wire;
        ViewInterestMessage decoded;
        ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(decoded, message);
        for (const uint8_t flags : {uint8_t{0x00u}, uint8_t{0x02u}}) {
            auto subset = wire;
            subset[48] = static_cast<char>(flags);
            const std::string_view subset_bytes = subset;
            ASSERT_TRUE(decode_view_interests({&subset_bytes, 1}, {&decoded, 1}, error)) << error;
            EXPECT_FALSE(decoded.tile_updates);
            EXPECT_EQ(decoded.spatial_updates, flags == 0x02u);
        }
        message.spatial_updates = false;
        const auto prior = wire;
        EXPECT_FALSE(encode_view_interests({&message, 1}, {&wire, 1}, error));
        EXPECT_EQ(wire, prior);
    }
}

} // namespace
