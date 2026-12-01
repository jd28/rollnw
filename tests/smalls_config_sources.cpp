#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>

namespace {
using namespace nw;
using namespace nw::smalls;

class ScriptConfigSources : public ::testing::Test {
protected:
    ConfigOptions original;
    const std::filesystem::path directory = nw::create_unique_tmp_path();
    TypeID entry_type = invalid_type_id;
    std::vector<DataSourceDescription> output;
    std::string error;

    void write(StringView relative, StringView bytes)
    {
        const auto path = directory / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream{path, std::ios::binary} << bytes;
    }
    void start()
    {
        kernel::services().shutdown();
        kernel::config().initialize({});
        kernel::services().create(kernel::ServiceMode::language);
        kernel::runtime().add_module_path("stdlib/core");
        kernel::services().start(kernel::ServiceMode::language);
        kernel::runtime().set_diagnostic_config({DebugLevel::full});
        entry_type = invalid_type_id;
    }
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = kernel::config().options();
        start();
        write("sample/package.json", "{}");
        write("sample/leaf.smalls", "fn value(): int { return 7; }");
        write("sample/types.smalls", R"(
import sample.leaf as L;
type Entry { [[index]] id: int; charge: int; };
type Other { [[index]] id: int; charge: int; };
)");
        write("sample/data/a.smalls", "Entry { id = 2, charge = 7 }");
        write("sample/data/c.smalls", "Entry { id = 5, charge = 11 }");
        write("sample/data/z.smalls", "Entry { id = 2, charge = 9 }");
        write("sample/data/nested/ignored.smalls", "this is not a config expression");
    }
    void TearDown() override
    {
        kernel::services().shutdown();
        std::filesystem::remove_all(directory);
        kernel::config().initialize(original);
    }
    void prepare()
    {
        if (entry_type != invalid_type_id) { return; }
        auto& rt = kernel::runtime();
        rt.add_module_path(directory / "sample");
        auto* script = rt.get_module("sample.types");
        ASSERT_NE(script, nullptr);
        ASSERT_EQ(script->errors(), 0);
        ASSERT_NE(rt.get_or_compile_module(script), nullptr);
        entry_type = rt.type_id("sample.types.Entry", false);
        ASSERT_NE(entry_type, invalid_type_id);
    }
    Value load(StringView path = "sample.data")
    {
        prepare();
        return kernel::runtime().load_config_array_value(path, entry_type);
    }
    bool inspect(StringView path = "sample.data")
    {
        const ConfigSourceSelection selected{path, entry_type};
        return kernel::runtime().describe_config_sources(std::span{&selected, 1}, output, error);
    }
    int charge(const Value& array, size_t index)
    {
        auto& rt = kernel::runtime();
        auto* values = rt.resolve_array(array);
        Value row;
        if (!values || !values->get_value(index, row, rt)) {
            ADD_FAILURE() << "Missing array row " << index;
            return -1;
        }
        const auto* definition = rt.get_struct_def(entry_type);
        return rt.read_struct_value_field(row, definition, definition->field_index("charge")).data.ival;
    }
    const ScriptSourceRow* source(StringView name) const
    {
        if (output.size() != 1) { return nullptr; }
        const auto& scripts = output[0].scripts.scripts;
        const auto found = std::ranges::find(scripts, name, &ScriptSourceRow::name);
        return found == scripts.end() ? nullptr : &*found;
    }
};

TEST_F(ScriptConfigSources, RecordsSparseLastWinsMembersAndCompiledDependencies)
{
    const auto array = load();
    ASSERT_EQ(array.storage, ValueStorage::heap);
    auto* values = kernel::runtime().resolve_array(array);
    ASSERT_NE(values, nullptr);
    EXPECT_EQ(values->size(), 6);
    EXPECT_EQ(charge(array, 2), 9);
    EXPECT_EQ(charge(array, 5), 11);
    ASSERT_TRUE(inspect()) << error;
    ASSERT_EQ(output.size(), 1);
    const auto& description = output[0];
    EXPECT_EQ(description.kind, ConfigSourceKind::script);
    EXPECT_TRUE(description.resources.empty());
    EXPECT_EQ(description.specification, ContentReceipt{});
    ASSERT_EQ(description.entries.size(), 3);
    const std::array<std::string, 3> names{"__config.sample.data.a", "__config.sample.data.c", "__config.sample.data.z"};
    const std::array<int32_t, 3> indices{2, 5, 2};
    for (size_t i = 0; i < names.size(); ++i) {
        EXPECT_EQ(description.scripts.scripts.at(description.entries[i].script).name, names[i]);
        EXPECT_EQ(description.entries[i].index, indices[i]);
    }
    EXPECT_NE(source("sample.types"), nullptr);
    EXPECT_NE(source("sample.leaf"), nullptr);
    EXPECT_NE(source("core.prelude"), nullptr);
    EXPECT_EQ(source("__config.sample.data.nested.ignored"), nullptr);
    EXPECT_EQ(description.scripts.roots.size(), 4);
    RecordProperty("member_count", description.entries.size());
    RecordProperty("compiled_module_count", description.scripts.scripts.size());
    RecordProperty("dependency_count", description.scripts.dependencies.size());
}

TEST_F(ScriptConfigSources, KeepsInputsAndMembershipAfterFileChangesOrDeletion)
{
    auto array = load();
    ASSERT_TRUE(inspect()) << error;
    const auto previous = output;
    write("sample/data/z.smalls", "Entry { id = 2, charge = 99 }");
    write("sample/data/new.smalls", "Entry { id = 8, charge = 33 }");
    EXPECT_EQ(load("sample/data").data.hptr, array.data.hptr);
    EXPECT_EQ(charge(array, 2), 9);
    ASSERT_TRUE(inspect("sample/data")) << error;
    EXPECT_EQ(output, previous);
    // A fresh runtime observes the new member and changed input.
    start();
    array = load();
    EXPECT_EQ(charge(array, 2), 99);
    EXPECT_EQ(charge(array, 8), 33);
    ASSERT_TRUE(inspect()) << error;
    EXPECT_EQ(output[0].entries.size(), 4);
    EXPECT_NE(output, previous);
    const auto current = output;
    std::filesystem::remove_all(directory / "sample");
    auto& rt = kernel::runtime();
    const auto stats = rt.stats();
    const auto allocations = rt.heap_.alloc_count();
    ASSERT_TRUE(inspect()) << error;
    EXPECT_EQ(output, current);
    EXPECT_EQ(rt.stats(), stats);
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    EXPECT_EQ(load().data.hptr, array.data.hptr);
}

TEST_F(ScriptConfigSources, CapturesWarmWrapperInsteadOfNewlyReadFile)
{
    prepare();
    auto& rt = kernel::runtime();
    const StringView wrapped = "var __config = Entry { id = 5, charge = 40 };";
    rt.set_user_prelude("sample.types");
    auto* script = rt.load_module_from_source("__config.sample.data.c", wrapped);
    ASSERT_NE(script, nullptr);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);
    rt.set_user_prelude("");
    const auto array = load();
    EXPECT_EQ(charge(array, 5), 40); // The current file still says 11.
    ASSERT_TRUE(inspect()) << error;
    const auto* recorded = source("__config.sample.data.c");
    ASSERT_NE(recorded, nullptr);
    EXPECT_EQ(recorded->source, content_receipt(wrapped));
}

TEST_F(ScriptConfigSources, UsesExistingFilesystemPathPrecedence)
{
    write("earlier/sample/data/c.smalls", "Entry { id = 5, charge = 42 }");
    kernel::runtime().add_module_path(directory / "earlier");
    // No package marker in earlier: membership comes from sample's package, but
    // load_config_value searches the earlier effective filesystem root first.
    const auto array = load();
    EXPECT_EQ(charge(array, 5), 42);
    ASSERT_TRUE(inspect()) << error;
    const auto* recorded = source("__config.sample.data.c");
    ASSERT_NE(recorded, nullptr);
    EXPECT_EQ(recorded->source, content_receipt("var __config = Entry { id = 5, charge = 42 };"));
}

TEST_F(ScriptConfigSources, EmptyDirectoryRetainsTypeInputsAndCannotHideLaterMembers)
{
    const auto array = load("sample.empty");
    ASSERT_EQ(array.storage, ValueStorage::heap);
    EXPECT_EQ(kernel::runtime().resolve_array(array)->size(), 0);
    ASSERT_TRUE(inspect("sample.empty")) << error;
    EXPECT_EQ(output[0].kind, ConfigSourceKind::script);
    EXPECT_TRUE(output[0].entries.empty());
    ASSERT_NE(source("sample.types"), nullptr);
    const auto previous = output;
    write("sample/empty/first.smalls", "Entry { id = 0, charge = 4 }");
    EXPECT_EQ(load("sample.empty").data.hptr, array.data.hptr);
    ASSERT_TRUE(inspect("sample.empty")) << error;
    EXPECT_EQ(output, previous);
}

TEST_F(ScriptConfigSources, SkippedEntriesMakePartialArraysUnavailableToInspection)
{
    const std::array<StringView, 3> invalid{
        "Entry { id = -1, charge = 3 }",
        "Other { id = 0, charge = 3 }",
        "Entry { id = broken syntax }"};
    for (const auto text : invalid) {
        SCOPED_TRACE(text);
        write("sample/data/bad.smalls", text);
        const auto array = load();
        ASSERT_EQ(array.storage, ValueStorage::heap);
        EXPECT_EQ(charge(array, 2), 9);
        EXPECT_FALSE(inspect());
        EXPECT_NE(error.find("sample.data.bad"), std::string::npos) << error;
        EXPECT_TRUE(output.empty());
        start();
    }
}

TEST_F(ScriptConfigSources, AllFailedMembersDoNotLookLikeAnEmptyDirectory)
{
    write("sample/broken/only.smalls", "Entry { id = -1, charge = 3 }");
    const auto array = load("sample.broken");
    ASSERT_EQ(array.storage, ValueStorage::heap);
    EXPECT_EQ(kernel::runtime().resolve_array(array)->size(), 0);
    EXPECT_FALSE(inspect("sample.broken"));
    EXPECT_NE(error.find("index is negative"), std::string::npos);
}

TEST_F(ScriptConfigSources, MetadataNameLimitPreservesOrdinaryArrayLoading)
{
    const std::string long_type_name = "Long" + std::string(250, 'x');
    write("sample/long_type.smalls", "type " + long_type_name + " { [[index]] id: int; charge: int; };");
    write("sample/long_data/entry.smalls", long_type_name + " { id = 6, charge = 44 }");
    prepare();
    auto& rt = kernel::runtime();
    auto* script = rt.get_module("sample.long_type");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);
    const auto long_type = rt.type_id("sample.long_type." + long_type_name, false);
    ASSERT_NE(long_type, invalid_type_id);
    const auto array = rt.load_config_array_value("sample.long_data", long_type);
    ASSERT_EQ(array.storage, ValueStorage::heap);
    EXPECT_EQ(charge(array, 6), 44);
    const ConfigSourceSelection selected{"sample.long_data", long_type};
    EXPECT_FALSE(rt.describe_config_sources(std::span{&selected, 1}, output, error));
    EXPECT_NE(error.find("256"), std::string::npos);
    EXPECT_LT(error.size(), 4096);
}

TEST_F(ScriptConfigSources, BatchFailuresAreAtomicAndSelectionsCanonical)
{
    ASSERT_EQ(load().storage, ValueStorage::heap);
    ASSERT_EQ(load("sample.empty").storage, ValueStorage::heap);
    const std::array<ConfigSourceSelection, 2> selected{{{"sample/empty", entry_type}, {"sample.data", entry_type}}};
    ASSERT_TRUE(kernel::runtime().describe_config_sources(selected, output, error)) << error;
    ASSERT_EQ(output.size(), 2);
    EXPECT_EQ(output[0].config_path, "sample.data");
    EXPECT_EQ(output[1].config_path, "sample.empty");
    const auto previous = output;
    auto duplicate = selected;
    duplicate[0].path = "sample/data";
    EXPECT_FALSE(kernel::runtime().describe_config_sources(duplicate, output, error));
    EXPECT_EQ(output, previous);
    auto missing = selected;
    missing[1].path = "sample.absent";
    EXPECT_FALSE(kernel::runtime().describe_config_sources(missing, output, error));
    EXPECT_EQ(output, previous);
    std::vector<ConfigSourceSelection> too_many(129, selected[0]);
    EXPECT_FALSE(kernel::runtime().describe_config_sources(too_many, output, error));
    EXPECT_EQ(output, previous);
}

TEST_F(ScriptConfigSources, BoundsCombinedClosureMetadataBeforePublishingBatch)
{
    auto& rt = kernel::runtime();
    std::string imports;
    for (size_t i = 0; i < 64; ++i) {
        auto name = "dependency.source_" + std::to_string(i);
        name.resize(224, 'x');
        auto* script = rt.load_module_from_source(name, "\n");
        ASSERT_NE(script, nullptr);
        ASSERT_NE(rt.get_or_compile_module(script), nullptr);
        imports += "import " + name + " as D" + std::to_string(i) + ";\n";
    }
    write("sample/types.smalls", imports + "type Entry { [[index]] id: int; charge: int; };\n");
    std::vector<std::string> paths;
    for (size_t i = 0; i < 64; ++i) {
        paths.push_back("sample.empty" + std::to_string(i));
        ASSERT_EQ(load(paths.back()).storage, ValueStorage::heap);
    }
    std::vector<ConfigSourceSelection> selected;
    for (const auto& path : paths) {
        selected.push_back({path, entry_type});
    }
    ASSERT_TRUE(rt.describe_config_sources(std::span{selected}.first(1), output, error)) << error;
    const auto previous = output;
    EXPECT_FALSE(rt.describe_config_sources(selected, output, error));
    EXPECT_NE(error.find("1 MiB"), std::string::npos) << error;
    EXPECT_EQ(output, previous);
}

TEST_F(ScriptConfigSources, SharesInspectionWithStructuredConfigsWithoutMixingInputs)
{
    write("tables/sample_rows.2da", "2DA V2.0\n\nVALUE\n0 27\n");
    auto& resources = kernel::resman();
    resources.unfreeze();
    ASSERT_TRUE(resources.add_base_container(directory, "tables"));
    resources.build_registry();
    const auto scripted = load();
    ASSERT_EQ(scripted.storage, ValueStorage::heap);
    DataSpec spec;
    Vector<DataDiagnostic> diagnostics;
    ASSERT_TRUE(parse_data_spec(R"({
        "source":{"kind":"twoda", "resource":"sample_rows"},
        "output":{"config_path":"sample.structured", "entry_type":"sample.types.Entry",
            "fields":[{"target":"id", "value":{"kind":"row_index"}},
                {"target":"charge", "value":{"kind":"column", "column":"VALUE", "type":"int"}}]}
    })",
        "fixture", spec, diagnostics));
    auto& rt = kernel::runtime();
    ASSERT_TRUE(rt.register_data_spec(std::move(spec), error)) << error;
    const auto structured = rt.load_config_array_value("sample.structured", entry_type);
    ASSERT_EQ(structured.storage, ValueStorage::heap);
    EXPECT_EQ(charge(structured, 0), 27);
    EXPECT_EQ(charge(scripted, 5), 11);
    const std::array<ConfigSourceSelection, 2> selected{{{"sample.structured", entry_type}, {"sample.data", entry_type}}};
    ASSERT_TRUE(rt.describe_config_sources(selected, output, error)) << error;
    ASSERT_EQ(output.size(), 2);
    EXPECT_EQ(output[0].kind, ConfigSourceKind::script);
    EXPECT_EQ(output[0].entries.size(), 3);
    EXPECT_TRUE(output[0].resources.empty());
    EXPECT_EQ(output[1].kind, ConfigSourceKind::structured);
    EXPECT_EQ(output[1].resources.size(), 2);
    EXPECT_TRUE(output[1].scripts.scripts.empty());
    EXPECT_TRUE(output[1].entries.empty());
}

TEST_F(ScriptConfigSources, RejectsRegistryChangesClearAndEviction)
{
    ASSERT_EQ(load().storage, ValueStorage::heap);
    ASSERT_TRUE(inspect()) << error;
    const auto previous = output;
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("stale resource generation"), std::string::npos);
    EXPECT_EQ(output, previous);
    write("extra/placeholder.smalls", "\n");
    kernel::runtime().add_module_path(directory / "extra");
    ASSERT_EQ(load().storage, ValueStorage::heap);
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("fresh Runtime after cache clear"), std::string::npos);
    EXPECT_EQ(output, previous);
    start();
    ASSERT_EQ(load().storage, ValueStorage::heap);
    ASSERT_TRUE(inspect()) << error;
    const auto current = output;
    ASSERT_TRUE(kernel::runtime().evict_module("__config.sample.data.c"));
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("fresh Runtime after module eviction"), std::string::npos);
    EXPECT_EQ(output, current);
}

TEST_F(ScriptConfigSources, RestoresPreludeAndSurvivesSourceCompactionAndShutdown)
{
    prepare();
    auto& rt = kernel::runtime();
    auto* outside = rt.load_module_from_source("outside", "type External {};");
    ASSERT_NE(outside, nullptr);
    ASSERT_NE(rt.get_or_compile_module(outside), nullptr);
    rt.set_user_prelude("outside");
    rt.set_diagnostic_config({DebugLevel::none});
    ASSERT_EQ(load().storage, ValueStorage::heap);
    EXPECT_EQ(rt.user_prelude(), outside);
    EXPECT_TRUE(rt.get_module("__config.sample.data.c")->text().empty());
    EXPECT_TRUE(rt.get_module("__config.sample.data.c")->ast_discarded());
    ASSERT_TRUE(inspect()) << error;
    const auto previous = output;
    rt.get_module("__config.sample.data.c")->discard_source();
    rt.get_module("sample.leaf")->discard_source();
    ASSERT_TRUE(inspect()) << error;
    EXPECT_EQ(output, previous);
    kernel::services().shutdown();
    EXPECT_EQ(output, previous);
    EXPECT_EQ(output[0].config_path, "sample.data");
}

} // namespace
