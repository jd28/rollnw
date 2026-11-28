#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_protocol.hpp>
#include <nw/server/workspace_store.hpp>
#include <nw/util/error_context.hpp>
#include <nw/util/platform.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <new>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef ROLLNW_WORKSPACE_OS_FAULTS
#include <cerrno>
namespace {
struct FileFaults {
    int mode = 0, target = 0, count = 0;
    bool active = false, fired = false;
} file_faults;
template <typename F>
auto file_fault(F operation) -> decltype(operation())
{
    if (!file_faults.active || ++file_faults.count != file_faults.target) { return operation(); }
    file_faults.fired = true;
    if (file_faults.mode == 0 || file_faults.mode == 3) {
        errno = file_faults.mode == 3 ? ENOSPC : EIO;
        return -1;
    }
    if (file_faults.mode == 1) { _exit(90); }
    const auto result = operation();
    if (result >= 0) { _exit(90); }
    return result;
}
} // namespace
extern "C" {
int __real_fsync(int);
int __real_rename(const char*, const char*);
ssize_t __real_write(int, const void*, size_t);
int __wrap_fsync(int fd)
{
    return file_fault([&] { return __real_fsync(fd); });
}
int __wrap_rename(const char* from, const char* to)
{
    return file_fault([&] { return __real_rename(from, to); });
}
ssize_t __wrap_write(int fd, const void* bytes, size_t size)
{
    return file_fault([&] { return __real_write(fd, bytes, size); });
}
}
#endif

namespace {
using namespace nw::server;
namespace fs = std::filesystem;
using Json = nlohmann::json;
int64_t now()
{
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

class ServerWorkspace : public ::testing::Test {
protected:
    fs::path root, project;
    WorkspaceStore store;
    WorkspaceStream stream;
    std::string error;
    void SetUp() override
    {
        root = fs::temp_directory_path() / ("rollnw-pending-test-" + detail::workspace_random_token());
        project = root / "project with spaces";
        fs::create_directories(project / "shared/areas");
        write("rollnw.json", Json{{"format", "rollnw.module"}, {"version", 1}, {"module", "shared/module.ifo.json"}, {"roots", {{"shared", "shared"}}}}.dump());
        write("shared/module.ifo.json", R"({"$type":"IFO","name":"module"})");
        write("shared/areas/one.caf.json", R"({"$type":"CAF","name":"one","unknown":{"preserved":true}})");
        write("shared/areas/two.caf.json", R"({"$type":"CAF","name":"two"})");
        write("shared/opaque.asset", std::string{"\0\xff\nopaque", 9});
        write(".rollnw/cache/unrelated.cache", "not authored");
    }
    void TearDown() override
    {
        store.close();
        fs::remove_all(root);
    }
    void write(std::string_view path, std::string_view bytes)
    {
        const auto target = project / fs::path{path};
        fs::create_directories(target.parent_path());
        std::ofstream out{target, std::ios::binary};
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(out.good());
    }
    std::string file(std::string_view path) { return detail::read_workspace_file(project / fs::path{path}, 268435456); }
    void start()
    {
        ASSERT_TRUE(store.create(project, error)) << error;
        const std::array grants{WorkspaceStreamGrant{"local", now()}};
        ASSERT_TRUE(store.create_streams(grants, std::span{&stream, 1}, error)) << error;
    }
    WorkspaceChange replacement(std::string_view path, std::string bytes)
    {
        return {std::string{path}, detail::workspace_digest(file(path)), std::move(bytes)};
    }
    WorkspaceCommit change(int64_t sequence, std::string_view path, std::string bytes)
    {
        WorkspaceCommit result;
        result.request = {store.token(), stream.number, sequence, detail::workspace_digest(std::to_string(sequence) + bytes)};
        result.changes.push_back(replacement(path, std::move(bytes)));
        result.events = "typed events";
        result.inverse = "typed inverse";
        return result;
    }
    WorkspaceOutcome commit(const WorkspaceCommit& request)
    {
        WorkspaceOutcome result;
        EXPECT_TRUE(store.commit_changes(std::span{&request, 1}, std::span{&result, 1}, error)) << error;
        return result;
    }
    WorkspaceOperationCommit operation(int64_t sequence, std::string_view path, std::string bytes = "synthetic typed operation")
    {
        WorkspaceOperationCommit result;
        result.request = {store.token(), stream.number, sequence, detail::workspace_digest(std::to_string(sequence) + bytes)};
        result.documents.push_back({std::string{path}, detail::workspace_digest(file(path)), 1024});
        result.operations = std::move(bytes);
        result.history.push_back({WorkspaceHistoryMutationKind::insert, sequence, {}, "synthetic forward history", "synthetic inverse history"});
        return result;
    }
    WorkspaceOutcome commit_operation(const WorkspaceOperationCommit& request)
    {
        WorkspaceOutcome result;
        EXPECT_TRUE(store.commit_operations(std::span{&request, 1}, std::span{&result, 1}, error)) << error;
        return result;
    }
    std::vector<WorkspaceRecoveryRecord> recovery(int64_t after = 0, size_t count = 16)
    {
        std::vector<WorkspaceRecoveryRecord> result;
        EXPECT_TRUE(store.read_recovery_records(after, count, result, error)) << error;
        return result;
    }
    std::vector<WorkspaceDirtyDocument> dirty()
    {
        std::vector<WorkspaceDirtyDocument> result;
        EXPECT_TRUE(store.read_dirty_documents(result, error)) << error;
        return result;
    }
    int64_t sql(const char* text)
    {
        sqlite3* db = nullptr;
        EXPECT_EQ(sqlite3_open(nw::path_to_string(project / ".rollnw/workspace.sqlite3").c_str(), &db), SQLITE_OK);
        int64_t value = 0;
        const auto callback = [](void* data, int count, char** values, char**) {
            if (count && values[0]) { *static_cast<int64_t*>(data) = std::strtoll(values[0], nullptr, 10); }
            return 0;
        };
        const int result = sqlite3_exec(db, text, callback, &value, nullptr);
        const std::string diagnostic{sqlite3_errmsg(db)};
        sqlite3_close(db);
        EXPECT_EQ(result, SQLITE_OK) << diagnostic;
        return value;
    }
    void drain() { ASSERT_TRUE(store.drain_pending_files(error)) << error; }
#ifndef _WIN32
    void compact_sql_faults(int phase);
#endif
    // Actual prior schema, independent of the implementation's current DDL.
    // Its accepted receipt/history and optional pending file must survive upgrade.
    void create_v2(bool pending)
    {
        sql(R"sql(
PRAGMA application_id=1380865875; PRAGMA user_version=2;
CREATE TABLE workspace(id INTEGER PRIMARY KEY CHECK(id=1), token TEXT NOT NULL CHECK(length(token)=64),
 commit_seq INTEGER NOT NULL CHECK(commit_seq>=0), files_seq INTEGER NOT NULL CHECK(files_seq>=0 AND files_seq<=commit_seq),
 next_stream INTEGER NOT NULL CHECK(next_stream>0));
CREATE TABLE streams(id INTEGER PRIMARY KEY CHECK(id>0), secret_hash TEXT NOT NULL, principal TEXT NOT NULL,
 last_sequence INTEGER NOT NULL DEFAULT 0, acknowledged INTEGER NOT NULL DEFAULT 0, floor INTEGER NOT NULL DEFAULT 1,
 expires INTEGER NOT NULL CHECK(expires>0),
 CHECK(acknowledged>=0 AND acknowledged<=last_sequence AND floor>0 AND floor<=last_sequence+1));
CREATE TABLE outcomes(stream INTEGER NOT NULL REFERENCES streams(id), sequence INTEGER NOT NULL CHECK(sequence>0),
 digest TEXT NOT NULL CHECK(length(digest)=64), payload BLOB NOT NULL CHECK(length(payload)<=4096), PRIMARY KEY(stream,sequence));
CREATE TABLE commits(sequence INTEGER PRIMARY KEY CHECK(sequence>0), stream INTEGER NOT NULL REFERENCES streams(id),
 request_sequence INTEGER NOT NULL, events BLOB NOT NULL CHECK(length(events)<=1048576), inverse BLOB NOT NULL CHECK(length(inverse)<=33554432));
CREATE INDEX stream_history ON commits(stream,sequence);
CREATE TABLE pending_batch(id INTEGER PRIMARY KEY CHECK(id=1), commit_seq INTEGER NOT NULL CHECK(commit_seq>0),
 stream INTEGER NOT NULL, request_sequence INTEGER NOT NULL,
 file_count INTEGER NOT NULL CHECK(file_count>0 AND file_count<=16),
 payload_bytes INTEGER NOT NULL CHECK(payload_bytes>=0 AND payload_bytes<=67108864),
 FOREIGN KEY(stream,request_sequence) REFERENCES outcomes(stream,sequence) DEFERRABLE INITIALLY DEFERRED);
CREATE TABLE pending_files(batch INTEGER NOT NULL REFERENCES pending_batch(id) ON DELETE CASCADE CHECK(batch=1),
 ordinal INTEGER NOT NULL CHECK(ordinal>=0 AND ordinal<16), path TEXT NOT NULL UNIQUE,
 path_key TEXT NOT NULL UNIQUE, before_hash TEXT NOT NULL CHECK(length(before_hash)=64),
 after_hash TEXT NOT NULL CHECK(length(after_hash)=64), size INTEGER NOT NULL CHECK(size>=0 AND size<=16777216),
 bytes BLOB NOT NULL CHECK(length(bytes)=size), PRIMARY KEY(batch,ordinal));
)sql");
        const auto receipt = Json{{"status", static_cast<int>(WorkspaceOutcomeStatus::committed)}, {"commit", 1}, {"diagnostic", ""}, {"expired_history", Json::array()}}.dump();
        sql(("INSERT INTO workspace VALUES(1,'" + std::string(64, 'a') + "',1," + (pending ? "0" : "1") + ",8);"
            + "INSERT INTO streams VALUES(7,'" + detail::workspace_digest(std::string(64, 'd')) + "','legacy',1,0,1," + std::to_string(now() + 604800) + ");"
            + "INSERT INTO outcomes VALUES(7,1,'" + detail::workspace_digest("legacy request") + "','" + receipt + "');"
            + "INSERT INTO commits VALUES(1,7,1,'legacy events','legacy inverse');")
                .c_str());
        if (pending) {
            const std::string after = "v2 accepted";
            const std::string path = "shared/areas/one.caf.json";
            sql(("INSERT INTO pending_batch VALUES(1,1,7,1,1," + std::to_string(after.size()) + ");"
                + "INSERT INTO pending_files VALUES(1,0,'" + path + "','" + path + "','" + detail::workspace_digest(file(path)) + "','" + detail::workspace_digest(after) + "'," + std::to_string(after.size()) + ",'" + after + "');")
                    .c_str());
        }
    }
};

TEST_F(ServerWorkspace, InitializesOnlyMetadataAndPreservesUnchangedFiles)
{
    const auto opaque = file("shared/opaque.asset");
    const auto modified = fs::last_write_time(project / "shared/opaque.asset");
    start();
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM sqlite_master WHERE name IN ('resources','resource_versions','blobs','projection')"), 0);
    EXPECT_EQ(file("shared/opaque.asset"), opaque);
    EXPECT_EQ(fs::last_write_time(project / "shared/opaque.asset"), modified);
    EXPECT_EQ(file(".rollnw/cache/unrelated.cache"), "not authored");
    EXPECT_EQ(detail::workspace_digest("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_FALSE(store.create(project, error));
    EXPECT_EQ(store.pending_sequence(), 0);
}

TEST_F(ServerWorkspace, BrowsingWithoutPendingMetadataDoesNotCreateADatabaseOrLock)
{
    ASSERT_TRUE(store.open_if_present(project, error)) << error;
    EXPECT_FALSE(store.ready());
    EXPECT_FALSE(fs::exists(project / ".rollnw/workspace.sqlite3"));
    EXPECT_FALSE(fs::exists(project / ".rollnw/workspace.lock"));
    EXPECT_EQ(file(".rollnw/cache/unrelated.cache"), "not authored");
    const auto plain = root / "ordinary directory";
    fs::create_directory(plain);
    ASSERT_TRUE(store.open_if_present(plain, error));
    EXPECT_FALSE(fs::exists(plain / ".rollnw"));
}

TEST_F(ServerWorkspace, BrowsingRecoveryFinishesPendingFilesAndRetainsExclusiveOwnership)
{
    start();
    auto request = change(1, "shared/areas/one.caf.json", "accepted one");
    request.changes.push_back(replacement("shared/areas/two.caf.json", "accepted two"));
    ASSERT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
    store.close();
    ASSERT_TRUE(store.open_if_present(project, error)) << error;
    EXPECT_TRUE(store.ready());
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_EQ(file(request.changes[0].path), "accepted one");
    EXPECT_EQ(file(request.changes[1].path), "accepted two");
    WorkspaceStore second;
    EXPECT_FALSE(second.open_if_present(project, error));
    EXPECT_FALSE(second.ready());
}

TEST_F(ServerWorkspace, BrowsingRecoveryNeverSkipsInvalidOrIncompleteMetadata)
{
    write(".rollnw/workspace.initialize", "rollnw pending writes v2\n");
    EXPECT_FALSE(store.open_if_present(project, error));
    EXPECT_FALSE(store.ready());
    EXPECT_FALSE(fs::exists(project / ".rollnw/workspace.sqlite3"));
    write(".rollnw/workspace.sqlite3", "foreign database");
    EXPECT_FALSE(store.open_if_present(project, error));
    EXPECT_EQ(file(".rollnw/workspace.sqlite3"), "foreign database");
}

#ifndef _WIN32
TEST_F(ServerWorkspace, BrowsingRejectsForeignHotJournalWithoutRecoveringIt)
{
    sql("CREATE TABLE foreign_data(payload BLOB); WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n WHERE x<64) INSERT INTO foreign_data SELECT zeroblob(4096) FROM n;");
    const auto filename = nw::path_to_string(project / ".rollnw/workspace.sqlite3");
    const auto child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        sqlite3* db = nullptr;
        if (sqlite3_open(filename.c_str(), &db) != SQLITE_OK) { _exit(1); }
        if (sqlite3_exec(db, "PRAGMA cache_size=1; BEGIN IMMEDIATE; UPDATE foreign_data SET payload=randomblob(4096);", nullptr, nullptr, nullptr) != SQLITE_OK) { _exit(2); }
        _exit(0); // Leave another application's uncommitted journal on disk.
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    ASSERT_EQ(WEXITSTATUS(status), 0);
    const auto database = file(".rollnw/workspace.sqlite3");
    const auto journal = file(".rollnw/workspace.sqlite3-journal");
    ASSERT_GT(journal.size(), 512u);
    ASSERT_NE(journal.substr(0, 8), std::string(8, '\0'));
    EXPECT_FALSE(store.open_if_present(project, error));
    EXPECT_EQ(detail::workspace_digest(file(".rollnw/workspace.sqlite3")), detail::workspace_digest(database));
    ASSERT_TRUE(fs::exists(project / ".rollnw/workspace.sqlite3-journal"));
    EXPECT_EQ(detail::workspace_digest(file(".rollnw/workspace.sqlite3-journal")), detail::workspace_digest(journal));
}
#endif

TEST_F(ServerWorkspace, AcceptedBatchRetainsAllBytesUntilFilesAreDurable)
{
    start();
    const auto one = file("shared/areas/one.caf.json");
    const auto two = file("shared/areas/two.caf.json");
    auto request = change(1, "shared/areas/one.caf.json", "new one");
    request.changes.push_back(replacement("shared/areas/two.caf.json", "new two"));
    ASSERT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(store.files_sequence(), 0);
    EXPECT_EQ(store.pending_sequence(), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 2);
    EXPECT_EQ(file(request.changes[0].path), one);
    EXPECT_EQ(file(request.changes[1].path), two);
    const auto next = change(2, "shared/areas/one.caf.json", "later");
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_changes(std::span{&next, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::unknown);
    EXPECT_EQ(commit(request).commit, 1); // Exact retries work even while pending.
    drain();
    EXPECT_EQ(file(request.changes[0].path), "new one");
    EXPECT_EQ(file(request.changes[1].path), "new two");
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_batch"), 0);
    EXPECT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(store.pending_sequence(), 0); // Receipt did not reapply the edit.
}

TEST_F(ServerWorkspace, OpenFinishesPartiallyWrittenBatchBeforeReadiness)
{
    start();
    auto request = change(1, "shared/areas/one.caf.json", "new one");
    request.changes.push_back(replacement("shared/areas/two.caf.json", "new two"));
    ASSERT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
    write(request.changes[0].path, "new one"); // State at crash between replacements.
    store.close();
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_TRUE(store.ready());
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_EQ(file(request.changes[1].path), "new two");
    EXPECT_EQ(commit(request).commit, 1);
}

TEST_F(ServerWorkspace, CanonicalWireIntentReconcilesAfterRestartWithoutLiveObjects)
{
    start();
    WorkspaceEditRequest intent;
    intent.context = {store.token(), 99, 1, std::string(64, 'a')};
    intent.stream = stream.number;
    intent.sequence = 1;
    nw::ObjectHandle original;
    original.id = nw::ObjectID{7};
    original.type = nw::ObjectType::area;
    original.version = 2;
    intent.texts = {{original, WorkspaceTextField::area_name, 1, 0, false, true, "Changed"}};
    std::string wire;
    ASSERT_TRUE(encode_workspace_requests(std::span{&intent, 1}, std::span{&wire, 1}));
    // Different JSON whitespace must preserve the retry's identity.
    wire = Json::parse(wire).dump(2);
    std::string_view view{wire};
    WorkspaceEditRequest decoded;
    ASSERT_TRUE(decode_workspace_requests(std::span{&view, 1}, std::span{&decoded, 1}));
    auto prepared = change(1, "shared/areas/one.caf.json", R"({"$type":"CAF","name":"Changed"})");
    ASSERT_TRUE(identify_workspace_requests(std::span{&decoded, 1}, std::span{&prepared.request, 1}));
    const auto accepted = commit(prepared);
    ASSERT_EQ(accepted.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(store.pending_sequence(), accepted.commit);

    store.close();
    ASSERT_TRUE(store.open(project, error)) << error;
    ASSERT_TRUE(store.resume_stream(stream.number, stream.secret, "local", now(), error)) << error;
    ASSERT_TRUE(encode_workspace_queries(std::span{&prepared.request, 1}, std::span{&wire, 1}));
    view = wire;
    WorkspaceRequest query;
    ASSERT_TRUE(decode_workspace_queries(std::span{&view, 1}, std::span{&query, 1}));
    WorkspaceOutcomeReply reply{query, {}};
    ASSERT_TRUE(store.query_outcomes(std::span{&query, 1}, std::span{&reply.outcome, 1}, error));
    ASSERT_TRUE(encode_workspace_outcomes(std::span{&reply, 1}, std::span{&wire, 1}));
    view = wire;
    WorkspaceOutcomeReply result;
    ASSERT_TRUE(decode_workspace_outcomes(std::span{&view, 1}, std::span{&result, 1}));
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(result.outcome.commit, accepted.commit);
    EXPECT_EQ(result.request.digest, prepared.request.digest);
    EXPECT_EQ(file(prepared.changes[0].path), prepared.changes[0].bytes);
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);

    // Rewriting old intent with a new incarnation is not the same retry.
    ++intent.context.world;
    WorkspaceRequest altered;
    ASSERT_TRUE(identify_workspace_requests(std::span{&intent, 1}, std::span{&altered, 1}));
    WorkspaceOutcome ignored;
    EXPECT_FALSE(store.query_outcomes(std::span{&altered, 1}, std::span{&ignored, 1}, error));
    EXPECT_EQ(store.commit_sequence(), accepted.commit);
    EXPECT_FALSE(store.fenced());
    const WorkspaceOutcomeAcknowledgment ack{query.store_token, {query.stream, query.sequence}};
    ASSERT_TRUE(encode_workspace_acknowledgments(std::span{&ack, 1}, std::span{&wire, 1}));
    view = wire;
    WorkspaceOutcomeAcknowledgment applied;
    ASSERT_TRUE(decode_workspace_acknowledgments(std::span{&view, 1}, std::span{&applied, 1}));
    ASSERT_TRUE(store.acknowledge_outcomes(std::span{&applied.applied, 1}, error));
    EXPECT_EQ(commit(prepared).commit, accepted.commit);
    EXPECT_EQ(store.pending_sequence(), 0);
}

TEST_F(ServerWorkspace, ExternalConflictPreservesBothVersionsAndCanBeResolved)
{
    start();
    auto request = change(1, "shared/areas/one.caf.json", "accepted");
    request.changes.push_back(replacement("shared/areas/two.caf.json", "accepted two"));
    const auto before = file(request.changes[0].path);
    ASSERT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
    write(request.changes[1].path, "external work");
    EXPECT_FALSE(store.drain_pending_files(error));
    EXPECT_TRUE(store.fenced());
    EXPECT_NE(error.find(request.changes[1].path), error.npos);
    EXPECT_EQ(file(request.changes[0].path), before); // Check ALL targets first.
    EXPECT_EQ(file(request.changes[1].path), "external work");
    EXPECT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 2);
    store.close();
    EXPECT_FALSE(store.open(project, error));
    EXPECT_FALSE(store.ready());
    write(request.changes[1].path, "accepted two"); // Explicit operator resolution.
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(file(request.changes[0].path), "accepted");
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
}

TEST_F(ServerWorkspace, FailedTemporaryPublicationRetainsBatchAndPermissions)
{
    start();
    const auto path = "shared/areas/one.caf.json";
    const auto before = file(path);
    fs::permissions(project / path, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read);
    const auto permissions = fs::status(project / path).permissions();
    ASSERT_EQ(commit(change(1, path, "saved")).status, WorkspaceOutcomeStatus::committed);
    write("shared/areas/.rollnw", "blocked");
    EXPECT_FALSE(store.drain_pending_files(error));
    EXPECT_EQ(file(path), before);
    EXPECT_EQ(store.pending_sequence(), 1);
    fs::remove(project / "shared/areas/.rollnw");
    drain();
    EXPECT_EQ(file(path), "saved");
    EXPECT_EQ(fs::status(project / path).permissions(), permissions);
}

TEST_F(ServerWorkspace, UnknownOldAndForeignDatabasesAreNotAdopted)
{
    start();
    store.close();
    sql("PRAGMA user_version=1");
    const auto previous = file(".rollnw/workspace.sqlite3");
    EXPECT_FALSE(store.open(project, error));
    EXPECT_FALSE(store.create(project, error));
    EXPECT_EQ(file(".rollnw/workspace.sqlite3"), previous);
    sql("PRAGMA application_id=1234; PRAGMA journal_mode=WAL");
    EXPECT_FALSE(store.open(project, error));
    EXPECT_EQ(sql("PRAGMA application_id"), 1234);
    EXPECT_EQ(sql("SELECT count(*) FROM pragma_journal_mode WHERE journal_mode='wal'"), 1);
}

TEST_F(ServerWorkspace, CorruptOrMissingPendingDataCannotBeSilentlyDropped)
{
    start();
    ASSERT_EQ(commit(change(1, "shared/areas/one.caf.json", "new one")).status, WorkspaceOutcomeStatus::committed);
    const auto before = file("shared/areas/one.caf.json");
    store.close();
    sql("UPDATE pending_files SET after_hash=printf('%064d',0)");
    EXPECT_FALSE(store.open(project, error));
    EXPECT_EQ(file("shared/areas/one.caf.json"), before);
    sql("DELETE FROM pending_files");
    EXPECT_FALSE(store.open(project, error));
    EXPECT_EQ(sql("SELECT count(*) FROM pending_batch"), 1);
}

TEST_F(ServerWorkspace, MissingLastPendingFileCannotPublishAnIncompleteBatch)
{
    start();
    auto request = change(1, "shared/areas/one.caf.json", "new one");
    request.changes.push_back(replacement("shared/areas/two.caf.json", "new two"));
    const auto before = file(request.changes[0].path);
    ASSERT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
    store.close();
    sql("DELETE FROM pending_files WHERE ordinal=1");
    EXPECT_FALSE(store.open(project, error));
    EXPECT_NE(error.find("Incomplete pending"), error.npos);
    EXPECT_EQ(file(request.changes[0].path), before);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 1);
}

TEST_F(ServerWorkspace, ConflictsNoOpsAndRejectedRequestsHaveDurableOutcomes)
{
    start();
    auto stale = change(2, "shared/areas/one.caf.json", "stale");
    ASSERT_EQ(commit(change(1, "shared/areas/one.caf.json", "new")).status, WorkspaceOutcomeStatus::committed);
    drain();
    EXPECT_EQ(commit(stale).status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(commit(stale).status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(commit(change(3, "shared/areas/one.caf.json", "new")).commit, 1);
    EXPECT_EQ(store.pending_sequence(), 0);
    auto reused = stale;
    reused.request.digest = detail::workspace_digest("changed identity");
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_changes(std::span{&reused, 1}, std::span{&out, 1}, error));
    auto gap = change(5, "shared/areas/one.caf.json", "gap");
    EXPECT_FALSE(store.commit_changes(std::span{&gap, 1}, std::span{&out, 1}, error));
    EXPECT_FALSE(store.fenced());
}

TEST_F(ServerWorkspace, InvalidPathsNewFilesAliasesAndExcessiveBytesRejectBeforeAcceptance)
{
    start();
    int64_t sequence = 0;
    for (const auto path : {"../escape", "shared/../escape", "elsewhere/file", "shared/.git/config", "shared/new.caf.json", "rollnw.json"}) {
        auto request = change(++sequence, "shared/areas/one.caf.json", "bad");
        request.changes[0].path = path;
        EXPECT_EQ(commit(request).status, WorkspaceOutcomeStatus::rejected) << path;
    }
    auto duplicate = change(++sequence, "shared/areas/one.caf.json", "bad");
    duplicate.changes.push_back(duplicate.changes[0]);
    EXPECT_EQ(commit(duplicate).status, WorkspaceOutcomeStatus::rejected);
    auto oversized = change(++sequence, "shared/areas/one.caf.json", std::string(workspace_document_limit + 1, 'x'));
    EXPECT_EQ(commit(oversized).status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
}

TEST_F(ServerWorkspace, LargestObservedAreaFitsAndUnchangedFilesStayOutsideDatabase)
{
    start();
    const std::string large(4291754, 'x');
    const auto opaque_time = fs::last_write_time(project / "shared/opaque.asset");
    ASSERT_EQ(commit(change(1, "shared/areas/one.caf.json", large)).status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(sql("SELECT sum(size) FROM pending_files"), static_cast<int64_t>(large.size()));
    drain();
    EXPECT_EQ(file("shared/areas/one.caf.json"), large);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    EXPECT_EQ(fs::last_write_time(project / "shared/opaque.asset"), opaque_time);
}

TEST_F(ServerWorkspace, CompletedWritesDoNotRetainOldFileVersionsOrLifetimeRows)
{
    start();
    for (int i = 1; i <= 140; ++i) {
        ASSERT_EQ(commit(change(i, "shared/areas/one.caf.json", std::to_string(i))).status, WorkspaceOutcomeStatus::committed);
        drain();
        ASSERT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    }
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 128);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 140);
    EXPECT_EQ(store.files_sequence(), 140);
    EXPECT_EQ(file("shared/areas/one.caf.json"), "140");
}

TEST_F(ServerWorkspace, CleanReopenAcceptsExternalEditsAndDoesNotRestoreUnrelatedMissingFiles)
{
    start();
    const auto token = store.token();
    store.close();
    write("shared/areas/one.caf.json", "branch changed while stopped");
    fs::remove(project / "shared/opaque.asset");
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(store.token(), token);
    EXPECT_EQ(file("shared/areas/one.caf.json"), "branch changed while stopped");
    EXPECT_FALSE(fs::exists(project / "shared/opaque.asset"));
    EXPECT_EQ(commit(change(1, "shared/areas/one.caf.json", "next edit")).status, WorkspaceOutcomeStatus::committed);
    drain();
}

TEST_F(ServerWorkspace, SqlAbortRollsBackEveryPendingRowAndReceipt)
{
    start();
    auto request = change(1, "shared/areas/one.caf.json", "new one");
    request.changes.push_back(replacement("shared/areas/two.caf.json", "new two"));
    sql("CREATE TRIGGER fail_second BEFORE INSERT ON pending_files WHEN NEW.ordinal=1 BEGIN SELECT RAISE(ABORT,'test failure'); END");
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_changes(std::span{&request, 1}, std::span{&out, 1}, error));
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 0);
    store.close();
    sql("DROP TRIGGER fail_second");
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
    drain();
}

TEST_F(ServerWorkspace, OwnerLockAndStreamSecretsAreEnforced)
{
    start();
    WorkspaceStore second;
    EXPECT_FALSE(second.open(project, error));
    EXPECT_FALSE(store.resume_stream(stream.number, std::string(64, '0'), "local", now(), error));
    EXPECT_FALSE(store.resume_stream(stream.number, stream.secret, "someone else", now(), error));
    EXPECT_TRUE(store.resume_stream(stream.number, stream.secret, "local", now(), error));
    store.close();
    EXPECT_TRUE(second.open(project, error)) << error;
}

TEST_F(ServerWorkspace, OutcomeWindowAndStreamExpiryNeverReexecuteOldRequests)
{
    start();
    const auto unchanged = file("shared/areas/one.caf.json");
    const auto first = change(1, "shared/areas/one.caf.json", unchanged);
    for (int i = 1; i <= 1024; ++i) {
        ASSERT_EQ(commit(change(i, "shared/areas/one.caf.json", unchanged)).status, WorkspaceOutcomeStatus::committed);
    }
    const auto next = change(1025, "shared/areas/one.caf.json", unchanged);
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_changes(std::span{&next, 1}, std::span{&out, 1}, error));
    const std::array ack{WorkspaceAcknowledgment{stream.number, 1024}};
    ASSERT_TRUE(store.acknowledge_outcomes(ack, error));
    EXPECT_EQ(commit(next).status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(commit(first).status, WorkspaceOutcomeStatus::expired);
    sql("UPDATE streams SET expires=1");
    const std::array grants{WorkspaceStreamGrant{"local", now()}};
    WorkspaceStream second;
    ASSERT_TRUE(store.create_streams(grants, std::span{&second, 1}, error));
    EXPECT_GT(second.number, stream.number);
    EXPECT_EQ(commit(next).status, WorkspaceOutcomeStatus::expired);
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 1);
}

TEST_F(ServerWorkspace, CompactOperationsKeepOwnedRecoveryRowsWithoutWritingAuthoredFiles)
{
    start();
    const auto one = file("shared/areas/one.caf.json");
    const auto two = file("shared/areas/two.caf.json");
    const auto modified = fs::last_write_time(project / "shared/areas/one.caf.json");
    std::array requests{operation(1, "shared/areas/one.caf.json", std::string{"op\0one", 6}),
        operation(2, "shared/areas/one.caf.json", "op two"), operation(3, "shared/areas/two.caf.json", "op three")};
    std::array<WorkspaceOutcome, 3> outcomes;
    ASSERT_TRUE(store.commit_operations(requests, outcomes, error)) << error;
    for (size_t i = 0; i < outcomes.size(); ++i) {
        EXPECT_EQ(outcomes[i].status, WorkspaceOutcomeStatus::committed);
        EXPECT_EQ(outcomes[i].commit, static_cast<int64_t>(i + 1));
    }
    auto duplicate = requests[0];
    duplicate.documents.clear();
    duplicate.operations.clear(); // Trusted receipt identity wins before new admission.
    EXPECT_EQ(commit_operation(duplicate).commit, 1);
    EXPECT_EQ(store.commit_sequence(), 3);
    EXPECT_EQ(store.files_sequence(), 0);
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_FALSE(store.fenced());
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    EXPECT_EQ(file("shared/areas/one.caf.json"), one);
    EXPECT_EQ(file("shared/areas/two.caf.json"), two);
    EXPECT_EQ(fs::last_write_time(project / "shared/areas/one.caf.json"), modified);
    requests = {};
    const auto rows = recovery();
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[0].operations, (std::string{"op\0one", 6}));
    EXPECT_EQ(rows[2].operations, "op three");
    EXPECT_EQ(rows[0].paths, (std::vector<std::string>{"shared/areas/one.caf.json"}));
    const auto page = recovery(1, 1);
    ASSERT_EQ(page.size(), 1u);
    EXPECT_EQ(page[0].commit, 2);
    const auto documents = dirty();
    ASSERT_EQ(documents.size(), 2u);
    EXPECT_EQ(documents[0].first_sequence, 1);
    EXPECT_EQ(documents[0].last_sequence, 2);
    EXPECT_EQ(documents[0].base_digest, detail::workspace_digest(one));
    EXPECT_EQ(documents[1].first_sequence, 3);
    drain(); // A journal without a staged checkpoint cannot advance files-written.
    EXPECT_EQ(store.files_sequence(), 0);
    EXPECT_EQ(recovery().size(), 3u);
}

TEST_F(ServerWorkspace, CompactHistoryReplacementKeepsLogicalAgeAcrossCheckpointAndAdvancesRecovery)
{
    start();
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    ASSERT_EQ(commit_operation(operation(2, "shared/areas/one.caf.json")).commit, 2);
    auto undo = operation(3, "shared/areas/one.caf.json", "undo second");
    undo.history = {{WorkspaceHistoryMutationKind::replace, 2, "synthetic forward history", "undone at 3", "inverse of undo"}};
    ASSERT_EQ(commit_operation(undo).commit, 3);
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 2);
    EXPECT_EQ(sql("SELECT sequence FROM commits WHERE request_sequence=2"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE request_sequence=2 AND CAST(events AS TEXT)='undone at 3' AND CAST(inverse AS TEXT)='inverse of undo'"), 1);
    ASSERT_EQ(recovery().size(), 3u);
    EXPECT_EQ(recovery()[2].operations, undo.operations);
    const auto checkpoint = replacement("shared/areas/one.caf.json", "checkpoint at undo");
    ASSERT_TRUE(store.stage_checkpoint(3, {&checkpoint, 1}, error)) << error;
    drain();
    EXPECT_TRUE(recovery().empty());
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 2);
    auto redo = operation(4, "shared/areas/one.caf.json", "redo second");
    redo.history = {{WorkspaceHistoryMutationKind::replace, 2, "undone at 3", "applied at 4", "inverse of redo"}};
    ASSERT_EQ(commit_operation(redo).commit, 4);
    EXPECT_EQ(store.files_sequence(), 3);
    EXPECT_EQ(sql("SELECT sequence FROM commits WHERE request_sequence=2"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE request_sequence=2 AND CAST(events AS TEXT)='applied at 4'"), 1);
    ASSERT_EQ(recovery().size(), 1u);
    EXPECT_EQ(recovery()[0].commit, 4);
    EXPECT_EQ(recovery()[0].operations, redo.operations);
    EXPECT_EQ(commit_operation(undo).commit, 3); // Old receipt does not revert the latest history transition.
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE CAST(events AS TEXT)='applied at 4'"), 1);
}

TEST_F(ServerWorkspace, CompactHistoryMetadataRebaseAndExactExpiryShareTheAcceptedTransaction)
{
    start();
    for (int64_t i = 1; i <= 3; ++i) {
        ASSERT_EQ(commit_operation(operation(i, "shared/areas/one.caf.json")).commit, i);
    }
    auto request = operation(4, "shared/areas/one.caf.json", "compensate selected third");
    request.history = {{WorkspaceHistoryMutationKind::metadata, 1, "synthetic forward history", "rebased guards", {}},
        {WorkspaceHistoryMutationKind::erase, 2, "synthetic forward history", {}, {}},
        {WorkspaceHistoryMutationKind::replace, 3, "synthetic forward history", "undone third", "inverse third"}};
    const auto outcome = commit_operation(request);
    ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(outcome.commit, 4);
    EXPECT_EQ(outcome.expired_history, (std::vector<int64_t>{2}));
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE sequence=1 AND request_sequence=1 AND CAST(events AS TEXT)='rebased guards' AND CAST(inverse AS TEXT)='synthetic inverse history'"), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE request_sequence=2"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE sequence=3 AND request_sequence=3 AND CAST(events AS TEXT)='undone third'"), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 4);
    EXPECT_EQ(commit_operation(request).expired_history, outcome.expired_history);
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 2);
}

TEST_F(ServerWorkspace, CompactHistoryStaleAndDuplicateChangesRejectWithoutPartialHistoryWrites)
{
    start();
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    ASSERT_EQ(commit_operation(operation(2, "shared/areas/one.caf.json")).commit, 2);
    auto stale = operation(3, "shared/areas/one.caf.json");
    stale.history = {{WorkspaceHistoryMutationKind::metadata, 1, "synthetic forward history", "must not publish", {}},
        {WorkspaceHistoryMutationKind::replace, 2, "wrong prior metadata", "must not publish", "new inverse"}};
    EXPECT_EQ(commit_operation(stale).status, WorkspaceOutcomeStatus::rejected);
    auto duplicate = operation(4, "shared/areas/one.caf.json");
    duplicate.history = {{WorkspaceHistoryMutationKind::metadata, 1, "synthetic forward history", "first", {}},
        {WorkspaceHistoryMutationKind::erase, 1, "synthetic forward history", {}, {}}};
    EXPECT_EQ(commit_operation(duplicate).status, WorkspaceOutcomeStatus::rejected);
    auto missing = operation(5, "shared/areas/one.caf.json");
    missing.history = {{WorkspaceHistoryMutationKind::erase, 3, "synthetic forward history", {}, {}}};
    EXPECT_EQ(commit_operation(missing).status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE CAST(events AS TEXT)='synthetic forward history' AND CAST(inverse AS TEXT)='synthetic inverse history'"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 5); // Rejections have durable receipts only.
    EXPECT_FALSE(store.fenced());
}

TEST_F(ServerWorkspace, CompactHistoryExpiryReportsOriginalCommitRatherThanLogicalRequest)
{
    start();
    auto noop = operation(1, "shared/areas/one.caf.json");
    noop.documents.clear();
    noop.operations.clear();
    noop.history.clear();
    ASSERT_EQ(commit_operation(noop).commit, 0);
    ASSERT_EQ(commit_operation(operation(2, "shared/areas/one.caf.json")).commit, 1);
    auto compensation = operation(3, "shared/areas/one.caf.json");
    compensation.history = {{WorkspaceHistoryMutationKind::replace, 2, "synthetic forward history", "undone", "inverse compensation"}};
    ASSERT_EQ(commit_operation(compensation).commit, 2);
    auto next = operation(4, "shared/areas/one.caf.json");
    next.history.push_back({WorkspaceHistoryMutationKind::erase, 2, "undone", {}, {}});
    const auto accepted = commit_operation(next);
    EXPECT_EQ(accepted.commit, 3);
    EXPECT_EQ(accepted.expired_history, (std::vector<int64_t>{1}));
    EXPECT_EQ(sql("SELECT sequence FROM commits WHERE request_sequence=4"), 3);
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 3);
}

TEST_F(ServerWorkspace, CompactHistorySqlFailureRollsBackMetadataExpiryRecoveryAndReceiptTogether)
{
    start();
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    ASSERT_EQ(commit_operation(operation(2, "shared/areas/one.caf.json")).commit, 2);
    auto request = operation(3, "shared/areas/one.caf.json");
    request.history = {{WorkspaceHistoryMutationKind::metadata, 1, "synthetic forward history", "rebased", {}},
        {WorkspaceHistoryMutationKind::erase, 2, "synthetic forward history", {}, {}}};
    sql("CREATE TRIGGER fail_history_erase BEFORE DELETE ON commits BEGIN SELECT RAISE(ABORT,'history failure'); END");
    WorkspaceOutcome output;
    EXPECT_FALSE(store.commit_operations({&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output.status, WorkspaceOutcomeStatus::unknown);
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE CAST(events AS TEXT)='synthetic forward history'"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 2);
    EXPECT_EQ(sql("SELECT last_sequence FROM streams WHERE id=1"), 2);
    EXPECT_EQ(sql("SELECT commit_seq FROM workspace"), 2);
    sql("DROP TRIGGER fail_history_erase");
    store.close();
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(store.query_outcomes({&request.request, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.status, WorkspaceOutcomeStatus::not_committed);
    ASSERT_TRUE(store.complete_recovery(2, error)) << error;
    const auto accepted = commit_operation(request);
    ASSERT_EQ(accepted.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(accepted.commit, 3);
    EXPECT_EQ(accepted.expired_history, (std::vector<int64_t>{2}));
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE CAST(events AS TEXT)='rebased'"), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 3);
}

TEST_F(ServerWorkspace, CompactHistoryReferencesCannotSelectAnotherStreamsOperation)
{
    start();
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    const WorkspaceStreamGrant grant{"second", now()};
    WorkspaceStream second;
    ASSERT_TRUE(store.create_streams({&grant, 1}, {&second, 1}, error)) << error;
    auto noop = operation(1, "shared/areas/one.caf.json");
    noop.request.stream = second.number;
    noop.documents.clear();
    noop.operations.clear();
    noop.history.clear();
    ASSERT_EQ(commit_operation(noop).status, WorkspaceOutcomeStatus::committed);
    auto foreign = operation(2, "shared/areas/one.caf.json");
    foreign.request.stream = second.number;
    foreign.history = {{WorkspaceHistoryMutationKind::replace, 1, "synthetic forward history", "foreign replacement", "foreign inverse"}};
    EXPECT_EQ(commit_operation(foreign).status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE sequence=1 AND stream=1 AND request_sequence=1 AND CAST(events AS TEXT)='synthetic forward history'"), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 1);
}

TEST_F(ServerWorkspace, CompactHistoryCapacityLeavesSequenceUnusedUntilExactExpiryIsSupplied)
{
    start();
    for (int64_t i = 1; i <= 128; ++i) {
        ASSERT_EQ(commit_operation(operation(i, "shared/areas/one.caf.json")).commit, i);
    }
    auto request = operation(129, "shared/areas/one.caf.json");
    WorkspaceOutcome output;
    EXPECT_FALSE(store.commit_operations({&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output.status, WorkspaceOutcomeStatus::unknown);
    EXPECT_FALSE(store.fenced());
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 128);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 128);
    EXPECT_EQ(sql("SELECT last_sequence FROM streams WHERE id=1"), 128);
    ASSERT_TRUE(store.query_outcomes({&request.request, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.status, WorkspaceOutcomeStatus::not_committed);
    request.history.push_back({WorkspaceHistoryMutationKind::erase, 7, "synthetic forward history", {}, {}});
    const auto accepted = commit_operation(request);
    ASSERT_EQ(accepted.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(accepted.commit, 129);
    EXPECT_EQ(accepted.expired_history, (std::vector<int64_t>{7}));
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 128);
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE request_sequence=1"), 1); // Storage did not choose the oldest.
    EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE request_sequence=7"), 0);
    auto duplicate = request;
    duplicate.history = {{static_cast<WorkspaceHistoryMutationKind>(255), -1, "bad", "bad", "bad"}};
    duplicate.documents.clear();
    duplicate.operations.clear();
    EXPECT_EQ(commit_operation(duplicate).expired_history, accepted.expired_history);
    EXPECT_EQ(store.commit_sequence(), 129);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 129);
}

TEST_F(ServerWorkspace, CompactHistoryTotalByteCapacityRequiresExplicitRetirement)
{
    start();
    auto first = operation(1, "shared/areas/one.caf.json");
    first.history[0].inverse.assign(32 * 1024 * 1024 - first.history[0].events.size(), 'x');
    ASSERT_EQ(commit_operation(first).status, WorkspaceOutcomeStatus::committed);
    auto second = operation(2, "shared/areas/one.caf.json");
    WorkspaceOutcome output;
    EXPECT_FALSE(store.commit_operations({&second, 1}, {&output, 1}, error));
    EXPECT_EQ(output.status, WorkspaceOutcomeStatus::unknown);
    ASSERT_TRUE(store.query_outcomes({&second.request, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.status, WorkspaceOutcomeStatus::not_committed);
    EXPECT_EQ(sql("SELECT sum(length(events)+length(inverse)) FROM commits"), 32 * 1024 * 1024);
    second.history.push_back({WorkspaceHistoryMutationKind::erase, 1, "synthetic forward history", {}, {}});
    const auto accepted = commit_operation(second);
    EXPECT_EQ(accepted.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(accepted.expired_history, (std::vector<int64_t>{1}));
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 2);
    EXPECT_FALSE(store.fenced());
}

TEST_F(ServerWorkspace, NativeHistoryLifetimeRetirementRequiresCleanFilesAndPreservesReceipts)
{
    start();
    const auto request = operation(1, "shared/areas/one.caf.json");
    ASSERT_EQ(commit_operation(request).commit, 1);
    EXPECT_FALSE(store.retire_history(error));
    EXPECT_FALSE(store.fenced());
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 1);
    const auto checkpoint = replacement("shared/areas/one.caf.json", "checkpoint");
    ASSERT_TRUE(store.stage_checkpoint(1, {&checkpoint, 1}, error)) << error;
    EXPECT_FALSE(store.retire_history(error));
    drain();
    ASSERT_TRUE(store.retire_history(error)) << error;
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 1);
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_EQ(commit_operation(request).commit, 1);
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 0);
}

TEST_F(ServerWorkspace, NativeHistoryEntryRetirementIsExactAndDoesNotConsumeAnEdit)
{
    start();
    const auto first = operation(1, "shared/areas/one.caf.json");
    ASSERT_EQ(commit_operation(first).commit, 1);
    ASSERT_EQ(commit_operation(operation(2, "shared/areas/one.caf.json")).commit, 2);
    std::array rows{WorkspaceHistoryRetirement{stream.number, 1, "synthetic forward history"},
        WorkspaceHistoryRetirement{stream.number, 2, "wrong metadata"}};
    EXPECT_FALSE(store.retire_history_entries(rows, error));
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 2);
    rows[1] = rows[0];
    EXPECT_FALSE(store.retire_history_entries(rows, error));
    const WorkspaceStreamGrant grant{"another-live-stream", now()};
    WorkspaceStream second;
    ASSERT_TRUE(store.create_streams({&grant, 1}, {&second, 1}, error)) << error;
    rows[1] = {second.number, 1, "synthetic forward history"};
    EXPECT_FALSE(store.retire_history_entries(rows, error));
    rows[1] = {stream.number, 2, "synthetic forward history"};
    ASSERT_TRUE(store.retire_history_entries(rows, error)) << error;
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 2);
    EXPECT_EQ(sql("SELECT last_sequence FROM streams WHERE id=1"), 2);
    EXPECT_EQ(store.commit_sequence(), 2);
    EXPECT_EQ(store.files_sequence(), 0);
    EXPECT_EQ(commit_operation(first).commit, 1);
    EXPECT_FALSE(store.retire_history_entries(rows, error));
    EXPECT_FALSE(store.fenced());
}

TEST_F(ServerWorkspace, NativeHistoryEntryRetirementRollsBackOnLaterSqlFailure)
{
    start();
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    ASSERT_EQ(commit_operation(operation(2, "shared/areas/one.caf.json")).commit, 2);
    const std::array rows{WorkspaceHistoryRetirement{stream.number, 1, "synthetic forward history"},
        WorkspaceHistoryRetirement{stream.number, 2, "synthetic forward history"}};
    sql("CREATE TRIGGER fail_retirement BEFORE DELETE ON commits WHEN old.sequence=2 BEGIN SELECT RAISE(ABORT,'retirement failure'); END");
    EXPECT_FALSE(store.retire_history_entries(rows, error));
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 2);
    EXPECT_EQ(sql("SELECT commit_seq FROM workspace"), 2);
}

TEST_F(ServerWorkspace, NativeHistoryLifetimeRetirementFailureKeepsAllReceiptsAndHistory)
{
    start();
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    ASSERT_EQ(commit_operation(operation(2, "shared/areas/one.caf.json")).commit, 2);
    const auto checkpoint = replacement("shared/areas/one.caf.json", "checkpoint");
    ASSERT_TRUE(store.stage_checkpoint(2, {&checkpoint, 1}, error)) << error;
    drain();
    sql("CREATE TRIGGER fail_lifetime_retirement BEFORE DELETE ON commits WHEN old.sequence=2 BEGIN SELECT RAISE(ABORT,'retirement failure'); END");
    EXPECT_FALSE(store.retire_history(error));
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 2);
    EXPECT_EQ(sql("SELECT commit_seq FROM workspace"), 2);
}

TEST_F(ServerWorkspace, NativeHistoryRetirementReconcilesAlreadyPurgedStreams)
{
    start();
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    std::vector<int64_t> active;
    ASSERT_TRUE(store.read_active_streams(active, error)) << error;
    EXPECT_EQ(active, (std::vector<int64_t>{stream.number}));
    sql("UPDATE streams SET expires=1");
    ASSERT_TRUE(store.read_active_streams(active, error)) << error;
    EXPECT_TRUE(active.empty());
    const WorkspaceStreamGrant grant{"new-owner", now()};
    WorkspaceStream next;
    ASSERT_TRUE(store.create_streams({&grant, 1}, {&next, 1}, error)) << error;
    const WorkspaceHistoryRetirement expired{stream.number, 1, "synthetic forward history"};
    ASSERT_TRUE(store.retire_history_entries({&expired, 1}, error)) << error;
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 1);
    ASSERT_TRUE(store.read_active_streams(active, error)) << error;
    EXPECT_EQ(active, (std::vector<int64_t>{next.number}));
    EXPECT_FALSE(store.fenced());
}

TEST_F(ServerWorkspace, CompactRecoveryRequiresExplicitHostReplayBeforeNewAdmission)
{
    start();
    const auto first = operation(1, "shared/areas/one.caf.json");
    ASSERT_EQ(commit_operation(first).status, WorkspaceOutcomeStatus::committed);
    const auto next = operation(2, "shared/areas/one.caf.json", "next");
    store.close();
    EXPECT_FALSE(store.open(project, error));
    EXPECT_FALSE(store.ready());
    EXPECT_FALSE(store.open_if_present(project, error));
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(recovery().size(), 1u);
    EXPECT_EQ(commit_operation(first).commit, 1); // Reconciliation works behind the fence.
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_operations(std::span{&next, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::unknown);
    EXPECT_FALSE(store.complete_recovery(0, error));
    EXPECT_FALSE(store.complete_recovery(2, error));
    EXPECT_TRUE(store.fenced());
    ASSERT_TRUE(store.complete_recovery(1, error)) << error;
    EXPECT_FALSE(store.fenced());
    EXPECT_EQ(commit_operation(next).commit, 2);
    store.close();
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    EXPECT_TRUE(store.fenced()); // The barrier is live state, never a durable skip-replay flag.
    EXPECT_EQ(recovery().size(), 2u);
}

TEST_F(ServerWorkspace, CompactFrozenCheckpointPreservesLaterEditsAndTheirNewBaselines)
{
    write("shared/areas/three.caf.json", "three original");
    start();
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    ASSERT_EQ(commit_operation(operation(2, "shared/areas/two.caf.json")).commit, 2);
    const std::array checkpoint{replacement("shared/areas/one.caf.json", "one at cut two"),
        replacement("shared/areas/two.caf.json", "two at cut two")};
    ASSERT_TRUE(store.stage_checkpoint(2, checkpoint, error)) << error;
    EXPECT_EQ(store.pending_sequence(), 2);
    ASSERT_EQ(commit_operation(operation(3, "shared/areas/one.caf.json", "later one")).commit, 3);
    ASSERT_EQ(commit_operation(operation(4, "shared/areas/three.caf.json", "new dirty document")).commit, 4);
    EXPECT_FALSE(store.stage_checkpoint(4, checkpoint, error));
    drain();
    EXPECT_EQ(store.commit_sequence(), 4);
    EXPECT_EQ(store.files_sequence(), 2);
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_EQ(file(checkpoint[0].path), checkpoint[0].bytes);
    EXPECT_EQ(file(checkpoint[1].path), checkpoint[1].bytes);
    const auto tail = recovery(2);
    ASSERT_EQ(tail.size(), 2u);
    EXPECT_EQ(tail[0].commit, 3);
    EXPECT_EQ(tail[1].commit, 4);
    const auto documents = dirty();
    ASSERT_EQ(documents.size(), 2u);
    const auto one = std::ranges::find(documents, "shared/areas/one.caf.json", &WorkspaceDirtyDocument::path);
    const auto three = std::ranges::find(documents, "shared/areas/three.caf.json", &WorkspaceDirtyDocument::path);
    ASSERT_NE(one, documents.end());
    ASSERT_NE(three, documents.end());
    EXPECT_EQ(one->base_digest, detail::workspace_digest(checkpoint[0].bytes));
    EXPECT_EQ(one->first_sequence, 3);
    EXPECT_EQ(one->last_sequence, 3);
    EXPECT_EQ(three->base_digest, detail::workspace_digest("three original"));
    EXPECT_EQ(three->first_sequence, 4);
    const std::array final_checkpoint{replacement(one->path, "one at cut four"), replacement(three->path, "three at cut four")};
    ASSERT_TRUE(store.stage_checkpoint(4, final_checkpoint, error)) << error;
    store.close();
    ASSERT_TRUE(store.open(project, error)) << error; // Finishes the complete staged head.
    EXPECT_FALSE(store.fenced());
    EXPECT_EQ(store.files_sequence(), 4);
    EXPECT_EQ(file(final_checkpoint[0].path), final_checkpoint[0].bytes);
    EXPECT_EQ(file(final_checkpoint[1].path), final_checkpoint[1].bytes);
    EXPECT_TRUE(dirty().empty());
    EXPECT_TRUE(recovery(4).empty());
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_documents"), 0);
    EXPECT_EQ(commit(change(5, "shared/areas/one.caf.json", "ordinary replacement after checkpoint")).commit, 5);
    drain();
}

TEST_F(ServerWorkspace, CompactCheckpointRequiresExactAllDirtyCoverageAtCurrentHead)
{
    start();
    auto request = operation(1, "shared/areas/one.caf.json");
    request.documents.push_back({"shared/areas/two.caf.json", detail::workspace_digest(file("shared/areas/two.caf.json")), 1024});
    ASSERT_EQ(commit_operation(request).commit, 1);
    const std::array valid{replacement("shared/areas/one.caf.json", "one checkpoint"), replacement("shared/areas/two.caf.json", "two checkpoint")};
    EXPECT_FALSE(store.stage_checkpoint(0, valid, error));
    EXPECT_FALSE(store.stage_checkpoint(2, valid, error));
    EXPECT_FALSE(store.stage_checkpoint(1, std::span{valid}.first(1), error));
    auto invalid = valid;
    invalid[1] = invalid[0];
    EXPECT_FALSE(store.stage_checkpoint(1, invalid, error));
    invalid = valid;
    invalid[1] = replacement("shared/module.ifo.json", "unrelated");
    EXPECT_FALSE(store.stage_checkpoint(1, invalid, error));
    invalid = valid;
    invalid[1].expected_digest = detail::workspace_digest("different baseline");
    EXPECT_FALSE(store.stage_checkpoint(1, invalid, error));
    EXPECT_FALSE(store.fenced());
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_EQ(store.files_sequence(), 0);
    EXPECT_EQ(recovery().size(), 1u);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    const auto bypass = change(2, "shared/areas/one.caf.json", "must not bypass journal");
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_changes(std::span{&bypass, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::unknown);
    ASSERT_TRUE(store.stage_checkpoint(1, valid, error)) << error;
    EXPECT_FALSE(store.stage_checkpoint(1, valid, error));
    drain();
}

TEST_F(ServerWorkspace, CompactReceiptsRetainRejectionsNoOpsAndRejectIdentityReuse)
{
    start();
    auto noop = operation(1, "shared/areas/one.caf.json");
    noop.documents.clear();
    noop.operations.clear();
    noop.history.clear();
    EXPECT_EQ(commit_operation(noop).status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(commit_operation(noop).commit, 0);
    auto rejected = operation(2, "shared/areas/one.caf.json");
    rejected.rejection = "host rejected field assignment";
    EXPECT_EQ(commit_operation(rejected).status, WorkspaceOutcomeStatus::rejected);
    auto malformed = operation(3, "shared/areas/one.caf.json");
    malformed.operations.clear();
    EXPECT_EQ(commit_operation(malformed).status, WorkspaceOutcomeStatus::rejected);
    malformed = operation(4, "shared/areas/one.caf.json");
    malformed.documents.clear();
    EXPECT_EQ(commit_operation(malformed).status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_TRUE(recovery().empty());
    EXPECT_TRUE(dirty().empty());
    auto changed_identity = rejected;
    changed_identity.request.digest = detail::workspace_digest("different request");
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_operations(std::span{&changed_identity, 1}, std::span{&out, 1}, error));
    store.close();
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(commit_operation(rejected).status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(commit_operation(noop).status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(store.commit_sequence(), 0);
}

TEST_F(ServerWorkspace, CompactOperationBoundsAndReaderPagesPreserveOutputOnFailure)
{
    start();
    int64_t sequence = 0;
    for (const auto path : {"../escape", "shared/../escape", "rollnw.json", "shared/.git/config"}) {
        auto request = operation(++sequence, "shared/areas/one.caf.json");
        request.documents[0].path = path;
        EXPECT_EQ(commit_operation(request).status, WorkspaceOutcomeStatus::rejected);
    }
    auto invalid = operation(++sequence, "shared/areas/one.caf.json");
    invalid.documents.push_back(invalid.documents[0]);
    EXPECT_EQ(commit_operation(invalid).status, WorkspaceOutcomeStatus::rejected);
    invalid = operation(++sequence, "shared/areas/one.caf.json");
    invalid.documents[0].base_digest = "bad digest";
    EXPECT_EQ(commit_operation(invalid).status, WorkspaceOutcomeStatus::rejected);
    invalid = operation(++sequence, "shared/areas/one.caf.json", std::string(workspace_operation_limit + 1, 'x'));
    EXPECT_EQ(commit_operation(invalid).status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 0);
    for (int i = 0; i < 3; ++i) {
        ASSERT_EQ(commit_operation(operation(++sequence, "shared/areas/one.caf.json", std::string(workspace_operation_limit, static_cast<char>('a' + i)))).status,
            WorkspaceOutcomeStatus::committed);
    }
    auto page = recovery();
    ASSERT_EQ(page.size(), 2u); // 8 MiB page cap, even when count=16.
    EXPECT_EQ(page[0].operations.size(), workspace_operation_limit);
    EXPECT_EQ(page[1].operations.size(), workspace_operation_limit);
    EXPECT_FALSE(store.read_recovery_records(0, 0, page, error));
    EXPECT_FALSE(store.read_recovery_records(0, 17, page, error));
    EXPECT_FALSE(store.read_recovery_records(-1, 1, page, error));
    ASSERT_EQ(page.size(), 2u);
    EXPECT_EQ(page[0].operations.front(), 'a');
    EXPECT_EQ(page[1].operations.back(), 'b');
    const auto last = recovery(2);
    ASSERT_EQ(last.size(), 1u);
    EXPECT_EQ(last[0].commit, 3);
    EXPECT_EQ(last[0].operations.front(), 'c');
}

TEST_F(ServerWorkspace, CompactJournalBytesApplyBackpressureWithoutConsumingTheRequest)
{
    start();
    for (int64_t i = 1; i <= 16; ++i) {
        ASSERT_EQ(commit_operation(operation(i, "shared/areas/one.caf.json", std::string(workspace_operation_limit, 'x'))).commit, i);
    }
    EXPECT_EQ(sql("SELECT sum(length(operations)) FROM recovery_records"), static_cast<int64_t>(workspace_journal_limit));
    const auto blocked = operation(17, "shared/areas/one.caf.json", "retry after checkpoint");
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_operations(std::span{&blocked, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::unknown);
    EXPECT_FALSE(store.fenced());
    ASSERT_TRUE(store.query_outcomes(std::span{&blocked.request, 1}, std::span{&out, 1}, error)) << error;
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::not_committed);
    const auto same_bytes = replacement("shared/areas/one.caf.json", file("shared/areas/one.caf.json"));
    ASSERT_TRUE(store.stage_checkpoint(16, std::span{&same_bytes, 1}, error)) << error;
    drain();
    EXPECT_EQ(commit_operation(blocked).commit, 17);
}

TEST_F(ServerWorkspace, CompactJournalRecordLimitRetainsHistoryIndependentRecovery)
{
    start();
    for (int64_t i = 1; i <= static_cast<int64_t>(workspace_journal_records_limit); ++i) {
        auto request = operation(i, "shared/areas/one.caf.json", "small operation");
        if (i > 128) {
            request.history.push_back({WorkspaceHistoryMutationKind::erase, i - 128, "synthetic forward history", {}, {}});
        }
        ASSERT_EQ(commit_operation(request).commit, i);
        if (i % 1024 == 0) {
            const WorkspaceAcknowledgment ack{stream.number, i};
            ASSERT_TRUE(store.acknowledge_outcomes(std::span{&ack, 1}, error)) << error;
        }
    }
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), static_cast<int64_t>(workspace_journal_records_limit));
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 128);
    auto request = operation(workspace_journal_records_limit + 1, "shared/areas/one.caf.json");
    request.history.push_back({WorkspaceHistoryMutationKind::erase, workspace_journal_records_limit + 1 - 128, "synthetic forward history", {}, {}});
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_operations(std::span{&request, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::unknown);
    EXPECT_FALSE(store.fenced());
    ASSERT_TRUE(store.query_outcomes(std::span{&request.request, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::not_committed);
    const auto page = recovery(0, 1);
    ASSERT_EQ(page.size(), 1u);
    EXPECT_EQ(page[0].commit, 1); // Receipt/history eviction did not evict recovery.
}

TEST_F(ServerWorkspace, CompactDirtyLimitKeepsEarlierBatchOutcomesAndUnconsumedTail)
{
    start();
    std::vector<std::string> paths;
    for (size_t i = 0; i < 17; ++i) {
        paths.push_back("shared/areas/dirty-" + std::to_string(i) + ".caf.json");
        write(paths.back(), "original " + std::to_string(i));
        if (i < 15) { ASSERT_EQ(commit_operation(operation(i + 1, paths.back())).status, WorkspaceOutcomeStatus::committed); }
    }
    const std::array batch{operation(16, paths[15]), operation(17, paths[16]), operation(18, paths[0])};
    std::array<WorkspaceOutcome, 3> output;
    EXPECT_FALSE(store.commit_operations(batch, output, error));
    EXPECT_EQ(output[0].status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(output[0].commit, 16);
    EXPECT_EQ(output[1].status, WorkspaceOutcomeStatus::unknown);
    EXPECT_EQ(output[2].status, WorkspaceOutcomeStatus::unknown);
    EXPECT_EQ(store.commit_sequence(), 16);
    EXPECT_EQ(dirty().size(), workspace_file_limit);
    EXPECT_FALSE(store.fenced());
    std::vector<WorkspaceChange> checkpoint;
    for (size_t i = 0; i < 16; ++i) {
        checkpoint.push_back(replacement(paths[i], file(paths[i])));
    }
    ASSERT_TRUE(store.stage_checkpoint(16, checkpoint, error)) << error;
    drain();
    std::array<WorkspaceOutcome, 2> retried;
    ASSERT_TRUE(store.commit_operations(std::span{batch}.subspan(1), retried, error)) << error;
    EXPECT_EQ(retried[0].commit, 17);
    EXPECT_EQ(retried[1].commit, 18);
}

TEST_F(ServerWorkspace, CompactStreamExpiryNeverDeletesUncheckpointedRecovery)
{
    start();
    const auto request = operation(1, "shared/areas/one.caf.json", "must survive expired author");
    ASSERT_EQ(commit_operation(request).commit, 1);
    sql("UPDATE streams SET expires=1");
    const WorkspaceStreamGrant grant{"new principal", now()};
    WorkspaceStream replacement_stream;
    ASSERT_TRUE(store.create_streams(std::span{&grant, 1}, std::span{&replacement_stream, 1}, error)) << error;
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 1);
    EXPECT_EQ(commit_operation(request).status, WorkspaceOutcomeStatus::expired);
    store.close();
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    ASSERT_EQ(recovery().size(), 1u);
    EXPECT_EQ(recovery()[0].operations, request.operations);
    ASSERT_TRUE(store.complete_recovery(1, error));
    const auto checkpoint = replacement("shared/areas/one.caf.json", "checkpoint after author expiry");
    ASSERT_TRUE(store.stage_checkpoint(1, std::span{&checkpoint, 1}, error)) << error;
    drain();
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_TRUE(dirty().empty());
}

TEST_F(ServerWorkspace, CompactCheckpointReservationsBoundAggregatePostimagesBeforeAdmission)
{
    start();
    std::vector<std::string> paths;
    for (size_t i = 0; i < 5; ++i) {
        paths.push_back("shared/areas/reserved-" + std::to_string(i) + ".caf.json");
        write(paths.back(), "source");
    }
    for (int64_t i = 0; i < 4; ++i) {
        auto request = operation(i + 1, paths[i]);
        request.documents[0].checkpoint_bytes = workspace_document_limit;
        ASSERT_EQ(commit_operation(request).commit, i + 1);
    }
    auto next = operation(5, paths[4]);
    next.documents[0].checkpoint_bytes = workspace_document_limit;
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_operations(std::span{&next, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::unknown);
    EXPECT_FALSE(store.fenced());
    ASSERT_TRUE(store.query_outcomes(std::span{&next.request, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::not_committed);
    auto shrink = operation(5, paths[0], "shrink reservation");
    shrink.documents[0].checkpoint_bytes = 1024;
    ASSERT_EQ(commit_operation(shrink).commit, 5);
    auto small = operation(6, paths[4], "small fifth document");
    ASSERT_EQ(commit_operation(small).commit, 6);
    auto growth = operation(7, paths[0], "grow reservation");
    growth.documents[0].checkpoint_bytes = workspace_document_limit;
    EXPECT_FALSE(store.commit_operations(std::span{&growth, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::unknown);
    EXPECT_EQ(store.commit_sequence(), 6);
    const auto documents = dirty();
    ASSERT_EQ(documents.size(), 5u);
    EXPECT_EQ(documents[0].checkpoint_bytes, 1024u);
    std::vector<WorkspaceChange> checkpoint;
    for (const auto& path : paths) {
        checkpoint.push_back(replacement(path, "checkpoint"));
    }
    checkpoint[0].bytes.resize(1025, 'x');
    EXPECT_FALSE(store.stage_checkpoint(6, checkpoint, error));
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_EQ(recovery().size(), 6u);
    store.close();
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(store.complete_recovery(6, error));
    checkpoint[0].bytes.resize(1024);
    ASSERT_TRUE(store.stage_checkpoint(6, checkpoint, error)) << error;
    drain();
    EXPECT_EQ(file(paths[0]).size(), 1024u);
}

TEST_F(ServerWorkspace, CompactCheckpointReservationsRejectInvalidAndUndersizedFirstTouch)
{
    start();
    int64_t sequence = 0;
    for (const auto bound : {uint64_t{0}, uint64_t{1}, uint64_t{workspace_document_limit + 1}}) {
        auto request = operation(++sequence, "shared/areas/one.caf.json");
        request.documents[0].checkpoint_bytes = bound;
        EXPECT_EQ(commit_operation(request).status, WorkspaceOutcomeStatus::rejected);
    }
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_TRUE(dirty().empty());
    EXPECT_TRUE(recovery().empty());
}

TEST_F(ServerWorkspace, CompactLaterShrinkReservationDoesNotInvalidateFrozenCheckpoint)
{
    start();
    auto first = operation(1, "shared/areas/one.caf.json");
    first.documents[0].checkpoint_bytes = 4096;
    ASSERT_EQ(commit_operation(first).commit, 1);
    const auto checkpoint = replacement("shared/areas/one.caf.json", std::string(4096, 'x'));
    ASSERT_TRUE(store.stage_checkpoint(1, std::span{&checkpoint, 1}, error)) << error;
    auto shrink = operation(2, "shared/areas/one.caf.json", "synthetic shrinking edit");
    shrink.documents[0].checkpoint_bytes = 32;
    ASSERT_EQ(commit_operation(shrink).commit, 2);
    drain();
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_EQ(file(checkpoint.path).size(), 4096u);
    ASSERT_EQ(dirty().size(), 1u);
    EXPECT_EQ(dirty()[0].checkpoint_bytes, 32u);
    store.close();
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(store.complete_recovery(2, error));
    const auto final_checkpoint = replacement(checkpoint.path, std::string(32, 'y'));
    ASSERT_TRUE(store.stage_checkpoint(2, std::span{&final_checkpoint, 1}, error)) << error;
    drain();
    EXPECT_EQ(store.files_sequence(), 2);
    EXPECT_EQ(file(checkpoint.path), final_checkpoint.bytes);
}

TEST_F(ServerWorkspace, CompactExternalBaselineChangesRejectRecoveryAndCheckpointPublication)
{
    start();
    const auto original = file("shared/areas/one.caf.json");
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    store.close();
    write("shared/areas/one.caf.json", "external version");
    EXPECT_FALSE(store.open_for_recovery(project, error));
    EXPECT_EQ(file("shared/areas/one.caf.json"), "external version");
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 1);
    write("shared/areas/one.caf.json", original);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(store.complete_recovery(1, error));
    const auto checkpoint = replacement("shared/areas/one.caf.json", "accepted checkpoint");
    ASSERT_TRUE(store.stage_checkpoint(1, std::span{&checkpoint, 1}, error)) << error;
    write("shared/areas/one.caf.json", "external after staging");
    EXPECT_FALSE(store.drain_pending_files(error));
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(store.files_sequence(), 0);
    EXPECT_EQ(file("shared/areas/one.caf.json"), "external after staging");
    const auto next = operation(2, "shared/areas/one.caf.json");
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_operations(std::span{&next, 1}, std::span{&out, 1}, error));
    write("shared/areas/one.caf.json", original);
    drain();
    EXPECT_FALSE(store.fenced());
    EXPECT_EQ(file("shared/areas/one.caf.json"), "accepted checkpoint");
}

TEST_F(ServerWorkspace, CompactSqlAbortRollsBackJournalMembershipAndReceiptTogether)
{
    start();
    auto request = operation(1, "shared/areas/one.caf.json");
    request.documents.push_back({"shared/areas/two.caf.json", detail::workspace_digest(file("shared/areas/two.caf.json")), 1024});
    sql("CREATE TRIGGER fail_recovery_member BEFORE INSERT ON recovery_documents WHEN NEW.ordinal=1 BEGIN SELECT RAISE(ABORT,'membership failure'); END");
    WorkspaceOutcome out;
    EXPECT_FALSE(store.commit_operations(std::span{&request, 1}, std::span{&out, 1}, error));
    EXPECT_EQ(out.status, WorkspaceOutcomeStatus::unknown);
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM dirty_documents"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 0);
    store.close();
    sql("DROP TRIGGER fail_recovery_member");
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(commit_operation(request).commit, 1);
    EXPECT_EQ(recovery()[0].paths.size(), 2u);
}

TEST_F(ServerWorkspace, CompactCheckpointSqlAbortRetainsEveryRecoveryRecord)
{
    start();
    auto request = operation(1, "shared/areas/one.caf.json");
    request.documents.push_back({"shared/areas/two.caf.json", detail::workspace_digest(file("shared/areas/two.caf.json")), 1024});
    ASSERT_EQ(commit_operation(request).commit, 1);
    const std::array checkpoint{replacement("shared/areas/one.caf.json", "one checkpoint"), replacement("shared/areas/two.caf.json", "two checkpoint")};
    sql("CREATE TRIGGER fail_checkpoint_member BEFORE INSERT ON pending_files WHEN NEW.ordinal=1 BEGIN SELECT RAISE(ABORT,'checkpoint failure'); END");
    EXPECT_FALSE(store.stage_checkpoint(1, checkpoint, error));
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_batch"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 1);
    store.close();
    sql("DROP TRIGGER fail_checkpoint_member");
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(store.complete_recovery(1, error));
    ASSERT_TRUE(store.stage_checkpoint(1, checkpoint, error)) << error;
    sql("CREATE TRIGGER fail_recovery_cleanup BEFORE DELETE ON recovery_records BEGIN SELECT RAISE(ABORT,'cleanup failure'); END");
    EXPECT_FALSE(store.drain_pending_files(error));
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(file(checkpoint[0].path), checkpoint[0].bytes);
    EXPECT_EQ(file(checkpoint[1].path), checkpoint[1].bytes);
    EXPECT_EQ(sql("SELECT files_seq FROM workspace"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 1);
    store.close();
    sql("DROP TRIGGER fail_recovery_cleanup");
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 0);
}

TEST_F(ServerWorkspace, CompactCorruptRowsRejectReopenAndPreserveReaderOutput)
{
    start();
    auto request = operation(1, "shared/areas/one.caf.json", "original operation");
    request.documents.push_back({"shared/areas/two.caf.json", detail::workspace_digest(file("shared/areas/two.caf.json")), 1024});
    ASSERT_EQ(commit_operation(request).commit, 1);
    const auto original = file("shared/areas/one.caf.json");
    auto rows = recovery();
    ASSERT_EQ(rows.size(), 1u);
    sql("UPDATE recovery_records SET operations='corrupt operation'");
    EXPECT_FALSE(store.read_recovery_records(0, 16, rows, error));
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].operations, request.operations);
    store.close();
    EXPECT_FALSE(store.open_for_recovery(project, error));
    sql("UPDATE recovery_records SET operations='original operation'");
    sql("DELETE FROM recovery_documents WHERE ordinal=1");
    EXPECT_FALSE(store.open_for_recovery(project, error));
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 1);
    EXPECT_EQ(file("shared/areas/one.caf.json"), original);
}

TEST_F(ServerWorkspace, CompactV2MigrationPreservesCleanAndPendingAcceptedState)
{
    const auto baseline = project;
    for (bool pending : {false, true}) {
        project = root / (pending ? "v2-pending" : "v2-clean");
        fs::copy(baseline, project, fs::copy_options::recursive);
        create_v2(pending);
        const auto original = file("shared/areas/one.caf.json");
        ASSERT_TRUE(store.open(project, error)) << error;
        EXPECT_EQ(sql("PRAGMA user_version"), 3);
        EXPECT_EQ(store.token(), std::string(64, 'a'));
        EXPECT_EQ(store.commit_sequence(), 1);
        EXPECT_EQ(store.files_sequence(), 1);
        EXPECT_EQ(sql("SELECT next_stream FROM workspace"), 8);
        EXPECT_EQ(sql("SELECT count(*) FROM streams WHERE id=7 AND last_sequence=1"), 1);
        EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE sequence=1 AND events='legacy events' AND inverse='legacy inverse'"), 1);
        const WorkspaceRequest accepted{store.token(), 7, 1, detail::workspace_digest("legacy request")};
        WorkspaceOutcome out;
        ASSERT_TRUE(store.query_outcomes(std::span{&accepted, 1}, std::span{&out, 1}, error));
        EXPECT_EQ(out.status, WorkspaceOutcomeStatus::committed);
        EXPECT_EQ(out.commit, 1);
        EXPECT_EQ(file("shared/areas/one.caf.json"), pending ? "v2 accepted" : original);
        EXPECT_TRUE(recovery(1).empty());
        store.close();
    }
}

TEST_F(ServerWorkspace, CompactCorruptDirtyMetadataPreservesReaderOutputAndFencesRecovery)
{
    start();
    ASSERT_EQ(commit_operation(operation(1, "shared/areas/one.caf.json")).commit, 1);
    auto documents = dirty();
    ASSERT_EQ(documents.size(), 1u);
    const auto baseline = documents[0].base_digest;
    sql("UPDATE dirty_documents SET first_sequence=2,last_sequence=2");
    EXPECT_FALSE(store.read_dirty_documents(documents, error));
    EXPECT_TRUE(store.fenced());
    ASSERT_EQ(documents.size(), 1u);
    EXPECT_EQ(documents[0].first_sequence, 1);
    EXPECT_EQ(documents[0].last_sequence, 1);
    EXPECT_EQ(documents[0].base_digest, baseline);
    store.close();
    EXPECT_FALSE(store.open_for_recovery(project, error));
    EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 1);
}

TEST_F(ServerWorkspace, CompactV2MigrationRefusesCorruptPendingDataBeforeUpgrade)
{
    create_v2(true);
    const auto original = file("shared/areas/one.caf.json");
    sql("UPDATE pending_files SET after_hash=printf('%064d',0)");
    EXPECT_FALSE(store.open(project, error));
    EXPECT_EQ(sql("PRAGMA user_version"), 2);
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 1);
    EXPECT_EQ(file("shared/areas/one.caf.json"), original);
}

detail::WorkspaceJsonMetrics encoded_json_metrics(const Json& value, uint32_t depth)
{
    const auto encoded = detail::encode_workspace_json(value, workspace_commit_limit);
    size_t events = 0;
    const auto parsed = Json::parse(encoded, [&](int, Json::parse_event_t, Json&) {
        ++events;
        return true;
    });
    EXPECT_FALSE(parsed.is_discarded());
    Json nested = value;
    std::string prefix, suffix;
    for (uint32_t i = 0; i < depth; ++i) {
        Json parent = Json::array();
        parent.push_back(std::move(nested));
        nested = std::move(parent);
        prefix += "[\n" + std::string(4 * (i + 1), ' ');
        suffix = "\n" + std::string(4 * i, ' ') + "]" + suffix;
    }
    const auto contextual = detail::encode_workspace_json(nested, workspace_commit_limit);
    EXPECT_TRUE(contextual.starts_with(prefix));
    EXPECT_TRUE(contextual.ends_with(suffix));
    return {contextual.size() - prefix.size() - suffix.size(), events};
}

TEST(WorkspaceFiles, JsonMetricsPermitBoundedColdBaselineAllowance)
{
    const Json value = std::string(512 * 1024, 'x');
    std::array<detail::WorkspaceJsonMeasure, 128> input;
    input.fill({&value, 0});
    std::array<detail::WorkspaceJsonMetrics, 128> output;
    output.fill({123, 456});
    const auto unchanged = output;
    std::string error;
    EXPECT_FALSE(detail::measure_workspace_json(input, output, error));
    EXPECT_EQ(output, unchanged);
    constexpr size_t allowance = (512 * 1024 + 2) * 128;
    ASSERT_TRUE(detail::measure_workspace_json(input, output, error, allowance)) << error;
    for (const auto& row : output) {
        EXPECT_EQ(row.bytes, 512u * 1024 + 2);
        EXPECT_EQ(row.events, 1u);
    }
    const auto measured = output;
    EXPECT_FALSE(detail::measure_workspace_json(input, output, error, 0));
    EXPECT_EQ(output, measured);
    EXPECT_FALSE(detail::measure_workspace_json(input, output, error, size_t{2} * 1024 * 1024 * 1024 + 1));
    EXPECT_EQ(output, measured);
    EXPECT_TRUE(detail::measure_workspace_json({}, {}, error, 0));
}

TEST(WorkspaceFiles, JsonMetricsMatchScalarCompoundAndContextualEncoding)
{
    const std::string escaped = std::string{"\0\b\f\n\r\t\"\\/\x1f", 10} + " café 日本語 🎲";
    const std::vector<Json> values{
        nullptr, false, true, int64_t{0}, INT64_MIN, UINT64_MAX, -0.0, 1.0, 1e-25,
        std::numeric_limits<double>::max(), std::numeric_limits<double>::min(), std::numeric_limits<double>::denorm_min(),
        "", escaped, Json::array(), Json::object(),
        Json::array({1, Json::array(), Json{{"empty", Json::object()}, {escaped, escaped}}, nullptr}),
        Json{{"array", {false, "line\nbreak", Json{{"nested", 7.125}}}}, {"object", {{"enabled", true}}}}};
    std::vector<detail::WorkspaceJsonMeasure> input;
    std::vector<detail::WorkspaceJsonMetrics> expected;
    for (const auto& value : values) {
        for (const uint32_t depth : {0u, 1u, 7u}) {
            input.push_back({&value, depth});
            expected.push_back(encoded_json_metrics(value, depth));
        }
    }
    std::vector<detail::WorkspaceJsonMetrics> output(input.size(), {123, 456});
    std::string error = "previous diagnostic";
    ASSERT_TRUE(detail::measure_workspace_json(input, output, error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(output, expected);
    EXPECT_EQ(output[0].events, 1u);      // Scalar null.
    EXPECT_EQ(output[14 * 3].events, 2u); // Empty array still has start/end events.
    EXPECT_EQ(output[15 * 3].events, 2u); // Empty object has no key events.
}

TEST(WorkspaceFiles, JsonMetricsMatchParsedNativeResourceFixtures)
{
    const auto root = fs::path{"test_data"};
    std::vector<Json> documents;
    for (const auto* path : {"user/development/pl_agent_001.utc.json", "user/scratch/repute.fac.json"}) {
        documents.push_back(Json::parse(detail::read_workspace_file(root / path, workspace_document_limit)));
        ASSERT_TRUE(documents.back().is_object());
    }
    ASSERT_TRUE(documents[0].contains("components"));
    const std::array input{
        detail::WorkspaceJsonMeasure{&documents[0], 0},
        detail::WorkspaceJsonMeasure{&documents[0].at("components"), 1},
        detail::WorkspaceJsonMeasure{&documents[1], 0},
        detail::WorkspaceJsonMeasure{&documents[1].at("factions"), 1}};
    std::array<detail::WorkspaceJsonMetrics, input.size()> output;
    std::string error;
    ASSERT_TRUE(detail::measure_workspace_json(input, output, error)) << error;
    for (size_t i = 0; i < input.size(); ++i) {
        EXPECT_EQ(output[i], encoded_json_metrics(*input[i].value, input[i].depth)) << i;
    }
}

TEST(WorkspaceFiles, JsonMetricsEnforceAbsoluteDepthBeforeSerialization)
{
    Json nested = nullptr;
    for (size_t i = 0; i < 256; ++i) {
        Json parent = Json::array();
        parent.push_back(std::move(nested));
        nested = std::move(parent);
    }
    const Json scalar = 7, empty = Json::object(), compound = Json::array({1});
    std::array input{
        detail::WorkspaceJsonMeasure{&nested, 0},
        detail::WorkspaceJsonMeasure{&scalar, 256},
        detail::WorkspaceJsonMeasure{&empty, 256},
        detail::WorkspaceJsonMeasure{&compound, 255}};
    std::array<detail::WorkspaceJsonMetrics, input.size()> output;
    std::string error;
    ASSERT_TRUE(detail::measure_workspace_json(input, output, error)) << error;
    EXPECT_EQ(output[0].bytes, detail::encode_workspace_json(nested, workspace_commit_limit).size());
    EXPECT_EQ(output[0].events, 513u);
    EXPECT_EQ(output[1], (detail::WorkspaceJsonMetrics{1, 1}));
    EXPECT_EQ(output[2], (detail::WorkspaceJsonMetrics{2, 2}));
    EXPECT_EQ(output[3], encoded_json_metrics(compound, 255));
    const auto previous = output;
    input[3].depth = 256;
    EXPECT_FALSE(detail::measure_workspace_json(input, output, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(output, previous);
    input[3] = {&scalar, UINT32_MAX};
    EXPECT_FALSE(detail::measure_workspace_json(input, output, error));
    EXPECT_EQ(output, previous);
    input[3] = {&nested, 1};
    EXPECT_FALSE(detail::measure_workspace_json(input, output, error));
    EXPECT_EQ(output, previous);
}

TEST(WorkspaceFiles, JsonMetricsRejectUnsupportedAndMalformedLateRowsAtomically)
{
    const Json valid = Json{{"kept", {1, true, "日本語"}}};
    std::vector<Json> invalid{
        Json::binary({1, 2, 3}), Json::parse("{", nullptr, false),
        std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
        Json{{"nested", Json::array({Json::binary({4})})}}};
    for (const auto malformed : {"\xff", "\xc0\x80", "\xe0\x9f\xbf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf1\x80\x80"}) {
        invalid.emplace_back(std::string{malformed});
        invalid.push_back(Json{{std::string{malformed}, "value"}});
    }
    for (size_t i = 0; i < invalid.size(); ++i) {
        SCOPED_TRACE(i);
        const std::array input{detail::WorkspaceJsonMeasure{&valid, 0}, detail::WorkspaceJsonMeasure{&invalid[i], 1}};
        std::array output{detail::WorkspaceJsonMetrics{101, 102}, detail::WorkspaceJsonMetrics{201, 202}};
        const auto previous = output;
        std::string error;
        EXPECT_FALSE(detail::measure_workspace_json(input, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output, previous);
    }
}

TEST(WorkspaceFiles, JsonMetricsValidateBatchCapacityAndBorrowedRoots)
{
    std::string error = "old diagnostic";
    EXPECT_TRUE(detail::measure_workspace_json({}, {}, error));
    EXPECT_TRUE(error.empty());
    const Json scalar = false;
    const std::array input{detail::WorkspaceJsonMeasure{&scalar, 0}, detail::WorkspaceJsonMeasure{nullptr, 0}};
    std::array output{detail::WorkspaceJsonMetrics{1, 2}, detail::WorkspaceJsonMetrics{3, 4}};
    const auto previous = output;
    EXPECT_FALSE(detail::measure_workspace_json(input, output, error));
    EXPECT_EQ(output, previous);
    EXPECT_FALSE(detail::measure_workspace_json(std::span{input}.first(1), output, error));
    EXPECT_EQ(output, previous);
    EXPECT_FALSE(detail::measure_workspace_json({}, output, error));
    EXPECT_EQ(output, previous);
    std::array<detail::WorkspaceJsonMeasure, 129> oversized;
    oversized.fill({&scalar, 0});
    std::array<detail::WorkspaceJsonMetrics, 129> untouched;
    untouched.fill({5, 6});
    const auto saved = untouched;
    EXPECT_FALSE(detail::measure_workspace_json(oversized, untouched, error));
    EXPECT_EQ(untouched, saved);
}

TEST(WorkspaceFiles, JsonMetricsEnforceAggregateEventLimitWithoutDuplicatingSources)
{
    Json array = Json::array();
    array.get_ref<Json::array_t&>().resize(8190); // 8190 null values + start/end.
    auto excess = array;
    excess.push_back(nullptr);
    std::array<detail::WorkspaceJsonMeasure, 128> input;
    input.fill({&array, 0});
    std::array<detail::WorkspaceJsonMetrics, input.size()> output;
    std::string error;
    ASSERT_TRUE(detail::measure_workspace_json(input, output, error)) << error;
    size_t total = 0;
    for (const auto& row : output) {
        EXPECT_EQ(row.events, 8192u);
        total += row.events;
    }
    EXPECT_EQ(total, 1048576u);
    const auto previous = output;
    input.back().value = &excess;
    EXPECT_FALSE(detail::measure_workspace_json(input, output, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(output, previous);
}

TEST(WorkspaceFiles, JsonMetricsEnforceAggregateByteLimitWithoutRetainingEncodedBytes)
{
    constexpr size_t row_bytes = 512 * 1024;
    const Json value = std::string(row_bytes - 2, 'x'); // Two JSON quote bytes.
    const Json excess = std::string(row_bytes - 1, 'x');
    std::array<detail::WorkspaceJsonMeasure, 128> input;
    input.fill({&value, 0});
    std::array<detail::WorkspaceJsonMetrics, input.size()> output;
    std::string error;
    ASSERT_TRUE(detail::measure_workspace_json(input, output, error)) << error;
    size_t total = 0;
    for (const auto& row : output) {
        EXPECT_EQ(row.bytes, row_bytes);
        EXPECT_EQ(row.events, 1u);
        total += row.bytes;
    }
    EXPECT_EQ(total, 64u * 1024 * 1024);
    const auto previous = output;
    input.back().value = &excess;
    EXPECT_FALSE(detail::measure_workspace_json(input, output, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(output, previous);
}

#ifndef _WIN32
TEST(WorkspaceFiles, Utf8PathKeysRejectMalformedEncodingsWithContext)
{
    EXPECT_EQ(detail::workspace_path_key("Shared/café_🎲.txt"), "shared/café_🎲.txt");
    for (const auto invalid : {"\xff", "\xc0\x80", "\xe0\x9f\xbf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf1\x80\x80"}) {
        const std::string path = std::string{"shared/"} + invalid + ".txt";
        try {
            (void)detail::workspace_path_key(path);
            FAIL() << "Accepted malformed path";
        } catch (const std::runtime_error& ex) {
            const std::string message{ex.what()};
            EXPECT_NE(message.find("UTF-8"), message.npos);
            EXPECT_NE(message.find(path), message.npos);
            EXPECT_NE(message.find("[server/files]"), message.npos);
        }
    }
}

TEST_F(ServerWorkspace, NonAsciiPathsUseProjectConversionAndSymlinkTempsAreRejected)
{
    write("shared/café.txt", "old");
    start();
    auto request = change(1, "shared/café.txt", "new");
    EXPECT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
    fs::create_directories(root / "outside");
    fs::create_directory_symlink(root / "outside", project / "shared/.rollnw");
    EXPECT_FALSE(store.drain_pending_files(error));
    EXPECT_TRUE(fs::is_empty(root / "outside"));
    fs::remove(project / "shared/.rollnw");
    drain();
    EXPECT_EQ(file("shared/café.txt"), "new");
    fs::create_hard_link(project / "shared/café.txt", project / "shared/alias.txt");
    WorkspaceCommit alias;
    alias.request = {store.token(), stream.number, 2, detail::workspace_digest("alias")};
    alias.changes = {{"shared/alias.txt", detail::workspace_digest("new"), "rejected"}};
    EXPECT_EQ(commit(alias).status, WorkspaceOutcomeStatus::rejected);
}

TEST_F(ServerWorkspace, DifferentProcessCannotAcquireLiveOwnerLock)
{
    start();
    const auto child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        WorkspaceStore other;
        std::string diagnostic;
        _exit(other.open(project, diagnostic) ? 1 : 0);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
// Test-only VFS: real SQLite and real files, with failure/termination at each
// write, sync, truncate and journal-unlink boundary. No production fault hooks.
struct FaultState {
    sqlite3_vfs vfs{};
    sqlite3_vfs* base = nullptr;
    int mode = 0; // 0 I/O error, 1 crash before, 2 crash after, 3 disk full.
    int target = 0;
    int count = 0;
    bool active = false;
    bool fired = false;
};
FaultState* faults = nullptr;

struct FaultFile {
    sqlite3_file header{};
    sqlite3_file* real = nullptr;
};

sqlite3_file* real_file(sqlite3_file* file) { return reinterpret_cast<FaultFile*>(file)->real; }

template <typename F>
int fault_io(int error, F operation)
{
    if (!faults->active || ++faults->count != faults->target) { return operation(); }
    faults->fired = true;
    if (faults->mode == 0) { return error; }
    if (faults->mode == 3) { return SQLITE_FULL; }
    if (faults->mode == 1) { _exit(90); }
    const int result = operation();
    if (result == SQLITE_OK) { _exit(90); }
    return result;
}

int fault_close(sqlite3_file* file)
{
    auto* f = real_file(file);
    return f->pMethods->xClose(f);
}
int fault_read(sqlite3_file* file, void* out, int size, sqlite3_int64 offset)
{
    auto* f = real_file(file);
    return f->pMethods->xRead(f, out, size, offset);
}
int fault_write(sqlite3_file* file, const void* data, int size, sqlite3_int64 offset)
{
    auto* f = real_file(file);
    return fault_io(SQLITE_IOERR_WRITE, [&] { return f->pMethods->xWrite(f, data, size, offset); });
}
int fault_truncate(sqlite3_file* file, sqlite3_int64 size)
{
    auto* f = real_file(file);
    return fault_io(SQLITE_IOERR_TRUNCATE, [&] { return f->pMethods->xTruncate(f, size); });
}
int fault_sync(sqlite3_file* file, int flags)
{
    auto* f = real_file(file);
    return fault_io(SQLITE_IOERR_FSYNC, [&] { return f->pMethods->xSync(f, flags); });
}
int fault_size(sqlite3_file* file, sqlite3_int64* size)
{
    auto* f = real_file(file);
    return f->pMethods->xFileSize(f, size);
}
int fault_lock(sqlite3_file* file, int flags)
{
    auto* f = real_file(file);
    return f->pMethods->xLock(f, flags);
}
int fault_unlock(sqlite3_file* file, int flags)
{
    auto* f = real_file(file);
    return f->pMethods->xUnlock(f, flags);
}
int fault_reserved(sqlite3_file* file, int* out)
{
    auto* f = real_file(file);
    return f->pMethods->xCheckReservedLock(f, out);
}
int fault_control(sqlite3_file* file, int op, void* arg)
{
    auto* f = real_file(file);
    return f->pMethods->xFileControl(f, op, arg);
}
int fault_sector(sqlite3_file* file)
{
    auto* f = real_file(file);
    return f->pMethods->xSectorSize(f);
}
int fault_characteristics(sqlite3_file* file)
{
    auto* f = real_file(file);
    return f->pMethods->xDeviceCharacteristics(f);
}

const sqlite3_io_methods fault_methods{
    1, fault_close, fault_read, fault_write, fault_truncate, fault_sync, fault_size,
    fault_lock, fault_unlock, fault_reserved, fault_control, fault_sector, fault_characteristics,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};

int fault_open(sqlite3_vfs*, const char* name, sqlite3_file* file, int flags, int* output_flags)
{
    auto* wrapper = new (file) FaultFile{};
    wrapper->real = reinterpret_cast<sqlite3_file*>(reinterpret_cast<std::byte*>(file) + sizeof(FaultFile));
    const int result = faults->base->xOpen(faults->base, name, wrapper->real, flags, output_flags);
    if (result == SQLITE_OK) { file->pMethods = &fault_methods; }
    return result;
}

int fault_delete(sqlite3_vfs*, const char* name, int sync_directory)
{
    return fault_io(SQLITE_IOERR_DELETE, [&] { return faults->base->xDelete(faults->base, name, sync_directory); });
}

void install_faults(FaultState& state)
{
    faults = &state;
    state.base = sqlite3_vfs_find(nullptr);
    state.vfs = *state.base;
    state.vfs.zName = "rollnw-workspace-faults";
    state.vfs.szOsFile += static_cast<int>(sizeof(FaultFile));
    state.vfs.xOpen = fault_open;
    state.vfs.xDelete = fault_delete;
    if (sqlite3_vfs_register(&state.vfs, 1) != SQLITE_OK) { _exit(2); }
}

void ServerWorkspace::compact_sql_faults(int phase)
{
    // Each phase is a separate test/process budget: acceptance, checkpoint stage,
    // checkpoint completion with a later tail, and migration from the exact v2 DDL.
    if (phase == 3) {
        create_v2(false);
    } else {
        start();
    }
    WorkspaceOperationCommit first, later;
    std::array<WorkspaceChange, 2> checkpoint;
    if (phase != 3) {
        first = operation(1, "shared/areas/one.caf.json", "first recovery bytes");
        first.documents.push_back({"shared/areas/two.caf.json", detail::workspace_digest(file("shared/areas/two.caf.json")), 1024});
        later = operation(2, "shared/areas/one.caf.json", "later recovery bytes");
        checkpoint = {replacement("shared/areas/one.caf.json", "one at checkpoint"), replacement("shared/areas/two.caf.json", "two at checkpoint")};
    }
    const auto old_one = file("shared/areas/one.caf.json");
    const auto old_two = file("shared/areas/two.caf.json");
    const auto baseline = project;
    store.close();
    int checked = 0;
    for (int mode = 0; mode < 4; ++mode) {
        bool reached_end = false;
        for (int boundary = 1; boundary <= 256; ++boundary) {
            SCOPED_TRACE("phase=" + std::to_string(phase) + " mode=" + std::to_string(mode) + " boundary=" + std::to_string(boundary));
            project = root / ("compact-sql-" + std::to_string(phase) + "-" + std::to_string(mode) + "-" + std::to_string(boundary));
            fs::copy(baseline, project, fs::copy_options::recursive);
            const auto child = fork();
            ASSERT_GE(child, 0);
            if (child == 0) {
                FaultState state;
                state.mode = mode;
                state.target = boundary;
                install_faults(state);
                WorkspaceStore writer;
                std::string diagnostic;
                WorkspaceOutcome outcome;
                if (phase != 3) {
                    if (!writer.open(project, diagnostic)) { _exit(3); }
                    if (phase && !writer.commit_operations(std::span{&first, 1}, std::span{&outcome, 1}, diagnostic)) { _exit(4); }
                    if (phase == 2 && (!writer.stage_checkpoint(1, checkpoint, diagnostic) || !writer.commit_operations(std::span{&later, 1}, std::span{&outcome, 1}, diagnostic))) { _exit(7); }
                }
                state.active = true;
                const bool ok = phase == 0 ? writer.commit_operations(std::span{&first, 1}, std::span{&outcome, 1}, diagnostic)
                    : phase == 1           ? writer.stage_checkpoint(1, checkpoint, diagnostic)
                    : phase == 2           ? writer.drain_pending_files(diagnostic)
                                           : writer.open(project, diagnostic);
                if (phase != 3 && !ok && !writer.fenced()) { _exit(5); }
                _exit(!state.fired ? (ok ? 0 : 6) : (ok ? 11 : 10));
            }
            int status = 0;
            ASSERT_EQ(waitpid(child, &status, 0), child);
            ASSERT_TRUE(WIFEXITED(status));
            const int code = WEXITSTATUS(status);
            ASSERT_TRUE(code == 0 || code == 10 || code == 11 || code == 90) << code;
            ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
            if (phase == 3) {
                EXPECT_EQ(sql("PRAGMA user_version"), 3);
                EXPECT_EQ(store.token(), std::string(64, 'a'));
                EXPECT_EQ(store.commit_sequence(), 1);
                EXPECT_EQ(store.files_sequence(), 1);
                EXPECT_EQ(sql("SELECT count(*) FROM commits WHERE sequence=1"), 1);
                EXPECT_EQ(sql("SELECT count(*) FROM outcomes WHERE stream=7 AND sequence=1"), 1);
                EXPECT_EQ(file("shared/areas/one.caf.json"), old_one);
                EXPECT_EQ(file("shared/areas/two.caf.json"), old_two);
            } else {
                WorkspaceOutcome outcome;
                ASSERT_TRUE(store.query_outcomes(std::span{&first.request, 1}, std::span{&outcome, 1}, error)) << error;
                const bool committed = outcome.status == WorkspaceOutcomeStatus::committed;
                ASSERT_TRUE(committed || outcome.status == WorkspaceOutcomeStatus::not_committed);
                if (phase || code == 0 || code == 11) { ASSERT_TRUE(committed); }
                if (phase == 0) {
                    EXPECT_EQ(store.files_sequence(), 0);
                    EXPECT_EQ(store.commit_sequence(), committed ? 1 : 0);
                    const auto rows = recovery();
                    ASSERT_EQ(rows.size(), committed ? 1u : 0u);
                    if (committed) {
                        EXPECT_EQ(rows[0].operations, first.operations);
                        EXPECT_EQ(rows[0].paths.size(), 2u);
                    }
                    EXPECT_EQ(file("shared/areas/one.caf.json"), old_one);
                    EXPECT_EQ(file("shared/areas/two.caf.json"), old_two);
                } else if (phase == 1) {
                    ASSERT_TRUE(store.files_sequence() == 0 || store.files_sequence() == 1);
                    const bool checkpointed = store.files_sequence() == 1;
                    if (code == 0 || code == 11) { EXPECT_TRUE(checkpointed); }
                    EXPECT_EQ(file("shared/areas/one.caf.json"), checkpointed ? checkpoint[0].bytes : old_one);
                    EXPECT_EQ(file("shared/areas/two.caf.json"), checkpointed ? checkpoint[1].bytes : old_two);
                    const auto rows = recovery(store.files_sequence());
                    ASSERT_EQ(rows.size(), checkpointed ? 0u : 1u);
                    if (!checkpointed) { EXPECT_EQ(rows[0].operations, first.operations); }
                } else {
                    EXPECT_EQ(store.commit_sequence(), 2);
                    EXPECT_EQ(store.files_sequence(), 1);
                    EXPECT_EQ(file("shared/areas/one.caf.json"), checkpoint[0].bytes);
                    EXPECT_EQ(file("shared/areas/two.caf.json"), checkpoint[1].bytes);
                    const auto rows = recovery(1);
                    ASSERT_EQ(rows.size(), 1u);
                    EXPECT_EQ(rows[0].commit, 2);
                    EXPECT_EQ(rows[0].operations, later.operations);
                    const auto documents = dirty();
                    ASSERT_EQ(documents.size(), 1u);
                    EXPECT_EQ(documents[0].base_digest, detail::workspace_digest(checkpoint[0].bytes));
                    EXPECT_EQ(documents[0].first_sequence, 2);
                }
                if (store.fenced()) { ASSERT_TRUE(store.complete_recovery(store.commit_sequence(), error)) << error; }
                if (store.files_sequence() < store.commit_sequence()) {
                    if (phase == 2) {
                        const auto head = replacement("shared/areas/one.caf.json", "one after later operation");
                        ASSERT_TRUE(store.stage_checkpoint(2, std::span{&head, 1}, error)) << error;
                    } else {
                        ASSERT_TRUE(store.stage_checkpoint(1, checkpoint, error)) << error;
                    }
                    drain();
                }
                EXPECT_EQ(store.files_sequence(), store.commit_sequence());
                EXPECT_EQ(sql("SELECT count(*) FROM recovery_records"), 0);
            }
            store.close();
            ++checked;
            if (code == 0) {
                reached_end = true;
                break;
            }
        }
        EXPECT_TRUE(reached_end) << "Increase the bound if the compact SQLite I/O sequence grows";
    }
    RecordProperty("compact_sql_fault_cases", checked);
}

TEST_F(ServerWorkspace, CompactSqlFaultsPreserveAcceptedOperationsAndOutcomes)
{
    compact_sql_faults(0);
}

TEST_F(ServerWorkspace, CompactSqlFaultsPreserveFrozenCheckpointStaging)
{
    compact_sql_faults(1);
}

TEST_F(ServerWorkspace, CompactSqlFaultsPreserveLaterTailDuringCheckpointCompletion)
{
    compact_sql_faults(2);
}

TEST_F(ServerWorkspace, CompactSqlFaultsLeaveRecognizedV2OrV3Migration)
{
    compact_sql_faults(3);
}

TEST_F(ServerWorkspace, SqlCrashAndIoFaultsRecoverAcceptanceAndCleanup)
{
    start();
    auto request = change(1, "shared/areas/one.caf.json", "new one");
    request.changes.push_back(replacement("shared/areas/two.caf.json", "new two"));
    const auto old_one = file(request.changes[0].path);
    const auto old_two = file(request.changes[1].path);
    const auto baseline = project;
    store.close();
    for (int phase = 0; phase < 2; ++phase) {
        int checked = 0;
        for (int mode = 0; mode < 4; ++mode) {
            bool reached_end = false;
            for (int boundary = 1; boundary <= 256; ++boundary) {
                SCOPED_TRACE("phase=" + std::to_string(phase) + " mode=" + std::to_string(mode) + " boundary=" + std::to_string(boundary));
                project = root / ("sql-" + std::to_string(phase) + "-" + std::to_string(mode) + "-" + std::to_string(boundary));
                fs::copy(baseline, project, fs::copy_options::recursive);
                const auto child = fork();
                ASSERT_GE(child, 0);
                if (child == 0) {
                    FaultState state;
                    state.mode = mode;
                    state.target = boundary;
                    install_faults(state);
                    WorkspaceStore writer;
                    std::string diagnostic;
                    if (!writer.open(project, diagnostic)) { _exit(3); }
                    WorkspaceOutcome outcome;
                    if (phase && !writer.commit_changes(std::span{&request, 1}, std::span{&outcome, 1}, diagnostic)) { _exit(4); }
                    state.active = true;
                    const bool ok = phase ? writer.drain_pending_files(diagnostic)
                                          : writer.commit_changes(std::span{&request, 1}, std::span{&outcome, 1}, diagnostic);
                    if (!ok && !writer.fenced()) { _exit(5); }
                    _exit(!state.fired ? (ok ? 0 : 6) : (ok ? 11 : 10));
                }
                int status = 0;
                ASSERT_EQ(waitpid(child, &status, 0), child);
                ASSERT_TRUE(WIFEXITED(status));
                const auto code = WEXITSTATUS(status);
                ASSERT_TRUE(code == 0 || code == 10 || code == 11 || code == 90) << code;
                ASSERT_TRUE(store.open(project, error)) << error;
                WorkspaceOutcome outcome;
                ASSERT_TRUE(store.query_outcomes(std::span{&request.request, 1}, std::span{&outcome, 1}, error)) << error;
                const bool committed = outcome.status == WorkspaceOutcomeStatus::committed;
                EXPECT_TRUE(committed || outcome.status == WorkspaceOutcomeStatus::not_committed);
                if (phase || code == 0 || code == 11) { EXPECT_TRUE(committed); }
                EXPECT_EQ(file(request.changes[0].path), committed ? "new one" : old_one);
                EXPECT_EQ(file(request.changes[1].path), committed ? "new two" : old_two);
                EXPECT_EQ(store.commit_sequence(), committed ? 1 : 0);
                EXPECT_EQ(store.files_sequence(), store.commit_sequence());
                EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
                store.close();
                ++checked;
                if (code == 0) {
                    reached_end = true;
                    break;
                }
            }
            EXPECT_TRUE(reached_end) << "Increase the bound if the SQLite I/O sequence grows";
        }
        RecordProperty(phase ? "cleanup_fault_cases" : "acceptance_fault_cases", checked);
    }
}

TEST_F(ServerWorkspace, InterruptedMetadataInitializationNeverImportsOrResetsForeignData)
{
    const auto baseline = project;
    int checked = 0;
    for (int mode = 0; mode < 4; ++mode) {
        bool reached_end = false;
        for (int boundary = 1; boundary <= 256; ++boundary) {
            project = root / ("initialize-" + std::to_string(mode) + "-" + std::to_string(boundary));
            fs::copy(baseline, project, fs::copy_options::recursive);
            const auto child = fork();
            ASSERT_GE(child, 0);
            if (child == 0) {
                FaultState state;
                state.mode = mode;
                state.target = boundary;
                install_faults(state);
                state.active = true;
                WorkspaceStore writer;
                std::string diagnostic;
                const bool ok = writer.create(project, diagnostic);
                _exit(!state.fired ? (ok ? 0 : 2) : (ok ? 11 : 10));
            }
            int status = 0;
            ASSERT_EQ(waitpid(child, &status, 0), child);
            ASSERT_TRUE(WIFEXITED(status));
            const auto code = WEXITSTATUS(status);
            ASSERT_TRUE(code == 0 || code == 10 || code == 11 || code == 90) << code;
            if (!store.open(project, error)) { ASSERT_TRUE(store.create(project, error)) << error; }
            EXPECT_EQ(store.pending_sequence(), 0);
            EXPECT_EQ(store.commit_sequence(), 0);
            EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
            EXPECT_EQ(file(".rollnw/cache/unrelated.cache"), "not authored");
            store.close();
            ++checked;
            if (code == 0) {
                reached_end = true;
                break;
            }
        }
        EXPECT_TRUE(reached_end);
    }
    RecordProperty("initialization_fault_cases", checked);
}

#ifdef ROLLNW_WORKSPACE_OS_FAULTS
TEST_F(ServerWorkspace, CompactNativePublicationFaultsPreserveFrozenCutAndLaterTail)
{
    start();
    auto first = operation(1, "shared/areas/one.caf.json", "first accepted bytes");
    first.documents.push_back({"shared/areas/two.caf.json", detail::workspace_digest(file("shared/areas/two.caf.json")), 1024});
    const auto later = operation(2, "shared/areas/one.caf.json", "later accepted bytes");
    const std::array checkpoint{replacement("shared/areas/one.caf.json", "one frozen"), replacement("shared/areas/two.caf.json", "two frozen")};
    const auto baseline = project;
    store.close();
    int checked = 0;
    for (int mode = 0; mode < 4; ++mode) {
        bool reached_end = false;
        for (int boundary = 1; boundary <= 256; ++boundary) {
            SCOPED_TRACE("mode=" + std::to_string(mode) + " boundary=" + std::to_string(boundary));
            project = root / ("compact-files-" + std::to_string(mode) + "-" + std::to_string(boundary));
            fs::copy(baseline, project, fs::copy_options::recursive);
            const auto child = fork();
            ASSERT_GE(child, 0);
            if (child == 0) {
                WorkspaceStore writer;
                std::string diagnostic;
                WorkspaceOutcome outcome;
                if (!writer.open(project, diagnostic)) { _exit(3); }
                if (!writer.commit_operations(std::span{&first, 1}, std::span{&outcome, 1}, diagnostic)
                    || !writer.stage_checkpoint(1, checkpoint, diagnostic)
                    || !writer.commit_operations(std::span{&later, 1}, std::span{&outcome, 1}, diagnostic)) { _exit(4); }
                file_faults = {mode, boundary, 0, true, false};
                const bool ok = writer.drain_pending_files(diagnostic);
                if (!ok && !writer.fenced()) { _exit(5); }
                _exit(!file_faults.fired ? (ok ? 0 : 6) : (ok ? 11 : 10));
            }
            int status = 0;
            ASSERT_EQ(waitpid(child, &status, 0), child);
            ASSERT_TRUE(WIFEXITED(status));
            const int code = WEXITSTATUS(status);
            ASSERT_TRUE(code == 0 || code == 10 || code == 11 || code == 90) << code;
            ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
            EXPECT_EQ(store.commit_sequence(), 2);
            EXPECT_EQ(store.files_sequence(), 1);
            EXPECT_EQ(file(checkpoint[0].path), checkpoint[0].bytes);
            EXPECT_EQ(file(checkpoint[1].path), checkpoint[1].bytes);
            const auto tail = recovery(1);
            ASSERT_EQ(tail.size(), 1u);
            EXPECT_EQ(tail[0].operations, later.operations);
            EXPECT_EQ(tail[0].commit, 2);
            WorkspaceOutcome outcome;
            ASSERT_TRUE(store.query_outcomes(std::span{&later.request, 1}, std::span{&outcome, 1}, error));
            EXPECT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
            EXPECT_EQ(outcome.commit, 2);
            ASSERT_TRUE(store.complete_recovery(2, error));
            const auto head = replacement(checkpoint[0].path, "one after recovery");
            ASSERT_TRUE(store.stage_checkpoint(2, std::span{&head, 1}, error)) << error;
            drain();
            EXPECT_EQ(store.files_sequence(), 2);
            store.close();
            ++checked;
            if (code == 0) {
                reached_end = true;
                break;
            }
        }
        EXPECT_TRUE(reached_end);
    }
    RecordProperty("compact_file_fault_cases", checked);
}

TEST_F(ServerWorkspace, NativeWriteSyncRenameFaultsNeverLoseAnAcceptedBatch)
{
    start();
    auto request = change(1, "shared/areas/one.caf.json", "one durable");
    request.changes.push_back(replacement("shared/areas/two.caf.json", "two durable"));
    const auto baseline = project;
    store.close();
    int checked = 0;
    for (int mode = 0; mode < 4; ++mode) {
        bool reached_end = false;
        for (int boundary = 1; boundary <= 256; ++boundary) {
            SCOPED_TRACE("mode=" + std::to_string(mode) + " boundary=" + std::to_string(boundary));
            project = root / ("files-" + std::to_string(mode) + "-" + std::to_string(boundary));
            fs::copy(baseline, project, fs::copy_options::recursive);
            const auto child = fork();
            ASSERT_GE(child, 0);
            if (child == 0) {
                WorkspaceStore writer;
                std::string diagnostic;
                if (!writer.open(project, diagnostic)) { _exit(3); }
                WorkspaceOutcome outcome;
                if (!writer.commit_changes(std::span{&request, 1}, std::span{&outcome, 1}, diagnostic)) { _exit(4); }
                file_faults = {mode, boundary, 0, true, false};
                const bool ok = writer.drain_pending_files(diagnostic);
                if (!ok && !writer.fenced()) { _exit(5); }
                _exit(!file_faults.fired ? (ok ? 0 : 6) : (ok ? 11 : 10));
            }
            int status = 0;
            ASSERT_EQ(waitpid(child, &status, 0), child);
            ASSERT_TRUE(WIFEXITED(status));
            const auto code = WEXITSTATUS(status);
            ASSERT_TRUE(code == 0 || code == 10 || code == 11 || code == 90) << code;
            ASSERT_TRUE(store.open(project, error)) << error;
            EXPECT_EQ(file(request.changes[0].path), "one durable");
            EXPECT_EQ(file(request.changes[1].path), "two durable");
            EXPECT_EQ(store.files_sequence(), 1);
            EXPECT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
            EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
            store.close();
            ++checked;
            if (code == 0) {
                reached_end = true;
                break;
            }
        }
        EXPECT_TRUE(reached_end);
    }
    RecordProperty("file_fault_cases", checked);
}
#endif
#endif

TEST_F(ServerWorkspace, OptionalRealProjectCorpus)
{
    const auto* source_env = std::getenv("ROLLNW_WORKSPACE_CORPUS");
    if (!source_env) { GTEST_SKIP() << "Set ROLLNW_WORKSPACE_CORPUS to test a private native-project copy"; }
    const fs::path source{source_env};
    const auto manifest_text = detail::read_workspace_file(source / "rollnw.json", 1024 * 1024);
    const auto manifest = Json::parse(manifest_text);
    fs::remove_all(project); // Only this fixture's unique temporary project.
    fs::create_directories(project);
    write("rollnw.json", manifest_text);
    std::vector<std::string> roots;
    for (const auto& r : manifest.at("roots")) {
        roots.push_back(r.get<std::string>());
    }
    std::ranges::sort(roots, [](const auto& a, const auto& b) { return a.size() < b.size(); });
    for (const auto& path : roots) {
        const auto target = detail::workspace_path(project, path);
        if (!fs::exists(target)) { fs::copy(detail::workspace_path(source, path), target, fs::copy_options::recursive | fs::copy_options::skip_symlinks); }
    }
    const auto module = manifest.at("module").get<std::string>();
    if (!fs::exists(detail::workspace_path(project, module))) { write(module, detail::read_workspace_file(detail::workspace_path(source, module), 268435456)); }
    struct File {
        std::string path, digest;
        uint64_t size;
    };
    std::vector<File> files, areas;
    uint64_t total = 0;
    for (const auto& entry : fs::recursive_directory_iterator(project)) {
        if (!entry.is_regular_file()) { continue; }
        const auto path = nw::path_to_string(entry.path().lexically_relative(project));
        const auto bytes = file(path);
        File row{path, detail::workspace_digest(bytes), bytes.size()};
        files.push_back(row);
        total += row.size;
        if (path.ends_with(".caf.json")) { areas.push_back(row); }
    }
    ASSERT_FALSE(areas.empty());
    std::ranges::sort(areas, {}, &File::size);
    const auto selected = areas[areas.size() / 2];
    const auto begin = std::chrono::steady_clock::now();
    start();
    const auto initialized = std::chrono::steady_clock::now();
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    const auto initial_db_size = fs::file_size(project / ".rollnw/workspace.sqlite3");
    auto payload = file(selected.path);
    std::vector<double> accept_times, drain_times;
    for (int64_t i = 1; i <= 200; ++i) {
        payload.push_back('\n'); // Valid JSON; storage-only timing, not native editing.
        const auto request = change(i, selected.path, payload);
        const auto before = std::chrono::steady_clock::now();
        ASSERT_EQ(commit(request).status, WorkspaceOutcomeStatus::committed);
        const auto accepted = std::chrono::steady_clock::now();
        ASSERT_TRUE(store.drain_pending_files(error)) << error;
        const auto drained = std::chrono::steady_clock::now();
        accept_times.push_back(std::chrono::duration<double, std::milli>(accepted - before).count());
        drain_times.push_back(std::chrono::duration<double, std::milli>(drained - accepted).count());
    }
    auto large = file(areas.back().path) + '\n';
    ASSERT_EQ(commit(change(201, areas.back().path, large)).status, WorkspaceOutcomeStatus::committed);
    store.close();
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(file(selected.path), payload);
    EXPECT_EQ(file(areas.back().path), large);
    for (const auto& row : files) {
        if (row.path == selected.path || row.path == areas.back().path) { continue; }
        EXPECT_EQ(detail::workspace_digest(file(row.path)), row.digest) << row.path;
    }
    EXPECT_EQ(sql("SELECT count(*) FROM pending_files"), 0);
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 128);
    RecordProperty("source_manifest_sha256", detail::workspace_digest(manifest_text));
    RecordProperty("resources", std::to_string(files.size()));
    RecordProperty("authored_bytes", std::to_string(total));
    RecordProperty("initial_metadata_bytes", std::to_string(initial_db_size));
    RecordProperty("initialize_and_stream_ms", std::to_string(std::chrono::duration<double, std::milli>(initialized - begin).count()));
    RecordProperty("median_document_bytes", std::to_string(selected.size));
    RecordProperty("largest_document_bytes", std::to_string(areas.back().size));
    std::ranges::sort(accept_times);
    std::ranges::sort(drain_times);
    RecordProperty("accept_p50_ms", std::to_string(accept_times[99]));
    RecordProperty("accept_p95_ms", std::to_string(accept_times[189]));
    RecordProperty("accept_max_ms", std::to_string(accept_times.back()));
    RecordProperty("drain_p50_ms", std::to_string(drain_times[99]));
    RecordProperty("drain_p95_ms", std::to_string(drain_times[189]));
    RecordProperty("drain_max_ms", std::to_string(drain_times.back()));
}
} // namespace

TEST_F(ServerWorkspace, FileDiagnosticsOwnRejectedPathsSizesAndOperatingSystemErrors)
{
    try {
        (void)detail::workspace_path_key("../rejected.uti");
        FAIL() << "Traversal accepted";
    } catch (const std::exception& ex) {
        const std::string diagnostic = ex.what();
        EXPECT_NE(diagnostic.find("Invalid workspace resource path"), diagnostic.npos);
        EXPECT_NE(diagnostic.find("../rejected.uti"), diagnostic.npos);
        EXPECT_NE(diagnostic.find("workspace_files.cpp:"), diagnostic.npos);
    }
    write("shared/bounded.bin", "1234567");
    try {
        (void)detail::read_workspace_file(project / "shared/bounded.bin", 3);
        FAIL() << "Oversize accepted";
    } catch (const std::exception& ex) {
        const std::string diagnostic = ex.what();
        EXPECT_NE(diagnostic.find("bounded.bin"), diagnostic.npos);
        EXPECT_NE(diagnostic.find("actual_bytes=7 limit=3"), diagnostic.npos);
        EXPECT_EQ(diagnostic.find("rejected.uti"), diagnostic.npos);
    }
    try {
        detail::sync_workspace_file(project / "missing.bin");
        FAIL() << "Missing file accepted";
    } catch (const std::system_error& ex) {
        const std::string diagnostic = ex.what();
        EXPECT_NE(diagnostic.find("missing.bin"), diagnostic.npos);
        EXPECT_NE(diagnostic.find("sync_workspace_file"), diagnostic.npos);
        EXPECT_NE(ex.code().value(), 0);
    }
    EXPECT_EQ(nw::error_context_stack, nullptr);
}

TEST_F(ServerWorkspace, SqliteFailurePreservesStatementContextAndFencesStorageWithoutSecrets)
{
    start();
    sql("DROP TABLE streams");
    const WorkspaceStreamGrant grant{"private-principal", now()};
    WorkspaceStream output;
    EXPECT_FALSE(store.create_streams({&grant, 1}, {&output, 1}, error));
    EXPECT_TRUE(store.fenced());
    EXPECT_FALSE(store.ready());
    EXPECT_NE(error.find("[server/storage] create_streams count=1"), error.npos) << error;
    EXPECT_NE(error.find("SQL=SELECT id FROM streams WHERE expires<?"), error.npos) << error;
    EXPECT_NE(error.find("SQLite result="), error.npos);
    EXPECT_EQ(error.find("private-principal"), error.npos);
    EXPECT_EQ(error.find(stream.secret), error.npos);
    EXPECT_EQ(output.number, 0);
    EXPECT_EQ(nw::error_context_stack, nullptr);
}

TEST_F(ServerWorkspace, RejectionOutcomeKeepsPublicBoundWithoutLocalContext)
{
    start();
    auto request = change(1, "shared/areas/one.caf.json", "new");
    request.changes[0].path = "../outside";
    const auto result = commit(request);
    EXPECT_EQ(result.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_LE(result.diagnostic.size(), 512u);
    EXPECT_EQ(result.diagnostic.find("[ec]"), result.diagnostic.npos);
    EXPECT_EQ(result.diagnostic.find(nw::path_to_string(project)), result.diagnostic.npos);
    EXPECT_FALSE(store.fenced());
}
