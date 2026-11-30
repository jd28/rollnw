#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/server/rule_catalogue_cache.hpp>
#include <nw/server/rule_catalogues.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

#include <array>
#include <limits>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::smalls;

constexpr auto script = R"(
import core.array as A;
import core.object as O;
type Key(int);
type Row { key: Key; label: string; weight: float; lanes: int[2]; };
fn rows(): array!(Row) {
    return {Row {key = Key(-7), label = "one", weight = 1.5, lanes = {1, 2}},
        Row {key = Key(42), label = "two", weight = 2.5, lanes = {3, 4}}};
}
fn many(): array!(Row) {
    var result: array!(Row) = {};
    for (var i = 0; i < 300; i += 1) {
        A.push(result, Row {key = Key(i * 3 - 100), label = "entry", weight = 1.0});
    }
    return result;
}
fn empty(): array!(Row) { return {}; }
type References { key: int; target: object; };
fn references(): array!(References) { return {References {key = 7, target = O.invalid}}; }
fn empty_references(): array!(References) { return {}; }

)";

class RuleCatalogueStorage : public ::testing::Test {
protected:
    ConfigOptions original;
    std::unique_ptr<Runtime::ScopedRoots> roots;
    Script* module = nullptr;
    std::string error;
    const std::array<uint32_t, 4> fields{0, 1, 2, 3};

    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = kernel::config().options();
        kernel::services().shutdown();
        kernel::config().initialize({});
        kernel::services().create(kernel::ServiceMode::language);
        kernel::runtime().add_module_path("stdlib/core");
        kernel::services().start(kernel::ServiceMode::language);
        roots = std::make_unique<Runtime::ScopedRoots>(kernel::runtime(), 16);
        module = kernel::runtime().load_module_from_source("test.catalogues", script);
        ASSERT_NE(module, nullptr);
        ASSERT_EQ(module->errors(), 0);
        ASSERT_NE(kernel::runtime().get_or_compile_module(module), nullptr);
    }
    void TearDown() override
    {
        roots.reset();
        kernel::services().shutdown();
        kernel::config().initialize(original);
    }
    Value source(std::string_view function)
    {
        const auto result = kernel::runtime().execute_script(module, function);
        EXPECT_TRUE(result.ok()) << result.error_message;
        roots->add(result.value);
        return result.value;
    }
    void set(const Value& source, size_t index, std::string_view field, const Value& value)
    {
        auto& rt = kernel::runtime();
        const auto* array = rt.resolve_array(source);
        Value row;
        ASSERT_TRUE(array->get_value(index, row, rt));
        const auto* def = rt.get_struct_def(array->element_type());
        ASSERT_TRUE(rt.write_struct_value_field(row, def, def->field_index(field), value));
    }
    RecordPage read(const RuleCatalogues& store, uint32_t catalogue, uint32_t page = 0,
        PropsetClient client = PropsetClient::toolset)
    {
        const RuleCatalogueRequest request{store.world(), store.generation(), catalogue, page};
        RecordPage result;
        EXPECT_TRUE(read_rule_catalogue_pages(store, client, {&catalogue, 1}, {&request, 1}, {&result, 1}, error)) << error;
        return result;
    }
};

TEST_F(RuleCatalogueStorage, RuntimeReferencesAreRejectedEvenInEmptyCatalogues)
{
    const auto good = source("rows");
    const std::array<uint32_t, 2> selected{0, 1};
    const RuleCatalogueExport exported{"choices", 0, selected, PropsetClient::shared};
    RuleCatalogues store;
    auto& rt = kernel::runtime();
    ASSERT_TRUE(freeze_rule_catalogues(rt, 7, 3, {&good, 1}, {&exported, 1}, store, error)) << error;
    const auto saved = read(store, 1);
    for (const auto name : {"references", "empty_references"}) {
        const auto input = source(name);
        EXPECT_FALSE(freeze_rule_catalogues(rt, 7, 4, {&input, 1}, {&exported, 1}, store, error)) << name;
        EXPECT_NE(error.find("runtime object references"), error.npos) << error;
        EXPECT_EQ(store.generation(), 3u);
        EXPECT_EQ(read(store, 1), saved);
    }
}

TEST_F(RuleCatalogueStorage, FreezesSortedLocaleProjectionsAndOutlivesSources)
{
    const std::array sources{source("rows"), source("many")};
    const std::array selected{fields[0], fields[1]};
    const std::array exports{
        RuleCatalogueExport{"zeta", 0, fields, PropsetClient::game},
        RuleCatalogueExport{"choices", 1, selected, PropsetClient::toolset, LanguageID::french},
        RuleCatalogueExport{"choices", 0, selected, PropsetClient::shared, LanguageID::english}};
    auto& rt = kernel::runtime();
    const auto allocations = rt.heap_.alloc_count();
    RuleCatalogues store;
    ASSERT_TRUE(freeze_rule_catalogues(rt, 7, 3, sources, exports, store, error)) << error;
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    ASSERT_EQ(store.catalogues().size(), 3u);
    EXPECT_EQ(store.catalogues()[0].language, LanguageID::english);
    EXPECT_EQ(store.catalogues()[1].language, LanguageID::french);
    EXPECT_EQ(store.catalogues()[2].name, "zeta");
    EXPECT_EQ(store.catalogues()[0].columns[0].element_type, "test.catalogues.Key");
    for (const auto& entry : store.catalogues()) {
        for (const auto& column : entry.columns) {
            EXPECT_EQ(column.offset, 0u);
        }
    }
    const auto before = read(store, 1);
    EXPECT_EQ(before.integers, (std::vector<int32_t>{-7, 42}));
    EXPECT_EQ(read(store, 2, 1).first, 128u);
    const auto last = read(store, 2, 2);
    EXPECT_EQ(last.count, 44u);
    EXPECT_EQ(last.integers.back(), 797);
    set(sources[0], 0, "label", Value::make_string(rt.alloc_string("changed")));
    set(sources[0], 1, "weight", Value::make_float(std::numeric_limits<float>::infinity()));
    EXPECT_EQ(read(store, 1), before);
    auto other_client = read(store, 1, 0, PropsetClient::game);
    other_client.strings[0] = "private client copy";
    EXPECT_EQ(read(store, 1), before);
    roots.reset();
    kernel::services().shutdown();
    EXPECT_EQ(read(store, 1), before);
    EXPECT_EQ(read(store, 2, 2), last);
    EXPECT_GT(store.retained_bytes(), 0u);
    EXPECT_LE(store.retained_bytes(), rule_catalogues_bytes_limit);
}

TEST_F(RuleCatalogueStorage, RejectsInvalidExportsAndDuplicateKeysWithoutReplacingGeneration)
{
    const std::array sources{source("rows"), source("many")};
    RuleCatalogueExport good{"choices", 0, fields};
    RuleCatalogues store;
    auto& rt = kernel::runtime();
    ASSERT_TRUE(freeze_rule_catalogues(rt, 7, 3, sources, {&good, 1}, store, error)) << error;
    const auto original_page = read(store, 1);
    const auto reject = [&](const RuleCatalogueExport& entry) {
        EXPECT_FALSE(freeze_rule_catalogues(rt, 7, 4, sources, {&entry, 1}, store, error));
        EXPECT_FALSE(error.empty());
        EXPECT_NE(error.find("[server/rules]"), error.npos) << error;
        EXPECT_EQ(store.generation(), 3u);
        EXPECT_EQ(read(store, 1), original_page);
    };
    auto invalid = good;
    invalid.name = "";
    reject(invalid);
    const std::string nul{"bad\0name", 8};
    invalid.name = nul;
    reject(invalid);
    for (const auto malformed : {"\xff", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf1\x80\x80"}) {
        invalid.name = malformed;
        EXPECT_FALSE(freeze_rule_catalogues(rt, 7, 4, sources, {&invalid, 1}, store, error));
        EXPECT_NE(error.find("language"), error.npos) << error;
        EXPECT_NE(error.find("UTF-8"), error.npos) << error;
        EXPECT_EQ(store.generation(), 3u);
        EXPECT_EQ(read(store, 1), original_page);
    }
    const std::string long_name(257, 'x');
    invalid.name = long_name;
    reject(invalid);
    invalid = good;
    invalid.source = 2;
    reject(invalid);
    invalid = good;
    invalid.language = static_cast<LanguageID>(99);
    reject(invalid);
    invalid = good;
    invalid.clients = static_cast<PropsetClient>(0);
    reject(invalid);
    invalid.clients = static_cast<PropsetClient>(4);
    reject(invalid);
    invalid = good;
    invalid.fields = {};
    reject(invalid);
    const std::array<uint32_t, 1> floating{2}, fixed{3}, unknown{4};
    invalid.fields = floating;
    reject(invalid);
    invalid.fields = fixed;
    reject(invalid);
    invalid.fields = unknown;
    reject(invalid);
    const std::array duplicate_exports{good, good};
    EXPECT_FALSE(freeze_rule_catalogues(rt, 7, 4, sources, duplicate_exports, store, error));
    // Keys collide across pages, not merely within one page.
    const auto* array = rt.resolve_array(sources[1]);
    Value first;
    ASSERT_TRUE(array->get_value(0, first, rt));
    const auto* def = rt.get_struct_def(array->element_type());
    set(sources[1], 299, "key", rt.read_struct_value_field(first, def, def->field_index("key")));
    invalid = good;
    invalid.source = 1;
    EXPECT_FALSE(freeze_rule_catalogues(rt, 7, 4, sources, {&invalid, 1}, store, error));
    EXPECT_NE(error.find("duplicate -100"), error.npos) << error;
    EXPECT_EQ(read(store, 1), original_page);
}

TEST_F(RuleCatalogueStorage, RequiresExactIdentityAdmissionAudienceAndPageRangesAtomically)
{
    const std::array sources{source("many"), source("empty")};
    const std::array exports{RuleCatalogueExport{"choices", 0, fields, PropsetClient::toolset},
        RuleCatalogueExport{"empty", 1, fields}};
    RuleCatalogues store;
    ASSERT_TRUE(freeze_rule_catalogues(kernel::runtime(), 7, 3, sources, exports, store, error)) << error;
    const std::array<uint32_t, 2> grants{1, 2};
    const std::array good{RuleCatalogueRequest{7, 3, 1, 2}, RuleCatalogueRequest{7, 3, 2, 0}};
    std::array<RecordPage, 2> output;
    ASSERT_TRUE(read_rule_catalogue_pages(store, PropsetClient::toolset, grants, good, output, error)) << error;
    EXPECT_EQ(output[0].count, 44u);
    EXPECT_EQ(output[1].count, 0u);
    EXPECT_EQ(output[1].columns.size(), fields.size());
    const auto saved = output;
    const auto reject = [&](RuleCatalogueRequest request) {
        const std::array batch{good[0], request};
        EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::toolset, grants, batch, output, error));
        EXPECT_EQ(output, saved);
    };
    reject({8, 3, 2, 0});
    reject({7, 2, 2, 0});
    reject({7, 4, 2, 0});
    reject({7, 3, 0, 0});
    reject({7, 3, 3, 0});
    reject({7, 3, 2, 1});
    reject({7, 3, 1, 3});
    reject(good[0]);
    EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::toolset, {grants.data(), 1}, good, output, error));
    EXPECT_EQ(output, saved);
    EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::game, grants, good, output, error));
    EXPECT_EQ(output, saved);
    EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::shared, grants, good, output, error));
    EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::toolset, grants, good, {output.data(), 1}, error));
    for (const std::array<uint32_t, 2> bad : {std::array<uint32_t, 2>{1, 1}, {1, 0}, {1, 3}}) {
        EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::toolset, bad, good, output, error));
        EXPECT_EQ(output, saved);
    }
    EXPECT_TRUE(read_rule_catalogue_pages(store, PropsetClient::game, {}, {}, {}, error)) << error;
}

TEST_F(RuleCatalogueStorage, ReplacementsAdvanceGenerationAndWorldChangesRequireReset)
{
    const std::array sources{source("rows")};
    const RuleCatalogueExport entry{"choices", 0, fields};
    RuleCatalogues store;
    auto& rt = kernel::runtime();
    ASSERT_TRUE(freeze_rule_catalogues(rt, 7, 3, sources, {&entry, 1}, store, error)) << error;
    const auto before = read(store, 1);
    for (const auto [world, generation] : {std::pair{7u, 3u}, {7u, 2u}, {8u, 4u}, {0u, 4u}, {7u, 0u}}) {
        EXPECT_FALSE(freeze_rule_catalogues(rt, world, generation, sources, {&entry, 1}, store, error));
        EXPECT_EQ(read(store, 1), before);
    }
    set(sources[0], 0, "label", Value::make_string(rt.alloc_string("new generation")));
    ASSERT_TRUE(freeze_rule_catalogues(rt, 7, 4, sources, {&entry, 1}, store, error)) << error;
    EXPECT_EQ(read(store, 1).strings[0], "new generation");
    const uint32_t grant = 1;
    const RuleCatalogueRequest stale{7, 3, 1, 0};
    RecordPage output = before;
    EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::toolset, {&grant, 1}, {&stale, 1}, {&output, 1}, error));
    EXPECT_EQ(output, before);
    ASSERT_TRUE(freeze_rule_catalogues(rt, 7, 5, {}, {}, store, error)) << error;
    EXPECT_TRUE(store.catalogues().empty());
    EXPECT_EQ(store.retained_bytes(), 0u);
    std::array<RuleCatalogues, 2> states{std::move(store), {}};
    reset_rule_catalogues(states);
    EXPECT_EQ(states[0].world(), 0u);
    EXPECT_EQ(states[0].generation(), 0u);
    EXPECT_EQ(states[0].retained_bytes(), 0u);
    EXPECT_FALSE(read_rule_catalogue_pages(states[0], PropsetClient::toolset, {}, {}, {}, error));
    ASSERT_TRUE(freeze_rule_catalogues(rt, 8, 1, sources, {&entry, 1}, states[0], error)) << error;
    EXPECT_EQ(read(states[0], 1).strings[0], "new generation");
}

TEST_F(RuleCatalogueStorage, BoundsAggregateReadsAndRetainedGenerationWithoutTruncation)
{
    const std::array sources{source("many")};
    auto& rt = kernel::runtime();
    const auto text = Value::make_string(rt.alloc_string(std::string(5000, 'x')));
    roots->add(text);
    for (size_t i = 0; i < 300; ++i) {
        set(sources[0], i, "label", text);
    }
    std::array<std::string, 16> names;
    std::array<RuleCatalogueExport, 16> exports;
    for (size_t i = 0; i < exports.size(); ++i) {
        names[i] = "catalogue" + std::to_string(i);
        exports[i] = {names[i], 0, fields};
    }
    RuleCatalogues store;
    ASSERT_TRUE(freeze_rule_catalogues(rt, 7, 1, sources, {exports.data(), 8}, store, error)) << error;
    EXPECT_LE(store.retained_bytes(), rule_catalogues_bytes_limit);
    const auto page = read(store, 1);
    EXPECT_EQ(page.strings[127].size(), 5000u);
    const std::array requests{RuleCatalogueRequest{7, 1, 1, 0}, RuleCatalogueRequest{7, 1, 1, 1}};
    const uint32_t admitted = 1;
    std::array<RecordPage, 2> output{page, page};
    const auto saved = output;
    EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::toolset, {&admitted, 1}, requests, output, error));
    EXPECT_NE(error.find("storage limit"), error.npos) << error;
    EXPECT_EQ(output, saved);
    EXPECT_FALSE(freeze_rule_catalogues(rt, 7, 2, sources, exports, store, error));
    EXPECT_NE(error.find("storage limit"), error.npos) << error;
    EXPECT_EQ(store.generation(), 1u);
    EXPECT_EQ(read(store, 1), page);
}

TEST_F(RuleCatalogueStorage, AcceptsSixteenExportsAndPagesAndRejectsSeventeenth)
{
    const auto value = source("rows");
    std::array<Value, 16> sources;
    sources.fill(value);
    std::array<std::string, 17> names;
    std::array<RuleCatalogueExport, 17> exports;
    std::array<RuleCatalogueRequest, 17> requests;
    std::array<RecordPage, 17> output;
    std::array<uint32_t, 17> admitted;
    for (size_t i = 0; i < exports.size(); ++i) {
        names[i] = "catalogue" + std::to_string(i);
        exports[i] = {names[i], uint32_t(i % 16), fields};
        requests[i] = {7, 1, uint32_t(i + 1), 0};
        admitted[i] = uint32_t(i + 1);
    }
    RuleCatalogues store;
    auto& rt = kernel::runtime();
    ASSERT_TRUE(freeze_rule_catalogues(rt, 7, 1, sources, {exports.data(), 16}, store, error)) << error;
    ASSERT_TRUE(read_rule_catalogue_pages(store, PropsetClient::toolset, {admitted.data(), 16},
        {requests.data(), 16}, {output.data(), 16}, error))
        << error;
    EXPECT_FALSE(freeze_rule_catalogues(rt, 7, 2, sources, exports, store, error));
    const std::vector<Value> excessive(17, value);
    EXPECT_FALSE(freeze_rule_catalogues(rt, 7, 2, excessive, {exports.data(), 16}, store, error));
    const auto saved = output;
    EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::toolset, {admitted.data(), 16}, requests, output, error));
    EXPECT_EQ(output, saved);
    EXPECT_FALSE(read_rule_catalogue_pages(store, PropsetClient::toolset, admitted, {requests.data(), 16}, {output.data(), 16}, error));
    EXPECT_EQ(output, saved);
}

TEST_F(RuleCatalogueStorage, LoadedProfileCatalogueMatchesEveryRecordWithoutRepeatedVmAccess)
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
    const std::array selected{def->field_index("id"), def->field_index("name_strref")};
    const RuleCatalogueExport entry{"profile.choices", 0, selected, PropsetClient::toolset};
    RuleCatalogues store;
    const auto allocations = rt.heap_.alloc_count();
    ASSERT_TRUE(freeze_rule_catalogues(rt, 7, 1, {&result.value, 1}, {&entry, 1}, store, error)) << error;
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    RecordProperty("loaded_rows", int(rows->size()));
    RecordProperty("retained_bytes", int(store.retained_bytes()));
    const ViewContext manifest_context{7, 10, 1};
    RuleCatalogueManifestView manifest;
    ASSERT_TRUE(describe_rule_catalogue_manifests({&store, 1}, {&manifest_context, 1}, {&manifest, 1}, error)) << error;
    std::string wire;
    ASSERT_TRUE(encode_rule_catalogue_manifests({&manifest, 1}, {&wire, 1}, error)) << error;
    RecordProperty("manifest_wire_bytes", int(wire.size()));
    std::string_view bytes = wire;
    RuleCatalogueManifestView received_manifest;
    ASSERT_TRUE(decode_rule_catalogue_manifests({&bytes, 1}, {&received_manifest, 1}, error)) << error;
    ViewSnapshot received = received_manifest;
    const ViewTransferKey manifest_key{ViewKind::rule_catalogue_manifest, manifest_context};
    RuleCatalogueCache cache;
    ASSERT_TRUE(install_rule_catalogue_manifests({&manifest_key, 1}, {&received, 1}, {&cache, 1}, error)) << error;
    size_t page_wire_bytes = 0, compressed_frame_bytes = 0;
    for (uint32_t first = 0; first < rows->size(); first += record_snapshot_page_limit) {
        const auto output = read(store, 1, first / record_snapshot_page_limit);
        EXPECT_EQ(rt.heap_.alloc_count(), allocations);
        EXPECT_EQ(output.total, rows->size());
        EXPECT_EQ(output.first, first);
        const uint32_t admitted = 1;
        const RuleCatalogueRequest request{7, 1, 1, first / record_snapshot_page_limit};
        const ViewContext context{7, 11 + request.page, 1};
        RuleCataloguePagesView page;
        ASSERT_TRUE(capture_rule_catalogue_pages(store, PropsetClient::toolset, {&admitted, 1}, {&request, 1}, context, 10, page, error)) << error;
        ASSERT_TRUE(encode_rule_catalogue_pages({&page, 1}, {&wire, 1}, error)) << error;
        page_wire_bytes += wire.size();
        bytes = wire;
        std::string frame, unpacked;
        WorkspaceFrameStatus frame_status;
        ASSERT_TRUE(encode_workspace_frames({&bytes, 1}, {&frame, 1}, {&frame_status, 1}));
        compressed_frame_bytes += frame.size();
        std::string_view frame_bytes = frame;
        ASSERT_TRUE(decode_workspace_frames({&frame_bytes, 1}, {&unpacked, 1}, {&frame_status, 1}));
        ASSERT_EQ(unpacked, wire);
        bytes = unpacked;
        RuleCataloguePagesView decoded_page;
        ASSERT_TRUE(decode_rule_catalogue_pages({&bytes, 1}, {&decoded_page, 1}, error)) << error;
        received = std::move(decoded_page);
        const ViewTransferKey key{ViewKind::rule_catalogue_pages, context};
        ASSERT_TRUE(install_rule_catalogue_pages(key, {&request, 1}, received, cache, error)) << error;
        RecordPage cached;
        ASSERT_TRUE(read_cached_rule_catalogue_pages(cache, {&request, 1}, {&cached, 1}, error)) << error;
        EXPECT_EQ(cached, output);
        for (uint32_t i = 0; i < output.count; ++i) {
            Value expected;
            ASSERT_TRUE(rows->get_value(first + i, expected, rt));
            for (size_t c = 0; c < selected.size(); ++c) {
                EXPECT_EQ(output.integers[output.columns[c].offset + i],
                    rt.read_struct_value_field(expected, def, selected[c]).data.ival);
            }
        }
    }
    EXPECT_TRUE(cache.complete(1));
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    RecordProperty("page_wire_bytes", int(page_wire_bytes));
    RecordProperty("compressed_page_frame_bytes", int(compressed_frame_bytes));
    RecordProperty("receiver_retained_bytes", int(cache.retained_bytes()));
    roots.reset();
    kernel::services().shutdown();
    const RuleCatalogueRequest request{7, 1, 1, 0};
    RecordPage cached;
    ASSERT_TRUE(read_cached_rule_catalogue_pages(cache, {&request, 1}, {&cached, 1}, error)) << error;
    EXPECT_EQ(cached, read(store, 1));
}
} // namespace
