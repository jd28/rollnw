#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::server {

// Initial replacement/property gate policies, not whole-module job capacities.
constexpr size_t workspace_file_limit = 16;
constexpr size_t workspace_document_limit = 16 * 1024 * 1024;
constexpr size_t workspace_commit_limit = 64 * 1024 * 1024;
constexpr size_t workspace_operation_limit = 4 * 1024 * 1024;
constexpr size_t workspace_journal_limit = 64 * 1024 * 1024;
constexpr size_t workspace_journal_records_limit = 4096;

struct WorkspaceStreamGrant {
    std::string principal; // Trusted admission binding, never a client role.
    int64_t now = 0;
};
struct WorkspaceStream {
    int64_t number = 0;
    std::string secret; // Returned once; only its digest is stored.
};
struct WorkspaceRequest {
    std::string store_token;
    int64_t stream = 0;
    int64_t sequence = 0;
    std::string digest; // Canonical intent digest supplied by the authority.
};
struct WorkspaceChange {
    std::string path;            // Trusted project-relative path, resolved by the server.
    std::string expected_digest; // SHA-256 of the current complete file.
    std::string bytes;           // Complete replacement, never a callback/ObjectHandle log.
};
struct WorkspaceCommit {
    WorkspaceRequest request;
    std::vector<WorkspaceChange> changes;
    std::string events; // Bounded typed forward/inverse history, already validated.
    std::string inverse;
    std::string rejection; // Nonempty records a terminal admission rejection.
};
enum class WorkspaceOutcomeStatus : uint8_t { unknown,
    committed,
    rejected,
    not_committed,
    expired };
struct WorkspaceOutcome {
    WorkspaceOutcomeStatus status = WorkspaceOutcomeStatus::unknown;
    int64_t commit = 0;
    std::string diagnostic;
    std::vector<int64_t> expired_history;
};
struct WorkspaceAcknowledgment {
    int64_t stream = 0;
    int64_t sequence = 0;
};

struct WorkspaceOperationDocument {
    std::string path, base_digest; // Trusted durable source, never a live handle.
    uint64_t checkpoint_bytes = 0; // Bound on this document's complete post-edit encoding.
};
enum class WorkspaceHistoryMutationKind : uint8_t { insert,
    replace,
    metadata,
    erase };
struct WorkspaceHistoryMutation {
    WorkspaceHistoryMutationKind kind = WorkspaceHistoryMutationKind::insert;
    int64_t operation = 0;       // Original request sequence in the committing stream.
    std::string expected_events; // Exact prior metadata for every existing row.
    std::string events, inverse;
};
struct WorkspaceHistoryRetirement {
    int64_t stream = 0, operation = 0;
    std::string expected_events;
};
struct WorkspaceOperationCommit {
    WorkspaceRequest request;
    std::vector<WorkspaceOperationDocument> documents;
    std::string operations; // Authority-validated versioned recovery payload.
    // Exact logical history changes, <=129 distinct references in this stream.
    // At most one insert/replace; metadata changes preserve inverse bytes and age.
    // Storage validates resulting quotas; it never chooses additional eviction.
    std::vector<WorkspaceHistoryMutation> history;
    std::string rejection;
};
struct WorkspaceRecoveryRecord {
    int64_t commit = 0;
    std::string operations;
    std::vector<std::string> paths;
};
struct WorkspaceDirtyDocument {
    std::string path, base_digest;
    int64_t first_sequence = 0, last_sequence = 0;
    uint64_t checkpoint_bytes = 0;
};

// Single-owner storage for recovery operations, pending files and receipts/history.
// No native objects, complete-project ingestion or resource catalog live here.
// Create/open/close are singleton lifecycle operations; all edits use batch rows.
class WorkspaceStore {
public:
    WorkspaceStore();
    ~WorkspaceStore();
    WorkspaceStore(const WorkspaceStore&) = delete;
    WorkspaceStore& operator=(const WorkspaceStore&) = delete;

    // Creates metadata only. Refuses existing/foreign/old-schema DBs, except a
    // recognized interrupted initialization of this format. Never imports files.
    bool create(const std::filesystem::path& project, std::string& error);
    // Recovers pending files and recognized v2 metadata; refuses an unreplayed
    // operation tail rather than advertising readiness from stale authored files.
    bool open(const std::filesystem::path& project, std::string& error);
    // Retains an unreplayed journal behind fenced(). Reads remain available;
    // the trusted host completes exact native replay before clearing the fence.
    bool open_for_recovery(const std::filesystem::path& project, std::string& error);
    bool complete_recovery(int64_t expected_head, std::string& error);
    // Browsing startup: recover existing metadata before loading project files.
    // No metadata creates no files and leaves this store closed. Incomplete or
    // unrecognized metadata rejects startup instead of falling back to browsing.
    bool open_if_present(const std::filesystem::path& project, std::string& error);
    // Same existing-only metadata policy, retaining compact operations behind
    // the recovery fence for trusted native replay before host readiness.
    bool open_if_present_for_recovery(const std::filesystem::path& project, std::string& error);
    // Releases ownership, preserving pending bytes. Graceful shutdown must drain
    // explicitly and report failure; destruction never silently claims a flush.
    void close();
    bool ready() const;
    bool fenced() const;
    std::string token() const;
    // Compare an already canonical host path; no filesystem IO or path conversion.
    bool owns_project(const std::filesystem::path& canonical_project) const noexcept;
    int64_t commit_sequence() const;
    int64_t files_sequence() const;
    int64_t pending_sequence() const;

    bool create_streams(std::span<const WorkspaceStreamGrant> input, std::span<WorkspaceStream> output, std::string& error);
    bool resume_stream(int64_t stream, std::string_view secret, std::string_view principal, int64_t now, std::string& error);
    bool query_outcomes(std::span<const WorkspaceRequest> input, std::span<WorkspaceOutcome> output, std::string& error) const;
    // One transaction per request. A successful changed request leaves one
    // pending batch: publish its native effects, then drain before the next edit.
    // Exact duplicates remain queryable while pending. On error, earlier output
    // rows remain terminal; later rows are unknown. Semantic rejection is durable.
    bool commit_changes(std::span<const WorkspaceCommit> input, std::span<WorkspaceOutcome> output, std::string& error);
    // <=8 requests; <=4 MiB operations/request, <=16 touched/dirty documents,
    // <=4096 journal rows/64 MiB total. Capacity pressure leaves sequence unused.
    // No source file reads/hashes; the trusted authority supplies baseline hashes.
    // Recovery retention is independent of streams, receipts and personal history.
    // Explicit history changes share the operation transaction. Empty history
    // records no personal undo entry. Metadata conflicts are durable rejections;
    // resulting history quota pressure leaves the request sequence unconsumed.
    bool commit_operations(std::span<const WorkspaceOperationCommit> input, std::span<WorkspaceOutcome> output, std::string& error);
    // Trusted singleton host initialization after recovery, before authoring.
    // Expires prior native-lifetime history only; keeps streams, receipts and
    // authored commit/file cuts. Requires a clean fully checkpointed store.
    bool retire_history(std::string& error);
    // Cold authoring maintenance: sorted live stream IDs, at most 256. No
    // credentials or history payloads; output is atomic. Not a per-frame poll.
    bool read_active_streams(std::vector<int64_t>& output, std::string& error) const;
    // Native eviction/stream retirement: <=128 unique exact logical references,
    // metadata <=1 MiB each/64 MiB aggregate. Atomic metadata-only transaction;
    // no authored commit or request sequence is consumed. Missing refs in already
    // retired/expired streams are idempotent; missing live refs or stale metadata
    // reject unchanged. SQL uncertainty fences the store.
    bool retire_history_entries(std::span<const WorkspaceHistoryRetirement> input, std::string& error);
    // Ordered owned pages, count 1..16, at most 8 MiB of operation bytes plus
    // bounded path/vector metadata; output is atomic on error.
    bool read_recovery_records(int64_t after, size_t count, std::vector<WorkspaceRecoveryRecord>& output, std::string& error) const;
    bool read_dirty_documents(std::vector<WorkspaceDirtyDocument>& output, std::string& error) const;
    // Singleton checkpoint containing all dirty files at the current head. A
    // later operation tail may append while these frozen complete bytes publish.
    bool stage_checkpoint(int64_t cut, std::span<const WorkspaceChange> changes, std::string& error);
    bool acknowledge_outcomes(std::span<const WorkspaceAcknowledgment> input, std::string& error);
    // All pending files or empty no-op. Failure retains the complete accepted
    // batch and blocks new mutations; resolve the conflict and retry. SQL
    // uncertainty fences storage and requires reopen/outcome reconciliation.
    bool drain_pending_files(std::string& error);

private:
    bool open_if_present(const std::filesystem::path& project, bool recovery, std::string& error);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace nw::server
