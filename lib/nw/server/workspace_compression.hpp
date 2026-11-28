#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace nw::server {

constexpr size_t workspace_frame_decoded_limit = 24 * 1024;
constexpr size_t workspace_frame_wire_limit = workspace_frame_decoded_limit + 256;
constexpr size_t workspace_frame_window_limit = 32 * 1024;
constexpr size_t workspace_frame_batch_limit = 16;

enum class WorkspaceFrameStatus : uint8_t { ok,
    invalid,
    codec_failure };

// Borrowed binary byte spans -> owned independent standard Zstd frames (level 3,
// content size + checksum, no dictionary). Zstd raw blocks handle incompressible
// input. One context per batch, reused across rows; no retained codec state.
// Empty bytes/batches are valid. Capacity mismatch or >16 rows rejects without
// changing outputs/statuses. Other errors clear only the affected output row.
// Returns true only if every row succeeds. Publication follows all input reads,
// so input may alias old output storage. Strings may contain embedded zero bytes.
bool encode_workspace_frames(std::span<const std::string_view> input,
    std::span<std::string> output, std::span<WorkspaceFrameStatus> results);

// Rejects unknown/oversized content or windows, dictionaries, missing checksums,
// skippable/truncated/corrupt/concatenated frames and trailing bytes. Header and
// extent checks precede allocation; each decoded row is at most 24 KiB. Partial
// output is never published. Same batch ownership/error contract as encoding.
// Callers validate outer identity/schema/offset/total before decoding, pace sends
// and publish only complete validated views. This codec supplies none of those
// transfer semantics and does not make arbitrary bytes an admitted view.
bool decode_workspace_frames(std::span<const std::string_view> input,
    std::span<std::string> output, std::span<WorkspaceFrameStatus> results);

} // namespace nw::server
