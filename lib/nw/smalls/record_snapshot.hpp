#pragma once

#include "data_spec.hpp"
#include "types.hpp"

#include <span>
#include <string>
#include <vector>

namespace nw::smalls {
struct Runtime;
struct Value;

inline constexpr size_t record_snapshot_batch_limit = 16;
inline constexpr uint32_t record_snapshot_fields_limit = 64;
inline constexpr uint32_t record_snapshot_page_limit = 128;
inline constexpr uint32_t record_snapshot_rows_limit = 65536;
inline constexpr size_t record_snapshot_text_limit = 16 * 1024;
inline constexpr size_t record_snapshot_bytes_limit = 1024 * 1024;

// Shape only, not liveness, ownership or a read grant. The enclosing snapshot
// supplies the server incarnation/sequence; clients must not resolve locally.
inline bool valid_record_object(ObjectHandle value)
{
    return value == ObjectHandle{} || (value.id != object_invalid && value.version != ObjectHandle::max_version && value.type > ObjectType::invalid && value.type <= ObjectType::player);
}

struct RecordPageSelection {
    uint32_t source = 0;              // Index into the borrowed source Value batch.
    std::span<const uint32_t> fields; // Unique reflected field indices, in output order.
    uint32_t first = 0, count = record_snapshot_page_limit;
};

struct RecordColumn {
    std::string name, declared_type, element_type;
    DataValueType type = DataValueType::integer;
    bool fixed_array = false;
    uint32_t extent = 1;
    uint32_t offset = 0; // Primitive buffer index; row-major cells within this column.
    bool operator==(const RecordColumn&) const = default;
};

struct RecordPage {
    std::string schema;
    uint32_t total = 0, first = 0, count = 0;
    std::vector<RecordColumn> columns;
    std::vector<int32_t> integers;
    std::vector<float> reals;
    std::vector<uint8_t> booleans;
    std::vector<std::string> strings; // Both string and ResRef columns own text.
    std::vector<ObjectHandle> objects;
    bool operator==(const RecordPage&) const = default;
};

struct RecordSchemaSelection {
    TypeID record = invalid_type_id;
    std::span<const uint32_t> fields;
};

// <=16 reflected schemas, <=64 selected fields each, <=1 MiB owned metadata.
// Uses the same flat-field checks as capture; no VM arrays or provider execution.
// Output pages contain schema/columns only, with zero row counts and offsets.
// Invalid input preserves the complete prior output batch.
bool describe_record_schemas(Runtime& runtime, std::span<const RecordSchemaSelection> input,
    std::span<RecordPage> output, std::string& error);

// Owner-thread read of already resolved, live ordinary record arrays. <=16 sources
// and pages, <=64 selected fields/page, <=128 rows/page, <=65536 source rows and
// <=1 MiB aggregate retained staging. Output capacity must equal selection count.
// Flat scalars/fixed arrays only: int/newtype, finite float, bool, string/ResRef,
// full ObjectHandle references (including exact invalid sentinels).
// Fixed extent 1..128; names <=256 bytes, cells <=16 KiB, valid UTF-8 without NUL.
// first==total yields an empty page. Invalid/unsupported selections reject the
// whole batch without replacing output. No config load, profile code, VM writes
// or allocation; source borrows end at return and output survives VM destruction.
// This is a copied value projection, not a wire format, permission or rules proof.
bool capture_record_pages(Runtime& runtime, std::span<const Value> sources,
    std::span<const RecordPageSelection> selections, std::span<RecordPage> output,
    std::string& error);
// Complete-array counterpart for authoring capture. Select all required columns;
// first must be zero and count must be record_snapshot_rows_limit. Reject more
// than 8192 aggregate cells or 1 MiB retained storage before publishing output.
// Paged consumers continue using capture_record_pages and its 128-row bound.
bool capture_record_arrays(Runtime& runtime, std::span<const Value> sources,
    std::span<const RecordPageSelection> selections, std::span<RecordPage> output,
    std::string& error);
} // namespace nw::smalls
