#include "../tools/client/object_edits.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <limits>

namespace {
using namespace nw;
using namespace nw::toolset;

TEST(LocalDataJson, RetainedStorageCountsCapacityWithoutChangingValues)
{
    LocalData locals;
    const auto empty = locals.retained_bytes();
    const String name(256, 'n');
    const String value(4096, 'v');
    locals.set_int(name, 7);
    locals.set_string(name, value);
    const auto before = locals.to_json(SerializationProfile::instance);
    const auto populated = locals.retained_bytes();
    EXPECT_GT(populated, empty);
    EXPECT_GE(populated, name.size() + value.size() + 2);
    EXPECT_EQ(locals.retained_bytes(), populated);
    EXPECT_EQ(locals.to_json(SerializationProfile::instance), before);

    // The integer keeps the row alive after clearing its string slot.
    locals.delete_string(name);
    EXPECT_EQ(locals.size(), 1);
    EXPECT_EQ(locals.get_int(name), 7);
    const auto& row = *locals.begin();
    EXPECT_GE(locals.retained_bytes(), row.first.capacity() + row.second.string.capacity() + 2);
    EXPECT_LE(locals.retained_bytes(), populated);
    locals.delete_int(name);
    EXPECT_EQ(locals.size(), 0);
    EXPECT_LT(locals.retained_bytes(), populated);
}

TEST(LocalDataJson, PreservesEveryTypeSharingAName)
{
    const nlohmann::json source = {
        {"shared", {{"integer", INT32_MIN}, {"float", 1.25f}, {"string", "café"}, {"object", 42u}, {"location", {{"area", 7u}, {"position", {1.0f, 2.0f, 3.0f}}, {"orientation", {0.0f, 1.0f, 0.0f}}}}}},
        {"other", {{"integer", INT32_MAX}}}};
    LocalData locals;
    ASSERT_TRUE(locals.from_json(source));
    EXPECT_EQ(locals.to_json(SerializationProfile::instance), source);

    LocalData restored;
    ASSERT_TRUE(restored.from_json(locals.to_json(SerializationProfile::instance)));
    EXPECT_EQ(restored.to_json(SerializationProfile::instance), source);

    auto blueprint = source;
    blueprint["shared"].erase("object");
    blueprint["shared"].erase("location");
    EXPECT_EQ(locals.to_json(SerializationProfile::blueprint), blueprint);

    // Removing one slot must not discard sibling types under the same name.
    restored.delete_float("shared");
    auto removed = source;
    removed["shared"].erase("float");
    EXPECT_EQ(restored.to_json(SerializationProfile::instance), removed);
}

TEST(LocalDataJson, PreparesTypedSlotsAtomicallyAgainstOriginalValues)
{
    LocalData source;
    source.set_int("shared", 7);
    source.set_string("shared", "keep");
    source.set_object("shared", static_cast<ObjectID>(42));
    source.set_location("shared", {});
    const auto original = source.to_json(SerializationProfile::instance);
    std::array<ScalarVariableAssignment, 2> rows;
    rows[0] = {{"shared", ScalarVariableType::integer, 7}, {"shared", ScalarVariableType::integer}, true, false};
    rows[1] = {{"renamed", ScalarVariableType::floating}, {"renamed", ScalarVariableType::floating, 0, 2.5f}, false, true};
    LocalData output;
    output.set_string("sentinel", "unchanged");
    const auto sentinel = output.to_json(SerializationProfile::instance);
    std::string error;
    rows[1].expected_present = true;
    EXPECT_FALSE(prepare_scalar_variable_assignments(source, rows, output, error));
    EXPECT_EQ(output.to_json(SerializationProfile::instance), sentinel);
    EXPECT_NE(error.find("renamed"), std::string::npos);
    rows[1].expected_present = false;
    ASSERT_TRUE(prepare_scalar_variable_assignments(source, rows, output, error)) << error;
    auto expected = original;
    expected["shared"].erase("integer");
    expected["renamed"] = {{"float", 2.5f}};
    EXPECT_EQ(output.to_json(SerializationProfile::instance), expected);
    EXPECT_EQ(source.to_json(SerializationProfile::instance), original);
    std::reverse(rows.begin(), rows.end());
    ASSERT_TRUE(prepare_scalar_variable_assignments(source, rows, source, error)) << error;
    EXPECT_EQ(source.to_json(SerializationProfile::instance), expected);
    for (auto& row : rows) {
        std::swap(row.expected, row.desired);
        std::swap(row.expected_present, row.desired_present);
    }
    ASSERT_TRUE(prepare_scalar_variable_assignments(source, rows, source, error)) << error;
    EXPECT_EQ(source.to_json(SerializationProfile::instance), original);
    std::swap(rows[0].expected, rows[0].desired);
    std::swap(rows[0].expected_present, rows[0].desired_present);
    rows[1] = rows[0];
    EXPECT_FALSE(prepare_scalar_variable_assignments(source, rows, output, error));
    EXPECT_NE(error.find("Repeated"), std::string::npos);
    EXPECT_EQ(output.to_json(SerializationProfile::instance), expected);
}

TEST(LocalDataJson, RejectsInvalidAssignmentValuesWithoutPublishing)
{
    LocalData source, output;
    output.set_int("sentinel", 1);
    const auto sentinel = output.to_json(SerializationProfile::instance);
    const ScalarVariableAssignment valid{{"new", ScalarVariableType::integer},
        {"new", ScalarVariableType::integer, 5}, false, true};
    std::string error;
    auto rejects = [&](const ScalarVariableAssignment& row) {
        EXPECT_FALSE(prepare_scalar_variable_assignments(source, {&row, 1}, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output.to_json(SerializationProfile::instance), sentinel);
    };
    auto row = valid;
    row.desired.name = "different";
    rejects(row);
    row = valid;
    row.expected.integer = 1; // Absent slots cannot carry stale values.
    rejects(row);
    row = valid;
    row.desired.floating = std::numeric_limits<float>::infinity();
    rejects(row);
    row = valid;
    row.desired.string = "inactive";
    rejects(row);
    row = valid;
    row.expected.name = row.desired.name = std::string("bad\0name", 8);
    rejects(row);
    row = valid;
    row.expected.name = row.desired.name = std::string(scalar_variable_text_limit + 1, 'x');
    rejects(row);
    row = valid;
    row.expected.type = row.desired.type = static_cast<ScalarVariableType>(4);
    rejects(row);
    EXPECT_FALSE(prepare_scalar_variable_assignments(source, {}, output, error));
    std::vector<ScalarVariableAssignment> oversized(scalar_variable_page_limit + 1, valid);
    EXPECT_FALSE(prepare_scalar_variable_assignments(source, oversized, output, error));
    EXPECT_EQ(output.to_json(SerializationProfile::instance), sentinel);
}

class ScalarVariablesTest : public ::testing::Test {
protected:
    Module* module = nullptr;
    ObjectHandle owner;
    std::string error;
    void SetUp() override
    {
        module = kernel::objects().make<Module>();
        ASSERT_NE(module, nullptr);
        owner = module->handle();
    }
    void TearDown() override { kernel::objects().destroy(owner); }
    bool capture(ScalarVariablePage& page, uint32_t first = 0, uint32_t count = scalar_variable_page_limit)
    {
        const ScalarVariableSelection selection{owner, first, count};
        return capture_scalar_variables(kernel::objects(), {&selection, 1}, {&page, 1}, error);
    }
};

TEST_F(ScalarVariablesTest, PreparedOwnerBatchesDeferCreationAndConsumeOnce)
{
    auto* item = kernel::objects().make<Item>();
    ASSERT_NE(item, nullptr);
    const auto item_handle = item->handle();
    auto& components = kernel::objects().components();
    const auto count = components.local_data_count();
    ASSERT_EQ(components.find_locals(item_handle), nullptr);
    const ScalarVariableAssignment slot{{"value", ScalarVariableType::integer},
        {"value", ScalarVariableType::integer, 17}, false, true};
    const std::array<ObjectVariableAssignments, 2> rows{{{owner, {&slot, 1}}, {item_handle, {&slot, 1}}}};
    PreparedObjectVariables prepared;
    ASSERT_TRUE(prepare_object_variables(rows, kernel::services().generation(), prepared, error)) << error;
    EXPECT_EQ(components.local_data_count(), count);
    EXPECT_EQ(module->locals.size(), 0u);
    PreparedObjectVariables moved = std::move(prepared);
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(publish_object_variables(std::move(moved)));
    EXPECT_FALSE(publish_object_variables(std::move(moved)));
    EXPECT_EQ(module->locals.get_int("value"), 17);
    ASSERT_NE(components.find_locals(item_handle), nullptr);
    EXPECT_EQ(components.find_locals(item_handle)->get_int("value"), 17);
    kernel::objects().destroy(item_handle);
}

TEST_F(ScalarVariablesTest, CapturesExactTypedSlotsIncludingAbsentDestinations)
{
    module->locals.set_int("shared", 0);
    module->locals.set_string("shared", "");
    module->locals.set_object("reference", owner.id);
    const std::array targets{
        ScalarVariableTarget{owner, "shared", ScalarVariableType::integer},
        ScalarVariableTarget{owner, "shared", ScalarVariableType::floating},
        ScalarVariableTarget{owner, "shared", ScalarVariableType::string},
        ScalarVariableTarget{owner, "reference", ScalarVariableType::integer},
        ScalarVariableTarget{owner, "absent", ScalarVariableType::string}};
    std::array<ScalarVariableAssignment, 5> output;
    ASSERT_TRUE(capture_scalar_variable_assignments(kernel::objects(), targets, output, error)) << error;
    EXPECT_TRUE(output[0].expected_present);
    EXPECT_FALSE(output[1].expected_present);
    EXPECT_TRUE(output[2].expected_present);
    EXPECT_FALSE(output[3].expected_present);
    EXPECT_FALSE(output[4].expected_present);
    for (size_t i = 0; i < output.size(); ++i) {
        EXPECT_EQ(output[i].expected, output[i].desired);
        EXPECT_EQ(output[i].expected.name, targets[i].name);
        EXPECT_EQ(output[i].expected.type, targets[i].type);
        EXPECT_EQ(output[i].expected_present, output[i].desired_present);
    }
    const auto prior = output;
    auto invalid = targets;
    invalid.back() = invalid.front();
    EXPECT_FALSE(capture_scalar_variable_assignments(kernel::objects(), invalid, output, error));
    EXPECT_EQ(output, prior);
    invalid = targets;
    invalid.back().owner.version++;
    EXPECT_FALSE(capture_scalar_variable_assignments(kernel::objects(), invalid, output, error));
    EXPECT_EQ(output, prior);
    module->locals.set_float("shared", std::numeric_limits<float>::quiet_NaN());
    EXPECT_FALSE(capture_scalar_variable_assignments(kernel::objects(), targets, output, error));
    EXPECT_EQ(output, prior);
}

TEST_F(ScalarVariablesTest, StaleOwnerRejectsWholePreparedBatch)
{
    auto* item = kernel::objects().make<Item>();
    ASSERT_NE(item, nullptr);
    const auto item_handle = item->handle();
    const ScalarVariableAssignment slot{{"value", ScalarVariableType::integer},
        {"value", ScalarVariableType::integer, 17}, false, true};
    const std::array<ObjectVariableAssignments, 2> rows{{{owner, {&slot, 1}}, {item_handle, {&slot, 1}}}};
    PreparedObjectVariables prepared;
    ASSERT_TRUE(prepare_object_variables(rows, kernel::services().generation(), prepared, error)) << error;
    kernel::objects().destroy(item_handle);
    EXPECT_FALSE(publish_object_variables(std::move(prepared)));
    EXPECT_EQ(module->locals.size(), 0u);
}

TEST_F(ScalarVariablesTest, MixedFieldsKeepVariablesStagedAfterLateFailure)
{
    auto* item = kernel::objects().make<Item>();
    ASSERT_NE(item, nullptr);
    const auto handle = item->handle();
    auto& runtime = kernel::runtime();
    smalls::PropsetFieldBindings bindings;
    ASSERT_TRUE(runtime.describe_propset_fields({}, bindings, error)) << error;
    const ScalarVariableAssignment slot{{"value", ScalarVariableType::integer},
        {"value", ScalarVariableType::integer, 17}, false, true};
    const ObjectVariableAssignments variables{handle, {&slot, 1}};
    ObjectStringAssignment comment{{handle, ObjectStringSlot::comment}, "", "changed"};
    PreparedObjectFields prepared;
    auto prepare = [&] {
        return prepare_object_fields(runtime, kernel::strings(), kernel::services().generation(),
            bindings, {}, {}, {}, {}, {}, {&comment, 1}, {}, prepared, error, nullptr, {}, {&variables, 1});
    };
    ASSERT_TRUE(prepare()) << error;
    EXPECT_EQ(kernel::objects().components().find_locals(handle), nullptr);
    comment.expected = "stale";
    EXPECT_FALSE(prepare());
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(kernel::objects().components().find_locals(handle), nullptr);
    EXPECT_TRUE(item->comment.empty());
    ASSERT_TRUE(publish_object_fields(runtime, kernel::strings(), std::move(prepared)));
    EXPECT_EQ(item->comment, "changed");
    ASSERT_NE(kernel::objects().components().find_locals(handle), nullptr);
    EXPECT_EQ(kernel::objects().components().find_locals(handle)->get_int("value"), 17);
    kernel::objects().destroy(handle);
}

TEST_F(ScalarVariablesTest, TypedPagesMatchLocalValuesFormattingAndWarnings)
{
    auto& locals = module->locals;
    locals.set_string("z", "café <&>");
    locals.set_int("dup", INT32_MIN);
    locals.set_float("dup", 1.2345678f);
    locals.set_string("dup", "1.5");
    locals.set_string("integer text", "1");
    locals.set_string("overflow text", "2147483648");
    locals.set_string("suffix text", "1.5 suffix");
    locals.set_string("", "");
    locals.set_int("max", INT32_MAX);
    locals.set_object("object only", owner.id);
    locals.set_location("location only", {});
    const auto count = kernel::objects().object_count();
    ObjectVariableSnapshot local;
    snapshot_object_variables(owner, local);
    ScalarVariablePage page;
    ASSERT_TRUE(capture(page)) << error;
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(page.total, 9u);
    ObjectVariablePagePresentation presentation;
    ASSERT_TRUE(build_object_variable_presentations({&page, 1}, {&presentation, 1}, error)) << error;
    EXPECT_EQ(presentation.selection, page.selection);
    EXPECT_EQ(presentation.total, page.total);
    EXPECT_TRUE(presentation.snapshot.read_only);
    ASSERT_EQ(presentation.snapshot.rows.size(), local.rows.size());
    for (size_t i = 0; i < local.rows.size(); ++i) {
        EXPECT_EQ(presentation.snapshot.rows[i].variable, local.rows[i].variable);
        EXPECT_EQ(presentation.snapshot.rows[i].warnings, local.rows[i].warnings);
        EXPECT_EQ(format_object_variable_value(presentation.snapshot.rows[i].variable),
            format_object_variable_value(local.rows[i].variable));
    }

    ASSERT_TRUE(capture(page, 2, 1)) << error;
    ASSERT_EQ(page.rows.size(), 1u);
    EXPECT_EQ(page.rows[0].value.type, ScalarVariableType::floating);
    EXPECT_EQ(page.rows[0].present_types, 7);
    ASSERT_TRUE(build_object_variable_presentations({&page, 1}, {&presentation, 1}, error)) << error;
    EXPECT_EQ(presentation.snapshot.rows[0].warnings, local.rows[2].warnings);
    EXPECT_TRUE(has_object_variable_warning(presentation.snapshot.rows[0].warnings, ObjectVariableWarning::duplicate_name));
    ASSERT_TRUE(capture(page, page.total, 1)) << error;
    EXPECT_TRUE(page.rows.empty());
    EXPECT_EQ(locals.get_string("dup"), "1.5");
}

TEST_F(ScalarVariablesTest, EmptySourcesDoNotAllocateComponentsOrLoadAreas)
{
    module->areas = Vector<Resref>{Resref{"not_loaded"}};
    auto* item = kernel::objects().make<Item>();
    ASSERT_NE(item, nullptr);
    const auto item_owner = item->handle();
    const auto count = kernel::objects().object_count();
    const std::array selections{ScalarVariableSelection{owner}, ScalarVariableSelection{item_owner}};
    std::array<ScalarVariablePage, 2> pages;
    EXPECT_EQ(kernel::objects().components().find_locals(item_owner), nullptr);
    ASSERT_TRUE(capture_scalar_variables(kernel::objects(), selections, pages, error)) << error;
    for (const auto& page : pages) {
        EXPECT_EQ(page.total, 0u);
        EXPECT_TRUE(page.rows.empty());
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().components().find_locals(item_owner), nullptr);
    EXPECT_TRUE(module->areas.is<Vector<Resref>>());
    kernel::objects().destroy(item_owner);
}

TEST_F(ScalarVariablesTest, PagesOwnValuesAfterSourceDestruction)
{
    module->locals.set_string("name", "original");
    ScalarVariablePage page;
    ASSERT_TRUE(capture(page)) << error;
    module->locals.set_string("name", "changed");
    kernel::objects().destroy(owner);
    module = nullptr;
    ObjectVariablePagePresentation presentation;
    ASSERT_TRUE(build_object_variable_presentations({&page, 1}, {&presentation, 1}, error)) << error;
    EXPECT_EQ(presentation.snapshot.rows[0].variable.string, "original");
    page.rows[0].value.string = "changed again";
    EXPECT_EQ(presentation.snapshot.rows[0].variable.string, "original");
}

TEST_F(ScalarVariablesTest, CaptureRejectsBadSelectionsWithoutPublishingAnyPage)
{
    module->locals.set_int("a", 1);
    ScalarVariablePage good;
    ASSERT_TRUE(capture(good)) << error;
    std::array<ScalarVariablePage, 2> pages{good, good};
    const auto before = pages;
    std::array selections{ScalarVariableSelection{owner}, ScalarVariableSelection{owner, 1, 1}};
    const auto reject = [&](ScalarVariableSelection bad) {
        selections[1] = bad;
        EXPECT_FALSE(capture_scalar_variables(kernel::objects(), selections, pages, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(pages, before);
    };
    auto bad = selections[1];
    ++bad.owner.version;
    reject(bad);
    bad = selections[1];
    bad.owner = owner;
    bad.owner.type = ObjectType::item;
    reject(bad);
    bad.owner = owner;
    bad.owner.id = object_invalid;
    reject(bad);
    reject({owner, 2, 1});
    reject({owner, 0, 0});
    reject({owner, 0, scalar_variable_page_limit + 1});
    reject({owner, UINT32_MAX, 1});
    reject(selections[0]);
    EXPECT_FALSE(capture_scalar_variables(kernel::objects(), selections, {pages.data(), 1}, error));
    EXPECT_EQ(pages, before);
    std::array<ScalarVariableSelection, scalar_variable_batch_limit + 1> too_many;
    std::array<ScalarVariablePage, scalar_variable_batch_limit + 1> too_many_pages;
    EXPECT_FALSE(capture_scalar_variables(kernel::objects(), too_many, too_many_pages, error));
    EXPECT_TRUE(capture_scalar_variables(kernel::objects(), {}, {}, error)) << error;
}

TEST_F(ScalarVariablesTest, InvalidSelectedValuesRejectWhileUnselectedValuesRemainUncopied)
{
    module->locals.set_int("a", 7);
    ScalarVariablePage page;
    ASSERT_TRUE(capture(page)) << error;
    const auto before = page;
    for (const auto& invalid : {std::string(scalar_variable_text_limit + 1, 'x'), std::string{"\xc0\xaf"}, std::string{"x\0y", 3}}) {
        module->locals.set_string("z", invalid);
        ASSERT_TRUE(capture(page, 0, 1)) << error;
        const auto previous = page;
        EXPECT_FALSE(capture(page, 1, 1));
        EXPECT_EQ(page, previous);
    }
    module->locals.delete_string("z");
    module->locals.set_float("z", std::numeric_limits<float>::infinity());
    ASSERT_TRUE(capture(page, 0, 1)) << error;
    const auto previous = page;
    EXPECT_FALSE(capture(page, 1, 1));
    EXPECT_EQ(page, previous);
    module->locals.delete_float("z");
    for (const auto& invalid : {std::string(scalar_variable_text_limit + 1, 'x'), std::string{"\xff"}, std::string{"x\0y", 3}}) {
        module->locals.set_int(invalid, 1);
        EXPECT_FALSE(capture(page));
        EXPECT_EQ(page, previous);
        module->locals.delete_int(invalid);
    }
    ASSERT_TRUE(capture(page)) << error;
    EXPECT_EQ(page, before);
}

TEST_F(ScalarVariablesTest, AggregateStorageLimitAppliesAcrossSelectedValues)
{
    const std::string value(scalar_variable_text_limit, 'x');
    for (int i = 0; i < 65; ++i) {
        module->locals.set_string(std::to_string(i), value);
    }
    ScalarVariablePage page;
    ASSERT_TRUE(capture(page, 0, 1)) << error;
    EXPECT_EQ(page.total, 65u);
    const auto before = page;
    EXPECT_FALSE(capture(page));
    EXPECT_EQ(page, before);
    std::array<ScalarVariableSelection, 16> selections;
    std::array<ScalarVariablePage, 16> pages;
    for (uint32_t i = 0; i < selections.size(); ++i) {
        selections[i] = {owner, i, 4};
    }
    EXPECT_FALSE(capture_scalar_variables(kernel::objects(), selections, pages, error));
    EXPECT_EQ(error, "Scalar variable storage exceeds limit");
    for (const auto& output : pages) {
        EXPECT_TRUE(output.rows.empty());
    }
}

TEST_F(ScalarVariablesTest, ValidatorAndAdapterRejectMalformedBatchesAtomically)
{
    module->locals.set_int("a", 1);
    module->locals.set_string("a", "2");
    ScalarVariablePage good;
    ASSERT_TRUE(capture(good)) << error;
    ObjectVariablePagePresentation presentation;
    ASSERT_TRUE(build_object_variable_presentations({&good, 1}, {&presentation, 1}, error)) << error;
    const auto reject = [&](ScalarVariablePage page) {
        EXPECT_FALSE(validate_scalar_variable_pages({&page, 1}, error));
        EXPECT_FALSE(error.empty());
        EXPECT_FALSE(build_object_variable_presentations({&page, 1}, {&presentation, 1}, error));
        ASSERT_EQ(presentation.snapshot.rows.size(), 2u);
        EXPECT_EQ(presentation.snapshot.rows[0].variable.name, "a");
        EXPECT_EQ(presentation.snapshot.rows[0].variable.integer, 1);
        EXPECT_EQ(presentation.total, good.total);
    };
    auto bad = good;
    bad.rows[0].value.type = static_cast<ScalarVariableType>(4);
    reject(bad);
    for (uint8_t mask : std::array<uint8_t, 3>{0, 2, 8}) {
        bad = good;
        bad.rows[0].present_types = mask;
        reject(bad);
    }
    bad = good;
    bad.rows[1].present_types = 4;
    reject(bad);
    bad = good;
    bad.rows[0].value.string = "inactive";
    reject(bad);
    bad = good;
    bad.rows[1].value.integer = 1;
    reject(bad);
    bad = good;
    bad.rows[0].value.floating = 1;
    reject(bad);
    bad = good;
    bad.rows[1] = bad.rows[0];
    reject(bad);
    bad = good;
    std::swap(bad.rows[0], bad.rows[1]);
    reject(bad);
    bad = good;
    bad.rows.pop_back();
    reject(bad);
    bad = good;
    bad.total = UINT32_MAX;
    reject(bad);
    bad = good;
    bad.rows[0].value.name = "\xff";
    reject(bad);
    bad = good;
    bad.rows.reserve(scalar_variable_bytes_limit / sizeof(ScalarVariableRow) + 1);
    reject(std::move(bad));
    const std::array repeated{good, good};
    EXPECT_FALSE(validate_scalar_variable_pages(repeated, error));
    std::array<ObjectVariablePagePresentation, 2> output{presentation, presentation};
    auto pages = repeated;
    pages[1].selection.first = 1;
    pages[1].rows.erase(pages[1].rows.begin());
    pages[1].rows[0].value.string = "\xff";
    EXPECT_FALSE(build_object_variable_presentations(pages, output, error));
    for (const auto& value : output) {
        EXPECT_EQ(value.selection, presentation.selection);
        ASSERT_EQ(value.snapshot.rows.size(), 2u);
    }
    EXPECT_FALSE(build_object_variable_presentations({&good, 1}, {}, error));
    EXPECT_TRUE(build_object_variable_presentations({}, {}, error)) << error;
}
} // namespace
