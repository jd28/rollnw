#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/record_snapshot.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace {
using namespace nw;
using namespace nw::smalls;

constexpr auto script = R"(
import core.array as A;
import core.object as O;
import core.types as T;
type Key(int);
[[value_type]]
type InlineRow {
    id: Key; weight: float; enabled: bool; label: string;
    resource: T.ResRef; lanes: int[2];
};
type HeapRow { id: int; label: string; weight: float; target: object; extra: array!(int); };
[[value_type]]
type ObjectInline { target: object; refs: object[2]; };
type ObjectHeap { target: object; refs: object[2]; };
[[value_type]]
type ObjectWide { refs: object[128]; };
fn object_wide(): array!(ObjectWide) {
    var result: array!(ObjectWide) = {};
    for (var i = 0; i < 128; i += 1) {
        var row = ObjectWide {};
        for (var j = 0; j < 128; j += 1) { row.refs[j] = O.invalid; }
        A.push(result, row);
    }
    return result;
}

fn object_inline(a: object, b: object): array!(ObjectInline) {
    return {ObjectInline {target = a, refs = {b, a}}};
}
fn object_heap(a: object, b: object): array!(ObjectHeap) {
    return {ObjectHeap {target = a, refs = {b, a}}};
}
type CopyArrays { numbers: int[2]; texts: string[2]; };
fn copy_arrays(): array!(CopyArrays) {
    return {CopyArrays {numbers = {2, 3}, texts = {"left", "right"}}};
}
fn replace_arrays(rows: array!(CopyArrays), prefix: string) {
    var row = rows[0];
    row.numbers = {9, 11};
    row.texts = {prefix + "first", prefix + "second"};
}


fn inline_rows(): array!(InlineRow) {
    return {InlineRow {id = Key(-7), weight = 1.5, enabled = true, label = "café <&>",
        resource = T.resref("catalog_icon"), lanes = {2, -3}},
        InlineRow {id = Key(42), weight = -2.25, enabled = false, label = "",
        resource = T.resref(""), lanes = {4, 5}}};
}
fn heap_rows(): array!(HeapRow) {
    return {HeapRow {id = 9, label = "server", weight = 3.0},
        HeapRow {id = 11, label = "second", weight = 4.0}};
}
fn many_rows(): array!(HeapRow) {
    var rows: array!(HeapRow) = {};
    for (var i = 0; i < 300; i += 1) {
        A.push(rows, HeapRow {id = i, label = "row", weight = 1.0});
    }
    return rows;
}
)";

class RecordSnapshots : public ::testing::Test {
protected:
    ConfigOptions original;
    std::unique_ptr<Runtime::ScopedRoots> roots;
    Script* module = nullptr;
    std::string error;

    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = kernel::config().options();
        kernel::services().shutdown();
        kernel::config().initialize({});
        kernel::services().create(kernel::ServiceMode::language);
        kernel::runtime().add_module_path("stdlib/core");
        kernel::services().start(kernel::ServiceMode::language);
        auto& rt = kernel::runtime();
        roots = std::make_unique<Runtime::ScopedRoots>(rt, 16);
        module = rt.load_module_from_source("test.records", script);
        ASSERT_NE(module, nullptr);
        ASSERT_EQ(module->errors(), 0);
        ASSERT_NE(rt.get_or_compile_module(module), nullptr);
    }
    void TearDown() override
    {
        roots.reset();
        kernel::services().shutdown();
        kernel::config().initialize(original);
    }
    Value source(std::string_view name)
    {
        const auto result = kernel::runtime().execute_script(module, name);
        EXPECT_TRUE(result.ok()) << result.error_message;
        roots->add(result.value);
        return result.value;
    }
    void set(const Value& source, size_t row, std::string_view field, Value value)
    {
        auto& rt = kernel::runtime();
        auto* array = rt.resolve_array(source);
        ASSERT_NE(array, nullptr);
        Value record;
        ASSERT_TRUE(array->get_value(row, record, rt));
        const auto* def = rt.get_struct_def(array->element_type());
        ASSERT_TRUE(rt.write_struct_value_field(record, def, def->field_index(field), value));
        ASSERT_TRUE(array->set_value(row, record, rt));
    }
};

TEST_F(RecordSnapshots, CopiesSelectedHeapAndInlineColumnsWithoutVmAllocation)
{
    const std::array sources{source("inline_rows"), source("heap_rows")};
    const std::array<uint32_t, 6> all{0, 1, 2, 3, 4, 5};
    const std::array<uint32_t, 2> names{1, 0};
    const std::array requests{RecordPageSelection{0, all}, RecordPageSelection{1, names}};
    std::array<RecordPage, 2> output;
    auto& rt = kernel::runtime();
    const auto allocations = rt.heap_.alloc_count();
    ASSERT_TRUE(capture_record_pages(rt, sources, requests, output, error)) << error;
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    EXPECT_EQ(output[0].schema, "test.records.InlineRow");
    EXPECT_EQ(output[0].total, 2u);
    EXPECT_EQ(output[0].count, 2u);
    ASSERT_EQ(output[0].columns.size(), 6u);
    EXPECT_EQ(output[0].columns[0].element_type, "test.records.Key");
    EXPECT_EQ(output[0].columns[5].extent, 2u);
    EXPECT_TRUE(output[0].columns[5].fixed_array);
    EXPECT_EQ(output[0].columns[5].offset, 2u);
    EXPECT_EQ(output[0].integers, (std::vector<int32_t>{-7, 42, 2, -3, 4, 5}));
    EXPECT_EQ(output[0].reals, (std::vector<float>{1.5f, -2.25f}));
    EXPECT_EQ(output[0].booleans, (std::vector<uint8_t>{1, 0}));
    EXPECT_EQ(output[0].strings, (std::vector<std::string>{"café <&>", "", "catalog_icon", ""}));
    EXPECT_EQ(output[0].columns[4].type, DataValueType::resref);
    EXPECT_EQ(output[1].columns[0].name, "label");
    EXPECT_EQ(output[1].integers, (std::vector<int32_t>{9, 11}));
    EXPECT_EQ(output[1].strings, (std::vector<std::string>{"server", "second"}));
    const auto saved = output;
    roots.reset();
    kernel::services().shutdown();
    EXPECT_EQ(output, saved);
    EXPECT_EQ(output[0].strings[0], "café <&>");
}

TEST_F(RecordSnapshots, ObjectReferencesPreserveFullIdentityInHeapAndInlineFixedColumns)
{
    auto& rt = kernel::runtime();
    const ObjectHandle high{ObjectID{0xfedcba98}, ObjectType::store, 0xfedcba};
    const Vector<Value> arguments{Value::make_object(high), Value::make_object(ObjectHandle{})};
    std::array<Value, 2> sources;
    for (size_t i = 0; i < sources.size(); ++i) {
        const auto result = rt.execute_script(module, i ? "object_heap" : "object_inline", arguments);
        ASSERT_TRUE(result.ok()) << result.error_message;
        sources[i] = result.value;
        roots->add(result.value);
    }
    const std::array<uint32_t, 2> fields{1, 0};
    const std::array requests{RecordPageSelection{0, fields}, RecordPageSelection{1, fields}};
    std::array<RecordPage, 2> pages;
    rt.gc()->collect_full();
    const auto allocations = rt.heap_.alloc_count();
    ASSERT_TRUE(capture_record_pages(rt, sources, requests, pages, error)) << error;
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    for (const auto& page : pages) {
        EXPECT_EQ(page.objects, (std::vector<ObjectHandle>{ObjectHandle{}, high, high}));
        EXPECT_EQ(page.columns[0].type, DataValueType::object);
        EXPECT_EQ(page.columns[0].extent, 2u);
        EXPECT_EQ(page.columns[1].offset, 2u);
        EXPECT_TRUE(page.strings.empty());
    }
    const auto saved = pages;
    roots.reset();
    kernel::services().shutdown();
    EXPECT_EQ(pages, saved);
}

TEST_F(RecordSnapshots, HeapFixedArraysCopyTheirPayloadAndRetainYoungReferences)
{
    auto& rt = kernel::runtime();
    const auto input = source("copy_arrays");
    const std::array<uint32_t, 2> fields{0, 1};
    const RecordPageSelection selection{0, fields};
    RecordPage page;
    ASSERT_TRUE(capture_record_pages(rt, {&input, 1}, {&selection, 1}, {&page, 1}, error)) << error;
    EXPECT_EQ(page.integers, (std::vector<int32_t>{2, 3}));
    EXPECT_EQ(page.strings, (std::vector<std::string>{"left", "right"}));
    for (uint8_t i = 0; i < rt.gc()->config().promotion_threshold; ++i) {
        rt.gc()->collect_minor();
    }
    Value row;
    ASSERT_TRUE(rt.resolve_array(input)->get_value(0, row, rt));
    ASSERT_EQ(int(rt.heap_.get_header(row.data.hptr)->generation), 1);
    const auto prefix = Value::make_heap(rt.alloc_string("new-"), rt.string_type());
    const auto result = rt.execute_script(module, "replace_arrays", {input, prefix});
    ASSERT_TRUE(result.ok()) << result.error_message;
    rt.gc()->collect_minor();
    rt.gc()->collect_full();
    ASSERT_TRUE(capture_record_pages(rt, {&input, 1}, {&selection, 1}, {&page, 1}, error)) << error;
    EXPECT_EQ(page.integers, (std::vector<int32_t>{9, 11}));
    EXPECT_EQ(page.strings, (std::vector<std::string>{"new-first", "new-second"}));
}

TEST_F(RecordSnapshots, NativeFixedArrayWritesRetainYoungReferencesAcrossAllFieldEntryPoints)
{
    auto& rt = kernel::runtime();
    const uint32_t field_index = 1;
    const RecordPageSelection selection{0, {&field_index, 1}};
    for (int mode = 0; mode < 3; ++mode) {
        SCOPED_TRACE(mode);
        const auto input = source("copy_arrays");
        Value row;
        ASSERT_TRUE(rt.resolve_array(input)->get_value(0, row, rt));
        const auto* def = rt.get_struct_def(row.type_id);
        ASSERT_NE(def, nullptr);
        ASSERT_EQ(def->heap_ref_count, 2u);
        const auto& field = def->fields[field_index];
        const auto* type = rt.get_type(field.type_id);
        ASSERT_NE(type, nullptr);
        ASSERT_EQ(type->size, sizeof(HeapPtr) * 2);
        for (uint8_t i = 0; i < rt.gc()->config().promotion_threshold; ++i) {
            rt.gc()->collect_minor();
        }
        ASSERT_EQ(int(rt.heap_.get_header(row.data.hptr)->generation), 1);
        {
            Runtime::ScopedRoots temporary(rt);
            const auto storage = rt.heap_.allocate(type->size, type->alignment, field.type_id);
            ASSERT_NE(storage.value, 0u);
            auto* cells = static_cast<uint8_t*>(rt.heap_.get_ptr(storage));
            std::memset(cells, 0, type->size);
            const auto value = Value::make_heap(storage, field.type_id);
            temporary.add(value);
            for (size_t i = 0; i < 2; ++i) {
                const auto text = rt.alloc_string(i == 0 ? "native-first" : "native-second");
                std::memcpy(cells + i * sizeof(HeapPtr), &text, sizeof(text));
            }
            if (mode == 0) {
                ASSERT_TRUE(rt.write_struct_field_by_index(row.data.hptr, def, field_index, value));
            } else if (mode == 1) {
                ASSERT_TRUE(rt.write_field_at_offset(row.data.hptr, field.offset, field.type_id, value));
            } else {
                ASSERT_TRUE(rt.write_value_field_at_offset(row, field.offset, field.type_id, value));
            }
        }
        rt.gc()->collect_minor();
        rt.gc()->collect_full();
        RecordPage page;
        ASSERT_TRUE(capture_record_pages(rt, {&input, 1}, {&selection, 1}, {&page, 1}, error)) << error;
        EXPECT_EQ(page.strings, (std::vector<std::string>{"native-first", "native-second"}));
    }
}

TEST_F(RecordSnapshots, ObjectReferenceStorageCountsTowardTheWholeBatchBudget)
{
    auto& rt = kernel::runtime();
    const std::array sources{source("object_wide")};
    const uint32_t field = 0;
    const RecordPageSelection selected{0, {&field, 1}};
    RecordPage page;
    ASSERT_TRUE(capture_record_pages(rt, sources, {&selected, 1}, {&page, 1}, error)) << error;
    ASSERT_EQ(page.objects.size(), 128u * 128u);
    EXPECT_TRUE(std::ranges::all_of(page.objects, [](auto handle) { return handle == ObjectHandle{}; }));
    std::array<RecordPageSelection, 16> selections;
    selections.fill(selected);
    std::array<RecordPage, 16> output;
    output[0] = page;
    EXPECT_FALSE(capture_record_pages(rt, sources, selections, output, error));
    EXPECT_NE(error.find("storage limit"), error.npos) << error;
    EXPECT_EQ(output[0], page);
    EXPECT_TRUE(output[1].objects.empty());
}

TEST_F(RecordSnapshots, ObjectReferenceShapeRejectsPartialInvalidHandlesAtomically)
{
    auto& rt = kernel::runtime();
    const std::array sources{source("heap_rows")};
    const uint32_t field = 3;
    const RecordPageSelection selection{0, {&field, 1}};
    RecordPage page;
    set(sources[0], 0, "target", Value::make_object(ObjectHandle{}));
    set(sources[0], 1, "target", Value::make_object(ObjectHandle{}));
    ASSERT_TRUE(capture_record_pages(rt, sources, {&selection, 1}, {&page, 1}, error)) << error;
    EXPECT_EQ(page.objects, (std::vector<ObjectHandle>{ObjectHandle{}, ObjectHandle{}}));
    const auto saved = page;
    const ObjectHandle valid{ObjectID{0xfedcba98}, ObjectType::player, 0xfffffe};
    for (int mode = 0; mode < 4; ++mode) {
        auto invalid = valid;
        if (mode == 0) { invalid.id = object_invalid; }
        if (mode == 1) { invalid.version = ObjectHandle::max_version; }
        if (mode == 2) { invalid.type = ObjectType::invalid; }
        if (mode == 3) { invalid.type = ObjectType{255}; }
        set(sources[0], 1, "target", Value::make_object(invalid));
        EXPECT_FALSE(capture_record_pages(rt, sources, {&selection, 1}, {&page, 1}, error)) << mode;
        EXPECT_EQ(page, saved);
        EXPECT_NE(error.find("source row 1"), error.npos) << error;
    }
    set(sources[0], 1, "target", Value::make_object(valid));
    ASSERT_TRUE(capture_record_pages(rt, sources, {&selection, 1}, {&page, 1}, error)) << error;
    EXPECT_EQ(page.objects[1], valid); // Structural copy does not require a local native object.
}

TEST_F(RecordSnapshots, PagesReadOnlySelectedFieldsAndSupportEmptyFinalPages)
{
    const std::array sources{source("many_rows")};
    const std::array<uint32_t, 1> fields{0};
    const std::array requests{RecordPageSelection{0, fields, 0, 128},
        RecordPageSelection{0, fields, 299, 128}, RecordPageSelection{0, fields, 300, 1}};
    std::array<RecordPage, 3> output;
    // Unselected fields include an object and a dynamic array. Unselected rows
    // may also contain data outside the snapshot contract.
    set(sources[0], 298, "weight", Value::make_float(std::numeric_limits<float>::infinity()));
    ASSERT_TRUE(capture_record_pages(kernel::runtime(), sources, requests, output, error)) << error;
    EXPECT_EQ(output[0].count, 128u);
    EXPECT_EQ(output[0].integers.front(), 0);
    EXPECT_EQ(output[0].integers.back(), 127);
    EXPECT_EQ(output[1].total, 300u);
    EXPECT_EQ(output[1].first, 299u);
    EXPECT_EQ(output[1].count, 1u);
    EXPECT_EQ(output[1].integers, (std::vector<int32_t>{299}));
    EXPECT_EQ(output[2].count, 0u);
    EXPECT_TRUE(output[2].integers.empty());
    EXPECT_EQ(output[2].columns.size(), 1u);
}

TEST_F(RecordSnapshots, RejectsInvalidSelectionsAndUnsupportedFieldsAtomically)
{
    const std::array sources{source("heap_rows")};
    const std::array<uint32_t, 1> fields{0};
    RecordPageSelection request{0, fields};
    RecordPage output;
    auto& rt = kernel::runtime();
    ASSERT_TRUE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error)) << error;
    const auto saved = output;
    const std::array<uint32_t, 2> duplicate{0, 0};
    for (uint32_t mode = 0; mode < 8; ++mode) {
        SCOPED_TRACE(mode);
        auto bad = request;
        uint32_t field = 0;
        switch (mode) {
        case 0:
            bad.source = 1;
            break;
        case 1:
            bad.count = 0;
            break;
        case 2:
            bad.count = 129;
            break;
        case 3:
            bad.first = 3;
            break;
        case 4:
            bad.fields = {};
            break;
        case 5:
            bad.fields = duplicate;
            break;
        default:
            field = mode == 6 ? 99 : 4;
            bad.fields = {&field, 1};
            break;
        }
        EXPECT_FALSE(capture_record_pages(rt, sources, {&bad, 1}, {&output, 1}, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output, saved);
    }
    std::array<Value, 1> wrong{Value::make_int(3)};
    EXPECT_FALSE(capture_record_pages(rt, wrong, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, saved);
    std::array<RecordPage, 2> batch{saved, saved};
    const uint32_t unsupported = 4;
    const std::array requests{request, RecordPageSelection{0, {&unsupported, 1}}};
    EXPECT_FALSE(capture_record_pages(rt, sources, requests, batch, error));
    EXPECT_EQ(batch, (std::array{saved, saved}));
    EXPECT_NE(error.find("page 1"), std::string::npos) << error;
}

TEST_F(RecordSnapshots, RejectsMalformedTextAndNonfiniteValuesWithRowContext)
{
    const std::array sources{source("heap_rows")};
    const std::array<uint32_t, 1> fields{1};
    RecordPageSelection request{0, fields};
    RecordPage output;
    auto& rt = kernel::runtime();
    ASSERT_TRUE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error)) << error;
    const auto saved = output;
    for (const auto& text : {std::string{"a\0b", 3}, std::string{"\xff"}, std::string(record_snapshot_text_limit + 1, 'x')}) {
        set(sources[0], 1, "label", Value::make_string(rt.alloc_string(text)));
        EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error));
        EXPECT_EQ(output, saved);
        EXPECT_NE(error.find("source row 1"), std::string::npos) << error;
        EXPECT_NE(error.find("label"), std::string::npos) << error;
    }
    const uint32_t weight = 2;
    request.fields = {&weight, 1};
    for (const auto value : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        set(sources[0], 1, "weight", Value::make_float(value));
        EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error));
        EXPECT_EQ(output, saved);
        EXPECT_NE(error.find("finite"), std::string::npos);
    }
}

TEST_F(RecordSnapshots, EnforcesSourcePageFieldAndAggregateStorageBounds)
{
    const std::array sources{source("many_rows")};
    auto& rt = kernel::runtime();
    const uint32_t label = 1;
    RecordPageSelection request{0, {&label, 1}, 0, 1};
    RecordPage output;
    const auto text = Value::make_string(rt.alloc_string(std::string(record_snapshot_text_limit, 'x')));
    roots->add(text);
    for (uint32_t i = 0; i < 64; ++i) {
        set(sources[0], i, "label", text);
    }
    ASSERT_TRUE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.strings[0].size(), record_snapshot_text_limit);
    const auto saved = output;
    request.count = 64; // 1 MiB of text alone, before schema/owned-buffer storage.
    EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error));
    EXPECT_NE(error.find("storage limit"), std::string::npos) << error;
    EXPECT_EQ(output, saved);
    std::array<uint32_t, record_snapshot_fields_limit + 1> too_many{};
    request.fields = too_many;
    EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error));
    request.fields = {&label, 1};
    auto* array = rt.resolve_array(sources[0]);
    array->resize(record_snapshot_rows_limit);
    request.first = record_snapshot_rows_limit;
    request.count = 1;
    ASSERT_TRUE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.total, record_snapshot_rows_limit);
    EXPECT_EQ(output.count, 0u);
    const auto empty = output;
    array->resize(record_snapshot_rows_limit + 1);
    EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, empty);
    EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {}, error));
}

TEST_F(RecordSnapshots, LoadedProfileFeatCatalogueMatchesEveryPublishedIdAndNameReference)
{
    roots.reset();
    kernel::services().shutdown();
    kernel::config().initialize(original);
    kernel::services().start();
    auto& rt = kernel::runtime();
    roots = std::make_unique<Runtime::ScopedRoots>(rt, 1);
    const auto result = rt.execute_script("nwn1.feats", "editor_rows");
    ASSERT_TRUE(result.ok()) << result.error_message;
    roots->add(result.value);
    const auto* rows = rt.resolve_array(result.value);
    ASSERT_NE(rows, nullptr);
    ASSERT_GT(rows->size(), record_snapshot_page_limit);
    const auto* def = rt.get_struct_def(rows->element_type());
    const std::array fields{def->field_index("id"), def->field_index("name_strref")};
    for (uint32_t first = 0; first < rows->size(); first += record_snapshot_page_limit) {
        RecordPageSelection request{0, fields, first};
        RecordPage output;
        const auto allocations = rt.heap_.alloc_count();
        ASSERT_TRUE(capture_record_pages(rt, {&result.value, 1}, {&request, 1}, {&output, 1}, error)) << error;
        EXPECT_EQ(rt.heap_.alloc_count(), allocations);
        ASSERT_EQ(output.columns.size(), 2u);
        for (uint32_t i = 0; i < output.count; ++i) {
            Value expected;
            ASSERT_TRUE(rows->get_value(first + i, expected, rt));
            for (size_t c = 0; c < fields.size(); ++c) {
                EXPECT_EQ(output.integers[output.columns[c].offset + i],
                    rt.read_struct_value_field(expected, def, fields[c]).data.ival);
            }
        }
    }
}

TEST_F(RecordSnapshots, FixedArraysAndMaximumFieldSelectionRetainTheirShapes)
{
    auto& rt = kernel::runtime();
    std::string code = R"(
[[value_type]]
type Maximum { values: int[128]; flags: bool[2]; weights: float[2]; names: string[2]; };
[[value_type]]
type Excessive { values: int[129]; };
type Wide {
)";
    for (size_t i = 0; i < record_snapshot_fields_limit; ++i) {
        code += "f" + std::to_string(i) + ": int;";
    }
    code += R"(
};
fn maximum(): array!(Maximum) {
    var row: Maximum;
    row.values[127] = -9;
    row.flags = {false, true}; row.weights = {2.5, -1.0}; row.names = {"one", "two"};
    return {row};
}
fn excessive(): array!(Excessive) { var row: Excessive; return {row}; }
fn wide(): array!(Wide) { return {Wide {f63 = 63}}; }
)";
    module = rt.load_module_from_source("test.record_extents", code);
    ASSERT_NE(module, nullptr);
    ASSERT_NE(rt.get_or_compile_module(module), nullptr);
    const std::array sources{source("maximum"), source("excessive"), source("wide")};
    const std::array<uint32_t, 4> fields{0, 1, 2, 3};
    RecordPageSelection request{0, fields};
    RecordPage output;
    const auto allocations = rt.heap_.alloc_count();
    ASSERT_TRUE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    EXPECT_EQ(output.integers.size(), 128u);
    EXPECT_EQ(output.integers.back(), -9);
    EXPECT_EQ(output.booleans, (std::vector<uint8_t>{0, 1}));
    EXPECT_EQ(output.reals, (std::vector<float>{2.5f, -1.0f}));
    EXPECT_EQ(output.strings, (std::vector<std::string>{"one", "two"}));
    const auto saved = output;
    const uint32_t first = 0;
    request = {1, {&first, 1}};
    EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, saved);
    EXPECT_NE(error.find("129"), std::string::npos);
    std::array<uint32_t, record_snapshot_fields_limit> wide_fields;
    for (uint32_t i = 0; i < wide_fields.size(); ++i) {
        wide_fields[i] = i;
    }
    request = {2, wide_fields};
    ASSERT_TRUE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.columns.size(), record_snapshot_fields_limit);
    EXPECT_EQ(output.integers.back(), 63);
}

TEST_F(RecordSnapshots, RejectsMismatchedOrUnavailableStorageAndExcessiveBatches)
{
    auto& rt = kernel::runtime();
    const std::array sources{source("heap_rows"), source("inline_rows")};
    const uint32_t id = 0;
    RecordPageSelection request{0, {&id, 1}};
    RecordPage output;
    ASSERT_TRUE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error)) << error;
    const auto saved = output;
    std::array<Value, record_snapshot_batch_limit> full_sources;
    full_sources.fill(sources[1]);
    std::array<RecordPageSelection, record_snapshot_batch_limit> full_requests;
    for (uint32_t i = 0; i < full_requests.size(); ++i) {
        full_requests[i] = {i, {&id, 1}};
    }
    std::array<RecordPage, record_snapshot_batch_limit> full_output;
    ASSERT_TRUE(capture_record_pages(rt, full_sources, full_requests, full_output, error)) << error;
    EXPECT_EQ(full_output.back().integers, (std::vector<int32_t>{-7, 42}));
    auto wrong = sources[0];
    wrong.type_id = sources[1].type_id;
    EXPECT_FALSE(capture_record_pages(rt, {&wrong, 1}, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, saved);
    auto* array = rt.resolve_array(sources[0]);
    auto value = Value::make_heap(rt.alloc_string("wrong allocation"), array->element_type());
    ASSERT_TRUE(array->set_value(0, value, rt));
    EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, saved);
    value.data.hptr = {};
    ASSERT_TRUE(array->set_value(0, value, rt));
    EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, saved);
    std::array<RecordPageSelection, record_snapshot_batch_limit + 1> requests;
    requests.fill(request);
    std::array<RecordPage, record_snapshot_batch_limit + 1> outputs;
    outputs.fill(saved);
    const auto before = outputs;
    EXPECT_FALSE(capture_record_pages(rt, sources, requests, outputs, error));
    EXPECT_EQ(outputs, before);
    std::array<Value, record_snapshot_batch_limit + 1> excessive;
    excessive.fill(sources[1]);
    EXPECT_FALSE(capture_record_pages(rt, excessive, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, saved);

    // The copier reads canonical bytes, so malformed native bool storage rejects
    // without loading the invalid representation as a C++ bool.
    auto* inline_rows = rt.resolve_array(sources[1]);
    const auto* definition = rt.get_struct_def(inline_rows->element_type());
    auto* data = static_cast<uint8_t*>(const_cast<void*>(inline_rows->element_data(0)));
    ASSERT_NE(data, nullptr);
    const auto enabled = definition->field_index("enabled");
    data[definition->fields[enabled].offset] = 2;
    request = {1, {&enabled, 1}};
    EXPECT_FALSE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, saved);
    EXPECT_NE(error.find("boolean"), std::string::npos);
    EXPECT_TRUE(capture_record_pages(rt, {}, {}, {}, error));
    EXPECT_TRUE(error.empty());
}
} // namespace

namespace {
TEST_F(RecordSnapshots, DescribesSelectedSchemasWithoutVmAllocationAndRejectsAtomically)
{
    auto& rt = kernel::runtime();
    const std::array<uint32_t, 3> fields{0, 3, 5};
    const RecordSchemaSelection selected{rt.type_id("test.records.InlineRow", false), fields};
    RecordPage schema;
    const auto allocations = rt.heap_.alloc_count();
    ASSERT_TRUE(describe_record_schemas(rt, {&selected, 1}, {&schema, 1}, error)) << error;
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    EXPECT_EQ(schema.schema, "test.records.InlineRow");
    ASSERT_EQ(schema.columns.size(), 3u);
    EXPECT_EQ(schema.columns[0].name, "id");
    EXPECT_EQ(schema.columns[1].type, DataValueType::string);
    EXPECT_EQ(schema.columns[2].extent, 2u);
    EXPECT_TRUE(schema.columns[2].fixed_array);
    EXPECT_EQ(schema.count, 0u);
    EXPECT_TRUE(schema.integers.empty());
    const auto previous = schema;
    const std::array<uint32_t, 2> repeated{0, 0};
    const std::array<uint32_t, 1> hidden{4};
    for (const auto invalid : {RecordSchemaSelection{selected.record, repeated},
             RecordSchemaSelection{rt.type_id("test.records.HeapRow", false), hidden},
             RecordSchemaSelection{rt.int_type(), fields}, RecordSchemaSelection{selected.record, {}}}) {
        EXPECT_FALSE(describe_record_schemas(rt, {&invalid, 1}, {&schema, 1}, error));
        EXPECT_EQ(schema, previous);
    }
}
} // namespace
