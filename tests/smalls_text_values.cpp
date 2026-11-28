#include "test_nwn_root.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/record_snapshot.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::smalls;

constexpr auto source = R"(
import core.array as A;
import core.types as T;
import core.object as O;
import core.module as M;
fn selected(value: T.TextRef, language: int, feminine: bool): array!(T.AuthoredText) {
    return T.read_authored_texts({value}, {language}, {feminine});
}
fn locales(value: T.TextRef): array!(T.AuthoredText) {
    return T.read_authored_texts({value, value, value, value}, {0, 1, 1, 2}, {false, false, true, false});
}
fn batch(value: T.TextRef, count: int): array!(T.AuthoredText) {
    var values: array!(T.TextRef) = {};
    var languages: array!(int) = {};
    var feminine: array!(bool) = {};
    for (var i = 0; i < count; i += 1) {
        A.push(values, value); A.push(languages, i % 2); A.push(feminine, false);
    }
    return T.read_authored_texts(values, languages, feminine);
}
fn mismatched(value: T.TextRef): array!(T.AuthoredText) {
    return T.read_authored_texts({value}, {}, {false});
}
fn pair(first: T.TextRef, second: T.TextRef): array!(T.AuthoredText) {
    return T.read_authored_texts({first, second}, {0, 0}, {false, false});
}
fn names(first: object, second: object, third: object): array!(T.AuthoredText) {
    return O.read_authored_names({first, second, third, first}, {0, 0, 0, 1}, {false, false, false, true});
}
fn descriptions(obj: Module): array!(T.AuthoredText) {
    return M.read_authored_descriptions({obj, obj}, {0, 1}, {false, true});
}
fn reflected(obj: object, storage: int, schema: string, field: string, language: int): array!(T.AuthoredText) {
    var keys = O.text_read_selectors({storage}, {schema}, {field});
    return O.read_authored_fields({obj}, keys, {language}, {false});
}
fn read_key(obj: object, key: int, count: int): array!(T.AuthoredText) {
    var objects: array!(object) = {};
    var keys: array!(int) = {};
    var languages: array!(int) = {};
    var feminine: array!(bool) = {};
    for (var i = 0; i < count; i += 1) {
        A.push(objects, obj); A.push(keys, key); A.push(languages, 0); A.push(feminine, false);
    }
    return O.read_authored_fields(objects, keys, languages, feminine);
}
fn lookup(count: int, storage: int, schema: string, field: string): array!(int) {
    var storages: array!(int) = {};
    var schemas: array!(string) = {};
    var fields: array!(string) = {};
    for (var i = 0; i < count; i += 1) {
        A.push(storages, storage); A.push(schemas, schema); A.push(fields, field);
    }
    return O.text_read_selectors(storages, schemas, fields);
}
fn lookup_mismatch(): array!(int) { return O.text_read_selectors({1}, {}, {""}); }
fn read_mismatch(obj: object): array!(T.AuthoredText) {
    return O.read_authored_fields({obj}, {}, {0}, {false});
}
fn reflected_intrinsics(item: object, area: object, module: object): array!(T.AuthoredText) {
    var keys = O.text_read_selectors({1, 2, 3, 4}, {"", "", "", ""}, {"", "", "", ""});
    return O.read_authored_fields({item, area, module, module}, keys, {0, 0, 0, 0}, {false, false, false, false});
}
)";

class AuthoredTextReads : public ::testing::Test {
protected:
    Runtime& runtime = kernel::runtime();
    Script* script = nullptr;

    void SetUp() override
    {
        kernel::strings().load_dialog_tlk(nw::test::dedicated_dialog_tlk().value());
        script = runtime.load_module_from_source("test.authored_text_values", source);
        ASSERT_NE(script, nullptr);
    }

    Value reference(TextRef ref) { return smalls::detail::make_value(&runtime, ref); }
    Value string_value(std::string_view value) { return Value::make_heap(runtime.alloc_string(value), runtime.string_type()); }
    ExecutionResult reflected(ObjectHandle object, int32_t storage, std::string_view schema, std::string_view field, int32_t language = 0)
    {
        return runtime.execute_script(script, "reflected", {Value::make_object(object), Value::make_int(storage), string_value(schema), string_value(field), Value::make_int(language)});
    }
    ExecutionResult selected(TextRef ref, int32_t language = 0, bool feminine = false)
    {
        return runtime.execute_script(script, "selected", {reference(ref), Value::make_int(language), Value::make_bool(feminine)});
    }
    RecordPage capture(const Value& value)
    {
        Runtime::ScopedRoots roots{runtime, 1};
        roots.add(value);
        constexpr std::array<uint32_t, 4> fields{0, 1, 2, 3};
        const RecordPageSelection request{0, fields, 0, 16};
        RecordPage result;
        std::string error;
        EXPECT_TRUE(capture_record_pages(runtime, {&value, 1}, {&request, 1}, {&result, 1}, error)) << error;
        return result;
    }
    static std::string_view text(const RecordPage& page, uint32_t field, uint32_t row = 0)
    {
        return page.strings.at(page.columns.at(field).offset + row);
    }
};

TEST_F(AuthoredTextReads, ReflectedDefaultEditableFieldsPreserveAuthoredText)
{
    auto* item = kernel::objects().make<Item>();
    ASSERT_NE(item, nullptr);
    const auto handle = item->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(handle); });
    runtime.init_object_propsets(handle);
    const auto type = runtime.type_id("nwn1.propsets.ItemDescriptor", false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    const auto index = definition->field_index("description_id");
    ASSERT_LT(index, definition->field_count);
    EXPECT_TRUE(definition->fields[index].is_editable);
    LocString authored{1000};
    authored.add(LanguageID::english, "Authored source");
    authored.add(LanguageID::french, "");
    const auto ref = kernel::strings().make_text_ref(authored);
    ASSERT_TRUE(kernel::strings().set_text_override(ref, LanguageID::english, "Runtime override"));
    ASSERT_TRUE(runtime.write_struct_value_field(runtime.find_propset_ref(type, handle), definition, index, reference(ref)));
    const auto result = reflected(handle, 5, "nwn1.propsets.ItemDescriptor", "description_id");
    ASSERT_TRUE(result.ok()) << result.error_message;
    Runtime::ScopedRoots roots{runtime, 1};
    roots.add(result.value);
    const auto rows = capture(result.value);
    EXPECT_EQ(text(rows, 0), "1000");
    EXPECT_EQ(text(rows, 1), "Authored source");
    EXPECT_EQ(text(rows, 2), kernel::strings().get(1000));
    EXPECT_EQ(rows.booleans, (std::vector<uint8_t>{1}));
    const auto empty = reflected(handle, 5, "nwn1.propsets.ItemDescriptor", "description_id", 1);
    ASSERT_TRUE(empty.ok()) << empty.error_message;
    EXPECT_EQ(capture(empty.value).booleans, (std::vector<uint8_t>{1}));
    const auto absent = reflected(handle, 5, "nwn1.propsets.ItemDescriptor", "description_id", 2);
    ASSERT_TRUE(absent.ok()) << absent.error_message;
    EXPECT_EQ(capture(absent.value).booleans, (std::vector<uint8_t>{0}));
    EXPECT_EQ(kernel::strings().to_locstring(ref), authored);
    EXPECT_EQ(kernel::strings().get(ref), "Runtime override");
    kernel::objects().destroy(handle);
    runtime.gc()->collect_major();
    EXPECT_EQ(text(capture(result.value), 1), "Authored source");
}

TEST_F(AuthoredTextReads, ReflectedReadsRejectMissingWrongAndStaleOwners)
{
    auto* item = kernel::objects().make<Item>();
    auto* area = kernel::objects().make<Area>();
    ASSERT_TRUE(item && area);
    const auto handle = item->handle();
    const auto area_handle = area->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(handle); kernel::objects().destroy(area_handle); });
    const auto type = runtime.type_id("nwn1.propsets.ItemDescriptor", false);
    runtime.free_object_propsets(handle);
    ASSERT_NE(runtime.find_propset_ref(type, handle).storage, ValueStorage::propset);
    EXPECT_FALSE(reflected(handle, 5, "nwn1.propsets.ItemDescriptor", "description_id").ok());
    EXPECT_NE(runtime.find_propset_ref(type, handle).storage, ValueStorage::propset);
    EXPECT_FALSE(reflected(area_handle, 5, "nwn1.propsets.ItemDescriptor", "description_id").ok());
    EXPECT_FALSE(reflected(handle, 2, "", "").ok());
    EXPECT_FALSE(reflected(area_handle, 2, "", "", 99).ok());
    EXPECT_FALSE(runtime.execute_script(script, "read_mismatch", {Value::make_object(handle)}).ok());
    for (const int32_t key : {0, -1, INT32_MAX}) {
        EXPECT_FALSE(runtime.execute_script(script, "read_key", {Value::make_object(handle), Value::make_int(key), Value::make_int(1)}).ok());
    }
    kernel::objects().destroy(handle);
    EXPECT_FALSE(reflected(handle, 1, "", "").ok());
}

TEST_F(AuthoredTextReads, ReflectedLookupAndReadBatchesAreBounded)
{
    const auto lookup = [&](int count, int storage, std::string_view schema, std::string_view field) {
        return runtime.execute_script(script, "lookup", {Value::make_int(count), Value::make_int(storage), string_value(schema), string_value(field)});
    };
    ASSERT_TRUE(lookup(0, 0, "", "").ok());
    const auto maximum = lookup(128, 2, "", "");
    ASSERT_TRUE(maximum.ok()) << maximum.error_message;
    Runtime::ScopedRoots roots{runtime, 1};
    roots.add(maximum.value);
    auto* selectors = runtime.get_array_typed(maximum.value.data.hptr);
    ASSERT_EQ(selectors->size(), 128u);
    Value first, last;
    ASSERT_TRUE(selectors->get_value(0, first, runtime));
    ASSERT_TRUE(selectors->get_value(127, last, runtime));
    EXPECT_GT(first.data.ival, 0);
    EXPECT_EQ(first.data.ival, last.data.ival);
    EXPECT_FALSE(lookup(129, 2, "", "").ok());
    EXPECT_FALSE(lookup(1, 6, "", "").ok());
    EXPECT_FALSE(lookup(1, 5, std::string(257, 'x'), "field").ok());
    EXPECT_FALSE(runtime.execute_script(script, "lookup_mismatch").ok());
    const auto unknown = lookup(1, 5, "unknown", "field");
    ASSERT_TRUE(unknown.ok()) << unknown.error_message;
    Value missing;
    ASSERT_TRUE(runtime.get_array_typed(unknown.value.data.hptr)->get_value(0, missing, runtime));
    EXPECT_EQ(missing.data.ival, 0);
    auto* area = kernel::objects().make<Area>();
    const auto handle = area->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(handle); });
    area->name.add(LanguageID::english, "Batch area");
    for (const int count : {0, 16}) {
        const auto result = runtime.execute_script(script, "read_key", {Value::make_object(handle), first, Value::make_int(count)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        const auto rows = capture(result.value);
        EXPECT_EQ(rows.count, count);
        if (count) { EXPECT_EQ(text(rows, 1, 15), "Batch area"); }
    }
    EXPECT_FALSE(runtime.execute_script(script, "read_key", {Value::make_object(handle), first, Value::make_int(17)}).ok());
}

TEST_F(AuthoredTextReads, SelectedLocalesPreserveInlineReferenceAndPresenceWithoutOverrides)
{
    LocString authored{1000};
    ASSERT_TRUE(authored.add(LanguageID::english, "Inline Silence"));
    ASSERT_TRUE(authored.add(LanguageID::french, ""));
    ASSERT_TRUE(authored.add(LanguageID::french, "féminine", true));
    const auto ref = kernel::strings().make_text_ref(authored);
    ASSERT_TRUE(kernel::strings().set_text_override(ref, LanguageID::english, "runtime-only"));
    const auto result = runtime.execute_script(script, "locales", {reference(ref)});
    ASSERT_TRUE(result.ok()) << result.error_message;
    const auto rows = capture(result.value);
    ASSERT_EQ(rows.count, 4u);
    EXPECT_EQ(rows.booleans, (std::vector<uint8_t>{1, 1, 1, 0}));
    EXPECT_EQ(text(rows, 1, 0), authored.get(LanguageID::english));
    EXPECT_EQ(text(rows, 1, 1), "");
    EXPECT_EQ(text(rows, 1, 2), authored.get(LanguageID::french, true));
    EXPECT_EQ(text(rows, 1, 3), "");
    for (uint32_t i = 0; i < rows.count; ++i) {
        EXPECT_EQ(text(rows, 0, i), "1000");
        EXPECT_EQ(text(rows, 2, i), kernel::strings().get(1000, i == 2));
    }
    EXPECT_EQ(kernel::strings().to_locstring(ref), authored);
    EXPECT_EQ(kernel::strings().get(ref, LanguageID::english), "runtime-only");
}

TEST_F(AuthoredTextReads, NativeNamesAndDescriptionsUseExistingObjectStorage)
{
    auto& objects = kernel::objects();
    auto* item = objects.make<Item>();
    auto* area = objects.make<Area>();
    auto* module = objects.make<Module>();
    SCOPE_EXIT([&] {
        objects.destroy(item->handle());
        objects.destroy(area->handle());
        objects.destroy(module->handle());
    });
    item->name.add(LanguageID::english, "Item name");
    item->name.add(LanguageID::french, "Nom", true);
    area->name.add(LanguageID::english, "Area name");
    module->name.add(LanguageID::english, "Module name");
    static_cast<ObjectBase*>(module)->name.add(LanguageID::english, "Wrong Module base name");
    module->description.set_strref(1000);
    module->description.add(LanguageID::french, "Description féminine", true);
    const auto count = objects.object_count();
    const auto description = module->description;
    auto result = runtime.execute_script(script, "names", {Value::make_object(item->handle()), Value::make_object(area->handle()), Value::make_object(module->handle())});
    ASSERT_TRUE(result.ok()) << result.error_message;
    auto rows = capture(result.value);
    ASSERT_EQ(rows.count, 4u);
    for (uint32_t i = 0; i < 4; ++i) {
        EXPECT_TRUE(text(rows, 0, i).empty());
    }
    EXPECT_EQ(text(rows, 1, 0), item->name.get(LanguageID::english));
    EXPECT_EQ(text(rows, 1, 1), area->name.get(LanguageID::english));
    EXPECT_EQ(text(rows, 1, 2), module->name.get(LanguageID::english));
    EXPECT_EQ(text(rows, 1, 3), item->name.get(LanguageID::french, true));
    result = runtime.execute_script(script, "descriptions", {smalls::detail::make_value(&runtime, module->handle())});
    ASSERT_TRUE(result.ok()) << result.error_message;
    rows = capture(result.value);
    EXPECT_EQ(rows.booleans, (std::vector<uint8_t>{0, 1}));
    EXPECT_EQ(text(rows, 0), "1000");
    EXPECT_EQ(text(rows, 1, 1), description.get(LanguageID::french, true));
    EXPECT_EQ(text(rows, 2), kernel::strings().get(description.strref()));
    EXPECT_EQ(module->description, description);
    EXPECT_EQ(objects.object_count(), count);
    const auto reflected_values = runtime.execute_script(script, "reflected_intrinsics",
        {Value::make_object(item->handle()), Value::make_object(area->handle()), Value::make_object(module->handle())});
    ASSERT_TRUE(reflected_values.ok()) << reflected_values.error_message;
    const auto reflected_rows = capture(reflected_values.value);
    ASSERT_EQ(reflected_rows.count, 4u);
    EXPECT_EQ(text(reflected_rows, 1, 0), "Item name");
    EXPECT_EQ(text(reflected_rows, 1, 1), "Area name");
    EXPECT_EQ(text(reflected_rows, 1, 2), "Module name");
    EXPECT_EQ(text(reflected_rows, 0, 3), "1000");
    EXPECT_EQ(text(reflected_rows, 2, 3), kernel::strings().get(1000));
}

TEST_F(AuthoredTextReads, UnsetAndFullUnsignedReferenceRangeRemainExact)
{
    auto result = selected(TextRef{});
    ASSERT_TRUE(result.ok()) << result.error_message;
    auto rows = capture(result.value);
    EXPECT_EQ(rows.booleans, (std::vector<uint8_t>{0}));
    for (uint32_t field = 0; field < 3; ++field) {
        EXPECT_TRUE(text(rows, field).empty());
    }
    for (uint32_t strref : {0u, 0x01001000u, 0x80000000u, UINT32_MAX - 1, UINT32_MAX}) {
        const auto ref = kernel::strings().make_text_ref(strref);
        result = selected(ref);
        ASSERT_TRUE(result.ok()) << result.error_message;
        rows = capture(result.value);
        EXPECT_EQ(text(rows, 0), strref == UINT32_MAX ? "" : std::to_string(strref));
        EXPECT_EQ(text(rows, 2), kernel::strings().get(strref));
    }
}

TEST_F(AuthoredTextReads, EmptyAndMaximumBatchesKeepRequestOrder)
{
    LocString value;
    value.add(LanguageID::english, std::string(record_snapshot_text_limit, 'e'));
    value.add(LanguageID::french, "français");
    const auto ref = kernel::strings().make_text_ref(value);
    for (int count : {0, 1, 16}) {
        auto result = runtime.execute_script(script, "batch", {reference(ref), Value::make_int(count)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        const auto rows = capture(result.value);
        ASSERT_EQ(rows.count, uint32_t(count));
        for (uint32_t i = 0; i < rows.count; ++i) {
            EXPECT_EQ(text(rows, 1, i), value.get(i % 2 ? LanguageID::french : LanguageID::english));
        }
    }
    const auto result = runtime.execute_script(script, "batch", {reference(ref), Value::make_int(17)});
    EXPECT_FALSE(result.ok());
    EXPECT_NE(result.error_message.find("0..16"), result.error_message.npos);
}

TEST_F(AuthoredTextReads, InvalidSelectionsRejectWithoutChangingSourcesOrPriorResults)
{
    LocString value;
    value.add(LanguageID::english, "Kept");
    const auto ref = kernel::strings().make_text_ref(value);
    const auto retained = selected(ref);
    ASSERT_TRUE(retained.ok()) << retained.error_message;
    Runtime::ScopedRoots roots{runtime, 1};
    roots.add(retained.value);
    for (const int language : {-1, 6, 132}) {
        const auto bad = selected(ref, language);
        EXPECT_FALSE(bad.ok());
        EXPECT_NE(bad.error_message.find("[core/text]"), bad.error_message.npos);
    }
    EXPECT_FALSE(selected(TextRef{UINT32_MAX}).ok());
    EXPECT_FALSE(runtime.execute_script(script, "mismatched", {reference(ref)}).ok());
    auto* item = kernel::objects().make<Item>();
    auto wrong_owner = Value::make_object(item->handle());
    wrong_owner.type_id = runtime.object_subtype_for_tag(ObjectType::module);
    const auto wrong = runtime.execute_script(script, "descriptions", {wrong_owner});
    EXPECT_FALSE(wrong.ok());
    EXPECT_NE(wrong.error_message.find("must be a Module"), wrong.error_message.npos);
    const auto stale = item->handle();
    kernel::objects().destroy(stale);
    EXPECT_FALSE(runtime.execute_script(script, "names", {Value::make_object(stale), Value::make_object(stale), Value::make_object(stale)}).ok());
    EXPECT_FALSE(runtime.execute_script(script, "descriptions", {Value::make_object(stale)}).ok());
    EXPECT_EQ(text(capture(retained.value), 1), "Kept");
    EXPECT_EQ(kernel::strings().to_locstring(ref), value);
}

TEST_F(AuthoredTextReads, InvalidTextAndOversizedCellsRejectTheWholeBatch)
{
    LocString valid;
    valid.add(LanguageID::english, "First row");
    const auto first = kernel::strings().make_text_ref(valid);
    for (const auto& bad : {std::string(record_snapshot_text_limit + 1, 'x'), std::string{"a\0b", 3}, std::string{"\xff", 1}}) {
        LocString invalid;
        invalid.add(LanguageID::english, bad);
        const auto second = kernel::strings().make_text_ref(invalid);
        const auto result = runtime.execute_script(script, "pair", {reference(first), reference(second)});
        EXPECT_FALSE(result.ok());
        EXPECT_NE(result.error_message.find("row 1"), result.error_message.npos);
        EXPECT_NE(result.error_message.find("[core/text]"), result.error_message.npos);
        EXPECT_EQ(kernel::strings().to_locstring(second), invalid);
    }
    EXPECT_EQ(kernel::strings().to_locstring(first), valid);
}

TEST_F(AuthoredTextReads, ReturnedRecordsOwnTextAcrossSourceChangesAndGc)
{
    LocString authored{1000};
    authored.add(LanguageID::english, "Retained text");
    const auto ref = kernel::strings().make_text_ref(authored);
    const auto result = selected(ref);
    ASSERT_TRUE(result.ok()) << result.error_message;
    Runtime::ScopedRoots roots{runtime, 1};
    roots.add(result.value);
    const auto before = capture(result.value);
    ASSERT_TRUE(kernel::strings().set_text(ref, LanguageID::english, "New authored text"));
    ASSERT_TRUE(kernel::strings().set_text_override(ref, LanguageID::english, "Override"));
    runtime.gc()->collect_major();
    EXPECT_EQ(capture(result.value), before);
    const auto next = selected(ref);
    ASSERT_TRUE(next.ok()) << next.error_message;
    EXPECT_EQ(text(capture(next.value), 1), "New authored text");
}

TEST_F(AuthoredTextReads, OversizedTlkTextRejectsOnlyTheSelectedRead)
{
    const auto directory = std::filesystem::path{"tmp/authored_text_values"};
    std::filesystem::create_directories(directory);
    SCOPE_EXIT([&] {
        kernel::strings().load_dialog_tlk(nw::test::dedicated_dialog_tlk().value());
        std::filesystem::remove_all(directory);
    });
    Tlk tlk{nw::test::dedicated_dialog_tlk().value()};
    tlk.set(0, std::string(record_snapshot_text_limit + 1, 'x'));
    tlk.set(1, "Small resolved value");
    const auto path = directory / "dialog.tlk";
    tlk.save_as(path);
    kernel::strings().load_dialog_tlk(path);
    const auto oversized = kernel::strings().make_text_ref(0);
    const auto small = kernel::strings().make_text_ref(1);
    const auto bad = selected(oversized);
    EXPECT_FALSE(bad.ok());
    EXPECT_NE(bad.error_message.find("16 KiB"), bad.error_message.npos);
    const auto good = selected(small);
    ASSERT_TRUE(good.ok()) << good.error_message;
    EXPECT_EQ(text(capture(good.value), 2), "Small resolved value");
    EXPECT_EQ(kernel::strings().get(0).size(), record_snapshot_text_limit + 1);
}
} // namespace
