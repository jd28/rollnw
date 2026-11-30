#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/text_assignments.hpp>
#include <nw/server/view_subscriptions.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::smalls;

constexpr auto combat = R"(
import core.effects as E;
[[value_type]]
type Attack {
    attack_type: int; attack_result: int; attack_roll: int; attack_bonus: int;
    armor_class: int; nth_attack: int; damage_total: int; critical_multiplier: int;
    critical_threat: int; concealment: int; iteration_penalty: int;
    is_ranged: bool; target_is_creature: bool;
    effects_to_apply: array!(E.Effect); effects_to_remove: array!(E.Effect);
};
fn resolve_attack(_attacker: Creature, _target: object): Attack { var result: Attack; return result; }
fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 1; }
)";
constexpr auto schema_source = R"(
import core.types as T;
[[propset(Creature)]]
type Chronicle {
    inscription: T.TextRef; number: int; other: T.TextRef;
    dynamic: array!(T.TextRef); fixed: T.TextRef[2]; text: string;
};
[[propset]] type Optional { inscription: T.TextRef; };
)";
constexpr auto profile_source = R"(
import text_binding_test.propsets as P;
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)";
constexpr auto text_hook = R"(
import core.replication as R;
fn text_assignments(): array!(R.TextAssignment) {
    return {R.text_assignment("inscription", R.text_propset, "text_binding_test.propsets.Chronicle", "inscription"),
        R.text_assignment("area_title", R.text_area_name)};
}
)";

class TextBindingsTest : public ::testing::Test {
protected:
    std::filesystem::path package = std::filesystem::path{"stdlib"} / "text_binding_test";
    ConfigOptions prior_options;
    ObjectHandle owner{};
    TypeID schema{};
    TextBindings bindings;
    std::string error;

    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        prior_options = kernel::config().options();
        kernel::services().shutdown();
        std::filesystem::create_directories(package / "data_specs");
        std::ofstream{package / "resources.json"} << "[]";
        std::ofstream{package / "package.json"} << R"({"name":"text-binding-test","version":"1.0.0"})";
        std::ofstream{package / "combat.smalls"} << combat;
        std::ofstream{package / "propsets.smalls"} << schema_source;
        std::ofstream{package / "profile.smalls"} << profile_source;
        ConfigOptions options;
        options.profile = "text_binding_test";
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        restart();
    }
    void TearDown() override
    {
        kernel::services().shutdown();
        std::filesystem::remove_all(package);
        kernel::config().initialize(prior_options);
    }
    void restart()
    {
        kernel::services().shutdown();
        ASSERT_NO_THROW(kernel::services().start());
        auto* creature = kernel::objects().make<Creature>();
        ASSERT_NE(creature, nullptr);
        owner = creature->handle();
        schema = kernel::runtime().type_id("text_binding_test.propsets.Chronicle", false);
        ASSERT_NE(schema, invalid_type_id);
    }
    void hook(std::string_view source)
    {
        kernel::services().shutdown();
        std::ofstream{package / "profile.smalls"} << profile_source << source;
    }
    TextAssignmentDefinition text(std::string_view name = "inscription", std::string_view field = "inscription") const
    {
        return {std::string{name}, ObjectTextStorage::propset_text_ref, "text_binding_test.propsets.Chronicle", std::string{field}};
    }
    std::vector<TextAssignmentDefinition> reflected_texts() const
    {
        return {text("text_binding_test.propsets.Chronicle.inscription"),
            text("text_binding_test.propsets.Chronicle.other", "other"),
            {"text_binding_test.propsets.Optional.inscription", ObjectTextStorage::propset_text_ref,
                "text_binding_test.propsets.Optional", "inscription"}};
    }
    void bind(std::span<const TextAssignmentDefinition> declarations, uint64_t generation = 5)
    {
        ASSERT_TRUE(declare_text_assignments(kernel::runtime(), 41, generation, declarations, bindings, error)) << error;
    }
    uint32_t field(std::string_view name) const
    {
        const auto found = std::ranges::find(bindings.fields(), name, &TextFieldDescription::name);
        return found == bindings.fields().end() ? 0 : uint32_t(found - bindings.fields().begin() + 1);
    }
    std::vector<TextFieldDescription> descriptions() const
    {
        return {bindings.fields().begin(), bindings.fields().end()};
    }
};

TEST(TextAssignmentDeclarations, ValidateNamesStorageAndOwnedBudgets)
{
    std::string error;
    TextAssignmentDefinition valid{"title", ObjectTextStorage::object_name, {}, {}};
    EXPECT_TRUE(validate_text_assignments({}, error)) << error;
    ASSERT_TRUE(validate_text_assignments({&valid, 1}, error)) << error;
    std::vector<TextAssignmentDefinition> bad;
    auto changed = valid;
    changed.name.clear();
    bad.push_back(changed);
    changed = valid;
    changed.name.assign(257, 'x');
    bad.push_back(changed);
    changed = valid;
    changed.name = std::string{"a\0b", 3};
    bad.push_back(changed);
    changed = valid;
    changed.name = std::string{"\xc0\xaf", 2};
    bad.push_back(changed);
    changed = valid;
    changed.storage = ObjectTextStorage::none;
    bad.push_back(changed);
    changed = valid;
    changed.storage = static_cast<ObjectTextStorage>(255);
    bad.push_back(changed);
    changed = valid;
    changed.schema = "wrong";
    bad.push_back(changed);
    changed = valid;
    changed.field = "wrong";
    bad.push_back(changed);
    changed = valid;
    changed.storage = ObjectTextStorage::propset_text_ref;
    bad.push_back(changed);
    changed = valid;
    changed.name.reserve(propset_views_bytes_limit);
    bad.push_back(std::move(changed));
    for (const auto& row : bad) {
        EXPECT_FALSE(validate_text_assignments({&row, 1}, error));
        EXPECT_FALSE(error.empty());
    }
    const std::array repeated{valid, valid};
    EXPECT_FALSE(validate_text_assignments(repeated, error));
    std::vector<TextAssignmentDefinition> maximum;
    for (size_t i = 0; i < propset_bindings_fields_limit; ++i) {
        maximum.push_back({"field_" + std::to_string(i), ObjectTextStorage::propset_text_ref, "budget.State", "field_" + std::to_string(i)});
    }
    EXPECT_TRUE(validate_text_assignments(maximum, error)) << error;
    maximum.push_back({"too_many", ObjectTextStorage::object_name, {}, {}});
    EXPECT_FALSE(validate_text_assignments(maximum, error));
}

TEST_F(TextBindingsTest, MissingAndEmptyProfileHooksRetainReflectedTextFields)
{
    std::vector<TextAssignmentDefinition> output{text()};
    ASSERT_TRUE(kernel::runtime().profile_text_assignments(output, error)) << error;
    EXPECT_EQ(output, reflected_texts());
    hook(R"(
import core.replication as R;
fn text_assignments(): array!(R.TextAssignment) { return {}; }
)");
    restart();
    output = {text()};
    ASSERT_TRUE(kernel::runtime().profile_text_assignments(output, error)) << error;
    EXPECT_EQ(output, reflected_texts());
}

TEST_F(TextBindingsTest, HookCopiesSurviveCompactionAndRuntimeReplacement)
{
    hook(text_hook);
    restart();
    std::vector<TextAssignmentDefinition> output;
    ASSERT_TRUE(kernel::runtime().profile_text_assignments(output, error)) << error;
    auto expected = reflected_texts();
    expected.erase(expected.begin()); // Explicit alias replaces this reflected destination.
    expected.insert(expected.begin(), {text(), {"area_title", ObjectTextStorage::area_name, {}, {}}});
    EXPECT_EQ(output, expected);
    auto* script = kernel::runtime().get_module("text_binding_test.profile");
    ASSERT_NE(script, nullptr);
    script->discard_ast();
    script->discard_source();
    kernel::runtime().gc()->collect_full();
    std::vector<TextAssignmentDefinition> again;
    ASSERT_TRUE(kernel::runtime().profile_text_assignments(again, error)) << error;
    EXPECT_EQ(again, expected);
    restart();
    EXPECT_EQ(output, expected);
    EXPECT_EQ(again, expected);
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.CreatureDescriptor", false), invalid_type_id);
}

TEST_F(TextBindingsTest, InvalidHookRowsAndOversizedResultPreserveOutput)
{
    const std::array hooks{R"(
import core.replication as R;
fn text_assignments(): array!(R.TextAssignment) { return {R.text_assignment("bad", -1)}; }
)",
        R"(
import core.replication as R;
fn text_assignments(): array!(R.TextAssignment) { return {R.text_assignment("same", R.text_area_name), R.text_assignment("same", R.text_object_name)}; }
)",
        R"(
import core.replication as R;
import core.array as A;
fn text_assignments(): array!(R.TextAssignment) {
    var result: array!(R.TextAssignment) = {};
    for (var i = 0; i < 4097; i += 1) { A.push(result, R.text_assignment("many", R.text_object_name)); }
    return result;
}
)"};
    const std::vector<TextAssignmentDefinition> before{text()};
    for (auto source : hooks) {
        hook(source);
        restart();
        auto output = before;
        EXPECT_FALSE(kernel::runtime().profile_text_assignments(output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output, before);
    }
}

TEST_F(TextBindingsTest, InvalidHookSignatureRejectsProfileStartup)
{
    hook("\nfn text_assignments(): int { return 1; }\n");
    EXPECT_THROW(kernel::services().start(), std::runtime_error);
}

TEST_F(TextBindingsTest, CanonicalIdsResolveAllGenericStorageWithoutMutation)
{
    const std::array declarations{text(), TextAssignmentDefinition{"object", ObjectTextStorage::object_name, {}, {}},
        TextAssignmentDefinition{"area", ObjectTextStorage::area_name, {}, {}},
        TextAssignmentDefinition{"module", ObjectTextStorage::module_name, {}, {}},
        TextAssignmentDefinition{"description", ObjectTextStorage::module_description, {}, {}}};
    bind(declarations);
    ASSERT_EQ(bindings.fields().size(), 5);
    EXPECT_EQ(bindings.fields()[0].name, "area");
    EXPECT_EQ(bindings.world(), 41);
    EXPECT_EQ(bindings.generation(), 5);
    EXPECT_NE(bindings.runtime_generation(), 0);
    auto* area = kernel::objects().make<Area>();
    auto* module = kernel::objects().make<Module>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(module, nullptr);
    const auto propset = kernel::runtime().find_propset_ref(schema, owner);
    ASSERT_EQ(propset.storage, ValueStorage::propset);
    const auto before = *reinterpret_cast<const PropsetHeader*>(propset.data.propset_ptr);
    const auto objects = kernel::objects().object_count();
    const std::array requests{TextFieldTarget{owner, field("inscription")}, TextFieldTarget{owner, field("object")},
        TextFieldTarget{area->handle(), field("area")}, TextFieldTarget{module->handle(), field("module")},
        TextFieldTarget{module->handle(), field("description")}};
    std::array<ObjectLocStringTarget, requests.size()> output;
    ASSERT_TRUE(resolve_text_targets(kernel::runtime(), bindings, requests, output, error)) << error;
    EXPECT_EQ(output[0].propset_type, schema);
    EXPECT_EQ(output[0].field_index, kernel::runtime().get_struct_def(schema)->field_index("inscription"));
    EXPECT_EQ(output[1].storage, ObjectTextStorage::object_name);
    EXPECT_EQ(output[2].storage, ObjectTextStorage::area_name);
    EXPECT_EQ(output[3].storage, ObjectTextStorage::module_name);
    EXPECT_EQ(output[4].storage, ObjectTextStorage::module_description);
    for (size_t i = 1; i < output.size(); ++i) {
        EXPECT_EQ(output[i].propset_type, invalid_type_id);
        EXPECT_EQ(output[i].field_index, UINT32_MAX);
    }
    EXPECT_EQ(reinterpret_cast<const PropsetHeader*>(propset.data.propset_ptr)->dirty_bits, before.dirty_bits);
    EXPECT_EQ(reinterpret_cast<const PropsetHeader*>(propset.data.propset_ptr)->flags, before.flags);
    EXPECT_EQ(kernel::objects().object_count(), objects);
}

TEST_F(TextBindingsTest, BadDeclarationsAndNativeAliasesPreserveCompiledTable)
{
    const auto valid = text();
    bind({&valid, 1});
    const auto before = descriptions();
    std::vector<std::vector<TextAssignmentDefinition>> cases;
    cases.push_back({valid, text("alias")});
    cases.push_back({{"one", ObjectTextStorage::object_name, {}, {}}, {"two", ObjectTextStorage::object_name, {}, {}}});
    for (auto field_name : {"number", "dynamic", "fixed", "text", "missing"}) {
        cases.push_back({text("bad", field_name)});
    }
    auto unknown = valid;
    unknown.schema = "missing.Propset";
    cases.push_back({unknown});
    for (const auto& rows : cases) {
        EXPECT_FALSE(declare_text_assignments(kernel::runtime(), 41, 6, rows, bindings, error));
        EXPECT_EQ(descriptions(), before);
        EXPECT_EQ(bindings.generation(), 5);
    }
}

TEST_F(TextBindingsTest, MetadataAdmissionDoesNotReplaceLiveOwnerOrComponentChecks)
{
    const auto optional = kernel::runtime().type_id("text_binding_test.propsets.Optional", false);
    ASSERT_NE(optional, invalid_type_id);
    const std::array declarations{TextAssignmentDefinition{"optional", ObjectTextStorage::propset_text_ref,
                                      "text_binding_test.propsets.Optional", "inscription"},
        TextAssignmentDefinition{"name", ObjectTextStorage::object_name, {}, {}},
        TextAssignmentDefinition{"area", ObjectTextStorage::area_name, {}, {}}};
    bind(declarations);
    auto forged = owner;
    forged.type = ObjectType::item;
    EXPECT_TRUE(valid_text_field_target(bindings, {forged, field("name")}));
    EXPECT_FALSE(valid_text_field_target(bindings, {owner, field("area")}));
    EXPECT_FALSE(valid_text_field_target(bindings, {owner, 0}));
    EXPECT_FALSE(valid_text_field_target(bindings, {owner, UINT32_MAX}));
    ObjectLocStringTarget output{owner, ObjectTextStorage::object_name, {}, UINT32_MAX};
    const auto before = output;
    const std::array requests{TextFieldTarget{forged, field("name")}, TextFieldTarget{owner, field("optional")}};
    for (const auto& request : requests) {
        EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, {&request, 1}, {&output, 1}, error));
        EXPECT_EQ(output, before);
    }
    EXPECT_NE(kernel::runtime().find_propset_ref(optional, owner).storage, ValueStorage::propset);
    ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(optional, owner).storage, ValueStorage::propset);
    ASSERT_TRUE(resolve_text_targets(kernel::runtime(), bindings, {&requests[1], 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.propset_type, optional);
    kernel::objects().destroy(owner);
    EXPECT_TRUE(valid_text_field_target(bindings, requests[1]));
    EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, {&requests[1], 1}, {&output, 1}, error));
}

TEST_F(TextBindingsTest, ResolutionCapsAndLateFailurePreserveEveryOutput)
{
    const TextAssignmentDefinition declaration{"name", ObjectTextStorage::object_name, {}, {}};
    bind({&declaration, 1});
    const ObjectLocStringTarget sentinel{owner, ObjectTextStorage::module_description, {}, UINT32_MAX};
    std::vector<TextFieldTarget> requests(128, TextFieldTarget{owner, 1});
    std::vector<ObjectLocStringTarget> output(128, sentinel);
    ASSERT_TRUE(resolve_text_targets(kernel::runtime(), bindings, requests, output, error)) << error;
    EXPECT_TRUE(std::ranges::all_of(output, [](const auto& row) { return row.storage == ObjectTextStorage::object_name; }));
    requests.back().field = 0;
    output.assign(output.size(), sentinel);
    EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, requests, output, error));
    EXPECT_TRUE(std::ranges::all_of(output, [&](const auto& row) { return row == sentinel; }));
    requests.assign(129, TextFieldTarget{owner, 1});
    output.assign(129, sentinel);
    EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, requests, output, error));
    EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, {}, output, error));
    requests.clear();
    for (size_t i = 0; i < 17; ++i) {
        requests.push_back({kernel::objects().make<Item>()->handle(), 1});
    }
    output.assign(17, sentinel);
    EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, requests, output, error));
    EXPECT_TRUE(std::ranges::all_of(output, [&](const auto& row) { return row == sentinel; }));
}

TEST_F(TextBindingsTest, ChangedLayoutAndRuntimeRejectWithoutPublishingTargets)
{
    const auto declaration = text();
    bind({&declaration, 1});
    const TextFieldTarget request{owner, 1};
    ObjectLocStringTarget output{owner, ObjectTextStorage::object_name, {}, UINT32_MAX};
    const auto before = output;
    auto* definition = kernel::runtime().get_struct_def(schema);
    auto& member = definition->fields[definition->field_index("inscription")];
    const auto saved = member;
    {
        auto restore = scope_exit([&] { member = saved; });
        member.offset = definition->fields[definition->field_index("other")].offset;
        EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, {&request, 1}, {&output, 1}, error));
        member = saved;
        member.type_id = kernel::runtime().int_type();
        EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, {&request, 1}, {&output, 1}, error));
    }
    EXPECT_EQ(output, before);
    restart();
    EXPECT_FALSE(current_text_bindings(kernel::runtime(), bindings, error));
    EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, before);
}

TEST_F(TextBindingsTest, NamesKeepIdsAcrossReorderedNativeFields)
{
    const std::array declarations{text("zeta", "other"), text("alpha")};
    bind(declarations);
    const auto before = descriptions();
    const auto old_index = kernel::runtime().get_struct_def(schema)->field_index("inscription");
    kernel::services().shutdown();
    std::ofstream{package / "propsets.smalls"} << R"(
import core.types as T;
[[propset(Creature)]] type Chronicle { other: T.TextRef; number: int; inscription: T.TextRef; };
)";
    restart();
    bind(declarations, 6);
    EXPECT_EQ(descriptions(), before);
    const TextFieldTarget request{owner, field("alpha")};
    ObjectLocStringTarget output;
    ASSERT_TRUE(resolve_text_targets(kernel::runtime(), bindings, {&request, 1}, {&output, 1}, error)) << error;
    EXPECT_NE(output.field_index, old_index);
    EXPECT_EQ(output.field_index, kernel::runtime().get_struct_def(schema)->field_index("inscription"));
}

TEST_F(TextBindingsTest, RegistrationPublishesBothTablesAtOneGreaterGeneration)
{
    ViewAuthority authority;
    authority.world = 41;
    authority.service_generation = kernel::services().generation();
    const PropsetViewDefinition view{"status", {{"text_binding_test.propsets.Chronicle", "number", PropsetClient::game, 1}}};
    const PropsetAssignmentDefinition primitive{"text_binding_test.propsets.Chronicle", "number"};
    const auto declaration = text();
    ASSERT_TRUE(register_view_information(authority, 5, {&view, 1}, error, {}, {&primitive, 1}, {&declaration, 1})) << error;
    EXPECT_EQ(authority.propset_bindings.manifest().generation, 5);
    EXPECT_EQ(authority.text_bindings.generation(), 5);
    EXPECT_EQ(authority.propset_bindings.runtime_generation(), authority.text_bindings.runtime_generation());
    EXPECT_TRUE(authority.propset_bindings.assignment_allowed(1, 1));
    const auto manifest = authority.propset_bindings.manifest();
    const auto invalid = text("bad", "number");
    EXPECT_FALSE(register_view_information(authority, 6, {&view, 1}, error, {}, {}, {&invalid, 1}));
    EXPECT_EQ(authority.propset_bindings.manifest(), manifest);
    EXPECT_TRUE(authority.propset_bindings.assignment_allowed(1, 1));
    EXPECT_EQ(authority.text_bindings.fields()[0].name, "inscription");
    EXPECT_EQ(authority.text_bindings.generation(), 5);
    EXPECT_FALSE(register_view_information(authority, 5, {&view, 1}, error));
    auto broken_view = view;
    broken_view.fields[0].field = "inscription";
    EXPECT_FALSE(register_view_information(authority, 6, {&broken_view, 1}, error, {}, {}, {&declaration, 1}));
    EXPECT_EQ(authority.text_bindings.generation(), 5);
    ASSERT_TRUE(register_view_information(authority, 6, {&view, 1}, error)) << error;
    EXPECT_TRUE(authority.text_bindings.fields().empty());
    EXPECT_EQ(authority.text_bindings.generation(), 6);
    EXPECT_FALSE(authority.propset_bindings.assignment_allowed(1, 1));
    ASSERT_TRUE(register_view_information(authority, 7, {&view, 1}, error, {}, {}, {&declaration, 1})) << error;
    const PropsetExportField exported{"text_binding_test.propsets.Chronicle", "number", 1};
    ASSERT_TRUE(register_view_propsets(authority, 8, {&exported, 1}, error)) << error;
    EXPECT_TRUE(authority.text_bindings.fields().empty());
    EXPECT_EQ(authority.text_bindings.generation(), authority.propset_bindings.manifest().generation);
}

TEST_F(TextBindingsTest, ProfileDeclaresPlainStringsWithoutLocalizedSelectors)
{
    hook(R"(
import core.replication as R;
fn text_assignments(): array!(R.TextAssignment) {
    return {R.text_assignment("label", R.text_object_name),
        R.text_assignment("identity", R.text_object_tag),
        R.text_assignment("notes", R.text_object_comment)};
}
)");
    restart();
    std::vector<TextAssignmentDefinition> declarations;
    ASSERT_TRUE(kernel::runtime().profile_text_assignments(declarations, error)) << error;
    auto expected = reflected_texts();
    expected.insert(expected.begin(), {{"label", ObjectTextStorage::object_name, {}, {}}, {"identity", ObjectTextStorage::object_tag, {}, {}}, {"notes", ObjectTextStorage::object_comment, {}, {}}});
    ASSERT_EQ(declarations, expected);
    ASSERT_NO_FATAL_FAILURE(bind(declarations));
    const std::array requests{TextFieldTarget{owner, field("notes")}, TextFieldTarget{owner, field("identity")},
        TextFieldTarget{owner, field("notes")}};
    std::array<ObjectStringTarget, 3> output;
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(resolve_string_targets(kernel::runtime(), bindings, requests, output, error)) << error;
    EXPECT_EQ(output[0], (ObjectStringTarget{owner, ObjectStringSlot::comment}));
    EXPECT_EQ(output[1], (ObjectStringTarget{owner, ObjectStringSlot::tag}));
    EXPECT_EQ(output[2], output[0]);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.CreatureDescriptor", false), invalid_type_id);
    std::array<ObjectLocStringTarget, 3> localized;
    const auto before = localized;
    EXPECT_FALSE(resolve_text_targets(kernel::runtime(), bindings, requests, localized, error));
    EXPECT_EQ(localized, before);
    const TextFieldTarget label{owner, field("label")};
    const auto retained = output;
    EXPECT_FALSE(resolve_string_targets(kernel::runtime(), bindings, std::span{&label, 1}, std::span{output}.first(1), error));
    EXPECT_EQ(output, retained);
    ASSERT_TRUE(resolve_text_targets(kernel::runtime(), bindings, std::span{&label, 1}, std::span{localized}.first(1), error)) << error;
    EXPECT_EQ(localized[0].storage, ObjectTextStorage::object_name);
}

TEST_F(TextBindingsTest, PlainStringsRejectAliasesBadMetadataAndStaleOwners)
{
    const std::array declarations{TextAssignmentDefinition{"tag", ObjectTextStorage::object_tag, {}, {}},
        TextAssignmentDefinition{"comment", ObjectTextStorage::object_comment, {}, {}}};
    ASSERT_NO_FATAL_FAILURE(bind(declarations));
    const auto retained = descriptions();
    const std::array aliases{declarations[0], TextAssignmentDefinition{"other_tag", ObjectTextStorage::object_tag, {}, {}}};
    EXPECT_FALSE(declare_text_assignments(kernel::runtime(), 41, 5, aliases, bindings, error));
    EXPECT_EQ(descriptions(), retained);
    auto invalid = declarations;
    invalid[1].schema = "not.allowed";
    EXPECT_FALSE(declare_text_assignments(kernel::runtime(), 41, 5, invalid, bindings, error));
    EXPECT_EQ(descriptions(), retained);
    std::array targets{TextFieldTarget{owner, field("tag")}, TextFieldTarget{owner, 0}};
    std::array<ObjectStringTarget, 2> output;
    const auto before = output;
    EXPECT_FALSE(resolve_string_targets(kernel::runtime(), bindings, targets, output, error));
    EXPECT_EQ(output, before);
    targets[1].field = field("comment");
    EXPECT_FALSE(resolve_string_targets(kernel::runtime(), bindings, targets, std::span{output}.first(1), error));
    kernel::objects().destroy(owner);
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(resolve_string_targets(kernel::runtime(), bindings, targets, output, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_EQ(output, before);
    restart();
    EXPECT_FALSE(resolve_string_targets(kernel::runtime(), bindings, targets, output, error));
    EXPECT_EQ(output, before);
}

TEST_F(TextBindingsTest, PlainStringsEnforceBatchAndOwnerBoundsBeforePublication)
{
    const TextAssignmentDefinition declaration{"comment", ObjectTextStorage::object_comment, {}, {}};
    ASSERT_NO_FATAL_FAILURE(bind(std::span{&declaration, 1}));
    std::vector<TextFieldTarget> targets(129, {owner, field("comment")});
    std::vector<ObjectStringTarget> output(targets.size());
    EXPECT_FALSE(resolve_string_targets(kernel::runtime(), bindings, targets, output, error));
    EXPECT_TRUE(std::ranges::all_of(output, [](const auto& row) { return row == ObjectStringTarget{}; }));
    targets.resize(128);
    output.resize(128);
    ASSERT_TRUE(resolve_string_targets(kernel::runtime(), bindings, targets, output, error)) << error;
    targets.clear();
    for (int i = 0; i < 17; ++i) {
        auto* item = kernel::objects().make<Item>();
        ASSERT_NE(item, nullptr);
        targets.push_back({item->handle(), field("comment")});
    }
    output.assign(17, {});
    EXPECT_FALSE(resolve_string_targets(kernel::runtime(), bindings, targets, output, error));
    EXPECT_TRUE(std::ranges::all_of(output, [](const auto& row) { return row == ObjectStringTarget{}; }));
    targets.resize(16);
    output.resize(16);
    ASSERT_TRUE(resolve_string_targets(kernel::runtime(), bindings, targets, output, error)) << error;
}

} // namespace
