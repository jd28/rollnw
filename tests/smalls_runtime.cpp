#include "smalls_fixtures.hpp"

#include <nw/log.hpp>
#include <nw/smalls/Bytecode.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/propset_json.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/smalls/types.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <string_view>

using namespace std::literals;

// Test fixture that ensures kernel services are initialized
class SmallsRuntime : public ::testing::Test {
protected:
    void SetUp() override
    {
        start_smalls_language_services();
    }

    void TearDown() override
    {
        nw::kernel::services().shutdown();
    }
};

TEST_F(SmallsRuntime, RegisterInternalTypes)
{
    auto& rt = nw::kernel::runtime();

    // Exact count is an implementation detail (TypeTable may carry sentinels/wildcards).
    EXPECT_GE(rt.type_table_.types_.size(), 11);

    // Check that all internal types are registered
    EXPECT_TRUE(!!rt.type_table_.get("void"));
    EXPECT_TRUE(!!rt.type_table_.get("int"));
    EXPECT_TRUE(!!rt.type_table_.get("float"));
    EXPECT_TRUE(!!rt.type_table_.get("string"));
    EXPECT_TRUE(!!rt.type_table_.get("vec3"));
    EXPECT_TRUE(!!rt.type_table_.get("object"));
    EXPECT_TRUE(!!rt.type_table_.get("any"));

    // Non-existent type should return nullptr
    EXPECT_FALSE(!!rt.type_table_.get("no_exist_type"));
}

TEST_F(SmallsRuntime, TypedObjectSubtypeArrayStoresInlineHandles)
{
    using namespace nw::smalls;

    auto& rt = nw::kernel::runtime();
    const TypeID item_type = rt.register_object_subtype(
        "TestArrayItem", nw::ObjectType::item);
    const HeapPtr array_ptr = rt.create_array_typed(item_type, 2);
    auto* items = rt.get_array_typed(array_ptr);
    ASSERT_NE(items, nullptr);

    nw::ObjectHandle first;
    first.id = static_cast<nw::ObjectID>(17);
    first.type = nw::ObjectType::item;
    first.version = 3;
    Value first_value = Value::make_object(first);
    first_value.type_id = item_type;
    items->append_value(first_value, rt);

    Value result;
    ASSERT_TRUE(items->get_value(0, result, rt));
    EXPECT_EQ(result.type_id, item_type);
    EXPECT_EQ(result.storage, ValueStorage::immediate);
    EXPECT_EQ(result.data.oval, first);

    Value wrong_type = Value::make_object(first);
    EXPECT_FALSE(items->set_value(0, wrong_type, rt));
    EXPECT_FALSE(items->get_value(1, result, rt));
}

TEST_F(SmallsRuntime, ObjectArrayInitializersAndWritesConvertSubtypes)
{
    using namespace nw::smalls;
    auto& rt = nw::kernel::runtime();
    const auto item_type = rt.register_object_subtype("ArrayItem", nw::ObjectType::item);
    const auto door_type = rt.register_object_subtype("ArrayDoor", nw::ObjectType::door);
    auto* script = rt.load_module_from_source("test.object_array_conversion", R"(
fn first(rows: array!(object)): object { return rows[0]; }
fn check(item: ArrayItem, door: ArrayDoor): bool {
    var rows: array!(object) = {item, door};
    var typed: array!(ArrayItem) = {item};
    if (rows[0] != item || rows[1] != door) { return false; }
    rows[0] = door;
    rows[1] = item;
    var nested: array!(array!(object)) = {{item}, {door}};
    return rows[0] == door && rows[1] == item
        && first({item}) == item && nested[1][0] == door && typed[0] == item;
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    nw::ObjectHandle item;
    item.id = static_cast<nw::ObjectID>(17);
    item.type = nw::ObjectType::item;
    nw::ObjectHandle door;
    door.id = static_cast<nw::ObjectID>(18);
    door.type = nw::ObjectType::door;
    auto item_value = Value::make_object(item);
    item_value.type_id = item_type;
    auto door_value = Value::make_object(door);
    door_value.type_id = door_type;
    const auto result = rt.execute_script(script, "check", {item_value, door_value});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);

    auto* invalid = rt.load_module_from_source("test.object_array_incompatible", R"(
fn bad(door: ArrayDoor): array!(ArrayItem) { return {door}; }
)");
    ASSERT_NE(invalid, nullptr);
    invalid->resolve();
    EXPECT_GT(invalid->errors(), 0);
}

TEST_F(SmallsRuntime, InlineArrayReadsCopyWithoutPerReadHeapAllocation)
{
    using namespace nw::smalls;
    auto& rt = nw::kernel::runtime();
    auto* script = rt.load_module_from_source("test.inline_array_reads", R"(
[[value_type]] type Row { value: int; label: string; };
fn read_many(count: int): int {
    var rows: array!(Row) = {Row {value = 7, label = "retained"}};
    var total = 0;
    var expected = "retained";
    var copy = rows[0];
    copy.value = 9;
    if (rows[0].value != 7 || copy.label != expected) { return -1; }
    for (var i = 0; i < count; i += 1) {
        if (rows[0].value != 7 || rows[0].label != expected) { return -1; }
        for (var row in rows) { total += row.value; }
    }
    var changed = rows[0];
    changed.value = 11;
    rows[0] = changed;
    if (rows[0].value != 11) { return -2; }
    return total;
}
fn bad_index(index: int): int {
    var rows: array!(Row) = {Row {value = 7, label = "retained"}};
    return rows[index].value;
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);
    ASSERT_TRUE(rt.execute_script(script, "read_many", {Value::make_int(1)}).ok());
    const auto allocations = [&] {
        return rt.heap_.alloc_count() + rt.gc()->stats().objects_freed;
    };
    const auto before = allocations();
    const auto once = rt.execute_script(script, "read_many", {Value::make_int(1)});
    const auto after_once = allocations();
    ASSERT_TRUE(once.ok()) << once.error_message;
    EXPECT_EQ(once.value.data.ival, 7);
    const auto many = rt.execute_script(script, "read_many", {Value::make_int(128)});
    const auto after_many = allocations();
    ASSERT_TRUE(many.ok()) << many.error_message;
    EXPECT_EQ(many.value.data.ival, 896);
    EXPECT_EQ(after_once - before, after_many - after_once);
    EXPECT_FALSE(rt.execute_script(script, "bad_index", {Value::make_int(-1)}).ok());
    EXPECT_FALSE(rt.execute_script(script, "bad_index", {Value::make_int(1)}).ok());
    EXPECT_TRUE(rt.execute_script(script, "read_many", {Value::make_int(1)}).ok());
}

TEST_F(SmallsRuntime, NativeValueArgumentsCopyIntoFunctionsAndSortClosures)
{
    using namespace nw::smalls;
    auto& rt = nw::kernel::runtime();
    auto* script = rt.load_module_from_source("test.native_value_arguments", R"(
import core.array as A;
[[value_type]] type Row { value: int; label: string; };
fn change(row: Row): int { row.value += 1; return row.value; }
fn sorted(): string {
    var rows: array!(Row) = {Row {value = 2, label = "b"}, Row {value = 1, label = "a"}};
    A.sort(rows, fn(a: Row, b: Row): bool { return a.label < b.label; });
    return rows[0].label;
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);
    const auto type = rt.type_id("test.native_value_arguments.Row", false);
    const auto* definition = rt.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    const auto row = Value::make_heap(rt.alloc_struct(type), type);
    Runtime::ScopedRoots roots{rt, 1};
    roots.add(row);
    ASSERT_TRUE(rt.write_struct_value_field(row, definition, 0, Value::make_int(7)));
    ASSERT_TRUE(rt.write_struct_value_field(row, definition, 1, Value::make_heap(rt.alloc_string("owned"), rt.string_type())));
    const auto changed = rt.execute_script(script, "change", {row});
    ASSERT_TRUE(changed.ok()) << changed.error_message;
    EXPECT_EQ(changed.value.data.ival, 8);
    const auto unchanged = rt.read_struct_value_field(row, definition, 0);
    ASSERT_EQ(unchanged.type_id, rt.int_type());
    EXPECT_EQ(unchanged.data.ival, 7);
    const auto sorted = rt.execute_script(script, "sorted");
    ASSERT_TRUE(sorted.ok()) << sorted.error_message;
    EXPECT_EQ(rt.get_string_view(sorted.value.data.hptr), "a");
    const auto rejected = rt.execute_script(script, "change", {Value::make_heap({}, type)});
    EXPECT_FALSE(rejected.ok());
    EXPECT_NE(rejected.error_message.find("invalid storage"), rejected.error_message.npos);
    // A failed native entry must not poison the following invocation.
    EXPECT_TRUE(rt.execute_script(script, "change", {row}).ok());
}

TEST_F(SmallsRuntime, CapturesGenericFunctionTemplates)
{
    auto& rt = nw::kernel::runtime();

    auto* script = rt.load_module_from_source("test.generic_templates", R"(
        fn identity(x: $T): $T {
            return x;
        }

        fn main(): int {
            return identity(42);
        }
    )");
    ASSERT_NE(script, nullptr);

    auto* module = rt.get_or_compile_module(script);
    ASSERT_NE(module, nullptr);

    auto stats = rt.stats();
    ASSERT_TRUE(stats.contains("generic_function_template_count"));
    EXPECT_GE(stats["generic_function_template_count"].get<size_t>(), 1u);
}

TEST_F(SmallsRuntime, GenericInstantiationWorksAfterSourceCompaction)
{
    auto& rt = nw::kernel::runtime();

    auto config = rt.diagnostic_config();
    config.debug_level = nw::smalls::DebugLevel::none;
    rt.set_diagnostic_config(config);

    auto* provider = rt.load_module_from_source("test.generic_provider", R"(
        fn id(x: $T): $T {
            return x;
        }
    )");
    ASSERT_NE(provider, nullptr);
    ASSERT_NE(rt.get_or_compile_module(provider), nullptr);
    EXPECT_TRUE(provider->ast_discarded());
    EXPECT_TRUE(provider->text().empty());

    auto* consumer = rt.load_module_from_source("test.generic_consumer", R"(
        from test.generic_provider import { id };

        fn main(): int {
            return id(42);
        }
    )");
    ASSERT_NE(consumer, nullptr);

    auto exec_result = rt.execute_script(consumer, "main");
    ASSERT_TRUE(exec_result.ok());
    EXPECT_EQ(exec_result.value.data.ival, 42);
}

TEST_F(SmallsRuntime, GenericTypeAndFunctionInstantiationFromModuleWithDebugNone)
{
    auto& rt = nw::kernel::runtime();

    auto config = rt.diagnostic_config();
    config.debug_level = nw::smalls::DebugLevel::none;
    rt.set_diagnostic_config(config);

    auto* provider = rt.load_module_from_source("test.generic_types_provider", R"(
        type Box!($T) {
            value: $T;
        };

        fn id(x: $T): $T {
            return x;
        }
    )");
    ASSERT_NE(provider, nullptr);
    ASSERT_NE(rt.get_or_compile_module(provider), nullptr);
    EXPECT_TRUE(provider->ast_discarded());
    EXPECT_TRUE(provider->text().empty());

    auto* consumer = rt.load_module_from_source("test.generic_types_consumer", R"(
        from test.generic_types_provider import { Box, id };

        fn main(): int {
            var b: Box!(int) = { 41 };
            return id(b.value) + 1;
        }
    )");
    ASSERT_NE(consumer, nullptr);

    auto exec_result = rt.execute_script(consumer, "main");
    ASSERT_TRUE(exec_result.ok());
    EXPECT_EQ(exec_result.value.data.ival, 42);
}

TEST_F(SmallsRuntime, NormalLoadDoesNotDiscoverScriptTests)
{
    auto& rt = nw::kernel::runtime();

    auto* script = rt.load_module_from_source("test.script_tests_normal", R"(
        [[test]]
        fn invalid_signature(x: int) {
        }

        fn main(): int {
            return 7;
        }
    )");
    ASSERT_NE(script, nullptr);

    auto* module = rt.get_or_compile_module(script);
    ASSERT_NE(module, nullptr);
    EXPECT_FALSE(module->script_tests_discovered);
    EXPECT_TRUE(module->script_tests.empty());
}

TEST_F(SmallsRuntime, ScriptTestsDiscoverAndExecuteAnnotatedFunctions)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path("stdlib/core");
    rt.set_script_tests_enabled(true);

    auto* script = rt.load_module_from_source("test.script_tests", R"(
        [[test]]
        fn passes_one() {
            assert(1 + 1 == 2);
        }

        [[test]]
        fn passes_two() {
            assert(true);
        }

        fn main(): int {
            return 7;
        }
    )");
    ASSERT_NE(script, nullptr);

    auto tests = rt.module_tests(script);
    ASSERT_EQ(tests.size(), 2u);
    EXPECT_EQ(tests[0].module_name, "test.script_tests");
    EXPECT_EQ(tests[0].name, "passes_one");
    EXPECT_GT(tests[0].location.range.start.line, 0u);
    EXPECT_EQ(tests[1].name, "passes_two");

    for (const auto& test : tests) {
        auto result = rt.execute_test(test);
        EXPECT_TRUE(result.ok()) << result.error_message;
    }

    auto main_result = rt.execute_script(script, "main");
    ASSERT_TRUE(main_result.ok()) << main_result.error_message;
    EXPECT_EQ(main_result.value.data.ival, 7);
}

TEST_F(SmallsRuntime, ScriptTestsUseOptionalStringLabel)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path("stdlib/core");
    rt.set_script_tests_enabled(true);

    auto* script = rt.load_module_from_source("test.script_test_labels", R"(
        [[test("readable label")]]
        fn generated_test_name() {
            assert(true);
        }
    )");
    ASSERT_NE(script, nullptr);

    auto tests = rt.module_tests(script);
    ASSERT_EQ(tests.size(), 1u);
    EXPECT_EQ(tests[0].name, "readable label");

    auto result = rt.execute_test(tests[0]);
    EXPECT_TRUE(result.ok()) << result.error_message;
}

TEST_F(SmallsRuntime, ScriptTestsExecuteNamedAndAllRows)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path("stdlib/core");
    rt.set_script_tests_enabled(true);

    auto* script = rt.load_module_from_source("test.script_test_runner", R"(
        [[test("alpha")]]
        fn alpha_body() {
            assert(true);
        }

        [[test("beta")]]
        fn beta_body() {
            assert(2 + 2 == 4);
        }

        [[test("broken")]]
        fn broken_body() {
            assert(false);
        }
    )");
    ASSERT_NE(script, nullptr);

    const auto* beta = rt.module_test(script, "beta");
    ASSERT_NE(beta, nullptr);
    EXPECT_EQ(beta->name, "beta");

    auto beta_result = rt.execute_test(script, "beta");
    EXPECT_TRUE(beta_result.ok()) << beta_result.error_message;

    auto missing = rt.execute_test(script, "missing");
    EXPECT_FALSE(missing.ok());
    EXPECT_NE(missing.error_message.find("test.script_test_runner::missing: script test not found"), nw::String::npos)
        << missing.error_message;

    auto results = rt.execute_tests(script);
    ASSERT_EQ(results.size(), 3u);
    EXPECT_TRUE(results[0].ok()) << results[0].error_message;
    EXPECT_TRUE(results[1].ok()) << results[1].error_message;
    EXPECT_FALSE(results[2].ok());
    EXPECT_NE(results[2].error_message.find("test.script_test_runner::broken: assert failed"), nw::String::npos)
        << results[2].error_message;
}

TEST_F(SmallsRuntime, ScriptTestsRejectInvalidSignatureInTestMode)
{
    auto& rt = nw::kernel::runtime();
    rt.set_script_tests_enabled(true);

    auto* script = rt.load_module_from_source("test.script_tests_bad_signature", R"(
        [[test]]
        fn invalid_signature(x: int) {
        }
    )");
    ASSERT_NE(script, nullptr);

    EXPECT_EQ(rt.get_or_compile_module(script), nullptr);
}

TEST_F(SmallsRuntime, ScriptTestsRejectInvalidLabelInTestMode)
{
    auto& rt = nw::kernel::runtime();
    rt.set_script_tests_enabled(true);

    auto* script = rt.load_module_from_source("test.script_tests_bad_label", R"(
        [[test(42)]]
        fn invalid_label() {
        }
    )");
    ASSERT_NE(script, nullptr);

    EXPECT_EQ(rt.get_or_compile_module(script), nullptr);
}

TEST_F(SmallsRuntime, ScriptTestsReportFailureWithSourceContext)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path("stdlib/core");
    rt.set_script_tests_enabled(true);

    auto* script = rt.load_module_from_source("test.script_tests_failure", R"(
        [[test]]
        fn fails() {
            assert(false);
        }
    )");
    ASSERT_NE(script, nullptr);

    auto tests = rt.module_tests(script);
    ASSERT_EQ(tests.size(), 1u);
    EXPECT_EQ(tests[0].name, "fails");
    EXPECT_GT(tests[0].location.range.start.line, 0u);

    auto result = rt.execute_test(tests[0]);
    ASSERT_FALSE(result.ok());
    EXPECT_NE(result.error_message.find("test.script_tests_failure::fails: assert failed"), nw::String::npos)
        << result.error_message;
    EXPECT_EQ(result.error_module, "test.script_tests_failure");
    EXPECT_GT(result.error_location.range.start.line, 0u);
    EXPECT_FALSE(result.error_snippet.empty());
}

TEST_F(SmallsRuntime, SourceMapCompactsAstButKeepsSource)
{
    auto& rt = nw::kernel::runtime();

    auto config = rt.diagnostic_config();
    config.debug_level = nw::smalls::DebugLevel::source_map;
    rt.set_diagnostic_config(config);

    auto* script = rt.load_module_from_source("test.empty_source_map", "\n\n");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);

    EXPECT_TRUE(script->ast_discarded());
    EXPECT_FALSE(script->text().empty());
}

TEST_F(SmallsRuntime, SourceMapKeepsAstForExportingModuleImports)
{
    auto& rt = nw::kernel::runtime();

    auto config = rt.diagnostic_config();
    config.debug_level = nw::smalls::DebugLevel::source_map;
    rt.set_diagnostic_config(config);

    auto* provider = rt.load_module_from_source("test.rehydrate_provider", R"(
        fn id(x: int): int {
            return x;
        }
    )");
    ASSERT_NE(provider, nullptr);
    ASSERT_NE(rt.get_or_compile_module(provider), nullptr);
    EXPECT_FALSE(provider->ast_discarded());
    EXPECT_FALSE(provider->text().empty());

    auto* consumer = rt.load_module_from_source("test.rehydrate_consumer", R"(
        from test.rehydrate_provider import { id };

        fn main(): int {
            return id(9);
        }
    )");
    ASSERT_NE(consumer, nullptr);

    auto exec_result = rt.execute_script(consumer, "main");
    ASSERT_TRUE(exec_result.ok());
    EXPECT_EQ(exec_result.value.data.ival, 9);
}

TEST_F(SmallsRuntime, NoneCompactsAstAndSource)
{
    auto& rt = nw::kernel::runtime();

    auto config = rt.diagnostic_config();
    config.debug_level = nw::smalls::DebugLevel::none;
    rt.set_diagnostic_config(config);

    auto* script = rt.load_module_from_source("test.empty_none", "\n\n");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);

    EXPECT_TRUE(script->ast_discarded());
    EXPECT_TRUE(script->text().empty());
}

TEST_F(SmallsRuntime, TypeIdLookup)
{
    auto& rt = nw::kernel::runtime();

    // Look up registered types
    auto int_id = rt.type_id("int");
    auto float_id = rt.type_id("float");
    auto string_id = rt.type_id("string");
    auto void_id = rt.type_id("void");
    auto vec3_id = rt.type_id("vec3");
    auto object_id = rt.type_id("object");

    // All should be valid
    EXPECT_NE(int_id, nw::smalls::invalid_type_id);
    EXPECT_NE(float_id, nw::smalls::invalid_type_id);
    EXPECT_NE(string_id, nw::smalls::invalid_type_id);
    EXPECT_NE(void_id, nw::smalls::invalid_type_id);
    EXPECT_NE(vec3_id, nw::smalls::invalid_type_id);
    EXPECT_NE(object_id, nw::smalls::invalid_type_id);

    // All should be different
    EXPECT_NE(int_id, float_id);
    EXPECT_NE(int_id, string_id);
    EXPECT_NE(float_id, string_id);

    // Non-existent type without define should return invalid
    auto bad_id = rt.type_id("nonexistent", false);
    EXPECT_EQ(bad_id, nw::smalls::invalid_type_id);
}

TEST_F(SmallsRuntime, GetStructDef)
{
    auto& rt = nw::kernel::runtime();

    auto* script = rt.load_module_from_source("test.runtime_struct_def", R"(
        type Point {
            x, y: int;
        };
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);

    auto point_id = rt.type_id("test.runtime_struct_def.Point", false);
    ASSERT_NE(point_id, nw::smalls::invalid_type_id);

    nw::smalls::Type alias_type{};
    alias_type.type_params = {point_id, nw::smalls::TypeParam{}};
    alias_type.type_kind = nw::smalls::TK_alias;
    auto alias_id = rt.register_type("test.runtime_struct_def.PointAlias", alias_type);

    const nw::smalls::StructDef* point_def = rt.get_struct_def(point_id);
    ASSERT_NE(point_def, nullptr);
    EXPECT_EQ(point_def->field_count, 2u);
    EXPECT_EQ(rt.get_struct_def(alias_id), point_def);
    EXPECT_EQ(rt.get_struct_def(rt.int_type()), nullptr);
    EXPECT_EQ(rt.get_struct_def(nw::smalls::invalid_type_id), nullptr);
}

TEST_F(SmallsRuntime, JsonSerializerRoundTripsStructValue)
{
    auto& rt = nw::kernel::runtime();

    auto* script = rt.load_module_from_source("test.json_serializer", R"(
        type Probe {
            id: int;
            label: string;
            values: array!(int);
        };
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);

    auto probe_id = rt.type_id("test.json_serializer.Probe", false);
    ASSERT_NE(probe_id, nw::smalls::invalid_type_id);

    nw::smalls::JsonSerializer serializer{&rt};
    nw::smalls::Value value;
    ASSERT_TRUE(serializer.deserialize_value({
                                                 {"id", 7},
                                                 {"label", "seven"},
                                                 {"values", {1, 2, 3}},
                                             },
        probe_id, value));

    auto out = serializer.serialize_value(value, probe_id);
    EXPECT_EQ(out.at("id"), 7);
    EXPECT_EQ(out.at("label"), "seven");
    ASSERT_TRUE(out.at("values").is_array());
    ASSERT_EQ(out.at("values").size(), 3);
    EXPECT_EQ(out.at("values")[0], 1);
    EXPECT_EQ(out.at("values")[1], 2);
    EXPECT_EQ(out.at("values")[2], 3);
}

TEST_F(SmallsRuntime, MapObjectKeysRejected)
{
    auto& rt = nw::kernel::runtime();

    auto map_ptr = rt.alloc_map(rt.object_type(), rt.int_type());
    EXPECT_EQ(map_ptr.value, 0u);
}

TEST_F(SmallsRuntime, TypeNameLookup)
{
    auto& rt = nw::kernel::runtime();

    auto int_id = rt.type_id("int", false);
    auto float_id = rt.type_id("float", false);
    auto string_id = rt.type_id("string", false);

    EXPECT_EQ(rt.type_name(int_id), "int");
    EXPECT_EQ(rt.type_name(float_id), "float");
    EXPECT_EQ(rt.type_name(string_id), "string");

    // Invalid type ID should return "<unknown>"
    EXPECT_EQ(rt.type_name(nw::smalls::invalid_type_id), "<unknown>");
}

TEST_F(SmallsRuntime, TypeIdDefine)
{
    auto& rt = nw::kernel::runtime();

    size_t initial_count = rt.type_table_.types_.size();

    // Define a new opaque type
    auto new_id = rt.type_id("MyCustomType", true);
    EXPECT_NE(new_id, nw::smalls::invalid_type_id);
    EXPECT_EQ(rt.type_table_.types_.size(), initial_count + 1);

    // Looking it up again should return the same ID
    auto same_id = rt.type_id("MyCustomType", false);
    EXPECT_EQ(new_id, same_id);

    // Should be able to get its name back
    EXPECT_EQ(rt.type_name(new_id), "MyCustomType");
}

TEST_F(SmallsRuntime, TypeIdConsistency)
{
    auto& rt = nw::kernel::runtime();

    // Multiple lookups of the same type should return the same ID
    auto id1 = rt.type_id("int", false);
    auto id2 = rt.type_id("int", false);
    auto id3 = rt.type_id("int", false);

    EXPECT_EQ(id1, id2);
    EXPECT_EQ(id2, id3);
}

TEST_F(SmallsRuntime, InvalidTypeIdComparison)
{
    using namespace nw::smalls;

    TypeID invalid1 = invalid_type_id;
    TypeID invalid2{};

    EXPECT_EQ(invalid1, invalid2);
    EXPECT_EQ(invalid_type_id, TypeID{});

    auto& rt = nw::kernel::runtime();
    auto valid_id = rt.type_id("int", false);

    EXPECT_NE(valid_id, invalid_type_id);
}

int add(int a, int b) { return a + b; }

TEST_F(SmallsRuntime, NativeFunctionRegistration)
{
    auto& rt = nw::kernel::runtime();

    rt.module("test.math")
        .function("add", add)
        .finalize();

    // Check if registered
    uint32_t index = rt.find_native_function("test.math.add");
    EXPECT_NE(index, UINT32_MAX);

    const auto* func = rt.get_native_function(index);
    ASSERT_TRUE(func != nullptr);
    EXPECT_EQ(func->name, "test.math.add");
    EXPECT_EQ(func->metadata.params.size(), 2);

    // Check if wrapper works (manually invoking wrapper)
    nw::smalls::Value args[2];
    args[0] = nw::smalls::Value::make_int(10);
    args[1] = nw::smalls::Value::make_int(20);

    nw::smalls::Value result = func->wrapper(&rt, args, 2);
    EXPECT_EQ(result.type_id, rt.int_type());
    EXPECT_EQ(result.data.ival, 30);
}

TEST_F(SmallsRuntime, ExecuteScriptIntegration)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn multiply(a: int, b: int): int {
            return a * b;
        }
    )";

    auto* script = rt.load_module_from_source("math_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    args.push_back(nw::smalls::Value::make_int(6));
    args.push_back(nw::smalls::Value::make_int(7));

    auto exec_result = rt.execute_script(script, "multiply", args);
    ASSERT_TRUE(exec_result.ok());
    EXPECT_EQ(exec_result.value.type_id, rt.int_type());
    EXPECT_EQ(exec_result.value.data.ival, 42);
}

TEST_F(SmallsRuntime, ErrorReportingDivisionByZero)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn divide(a: int, b: int): int {
            return a / b;
        }
    )";

    auto* script = rt.load_module_from_source("error_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    args.push_back(nw::smalls::Value::make_int(10));
    args.push_back(nw::smalls::Value::make_int(0));

    auto result = rt.execute_script(script, "divide", args);
    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.failed);
    EXPECT_FALSE(result.error_message.empty());
}

TEST_F(SmallsRuntime, ErrorReportingNonExistentFunction)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn test(): int {
            return 42;
        }
    )";

    auto* script = rt.load_module_from_source("func_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "nonexistent", args);

    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.failed);
    EXPECT_FALSE(result.error_message.empty());
}

TEST_F(SmallsRuntime, ErrorReportingNonExistentModule)
{
    auto& rt = nw::kernel::runtime();

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script("nonexistent.module", "test", args);

    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.failed);
    EXPECT_FALSE(result.error_message.empty());
    EXPECT_NE(result.error_message.find("nonexistent.module"), nw::String::npos);
}

TEST_F(SmallsRuntime, ErrorRecoveryAfterReset)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn divide(a: int, b: int): int {
            return a / b;
        }

        fn add(a: int, b: int): int {
            return a + b;
        }
    )";

    auto* script = rt.load_module_from_source("recovery_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args_fail;
    args_fail.push_back(nw::smalls::Value::make_int(10));
    args_fail.push_back(nw::smalls::Value::make_int(0));

    auto result_fail = rt.execute_script(script, "divide", args_fail);
    EXPECT_FALSE(result_fail.ok());

    rt.reset_error();

    nw::Vector<nw::smalls::Value> args_success;
    args_success.push_back(nw::smalls::Value::make_int(5));
    args_success.push_back(nw::smalls::Value::make_int(3));

    auto result_success = rt.execute_script(script, "add", args_success);
    ASSERT_TRUE(result_success.ok());
    EXPECT_EQ(result_success.value.type_id, rt.int_type());
    EXPECT_EQ(result_success.value.data.ival, 8);
}

TEST_F(SmallsRuntime, GasMeteringInfiniteLoop)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn main() {
            for {
            }
        }
    )";

    auto* script = rt.load_module_from_source("gas_loop_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args, 1000);
    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.failed);
    EXPECT_NE(result.error_message.find("Script exceeded execution limit"), nw::String::npos);
}

TEST_F(SmallsRuntime, GasMeteringInfiniteRecursion)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn recurse(): int {
            return recurse();
        }

        fn main() {
            recurse();
        }
    )";

    auto* script = rt.load_module_from_source("gas_recurse_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args, 20);
    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.failed);
    EXPECT_NE(result.error_message.find("Script exceeded execution limit"), nw::String::npos);
}

TEST_F(SmallsRuntime, SuccessfulExecutionHasNoError)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn success(): int {
            return 123;
        }
    )";

    auto* script = rt.load_module_from_source("success_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "success", args);

    ASSERT_TRUE(result.ok());
    EXPECT_FALSE(result.failed);
    EXPECT_TRUE(result.error_message.empty());
    EXPECT_TRUE(result.stack_trace.empty());
    EXPECT_EQ(result.value.type_id, rt.int_type());
    EXPECT_EQ(result.value.data.ival, 123);
}

TEST_F(SmallsRuntime, ClosureBasicCapture)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn make_adder(n: int): fn(int): int {
            return fn(x: int): int { return x + n; };
        }

        fn main(): int {
            var add5 = make_adder(5);
            return add5(3);
        }
    )";

    auto* script = rt.load_module_from_source("closure_basic", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);

    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.type_id, rt.int_type());
    EXPECT_EQ(result.value.data.ival, 8);
}

TEST_F(SmallsRuntime, ClosureMutableCapture)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn make_counter(): fn(): int {
            var count = 0;
            return fn(): int {
                count = count + 1;
                return count;
            };
        }

        fn main(): int {
            var c = make_counter();
            c();
            return c();
        }
    )";

    auto* script = rt.load_module_from_source("closure_counter", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);

    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.type_id, rt.int_type());
    EXPECT_EQ(result.value.data.ival, 2);
}

TEST_F(SmallsRuntime, ClosureSharedUpvalue)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn make_pair(): (fn(): int, fn()) {
            var x = 0;
            var get = fn(): int { return x; };
            var inc = fn() { x = x + 1; };
            return (get, inc);
        }

        fn main(): int {
            var get, inc = make_pair();
            inc();
            return get();
        }
    )";

    auto* script = rt.load_module_from_source("closure_pair", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);

    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.type_id, rt.int_type());
    EXPECT_EQ(result.value.data.ival, 1);
}

// == Prelude Function Tests ==================================================

TEST_F(SmallsRuntime, PreludePrintln)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn main() {
            println("Hello, world!");
        }
    )";

    auto* script = rt.load_module_from_source("prelude_println_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
}

TEST_F(SmallsRuntime, PreludePrint)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn main() {
            print("Hello");
            print(" ");
            print("world!");
        }
    )";

    auto* script = rt.load_module_from_source("prelude_print_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
}

TEST_F(SmallsRuntime, PreludeAssertPass)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn main() {
            assert(true);
            assert(1 == 1);
        }
    )";

    auto* script = rt.load_module_from_source("prelude_assert_pass_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
}

TEST_F(SmallsRuntime, PreludeAssertFail)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn main() {
            assert(false);
        }
    )";

    auto* script = rt.load_module_from_source("prelude_assert_fail_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);
    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.failed);
}

TEST_F(SmallsRuntime, PreludeError)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn main() {
            error("something went wrong");
        }
    )";

    auto* script = rt.load_module_from_source("prelude_error_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);
    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.failed);
}

TEST_F(SmallsRuntime, PreludePanic)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn main() {
            panic("critical failure");
        }
    )";

    auto* script = rt.load_module_from_source("prelude_panic_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);
    EXPECT_FALSE(result.ok());
    EXPECT_TRUE(result.failed);
}

TEST_F(SmallsRuntime, PreludeFunctionsInExpressions)
{
    auto& rt = nw::kernel::runtime();

    const char* source = R"(
        fn check(x: int): int {
            if (x < 0) {
                error("x must be non-negative");
            }
            return x * 2;
        }

        fn main(): int {
            return check(5);
        }
    )";

    auto* script = rt.load_module_from_source("prelude_in_expr_test", source);
    ASSERT_NE(script, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 10);
}

TEST_F(SmallsRuntime, GenericFunctionCanAccessModuleGlobal)
{
    auto& rt = nw::kernel::runtime();

    // Generic function body references a module-level var.
    // The return type is concrete (int) so the type resolver doesn't choke on $T.
    std::string_view source = R"(
        var magic: int = 42;

        fn get_magic_for(x: $T): int {
            return magic;
        }

        fn main(): int {
            return get_magic_for(0);
        }
    )";

    auto* script = rt.load_module_from_source("test.generic_module_global", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 42);
}

TEST_F(SmallsRuntime, IntMinDivisionOverflowFails)
{
    auto& rt = nw::kernel::runtime();

    auto* script = rt.load_module_from_source("test.int_div_overflow", R"(
        fn div_overflow(): int {
            var min = 0 - 2147483647 - 1;
            return min / -1;
        }

        fn mod_overflow(): int {
            var min = 0 - 2147483647 - 1;
            return min % -1;
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    auto div_result = rt.execute_script(script, "div_overflow");
    EXPECT_FALSE(div_result.ok());
    EXPECT_NE(div_result.error_message.find("overflow"), nw::String::npos);

    auto mod_result = rt.execute_script(script, "mod_overflow");
    EXPECT_FALSE(mod_result.ok());
    EXPECT_NE(mod_result.error_message.find("overflow"), nw::String::npos);
}

TEST_F(SmallsRuntime, SubstrOverflowLengthClamps)
{
    auto& rt = nw::kernel::runtime();

    auto* script = rt.load_module_from_source("test.substr_overflow", R"(
        import core.string as str;

        fn main(): int {
            return str.len(str.substr("abc", 0, 2147483647));
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    auto result = rt.execute_script(script, "main");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.type_id, rt.int_type());
    EXPECT_EQ(result.value.data.ival, 3);
}

TEST_F(SmallsRuntime, PadWidthRejectsHugeOutput)
{
    auto& rt = nw::kernel::runtime();

    auto* left = rt.load_module_from_source("test.pad_left_huge", R"(
        import core.string as str;

        fn main(): int {
            return str.len(str.pad_left("x", 1048577, " "));
        }
    )");
    ASSERT_NE(left, nullptr);
    ASSERT_EQ(left->errors(), 0);

    auto left_result = rt.execute_script(left, "main");
    EXPECT_FALSE(left_result.ok());
    EXPECT_NE(left_result.error_message.find("core.string.pad_left"), nw::String::npos);
    EXPECT_NE(left_result.error_message.find("returned invalid value"), nw::String::npos);

    auto* right = rt.load_module_from_source("test.pad_right_huge", R"(
        import core.string as str;

        fn main(): int {
            return str.len(str.pad_right("x", 1048577, " "));
        }
    )");
    ASSERT_NE(right, nullptr);
    ASSERT_EQ(right->errors(), 0);

    auto right_result = rt.execute_script(right, "main");
    EXPECT_FALSE(right_result.ok());
    EXPECT_NE(right_result.error_message.find("core.string.pad_right"), nw::String::npos);
    EXPECT_NE(right_result.error_message.find("returned invalid value"), nw::String::npos);
}

TEST_F(SmallsRuntime, ReloadInvalidatesExternalScriptFunctionIndices)
{
    auto& rt = nw::kernel::runtime();

    auto* provider = rt.load_module_from_source("test.reload_provider", R"(
        fn value(): int {
            return 1;
        }
    )");
    ASSERT_NE(provider, nullptr);
    ASSERT_NE(rt.get_or_compile_module(provider), nullptr);

    auto* consumer = rt.load_module_from_source("core.reload_consumer", R"(
        from test.reload_provider import { value };

        fn main(): int {
            return value();
        }
    )");
    ASSERT_NE(consumer, nullptr);

    auto first = rt.execute_script(consumer, "main");
    ASSERT_TRUE(first.ok()) << first.error_message;
    EXPECT_EQ(first.value.data.ival, 1);

    rt.clear_user_cache();
    EXPECT_EQ(rt.find_external_function("test.reload_provider.value"), UINT32_MAX);

    auto* reloaded_provider = rt.load_module_from_source("test.reload_provider", R"(
        fn value(): int {
            return 2;
        }
    )");
    ASSERT_NE(reloaded_provider, nullptr);
    ASSERT_NE(rt.get_or_compile_module(reloaded_provider), nullptr);

    auto second = rt.execute_script(consumer, "main");
    ASSERT_TRUE(second.ok()) << second.error_message;
    EXPECT_EQ(second.value.data.ival, 2);
}

TEST_F(SmallsRuntime, EvictModulesInvalidatesNamedCoreModuleAndDependents)
{
    auto& rt = nw::kernel::runtime();

    auto* provider = rt.load_module_from_source("core.reload_target", R"(
        fn value(): int {
            return 1;
        }
    )");
    ASSERT_NE(provider, nullptr);

    auto* consumer = rt.load_module_from_source("core.reload_dependent", R"(
        from core.reload_target import { value };

        fn main(): int {
            return value();
        }
    )");
    ASSERT_NE(consumer, nullptr);

    std::array<nw::StringView, 1> changed_modules{"core.reload_target"};
    rt.evict_modules(changed_modules);

    auto* reloaded_provider = rt.load_module_from_source("core.reload_target", R"(
        fn value(): int {
            return 2;
        }
    )");
    ASSERT_NE(reloaded_provider, nullptr);

    auto* reloaded_consumer = rt.load_module_from_source("core.reload_dependent", R"(
        from core.reload_target import { value };

        fn main(): int {
            return value() + 10;
        }
    )");
    ASSERT_NE(reloaded_consumer, nullptr);

    auto result = rt.execute_script(reloaded_consumer, "main");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 12);
}

TEST_F(SmallsRuntime, EvictModuleLeavesUnrelatedModulesLoaded)
{
    auto& rt = nw::kernel::runtime();

    auto* stable = rt.load_module_from_source("core.single_reload_stable", R"(
        fn value(): int {
            return 100;
        }
    )");
    ASSERT_NE(stable, nullptr);
    ASSERT_NE(rt.get_or_compile_module(stable), nullptr);

    auto* provider = rt.load_module_from_source("test.single_reload_provider", R"(
        fn initial(): int {
            return 3;
        }

        var shared = initial();

        fn value(): int {
            return 3;
        }
    )");
    ASSERT_NE(provider, nullptr);
    auto* provider_module = rt.get_or_compile_module(provider);
    ASSERT_NE(provider_module, nullptr);

    auto* consumer = rt.load_module_from_source("core.single_reload_consumer", R"(
        import core.single_reload_stable as stable;
        import test.single_reload_provider as provider;

        fn unused(): int {
            return stable.value();
        }

        fn main(): int {
            return provider.value() + provider.shared;
        }
    )");
    ASSERT_NE(consumer, nullptr);
    auto* consumer_module = rt.get_or_compile_module(consumer);
    ASSERT_NE(consumer_module, nullptr);
    ASSERT_EQ(consumer_module->external_refs.size(), 2u);
    ASSERT_EQ(consumer_module->global_refs.size(), 1u);
    EXPECT_EQ(consumer_module->global_refs[0].resolved_module, provider_module);
    auto initial = rt.execute_script(consumer, "main");
    ASSERT_TRUE(initial.ok()) << initial.error_message;
    EXPECT_EQ(initial.value.data.ival, 6);

    EXPECT_TRUE(rt.evict_module("test.single_reload_provider"));
    EXPECT_FALSE(rt.evict_module("test.single_reload_provider"));
    EXPECT_EQ(rt.get_module("core.single_reload_consumer"), consumer);
    EXPECT_EQ(rt.find_external_function("test.single_reload_provider.value"), UINT32_MAX);
    ASSERT_EQ(consumer_module->external_indices.size(), 2u);
    EXPECT_NE(consumer_module->external_indices[0], UINT32_MAX);
    EXPECT_EQ(consumer_module->external_indices[1], UINT32_MAX);
    EXPECT_EQ(consumer_module->global_refs[0].resolved_module, nullptr);
    EXPECT_FALSE(consumer_module->external_refs_resolved);

    auto* replacement = rt.load_module_from_source("test.single_reload_provider", R"(
        fn initial(): int {
            return 5;
        }

        var shared = initial();

        fn value(): int {
            return 7;
        }
    )");
    ASSERT_NE(replacement, nullptr);
    auto* replacement_module = rt.get_or_compile_module(replacement);
    ASSERT_NE(replacement_module, nullptr);

    auto result = rt.execute_script(consumer, "main");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(consumer_module->global_refs[0].resolved_module, replacement_module);
    EXPECT_TRUE(consumer_module->external_refs_resolved);
    EXPECT_EQ(result.value.data.ival, 12);
}
