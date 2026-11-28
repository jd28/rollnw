#include <nw/server/workspace_compression.hpp>

#include <gtest/gtest.h>

#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

#include <algorithm>
#include <array>
#include <memory>
#include <random>
#include <utility>
#include <vector>

namespace {
using namespace nw::server;

std::string encoded(std::string_view bytes)
{
    std::array<std::string, 1> output;
    std::array<WorkspaceFrameStatus, 1> status;
    EXPECT_TRUE(encode_workspace_frames(std::array{bytes}, output, status));
    EXPECT_EQ(status[0], WorkspaceFrameStatus::ok);
    return std::move(output[0]);
}

std::string foreign_frame(std::string_view bytes, bool content_size, bool checksum)
{
    std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> ctx{ZSTD_createCCtx(), ZSTD_freeCCtx};
    EXPECT_TRUE(ctx);
    if (!ctx) { return {}; }
    EXPECT_FALSE(ZSTD_isError(ZSTD_CCtx_setParameter(ctx.get(), ZSTD_c_contentSizeFlag, content_size)));
    EXPECT_FALSE(ZSTD_isError(ZSTD_CCtx_setParameter(ctx.get(), ZSTD_c_checksumFlag, checksum)));
    std::string out(ZSTD_compressBound(bytes.size()), '\0');
    const auto size = ZSTD_compress2(ctx.get(), out.data(), out.size(), bytes.data(), bytes.size());
    EXPECT_FALSE(ZSTD_isError(size));
    if (ZSTD_isError(size)) { return {}; }
    out.resize(size);
    return out;
}

void expect_rejected(std::string_view frame)
{
    std::array<std::string, 1> output{"previous"};
    std::array<WorkspaceFrameStatus, 1> status{WorkspaceFrameStatus::ok};
    EXPECT_FALSE(decode_workspace_frames(std::array{frame}, output, status));
    EXPECT_TRUE(output[0].empty());
    EXPECT_EQ(status[0], WorkspaceFrameStatus::invalid);
}

} // namespace

TEST(WorkspaceCompression, RoundTripsBinaryEmptyAndMaximumFrames)
{
    std::string random(workspace_frame_decoded_limit, '\0');
    std::mt19937 generator{42};
    for (auto& byte : random) {
        byte = static_cast<char>(generator() & 0xffu);
    }
    const std::array<std::string, 4> inputs{"", std::string{"a\0b\xff", 4},
        std::string(workspace_frame_decoded_limit, 'x'), random};
    std::array<std::string_view, 4> views;
    for (size_t i = 0; i < inputs.size(); ++i) {
        views[i] = inputs[i];
    }
    std::array<std::string, 4> frames, decoded;
    std::array<WorkspaceFrameStatus, 4> status;
    ASSERT_TRUE(encode_workspace_frames(views, frames, status));
    for (size_t i = 0; i < frames.size(); ++i) {
        EXPECT_EQ(status[i], WorkspaceFrameStatus::ok);
        EXPECT_LE(frames[i].size(), workspace_frame_wire_limit);
        ZSTD_frameHeader header{};
        ASSERT_EQ(ZSTD_getFrameHeader(&header, frames[i].data(), frames[i].size()), 0u);
        EXPECT_EQ(header.frameContentSize, inputs[i].size());
        EXPECT_LE(header.windowSize, workspace_frame_window_limit);
        EXPECT_EQ(header.checksumFlag, 1u);
        EXPECT_EQ(header.dictID, 0u);
        views[i] = frames[i];
    }
    EXPECT_LT(frames[2].size(), inputs[2].size());
    EXPECT_GT(frames[3].size(), inputs[3].size()); // Zstd's raw blocks, bounded overhead.
    ASSERT_TRUE(decode_workspace_frames(views, decoded, status));
    EXPECT_EQ(decoded, inputs);
    EXPECT_LE(ZSTD_compressBound(workspace_frame_decoded_limit), workspace_frame_wire_limit);
}

TEST(WorkspaceCompression, BatchLimitsAndCapacitiesLeaveOutputsUntouched)
{
    ASSERT_TRUE(encode_workspace_frames({}, {}, {}));
    ASSERT_TRUE(decode_workspace_frames({}, {}, {}));
    const std::array input{std::string_view{"test"}};
    std::array<std::string, 1> output{"previous"};
    std::array<WorkspaceFrameStatus, 1> status{WorkspaceFrameStatus::ok};
    EXPECT_FALSE(encode_workspace_frames(input, output, {}));
    EXPECT_FALSE(decode_workspace_frames(input, output, {}));
    EXPECT_EQ(output[0], "previous");
    EXPECT_FALSE(encode_workspace_frames(input, {}, status));
    EXPECT_FALSE(decode_workspace_frames(input, {}, status));
    EXPECT_EQ(status[0], WorkspaceFrameStatus::ok);
    std::array<std::string_view, workspace_frame_batch_limit + 1> too_many;
    std::array<std::string, workspace_frame_batch_limit + 1> untouched;
    untouched.fill("previous");
    std::array<WorkspaceFrameStatus, workspace_frame_batch_limit + 1> statuses;
    statuses.fill(WorkspaceFrameStatus::ok);
    EXPECT_FALSE(encode_workspace_frames(too_many, untouched, statuses));
    EXPECT_FALSE(decode_workspace_frames(too_many, untouched, statuses));
    for (size_t i = 0; i < untouched.size(); ++i) {
        EXPECT_EQ(untouched[i], "previous");
        EXPECT_EQ(statuses[i], WorkspaceFrameStatus::ok);
    }
    EXPECT_TRUE(encode_workspace_frames(std::span{too_many}.first(workspace_frame_batch_limit),
        std::span{untouched}.first(workspace_frame_batch_limit), std::span{statuses}.first(workspace_frame_batch_limit)));
}

TEST(WorkspaceCompression, MixedBatchesIsolateFailuresAndAllowAliasedInputs)
{
    const std::string oversized(workspace_frame_decoded_limit + 1, 'x');
    const std::array inputs{std::string_view{"first"}, std::string_view{oversized}, std::string_view{"last"}};
    std::array<std::string, 3> output;
    std::array<WorkspaceFrameStatus, 3> status;
    EXPECT_FALSE(encode_workspace_frames(inputs, output, status));
    EXPECT_EQ(status[0], WorkspaceFrameStatus::ok);
    EXPECT_EQ(status[1], WorkspaceFrameStatus::invalid);
    EXPECT_EQ(status[2], WorkspaceFrameStatus::ok);
    EXPECT_TRUE(output[1].empty());
    // Reversed views alias other output rows: publish only after all input reads.
    const std::array views{std::string_view{output[2]}, std::string_view{output[1]}, std::string_view{output[0]}};
    EXPECT_FALSE(decode_workspace_frames(views, output, status));
    EXPECT_EQ(output[0], "last");
    EXPECT_TRUE(output[1].empty());
    EXPECT_EQ(output[2], "first");
    EXPECT_EQ(status[1], WorkspaceFrameStatus::invalid);
    const std::array aliases{std::string_view{output[2]}, std::string_view{output[1]}, std::string_view{output[0]}};
    ASSERT_TRUE(encode_workspace_frames(aliases, output, status));
    const std::array encoded_views{std::string_view{output[0]}, std::string_view{output[1]}, std::string_view{output[2]}};
    ASSERT_TRUE(decode_workspace_frames(encoded_views, output, status));
    EXPECT_EQ(output[0], "first");
    EXPECT_TRUE(output[1].empty());
    EXPECT_EQ(output[2], "last");

    auto corrupt = encoded("damaged middle frame");
    corrupt.back() ^= 1;
    const auto valid = encoded("after corruption");
    const std::array damaged_batch{std::string_view{valid}, std::string_view{corrupt}, std::string_view{valid}};
    EXPECT_FALSE(decode_workspace_frames(damaged_batch, output, status));
    EXPECT_EQ(status[0], WorkspaceFrameStatus::ok);
    EXPECT_EQ(status[1], WorkspaceFrameStatus::invalid);
    EXPECT_EQ(status[2], WorkspaceFrameStatus::ok);
    EXPECT_EQ(output[0], "after corruption");
    EXPECT_TRUE(output[1].empty());
    EXPECT_EQ(output[2], "after corruption");
}

TEST(WorkspaceCompression, RejectsTruncatedCorruptAndExtraFrames)
{
    const auto frame = encoded(std::string(workspace_frame_decoded_limit, 'a'));
    ASSERT_FALSE(frame.empty());
    for (size_t i = 0; i < frame.size(); ++i) {
        SCOPED_TRACE(i);
        expect_rejected(std::string_view{frame}.substr(0, i));
    }
    expect_rejected(frame + "trailing");
    expect_rejected(frame + frame);
    auto corrupt = frame;
    corrupt.back() ^= 0x01;
    expect_rejected(corrupt);
    corrupt = frame;
    corrupt[0] ^= 0x01;
    expect_rejected(corrupt);
    expect_rejected(std::string(workspace_frame_wire_limit + 1, '\0'));
}

TEST(WorkspaceCompression, RejectsUnknownOrOversizedDecodedSizeAndMissingChecksum)
{
    expect_rejected(foreign_frame("known but unchecked", true, false));
    const auto unknown = foreign_frame("unknown content size", false, true);
    EXPECT_EQ(ZSTD_getFrameContentSize(unknown.data(), unknown.size()), ZSTD_CONTENTSIZE_UNKNOWN);
    expect_rejected(unknown);
    const auto oversized = foreign_frame(std::string(workspace_frame_decoded_limit + 1, 'x'), true, true);
    ASSERT_LT(oversized.size(), workspace_frame_wire_limit);
    expect_rejected(oversized);
}

TEST(WorkspaceCompression, RejectsSkippableDictionaryAndLargeWindowHeaders)
{
    // Standard Zstd skippable frame with a zero-length payload.
    const std::string skippable{"\x50\x2a\x4d\x18\0\0\0\0", 8};
    expect_rejected(skippable);

    auto dictionary = encoded("dictionary test");
    ASSERT_GT(dictionary.size(), 6u);
    ASSERT_NE(static_cast<uint8_t>(dictionary[4]) & 0x20u, 0u); // Single-segment header.
    dictionary[4] |= 0x01;                                      // One-byte dictionary ID precedes content size.
    dictionary.insert(5, 1, '\x01');
    ZSTD_frameHeader header{};
    ASSERT_EQ(ZSTD_getFrameHeader(&header, dictionary.data(), dictionary.size()), 0u);
    EXPECT_EQ(header.dictID, 1u);
    expect_rejected(dictionary);

    // Known 1-byte content, 1-MiB window. Rejected at the header, before allocation.
    const std::string large_window{"\x28\xb5\x2f\xfd\x84\x50\x01\0\0\0", 10};
    ASSERT_EQ(ZSTD_getFrameHeader(&header, large_window.data(), large_window.size()), 0u);
    ASSERT_GT(header.windowSize, workspace_frame_window_limit);
    EXPECT_EQ(header.frameContentSize, 1u);
    expect_rejected(large_window);
}

TEST(WorkspaceCompression, MoreThanFourMiBUsesIndependentPacedBatches)
{
    const std::string source(4'291'754, 'x');
    std::vector<std::string_view> chunks;
    for (size_t offset = 0; offset < source.size(); offset += workspace_frame_decoded_limit) {
        chunks.push_back(std::string_view{source}.substr(offset, workspace_frame_decoded_limit));
    }
    size_t copied = 0;
    for (size_t offset = 0; offset < chunks.size(); offset += workspace_frame_batch_limit) {
        const auto batch = std::span{chunks}.subspan(offset, std::min(workspace_frame_batch_limit, chunks.size() - offset));
        std::vector<std::string> frames(batch.size()), decoded(batch.size());
        std::vector<WorkspaceFrameStatus> status(batch.size());
        ASSERT_TRUE(encode_workspace_frames(batch, frames, status));
        std::vector<std::string_view> views;
        for (const auto& frame : frames) {
            views.push_back(frame);
        }
        ASSERT_TRUE(decode_workspace_frames(views, decoded, status));
        for (size_t i = 0; i < decoded.size(); ++i) {
            EXPECT_EQ(decoded[i], batch[i]);
            copied += decoded[i].size();
        }
    }
    EXPECT_EQ(copied, source.size());
}
