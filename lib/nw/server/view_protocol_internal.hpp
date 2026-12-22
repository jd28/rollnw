#pragma once

#include "view_protocol.hpp"

#include "../smalls/profile_records.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"
#include "browser_protocol.hpp"
#include "propset_replication.hpp"
#include "view_interest.hpp"
#include "view_transfer.hpp"
#include "workspace_files.hpp"
#include "workspace_operations.hpp"

#include "../i18n/Language.hpp"
#include "../objects/Inventory.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <type_traits>

namespace nw::server::view_wire {

static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);

struct Budget {
    size_t used = 0, limit = view_bytes_limit;
    Budget* parent = nullptr;
    void add(size_t count, size_t width = 1)
    {
        ERRARE("[server/view-wire] storage used={} count={} width={} limit={}", used, count, width, limit);
        require_with_context(count <= (limit - used) / width, "View storage limit exceeded");
        if (parent) { parent->add(count, width); }
        used += count * width;
    }
};

// Only this schema's fixed primitives. Native padding/endian/bitfield layout
// never enters a payload. Strings are bounded before strict UTF-8 validation.
struct Writer {
    std::string bytes;
    Budget budget;
    Budget owned;
    bool validate_only = false;

    void integer(uint64_t value, unsigned width)
    {
        budget.add(width);
        if (validate_only) { return; }
        for (unsigned i = 0; i < width; ++i) {
            bytes.push_back(static_cast<char>((value >> (8 * i)) & 255));
        }
    }
    void u8(uint8_t value) { integer(value, 1); }
    void u32(uint32_t value) { integer(value, 4); }
    void u64(uint64_t value) { integer(value, 8); }
    void i32(int32_t value) { u32(std::bit_cast<uint32_t>(value)); }
    void f32(float value)
    {
        require_with_context(std::isfinite(value), "Non-finite view scalar");
        u32(std::bit_cast<uint32_t>(value));
    }
    void boolean(bool value) { u8(value ? 1 : 0); }
    void vector(glm::vec3 value)
    {
        f32(value.x);
        f32(value.y);
        f32(value.z);
    }
    void string(std::string_view value, size_t limit = Resref::maximum_size, bool resource = true)
    {
        ERRARE("[server/view-wire] write string bytes={} limit={} offset={}", value.size(), limit, budget.used);
        require_with_context(value.size() <= limit && (!resource || value.find('\0') == value.npos), "Invalid view string length/content");
        u32(static_cast<uint32_t>(value.size()));
        budget.add(value.size());
        owned.add(std::max(value.size(), std::string{}.capacity()) + 1);
        require_with_context(string::valid_utf8(value), "View string is not valid UTF-8");
        if (!validate_only) { bytes.append(value); }
    }
    void range(ViewRange value)
    {
        u32(value.first);
        u32(value.count);
    }
    void colors(const PltColors& value)
    {
        for (auto color : value.data) {
            u8(color);
        }
    }
    template <typename T>
    void rows(const std::vector<T>& value)
    {
        owned.add(value.size(), sizeof(T));
        u32(static_cast<uint32_t>(value.size()));
    }
};

struct Reader {
    std::string_view bytes;
    size_t offset = 0;
    Budget budget;

    size_t remaining() const { return bytes.size() - offset; }
    uint64_t integer(unsigned width)
    {
        ERRARE("[server/view-wire] integer offset={} width={} remaining={} payload={}", offset, width, remaining(), bytes.size());
        require_with_context(width <= remaining(), "Truncated view payload");
        uint64_t value = 0;
        for (unsigned i = 0; i < width; ++i) {
            value |= uint64_t{static_cast<uint8_t>(bytes[offset++])} << (8 * i);
        }
        return value;
    }
    uint8_t u8() { return static_cast<uint8_t>(integer(1)); }
    uint32_t u32() { return static_cast<uint32_t>(integer(4)); }
    uint64_t u64() { return integer(8); }
    int32_t i32() { return std::bit_cast<int32_t>(u32()); }
    float f32()
    {
        const float value = std::bit_cast<float>(u32());
        require_with_context(std::isfinite(value), "Non-finite view scalar");
        return value;
    }
    bool boolean()
    {
        const auto value = u8();
        require_with_context(value <= 1, "Invalid view boolean");
        return value != 0;
    }
    glm::vec3 vector() { return {f32(), f32(), f32()}; }
    void string(std::string& value, size_t limit = Resref::maximum_size, bool resource = true)
    {
        const auto count = u32();
        ERRARE("[server/view-wire] string offset={} count={} limit={} remaining={}", offset, count, limit, remaining());
        require_with_context(count <= limit && count <= remaining(), "Invalid view string length");
        const auto text = bytes.substr(offset, count);
        require_with_context(!resource || text.find('\0') == text.npos, "Invalid view resource name");
        budget.add(static_cast<size_t>(count) + 1);
        require_with_context(string::valid_utf8(text), "View string is not valid UTF-8");
        value = std::string{text};
        budget.add(value.capacity() - count); // Conservatively includes inline storage.
        offset += count;
    }
    ViewRange range() { return {u32(), u32()}; }
    PltColors colors()
    {
        PltColors result;
        for (auto& color : result.data) {
            color = u8();
        }
        return result;
    }
    template <typename T, typename Read>
    void rows(std::vector<T>& output, size_t limit, size_t minimum_bytes, Read read)
    {
        const auto count = u32();
        ERRARE("[server/view-wire] rows offset={} count={} limit={} minimum_bytes={} remaining={}", offset, count, limit, minimum_bytes, remaining());
        require_with_context(count <= limit && count <= remaining() / minimum_bytes, "Invalid view row count");
        budget.add(count, sizeof(T));
        output.resize(count);
        budget.add(output.capacity() - count, sizeof(T));
        for (size_t i = 0; i < output.size(); ++i) {
            ERRARE("[server/view-wire] row={} offset={}", i, offset);
            read(output[i]);
        }
    }
};

constexpr size_t rule_page_cells_limit = smalls::record_snapshot_page_limit
    * smalls::record_snapshot_fields_limit * smalls::record_snapshot_page_limit;

static_assert(uint8_t(smalls::DataValueType::integer) == 0 && uint8_t(smalls::DataValueType::floating) == 1
    && uint8_t(smalls::DataValueType::boolean) == 2 && uint8_t(smalls::DataValueType::string) == 3
    && uint8_t(smalls::DataValueType::resref) == 4 && uint8_t(smalls::DataValueType::object) == 5);

// Stable column tags.

template <typename Page>
void validate_record_values(std::span<const smalls::RecordColumn> columns, uint32_t count, const Page& page)
{
    std::array<size_t, 5> cells{};
    for (const auto& column : columns) {
        const size_t type = column.type == smalls::DataValueType::object ? 4 : std::min(size_t(column.type), size_t(smalls::DataValueType::string));
        cells[type] += count * column.extent;
    }
    ERRARE("[server/record-wire] expected int/float/bool/text {}/{}/{}/{} actual {}/{}/{}/{}",
        cells[0], cells[1], cells[2], cells[3], page.integers.size(), page.reals.size(), page.booleans.size(), page.strings.size());
    require_with_context(page.integers.size() == cells[0] && page.reals.size() == cells[1]
            && page.booleans.size() == cells[2] && page.strings.size() == cells[3],
        "Record page primitive counts differ from the declared columns");
    if constexpr (requires { page.objects; }) {
        ERRARE("[server/record-wire] expected objects {} actual {}", cells[4], page.objects.size());
        require_with_context(page.objects.size() == cells[4], "Record object count differs from declared columns");
    } else {
        require_with_context(!cells[4], "Static rule catalogue cannot contain object references");
    }
    size_t text_offset = 0;
    for (const auto& column : columns) {
        if (column.type != smalls::DataValueType::string && column.type != smalls::DataValueType::resref) { continue; }
        const auto end = text_offset + count * column.extent;
        if (column.type == smalls::DataValueType::resref) {
            for (size_t cell = text_offset; cell < end; ++cell) {
                ERRARE("[server/record-wire] resource column '{}' cell {} bytes {} limit {}",
                    std::string_view{column.name}, cell - text_offset, page.strings[cell].size(), Resref::maximum_size);
                require_with_context(page.strings[cell].size() <= Resref::maximum_size, "Record resource reference exceeds native size bound");
            }
        }
        text_offset = end;
    }
}

void context(const ViewContext& value);

void header(Writer& w, uint8_t kind, uint8_t flags, const ViewContext& value);

uint8_t header(Reader& r, uint8_t kind, ViewContext& value);

bool valid_handle(ObjectHandle value);

bool placed_type(ObjectType type);

void validate(const AreaSpatialDelta& value);
void validate(const AreaTileDelta& value);
void validate_tile_delta_rows(std::span<const AreaTileDeltaRow> rows);
void validate_tile_delta_grid(std::span<const AreaTileDeltaRow> rows, const ViewArea& view);
void write(Writer& w, const AreaTileDelta& value);
void read(Reader& r, AreaTileDelta& value);

void validate_object_rows(const ViewArea& value);
void validate_object_rows(const ViewObjectRows& value);
void write_ground_items(Writer& w, const ViewObjectRows& rows, std::span<const std::string> names);
void read_ground_items(Reader& r, ViewObjectRows& rows, std::vector<std::string>& names, size_t limit);
void write(Writer&, const ObjectVisualSnapshot&);
void read(Reader&, ObjectVisualSnapshot&);

void write(Writer& w, const AreaMembershipDelta& value);
void read(Reader& r, AreaMembershipDelta& value);

void write(Writer& w, const AreaSpatialDelta& value);

void read(Reader& r, AreaSpatialDelta& value);

void validate(const ObjectViewSnapshot& value);

void write(Writer& w, const ObjectViewSnapshot& value);

void read(Reader& r, ObjectViewSnapshot& value);

void range(ViewRange value, size_t size, size_t& cursor);

void validate(const ViewArea& value);

void weather(Writer& w, const AreaWeather& v);

void weather(Reader& r, AreaWeather& v);

void write(Writer& w, const AreaViewSnapshot& snapshot);

void read(Reader& r, AreaViewSnapshot& snapshot);

void selection(Writer& w, const ObjectInspectionSelection& value);

void selection(Reader& r, ObjectInspectionSelection& value);

void selection(Writer& w, const NamedInspectionSelection& value);

void selection(Reader& r, NamedInspectionSelection& value);

void validate(const InspectionViewSnapshot& value);

void write(Writer& w, const InspectionViewSnapshot& value);

void read(Reader& r, InspectionViewSnapshot& value);

void validate(const ModuleViewSnapshot& value);

void write(Writer& w, const ModuleViewSnapshot& value);

void read(Reader& r, ModuleViewSnapshot& value);

void selection(Writer& w, const ObjectListSelection& value);

void selection(Reader& r, ObjectListSelection& value);

void validate(const ListViewSnapshot& value);

void write(Writer& w, const ListViewSnapshot& value);

void read(Reader& r, ListViewSnapshot& value);

void selection(Writer& w, const ScalarVariableSelection& value);

void selection(Reader& r, ScalarVariableSelection& value);

void validate(const VariableViewSnapshot& value);

void write(Writer& w, const VariableViewSnapshot& value);

void read(Reader& r, VariableViewSnapshot& value);

void validate(const InventoryPageSnapshot& value);

void write(Writer& w, const InventoryPageSnapshot& value);

void read(Reader& r, InventoryPageSnapshot& value);

void validate(const ItemIconViewSnapshot& value);

void write(Writer& w, const ItemIconViewSnapshot& value);

void read(Reader& r, ItemIconViewSnapshot& value);

void validate(const ViewTransferMessage& v, size_t payload_size);

void write(Writer& w, const ViewTransferMessage& v);

void read(Reader& r, ViewTransferMessage& v);

void selection(Writer& w, const InformationRecordSelection& selected);

void selection(Reader& r, InformationRecordSelection& selected, size_t parameters_limit = 2);

void validate(const ViewInterestMessage& v);

void write(Writer& w, const ViewInterestMessage& v);

void read(Reader& r, ViewInterestMessage& v);

void write_workspace_records(Writer&, const WorkspaceObjectOperations&, std::span<bool> used_owners, size_t prior_cells);
void read_workspace_records(Reader&, WorkspaceObjectOperations&);
bool object_columns(std::span<const smalls::RecordColumn> columns);

void write_record_columns(Writer& w, const std::vector<smalls::RecordColumn>& columns,
    smalls::DataValueType maximum = smalls::DataValueType::resref);

void read_record_columns(Reader& r, std::vector<smalls::RecordColumn>& columns,
    smalls::DataValueType maximum = smalls::DataValueType::resref);

void write(Writer& w, const InformationRecordSchema& record);

void write(Writer& w, const PropsetSchemaField& field);

void read(Reader& r, PropsetSchemaField& field);

void write(Writer& w, const PropsetManifest& manifest);

void read(Reader& r, PropsetManifest& manifest);

void write(Writer& w, const PropsetBaseline& value);

void read(Reader& r, PropsetBaseline& value);

void write(Writer& w, const PropsetManifestView& value);

void read(Reader& r, PropsetManifestView& value);

void write(Writer& w, const PropsetBaselineView& value);

void read(Reader& r, PropsetBaselineView& value);

void write(Writer& w, const RuleCatalogueManifestView& value);

void read(Reader& r, RuleCatalogueManifestView& value);

void write(Writer& w, const RuleCataloguePagesView& value);

void read(Reader& r, RuleCataloguePagesView& value);

bool object_cells(const InformationRecordsView& value);

void write(Writer& w, const InformationRecordsView& value);

void read(Reader& r, InformationRecordsView& value);

bool operation_owner_type(ObjectType owner, ObjectType restriction);

void write(Writer& w, const PropsetAssignmentValues& values);

void read(Reader& r, PropsetAssignmentValues& values);

void write(Writer& w, const WorkspaceObjectOperations& value);

void read(Reader& r, WorkspaceObjectOperations& value);

using AreaSpatialIndices = std::array<std::array<uint32_t, area_spatial_delta_rows_limit>, view_batch_limit>;

void resolve_area_spatial_deltas(std::span<const AreaSpatialDelta> input,
    std::span<const AreaViewSnapshot> output, AreaSpatialIndices& indices);

template <typename Inspection>
void inspection(Writer& w, const Inspection& view)
{
    selection(w, view.selection);
    w.rows(view.rows);
    for (const auto& row : view.rows) {
        w.string(row.group, object_inspection_text_limit);
        w.string(row.label, object_inspection_text_limit);
        w.string(row.value, object_inspection_text_limit);
    }
}

template <typename Inspection>
void inspection(Reader& r, Inspection& view)
{
    selection(r, view.selection);
    r.rows(view.rows, object_inspection_rows_limit, 12, [&](auto& row) {
        r.string(row.group, object_inspection_text_limit);
        r.string(row.label, object_inspection_text_limit);
        r.string(row.value, object_inspection_text_limit);
    });
}

template <typename Page>
void write_record_values(Writer& w, const Page& page, size_t cell_limit = rule_page_cells_limit)
{
    require_with_context(page.integers.size() <= cell_limit && page.reals.size() <= cell_limit
            && page.booleans.size() <= cell_limit && page.strings.size() <= cell_limit,
        "Record page primitive buffer count exceeds its bound");
    w.rows(page.integers);
    for (auto number : page.integers) {
        w.i32(number);
    }
    w.rows(page.reals);
    for (auto number : page.reals) {
        w.f32(number);
    }
    w.rows(page.booleans);
    for (auto boolean : page.booleans) {
        require_with_context(boolean <= 1, "Record page boolean must be 0 or 1");
        w.u8(boolean);
    }
    w.rows(page.strings);
    for (const auto& text : page.strings) {
        w.string(text, smalls::record_snapshot_text_limit);
    }
}

template <typename Page>
void read_record_values(Reader& r, Page& page, size_t cell_limit = rule_page_cells_limit)
{
    r.rows(page.integers, cell_limit, 4, [&](auto& number) { number = r.i32(); });
    r.rows(page.reals, cell_limit, 4, [&](auto& number) { number = r.f32(); });
    r.rows(page.booleans, cell_limit, 1, [&](auto& boolean) { boolean = uint8_t(r.boolean()); });
    r.rows(page.strings, cell_limit, 4, [&](auto& text) { r.string(text, smalls::record_snapshot_text_limit); });
}

template <typename T>
inline constexpr size_t payload_limit = view_bytes_limit;

template <>
inline constexpr size_t payload_limit<WorkspaceObjectOperations> = workspace_operation_limit;

template <typename T>
inline constexpr size_t batch_limit = view_batch_limit;

template <>
inline constexpr size_t batch_limit<WorkspaceObjectOperations> = workspace_operations_batch_limit;

template <typename T>
inline constexpr size_t batch_bytes_limit = view_bytes_limit;

template <>
inline constexpr size_t batch_bytes_limit<WorkspaceObjectOperations> = workspace_operations_batch_limit * workspace_operation_limit;

template <>
inline constexpr size_t payload_limit<ObjectViewSnapshot> = object_view_bytes_limit;

template <>
inline constexpr size_t payload_limit<AreaSpatialDelta> = area_spatial_delta_bytes_limit;
template <>
inline constexpr size_t payload_limit<AreaTileDelta> = area_tile_delta_bytes_limit;

template <>
inline constexpr size_t payload_limit<InformationRecordsView> = information_records_bytes_limit;

template <>
inline constexpr size_t payload_limit<RuleCatalogueManifestView> = rule_catalogue_view_bytes_limit;

template <>
inline constexpr size_t payload_limit<RuleCataloguePagesView> = rule_catalogue_view_bytes_limit;

template <>
inline constexpr size_t payload_limit<PropsetManifestView> = propset_manifest_view_bytes_limit;

template <>
inline constexpr size_t payload_limit<PropsetBaselineView> = propset_baseline_view_bytes_limit;

template <>
inline constexpr size_t payload_limit<PropsetBaseline> = smalls::propset_snapshot_bytes_limit;

template <>
inline constexpr size_t payload_limit<PropsetManifest> = propset_manifest_bytes_limit;

template <>
inline constexpr size_t payload_limit<InspectionViewSnapshot> = object_inspection_bytes_limit;

template <>
inline constexpr size_t payload_limit<ModuleViewSnapshot> = object_inspection_bytes_limit;

template <>
inline constexpr size_t payload_limit<ListViewSnapshot> = object_list_bytes_limit;

template <>
inline constexpr size_t payload_limit<VariableViewSnapshot> = scalar_variable_bytes_limit;

template <>
inline constexpr size_t payload_limit<InventoryPageSnapshot> = inventory_view_bytes_limit;

template <>
inline constexpr size_t payload_limit<ItemIconViewSnapshot> = item_icon_view_bytes_limit;

template <>
inline constexpr size_t payload_limit<ViewTransferMessage> = view_transfer_message_limit;

template <>
inline constexpr size_t payload_limit<ViewInterestMessage> = view_interest_message_limit;

template <typename T>
inline constexpr size_t owned_limit = payload_limit<T>;

template <>
inline constexpr size_t owned_limit<AreaSpatialDelta> = sizeof(AreaSpatialDelta) + area_spatial_delta_rows_limit * sizeof(AreaSpatialRow);
template <>
inline constexpr size_t owned_limit<AreaTileDelta> = sizeof(AreaTileDelta) + area_tile_delta_rows_limit * sizeof(AreaTileDeltaRow);

template <>
inline constexpr size_t owned_limit<PropsetManifest> = propset_manifest_owned_limit;

template <>
inline constexpr size_t owned_limit<PropsetManifestView> = propset_manifest_owned_limit + sizeof(ViewContext);

template <>
inline constexpr size_t owned_limit<PropsetBaselineView> = smalls::propset_snapshot_bytes_limit + sizeof(ViewContext);

// Account for standard-library std::string allocation rounding (e.g. MSVC/libc++ 16-byte quanta).
constexpr size_t string_owned_bytes(size_t max_length) noexcept
{
    constexpr size_t quantum = 32;
    return ((max_length + 1 + quantum - 1) / quantum) * quantum;
}

template <>
inline constexpr size_t owned_limit<ViewTransferMessage> = sizeof(ViewTransferMessage) + string_owned_bytes(workspace_frame_wire_limit);

template <>
inline constexpr size_t owned_limit<ViewInterestMessage> = sizeof(ViewInterestMessage) + std::max(smalls::propset_snapshot_fields_limit * sizeof(PropsetRequestedField), object_inspection_batch_limit * (sizeof(NamedInspectionSelection) + string_owned_bytes(256)));

template <typename T>
bool encode(std::span<const T> input, std::span<std::string> output, std::string& error)
{
    ERRARE("[server/view-wire] encode input={} output={} limit={}", input.size(), output.size(), batch_limit<T>);
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= batch_limit<T>, "Invalid view batch capacity");
        Budget total{0, batch_bytes_limit<T>}, owned{0, batch_bytes_limit<T>};
        std::array<std::string, batch_limit<T>> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/view-wire] encode batch row={}", i);
            Writer writer{{}, {0, payload_limit<T>, &total}, {0, owned_limit<T>, &owned}};
            writer.owned.add(sizeof(T));
            write(writer, input[i]);
            staged[i] = std::move(writer.bytes);
        }
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

template <typename T>
bool decode(std::span<const std::string_view> input, std::span<T> output, std::string& error)
{
    ERRARE("[server/view-wire] decode input={} output={} limit={}", input.size(), output.size(), batch_limit<T>);
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= batch_limit<T>, "Invalid view batch capacity");
        Budget wire{0, batch_bytes_limit<T>}, owned{0, batch_bytes_limit<T>};
        for (const auto bytes : input) {
            require_with_context(bytes.size() <= payload_limit<T>, "View payload limit exceeded");
            wire.add(bytes.size());
        }
        std::array<T, batch_limit<T>> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/view-wire] decode batch row={} payload_bytes={}", i, input[i].size());
            Reader reader{input[i], 0, {0, owned_limit<T>, &owned}};
            reader.budget.add(sizeof(T));
            read(reader, staged[i]);
            require_with_context(reader.remaining() == 0, "Trailing view payload bytes");
        }
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server::view_wire
