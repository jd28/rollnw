#include "workspace_compression.hpp"

#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

#include <array>
#include <exception>
#include <memory>
#include <utility>

namespace nw::server {
namespace {

using EncoderContext = std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)>;
using DecoderContext = std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)>;

bool valid_batch(size_t input, size_t output, size_t results)
{
    return input <= workspace_frame_batch_limit && input == output && input == results;
}

bool decoded_size(std::string_view input, size_t& size)
{
    if (input.empty() || input.size() > workspace_frame_wire_limit) { return false; }
    ZSTD_frameHeader header{};
    if (ZSTD_getFrameHeader(&header, input.data(), input.size()) != 0
        || header.frameType != ZSTD_frame
        || header.frameContentSize > workspace_frame_decoded_limit
        || header.windowSize > workspace_frame_window_limit
        || header.dictID != 0 || header.checksumFlag != 1) {
        return false;
    }
    const auto extent = ZSTD_findFrameCompressedSize(input.data(), input.size());
    if (ZSTD_isError(extent) || extent != input.size()) { return false; }
    size = static_cast<size_t>(header.frameContentSize);
    return true;
}

bool publish_frames(std::span<std::string> staged,
    std::span<const WorkspaceFrameStatus> statuses,
    std::span<std::string> output, std::span<WorkspaceFrameStatus> results)
{
    bool ok = true;
    for (size_t i = 0; i < output.size(); ++i) {
        output[i] = std::move(staged[i]);
        results[i] = statuses[i];
        ok = ok && results[i] == WorkspaceFrameStatus::ok;
    }
    return ok;
}

} // namespace

bool encode_workspace_frames(std::span<const std::string_view> input,
    std::span<std::string> output, std::span<WorkspaceFrameStatus> results)
{
    if (!valid_batch(input.size(), output.size(), results.size())) { return false; }
    if (input.empty()) { return true; }
    std::array<std::string, workspace_frame_batch_limit> staged;
    std::array<WorkspaceFrameStatus, workspace_frame_batch_limit> statuses;
    statuses.fill(WorkspaceFrameStatus::codec_failure);
    EncoderContext encoder{ZSTD_createCCtx(), ZSTD_freeCCtx};
    const bool ready = encoder
        && !ZSTD_isError(ZSTD_CCtx_setParameter(encoder.get(), ZSTD_c_compressionLevel, 3))
        && !ZSTD_isError(ZSTD_CCtx_setParameter(encoder.get(), ZSTD_c_windowLog, 15))
        && !ZSTD_isError(ZSTD_CCtx_setParameter(encoder.get(), ZSTD_c_contentSizeFlag, 1))
        && !ZSTD_isError(ZSTD_CCtx_setParameter(encoder.get(), ZSTD_c_checksumFlag, 1));
    if (ready) {
        for (size_t i = 0; i < input.size(); ++i) {
            if (input[i].size() > workspace_frame_decoded_limit) {
                statuses[i] = WorkspaceFrameStatus::invalid;
                continue;
            }
            try {
                const auto bound = ZSTD_compressBound(input[i].size());
                if (bound > workspace_frame_wire_limit) { continue; }
                staged[i].resize(bound);
                const auto size = ZSTD_compress2(encoder.get(), staged[i].data(), staged[i].size(),
                    input[i].data(), input[i].size());
                if (ZSTD_isError(size)) {
                    staged[i].clear();
                    continue;
                }
                staged[i].resize(size);
                statuses[i] = WorkspaceFrameStatus::ok;
            } catch (const std::exception&) {
                staged[i].clear();
            }
        }
    }
    return publish_frames(staged, statuses, output, results);
}

bool decode_workspace_frames(std::span<const std::string_view> input,
    std::span<std::string> output, std::span<WorkspaceFrameStatus> results)
{
    if (!valid_batch(input.size(), output.size(), results.size())) { return false; }
    if (input.empty()) { return true; }
    std::array<std::string, workspace_frame_batch_limit> staged;
    std::array<WorkspaceFrameStatus, workspace_frame_batch_limit> statuses;
    statuses.fill(WorkspaceFrameStatus::codec_failure);
    DecoderContext decoder{ZSTD_createDCtx(), ZSTD_freeDCtx};
    if (decoder) {
        for (size_t i = 0; i < input.size(); ++i) {
            size_t expected = 0;
            if (!decoded_size(input[i], expected)) {
                statuses[i] = WorkspaceFrameStatus::invalid;
                continue;
            }
            try {
                staged[i].resize(expected);
                const auto size = ZSTD_decompressDCtx(decoder.get(), staged[i].data(), staged[i].size(),
                    input[i].data(), input[i].size());
                if (ZSTD_isError(size) || size != expected) {
                    staged[i].clear();
                    statuses[i] = WorkspaceFrameStatus::invalid;
                    continue;
                }
                statuses[i] = WorkspaceFrameStatus::ok;
            } catch (const std::exception&) {
                staged[i].clear();
            }
        }
    }
    return publish_frames(staged, statuses, output, results);
}

} // namespace nw::server
