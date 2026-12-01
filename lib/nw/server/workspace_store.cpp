#include "workspace_store.hpp"

#include "../util/error_context.hpp"
#include "../util/platform.hpp"
#include "workspace_files.hpp"

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <set>
#include <stdexcept>
#include <thread>
#include <type_traits>

namespace nw::server {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace detail;
constexpr int application_id = 0x524e5753;
constexpr int64_t stream_lease = 7 * 24 * 60 * 60;
constexpr int64_t history_bytes_limit = 512 * 1024 * 1024;
constexpr std::string_view initialization_marker = "rollnw pending writes v3\n";
constexpr std::string_view prior_initialization_marker = "rollnw pending writes v2\n";

struct StorageError : std::runtime_error {
    explicit StorageError(std::string_view message)
        : std::runtime_error{error_with_context(message)}
    {
    }
};

bool digest_valid(std::string_view value)
{
    return value.size() == 64 && std::ranges::all_of(value, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

void sql_check(sqlite3* db, int result)
{
    ERRARE("[server/storage] SQLite result={}", result);
    if (result != SQLITE_OK) { throw StorageError("Workspace SQLite: " + std::string{sqlite3_errmsg(db)}); }
}

void execute(sqlite3* db, const char* sql)
{
    ERRARE("[server/storage] execute SQL={}", std::string_view{sql});
    sql_check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
}

struct Statement {
    sqlite3* db;
    sqlite3_stmt* value = nullptr;
    Statement(sqlite3* database, const char* sql)
        : db{database}
    {
        ERRARE("[server/storage] prepare SQL={}", std::string_view{sql});
        sql_check(db, sqlite3_prepare_v2(db, sql, -1, &value, nullptr));
    }
    ~Statement() { sqlite3_finalize(value); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    void bind(int column, int64_t v) { sql_check(db, sqlite3_bind_int64(value, column, v)); }
    void bind(int column, std::string_view v) { sql_check(db, sqlite3_bind_text64(value, column, v.data(), v.size(), SQLITE_TRANSIENT, SQLITE_UTF8)); }
    void blob(int column, std::string_view v) { sql_check(db, sqlite3_bind_blob64(value, column, v.data(), v.size(), SQLITE_TRANSIENT)); }
    bool step()
    {
        const int result = sqlite3_step(value);
        if (result == SQLITE_ROW) { return true; }
        if (result == SQLITE_DONE) { return false; }
        ERRARE("[server/storage] step SQL={}", std::string_view{sqlite3_sql(value)});
        sql_check(db, result);
        return false;
    }
    int64_t number(int column) const { return sqlite3_column_int64(value, column); }
    std::string bytes(int column, size_t limit) const
    {
        const auto size = sqlite3_column_bytes(value, column);
        ERRARE("[server/storage] read column={} actual_bytes={} limit={} SQL={}", column, size, limit, std::string_view{sqlite3_sql(value)});
        require_with_context(size >= 0 && static_cast<size_t>(size) <= limit, "Stored workspace field exceeds limit");
        const auto* data = static_cast<const char*>(sqlite3_column_blob(value, column));
        return size ? std::string{data, static_cast<size_t>(size)} : std::string{};
    }
};

int64_t scalar(sqlite3* db, const char* sql)
{
    Statement s{db, sql};
    require_with_context(s.step(), "Missing workspace scalar");
    return s.number(0);
}

struct Transaction {
    sqlite3* db;
    bool committed = false;
    explicit Transaction(sqlite3* database)
        : db{database}
    { execute(db, "BEGIN IMMEDIATE"); }
    ~Transaction()
    {
        if (!committed) { sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr); }
    }
    void commit()
    {
        execute(db, "COMMIT");
        committed = true;
    }
};

std::string encode_outcome(const WorkspaceOutcome& outcome)
{
    auto text = Json{{"status", static_cast<int>(outcome.status)}, {"commit", outcome.commit},
        {"diagnostic", outcome.diagnostic}, {"expired_history", outcome.expired_history}}
                    .dump();
    require_with_context(text.size() <= 4096, "Workspace outcome exceeds 4 KiB");
    return text;
}
WorkspaceOutcome decode_outcome(std::string_view text)
{
    const auto j = Json::parse(text);
    WorkspaceOutcome out;
    const int status = j.at("status").get<int>();
    require_with_context(status == static_cast<int>(WorkspaceOutcomeStatus::committed) || status == static_cast<int>(WorkspaceOutcomeStatus::rejected), "Corrupt workspace outcome status");
    out.status = static_cast<WorkspaceOutcomeStatus>(status);
    out.commit = j.at("commit").get<int64_t>();
    out.diagnostic = j.at("diagnostic").get<std::string>();
    out.expired_history = j.at("expired_history").get<std::vector<int64_t>>();
    require_with_context(out.commit >= 0 && out.diagnostic.size() <= 512 && out.expired_history.size() <= 128, "Corrupt workspace outcome bounds");
    return out;
}

void open_database(sqlite3*& db, const fs::path& path, bool create, bool existing_workspace = false, bool incomplete_creation = false)
{
    const auto context_path = path_to_string(path);
    ERRARE("[server/storage] open database='{}' create={} existing={}", std::string_view{context_path}, create, existing_workspace);
    if (existing_workspace && !incomplete_creation) {
        // Reading a PRAGMA can recover a hot journal. Inspect the fixed SQLite
        // header before opening another application's database for any SQL.
        // Layout is documented in the vendored sqlite3.c file-header table.
        std::array<unsigned char, 100> header{};
        std::ifstream input{path, std::ios::binary};
        const auto word = [&](size_t offset) {
            return (uint32_t{header[offset]} << 24) | (uint32_t{header[offset + 1]} << 16)
                | (uint32_t{header[offset + 2]} << 8) | uint32_t{header[offset + 3]};
        };
        require_with_context(input.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()))
                && std::memcmp(header.data(), "SQLite format 3\0", 16) == 0
                && (word(60) == 2 || word(60) == 3) && word(68) == static_cast<uint32_t>(application_id),
            "Unsupported or unrecognized workspace database; never reset automatically");
    }
    const auto filename = path_to_string(path);
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX | SQLITE_OPEN_NOFOLLOW | (create ? SQLITE_OPEN_CREATE : 0);
    const int opened = sqlite3_open_v2(filename.c_str(), &db, flags, nullptr);
    sql_check(db, opened);
    if (existing_workspace) {
        // Inspect identity before changing even journal mode in an existing DB.
        const auto version = scalar(db, "PRAGMA user_version");
        const bool known = scalar(db, "PRAGMA application_id") == application_id && (version == 2 || version == 3);
        const bool interrupted_creation = incomplete_creation && scalar(db, "PRAGMA application_id") == 0
            && scalar(db, "PRAGMA user_version") == 0 && scalar(db, "SELECT count(*) FROM sqlite_master") == 0;
        require_with_context(known || interrupted_creation,
            "Unsupported or unrecognized workspace database; never reset automatically");
    }
    sqlite3_extended_result_codes(db, 1);
    sqlite3_limit(db, SQLITE_LIMIT_LENGTH, static_cast<int>(workspace_commit_limit + 1024 * 1024));
    sqlite3_limit(db, SQLITE_LIMIT_SQL_LENGTH, 64 * 1024);
    sql_check(db, sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr));
    execute(db, "PRAGMA trusted_schema=OFF; PRAGMA foreign_keys=ON; PRAGMA journal_mode=DELETE; PRAGMA synchronous=EXTRA");
    Statement journal{db, "PRAGMA journal_mode"};
    require_with_context(journal.step() && journal.bytes(0, 32) == "delete" && scalar(db, "PRAGMA synchronous") == 3
            && scalar(db, "PRAGMA foreign_keys") == 1,
        "Workspace durability settings unavailable");
}

struct PendingFile {
    std::string path, before, after, bytes;
};

constexpr const char* schema = R"sql(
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
)sql";
constexpr const char* pending_schema = R"sql(
CREATE TABLE pending_batch(id INTEGER PRIMARY KEY CHECK(id=1), commit_seq INTEGER NOT NULL CHECK(commit_seq>0),
 stream INTEGER, request_sequence INTEGER,
 file_count INTEGER NOT NULL CHECK(file_count>0 AND file_count<=16),
 payload_bytes INTEGER NOT NULL CHECK(payload_bytes>=0 AND payload_bytes<=67108864),
 kind INTEGER NOT NULL CHECK(kind IN (0,1)),
 CHECK((kind=0 AND stream IS NOT NULL AND request_sequence IS NOT NULL) OR (kind=1 AND stream IS NULL AND request_sequence IS NULL)),
 FOREIGN KEY(stream,request_sequence) REFERENCES outcomes(stream,sequence) DEFERRABLE INITIALLY DEFERRED);
CREATE TABLE pending_files(batch INTEGER NOT NULL REFERENCES pending_batch(id) ON DELETE CASCADE CHECK(batch=1),
 ordinal INTEGER NOT NULL CHECK(ordinal>=0 AND ordinal<16), path TEXT NOT NULL UNIQUE,
 path_key TEXT NOT NULL UNIQUE, before_hash TEXT NOT NULL CHECK(length(before_hash)=64),
 after_hash TEXT NOT NULL CHECK(length(after_hash)=64), size INTEGER NOT NULL CHECK(size>=0 AND size<=16777216),
 bytes BLOB NOT NULL CHECK(length(bytes)=size), PRIMARY KEY(batch,ordinal));
)sql";
constexpr const char* recovery_schema = R"sql(
CREATE TABLE recovery_records(sequence INTEGER PRIMARY KEY CHECK(sequence>0),
 operations BLOB NOT NULL CHECK(length(operations)>0 AND length(operations)<=4194304),
 operations_hash TEXT NOT NULL CHECK(length(operations_hash)=64),
 document_count INTEGER NOT NULL CHECK(document_count>0 AND document_count<=16));
CREATE TABLE recovery_documents(sequence INTEGER NOT NULL REFERENCES recovery_records(sequence) ON DELETE CASCADE,
 ordinal INTEGER NOT NULL CHECK(ordinal>=0 AND ordinal<16), path TEXT NOT NULL,
 path_key TEXT NOT NULL, PRIMARY KEY(sequence,ordinal), UNIQUE(sequence,path_key));
CREATE INDEX recovery_document_paths ON recovery_documents(path_key,sequence);
CREATE TABLE dirty_documents(path_key TEXT PRIMARY KEY, path TEXT NOT NULL UNIQUE,
 base_hash TEXT NOT NULL CHECK(length(base_hash)=64),
 first_sequence INTEGER NOT NULL CHECK(first_sequence>0),
 last_sequence INTEGER NOT NULL CHECK(last_sequence>=first_sequence),
 checkpoint_bytes INTEGER NOT NULL CHECK(checkpoint_bytes>0 AND checkpoint_bytes<=16777216));
)sql";
} // namespace

struct WorkspaceStore::Impl {
    fs::path root;
    std::vector<std::string> roots;
    std::string module_path, manifest_digest;
    WorkspaceLock lock;
    sqlite3* db = nullptr;
    std::thread::id owner = std::this_thread::get_id();
    std::string token;
    int64_t committed = 0, written = 0, pending = 0;
    int64_t version = 0, pending_kind = 0;
    bool storage_fenced = false;
    bool files_fenced = false;
    bool recovery_required = false;
    ~Impl() { sqlite3_close_v2(db); }

    void check(bool mutation = false, bool operations = false) const
    {
        require_with_context(owner == std::this_thread::get_id(), "Workspace accessed outside its owner thread");
        require_with_context(db && !storage_fenced, "Workspace is not ready; reopen for recovery");
        if (mutation) {
            require_with_context(!files_fenced && !recovery_required, "Workspace requires recovery before admitting another mutation");
            require_with_context(!pending || (operations && pending_kind == 1), "Pending workspace files must finish before admitting another mutation");
            require_with_context(operations || committed == written, "Uncheckpointed workspace operations must finish before replacement admission");
        }
    }

    void read_manifest()
    {
        const auto bytes = read_workspace_file(workspace_path(root, "rollnw.json"), 1024 * 1024);
        const auto manifest = Json::parse(bytes);
        require_with_context(manifest.is_object() && manifest.at("format") == "rollnw.module" && manifest.at("version") == 1
                && manifest.at("roots").is_object() && !manifest.at("roots").empty(),
            "Invalid workspace manifest v1");
        module_path = manifest.at("module").get<std::string>();
        require_with_context(fs::is_regular_file(workspace_path(root, module_path)), "Workspace module metadata missing");
        for (const auto& value : manifest.at("roots")) {
            auto path = value.get<std::string>();
            require_with_context(fs::is_directory(workspace_path(root, path)), "Workspace authored root missing");
            roots.push_back(std::move(path));
        }
        manifest_digest = workspace_digest(bytes);
    }

    fs::path destination(std::string_view path) const
    {
        require_with_context(path != "rollnw.json", "Project manifest edits require their lifecycle authority");
        const bool declared = path == module_path || std::ranges::any_of(roots, [&](const auto& r) {
            return path.size() > r.size() && path.starts_with(r) && path[r.size()] == '/';
        });
        require_with_context(declared, "Workspace destination is outside declared authored roots");
        return workspace_path(root, path);
    }

    void connect(const fs::path& project, bool create)
    {
        root = fs::canonical(project);
        require_with_context(fs::is_directory(root), "Workspace root is not a directory");
        read_manifest();
        const auto metadata = root / ".rollnw";
        require_with_context(!fs::is_symlink(fs::symlink_status(metadata)), "Workspace metadata is a symlink");
        if (create) { create_workspace_directories(metadata); }
        require_with_context(fs::is_directory(metadata), "Workspace database is missing");
        lock.acquire(metadata / "workspace.lock");
        const auto database = metadata / "workspace.sqlite3";
        for (const auto* suffix : {"", "-journal", "-wal", "-shm"}) {
            const auto path = fs::path{database.native() + fs::path{suffix}.native()};
            const auto status = fs::symlink_status(path);
            require_with_context(!fs::exists(status) || (fs::is_regular_file(status) && fs::hard_link_count(path) == 1), "Workspace database path has aliases or invalid type");
        }
        const auto marker = metadata / "workspace.initialize";
        const bool marked = fs::exists(marker);
        if (marked) {
            const auto contents = read_workspace_file(marker, 128);
            require_with_context(contents == initialization_marker || contents == prior_initialization_marker, "Unknown workspace initialization marker");
        }
        const bool existed = fs::exists(database);
        require_with_context(!create || !existed || marked, "Workspace database already exists; open it instead");
        if (!existed && create) {
            if (!marked) { write_workspace_file(marker, initialization_marker); }
            write_workspace_file(database, {});
        }
        open_database(db, database, create, existed, create && (marked || !existed));
        if (create && scalar(db, "PRAGMA application_id") == 0) {
            Transaction transaction{db};
            execute(db, schema);
            execute(db, pending_schema);
            execute(db, recovery_schema);
            execute(db, "PRAGMA application_id=1380865875; PRAGMA user_version=3");
            Statement insert{db, "INSERT INTO workspace VALUES(1,?,0,0,1)"};
            insert.bind(1, workspace_random_token());
            insert.step();
            transaction.commit();
        }
        version = scalar(db, "PRAGMA user_version");
        require_with_context(scalar(db, "PRAGMA application_id") == application_id && (version == 2 || version == 3),
            "Unsupported or unrecognized workspace database; never reset automatically");
        sync_workspace_directory(metadata);
        if (fs::exists(marker)) { remove_workspace_file(marker); }
        Statement row{db, "SELECT token,commit_seq,files_seq FROM workspace WHERE id=1"};
        require_with_context(row.step(), "Workspace header missing");
        token = row.bytes(0, 64);
        committed = row.number(1);
        written = row.number(2);
        require_with_context(digest_valid(token), "Workspace token is corrupt");
    }

    std::vector<WorkspaceDirtyDocument> dirty_documents() const
    {
        require_with_context(scalar(db, "SELECT count(*) FROM dirty_documents") <= static_cast<int64_t>(workspace_file_limit),
            "Corrupt dirty workspace document capacity");
        std::vector<WorkspaceDirtyDocument> rows;
        require_with_context(scalar(db, "SELECT coalesce(sum(checkpoint_bytes),0) FROM dirty_documents") <= static_cast<int64_t>(workspace_commit_limit),
            "Corrupt workspace checkpoint reservation capacity");
        Statement query{db, "SELECT path,base_hash,first_sequence,last_sequence,path_key,checkpoint_bytes FROM dirty_documents ORDER BY path_key"};
        while (query.step()) {
            WorkspaceDirtyDocument row{query.bytes(0, 1024), query.bytes(1, 64), query.number(2), query.number(3)};
            row.checkpoint_bytes = static_cast<uint64_t>(query.number(5));
            ERRARE("[server/storage] dirty resource='{}' first={} last={}", std::string_view{row.path}, row.first_sequence, row.last_sequence);
            require_with_context(workspace_path_key(row.path) == query.bytes(4, 1024) && digest_valid(row.base_digest)
                    && row.first_sequence > written && row.last_sequence >= row.first_sequence && row.last_sequence <= committed
                    && row.checkpoint_bytes > 0 && row.checkpoint_bytes <= workspace_document_limit,
                "Corrupt dirty workspace document");
            (void)destination(row.path);
            rows.push_back(std::move(row));
        }
        return rows;
    }

    std::vector<WorkspaceRecoveryRecord> recovery_records(int64_t after, size_t count) const
    {
        std::vector<WorkspaceRecoveryRecord> rows;
        size_t total = 0;
        Statement query{db, "SELECT sequence,length(operations),operations,operations_hash,document_count FROM recovery_records WHERE sequence>? ORDER BY sequence LIMIT ?"};
        query.bind(1, after);
        query.bind(2, static_cast<int64_t>(count));
        while (query.step()) {
            const auto size = query.number(1);
            require_with_context(size > 0 && size <= static_cast<int64_t>(workspace_operation_limit), "Corrupt workspace recovery record size");
            if (static_cast<size_t>(size) > 8 * 1024 * 1024 - total) { break; }
            WorkspaceRecoveryRecord row{query.number(0), query.bytes(2, workspace_operation_limit), {}};
            ERRARE("[server/storage] recovery commit={} bytes={}", row.commit, row.operations.size());
            require_with_context(row.commit > written && row.commit <= committed
                    && workspace_digest(row.operations) == query.bytes(3, 64)
                    && query.number(4) > 0 && query.number(4) <= static_cast<int64_t>(workspace_file_limit),
                "Corrupt workspace recovery record");
            Statement documents{db, "SELECT ordinal,path,path_key FROM recovery_documents WHERE sequence=? ORDER BY ordinal"};
            documents.bind(1, row.commit);
            while (documents.step()) {
                require_with_context(row.paths.size() < workspace_file_limit && documents.number(0) == static_cast<int64_t>(row.paths.size()),
                    "Corrupt workspace recovery document ordinals");
                auto path = documents.bytes(1, 1024);
                require_with_context(workspace_path_key(path) == documents.bytes(2, 1024), "Corrupt workspace recovery path key");
                (void)destination(path);
                row.paths.push_back(std::move(path));
            }
            require_with_context(row.paths.size() == static_cast<size_t>(query.number(4)), "Incomplete workspace recovery document membership");
            total += row.operations.size();
            rows.push_back(std::move(row));
        }
        return rows;
    }

    void verify_recovery() const
    {
        require_with_context(scalar(db, "SELECT count(*) FROM recovery_records") <= static_cast<int64_t>(workspace_journal_records_limit)
                && scalar(db, "SELECT coalesce(sum(length(operations)),0) FROM recovery_records") <= static_cast<int64_t>(workspace_journal_limit),
            "Corrupt workspace recovery journal capacity");
        require_with_context(scalar(db, "SELECT count(*) FROM recovery_records") == committed - written,
            "Incomplete workspace recovery sequence");
        int64_t next = written;
        while (next < committed) {
            const auto rows = recovery_records(next, 16);
            require_with_context(!rows.empty(), "Missing workspace recovery record");
            for (const auto& row : rows) {
                require_with_context(row.commit == ++next, "Workspace recovery sequence gap");
            }
        }
        (void)dirty_documents();
        require_with_context(scalar(db, "SELECT count(*) FROM dirty_documents") == scalar(db, "SELECT count(DISTINCT path_key) FROM recovery_documents")
                && scalar(db, "SELECT count(*) FROM recovery_documents r LEFT JOIN dirty_documents d ON d.path_key=r.path_key WHERE d.path_key IS NULL OR d.path!=r.path") == 0
                && scalar(db, "SELECT count(*) FROM dirty_documents d WHERE d.first_sequence!=(SELECT min(sequence) FROM recovery_documents r WHERE r.path_key=d.path_key) OR d.last_sequence!=(SELECT max(sequence) FROM recovery_documents r WHERE r.path_key=d.path_key)") == 0,
            "Workspace dirty documents do not match recovery records");
    }

    std::vector<PendingFile> pending_files() const
    {
        const auto count = scalar(db, "SELECT count(*) FROM pending_files");
        const auto size = scalar(db, "SELECT coalesce(sum(size),0) FROM pending_files");
        require_with_context(count <= static_cast<int64_t>(workspace_file_limit) && size <= static_cast<int64_t>(workspace_commit_limit),
            "Corrupt pending batch capacity");
        if (pending) {
            require_with_context(count == scalar(db, "SELECT file_count FROM pending_batch WHERE id=1")
                    && size == scalar(db, "SELECT payload_bytes FROM pending_batch WHERE id=1"),
                "Incomplete pending workspace batch");
        }
        std::vector<PendingFile> rows;
        Statement query{db, "SELECT ordinal,path,path_key,before_hash,after_hash,size,bytes FROM pending_files ORDER BY ordinal"};
        while (query.step()) {
            PendingFile row{query.bytes(1, 1024), query.bytes(3, 64), query.bytes(4, 64), query.bytes(6, workspace_document_limit)};
            require_with_context(query.number(0) == static_cast<int64_t>(rows.size()) && workspace_path_key(row.path) == query.bytes(2, 1024)
                    && digest_valid(row.before) && query.number(5) == static_cast<int64_t>(row.bytes.size())
                    && workspace_digest(row.bytes) == row.after,
                "Corrupt pending workspace file");
            (void)destination(row.path);
            rows.push_back(std::move(row));
        }
        require_with_context(pending ? !rows.empty() : rows.empty(), "Pending batch/file mismatch");
        return rows;
    }

    void verify()
    {
        Statement integrity{db, "PRAGMA integrity_check"};
        require_with_context(integrity.step() && integrity.bytes(0, 1024) == "ok", "Workspace database integrity check failed");
        Statement foreign{db, "PRAGMA foreign_key_check"};
        require_with_context(!foreign.step(), "Workspace database has broken references");
        require_with_context(scalar(db, "SELECT count(*) FROM streams") <= 256
                && scalar(db, "SELECT coalesce(sum(length(payload)),0) FROM outcomes") <= 256 * 1024 * 1024
                && scalar(db, "SELECT coalesce(sum(length(events)+length(inverse)),0) FROM commits") <= history_bytes_limit
                && scalar(db, "SELECT count(*) FROM (SELECT stream FROM outcomes GROUP BY stream HAVING count(*)>1024)") == 0
                && scalar(db, "SELECT count(*) FROM (SELECT stream FROM commits GROUP BY stream HAVING count(*)>128 OR sum(length(inverse))>33554432)") == 0,
            "Workspace receipt/history bounds are corrupt");
        require_with_context(scalar(db, "SELECT count(*) FROM workspace") == 1 && scalar(db, "SELECT next_stream>(SELECT coalesce(max(id),0) FROM streams) AND commit_seq>=(SELECT coalesce(max(sequence),0) FROM commits) FROM workspace") == 1,
            "Workspace counters are corrupt");
        require_with_context(scalar(db, "SELECT count(*) FROM pending_batch") <= 1, "Corrupt pending workspace batch count");
        Statement batch{db, version == 2 ? "SELECT p.commit_seq,o.payload,0 FROM pending_batch p LEFT JOIN outcomes o ON o.stream=p.stream AND o.sequence=p.request_sequence" : "SELECT p.commit_seq,o.payload,p.kind FROM pending_batch p LEFT JOIN outcomes o ON o.stream=p.stream AND o.sequence=p.request_sequence"};
        pending = 0;
        pending_kind = 0;
        if (batch.step()) {
            pending = batch.number(0);
            pending_kind = batch.number(2);
            if (!pending_kind) {
                const auto outcome = decode_outcome(batch.bytes(1, 4096));
                require_with_context(pending == committed && written == committed - 1 && outcome.commit == pending
                        && outcome.status == WorkspaceOutcomeStatus::committed,
                    "Corrupt pending commit/outcome");
            } else {
                require_with_context(version == 3 && pending_kind == 1 && pending > written && pending <= committed,
                    "Corrupt pending workspace checkpoint");
            }
        } else if (version == 2) {
            require_with_context(committed == written, "Missing pending workspace batch");
        }
        const auto files = pending_files();
        if (version == 3) {
            if (pending && !pending_kind) {
                require_with_context(scalar(db, "SELECT count(*) FROM recovery_records") == 0
                        && scalar(db, "SELECT count(*) FROM recovery_documents") == 0 && scalar(db, "SELECT count(*) FROM dirty_documents") == 0,
                    "Replacement batch overlaps recovery journal");
            } else {
                verify_recovery();
                if (pending) {
                    const auto dirty = dirty_documents();
                    size_t required = 0;
                    for (const auto& row : dirty) {
                        if (row.first_sequence > pending) { continue; }
                        ++required;
                        const auto found = std::ranges::find(files, row.path, &PendingFile::path);
                        require_with_context(found != files.end() && found->before == row.base_digest, "Incomplete checkpoint document coverage");
                    }
                    require_with_context(required == files.size(), "Extra workspace checkpoint document");
                }
            }
        }
    }

    void drain()
    {
        check();
        const auto rows = pending_files();
        if (rows.empty()) { return; }
        require_with_context(workspace_digest(read_workspace_file(workspace_path(root, "rollnw.json"), 1024 * 1024)) == manifest_digest,
            "Workspace manifest changed during ownership");
        // Inspect the entire batch before replacing any files. This is not a CAS
        // against an uncooperative external writer; the server owns all writes.
        std::vector<std::string> current;
        for (const auto& row : rows) {
            const auto hash = workspace_digest(read_workspace_file(destination(row.path), workspace_document_limit));
            require_with_context(hash == row.before || hash == row.after, "External change conflicts with pending file: " + row.path);
            current.push_back(hash);
        }
        for (size_t index = 0; index < rows.size(); ++index) {
            const auto& row = rows[index];
            const auto target = destination(row.path);
            // Private sibling directory keeps partial bytes out of all loaders
            // and VCS authored paths; it also guarantees the same filesystem.
            const auto temporary_dir = target.parent_path() / ".rollnw";
            const auto temporary_status = fs::symlink_status(temporary_dir);
            require_with_context(!fs::exists(temporary_status) || fs::is_directory(temporary_status), "Invalid pending temporary directory");
            const auto temporary = temporary_dir / ("pending-" + token + "-" + std::to_string(pending) + "-" + std::to_string(index));
            if (fs::exists(temporary)) {
                require_with_context(fs::is_regular_file(fs::symlink_status(temporary)) && fs::hard_link_count(temporary) == 1, "Invalid pending temporary file");
                remove_workspace_file(temporary);
            }
            if (current[index] == row.before) {
                const auto permissions = fs::status(target).permissions();
                create_workspace_directories(temporary_dir);
                write_workspace_file(temporary, row.bytes);
                fs::permissions(temporary, permissions);
                sync_workspace_file(temporary);
                publish_workspace_file(temporary, target);
            } else {
                // Matching bytes after a crash do not prove rename/data durability.
                sync_workspace_file(target);
                sync_workspace_directory(target.parent_path());
            }
        }
        Transaction transaction{db};
        if (pending_kind == 1) {
            Statement remove{db, "DELETE FROM recovery_records WHERE sequence<=?"};
            remove.bind(1, pending);
            remove.step();
            execute(db, "DELETE FROM dirty_documents WHERE path_key NOT IN (SELECT path_key FROM recovery_documents)");
            for (const auto& row : rows) {
                // Later operations may shrink their final encoding below this
                // frozen image's size. Keep their newer reservation unchanged.
                Statement base{db, "UPDATE dirty_documents SET base_hash=? WHERE path_key=?"};
                base.bind(1, row.after);
                base.bind(2, workspace_path_key(row.path));
                base.step();
            }
            execute(db, "UPDATE dirty_documents SET first_sequence=(SELECT min(sequence) FROM recovery_documents r WHERE r.path_key=dirty_documents.path_key),last_sequence=(SELECT max(sequence) FROM recovery_documents r WHERE r.path_key=dirty_documents.path_key)");
        }
        Statement advance{db, "UPDATE workspace SET files_seq=?"};
        advance.bind(1, pending);
        advance.step();
        execute(db, "DELETE FROM pending_batch");
        transaction.commit();
        written = pending;
        pending = 0;
        pending_kind = 0;
        files_fenced = false;
    }

    void recover()
    {
        verify();
        drain();
        if (version == 2) {
            // The verified v2 pending batch is already durable. Rebuilding only
            // its empty tables avoids copying any accepted document payloads.
            Transaction transaction{db};
            execute(db, "DROP TABLE pending_files; DROP TABLE pending_batch");
            execute(db, pending_schema);
            execute(db, recovery_schema);
            execute(db, "PRAGMA user_version=3");
            transaction.commit();
            version = 3;
        }
        for (const auto& row : dirty_documents()) {
            ERRARE("[server/storage] recovery baseline resource='{}'", std::string_view{row.path});
            require_with_context(workspace_digest(read_workspace_file(destination(row.path), workspace_document_limit)) == row.base_digest,
                "External change conflicts with workspace recovery baseline: " + row.path);
        }
        recovery_required = committed != written;
    }

    template <typename Input>
    bool commit_inputs(std::span<const Input> input, std::span<WorkspaceOutcome> output, std::string& error);
};

WorkspaceStore::WorkspaceStore() = default;
WorkspaceStore::~WorkspaceStore() = default;
void WorkspaceStore::close() { impl_.reset(); }
bool WorkspaceStore::ready() const { return impl_ && !impl_->storage_fenced; }
bool WorkspaceStore::fenced() const { return impl_ && (impl_->storage_fenced || impl_->files_fenced || impl_->recovery_required); }
std::string WorkspaceStore::token() const { return impl_ ? impl_->token : std::string{}; }
bool WorkspaceStore::owns_project(const fs::path& canonical_project) const noexcept { return impl_ && impl_->root == canonical_project; }
int64_t WorkspaceStore::commit_sequence() const { return impl_ ? impl_->committed : 0; }
int64_t WorkspaceStore::files_sequence() const { return impl_ ? impl_->written : 0; }
int64_t WorkspaceStore::pending_sequence() const { return impl_ ? impl_->pending : 0; }

bool WorkspaceStore::create(const fs::path& project, std::string& error)
{
    const auto context_path = path_to_string(project);
    ERRARE("[server/storage] create project='{}'", std::string_view{context_path});
    error.clear();
    try {
        require_with_context(!impl_, "Workspace store already open");
        auto next = std::make_unique<Impl>();
        next->connect(project, true);
        next->recover();
        require_with_context(!next->recovery_required, "Workspace operation replay is required before readiness");
        impl_ = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
bool WorkspaceStore::open(const fs::path& project, std::string& error)
{
    const auto context_path = path_to_string(project);
    ERRARE("[server/storage] open project='{}'", std::string_view{context_path});
    error.clear();
    try {
        require_with_context(!impl_, "Workspace store already open");
        auto next = std::make_unique<Impl>();
        next->connect(project, false);
        next->recover();
        require_with_context(!next->recovery_required, "Workspace operation replay is required before readiness");
        impl_ = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
bool WorkspaceStore::open_for_recovery(const fs::path& project, std::string& error)
{
    const auto context_path = path_to_string(project);
    ERRARE("[server/storage] open_for_recovery project='{}'", std::string_view{context_path});
    error.clear();
    try {
        require_with_context(!impl_, "Workspace store already open");
        auto next = std::make_unique<Impl>();
        next->connect(project, false);
        next->recover();
        impl_ = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::complete_recovery(int64_t expected_head, std::string& error)
{
    ERRARE("[server/storage] complete recovery head={}", expected_head);
    error.clear();
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check();
        require_with_context(impl_->recovery_required && !impl_->files_fenced && !impl_->pending
                && expected_head == impl_->committed,
            "Stale or invalid workspace recovery completion");
        impl_->recovery_required = false;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::open_if_present(const fs::path& project, std::string& error)
{
    return open_if_present(project, false, error);
}

bool WorkspaceStore::open_if_present_for_recovery(const fs::path& project, std::string& error)
{
    return open_if_present(project, true, error);
}

bool WorkspaceStore::open_if_present(const fs::path& project, bool recovery, std::string& error)
{
    const auto context_path = path_to_string(project);
    ERRARE("[server/storage] open_if_present project='{}'", std::string_view{context_path});
    error.clear();
    try {
        require_with_context(!impl_, "Workspace store already open");
        require_with_context(fs::is_directory(project), "Workspace root is not a directory");
        const auto metadata = project / ".rollnw";
        const auto status = fs::symlink_status(metadata);
        if (!fs::exists(status)) { return true; }
        require_with_context(fs::is_directory(status), "Invalid workspace metadata directory");
        const auto database = metadata / "workspace.sqlite3";
        if (fs::exists(fs::symlink_status(database))) {
            return recovery ? open_for_recovery(project, error) : open(project, error);
        }
        for (const auto* name : {"workspace.initialize", "workspace.sqlite3-journal", "workspace.sqlite3-wal", "workspace.sqlite3-shm"}) {
            require_with_context(!fs::exists(fs::symlink_status(metadata / name)), "Workspace recovery metadata exists but its database is missing");
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::drain_pending_files(std::string& error)
{
    ERRARE("[server/storage] drain pending files");
    error.clear();
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->drain();
        return true;
    } catch (const StorageError& ex) {
        if (impl_) { impl_->storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (impl_) { impl_->files_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::read_recovery_records(int64_t after, size_t count, std::vector<WorkspaceRecoveryRecord>& output, std::string& error) const
{
    ERRARE("[server/storage] read recovery after={} count={}", after, count);
    error.clear();
    bool reading = false;
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check();
        require_with_context(after >= 0 && after <= impl_->committed && count > 0 && count <= 16, "Invalid workspace recovery page");
        reading = true;
        auto rows = impl_->recovery_records(after, count);
        output = std::move(rows);
        return true;
    } catch (const std::exception& ex) {
        if (impl_ && reading) { impl_->storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::read_dirty_documents(std::vector<WorkspaceDirtyDocument>& output, std::string& error) const
{
    ERRARE("[server/storage] read dirty documents");
    error.clear();
    bool reading = false;
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check();
        reading = true;
        auto rows = impl_->dirty_documents();
        output = std::move(rows);
        return true;
    } catch (const std::exception& ex) {
        if (impl_ && reading) { impl_->storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::stage_checkpoint(int64_t cut, std::span<const WorkspaceChange> changes, std::string& error)
{
    ERRARE("[server/storage] stage checkpoint cut={} files={}", cut, changes.size());
    error.clear();
    bool transaction_started = false;
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check(true, true);
        require_with_context(!impl_->pending && cut == impl_->committed && cut > impl_->written,
            "Stale or overlapping workspace checkpoint");
        const auto dirty = impl_->dirty_documents();
        require_with_context(!changes.empty() && changes.size() == dirty.size(), "Checkpoint must include every dirty document");
        std::vector<std::string> paths, hashes;
        size_t total = 0;
        for (const auto& change : changes) {
            ERRARE("[server/storage] checkpoint resource='{}' bytes={}", std::string_view{change.path}, change.bytes.size());
            const auto key = workspace_path_key(change.path);
            require_with_context(std::ranges::find(paths, key) == paths.end(), "Duplicate checkpoint path");
            const auto found = std::ranges::find(dirty, change.path, &WorkspaceDirtyDocument::path);
            require_with_context(found != dirty.end() && found->base_digest == change.expected_digest, "Checkpoint baseline differs from dirty document");
            if (change.bytes.size() > found->checkpoint_bytes) {
                impl_->files_fenced = true;
                require_with_context(false, "Checkpoint exceeds accepted document reservation; recovery required");
            }
            require_with_context(change.bytes.size() <= workspace_document_limit && change.bytes.size() <= workspace_commit_limit - total,
                "Checkpoint file bytes exceed limit");
            total += change.bytes.size();
            paths.push_back(key);
            hashes.push_back(workspace_digest(change.bytes));
        }
        auto* db = impl_->db;
        transaction_started = true;
        Transaction transaction{db};
        Statement batch{db, "INSERT INTO pending_batch VALUES(1,?,NULL,NULL,?,?,1)"};
        batch.bind(1, cut);
        batch.bind(2, static_cast<int64_t>(changes.size()));
        batch.bind(3, static_cast<int64_t>(total));
        batch.step();
        for (size_t i = 0; i < changes.size(); ++i) {
            const auto& row = changes[i];
            Statement insert{db, "INSERT INTO pending_files VALUES(1,?,?,?,?,?,?,?)"};
            insert.bind(1, static_cast<int64_t>(i));
            insert.bind(2, row.path);
            insert.bind(3, paths[i]);
            insert.bind(4, row.expected_digest);
            insert.bind(5, hashes[i]);
            insert.bind(6, static_cast<int64_t>(row.bytes.size()));
            insert.blob(7, row.bytes);
            insert.step();
        }
        transaction.commit();
        transaction_started = false;
        impl_->pending = cut;
        impl_->pending_kind = 1;
        return true;
    } catch (const std::exception& ex) {
        if (impl_ && (transaction_started || dynamic_cast<const StorageError*>(&ex))) { impl_->storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    }
}

namespace {
int64_t now_seconds()
{
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

WorkspaceOutcome lookup_outcome(sqlite3* db, std::string_view token, const WorkspaceRequest& request)
{
    require_with_context(request.store_token == token && request.stream > 0 && request.sequence > 0 && request.sequence < INT64_MAX && digest_valid(request.digest), "Invalid workspace request identity");
    Statement stream{db, "SELECT last_sequence,floor,expires FROM streams WHERE id=?"};
    stream.bind(1, request.stream);
    WorkspaceOutcome out;
    if (!stream.step() || stream.number(2) < now_seconds() || request.sequence < stream.number(1)) {
        out.status = WorkspaceOutcomeStatus::expired;
        return out;
    }
    Statement result{db, "SELECT digest,payload FROM outcomes WHERE stream=? AND sequence=?"};
    result.bind(1, request.stream);
    result.bind(2, request.sequence);
    if (result.step()) {
        require_with_context(result.bytes(0, 64) == request.digest, "Request identity was reused with a different payload");
        try {
            return decode_outcome(result.bytes(1, 4096));
        } catch (const std::exception&) {
            throw StorageError("Corrupt stored workspace outcome");
        }
    }
    require_with_context(stream.number(0) < INT64_MAX && request.sequence == stream.number(0) + 1, "Request sequence gap or missing retained outcome");
    out.status = WorkspaceOutcomeStatus::not_committed;
    return out;
}

} // namespace

bool WorkspaceStore::create_streams(std::span<const WorkspaceStreamGrant> input, std::span<WorkspaceStream> output, std::string& error)
{
    ERRARE("[server/storage] create_streams count={}", input.size());
    error.clear();
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check(true, true);
        require_with_context(input.size() == output.size() && input.size() <= 8, "Invalid stream batch capacity");
        if (input.empty()) { return true; }
        for (const auto& grant : input) {
            require_with_context(!grant.principal.empty() && grant.principal.size() <= 128 && grant.now > 0
                    && grant.now < INT64_MAX - stream_lease,
                "Invalid trusted stream grant");
        }
        auto* db = impl_->db;
        Transaction transaction{db};
        Statement expired{db, "SELECT id FROM streams WHERE expires<?"};
        expired.bind(1, now_seconds());
        std::vector<int64_t> expired_streams;
        while (expired.step()) {
            expired_streams.push_back(expired.number(0));
        }
        for (const auto number : expired_streams) {
            for (const auto* sql : {"DELETE FROM outcomes WHERE stream=?", "DELETE FROM commits WHERE stream=?", "DELETE FROM streams WHERE id=?"}) {
                Statement remove{db, sql};
                remove.bind(1, number);
                remove.step();
            }
        }
        require_with_context(scalar(db, "SELECT count(*) FROM streams") + static_cast<int64_t>(input.size()) <= 256, "Workspace stream capacity exhausted");
        int64_t number = scalar(db, "SELECT next_stream FROM workspace");
        require_with_context(number < INT64_MAX - static_cast<int64_t>(input.size()), "Workspace stream counter exhausted");
        std::vector<WorkspaceStream> rows;
        for (const auto& grant : input) {
            WorkspaceStream stream{number++, workspace_random_token()};
            Statement insert{db, "INSERT INTO streams(id,secret_hash,principal,expires) VALUES(?,?,?,?)"};
            insert.bind(1, stream.number);
            insert.bind(2, workspace_digest(stream.secret));
            insert.bind(3, grant.principal);
            insert.bind(4, grant.now + stream_lease);
            insert.step();
            rows.push_back(std::move(stream));
        }
        Statement counter{db, "UPDATE workspace SET next_stream=?"};
        counter.bind(1, number);
        counter.step();
        transaction.commit();
        std::move(rows.begin(), rows.end(), output.begin());
        return true;
    } catch (const StorageError& ex) {
        if (impl_) { impl_->storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::resume_stream(int64_t stream, std::string_view secret, std::string_view principal, int64_t now, std::string& error)
{
    ERRARE("[server/storage] resume stream={} now={}", stream, now);
    error.clear();
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check();
        require_with_context(stream > 0 && digest_valid(secret) && now > 0 && now < INT64_MAX - stream_lease, "Invalid stream resume");
        Statement query{impl_->db, "SELECT secret_hash,principal,expires FROM streams WHERE id=?"};
        query.bind(1, stream);
        const auto hash = workspace_digest(secret);
        const auto constant_time_equal = [](std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) { return false; }
            volatile uint8_t diff = 0;
            for (size_t i = 0; i < a.size(); ++i) {
                diff = static_cast<uint8_t>(diff | static_cast<uint8_t>(static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i])));
            }
            return diff == 0;
        };
        require_with_context(query.step() && constant_time_equal(query.bytes(0, 64), hash) && query.bytes(1, 128) == principal
                && query.number(2) >= now,
            "Stream resume rejected or expired");
        Statement update{impl_->db, "UPDATE streams SET expires=? WHERE id=?"};
        update.bind(1, now + stream_lease);
        update.bind(2, stream);
        update.step();
        return true;
    } catch (const StorageError& ex) {
        if (impl_) { impl_->storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::query_outcomes(std::span<const WorkspaceRequest> input, std::span<WorkspaceOutcome> output, std::string& error) const
{
    ERRARE("[server/storage] query_outcomes count={}", input.size());
    error.clear();
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check();
        require_with_context(input.size() == output.size() && input.size() <= 128, "Invalid outcome batch capacity");
        std::vector<WorkspaceOutcome> rows;
        for (const auto& request : input) {
            rows.push_back(lookup_outcome(impl_->db, impl_->token, request));
        }
        std::move(rows.begin(), rows.end(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

namespace {
struct PreparedHistoryChanges {
    std::vector<int64_t> keys; // Existing global commit keys, zero for insertion.
    int64_t entries = 0, payload_bytes = 0;
};

PreparedHistoryChanges prepare_history_changes(sqlite3* db, const WorkspaceOperationCommit& request,
    std::vector<int64_t>& expired)
{
    require_with_context(request.history.size() <= 129, "Workspace history mutation count exceeds limit");
    require_with_context(!request.operations.empty() || request.history.empty(), "Unchanged operation cannot mutate history");
    size_t bytes = 0, candidates = 0;
    for (size_t i = 0; i < request.history.size(); ++i) {
        const auto& row = request.history[i];
        require_with_context(row.operation > 0 && row.operation <= request.request.sequence
                && row.expected_events.size() <= 1024 * 1024 && row.events.size() <= 1024 * 1024
                && row.inverse.size() <= 32 * 1024 * 1024,
            "Invalid workspace history mutation bounds");
        const auto size = row.expected_events.size() + row.events.size() + row.inverse.size();
        require_with_context(size <= workspace_commit_limit - bytes, "Workspace history batch bytes exceed limit");
        bytes += size;
        for (size_t j = 0; j < i; ++j) {
            require_with_context(request.history[j].operation != row.operation, "Duplicate workspace history reference");
        }
        switch (row.kind) {
        case WorkspaceHistoryMutationKind::insert:
            require_with_context(row.operation == request.request.sequence && row.expected_events.empty(), "Invalid new history reference");
            [[fallthrough]];
        case WorkspaceHistoryMutationKind::replace:
            require_with_context(++candidates == 1 && !row.events.empty() && !row.inverse.empty(), "Invalid selected history payload");
            break;
        case WorkspaceHistoryMutationKind::metadata:
            require_with_context(!row.events.empty() && row.inverse.empty(), "Invalid history metadata replacement");
            break;
        case WorkspaceHistoryMutationKind::erase:
            require_with_context(row.events.empty() && row.inverse.empty(), "Invalid history removal payload");
            break;
        default:
            require_with_context(false, "Unknown workspace history mutation");
        }
        require_with_context(row.kind == WorkspaceHistoryMutationKind::insert || row.operation < request.request.sequence,
            "History mutation must target an earlier operation");
    }
    PreparedHistoryChanges result;
    result.keys.reserve(request.history.size());
    expired.reserve(request.history.size());
    for (const auto& row : request.history) {
        ERRARE("[server/storage] history operation={} kind={}", row.operation, static_cast<int>(row.kind));
        Statement prior{db, "SELECT sequence,events,length(inverse) FROM commits WHERE stream=? AND request_sequence=?"};
        prior.bind(1, request.request.stream);
        prior.bind(2, row.operation);
        const bool found = prior.step();
        if (row.kind == WorkspaceHistoryMutationKind::insert) {
            require_with_context(!found, "Workspace history operation already exists");
            result.keys.push_back(0);
            ++result.entries;
            result.payload_bytes += static_cast<int64_t>(row.events.size() + row.inverse.size());
            continue;
        }
        require_with_context(found, "Workspace history reference has expired");
        const auto key = prior.number(0);
        const auto events = prior.bytes(1, 1024 * 1024);
        const auto inverse_bytes = prior.number(2);
        require_with_context(events == row.expected_events && !prior.step(), "Workspace history metadata conflict");
        result.keys.push_back(key);
        result.payload_bytes += static_cast<int64_t>(row.events.size()) - static_cast<int64_t>(events.size());
        if (row.kind != WorkspaceHistoryMutationKind::metadata) {
            const auto delta = static_cast<int64_t>(row.inverse.size()) - inverse_bytes;
            result.payload_bytes += delta;
        }
        if (row.kind == WorkspaceHistoryMutationKind::erase) {
            --result.entries;
            expired.push_back(key);
        }
    }
    return result;
}

void publish_history_changes(sqlite3* db, const WorkspaceOperationCommit& request,
    const PreparedHistoryChanges& prepared, int64_t commit)
{
    for (size_t i = 0; i < request.history.size(); ++i) {
        const auto& row = request.history[i];
        if (row.kind == WorkspaceHistoryMutationKind::insert) {
            Statement insert{db, "INSERT INTO commits VALUES(?,?,?,?,?)"};
            insert.bind(1, commit);
            insert.bind(2, request.request.stream);
            insert.bind(3, row.operation);
            insert.blob(4, row.events);
            insert.blob(5, row.inverse);
            insert.step();
        } else if (row.kind == WorkspaceHistoryMutationKind::replace) {
            Statement update{db, "UPDATE commits SET events=?,inverse=? WHERE sequence=?"};
            update.blob(1, row.events);
            update.blob(2, row.inverse);
            update.bind(3, prepared.keys[i]);
            update.step();
        } else if (row.kind == WorkspaceHistoryMutationKind::metadata) {
            Statement update{db, "UPDATE commits SET events=? WHERE sequence=?"};
            update.blob(1, row.events);
            update.bind(2, prepared.keys[i]);
            update.step();
        } else {
            Statement remove{db, "DELETE FROM commits WHERE sequence=?"};
            remove.bind(1, prepared.keys[i]);
            remove.step();
        }
    }
}
} // namespace

template <typename Input>
bool WorkspaceStore::Impl::commit_inputs(std::span<const Input> input, std::span<WorkspaceOutcome> output, std::string& error)
{
    constexpr bool operations = std::is_same_v<Input, WorkspaceOperationCommit>;
    ERRARE("[server/storage] commit count={} operations={}", input.size(), operations);
    error.clear();
    bool transaction_started = false;
    try {
        check();
        require_with_context(input.size() == output.size() && input.size() <= 8, "Invalid workspace commit batch capacity");
        std::fill(output.begin(), output.end(), WorkspaceOutcome{});
        for (size_t index = 0; index < input.size(); ++index) {
            const auto& request = input[index];
            ERRARE("[server/storage] commit batch={} stream={} sequence={}", index, request.request.stream, request.request.sequence);
            auto outcome = lookup_outcome(db, token, request.request);
            if (outcome.status != WorkspaceOutcomeStatus::not_committed) {
                output[index] = std::move(outcome);
                continue;
            }
            check(true, operations);
            Statement retained{db, "SELECT last_sequence-floor+1,acknowledged,floor FROM streams WHERE id=?"};
            retained.bind(1, request.request.stream);
            require_with_context(retained.step() && (retained.number(0) < 1024 || retained.number(1) >= retained.number(2)), "Workspace outcome window is full; acknowledgment required before admission");
            require_with_context(scalar(db, "SELECT coalesce(sum(length(payload)),0) FROM outcomes") + 4096 <= 256 * 1024 * 1024,
                "Workspace outcome capacity exhausted before admission");
            require_with_context(committed < INT64_MAX, "Workspace commit counter exhausted");
            struct Change {
                size_t source;
                std::string after;
            };
            // Indices refer to caller-owned rows only through this call. SQLite
            // captures complete bytes before the input can be released.
            std::vector<Change> changes;
            std::vector<std::string> document_keys;
            size_t new_documents = 0;
            int64_t checkpoint_bytes = 0;
            std::string operations_hash;
            PreparedHistoryChanges history_changes;
            bool changed = false;
            outcome = {};
            outcome.status = WorkspaceOutcomeStatus::committed;
            outcome.commit = committed;
            try {
                require_with_context(request.rejection.empty(), request.rejection);
                if constexpr (operations) {
                    require_with_context(request.documents.size() <= workspace_file_limit && request.operations.size() <= workspace_operation_limit
                            && request.documents.empty() == request.operations.empty(),
                        "Invalid workspace operation/document batch");
                    checkpoint_bytes = scalar(db, "SELECT coalesce(sum(checkpoint_bytes),0) FROM dirty_documents");
                    for (const auto& row : request.documents) {
                        ERRARE("[server/storage] operation resource='{}' checkpoint_bytes={}", std::string_view{row.path}, row.checkpoint_bytes);
                        require_with_context(digest_valid(row.base_digest) && row.checkpoint_bytes > 0 && row.checkpoint_bytes <= workspace_document_limit,
                            "Invalid workspace operation baseline or checkpoint bound");
                        auto key = workspace_path_key(row.path);
                        require_with_context(std::ranges::find(document_keys, key) == document_keys.end(), "Duplicate workspace operation document");
                        const auto path = destination(row.path);
                        require_with_context(fs::is_regular_file(path), "Workspace operation document is missing");
                        Statement prior{db, "SELECT path,base_hash,checkpoint_bytes FROM dirty_documents WHERE path_key=?"};
                        prior.bind(1, key);
                        if (prior.step()) {
                            require_with_context(prior.bytes(0, 1024) == row.path && prior.bytes(1, 64) == row.base_digest,
                                "Workspace operation baseline differs from dirty document");
                            checkpoint_bytes -= prior.number(2);
                        } else {
                            require_with_context(fs::file_size(path) <= row.checkpoint_bytes, "Workspace source exceeds checkpoint reservation");
                            ++new_documents;
                        }
                        checkpoint_bytes += static_cast<int64_t>(row.checkpoint_bytes);
                        document_keys.push_back(std::move(key));
                    }
                    changed = !request.operations.empty();
                    if (changed) { operations_hash = workspace_digest(request.operations); }
                    history_changes = prepare_history_changes(db, request, outcome.expired_history);
                } else {
                    require_with_context(request.events.size() <= 1024 * 1024
                            && request.inverse.size() <= 32 * 1024 * 1024,
                        "Prepared workspace batch exceeds limit");
                    require_with_context(request.changes.size() <= workspace_file_limit, "Prepared workspace file count exceeds limit");
                    require_with_context(workspace_digest(read_workspace_file(workspace_path(root, "rollnw.json"), 1024 * 1024)) == manifest_digest,
                        "Workspace manifest changed during ownership");
                    std::set<std::string> paths;
                    std::vector<fs::path> destinations;
                    size_t total = 0;
                    for (size_t row_index = 0; row_index < request.changes.size(); ++row_index) {
                        const auto& row = request.changes[row_index];
                        ERRARE("[server/storage] change={} resource='{}' bytes={} limit={}", row_index, std::string_view{row.path}, row.bytes.size(), workspace_document_limit);
                        require_with_context(row.bytes.size() <= workspace_document_limit && row.bytes.size() <= workspace_commit_limit - total,
                            "Prepared workspace document bytes exceed limit");
                        total += row.bytes.size();
                        require_with_context(digest_valid(row.expected_digest), "Invalid expected file digest");
                        require_with_context(paths.insert(workspace_path_key(row.path)).second, "Duplicate workspace paths in batch");
                        const auto path = destination(row.path);
                        for (const auto& previous : destinations) {
                            require_with_context(!fs::equivalent(previous, path), "Workspace batch paths alias the same file");
                        }
                        destinations.push_back(path);
                        const auto before = read_workspace_file(path, workspace_document_limit);
                        require_with_context(workspace_digest(before) == row.expected_digest, "Workspace file revision conflict: " + row.path);
                        const auto after = workspace_digest(row.bytes);
                        if (after != row.expected_digest) { changes.push_back({row_index, after}); }
                    }
                    changed = !changes.empty();
                }
                if (changed) {
                    outcome.commit = committed + 1;
                }
                if constexpr (!operations) {
                    if (changed) {
                        Statement history{db, "SELECT sequence,length(inverse),length(events) FROM commits WHERE stream=? ORDER BY sequence DESC"};
                        history.bind(1, request.request.stream);
                        int entries = 1;
                        int64_t inverse_bytes = static_cast<int64_t>(request.inverse.size());
                        int64_t reclaimed = 0;
                        while (history.step()) {
                            inverse_bytes += history.number(1);
                            if (++entries > 128 || inverse_bytes > 32 * 1024 * 1024) {
                                outcome.expired_history.push_back(history.number(0));
                                reclaimed += history.number(1) + history.number(2);
                            }
                        }
                        const auto historical = scalar(db, "SELECT coalesce(sum(length(events)+length(inverse)),0) FROM commits");
                        require_with_context(historical - reclaimed + static_cast<int64_t>(request.inverse.size() + request.events.size()) <= history_bytes_limit,
                            "Workspace retained history capacity exceeded");
                    }
                }
                (void)encode_outcome(outcome);
            } catch (const StorageError&) {
                throw;
            } catch (const std::bad_alloc&) {
                throw; // Temporary allocation pressure must not consume the request.
            } catch (const std::exception& ex) {
                changes.clear();
                changed = false;
                outcome = {};
                outcome.status = WorkspaceOutcomeStatus::rejected;
                outcome.commit = committed;
                const auto local_error = error_with_context(ex.what());
                LOG_F(WARNING, "[server/storage] rejected commit: {}", local_error);
                // Persist only the bounded public reason, not local paths/SQL/context.
                const auto captured = std::string_view{ex.what()};
                const auto diagnostic = captured.substr(0, captured.find("\n[ec] "));
                auto end = std::min<size_t>(diagnostic.size(), 512);
                while (end && end < diagnostic.size() && (static_cast<unsigned char>(diagnostic[end]) & 0xc0) == 0x80) {
                    --end;
                }
                outcome.diagnostic = diagnostic.substr(0, end);
            }
            if constexpr (operations) {
                if (changed) {
                    Statement history{db, "SELECT count(*),coalesce(sum(length(events)+length(inverse)),0) FROM commits WHERE stream=?"};
                    history.bind(1, request.request.stream);
                    require_with_context(history.step()
                            && history.number(0) + history_changes.entries <= 128
                            && history.number(1) + history_changes.payload_bytes <= 32 * 1024 * 1024
                            && scalar(db, "SELECT coalesce(sum(length(events)+length(inverse)),0) FROM commits") + history_changes.payload_bytes <= history_bytes_limit,
                        "Workspace history capacity requires explicit retirement before admission");
                    require_with_context(scalar(db, "SELECT count(*) FROM recovery_records") < static_cast<int64_t>(workspace_journal_records_limit)
                            && scalar(db, "SELECT coalesce(sum(length(operations)),0) FROM recovery_records") + static_cast<int64_t>(request.operations.size()) <= static_cast<int64_t>(workspace_journal_limit)
                            && scalar(db, "SELECT count(*) FROM dirty_documents") + static_cast<int64_t>(new_documents) <= static_cast<int64_t>(workspace_file_limit)
                            && checkpoint_bytes <= static_cast<int64_t>(workspace_commit_limit),
                        "Workspace recovery capacity requires a checkpoint before admission");
                }
            }
            const auto payload = encode_outcome(outcome);
            transaction_started = true;
            Transaction transaction{db};
            if (changed) {
                if constexpr (operations) {
                    publish_history_changes(db, request, history_changes, outcome.commit);
                } else {
                    Statement commit{db, "INSERT INTO commits VALUES(?,?,?,?,?)"};
                    commit.bind(1, outcome.commit);
                    commit.bind(2, request.request.stream);
                    commit.bind(3, request.request.sequence);
                    commit.blob(4, request.events);
                    commit.blob(5, request.inverse);
                    commit.step();
                }
                if constexpr (operations) {
                    Statement record{db, "INSERT INTO recovery_records VALUES(?,?,?,?)"};
                    record.bind(1, outcome.commit);
                    record.blob(2, request.operations);
                    record.bind(3, operations_hash);
                    record.bind(4, static_cast<int64_t>(request.documents.size()));
                    record.step();
                    for (size_t n = 0; n < request.documents.size(); ++n) {
                        const auto& row = request.documents[n];
                        Statement member{db, "INSERT INTO recovery_documents VALUES(?,?,?,?)"};
                        member.bind(1, outcome.commit);
                        member.bind(2, static_cast<int64_t>(n));
                        member.bind(3, row.path);
                        member.bind(4, document_keys[n]);
                        member.step();
                        Statement dirty{db, "INSERT INTO dirty_documents VALUES(?,?,?,?,?,?) ON CONFLICT(path_key) DO UPDATE SET last_sequence=excluded.last_sequence,checkpoint_bytes=excluded.checkpoint_bytes"};
                        dirty.bind(1, document_keys[n]);
                        dirty.bind(2, row.path);
                        dirty.bind(3, row.base_digest);
                        dirty.bind(4, outcome.commit);
                        dirty.bind(5, outcome.commit);
                        dirty.bind(6, static_cast<int64_t>(row.checkpoint_bytes));
                        dirty.step();
                    }
                } else {
                    size_t payload_bytes = 0;
                    for (const auto& row : changes) {
                        payload_bytes += request.changes[row.source].bytes.size();
                    }
                    Statement batch{db, "INSERT INTO pending_batch VALUES(1,?,?,?,?,?,0)"};
                    batch.bind(1, outcome.commit);
                    batch.bind(2, request.request.stream);
                    batch.bind(3, request.request.sequence);
                    batch.bind(4, static_cast<int64_t>(changes.size()));
                    batch.bind(5, static_cast<int64_t>(payload_bytes));
                    batch.step();
                    for (size_t row_index = 0; row_index < changes.size(); ++row_index) {
                        const auto& change = changes[row_index];
                        const auto& row = request.changes[change.source];
                        Statement insert{db, "INSERT INTO pending_files VALUES(1,?,?,?,?,?,?,?)"};
                        insert.bind(1, static_cast<int64_t>(row_index));
                        insert.bind(2, row.path);
                        insert.bind(3, workspace_path_key(row.path));
                        insert.bind(4, row.expected_digest);
                        insert.bind(5, change.after);
                        insert.bind(6, static_cast<int64_t>(row.bytes.size()));
                        insert.blob(7, row.bytes);
                        insert.step();
                    }
                }
                Statement advance{db, "UPDATE workspace SET commit_seq=?"};
                advance.bind(1, outcome.commit);
                advance.step();
                if constexpr (!operations) {
                    for (const auto expired : outcome.expired_history) {
                        Statement remove{db, "DELETE FROM commits WHERE sequence=? AND stream=?"};
                        remove.bind(1, expired);
                        remove.bind(2, request.request.stream);
                        remove.step();
                    }
                }
            }
            Statement result{db, "INSERT INTO outcomes VALUES(?,?,?,?)"};
            result.bind(1, request.request.stream);
            result.bind(2, request.request.sequence);
            result.bind(3, request.request.digest);
            result.blob(4, payload);
            result.step();
            Statement stream{db, "UPDATE streams SET last_sequence=?,floor=max(floor,?-1023) WHERE id=?"};
            stream.bind(1, request.request.sequence);
            stream.bind(2, request.request.sequence);
            stream.bind(3, request.request.stream);
            stream.step();
            Statement prune{db, "DELETE FROM outcomes WHERE stream=? AND sequence<(SELECT floor FROM streams WHERE id=?)"};
            prune.bind(1, request.request.stream);
            prune.bind(2, request.request.stream);
            prune.step();
            transaction.commit();
            transaction_started = false;
            committed = outcome.commit;
            if constexpr (!operations) {
                if (changed) {
                    pending = outcome.commit;
                    pending_kind = 0;
                }
            }
            output[index] = std::move(outcome);
        }
        return true;
    } catch (const std::exception& ex) {
        if (transaction_started || dynamic_cast<const StorageError*>(&ex)) { storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    }
}
bool WorkspaceStore::commit_changes(std::span<const WorkspaceCommit> input, std::span<WorkspaceOutcome> output, std::string& error)
{
    if (!impl_) {
        error = error_with_context("Workspace is closed");
        return false;
    }
    return impl_->commit_inputs(input, output, error);
}

bool WorkspaceStore::commit_operations(std::span<const WorkspaceOperationCommit> input, std::span<WorkspaceOutcome> output, std::string& error)
{
    if (!impl_) {
        error = error_with_context("Workspace is closed");
        return false;
    }
    return impl_->commit_inputs(input, output, error);
}

bool WorkspaceStore::retire_history(std::string& error)
{
    ERRARE("[server/storage] retire prior native-lifetime history");
    error.clear();
    bool transaction_started = false;
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check(true);
        require_with_context(impl_->committed == impl_->written && !impl_->pending,
            "History lifetime replacement requires a fully checkpointed workspace");
        transaction_started = true;
        Transaction transaction{impl_->db};
        Statement remove{impl_->db, "DELETE FROM commits"};
        remove.step();
        transaction.commit();
        return true;
    } catch (const std::exception& ex) {
        if (impl_ && (transaction_started || dynamic_cast<const StorageError*>(&ex))) { impl_->storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::read_active_streams(std::vector<int64_t>& output, std::string& error) const
{
    ERRARE("[server/storage] read active authoring streams");
    error.clear();
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check();
        Statement rows{impl_->db, "SELECT id FROM streams WHERE expires>=? ORDER BY id"};
        rows.bind(1, now_seconds());
        std::vector<int64_t> staged;
        while (rows.step()) {
            require_with_context(staged.size() < 256, "Workspace active stream count exceeds limit");
            staged.push_back(rows.number(0));
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::retire_history_entries(std::span<const WorkspaceHistoryRetirement> input, std::string& error)
{
    ERRARE("[server/storage] retire native history entries count={}", input.size());
    error.clear();
    bool transaction_started = false;
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check(true, true);
        require_with_context(input.size() <= 128, "History retirement batch exceeds limit");
        if (input.empty()) { return true; }
        size_t bytes = 0;
        std::array<int64_t, 128> keys{};
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[server/storage] retire stream={} operation={}", row.stream, row.operation);
            require_with_context(row.stream > 0 && row.operation > 0 && row.expected_events.size() <= 1024 * 1024
                    && row.expected_events.size() <= workspace_commit_limit - bytes,
                "Invalid history retirement bounds");
            bytes += row.expected_events.size();
            for (size_t j = 0; j < i; ++j) {
                require_with_context(input[j].stream != row.stream || input[j].operation != row.operation,
                    "Duplicate history retirement reference");
            }
            Statement prior{impl_->db, "SELECT sequence,events FROM commits WHERE stream=? AND request_sequence=?"};
            prior.bind(1, row.stream);
            prior.bind(2, row.operation);
            if (!prior.step()) {
                Statement stream{impl_->db, "SELECT expires FROM streams WHERE id=?"};
                stream.bind(1, row.stream);
                require_with_context(!stream.step() || stream.number(0) < now_seconds(),
                    "History retirement reference is missing from a live stream");
                continue;
            }
            keys[i] = prior.number(0);
            require_with_context(prior.bytes(1, 1024 * 1024) == row.expected_events && !prior.step(),
                "History retirement metadata conflict");
        }
        transaction_started = true;
        Transaction transaction{impl_->db};
        for (size_t i = 0; i < input.size(); ++i) {
            if (!keys[i]) { continue; }
            Statement remove{impl_->db, "DELETE FROM commits WHERE sequence=?"};
            remove.bind(1, keys[i]);
            remove.step();
        }
        transaction.commit();
        return true;
    } catch (const std::exception& ex) {
        if (impl_ && (transaction_started || dynamic_cast<const StorageError*>(&ex))) { impl_->storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceStore::acknowledge_outcomes(std::span<const WorkspaceAcknowledgment> input, std::string& error)
{
    ERRARE("[server/storage] acknowledge_outcomes count={}", input.size());
    error.clear();
    try {
        require_with_context(impl_ != nullptr, "Workspace is closed");
        impl_->check();
        require_with_context(input.size() <= 128, "Outcome acknowledgment batch exceeds limit");
        if (input.empty()) { return true; }
        for (const auto& row : input) {
            Statement valid{impl_->db, "SELECT last_sequence,expires FROM streams WHERE id=?"};
            valid.bind(1, row.stream);
            require_with_context(row.stream > 0 && row.sequence >= 0 && valid.step() && row.sequence <= valid.number(0)
                    && valid.number(1) >= now_seconds(),
                "Invalid or expired outcome acknowledgment");
        }
        Transaction transaction{impl_->db};
        for (const auto& row : input) {
            Statement advance{impl_->db, "UPDATE streams SET acknowledged=max(acknowledged,?),floor=max(floor,?-1023) WHERE id=?"};
            advance.bind(1, row.sequence);
            advance.bind(2, row.sequence);
            advance.bind(3, row.stream);
            advance.step();
            Statement remove{impl_->db, "DELETE FROM outcomes WHERE stream=? AND sequence<(SELECT floor FROM streams WHERE id=?)"};
            remove.bind(1, row.stream);
            remove.bind(2, row.stream);
            remove.step();
        }
        transaction.commit();
        return true;
    } catch (const StorageError& ex) {
        if (impl_) { impl_->storage_fenced = true; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
