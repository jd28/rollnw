#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/data_sources.hpp>
#include <nw/smalls/data_transform.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/content_receipt.hpp>
#include <nw/util/platform.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>

namespace {
using namespace nw;
using namespace nw::smalls;

DataSpec spec_template()
{
    DataSpec spec;
    spec.source_resource = "prov_rows";
    spec.config_path = "provenance.data.rows";
    spec.entry_type = "provenance.Entry";
    DataFieldSpec id;
    id.target = "id";
    id.value.kind = DataValueKind::row_index;
    DataFieldSpec value;
    value.target = "charge";
    value.value.column = "VALUE";
    spec.fields = {id, value};
    return spec;
}

DataSourceBatch source_template()
{
    DataSourceBatch result;
    result.primary = StaticTwoDA{StringView{"2DA V2.0\n\nLABEL VALUE REF\n0 live 3 prov_ref\n"}};
    result.primary_base = StaticTwoDA{StringView{"2DA V2.0\n\nLABEL VALUE REF\n0 base 7 prov_ref\n"}};
    return result;
}

bool describe(const DataSpec& spec, const DataSourceBatch& sources, DataSourceDescription& output, std::string& error)
{
    const DataSourceSelection selection{&spec, &sources};
    return describe_data_sources(std::span{&selection, 1}, std::span{&output, 1}, error);
}

const DataResourceReceipt* resource(const DataSourceDescription& description, StringView name,
    DataSourceLayer layer, StringView column = {})
{
    const auto found = std::ranges::find_if(description.resources, [&](const auto& row) {
        return row.resource == name && row.layer == layer && row.reference_column == column;
    });
    return found == description.resources.end() ? nullptr : &*found;
}

TEST(ContentReceipts, BatchMatchesSingleAndPreservesOutputOnSizeMismatch)
{
    const std::array<StringView, 3> input{"", "abc", StringView{"a\0b", 3}};
    std::array<ContentReceipt, 3> output;
    ASSERT_TRUE(content_receipts(input, output));
    for (size_t i = 0; i < input.size(); ++i) {
        EXPECT_EQ(output[i], content_receipt(input[i]));
        EXPECT_EQ(output[i].bytes, input[i].size());
    }
    EXPECT_NE(output[1], output[2]);
    const auto previous = output;
    EXPECT_FALSE(content_receipts(input, std::span{output}.first(2)));
    EXPECT_EQ(output, previous);
}

TEST(SmallsDataSources, DescribesEffectiveSpecAndAlreadyLoadedBytes)
{
    auto spec = spec_template();
    auto sources = source_template();
    DataSourceDescription first, second;
    std::string error;
    ASSERT_TRUE(describe(spec, sources, first, error)) << error;
    EXPECT_EQ(first.config_path, spec.config_path);
    ASSERT_EQ(first.resources.size(), 2);
    EXPECT_TRUE(first.resources[0].valid);
    EXPECT_NE(first.resources[0].source, first.resources[1].source);
    spec.source_path = "/a/different/diagnostic/location.json";
    ASSERT_TRUE(describe(spec, sources, second, error)) << error;
    EXPECT_EQ(first, second);

    sources.primary = StaticTwoDA{StringView{"2DA V2.0\n\nLABEL VALUE REF\n0 live 4 prov_ref\n"}};
    ASSERT_TRUE(describe(spec, sources, second, error)) << error;
    EXPECT_EQ(first.specification, second.specification);
    EXPECT_NE(first.resources, second.resources);
    sources.primary_base = StaticTwoDA{};
    ASSERT_TRUE(describe(spec, sources, second, error)) << error;
    const auto* base = resource(second, "prov_rows", DataSourceLayer::base);
    ASSERT_NE(base, nullptr);
    EXPECT_FALSE(base->valid);
    EXPECT_EQ(base->source.bytes, 0);
    sources.primary_base = StaticTwoDA{StringView{"invalid input"}};
    ASSERT_TRUE(describe(spec, sources, second, error)) << error;
    base = resource(second, "prov_rows", DataSourceLayer::base);
    EXPECT_FALSE(base->valid);
    EXPECT_GT(base->source.bytes, 0);
}

TEST(SmallsDataSources, SpecReceiptCoversEveryInterpretationMember)
{
    auto original = spec_template();
    original.field_groups.push_back({"nested", DataOwner::smalls, "provenance.Nested", {original.fields.back()}});
    auto sources = source_template();
    DataSourceDescription baseline, changed;
    std::string error;
    ASSERT_TRUE(describe(original, sources, baseline, error)) << error;
    const std::vector<std::function<void(DataSpec&)>> mutations{
        [](auto& s) { s.source_kind = DataSourceKind::twoda_references; },
        [](auto& s) { s.source_resource = "other"; },
        [](auto& s) { s.source_reference_column = "REF"; },
        [](auto& s) { s.valid_column = "LABEL"; },
        [](auto& s) { s.valid_positive_int_column = "VALUE"; },
        [](auto& s) { s.invalid_row_policy = DataErrorPolicy::reject; },
        [](auto& s) { s.config_path = "other.data.rows"; },
        [](auto& s) { s.entry_type = "other.Entry"; },
        [](auto& s) { s.snapshot_filename_column = "LABEL"; },
        [](auto& s) { s.snapshot_filename_is_strref = true; },
        [](auto& s) { std::swap(s.fields[0], s.fields[1]); },
        [](auto& s) { s.fields[1].target = "another"; },
        [](auto& s) { s.fields[1].value.kind = DataValueKind::constant; },
        [](auto& s) { s.fields[1].value.type = DataValueType::floating; },
        [](auto& s) { s.fields[1].value.column = "OTHER"; },
        [](auto& s) { s.fields[1].value.columns = {"ONE", "TWO"}; },
        [](auto& s) { s.fields[1].value.enum_values = {{"A", 2}}; },
        [](auto& s) { s.fields[1].value.reference_column = "REF"; },
        [](auto& s) { s.fields[1].value.column_prefix = "PREFIX"; },
        [](auto& s) { s.fields[1].value.limit_column = "LIMIT"; },
        [](auto& s) { s.fields[1].value.column_count = 3; },
        [](auto& s) { s.fields[1].value.array_size = 3; },
        [](auto& s) { s.fields[1].value.element_value_field = "value"; },
        [](auto& s) { s.fields[1].value.element_type = "other.Type"; },
        [](auto& s) { s.fields[1].value.element_constant_fields = {{"kind", 3}}; },
        [](auto& s) { s.fields[1].value.warn_on_bool_coerce = false; },
        [](auto& s) { s.fields[1].value.on_missing = DataErrorPolicy::default_value; },
        [](auto& s) { s.fields[1].value.default_value = int32_t{9}; },
        [](auto& s) { s.field_groups[0].target = "another"; },
        [](auto& s) { s.field_groups[0].owner = DataOwner::native; },
        [](auto& s) { s.field_groups[0].type = "other.Group"; },
        [](auto& s) { s.field_groups[0].fields[0].value.column = "OTHER"; },
    };
    for (size_t i = 0; i < mutations.size(); ++i) {
        SCOPED_TRACE(i);
        auto spec = original;
        mutations[i](spec);
        ASSERT_TRUE(describe(spec, sources, changed, error)) << error;
        EXPECT_NE(changed.specification, baseline.specification);
    }
}

TEST(SmallsDataSources, ParsedSpecFormattingAndDiagnosticPathsDoNotChangeMeaning)
{
    const auto json = nlohmann::json::parse(R"({
        "source": {"kind":"twoda", "resource":"prov_rows"},
        "output": {"config_path":"provenance.data.rows", "entry_type":"provenance.Entry",
            "fields": [{"target":"id", "value":{"kind":"row_index"}},
                {"target":"charge", "value":{"kind":"column", "column":"VALUE", "type":"int"}}]}
    })");
    DataSpec compact, pretty;
    Vector<DataDiagnostic> diagnostics;
    ASSERT_TRUE(parse_data_spec(json.dump(), "one/spec.json", compact, diagnostics));
    ASSERT_TRUE(parse_data_spec(json.dump(4), "two/another.json", pretty, diagnostics));
    auto sources = source_template();
    DataSourceDescription first, second;
    std::string error;
    ASSERT_TRUE(describe(compact, sources, first, error)) << error;
    ASSERT_TRUE(describe(pretty, sources, second, error)) << error;
    EXPECT_EQ(first, second);
}

TEST(SmallsDataSources, SpecReceiptsPreserveScalarTypesAndFloatBits)
{
    auto spec = spec_template();
    auto sources = source_template();
    DataSourceDescription description;
    std::string error;
    std::vector<ContentReceipt> receipts;
    for (const auto& value : std::vector<DataScalar>{std::monostate{}, int32_t{0}, 0.0f, -0.0f, false, String{"0"}, Resref{"0"}}) {
        spec.fields[1].value.default_value = value;
        ASSERT_TRUE(describe(spec, sources, description, error)) << error;
        EXPECT_EQ(std::ranges::find(receipts, description.specification), receipts.end());
        receipts.push_back(description.specification);
    }
    const auto previous = description;
    spec.fields[1].value.default_value = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(describe(spec, sources, description, error));
    EXPECT_NE(error.find("Nonfinite"), std::string::npos);
    EXPECT_EQ(description, previous);
}

TEST(SmallsDataSources, StaticSpecsRejectRuntimeObjectTags)
{
    auto spec = spec_template();
    const auto source = source_template();
    DataSourceDescription output;
    std::string error;
    ASSERT_TRUE(describe(spec, source, output, error)) << error;
    const auto saved = output;
    spec.fields[1].value.type = DataValueType::object;
    EXPECT_FALSE(describe(spec, source, output, error));
    EXPECT_EQ(output, saved);
    EXPECT_NE(error.find("interpretation tag"), error.npos) << error;
}

TEST(SmallsDataSources, AtomicFailuresAndStructuralLimits)
{
    auto spec = spec_template();
    auto sources = source_template();
    std::array<DataSourceDescription, 2> output;
    const std::array<DataSourceSelection, 2> selected{{{&spec, &sources}, {&spec, &sources}}};
    std::string error;
    ASSERT_TRUE(describe_data_sources(selected, output, error)) << error;
    const auto previous = output;
    EXPECT_FALSE(describe_data_sources(selected, std::span{output}.first(1), error));
    auto broken = selected;
    broken[1].sources = nullptr;
    EXPECT_FALSE(describe_data_sources(broken, output, error));
    EXPECT_NE(error.find("config 1"), std::string::npos);
    EXPECT_EQ(output, previous);
    std::vector<DataSourceSelection> too_many(129, selected[0]);
    std::vector<DataSourceDescription> destinations(129);
    EXPECT_FALSE(describe_data_sources(too_many, destinations, error));
    EXPECT_NE(error.find("128"), std::string::npos);
    spec.field_groups.resize(4097);
    EXPECT_FALSE(describe(spec, sources, output[0], error));
    EXPECT_NE(error.find("4096"), std::string::npos);
    EXPECT_EQ(output, previous);
    spec = spec_template();
    spec.source_resource.assign(1024 * 1024, 'a');
    EXPECT_FALSE(describe(spec, sources, output[0], error));
    EXPECT_LT(error.size(), 4096);
    spec = spec_template();
    spec.fields[1].value.default_value = String(1024 * 1024, 'a');
    EXPECT_FALSE(describe(spec, sources, output[0], error));
    EXPECT_NE(error.find("1 MiB"), std::string::npos);
    EXPECT_EQ(output, previous);
    spec = spec_template();
    spec.fields[1].value.kind = static_cast<DataValueKind>(255);
    EXPECT_FALSE(describe(spec, sources, output[0], error));
    EXPECT_NE(error.find("charge"), std::string::npos);
    EXPECT_NE(error.find("255"), std::string::npos);
    EXPECT_EQ(output, previous);
    spec = spec_template();
    sources.primary = StaticTwoDA{};
    EXPECT_FALSE(describe(spec, sources, output[0], error));
    EXPECT_NE(error.find("Primary"), std::string::npos);
    EXPECT_EQ(output, previous);
}

TEST(SmallsDataSources, BoundsResourceSlotsOwnedBytesAndDuplicateIdentities)
{
    auto spec = spec_template();
    auto sources = source_template();
    sources.references.emplace_back();
    auto& set = sources.references.back();
    set.column = "REF";
    for (size_t i = 0; i < 2047; ++i) {
        set.resources.push_back({"ref" + std::to_string(i), {}, {}});
    }
    DataSourceDescription output;
    std::string error;
    ASSERT_TRUE(describe(spec, sources, output, error)) << error;
    EXPECT_EQ(output.resources.size(), 4096);
    auto previous = output;
    set.resources.push_back({"too_many", {}, {}});
    EXPECT_FALSE(describe(spec, sources, output, error));
    EXPECT_EQ(output, previous);
    set.resources.pop_back();
    set.resources.back().name = set.resources.front().name;
    EXPECT_FALSE(describe(spec, sources, output, error));
    EXPECT_NE(error.find("Duplicate"), std::string::npos);
    EXPECT_EQ(output, previous);
    set.resources.resize(1700);
    set.column.assign(256, 'c');
    for (size_t i = 0; i < set.resources.size(); ++i) {
        set.resources[i].name = "ref" + std::to_string(i);
        set.resources[i].name.resize(256, 'r');
    }
    EXPECT_FALSE(describe(spec, sources, output, error));
    EXPECT_NE(error.find("1 MiB"), std::string::npos);
    EXPECT_EQ(output, previous);
}

TEST(SmallsDataSources, SourceBytesAreNotLimitedByMetadataBudget)
{
    auto spec = spec_template();
    auto sources = source_template();
    std::string bytes = "2DA V2.0\n\nVALUE\n0 3\n";
    bytes.append(5 * 1024 * 1024, ' ');
    sources.primary = StaticTwoDA{StringView{bytes}};
    ASSERT_TRUE(sources.primary.is_valid());
    DataSourceDescription output;
    std::string error;
    ASSERT_TRUE(describe(spec, sources, output, error)) << error;
    EXPECT_EQ(resource(output, "prov_rows", DataSourceLayer::active)->source.bytes, bytes.size());
}

class StructuredConfigSources : public ::testing::Test {
protected:
    ConfigOptions original;
    const std::filesystem::path directory = nw::create_unique_tmp_path();
    TypeID entry_type = invalid_type_id;
    DataSpec spec = spec_template();
    std::string error;
    std::vector<DataSourceDescription> descriptions;

    void write(StringView relative, StringView bytes)
    {
        const auto path = directory / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream{path, std::ios::binary} << bytes;
    }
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
        auto* module = rt.load_module_from_source("provenance", R"(
type Entry { [[index]] id: int; charge: int; charges: array!(int); };
)");
        ASSERT_NE(module, nullptr);
        ASSERT_EQ(module->errors(), 0);
        ASSERT_NE(rt.get_or_compile_module(module), nullptr);
        entry_type = rt.type_id("provenance.Entry", false);
        ASSERT_NE(entry_type, invalid_type_id);
        write("base/prov_rows.2da", "2DA V2.0\n\nLABEL VALUE REF\n0 base 7 prov_ref\n");
        write("active/prov_rows.2da", "2DA V2.0\n\nLABEL REF\n0 active prov_ref\n");
        write("base/prov_ref.2da", "2DA V2.0\n\nVALUE\n0 41\n");
        write("active/prov_ref.2da", "2DA V2.0\n\nVALUE\n0 52\n");
        auto& resman = kernel::resman();
        resman.unfreeze();
        ASSERT_TRUE(resman.add_base_container(directory, "base"));
        ASSERT_TRUE(resman.add_override_container(directory, "active"));
        resman.build_registry();
    }
    void TearDown() override
    {
        kernel::services().shutdown();
        std::filesystem::remove_all(directory);
        kernel::config().initialize(original);
    }
    Value load()
    {
        if (!kernel::runtime().data_spec(spec.config_path)) {
            EXPECT_TRUE(kernel::runtime().register_data_spec(spec, error)) << error;
        }
        return kernel::runtime().load_config_array_value(spec.config_path, entry_type);
    }
    bool inspect()
    {
        const ConfigSourceSelection selected{spec.config_path, entry_type};
        return kernel::runtime().describe_config_sources(std::span{&selected, 1}, descriptions, error);
    }
    Value first_field(const Value& array, StringView field)
    {
        auto& rt = kernel::runtime();
        auto* values = rt.resolve_array(array);
        if (!values) {
            ADD_FAILURE() << "No array";
            return {};
        }
        Value first;
        if (!values->get_value(0, first, rt)) {
            ADD_FAILURE() << "No first row";
            return {};
        }
        const auto* definition = rt.get_struct_def(entry_type);
        const auto& member = definition->fields[definition->field_index(field)];
        return rt.read_value_field_at_offset(first, member.offset, member.type_id);
    }
};

TEST_F(StructuredConfigSources, UsesRealPrecedenceAndKeepsLoadedInputsAfterFileChanges)
{
    auto array = load();
    ASSERT_EQ(array.storage, ValueStorage::heap);
    EXPECT_EQ(first_field(array, "charge").data.ival, 7); // Active table lacks entire column.
    ASSERT_TRUE(inspect()) << error;
    ASSERT_EQ(descriptions.size(), 1);
    EXPECT_NE(resource(descriptions[0], "prov_rows", DataSourceLayer::active)->source,
        resource(descriptions[0], "prov_rows", DataSourceLayer::base)->source);
    const auto previous = descriptions;
    write("active/prov_rows.2da", "2DA V2.0\n\nLABEL VALUE REF\n0 changed 99 prov_ref\n");
    write("base/prov_rows.2da", "2DA V2.0\n\nLABEL VALUE REF\n0 changed 88 prov_ref\n");
    EXPECT_EQ(load().data.hptr, array.data.hptr);
    EXPECT_EQ(first_field(array, "charge").data.ival, 7);
    ASSERT_TRUE(inspect()) << error;
    EXPECT_EQ(descriptions, previous);
    std::filesystem::remove(directory / "base/prov_rows.2da");
    std::filesystem::remove(directory / "active/prov_rows.2da");
    const auto stats = kernel::runtime().stats();
    const auto allocations = kernel::runtime().heap_.alloc_count();
    ASSERT_TRUE(inspect()) << error;
    EXPECT_EQ(descriptions, previous);
    EXPECT_EQ(kernel::runtime().stats(), stats);
    EXPECT_EQ(kernel::runtime().heap_.alloc_count(), allocations);
}

TEST_F(StructuredConfigSources, TracksReferencedTablesFromTheExistingDiscoveryPath)
{
    spec.source_kind = DataSourceKind::twoda_references;
    spec.source_reference_column = "REF";
    spec.fields[1].target = "charges";
    spec.fields[1].value.kind = DataValueKind::column_array;
    auto array = load();
    ASSERT_EQ(array.storage, ValueStorage::heap);
    const auto charges = first_field(array, "charges");
    auto* values = kernel::runtime().resolve_array(charges);
    ASSERT_NE(values, nullptr);
    Value first;
    ASSERT_TRUE(values->get_value(0, first, kernel::runtime()));
    EXPECT_EQ(first.data.ival, 52);
    ASSERT_TRUE(inspect()) << error;
    ASSERT_NE(resource(descriptions[0], "prov_ref", DataSourceLayer::active, "REF"), nullptr);
    ASSERT_NE(resource(descriptions[0], "prov_ref", DataSourceLayer::base, "REF"), nullptr);
    const auto previous = descriptions;
    write("active/prov_ref.2da", "2DA V2.0\n\nVALUE\n0 99\n");
    ASSERT_TRUE(inspect()) << error;
    EXPECT_EQ(descriptions, previous);
    EXPECT_EQ(load().data.hptr, array.data.hptr);
}

TEST_F(StructuredConfigSources, RejectsMissingSourcesEvenWhenLoaderCachesAnEmptyArray)
{
    spec.source_resource = "absent_provenance_table";
    const auto array = load();
    ASSERT_EQ(array.storage, ValueStorage::heap);
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("materialization failed"), std::string::npos) << error;
    EXPECT_NE(error.find("absent_provenance_table"), std::string::npos);
    EXPECT_TRUE(descriptions.empty());
}

TEST_F(StructuredConfigSources, DistinguishesAValidEmptyTableFromFailedMaterialization)
{
    write("active/prov_rows.2da", "2DA V2.0\n\nVALUE\n");
    const auto array = load();
    ASSERT_EQ(array.storage, ValueStorage::heap);
    ASSERT_NE(kernel::runtime().resolve_array(array), nullptr);
    EXPECT_EQ(kernel::runtime().resolve_array(array)->size(), 0);
    ASSERT_TRUE(inspect()) << error;
    ASSERT_EQ(descriptions.size(), 1);
    const auto* primary = resource(descriptions[0], "prov_rows", DataSourceLayer::active);
    ASSERT_NE(primary, nullptr);
    EXPECT_TRUE(primary->valid);
    EXPECT_GT(primary->source.bytes, 0);
}

TEST_F(StructuredConfigSources, ScriptConfigArraysShareTheBoundedInspectionPath)
{
    auto& rt = kernel::runtime();
    write("scripts/package.json", "{}");
    write("scripts/legacy/one.smalls", "Entry { id = 0, charge = 17 }");
    rt.add_module_path(directory / "scripts");
    auto array = rt.load_config_array_value("scripts.legacy", entry_type);
    ASSERT_EQ(array.storage, ValueStorage::heap);
    EXPECT_EQ(first_field(array, "charge").data.ival, 17);
    const ConfigSourceSelection input{"scripts.legacy", entry_type};
    ASSERT_TRUE(rt.describe_config_sources(std::span{&input, 1}, descriptions, error)) << error;
    ASSERT_EQ(descriptions.size(), 1);
    EXPECT_EQ(descriptions[0].kind, ConfigSourceKind::script);
    EXPECT_TRUE(descriptions[0].resources.empty());
    ASSERT_EQ(descriptions[0].entries.size(), 1);
    EXPECT_EQ(descriptions[0].entries[0].index, 0);
    EXPECT_EQ(descriptions[0].scripts.scripts.at(descriptions[0].entries[0].script).name, "__config.scripts.legacy.one");
}

TEST_F(StructuredConfigSources, RejectsFailedVmWritesAndUnrecordableSpecs)
{
    spec.fields[1].target = "nonexistent";
    EXPECT_NE(load().storage, ValueStorage::heap);
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("not loaded"), std::string::npos);
    spec.config_path = "provenance.data.other";
    spec.fields[1].target = "charge";
    // This diagnostic-only projection field does not change VM row materialization.
    spec.snapshot_filename_column.assign(257, 'a');
    EXPECT_EQ(load().storage, ValueStorage::heap);
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("256"), std::string::npos);
}

TEST_F(StructuredConfigSources, RejectsChangedRegistryWithoutMutatingExistingArray)
{
    const auto array = load();
    ASSERT_TRUE(inspect()) << error;
    const auto previous = descriptions;
    auto& resman = kernel::resman();
    resman.unfreeze();
    resman.build_registry();
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("stale resource generation"), std::string::npos);
    EXPECT_EQ(descriptions, previous);
    EXPECT_EQ(load().data.hptr, array.data.hptr);
    EXPECT_EQ(first_field(array, "charge").data.ival, 7);
}

TEST_F(StructuredConfigSources, RejectsCacheClearEvenAfterReloadingTheSameConfig)
{
    const auto array = load();
    ASSERT_TRUE(inspect()) << error;
    const auto previous = descriptions;
    write("scripts/placeholder.smalls", "\n");
    kernel::runtime().add_module_path(directory / "scripts");
    ASSERT_EQ(load().storage, ValueStorage::heap);
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("fresh Runtime after cache clear"), std::string::npos);
    EXPECT_EQ(descriptions, previous);
    EXPECT_EQ(first_field(array, "charge").data.ival, 7);
}

TEST_F(StructuredConfigSources, RejectsScriptEvictionAndInvalidSelectionBatches)
{
    const auto array = load();
    ASSERT_EQ(array.storage, ValueStorage::heap);
    ASSERT_TRUE(inspect()) << error;
    const auto previous = descriptions;
    auto& rt = kernel::runtime();
    const std::array<ConfigSourceSelection, 2> duplicate{{{spec.config_path, entry_type}, {"provenance/data/rows", entry_type}}};
    EXPECT_FALSE(rt.describe_config_sources(duplicate, descriptions, error));
    EXPECT_NE(error.find("Duplicate"), std::string::npos);
    EXPECT_EQ(descriptions, previous);
    auto missing = duplicate;
    missing[1].path = "provenance.unloaded";
    const auto stats = rt.stats();
    EXPECT_FALSE(rt.describe_config_sources(missing, descriptions, error));
    EXPECT_EQ(rt.stats(), stats);
    EXPECT_EQ(descriptions, previous);
    std::vector<ConfigSourceSelection> many(129, duplicate[0]);
    EXPECT_FALSE(rt.describe_config_sources(many, descriptions, error));
    EXPECT_NE(error.find("128"), std::string::npos);
    EXPECT_EQ(descriptions, previous);
    ASSERT_TRUE(rt.evict_module("provenance"));
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("fresh Runtime after module eviction"), std::string::npos);
    EXPECT_EQ(descriptions, previous);
}

TEST(DataSourcesProfiles, CapturesInstalledStructuredConfigInputs)
{
    std::vector<std::filesystem::path> paths;
    for (const auto& entry : std::filesystem::directory_iterator{"stdlib/nwn1/data_specs"}) {
        if (entry.path().extension() == ".json") { paths.push_back(entry.path()); }
    }
    std::ranges::sort(paths);
    Vector<DataSpec> specs;
    Vector<DataDiagnostic> diagnostics;
    ASSERT_TRUE(parse_data_specs(paths, specs, diagnostics));
    auto& rt = kernel::runtime();
    std::vector<ConfigSourceSelection> input;
    for (const auto& spec : specs) {
        SCOPED_TRACE(spec.config_path);
        const auto type = rt.type_id(spec.entry_type, false);
        ASSERT_NE(type, invalid_type_id);
        ASSERT_EQ(rt.load_config_array_value(spec.config_path, type).storage, ValueStorage::heap);
        input.push_back({spec.config_path, type});
    }
    std::vector<DataSourceDescription> output;
    std::string error;
    ASSERT_TRUE(rt.describe_config_sources(input, output, error)) << error;
    EXPECT_EQ(output.size(), specs.size());
    size_t slots = 0, bytes = 0, metadata_bytes = output.size() * sizeof(DataSourceDescription);
    for (const auto& config : output) {
        slots += config.resources.size();
        metadata_bytes += config.config_path.size() + config.entry_type.size()
            + config.resources.size() * sizeof(DataResourceReceipt);
        for (const auto& resource : config.resources) {
            bytes += resource.source.bytes;
            metadata_bytes += resource.resource.size() + resource.reference_column.size();
        }
    }
    RecordProperty("config_count", output.size());
    RecordProperty("resource_slots", slots);
    RecordProperty("input_bytes_with_repeats", bytes);
    RecordProperty("owned_metadata_payload_bytes", metadata_bytes);
}

} // namespace
