#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>

namespace {
using namespace nw;
using namespace nw::smalls;

class SmallsScriptSources : public ::testing::Test {
protected:
    ConfigOptions original;
    const std::filesystem::path directory = nw::create_unique_tmp_path();
    ScriptSources sources;
    std::string error;

    void start()
    {
        kernel::services().shutdown();
        kernel::config().initialize({});
        kernel::services().create(kernel::ServiceMode::language);
        kernel::runtime().add_module_path("stdlib/core");
        kernel::services().start(kernel::ServiceMode::language);
        kernel::runtime().set_diagnostic_config({DebugLevel::full});
    }
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = kernel::config().options();
        start();
        std::filesystem::create_directories(directory);
    }
    void TearDown() override
    {
        kernel::services().shutdown();
        std::filesystem::remove_all(directory);
        kernel::config().initialize(original);
    }
    Script* compile(StringView name, StringView text = "\n")
    {
        auto& rt = kernel::runtime();
        auto* script = rt.load_module_from_source(name, text);
        if (!script || script->errors() || !rt.get_or_compile_module(script)) {
            ADD_FAILURE() << "Failed to compile " << name;
            return nullptr;
        }
        return script;
    }
    bool describe(std::initializer_list<StringView> roots)
    {
        return kernel::runtime().describe_script_sources({roots.begin(), roots.size()}, sources, error);
    }
    const ScriptSourceRow* row(StringView name) const
    {
        const auto found = std::ranges::find(sources.scripts, name, &ScriptSourceRow::name);
        return found == sources.scripts.end() ? nullptr : &*found;
    }
    std::vector<std::string> imports(StringView name) const
    {
        const auto* entry = row(name);
        if (!entry) { return {}; }
        std::vector<std::string> result;
        for (uint32_t i = 0; i < entry->dependency_count; ++i) {
            result.push_back(sources.scripts.at(sources.dependencies.at(entry->first_dependency + i)).name);
        }
        return result;
    }
    void expect_failure(std::initializer_list<StringView> roots, StringView message)
    {
        const auto previous = sources;
        EXPECT_FALSE(describe(roots));
        EXPECT_NE(error.find(message), std::string::npos) << error;
        EXPECT_EQ(sources, previous);
    }
};

TEST_F(SmallsScriptSources, RetainsExactOwnedBytesAcrossAllConstructors)
{
    std::string text = "fn value(): int { return 7; }\n";
    auto* context = kernel::runtime().diagnostic_context();
    Script memory{"host.memory", text, context};
    const auto path = directory / "source.smalls";
    std::ofstream{path, std::ios::binary} << text;
    Script file{path, context};
    Script resource{ResourceData::from_file(path), context};
    EXPECT_EQ(sizeof(ScriptSourceReceipt), 24);
    EXPECT_EQ(memory.source_receipt().bytes, text.size());
    EXPECT_EQ(memory.source_receipt(), file.source_receipt());
    EXPECT_EQ(memory.source_receipt(), resource.source_receipt());
    text[text.find('7')] = '8';
    Script changed{"host.changed", text, context};
    EXPECT_NE(memory.source_receipt(), changed.source_receipt());
    const auto receipt = memory.source_receipt();
    memory.discard_source();
    EXPECT_TRUE(memory.text().empty());
    EXPECT_EQ(memory.source_receipt(), receipt);

    Script empty{"host.empty", "", context};
    Script newline{"host.newline", "\n", context};
    EXPECT_EQ(empty.source_receipt().bytes, 0);
    EXPECT_NE(empty.source_receipt(), newline.source_receipt());
}

TEST_F(SmallsScriptSources, CapturesCanonicalTransitiveImportsAndImplicitPreludes)
{
    ASSERT_NE(compile("host.leaf", "fn value(): int { return 11; }"), nullptr);
    ASSERT_NE(compile("host.left", "from host.leaf import { value };"), nullptr);
    ASSERT_NE(compile("host.right", "import host.leaf as L;"), nullptr);
    ASSERT_NE(compile("host.prelude", "const extra = 3;"), nullptr);
    kernel::runtime().set_user_prelude("host.prelude");
    ASSERT_NE(compile("host.root", "import host.left as L; import host.right as R; fn main(): int { return L.value(); }"), nullptr);
    ASSERT_NE(compile("host.unrelated"), nullptr);
    ASSERT_TRUE(describe({"host/root", "host\\left", "host.root"})) << error;
    EXPECT_EQ(sources.roots.size(), 2);
    ASSERT_NE(row("host.leaf"), nullptr);
    ASSERT_NE(row("core.prelude"), nullptr);
    EXPECT_EQ(row("host.unrelated"), nullptr);
    EXPECT_EQ(imports("host.root"), (std::vector<std::string>{"host.left", "host.right", "core.prelude", "host.prelude"}));
    EXPECT_EQ(imports("host.left").front(), "host.leaf");
    EXPECT_TRUE(std::ranges::is_sorted(sources.scripts, {}, &ScriptSourceRow::name));
    EXPECT_TRUE(std::ranges::is_sorted(sources.roots));
    const auto previous = sources;
    ASSERT_TRUE(describe({"host.left", "host.root"})) << error;
    EXPECT_EQ(sources, previous);
}

TEST_F(SmallsScriptSources, RawStringMeaningAndReceiptsAreIndependentOfGameVersion)
{
    const auto original_version = kernel::config().version();
    const auto restore = create_scope_exit([&] { kernel::config().set_version(original_version); });
    auto& rt = kernel::runtime();
    const StringView text = R"(
fn lower(): string { return r"folder\entry"; }
fn upper(): string { return R"line\ntext"; }
)";
    for (const auto version : {GameVersion::invalid, GameVersion::v1_69,
             GameVersion::vEE, GameVersion::nwn2}) {
        SCOPED_TRACE(static_cast<int>(version));
        kernel::config().set_version(version);
        const auto name = "host.raw_" + std::to_string(static_cast<int>(version));
        auto* script = compile(name, text);
        ASSERT_NE(script, nullptr);
        for (const auto& [function, expected] : {
                 std::pair<StringView, StringView>{"lower", R"(folder\entry)"},
                 {"upper", R"(line\ntext)"}}) {
            auto result = rt.execute_script(script, function);
            ASSERT_TRUE(result.ok()) << result.error_message;
            EXPECT_EQ(rt.get_string_view(result.value.data.hptr), expected);
        }
        ASSERT_TRUE(describe({name})) << error;
        ASSERT_NE(row(name), nullptr);
        EXPECT_EQ(row(name)->source, content_receipt(text));
        const auto previous = sources;
        kernel::config().set_version(GameVersion::vEE);
        ASSERT_TRUE(describe({name})) << error;
        EXPECT_EQ(sources, previous);
    }
}

TEST_F(SmallsScriptSources, CaptureDoesNotAllocateVmValuesCompileOrExecute)
{
    ASSERT_NE(compile("host.counter", R"(
var count: int = 0;
fn next(): int { count += 1; return count; }
)"),
        nullptr);
    auto& rt = kernel::runtime();
    const auto stats = rt.stats();
    const auto allocations = rt.heap_.alloc_count();
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(describe({"host.counter"})) << error;
    }
    EXPECT_EQ(rt.stats(), stats);
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    auto result = rt.execute_script(rt.get_module("host.counter"), "next");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsScriptSources, KeepsReceiptsAndImportsAfterAutomaticCompaction)
{
    auto& rt = kernel::runtime();
    rt.set_diagnostic_config({DebugLevel::none});
    auto* provider = compile("host.provider", "fn value(): int { return 5; }");
    ASSERT_NE(provider, nullptr);
    auto* consumer = compile("host.consumer", "from host.provider import { value }; fn main(): int { return value(); }");
    ASSERT_NE(consumer, nullptr);
    EXPECT_TRUE(provider->text().empty());
    EXPECT_TRUE(provider->ast_discarded());
    EXPECT_TRUE(consumer->text().empty());
    ASSERT_TRUE(describe({"host.consumer"})) << error;
    ASSERT_NE(row("host.provider"), nullptr);
    EXPECT_GT(row("host.provider")->source.bytes, 0);
    EXPECT_EQ(row("host.provider")->source, provider->source_receipt());
    EXPECT_EQ(imports("host.consumer").front(), "host.provider");
    auto result = rt.execute_script(consumer, "main");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 5);
}

TEST_F(SmallsScriptSources, ReportsLoadedSourceDespiteChangedOrRemovedFiles)
{
    const auto path = directory / "disk.smalls";
    const std::string original_text = "fn value(): int { return 1; }";
    std::ofstream{path} << original_text;
    auto& rt = kernel::runtime();
    rt.add_module_path(directory);
    auto* script = rt.load_module("disk");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);
    ASSERT_TRUE(describe({"disk"})) << error;
    const auto previous = sources;
    std::ofstream{path} << "fn value(): int { return 2; }";
    ASSERT_TRUE(describe({"disk"})) << error;
    EXPECT_EQ(sources, previous);
    std::filesystem::remove(path);
    ASSERT_TRUE(describe({"disk"})) << error;
    EXPECT_EQ(sources, previous);
    auto result = rt.execute_script(script, "value");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    start();
    ASSERT_NE(compile("disk", "fn value(): int { return 2; }"), nullptr);
    ASSERT_TRUE(describe({"disk"})) << error;
    EXPECT_NE(sources, previous);
}

TEST_F(SmallsScriptSources, RejectsMissingUncompiledAndFailedModulesAtomically)
{
    ASSERT_NE(compile("host.good"), nullptr);
    ASSERT_TRUE(describe({"host.good"})) << error;
    auto& rt = kernel::runtime();
    // This is a valid module on disk. Capture must not load it on demand.
    std::ofstream{directory / "unloaded.smalls"} << "fn value(): int { return 1; }";
    rt.add_module_path(directory);
    const auto before = rt.stats();
    expect_failure({"host.good", "unloaded"}, "not loaded");
    EXPECT_NE(error.find("root 1"), std::string::npos);
    EXPECT_NE(error.find("unloaded"), std::string::npos);
    EXPECT_EQ(rt.stats(), before);
    auto* pending = rt.load_module_from_source("host.pending", "fn main(): int { return 2; }");
    ASSERT_NE(pending, nullptr);
    ASSERT_EQ(pending->errors(), 0);
    const auto pending_stats = rt.stats();
    expect_failure({"host.pending"}, "no verified compiled module");
    EXPECT_EQ(rt.stats(), pending_stats);
    auto* broken = rt.load_module_from_source("host.broken", "fn main(): int { return missing; }");
    ASSERT_NE(broken, nullptr);
    ASSERT_GT(broken->errors(), 0);
    expect_failure({"host.broken"}, "diagnostics errors");
    auto* native = rt.load_module_from_source("host.unbound", "[[native]] fn missing(); fn main() { missing(); }");
    ASSERT_NE(native, nullptr);
    ASSERT_EQ(rt.get_or_compile_module(native), nullptr);
    expect_failure({"host.unbound"}, "no verified compiled module");
}

TEST_F(SmallsScriptSources, EvictionRejectsProvenanceUntilRuntimeReplacement)
{
    for (int mode = 0; mode < 3; ++mode) {
        SCOPED_TRACE(mode);
        start();
        auto& rt = kernel::runtime();
        ASSERT_NE(compile("host.reload", "fn value(): int { return 1; }"), nullptr);
        ASSERT_TRUE(describe({"host.reload"})) << error;
        EXPECT_FALSE(rt.evict_module("host.absent"));
        ASSERT_TRUE(describe({"host.reload"})) << error;
        switch (mode) {
        case 0:
            ASSERT_TRUE(rt.evict_module("host.reload"));
            break;
        case 1: {
            const std::array<StringView, 1> names{"host.reload"};
            rt.evict_modules(names);
            break;
        }
        case 2:
            rt.clear_user_cache();
            break;
        }
        ASSERT_NE(compile("host.reload", "fn value(): int { return 2; }"), nullptr);
        expect_failure({"host.reload"}, "fresh Runtime after module eviction");
        EXPECT_NE(error.find("host.reload"), std::string::npos);
        expect_failure({}, "fresh Runtime after module eviction");
    }
    start();
    ASSERT_NE(compile("host.reload"), nullptr);
    ASSERT_TRUE(describe({"host.reload"})) << error;
}

TEST_F(SmallsScriptSources, ValidatesNamesRootCountsAndEmptySelections)
{
    const std::string longest(256, 'a');
    ASSERT_NE(compile(longest), nullptr);
    ASSERT_TRUE(describe({longest})) << error;
    expect_failure({""}, "1..256");
    expect_failure({std::string(257, 'a')}, "1..256");
    expect_failure({std::string(1024 * 1024, 'a')}, "1..256");
    EXPECT_LT(error.size(), 2048); // Invalid names must not inflate diagnostics.
    expect_failure({StringView{"abc\0def", 7}}, "without NUL");
    const auto previous = sources;
    std::vector<StringView> roots(script_sources_modules_limit + 1, longest);
    EXPECT_FALSE(kernel::runtime().describe_script_sources(roots, sources, error));
    EXPECT_NE(error.find("4097"), std::string::npos);
    EXPECT_EQ(sources, previous);
    roots.pop_back();
    ASSERT_TRUE(kernel::runtime().describe_script_sources(roots, sources, error)) << error;
    EXPECT_EQ(sources, previous);
    ASSERT_TRUE(describe({})) << error;
    EXPECT_EQ(sources, ScriptSources{});
    EXPECT_TRUE(error.empty());
}

TEST_F(SmallsScriptSources, BoundsUniqueModulesAcrossRootClosures)
{
    ASSERT_NE(compile("host.probe"), nullptr);
    ASSERT_TRUE(describe({"host.probe"})) << error;
    const auto shared_modules = sources.scripts.size() - 1;
    ASSERT_GT(shared_modules, 0);
    std::vector<std::string> names;
    const size_t count = script_sources_modules_limit - shared_modules + 1;
    for (size_t i = 0; i < count; ++i) {
        names.push_back("host.module" + std::to_string(i));
        ASSERT_NE(compile(names.back()), nullptr);
    }
    std::vector<StringView> roots(names.begin(), names.end());
    ASSERT_TRUE(kernel::runtime().describe_script_sources(std::span{roots}.first(count - 1), sources, error)) << error;
    EXPECT_EQ(sources.scripts.size(), script_sources_modules_limit);
    const auto previous = sources;
    EXPECT_FALSE(kernel::runtime().describe_script_sources(roots, sources, error));
    EXPECT_NE(error.find("closure exceeds 4096"), std::string::npos) << error;
    EXPECT_EQ(sources, previous);
}

TEST_F(SmallsScriptSources, BoundsOwnedNamesIndependentlyOfModuleCount)
{
    std::vector<std::string> names;
    for (size_t i = 0; i < 3300; ++i) {
        auto name = "host.module" + std::to_string(i);
        name.resize(256, 'a');
        names.push_back(std::move(name));
        ASSERT_NE(compile(names.back()), nullptr);
    }
    std::vector<StringView> roots(names.begin(), names.end());
    ASSERT_TRUE(kernel::runtime().describe_script_sources(std::span{roots}.first(3000), sources, error)) << error;
    const auto previous = sources;
    EXPECT_FALSE(kernel::runtime().describe_script_sources(roots, sources, error));
    EXPECT_NE(error.find("metadata exceeds 1 MiB"), std::string::npos) << error;
    EXPECT_EQ(sources, previous);
}

TEST_F(SmallsScriptSources, BoundsDependencyEdgesIndependentlyOfModuleCount)
{
    ASSERT_NE(compile("host.leaf"), nullptr);
    std::string text;
    for (size_t i = 0; i < 64; ++i) {
        text += "import host.leaf as alias" + std::to_string(i) + ";\n";
    }
    std::vector<std::string> names;
    for (size_t i = 0; i < 1024; ++i) {
        names.push_back("host.branch" + std::to_string(i));
        ASSERT_NE(compile(names.back(), text), nullptr);
    }
    std::vector<StringView> roots(names.begin(), names.end());
    ASSERT_TRUE(kernel::runtime().describe_script_sources(std::span{roots}.first(1000), sources, error)) << error;
    EXPECT_GE(sources.dependencies.size(), 64000);
    const auto previous = sources;
    EXPECT_FALSE(kernel::runtime().describe_script_sources(roots, sources, error));
    EXPECT_NE(error.find("65536 dependency edges"), std::string::npos) << error;
    EXPECT_EQ(sources, previous);
}

TEST(ScriptSourcesProfiles, CapturesInstalledProfileClosure)
{
    auto& rt = kernel::runtime();
    const std::array<StringView, 1> roots{"nwn1.profile"};
    ScriptSources sources;
    std::string error;
    ASSERT_TRUE(rt.describe_script_sources(roots, sources, error)) << error;
    EXPECT_GT(sources.scripts.size(), 10);
    size_t bytes = 0;
    for (const auto& entry : sources.scripts) {
        bytes += entry.source.bytes;
        EXPECT_LE(entry.first_dependency + entry.dependency_count, sources.dependencies.size());
    }
    RecordProperty("script_count", sources.scripts.size());
    RecordProperty("dependency_count", sources.dependencies.size());
    RecordProperty("source_bytes", bytes);
}

} // namespace
