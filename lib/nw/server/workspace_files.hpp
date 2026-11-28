#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

#include <nlohmann/json_fwd.hpp>

namespace nw::server::detail {

// Private cold filesystem boundary. Exceptions carry checked OS/SQLite errors;
// store entry points convert them to diagnostics. No source-file mutation here
// other than explicitly requested, checked pending-file publication.
std::string workspace_digest(std::string_view bytes);
std::string workspace_random_token();
// Existing native JSON encoding, bounded before appending expanded output.
// No filesystem writes; throws with context on invalid data or exhausted budget.
std::string encode_workspace_json(const nlohmann::json& document, size_t limit);

struct WorkspaceJsonMeasure {
    const nlohmann::json* value = nullptr; // Noncontiguous caller-owned DOM subtree.
    uint32_t depth = 0;                    // Absolute depth; document root is zero.
};
struct WorkspaceJsonMetrics {
    size_t bytes = 0, events = 0;
    bool operator==(const WorkspaceJsonMetrics&) const = default;
};
// Exact existing four-space JSON encoding size at each absolute depth, excluding
// the parent's key/separator/leading indentation. Events count scalar values,
// container start/end and object keys. <=128 rows, <=1,048,576 events aggregate,
// absolute depth <=256. Counting allowance defaults to 64 MiB and is capped at
// 2 GiB; a larger allowance supports cold sources before a shrinking edit, never
// increases checkpoint limits. Zero allowance is valid only for an empty batch.
// No encoded strings retained. Null borrows, binary/discarded/nonfinite values,
// invalid UTF-8 and bounds reject atomically. Borrows last only through the call.
bool measure_workspace_json(std::span<const WorkspaceJsonMeasure> input,
    std::span<WorkspaceJsonMetrics> output, std::string& error, size_t byte_limit = 64 * 1024 * 1024);

std::string workspace_path_key(std::string_view path);
std::filesystem::path workspace_path(const std::filesystem::path& root, std::string_view path);
std::string read_workspace_file(const std::filesystem::path& path, uint64_t limit);
void sync_workspace_directory(const std::filesystem::path& directory);
void sync_workspace_file(const std::filesystem::path& path);
void create_workspace_directories(const std::filesystem::path& directory);
void write_workspace_file(const std::filesystem::path& path, std::string_view bytes);
void publish_workspace_file(const std::filesystem::path& temporary, const std::filesystem::path& destination);
void remove_workspace_file(const std::filesystem::path& path);

class WorkspaceLock {
public:
    WorkspaceLock() = default;
    ~WorkspaceLock();
    WorkspaceLock(const WorkspaceLock&) = delete;
    WorkspaceLock& operator=(const WorkspaceLock&) = delete;
    void acquire(const std::filesystem::path& path);

private:
    intptr_t handle_ = -1;
};

} // namespace nw::server::detail
