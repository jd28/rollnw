#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/ObjectText.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>

namespace {
using namespace nw;

LocString text(std::string_view value)
{
    LocString result{1000};
    result.add(LanguageID::english, value);
    result.add(LanguageID::french, "");
    result.add(LanguageID::french, "Texte féminin", true);
    return result;
}

ObjectLocalizedTextAssignment localized(ObjectLocStringTarget target, std::string before, std::string after,
    LanguageID language = LanguageID::english, bool feminine = false)
{
    return {target, language, feminine, true, true, std::move(before), std::move(after)};
}

class ObjectTexts : public ::testing::Test {
protected:
    std::vector<ObjectHandle> owned;
    std::string error;
    smalls::TypeID schema;
    smalls::PropsetFieldBindings bindings;

    void SetUp() override
    {
        auto& rt = kernel::runtime();
        auto* script = rt.load_module_from_source("test.object_text", R"(
import core.types as T;
[[value_type]] type Entry { key: int; weight: float; };
[[propset]] type Chronicle { inscription: T.TextRef; number: int; history: array!(int); records: array!(Entry); };
fn initialize(obj: object, value: T.TextRef) {
    var record = get_propset!(Chronicle)(obj);
    record.inscription = value;
}
)");
        ASSERT_NE(script, nullptr);
        // Resolve the type with the existing native path; no profile field names.
        schema = rt.type_id("test.object_text.Chronicle", false);
        ASSERT_NE(schema, smalls::invalid_type_id);
        ASSERT_TRUE(rt.describe_propset_fields({}, bindings, error)) << error;
    }
    void clear()
    {
        for (auto owner : owned) {
            if (kernel::objects().get_object_base(owner)) { kernel::objects().destroy(owner); }
        }
        owned.clear();
    }
    void TearDown() override { clear(); }
    template <typename T>
    T* make()
    {
        auto* result = kernel::objects().make<T>();
        owned.push_back(result->handle());
        return result;
    }
    ObjectLocStringTarget target(ObjectHandle owner)
    {
        const auto* definition = kernel::runtime().get_struct_def(schema);
        return {owner, ObjectTextStorage::propset_text_ref, schema, definition->field_index("inscription")};
    }
    void store(const ObjectLocStringTarget& target, TextRef value)
    {
        auto& rt = kernel::runtime();
        const auto propset = rt.get_or_create_propset_ref(target.propset_type, target.object);
        ASSERT_EQ(propset.storage, smalls::ValueStorage::propset);
        ASSERT_TRUE(rt.write_struct_value_field(propset, rt.get_struct_def(target.propset_type), target.field_index,
            smalls::detail::make_value(&rt, value)));
    }
    ObjectTextResult apply(std::span<ObjectLocStringEdit> edits, bool reverse = false)
    {
        return apply_object_locstrings(kernel::runtime(), edits, reverse, kernel::services().generation());
    }
    bool prepare(std::span<const ObjectLocalizedTextAssignment> localized,
        std::span<const ObjectStrrefAssignment> strrefs, PreparedObjectFields& output,
        const smalls::PropsetSnapshot& expected = {}, const smalls::PropsetSnapshot& desired = {})
    {
        return prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
            bindings, expected, desired, localized, strrefs, output, error);
    }
    bool publish(PreparedObjectFields& prepared)
    {
        return publish_object_fields(kernel::runtime(), kernel::strings(), std::move(prepared));
    }
    TextRef reference(const ObjectLocStringTarget& target)
    {
        auto& rt = kernel::runtime();
        const auto ref = rt.find_propset_ref(target.propset_type, target.object);
        if (ref.storage != smalls::ValueStorage::propset) {
            ADD_FAILURE();
            return {};
        }
        TextRef result;
        const auto offset = rt.get_struct_def(target.propset_type)->fields[target.field_index].offset;
        std::memcpy(&result, ref.data.propset_ptr + sizeof(smalls::PropsetHeader) + offset, sizeof(result));
        return result;
    }
    std::vector<uint8_t> bytes(const ObjectLocStringTarget& target)
    {
        auto& rt = kernel::runtime();
        const auto ref = rt.find_propset_ref(target.propset_type, target.object);
        if (ref.storage != smalls::ValueStorage::propset) {
            ADD_FAILURE();
            return {};
        }
        return {ref.data.propset_ptr, ref.data.propset_ptr + sizeof(smalls::PropsetHeader) + rt.get_struct_def(target.propset_type)->size};
    }
    smalls::PropsetSnapshot number(ObjectHandle owner)
    {
        auto& rt = kernel::runtime();
        const smalls::PropsetFieldRequest field{schema, rt.get_struct_def(schema)->field_index("number")};
        EXPECT_TRUE(rt.describe_propset_fields({&field, 1}, bindings, error)) << error;
        const smalls::PropsetFieldSelection selected{owner, 0};
        smalls::PropsetSnapshot result;
        EXPECT_TRUE(rt.capture_propset_fields(bindings, {&selected, 1}, result, error)) << error;
        return result;
    }
};

TEST_F(ObjectTexts, SelectedCaptureOwnsExactAuthoredValuesWithoutNativeOrCatalogueChanges)
{
    auto* item = make<Item>();
    item->name = text("Direct");
    const auto propset = target(item->handle());
    auto authored = text("Inscription");
    authored.set_strref(0x80000000u);
    const auto ref = kernel::strings().make_text_ref(authored);
    store(propset, ref);
    ASSERT_TRUE(kernel::strings().set_text_override(ref, LanguageID::english, "Runtime only"));
    const auto native = bytes(propset);
    const auto count = kernel::strings().authoring_text_ref_count();
    const auto retained = kernel::strings().authoring_text_bytes();
    const std::array selected{ObjectLocalizedTextSelection{propset, LanguageID::english},
        ObjectLocalizedTextSelection{propset, LanguageID::french},
        ObjectLocalizedTextSelection{propset, LanguageID::german},
        ObjectLocalizedTextSelection{{item->handle(), ObjectTextStorage::object_name}, LanguageID::english}};
    const std::array refs{propset, selected.back().target};
    std::array<ObjectLocalizedTextAssignment, selected.size()> values;
    std::array<ObjectStrrefAssignment, refs.size()> references;
    ASSERT_TRUE(capture_object_text_assignments(kernel::runtime(), kernel::strings(), selected, refs, values, references, error)) << error;
    EXPECT_EQ(values[0], localized(propset, "Inscription", "Inscription"));
    EXPECT_EQ(values[1], localized(propset, "", "", LanguageID::french));
    EXPECT_FALSE(values[2].expected_present);
    EXPECT_FALSE(values[2].desired_present);
    EXPECT_EQ(values[3], localized(selected.back().target, "Direct", "Direct"));
    EXPECT_EQ(references[0], (ObjectStrrefAssignment{propset, 0x80000000u, 0x80000000u}));
    EXPECT_EQ(references[1], (ObjectStrrefAssignment{refs[1], 1000, 1000}));
    EXPECT_EQ(bytes(propset), native);
    EXPECT_EQ(reference(propset), ref);
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count);
    EXPECT_EQ(kernel::strings().authoring_text_bytes(), retained);
    ASSERT_TRUE(kernel::strings().set_text(ref, LanguageID::english, "Later"));
    clear();
    EXPECT_EQ(values[0].expected, "Inscription");
    EXPECT_EQ(values[3].desired, "Direct");
}

TEST_F(ObjectTexts, SelectedCaptureFailuresPreserveBothOutputPartitionsAndCheckNativeLayout)
{
    auto* item = make<Item>();
    item->name = text("Direct");
    const auto propset = target(item->handle());
    store(propset, {});
    const ObjectLocStringTarget name{item->handle(), ObjectTextStorage::object_name};
    std::array<ObjectLocalizedTextAssignment, 2> values{localized(name, "Saved", "Saved"), localized(name, "Other", "Other")};
    std::array references{ObjectStrrefAssignment{name, 7, 8}};
    const auto original_values = values;
    const auto original_refs = references;
    const auto native = bytes(propset);
    for (int mode = 0; mode < 9; ++mode) {
        SCOPED_TRACE(mode);
        std::array selected{ObjectLocalizedTextSelection{name}, ObjectLocalizedTextSelection{propset}};
        if (mode == 0) { selected[1].language = LanguageID::invalid; }
        if (mode == 1) { selected[1].feminine = true; }
        if (mode == 2) { selected[1] = selected[0]; }
        if (mode == 3) { ++selected[1].target.object.version; }
        if (mode == 4) { selected[1].target.object.type = ObjectType::creature; }
        if (mode == 5) { selected[1].target.field_index = UINT32_MAX; }
        if (mode == 6) { selected[1].target.storage = ObjectTextStorage::none; }
        if (mode == 7) {
            selected[1].target = name;
            selected[1].target.propset_type = schema;
        }
        if (mode == 8) {
            selected[1].target = name;
            selected[1].target.storage = ObjectTextStorage::module_name;
        }
        EXPECT_FALSE(capture_object_text_assignments(kernel::runtime(), kernel::strings(), selected, {&name, 1}, values, references, error));
        EXPECT_EQ(values, original_values);
        EXPECT_EQ(references, original_refs);
        EXPECT_EQ(bytes(propset), native);
    }
    auto& rt = kernel::runtime();
    auto* definition = const_cast<smalls::StructDef*>(rt.get_struct_def(schema));
    auto& field = definition->fields[definition->field_index("number")];
    const auto original_type = field.type_id;
    auto restore = scope_exit([&] { field.type_id = original_type; });
    field.type_id = rt.type_id("core.types.TextRef", false);
    const std::array selected{ObjectLocalizedTextSelection{name},
        ObjectLocalizedTextSelection{{item->handle(), ObjectTextStorage::propset_text_ref, schema, definition->field_index("number")}}};
    EXPECT_FALSE(capture_object_text_assignments(rt, kernel::strings(), selected, {&name, 1}, values, references, error));
    EXPECT_EQ(values, original_values);
    EXPECT_EQ(references, original_refs);
    EXPECT_EQ(bytes(propset), native);
}

TEST_F(ObjectTexts, SelectedCaptureGroupsMaximumSelectorsBeforeChargingFullSources)
{
    const std::array languages{LanguageID::english, LanguageID::french, LanguageID::german, LanguageID::italian,
        LanguageID::spanish, LanguageID::polish, LanguageID::korean, LanguageID::japanese};
    const std::string payload(object_locstring_text_limit, 'x');
    std::vector<ObjectLocalizedTextSelection> selected;
    for (size_t i = 0; i < 16; ++i) {
        auto* item = make<Item>();
        for (size_t j = 0; j < 3; ++j) {
            ASSERT_TRUE(item->name.add(languages[j], payload));
        }
        for (auto language : languages) {
            selected.push_back({{item->handle(), ObjectTextStorage::object_name}, language});
        }
    }
    std::vector<ObjectLocalizedTextAssignment> values(selected.size());
    ASSERT_TRUE(capture_object_text_assignments(kernel::runtime(), kernel::strings(), selected, {}, values, {}, error)) << error;
    for (size_t i = 0; i < values.size(); ++i) {
        EXPECT_EQ(values[i].expected_present, i % languages.size() < 3);
        EXPECT_EQ(values[i].expected, values[i].desired);
    }
    const auto saved = values;
    ObjectStrrefAssignment ref;
    EXPECT_FALSE(capture_object_text_assignments(kernel::runtime(), kernel::strings(), selected,
        {&selected[0].target, 1}, values, {&ref, 1}, error));
    EXPECT_EQ(values, saved);
    std::vector<ObjectLocalizedTextSelection> owners;
    for (size_t i = 0; i < selected.size(); i += languages.size()) {
        owners.push_back(selected[i]);
    }
    owners.push_back({{make<Item>()->handle(), ObjectTextStorage::object_name}});
    std::vector<ObjectLocalizedTextAssignment> output(owners.size());
    EXPECT_FALSE(capture_object_text_assignments(kernel::runtime(), kernel::strings(), owners, {}, output, {}, error));
    EXPECT_NE(error.find("16 owners"), error.npos);
    EXPECT_TRUE(capture_object_text_assignments(kernel::runtime(), kernel::strings(), {}, {}, {}, {}, error));
    EXPECT_FALSE(capture_object_text_assignments(kernel::runtime(), kernel::strings(), {selected.data(), 1}, {}, {}, {}, error));
}

TEST_F(ObjectTexts, SelectedCaptureRejectsMalformedHiddenAndOversizedRetainedSources)
{
    auto* item = make<Item>();
    const ObjectLocalizedTextSelection selected{{item->handle(), ObjectTextStorage::object_name}};
    auto output = localized(selected.target, "Saved", "Saved");
    const auto saved = output;
    for (int mode = 0; mode < 4; ++mode) {
        item->name = text("Old");
        auto hidden = item->name.begin() + 1;
        if (mode == 0) { hidden->second.assign(1, char(0xff)); }
        if (mode == 1) { hidden->first = 42; }
        if (mode == 2) { hidden->first = item->name.begin()->first; }
        if (mode == 3) { hidden->second.assign(object_locstring_text_limit + 1, 'x'); }
        EXPECT_FALSE(capture_object_text_assignments(kernel::runtime(), kernel::strings(), {&selected, 1}, {}, {&output, 1}, {}, error));
        EXPECT_EQ(output, saved);
    }
    clear();
    std::vector<ObjectLocalizedTextSelection> selections;
    const std::string payload(object_locstring_text_limit, 'x');
    for (size_t i = 0; i < 16; ++i) {
        auto* owner = make<Item>();
        for (auto language : {LanguageID::english, LanguageID::french, LanguageID::german, LanguageID::italian}) {
            ASSERT_TRUE(owner->name.add(language, payload));
        }
        selections.push_back({{owner->handle(), ObjectTextStorage::object_name}});
    }
    std::vector<ObjectLocalizedTextAssignment> values(selections.size(), saved);
    const auto before = values;
    EXPECT_FALSE(capture_object_text_assignments(kernel::runtime(), kernel::strings(), selections, {}, values, {}, error));
    EXPECT_EQ(values, before);
    EXPECT_NE(error.find("1 MiB owned storage"), error.npos);
}

TEST_F(ObjectTexts, GroupedSelectorsComposeDisjointCapturedTranslationsAndUnsignedReferences)
{
    auto* item = make<Item>();
    item->name = text("Old");
    const ObjectLocStringTarget name{item->handle(), ObjectTextStorage::object_name};
    const auto english = localized(name, "Old", "New");
    const auto french = localized(name, "", "Français", LanguageID::french);
    PreparedObjectFields prepared;
    ASSERT_TRUE(prepare({&english, 1}, {}, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(prepare({&french, 1}, {}, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(item->name.get(LanguageID::english), "New");
    EXPECT_EQ(item->name.get(LanguageID::french), "Français");
    auto remove = localized(name, "Texte féminin", "", LanguageID::french, true);
    remove.desired_present = false;
    auto empty = localized(name, "", "", LanguageID::german);
    empty.expected_present = false;
    const std::array variants{remove, empty};
    for (uint32_t value : {0u, 0x01001000u, 0x80000000u, UINT32_MAX - 1, UINT32_MAX}) {
        const ObjectStrrefAssignment ref{name, item->name.strref(), value};
        ASSERT_TRUE(prepare({}, {&ref, 1}, prepared)) << error;
        ASSERT_TRUE(publish(prepared));
        EXPECT_EQ(item->name.strref(), value);
    }
    ASSERT_TRUE(prepare(variants, {}, prepared)) << error;
    ASSERT_EQ(prepared.text_effects().localized.size(), 2);
    ASSERT_TRUE(publish(prepared));
    EXPECT_FALSE(item->name.contains(LanguageID::french, true));
    EXPECT_TRUE(item->name.contains(LanguageID::german));
    EXPECT_TRUE(item->name.get(LanguageID::german).empty());
    EXPECT_EQ(item->name.get(LanguageID::english), "New");
    auto reverse = variants;
    for (auto& row : reverse) {
        std::swap(row.expected, row.desired);
        std::swap(row.expected_present, row.desired_present);
    }
    ASSERT_TRUE(prepare(reverse, {}, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(item->name.get(LanguageID::french, true), "Texte féminin");
    EXPECT_FALSE(item->name.contains(LanguageID::german));
}

TEST_F(ObjectTexts, MixedPreparationOwnsValuesAndPublishesPrimitiveDirectAndSharedTextRefTogether)
{
    auto* direct = make<Item>();
    auto* item = make<Item>();
    auto* other = make<Item>();
    direct->name = text("Direct");
    auto authored = text("Inscription");
    authored.add(LanguageID::english, "Legacy feminine", true);
    const auto shared = kernel::strings().make_text_ref(authored);
    const auto propset = target(item->handle());
    const auto other_target = target(other->handle());
    store(propset, shared);
    store(other_target, shared);
    ASSERT_TRUE(kernel::strings().set_text_override(shared, LanguageID::english, "Runtime override"));
    auto expected = number(item->handle());
    auto desired = expected;
    desired.integers = {27};
    auto* header = reinterpret_cast<smalls::PropsetHeader*>(kernel::runtime().find_propset_ref(schema, item->handle()).data.propset_ptr);
    header->dirty_bits = 0;
    header->flags &= ~smalls::PropsetHeader::HDR_AGGREGATE_DIRTY;
    header->flags |= smalls::PropsetHeader::HDR_IS_STATIC;
    const auto original = bytes(propset);
    const auto count = kernel::strings().authoring_text_ref_count();
    const auto retained = kernel::strings().authoring_text_bytes();
    PreparedObjectFields prepared;
    ObjectTextEffects planned;
    {
        std::array rows{localized({direct->handle(), ObjectTextStorage::object_name}, "Direct", "Changed direct"),
            localized(propset, "Inscription", "Changed inscription"), localized(propset, "", "Français", LanguageID::french)};
        const ObjectStrrefAssignment ref{propset, 1000, 0x80000000u};
        ASSERT_TRUE(prepare(rows, {&ref, 1}, prepared, expected, desired)) << error;
        planned = prepared.text_effects();
        EXPECT_EQ(planned.localized, (std::vector<ObjectLocalizedTextAssignment>{rows.begin(), rows.end()}));
        EXPECT_EQ(planned.strrefs, (std::vector<ObjectStrrefAssignment>{ref}));
        EXPECT_EQ(bytes(propset), original);
        EXPECT_EQ(direct->name, text("Direct"));
        EXPECT_EQ(reference(propset), shared);
        EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count);
        EXPECT_EQ(kernel::strings().authoring_text_bytes(), retained);
        rows[0].desired.assign(500, 'x');
        expected = {};
        desired = {};
    }
    ASSERT_TRUE(publish(prepared));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(prepared.text_effects(), planned);
    EXPECT_EQ(direct->name.get(LanguageID::english), "Changed direct");
    const auto changed = reference(propset);
    EXPECT_NE(changed, shared);
    EXPECT_EQ(reference(other_target), shared);
    EXPECT_EQ(kernel::strings().to_locstring(shared), authored);
    const auto updated = kernel::strings().to_locstring(changed);
    EXPECT_EQ(updated.get(LanguageID::english), "Changed inscription");
    EXPECT_EQ(updated.get(LanguageID::english, true), "Legacy feminine");
    EXPECT_EQ(updated.get(LanguageID::french), "Français");
    EXPECT_EQ(updated.get(LanguageID::french, true), authored.get(LanguageID::french, true));
    EXPECT_EQ(updated.strref(), 0x80000000u);
    EXPECT_EQ(kernel::strings().get(changed, LanguageID::english), "Runtime override");
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count + 1);
    EXPECT_EQ(number(item->handle()).integers, (std::vector<int32_t>{27}));
    const auto* def = kernel::runtime().get_struct_def(schema);
    EXPECT_EQ(header->dirty_bits, (uint64_t{1} << def->field_index("number")) | (uint64_t{1} << def->field_index("inscription")));
    EXPECT_TRUE(header->aggregate_dirty());
    EXPECT_FALSE(header->flags & smalls::PropsetHeader::HDR_IS_STATIC);
}

TEST_F(ObjectTexts, MixedLateFailuresPreserveTheOriginalReadyBatchAndAllParticipants)
{
    auto* item = make<Item>();
    item->name = text("Direct");
    const auto propset = target(item->handle());
    const auto shared = kernel::strings().make_text_ref(text("Old"));
    store(propset, shared);
    const auto expected = number(item->handle());
    auto desired = expected;
    desired.integers = {9};
    const std::array rows{localized(propset, "Old", "New"),
        localized({item->handle(), ObjectTextStorage::object_name}, "Direct", "Changed")};
    const auto original = bytes(propset);
    const auto count = kernel::strings().authoring_text_ref_count();
    const auto retained = kernel::strings().authoring_text_bytes();
    PreparedObjectFields prepared;
    ASSERT_TRUE(prepare(rows, {}, prepared, expected, desired)) << error;
    const auto planned = prepared.text_effects();
    auto stale = rows;
    stale[1].expected = "Stale";
    EXPECT_FALSE(prepare(stale, {}, prepared, expected, desired));
    auto wrong = expected;
    wrong.integers = {99};
    EXPECT_FALSE(prepare(rows, {}, prepared, wrong, desired));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.text_effects(), planned);
    EXPECT_EQ(bytes(propset), original);
    EXPECT_EQ(item->name, text("Direct"));
    EXPECT_EQ(reference(propset), shared);
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count);
    EXPECT_EQ(kernel::strings().authoring_text_bytes(), retained);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(item->name.get(LanguageID::english), "Changed");
    EXPECT_EQ(number(item->handle()).integers, (std::vector<int32_t>{9}));
    EXPECT_EQ(kernel::strings().to_locstring(reference(propset)), text("New"));
}

TEST_F(ObjectTexts, GroupedNoopsDiscardMovesSelfMoveAndWrongReceiverAreInert)
{
    static_assert(!std::is_copy_constructible_v<PreparedObjectFields>);
    static_assert(std::is_nothrow_move_assignable_v<PreparedObjectFields>);
    kernel::Strings other{kernel::strings().allocator()};
    auto* item = make<Item>();
    const auto propset = target(item->handle());
    store(propset, {});
    const auto original = bytes(propset);
    const auto count = kernel::strings().authoring_text_ref_count();
    const auto retained = kernel::strings().authoring_text_bytes();
    PreparedObjectFields prepared;
    EXPECT_FALSE(publish(prepared));
    auto noop = localized(propset, "", "");
    noop.expected_present = noop.desired_present = false;
    const ObjectStrrefAssignment ref{propset, UINT32_MAX, UINT32_MAX};
    ASSERT_TRUE(prepare({&noop, 1}, {&ref, 1}, prepared)) << error;
    EXPECT_TRUE(prepared.text_effects().localized.empty());
    EXPECT_TRUE(prepared.text_effects().strrefs.empty());
    ASSERT_TRUE(publish(prepared));
    EXPECT_FALSE(publish(prepared));
    ASSERT_TRUE(prepare({}, {}, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(bytes(propset), original);
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count);
    auto changed = noop;
    changed.desired_present = true;
    changed.desired = "Created";
    {
        PreparedObjectFields discarded;
        ASSERT_TRUE(prepare({&changed, 1}, {}, discarded)) << error;
    }
    EXPECT_EQ(bytes(propset), original);
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count);
    EXPECT_EQ(kernel::strings().authoring_text_bytes(), retained);
    ASSERT_TRUE(prepare({&changed, 1}, {}, prepared)) << error;
    changed.desired = "Replacement";
    ASSERT_TRUE(prepare({&changed, 1}, {}, prepared)) << error;
    PreparedObjectFields moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    PreparedObjectFields final;
    final = std::move(moved);
    EXPECT_FALSE(moved.ready());
    auto& alias = final;
    final = std::move(alias);
    EXPECT_TRUE(final.ready());
    const auto planned = final.text_effects();
    EXPECT_FALSE(publish_object_fields(kernel::runtime(), other, std::move(final)));
    EXPECT_TRUE(final.ready());
    EXPECT_EQ(final.text_effects(), planned);
    EXPECT_EQ(bytes(propset), original);
    ASSERT_TRUE(publish(final));
    EXPECT_EQ(final.text_effects(), planned);
    EXPECT_FALSE(publish(final));
    EXPECT_EQ(kernel::strings().to_locstring(reference(propset)).get(LanguageID::english), "Replacement");
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count + 1);
}

TEST_F(ObjectTexts, GroupedSelectorsRejectMalformedLaterRowsWithoutPublication)
{
    auto* item = make<Item>();
    item->name = text("Old");
    const ObjectLocStringTarget name{item->handle(), ObjectTextStorage::object_name};
    const auto original = item->name;
    const auto count = kernel::strings().authoring_text_ref_count();
    const auto retained = kernel::strings().authoring_text_bytes();
    for (int mode = 0; mode < 17; ++mode) {
        SCOPED_TRACE(mode);
        std::array rows{localized(name, "Old", "New"), localized(name, "", "Changed", LanguageID::french)};
        auto& bad = rows[1];
        if (mode == 0) { bad.language = LanguageID::invalid; }
        if (mode == 1) { bad.language = static_cast<LanguageID>(63); }
        if (mode == 2) {
            bad.language = LanguageID::english;
            bad.feminine = true;
        }
        if (mode == 3) { bad.desired = std::string(1, char(0xff)); }
        if (mode == 4) { bad.desired = std::string("bad\0text", 8); }
        if (mode == 5) { bad.desired.assign(object_locstring_text_limit + 1, 'x'); }
        if (mode == 6) {
            bad.expected_present = false;
            bad.expected = "Nonempty";
        }
        if (mode == 7) { bad.desired_present = false; }
        if (mode == 8) { bad = rows[0]; }
        if (mode == 9) { ++bad.target.object.version; }
        if (mode == 10) { bad.target.object.type = ObjectType::creature; }
        if (mode == 11) { bad.target.storage = ObjectTextStorage::area_name; }
        if (mode == 12) { bad.target.storage = static_cast<ObjectTextStorage>(99); }
        if (mode == 13) { bad.target.propset_type = schema; }
        if (mode == 14) { bad.target.field_index = 0; }
        if (mode == 15) { bad.expected = bad.desired = "Stale"; }
        if (mode == 16) { bad.desired.reserve(object_locstring_bytes_limit); }
        PreparedObjectFields prepared;
        EXPECT_FALSE(prepare(rows, {}, prepared));
        EXPECT_FALSE(error.empty());
        EXPECT_FALSE(prepared.ready());
        EXPECT_EQ(item->name, original);
        EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count);
        EXPECT_EQ(kernel::strings().authoring_text_bytes(), retained);
    }
    const std::array refs{ObjectStrrefAssignment{name, 1000, 0}, ObjectStrrefAssignment{name, 1000, 0}};
    PreparedObjectFields prepared;
    EXPECT_FALSE(prepare({}, refs, prepared));
    auto missing = localized(target(item->handle()), "", "Created");
    missing.expected_present = false;
    EXPECT_FALSE(prepare({&missing, 1}, {}, prepared));
    EXPECT_NE(kernel::runtime().find_propset_ref(schema, item->handle()).storage, smalls::ValueStorage::propset);
    store(missing.target, TextRef{UINT32_MAX});
    const auto saved = bytes(missing.target);
    EXPECT_FALSE(prepare({&missing, 1}, {}, prepared));
    EXPECT_EQ(bytes(missing.target), saved);
    EXPECT_EQ(item->name, original);
}

TEST_F(ObjectTexts, GroupedSelectorsBoundCompleteRetainedAndComposedPostimages)
{
    auto* item = make<Item>();
    const ObjectLocStringTarget name{item->handle(), ObjectTextStorage::object_name};
    const auto selected = localized(name, "Old", "New");
    for (int mode = 0; mode < 5; ++mode) {
        SCOPED_TRACE(mode);
        item->name = text("Old");
        auto hidden = item->name.begin() + 1;
        if (mode == 0) { hidden->second.assign(1, char(0xff)); }
        if (mode == 1) { hidden->second.assign("bad\0text", 8); }
        if (mode == 2) { hidden->second.assign(object_locstring_text_limit + 1, 'x'); }
        if (mode == 3) { hidden->first = 42; }
        if (mode == 4) { hidden->first = item->name.begin()->first; }
        const auto saved = item->name;
        PreparedObjectFields prepared;
        EXPECT_FALSE(prepare({&selected, 1}, {}, prepared));
        EXPECT_EQ(item->name, saved);
    }
    clear();
    const std::array languages{LanguageID::english, LanguageID::french, LanguageID::german, LanguageID::italian, LanguageID::spanish};
    const std::string payload(object_locstring_text_limit, 'x');
    for (bool oversized_current : {false, true}) {
        SCOPED_TRACE(oversized_current);
        std::vector<ObjectLocalizedTextAssignment> rows;
        std::vector<LocString> originals;
        for (size_t i = 0; i < 16; ++i) {
            auto* owner = make<Item>();
            for (size_t j = 0; j < (oversized_current ? 5 : 3); ++j) {
                ASSERT_TRUE(owner->name.add(languages[j], payload));
            }
            originals.push_back(owner->name);
            rows.push_back(localized({owner->handle(), ObjectTextStorage::object_name}, "", payload, LanguageID::japanese));
            rows.back().expected_present = false;
        }
        PreparedObjectFields prepared;
        EXPECT_FALSE(prepare(rows, {}, prepared));
        EXPECT_FALSE(prepared.ready());
        EXPECT_NE(error.find("1 MiB owned storage"), error.npos) << error;
        for (size_t i = 0; i < rows.size(); ++i) {
            EXPECT_EQ(kernel::objects().get<Item>(rows[i].target.object)->name, originals[i]);
        }
        clear();
    }
}

TEST_F(ObjectTexts, GroupedMaximumSelectorsShareTheMixedSixteenOwnerBound)
{
    const std::array languages{LanguageID::english, LanguageID::french, LanguageID::german, LanguageID::italian,
        LanguageID::spanish, LanguageID::polish, LanguageID::korean, LanguageID::japanese};
    std::vector<ObjectLocalizedTextAssignment> rows;
    for (size_t i = 0; i < 16; ++i) {
        auto* item = make<Item>();
        for (auto language : languages) {
            rows.push_back(localized({item->handle(), ObjectTextStorage::object_name}, "", "New", language));
            rows.back().expected_present = false;
        }
    }
    ASSERT_EQ(rows.size(), object_locstring_batch_limit);
    PreparedObjectFields prepared;
    const ObjectStrrefAssignment extra{rows.front().target, UINT32_MAX, 0};
    EXPECT_FALSE(prepare(rows, {&extra, 1}, prepared));
    auto* extra_owner = make<Item>();
    store(target(extra_owner->handle()), {});
    const auto expected = number(extra_owner->handle());
    auto desired = expected;
    desired.integers = {5};
    EXPECT_FALSE(prepare(rows, {}, prepared, expected, desired));
    EXPECT_NE(error.find("16 owners"), error.npos);
    ASSERT_TRUE(prepare(rows, {}, prepared)) << error;
    EXPECT_EQ(prepared.text_effects().localized, rows);
    ASSERT_TRUE(publish(prepared));
    for (const auto& row : rows) {
        EXPECT_EQ(kernel::objects().get<Item>(row.target.object)->name.get(row.language), "New");
    }
    EXPECT_EQ(number(extra_owner->handle()).integers, (std::vector<int32_t>{0}));
}

TEST_F(ObjectTexts, GroupedDirectStorageRemainsDistinctWithinOneOwner)
{
    auto* item = make<Item>();
    auto* area = make<Area>();
    auto* module = make<Module>();
    item->name = text("Item");
    area->name = text("Area");
    module->name = text("Module");
    module->description = text("Description");
    const std::array rows{
        localized({item->handle(), ObjectTextStorage::object_name}, "Item", "Item changed"),
        localized({area->handle(), ObjectTextStorage::area_name}, "Area", "Area changed"),
        localized({module->handle(), ObjectTextStorage::module_name}, "Module", "Module changed"),
        localized({module->handle(), ObjectTextStorage::module_description}, "Description", "Description changed")};
    PreparedObjectFields prepared;
    ASSERT_TRUE(prepare(rows, {}, prepared)) << error;
    EXPECT_EQ(area->name, text("Area"));
    EXPECT_EQ(module->description, text("Description"));
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(item->name, text("Item changed"));
    EXPECT_EQ(area->name, text("Area changed"));
    EXPECT_EQ(module->name, text("Module changed"));
    EXPECT_EQ(module->description, text("Description changed"));
}

TEST_F(ObjectTexts, GroupedTextRefStorageRejectsSameOffsetTypeAndOffsetChanges)
{
    auto* item = make<Item>();
    item->name = text("Direct");
    const auto propset = target(item->handle());
    store(propset, kernel::strings().make_text_ref(text("Old")));
    auto& rt = kernel::runtime();
    const auto saved = bytes(propset);
    auto* definition = const_cast<smalls::StructDef*>(rt.get_struct_def(schema));
    auto& field = definition->fields[definition->field_index("number")];
    const auto original_type = field.type_id;
    const auto original_offset = definition->fields[propset.field_index].offset;
    const auto restore = scope_exit([&] {
        field.type_id = original_type;
        definition->fields[propset.field_index].offset = original_offset;
    });
    std::array rows{localized({item->handle(), ObjectTextStorage::object_name}, "Direct", "Changed"),
        localized(propset, "", "Created")};
    rows[1].expected_present = false;
    rows[1].target.field_index = definition->field_index("number");
    field.type_id = rt.type_id("core.types.TextRef", false);
    PreparedObjectFields prepared;
    EXPECT_FALSE(prepare(rows, {}, prepared));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(item->name, text("Direct"));
    EXPECT_EQ(bytes(propset), saved);
    field.type_id = original_type;
    definition->fields[propset.field_index].offset = field.offset;
    rows[1] = localized(propset, "Old", "New");
    EXPECT_FALSE(prepare(rows, {}, prepared));
    EXPECT_EQ(item->name, text("Direct"));
    EXPECT_EQ(bytes(propset), saved);
}

TEST_F(ObjectTexts, GroupedPublicationRejectsReplacementServicesBeforeBorrowedDestinations)
{
    auto* item = make<Item>();
    item->name = text("Old");
    const auto row = localized({item->handle(), ObjectTextStorage::object_name}, "Old", "New");
    PreparedObjectFields prepared;
    ASSERT_TRUE(prepare({&row, 1}, {}, prepared)) << error;
    const auto planned = prepared.text_effects();
    const auto generation = kernel::services().generation();
    // Exercise only the live replacement receiver. Never dereference the old
    // Runtime, Strings, or object addresses retained privately by the token.
    owned.clear();
    kernel::services().shutdown();
    kernel::services().start();
    auto* replacement = make<Item>();
    replacement->name = text("Old");
    ASSERT_NE(kernel::services().generation(), generation);
    EXPECT_FALSE(publish(prepared));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.text_effects(), planned);
    EXPECT_EQ(replacement->name, text("Old"));
}

TEST_F(ObjectTexts, OwnedReadsKeepDirectStorageDistinctAndExcludeOverrides)
{
    auto* area = make<Area>();
    auto* module = make<Module>();
    auto* item = make<Item>();
    area->name = text("Area");
    module->name = text("Module");
    module->description = text("Description");
    const auto ref = kernel::strings().make_text_ref(text("Inscription"));
    const auto propset = target(item->handle());
    store(propset, ref);
    ASSERT_TRUE(kernel::strings().set_text_override(ref, LanguageID::english, "Runtime override"));
    const std::array targets{ObjectLocStringTarget{area->handle(), ObjectTextStorage::area_name},
        ObjectLocStringTarget{area->handle(), ObjectTextStorage::object_name},
        ObjectLocStringTarget{module->handle(), ObjectTextStorage::module_name},
        ObjectLocStringTarget{module->handle(), ObjectTextStorage::module_description}, propset, propset};
    std::array<LocString, targets.size()> output;
    ASSERT_TRUE(read_object_locstrings(kernel::runtime(), targets, output, error)) << error;
    const std::array expected{area->name, static_cast<ObjectBase*>(area)->name, module->name, module->description,
        text("Inscription"), text("Inscription")};
    EXPECT_EQ(output, expected);
    kernel::strings().set_text(ref, LanguageID::english, "Changed source");
    clear();
    EXPECT_EQ(output, expected);
}

TEST_F(ObjectTexts, InvalidLaterReadsPreserveAllOutputAndNeverCreatePropsets)
{
    auto* item = make<Item>();
    item->name = text("Name");
    const auto propset = target(item->handle());
    auto& rt = kernel::runtime();
    std::array targets{ObjectLocStringTarget{item->handle(), ObjectTextStorage::object_name}, propset};
    const std::array saved{text("First"), text("Second")};
    auto output = saved;
    EXPECT_FALSE(read_object_locstrings(rt, targets, output, error));
    EXPECT_EQ(output, saved);
    EXPECT_NE(rt.find_propset_ref(schema, item->handle()).storage, smalls::ValueStorage::propset);
    EXPECT_NE(error.find("row=1"), error.npos);
    EXPECT_NE(error.find(std::to_string(item->handle().to_ull())), error.npos);
    store(propset, {});
    ASSERT_TRUE(read_object_locstrings(rt, targets, output, error)) << error;
    EXPECT_EQ(output[1], LocString{});
    store(propset, TextRef{UINT32_MAX});
    output = saved;
    EXPECT_FALSE(read_object_locstrings(rt, targets, output, error));
    EXPECT_EQ(output, saved);
    EXPECT_NE(error.find("stale"), error.npos);
}

TEST_F(ObjectTexts, MixedOwnersApplyReverseAndKeepUnselectedTranslations)
{
    auto* area = make<Area>();
    auto* module = make<Module>();
    auto* item = make<Item>();
    area->name = text("Area");
    module->description = text("Description");
    const auto propset = target(item->handle());
    const auto shared = kernel::strings().make_text_ref(text("Inscription"));
    store(propset, shared);
    std::array edits{ObjectLocStringEdit{{area->handle(), ObjectTextStorage::area_name}, area->name, text("New area")},
        ObjectLocStringEdit{{module->handle(), ObjectTextStorage::module_description}, module->description, module->description,
            ObjectLocStringEditKind::strref},
        ObjectLocStringEdit{propset, text("Inscription"), text("New inscription")}};
    edits[1].after.set_strref(UINT32_MAX);
    const auto applied = apply(edits);
    ASSERT_EQ(applied.status, ObjectTextStatus::success) << applied.diagnostic;
    EXPECT_EQ(applied.applied_count, edits.size());
    EXPECT_EQ(area->name, edits[0].after);
    EXPECT_EQ(module->description, edits[1].after);
    EXPECT_TRUE(edits[2].before_ref.valid());
    EXPECT_TRUE(edits[2].after_ref.valid());
    EXPECT_NE(edits[2].after_ref, shared);
    EXPECT_EQ(kernel::strings().to_locstring(shared), edits[2].before);
    LocString current;
    ASSERT_TRUE(read_object_locstrings(kernel::runtime(), {&propset, 1}, {&current, 1}, error));
    EXPECT_EQ(current, edits[2].after);
    const auto reversed = apply(edits, true);
    ASSERT_EQ(reversed.status, ObjectTextStatus::success) << reversed.diagnostic;
    EXPECT_EQ(area->name, edits[0].before);
    EXPECT_EQ(module->description, edits[1].before);
    ASSERT_TRUE(read_object_locstrings(kernel::runtime(), {&propset, 1}, {&current, 1}, error));
    EXPECT_EQ(current, edits[2].before);
    EXPECT_EQ(apply(edits).status, ObjectTextStatus::success);
}

TEST_F(ObjectTexts, LaterValidationFailureDoesNotWriteOrInternEarlierRows)
{
    auto* first = make<Item>();
    auto* second = make<Item>();
    const auto propset = target(first->handle());
    store(propset, kernel::strings().make_text_ref(text("Old")));
    second->name = text("Second");
    const std::array original{ObjectLocStringEdit{propset, text("Old"), text("New")},
        ObjectLocStringEdit{{second->handle(), ObjectTextStorage::object_name}, second->name, text("Changed")}};
    for (int mode = 0; mode < 12; ++mode) {
        SCOPED_TRACE(mode);
        auto edits = original;
        auto& bad = edits[1];
        if (mode == 0) { ++bad.target.object.version; }
        if (mode == 1) { bad.target.object.type = ObjectType::creature; }
        if (mode == 2) { bad.target.storage = ObjectTextStorage::module_description; }
        if (mode == 3) { bad.target.storage = static_cast<ObjectTextStorage>(99); }
        if (mode == 4) { bad.target.propset_type = schema; }
        if (mode == 5) { bad.target.field_index = 0; }
        if (mode == 6) { bad.language = LanguageID::invalid; }
        if (mode == 7) { bad.feminine = true; }
        if (mode == 8) { bad.after.set_strref(33); }
        if (mode == 9) { bad.after = bad.before; }
        if (mode == 10) { bad.before = text("Stale"); }
        if (mode == 11) { bad = edits[0]; }
        const auto before = kernel::strings().make_text_ref();
        const auto result = apply(edits);
        EXPECT_EQ(result.status, mode == 10 ? ObjectTextStatus::stale_value : ObjectTextStatus::invalid_batch) << result.diagnostic;
        EXPECT_EQ(kernel::strings().make_text_ref().value, before.value + 1);
        EXPECT_FALSE(edits[0].before_ref.valid());
        EXPECT_FALSE(edits[0].after_ref.valid());
        EXPECT_EQ(second->name, original[1].before);
        LocString current;
        ASSERT_TRUE(read_object_locstrings(kernel::runtime(), {&propset, 1}, {&current, 1}, error));
        EXPECT_EQ(current, original[0].before);
    }
}

TEST_F(ObjectTexts, PropsetFieldsAndRetainedReferencesMustRemainExact)
{
    auto* item = make<Item>();
    const auto propset = target(item->handle());
    const auto old = kernel::strings().make_text_ref(text("Old"));
    store(propset, old);
    const ObjectLocStringEdit source{propset, text("Old"), text("New")};
    for (int mode = 0; mode < 5; ++mode) {
        auto edit = source;
        if (mode == 0) { edit.target.field_index = kernel::runtime().get_struct_def(schema)->field_index("number"); }
        if (mode == 1) { edit.target.field_index = UINT32_MAX; }
        if (mode == 2) { edit.target.propset_type = smalls::invalid_type_id; }
        if (mode == 3) { edit.before_ref = old; }
        if (mode == 4) {
            edit.before_ref = TextRef{UINT32_MAX};
            edit.after_ref = TextRef{UINT32_MAX};
        }
        EXPECT_EQ(apply({&edit, 1}).status, ObjectTextStatus::invalid_batch) << mode;
    }
    auto edit = source;
    ASSERT_EQ(apply({&edit, 1}).status, ObjectTextStatus::success);
    ASSERT_TRUE(kernel::strings().set_text(edit.before_ref, LanguageID::english, "Changed retained source"));
    EXPECT_EQ(apply({&edit, 1}, true).status, ObjectTextStatus::invalid_batch);
    LocString current;
    ASSERT_TRUE(read_object_locstrings(kernel::runtime(), {&propset, 1}, {&current, 1}, error));
    EXPECT_EQ(current, source.after);
}

TEST_F(ObjectTexts, MaximumBatchAndEmptyInputsKeepExplicitBounds)
{
    std::vector<ObjectLocStringEdit> edits;
    std::vector<ObjectLocStringTarget> targets;
    for (size_t i = 0; i < object_locstring_batch_limit; ++i) {
        auto* item = make<Item>();
        item->name = text("Old");
        targets.push_back({item->handle(), ObjectTextStorage::object_name});
        edits.push_back({targets.back(), item->name, text("New")});
    }
    std::vector<LocString> values(edits.size());
    ASSERT_TRUE(read_object_locstrings(kernel::runtime(), targets, values, error));
    ASSERT_EQ(apply(edits).status, ObjectTextStatus::success);
    ASSERT_EQ(apply(edits, true).status, ObjectTextStatus::success);
    targets.push_back(targets[0]);
    edits.push_back(edits[0]);
    values.push_back(text("Saved"));
    const auto saved = values;
    EXPECT_FALSE(read_object_locstrings(kernel::runtime(), targets, values, error));
    EXPECT_EQ(values, saved);
    EXPECT_EQ(apply(edits).status, ObjectTextStatus::invalid_batch);
    EXPECT_EQ(kernel::objects().get<Item>(edits[0].target.object)->name, text("Old"));
    EXPECT_FALSE(read_object_locstrings(kernel::runtime(), {targets.data(), 1}, {}, error));
    EXPECT_TRUE(read_object_locstrings(kernel::runtime(), {}, {}, error));
    EXPECT_EQ(apply({}).status, ObjectTextStatus::empty);
}

TEST_F(ObjectTexts, EmptyAndAbsentTranslationsRemainDifferentThroughReverse)
{
    auto* item = make<Item>();
    item->name = text("Old");
    ObjectLocStringEdit edit{{item->handle(), ObjectTextStorage::object_name}, item->name, item->name,
        ObjectLocStringEditKind::localized_text, LanguageID::french};
    edit.after.remove(LanguageID::french);
    ASSERT_EQ(apply({&edit, 1}).status, ObjectTextStatus::success);
    EXPECT_FALSE(item->name.contains(LanguageID::french));
    EXPECT_TRUE(item->name.contains(LanguageID::french, true));
    ASSERT_EQ(apply({&edit, 1}, true).status, ObjectTextStatus::success);
    EXPECT_TRUE(item->name.contains(LanguageID::french));
    EXPECT_TRUE(item->name.get(LanguageID::french).empty());
}

TEST_F(ObjectTexts, OldServiceGenerationCannotApplyEvenToMatchingNewValues)
{
    auto* item = make<Item>();
    item->name = text("Old");
    ObjectLocStringEdit edit{{item->handle(), ObjectTextStorage::object_name}, item->name, text("New")};
    const auto generation = kernel::services().generation();
    clear();
    kernel::services().shutdown();
    kernel::services().start();
    auto* replacement = make<Item>();
    replacement->name = edit.before;
    edit.target.object = replacement->handle();
    ASSERT_NE(kernel::services().generation(), generation);
    auto result = apply_object_locstrings(kernel::runtime(), {&edit, 1}, false, generation);
    EXPECT_EQ(result.status, ObjectTextStatus::invalid_batch);
    EXPECT_EQ(replacement->name, edit.before);
}

TEST_F(ObjectTexts, IntrinsicStringsPublishTagsAndCommentsTogetherAndPreserveDuplicateTags)
{
    auto* first = make<Item>();
    auto* second = make<Item>();
    first->tag = second->tag = kernel::strings().intern("shared_tag");
    kernel::objects().object_tag_map_.insert({first->tag, first->handle()});
    kernel::objects().object_tag_map_.insert({second->tag, second->handle()});
    first->comment = "before";
    const std::array targets{ObjectStringTarget{first->handle(), ObjectStringSlot::tag},
        ObjectStringTarget{first->handle(), ObjectStringSlot::comment}};
    std::array<ObjectStringAssignment, 2> captured;
    ASSERT_TRUE(capture_object_strings(targets, captured, error)) << error;
    EXPECT_EQ(captured[0].expected, "shared_tag");
    EXPECT_EQ(captured[1].expected, "before");
    captured[0].desired = "renamed";
    captured[1].desired = "Comment with UTF-8: café";
    PreparedObjectStrings prepared;
    ASSERT_TRUE(prepare_object_strings(captured, kernel::services().generation(), prepared, error)) << error;
    EXPECT_EQ(first->tag.view(), "shared_tag");
    EXPECT_EQ(first->comment, "before");
    EXPECT_EQ(kernel::objects().get_by_tag("renamed"), nullptr);
    PreparedObjectStrings moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(publish_object_strings(std::move(moved)));
    EXPECT_FALSE(publish_object_strings(std::move(moved)));
    EXPECT_EQ(first->comment, captured[1].desired);
    EXPECT_EQ(kernel::objects().get_by_tag("renamed"), first);
    EXPECT_EQ(kernel::objects().get_by_tag("shared_tag"), second);
    EXPECT_EQ(kernel::objects().get_by_tag("shared_tag", 1), nullptr);
    std::swap(captured[0].expected, captured[0].desired);
    std::swap(captured[1].expected, captured[1].desired);
    ASSERT_TRUE(prepare_object_strings(captured, kernel::services().generation(), prepared, error)) << error;
    ASSERT_TRUE(publish_object_strings(std::move(prepared)));
    EXPECT_EQ(first->comment, "before");
    EXPECT_EQ(first->tag.view(), "shared_tag");
    EXPECT_EQ(kernel::objects().get_by_tag("renamed"), nullptr);
}

TEST_F(ObjectTexts, IntrinsicStringsLateFailurePreservesReadyBatchAndIndex)
{
    auto* object = make<Item>();
    object->comment = "before";
    std::array input{ObjectStringAssignment{{object->handle(), ObjectStringSlot::tag}, "", "new_tag"},
        ObjectStringAssignment{{object->handle(), ObjectStringSlot::comment}, "before", "after"}};
    PreparedObjectStrings prepared;
    ASSERT_TRUE(prepare_object_strings(input, kernel::services().generation(), prepared, error)) << error;
    input[1].expected = "stale";
    EXPECT_FALSE(prepare_object_strings(input, kernel::services().generation(), prepared, error));
    EXPECT_TRUE(prepared.ready());
    EXPECT_FALSE(object->tag);
    EXPECT_EQ(object->comment, "before");
    EXPECT_EQ(kernel::objects().get_by_tag("new_tag"), nullptr);
    ASSERT_TRUE(publish_object_strings(std::move(prepared)));
    EXPECT_EQ(object->comment, "after");
    EXPECT_EQ(kernel::objects().get_by_tag("new_tag"), object);
    input = {ObjectStringAssignment{{object->handle(), ObjectStringSlot::tag}, "new_tag", ""},
        ObjectStringAssignment{{object->handle(), ObjectStringSlot::comment}, "after", ""}};
    ASSERT_TRUE(prepare_object_strings(input, kernel::services().generation(), prepared, error)) << error;
    ASSERT_TRUE(publish_object_strings(std::move(prepared)));
    EXPECT_FALSE(object->tag);
    EXPECT_TRUE(object->comment.empty());
    EXPECT_EQ(kernel::objects().get_by_tag("new_tag"), nullptr);
}

TEST_F(ObjectTexts, IntrinsicStringsRejectMalformedTargetsAndValuesAtomically)
{
    auto* object = make<Item>();
    const ObjectStringTarget target{object->handle(), ObjectStringSlot::comment};
    std::array input{ObjectStringAssignment{target, "", "valid"}};
    PreparedObjectStrings prepared;
    const auto generation = kernel::services().generation();
    for (const auto& value : {std::string{"a\0b", 3}, std::string{"\xc0\x80", 2},
             std::string(object_locstring_text_limit + 1, 'a')}) {
        input[0].desired = value;
        EXPECT_FALSE(prepare_object_strings(input, generation, prepared, error));
        EXPECT_FALSE(prepared.ready());
        EXPECT_TRUE(object->comment.empty());
    }
    input[0].desired = "valid";
    EXPECT_FALSE(prepare_object_strings(input, generation + 1, prepared, error));
    const std::array repeated{input[0], input[0]};
    EXPECT_FALSE(prepare_object_strings(repeated, generation, prepared, error));
    input[0].target.slot = static_cast<ObjectStringSlot>(255);
    EXPECT_FALSE(prepare_object_strings(input, generation, prepared, error));
    input[0].target = {ObjectHandle{}, ObjectStringSlot::comment};
    EXPECT_FALSE(prepare_object_strings(input, generation, prepared, error));
    std::array output{ObjectStringAssignment{target, "retained", "retained"}};
    const std::array invalid{input[0].target};
    EXPECT_FALSE(capture_object_strings(invalid, output, error));
    EXPECT_EQ(output[0].expected, "retained");
    object->comment.assign(object_locstring_text_limit + 1, 'x');
    EXPECT_FALSE(capture_object_strings(std::span{&target, 1}, output, error));
    EXPECT_EQ(output[0].expected, "retained");
}

TEST_F(ObjectTexts, IntrinsicStringsBoundOwnersBytesAndDiscardWithoutMutation)
{
    std::vector<ObjectStringAssignment> input;
    for (int i = 0; i < 17; ++i) {
        auto* object = make<Item>();
        input.push_back({{object->handle(), ObjectStringSlot::comment}, "", "after"});
    }
    PreparedObjectStrings prepared;
    EXPECT_FALSE(prepare_object_strings(input, kernel::services().generation(), prepared, error));
    input.resize(16);
    for (size_t i = 0; i < 16; ++i) {
        input.push_back({{input[i].target.owner, ObjectStringSlot::tag}, "", ""});
    }
    for (auto& row : input) {
        row.expected = row.desired = std::string(object_locstring_text_limit, 'x');
        auto* object = kernel::objects().get_object_base(row.target.owner);
        if (row.target.slot == ObjectStringSlot::tag) {
            object->tag = kernel::strings().intern(row.expected);
        } else {
            object->comment = row.expected;
        }
    }
    EXPECT_FALSE(prepare_object_strings(input, kernel::services().generation(), prepared, error));
    EXPECT_NE(error.find("exceed 1 MiB"), std::string::npos);
    kernel::objects().get_object_base(owned[0])->comment.clear();
    input = {{{owned[0], ObjectStringSlot::comment}, "", "after"}};
    {
        PreparedObjectStrings discarded;
        ASSERT_TRUE(prepare_object_strings(input, kernel::services().generation(), discarded, error)) << error;
    }
    EXPECT_TRUE(kernel::objects().get_object_base(owned[0])->comment.empty());
}

TEST_F(ObjectTexts, MixedWholeArraysScalarAndTextPublishAtomically)
{
    auto* item = make<Item>();
    auto& runtime = kernel::runtime();
    const auto ref = runtime.get_or_create_propset_ref(schema, item->handle());
    const auto* definition = runtime.get_struct_def(schema);
    const std::array requests{smalls::PropsetFieldRequest{schema, definition->field_index("number")},
        smalls::PropsetFieldRequest{schema, definition->field_index("history")}};
    ASSERT_TRUE(runtime.describe_propset_fields(requests, bindings, error)) << error;
    const std::array values{smalls::Value::make_int(5), smalls::Value::make_int(8)};
    ASSERT_TRUE(runtime.replace_propset_component_array(ref, definition->field_index("history"), values));
    const smalls::PropsetFieldSelection scalar{item->handle(), 0, 0, 1}, array{item->handle(), 1, 0, 128};
    smalls::PropsetSnapshot before, array_before;
    ASSERT_TRUE(runtime.capture_propset_fields(bindings, {&scalar, 1}, before, error)) << error;
    ASSERT_TRUE(runtime.capture_propset_fields(bindings, {&array, 1}, array_before, error)) << error;
    auto after = before, array_after = array_before;
    after.integers = {42};
    array_after.integers = {7, 9, 11};
    array_after.fields[0].count = array_after.fields[0].total = 3;
    item->name = text("before");
    const std::array localized_rows{localized({item->handle(), ObjectTextStorage::object_name}, "before", "after")};
    PreparedObjectFields prepared;
    const auto prepare_mixed = [&](const auto& expected_scalar) {
        return prepare_object_fields(runtime, kernel::strings(), kernel::services().generation(), bindings,
            expected_scalar, after, {}, localized_rows, {}, {}, {}, prepared, error, nullptr, {}, {}, {}, array_before, array_after);
    };
    ASSERT_TRUE(prepare_mixed(before)) << error;
    auto invalid = before;
    invalid.integers[0] = 99;
    EXPECT_FALSE(prepare_mixed(invalid));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(item->name.get(LanguageID::english), "before");
    smalls::PropsetSnapshot current;
    ASSERT_TRUE(runtime.capture_propset_fields(bindings, {&array, 1}, current, error)) << error;
    EXPECT_EQ(current.integers, array_before.integers);
    auto moved = std::move(prepared);
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(publish(moved));
    EXPECT_FALSE(publish(moved));
    EXPECT_EQ(item->name.get(LanguageID::english), "after");
    ASSERT_TRUE(runtime.capture_propset_fields(bindings, {&array, 1}, current, error)) << error;
    EXPECT_EQ(current.integers, array_after.integers);
    ASSERT_TRUE(runtime.capture_propset_fields(bindings, {&scalar, 1}, current, error)) << error;
    EXPECT_EQ(current.integers, after.integers);
}

TEST_F(ObjectTexts, MixedWholeArraysRejectOverlappingElementSelections)
{
    auto* item = make<Item>();
    auto& runtime = kernel::runtime();
    const auto ref = runtime.get_or_create_propset_ref(schema, item->handle());
    const auto* definition = runtime.get_struct_def(schema);
    const smalls::PropsetFieldRequest request{schema, definition->field_index("history")};
    ASSERT_TRUE(runtime.describe_propset_fields({&request, 1}, bindings, error)) << error;
    const std::array values{smalls::Value::make_int(5)};
    ASSERT_TRUE(runtime.replace_propset_component_array(ref, definition->field_index("history"), values));
    const smalls::PropsetFieldSelection selection{item->handle(), 0, 0, 1};
    smalls::PropsetSnapshot before;
    ASSERT_TRUE(runtime.capture_propset_fields(bindings, {&selection, 1}, before, error)) << error;
    auto after = before;
    after.integers = {8};
    PreparedObjectFields prepared;
    EXPECT_FALSE(prepare_object_fields(runtime, kernel::strings(), kernel::services().generation(), bindings,
        before, after, {}, {}, {}, {}, {}, prepared, error, nullptr, {}, {}, {}, before, after));
    EXPECT_NE(error.find("overlap"), std::string::npos);
    EXPECT_FALSE(prepared.ready());
    smalls::PropsetSnapshot current;
    ASSERT_TRUE(runtime.capture_propset_fields(bindings, {&selection, 1}, current, error)) << error;
    EXPECT_EQ(current.integers, before.integers);
}

TEST_F(ObjectTexts, MixedIntrinsicFieldsPublishAndOwnExactEffects)
{
    auto* item = make<Item>();
    ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(schema, item->handle()).storage, smalls::ValueStorage::propset);
    item->name = text("before");
    auto expected = number(item->handle());
    auto desired = expected;
    desired.integers = {42};
    const std::array localized_rows{localized({item->handle(), ObjectTextStorage::object_name}, "before", "after")};
    const std::array intrinsic{ObjectStringAssignment{{item->handle(), ObjectStringSlot::tag}, "", "mixed_tag"},
        ObjectStringAssignment{{item->handle(), ObjectStringSlot::comment}, "", "comment"}};
    ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{0.0f}));
    const std::array spatial{ObjectSpatialAssignment{{item->handle(), ObjectSpatialField::position}, glm::vec3{0.0f}, glm::vec3{9.0f}}};
    PreparedObjectFields prepared;
    ASSERT_TRUE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, expected, desired, {}, localized_rows, {}, intrinsic, spatial, prepared, error))
        << error;
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{0.0f});
    EXPECT_EQ(number(item->handle()).integers, expected.integers);
    EXPECT_EQ(item->name.get(LanguageID::english), "before");
    EXPECT_TRUE(item->comment.empty());
    EXPECT_EQ(kernel::objects().get_by_tag("mixed_tag"), nullptr);
    EXPECT_EQ(prepared.text_effects().intrinsic, (std::vector<ObjectStringAssignment>{intrinsic.begin(), intrinsic.end()}));
    PreparedObjectFields moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(publish(moved));
    EXPECT_FALSE(publish(moved));
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{9.0f});
    EXPECT_EQ(number(item->handle()).integers, desired.integers);
    EXPECT_EQ(item->name.get(LanguageID::english), "after");
    EXPECT_EQ(item->comment, "comment");
    EXPECT_EQ(kernel::objects().get_by_tag("mixed_tag"), item);
    EXPECT_EQ(moved.text_effects().intrinsic, (std::vector<ObjectStringAssignment>{intrinsic.begin(), intrinsic.end()}));
    auto noop = intrinsic;
    for (auto& row : noop) {
        row.expected = row.desired;
    }
    ASSERT_TRUE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, desired, desired, {}, {}, {}, noop, prepared, error))
        << error;
    EXPECT_TRUE(prepared.text_effects().intrinsic.empty());
    ASSERT_TRUE(publish(prepared));
}

TEST_F(ObjectTexts, MixedIntrinsicLatePrimitiveFailurePreservesReadyBatch)
{
    auto* item = make<Item>();
    ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(schema, item->handle()).storage, smalls::ValueStorage::propset);
    auto expected = number(item->handle());
    auto desired = expected;
    desired.integers = {42};
    const std::array intrinsic{ObjectStringAssignment{{item->handle(), ObjectStringSlot::tag}, "", "pending_tag"},
        ObjectStringAssignment{{item->handle(), ObjectStringSlot::comment}, "", "pending comment"}};
    PreparedObjectFields prepared;
    ASSERT_TRUE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, expected, desired, {}, {}, {}, intrinsic, prepared, error))
        << error;
    const auto before = expected;
    expected.integers[0] += 1;
    FieldEditFailure failure = FieldEditFailure::none;
    EXPECT_FALSE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, expected, desired, {}, {}, {}, intrinsic, prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    EXPECT_TRUE(prepared.ready());
    EXPECT_TRUE(item->comment.empty());
    EXPECT_EQ(kernel::objects().get_by_tag("pending_tag"), nullptr);
    EXPECT_EQ(number(item->handle()).integers, before.integers);
    auto stale = intrinsic;
    stale[1].expected = "wrong";
    EXPECT_FALSE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, before, desired, {}, {}, {}, stale, prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(item->comment, "pending comment");
    EXPECT_EQ(kernel::objects().get_by_tag("pending_tag"), item);
    EXPECT_EQ(number(item->handle()).integers, desired.integers);
}

TEST_F(ObjectTexts, MixedIntrinsicOwnersShareTheExistingSixteenOwnerLimit)
{
    std::vector<ObjectLocalizedTextAssignment> names;
    for (int i = 0; i < 16; ++i) {
        auto* item = make<Item>();
        item->name = text("before");
        names.push_back(localized({item->handle(), ObjectTextStorage::object_name}, "before", "after"));
    }
    auto* extra = make<Item>();
    const std::array intrinsic{ObjectStringAssignment{{extra->handle(), ObjectStringSlot::comment}, "", "comment"}};
    PreparedObjectFields prepared;
    EXPECT_FALSE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, {}, {}, {}, names, {}, intrinsic, prepared, error));
    EXPECT_FALSE(prepared.ready());
    EXPECT_NE(error.find("16 owners"), std::string::npos);
    EXPECT_TRUE(extra->comment.empty());
    for (size_t i = 0; i < 16; ++i) {
        EXPECT_EQ(kernel::objects().get_object_base(owned[i])->name.get(LanguageID::english), "before");
    }
    names.pop_back();
    ASSERT_TRUE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, {}, {}, {}, names, {}, intrinsic, prepared, error))
        << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(extra->comment, "comment");
}

TEST_F(ObjectTexts, IntrinsicTagLookupCannotCrossIntoTheNextTag)
{
    auto* first = make<Item>();
    auto* second = make<Item>();
    const std::array input{ObjectStringAssignment{{first->handle(), ObjectStringSlot::tag}, "", "tag_boundary_a"},
        ObjectStringAssignment{{second->handle(), ObjectStringSlot::tag}, "", "tag_boundary_b"}};
    PreparedObjectStrings prepared;
    ASSERT_TRUE(prepare_object_strings(input, kernel::services().generation(), prepared, error)) << error;
    ASSERT_TRUE(publish_object_strings(std::move(prepared)));
    const auto* lower = first->tag < second->tag ? first : second;
    EXPECT_EQ(kernel::objects().get_by_tag(lower->tag.view()), lower);
    EXPECT_EQ(kernel::objects().get_by_tag(lower->tag.view(), 1), nullptr);
    EXPECT_EQ(kernel::objects().get_by_tag(lower->tag.view(), 2), nullptr);
}

} // namespace

TEST_F(ObjectTexts, MixedSpatialFailuresPreserveAllPartitionsAndPriorPreparation)
{
    auto* item = make<Item>();
    ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(schema, item->handle()).storage, smalls::ValueStorage::propset);
    ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{0.0f}));
    const auto before = number(item->handle());
    auto desired = before;
    desired.integers = {42};
    const std::array spatial{ObjectSpatialAssignment{{item->handle(), ObjectSpatialField::position}, glm::vec3{0.0f}, glm::vec3{9.0f}}};
    const std::array intrinsic{ObjectStringAssignment{{item->handle(), ObjectStringSlot::comment}, "", "mixed comment"}};
    PreparedObjectFields prepared;
    ASSERT_TRUE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, before, desired, {}, {}, {}, intrinsic, spatial, prepared, error))
        << error;
    auto wrong = before;
    wrong.integers = {1};
    FieldEditFailure failure;
    EXPECT_FALSE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, wrong, desired, {}, {}, {}, intrinsic, spatial, prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{0.0f});
    EXPECT_EQ(number(item->handle()).integers, before.integers);
    EXPECT_TRUE(item->comment.empty());
    ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{1.0f}));
    EXPECT_FALSE(publish(prepared));
    EXPECT_TRUE(item->comment.empty());
    EXPECT_EQ(number(item->handle()).integers, before.integers);
    ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{0.0f}));
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{9.0f});
    EXPECT_EQ(number(item->handle()).integers, desired.integers);
    EXPECT_EQ(item->comment, "mixed comment");
}

TEST_F(ObjectTexts, MixedSpatialOwnersShareTheSixteenOwnerBound)
{
    std::vector<ObjectLocalizedTextAssignment> names;
    for (int i = 0; i < 16; ++i) {
        auto* item = make<Item>();
        item->name = text("before");
        names.push_back(localized({item->handle(), ObjectTextStorage::object_name}, "before", "after"));
    }
    auto* extra = make<Item>();
    ASSERT_TRUE(kernel::objects().components().set_position(extra->handle(), glm::vec3{0.0f}));
    const std::array spatial{ObjectSpatialAssignment{{extra->handle(), ObjectSpatialField::position}, glm::vec3{0.0f}, glm::vec3{9.0f}}};
    PreparedObjectFields prepared;
    EXPECT_FALSE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, {}, {}, {}, names, {}, {}, spatial, prepared, error));
    EXPECT_FALSE(prepared.ready());
    EXPECT_NE(error.find("16 owners"), std::string::npos);
    EXPECT_EQ(kernel::objects().components().find_spatial(extra->handle())->position, glm::vec3{0.0f});
    for (size_t i = 0; i < 16; ++i) {
        EXPECT_EQ(kernel::objects().get_object_base(owned[i])->name.get(LanguageID::english), "before");
    }
    names.pop_back();
    ASSERT_TRUE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, {}, {}, {}, names, {}, {}, spatial, prepared, error))
        << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(kernel::objects().components().find_spatial(extra->handle())->position, glm::vec3{9.0f});
    for (size_t i = 0; i < 15; ++i) {
        EXPECT_EQ(kernel::objects().get_object_base(owned[i])->name.get(LanguageID::english), "after");
    }
}

TEST_F(ObjectTexts, MixedSpawnConflictPreventsEveryPartitionAndPreservesPreparedToken)
{
    auto* item = make<Item>();
    const auto owner = item->handle();
    ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(schema, owner).storage, smalls::ValueStorage::propset);
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.set_position(owner, glm::vec3{0}));
    const std::array points{ObjectSpawnPoint{{1, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(owner, points));
    std::array<ObjectSpawnAssignment, 1> spawns;
    ASSERT_TRUE(capture_object_spawn_points(std::span{&owner, 1}, spawns, error));
    spawns[0].desired[0].position += glm::vec3{9};
    const auto before = number(owner);
    auto after = before;
    after.integers = {42};
    const std::array spatial{ObjectSpatialAssignment{{owner, ObjectSpatialField::position}, glm::vec3{0}, glm::vec3{9}}};
    const std::array intrinsic{ObjectStringAssignment{{owner, ObjectStringSlot::comment}, "", "moved"}};
    PreparedObjectFields prepared;
    ASSERT_TRUE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, before, after, {}, {}, {}, intrinsic, spatial, prepared, error, nullptr, spawns))
        << error;
    auto wrong = spawns;
    wrong[0].expected[0].orientation = 1;
    FieldEditFailure failure;
    EXPECT_FALSE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, before, after, {}, {}, {}, intrinsic, spatial, prepared, error, &failure, wrong));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    EXPECT_TRUE(prepared.ready());
    components.find_geometry(owner)->spawn_points[0].orientation = 1;
    EXPECT_FALSE(publish(prepared));
    EXPECT_EQ(components.find_spatial(owner)->position, glm::vec3{0});
    EXPECT_EQ(number(owner).integers, before.integers);
    EXPECT_TRUE(item->comment.empty());
    components.find_geometry(owner)->spawn_points[0].orientation = 0.5f;
    PreparedObjectFields moved{std::move(prepared)};
    EXPECT_FALSE(publish(prepared));
    ASSERT_TRUE(publish(moved));
    EXPECT_EQ(components.find_spatial(owner)->position, glm::vec3{9});
    EXPECT_EQ(components.find_geometry(owner)->spawn_points, spawns[0].desired);
    EXPECT_EQ(number(owner).integers, after.integers);
    EXPECT_EQ(item->comment, "moved");
}

TEST_F(ObjectTexts, SpawnOwnersShareMixedBudgetAndFailedTextPreparationCannotPublishSpawns)
{
    std::vector<ObjectLocalizedTextAssignment> names;
    for (int i = 0; i < 16; ++i) {
        auto* item = make<Item>();
        item->name = text("before");
        names.push_back(localized({item->handle(), ObjectTextStorage::object_name}, "before", "after"));
    }
    const auto owner = make<Item>()->handle();
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.set_position(owner, glm::vec3{0}));
    const std::array points{ObjectSpawnPoint{{1, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(owner, points));
    const std::array spawns{ObjectSpawnAssignment{owner, {points.begin(), points.end()}, {}}};
    PreparedObjectFields prepared;
    EXPECT_FALSE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, {}, {}, {}, names, {}, {}, {}, prepared, error, nullptr, spawns));
    EXPECT_NE(error.find("16 owners"), std::string::npos);
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(components.find_geometry(owner)->spawn_points.size(), 1u);
    names.pop_back();
    names[0].expected = "stale";
    EXPECT_FALSE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, {}, {}, {}, names, {}, {}, {}, prepared, error, nullptr, spawns));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(components.find_geometry(owner)->spawn_points.size(), 1u);
    names[0].expected = "before";
    ASSERT_TRUE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, {}, {}, {}, names, {}, {}, {}, prepared, error, nullptr, spawns))
        << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(components.find_geometry(owner)->spawn_points.empty());
    for (const auto& row : names) {
        EXPECT_EQ(kernel::objects().get_object_base(row.target.object)->name.get(LanguageID::english), "after");
    }
}

TEST_F(ObjectTexts, MixedInventoryPlacementRejectsEveryPartitionOnLateGridChange)
{
    auto* owner = make<Item>();
    auto* child = make<Item>();
    auto& components = kernel::objects().components();
    auto* shape = components.get_or_create_item_layout(child->handle());
    shape->inventory_width = shape->inventory_height = 1;
    auto* inventory = components.get_or_create_inventory(*owner, 2, 4, 4);
    ASSERT_TRUE(inventory->add_item(child));
    const InventoryPlacementTarget target{owner->handle(), child->handle()};
    InventoryPlacementAssignment placement;
    ASSERT_TRUE(capture_inventory_placements({&target, 1}, {&placement, 1}, error)) << error;
    placement.desired.x = 2;
    const auto object = owner->handle();
    ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(schema, object).storage, smalls::ValueStorage::propset);
    const auto before = number(object);
    auto after = before;
    after.integers = {42};
    const ObjectStringAssignment comment{{object, ObjectStringSlot::comment}, "", "Moved"};
    PreparedObjectFields prepared;
    ASSERT_TRUE(prepare_object_fields(kernel::runtime(), kernel::strings(), kernel::services().generation(),
        bindings, before, after, {}, {}, {}, {&comment, 1}, {}, prepared, error, nullptr, {}, {}, {&placement, 1}))
        << error;
    inventory->items[0].infinite = true;
    EXPECT_FALSE(publish(prepared));
    EXPECT_TRUE(owner->comment.empty());
    EXPECT_EQ(number(object).integers, before.integers);
    EXPECT_EQ(inventory->items[0].pos_x, placement.expected.x);
    inventory->items[0].infinite = false;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(owner->comment, "Moved");
    EXPECT_EQ(number(object).integers, after.integers);
    EXPECT_EQ(inventory->items[0].pos_x, placement.desired.x);
}

TEST_F(ObjectTexts, MixedRecordsPublishWithScalarAndTextAndRetainPriorPreparationOnFailure)
{
    auto& rt = kernel::runtime();
    auto* item = make<Item>();
    ASSERT_EQ(rt.get_or_create_propset_ref(schema, item->handle()).storage, smalls::ValueStorage::propset);
    auto expected = number(item->handle());
    auto desired = expected;
    desired.integers = {42};
    smalls::PropsetRecordBindings record_bindings;
    const smalls::PropsetFieldRequest request{schema, rt.get_struct_def(schema)->field_index("records")};
    ASSERT_TRUE(rt.describe_propset_records({&request, 1}, record_bindings, error)) << error;
    const smalls::PropsetRecordTarget target{item->handle()};
    smalls::RecordPage empty;
    ASSERT_TRUE(rt.capture_propset_record_arrays(record_bindings, {&target, 1}, {&empty, 1}, error)) << error;
    auto after = empty;
    after.total = after.count = 1;
    after.integers = {17};
    after.reals = {-0.0f};
    std::array records{smalls::PropsetRecordAssignment{item->handle(), 0, empty, after}};
    std::array intrinsic{ObjectStringAssignment{{item->handle(), ObjectStringSlot::comment}, "", "updated"}};
    PreparedObjectFields prepared;
    const auto prepare = [&] {
        return prepare_object_fields(rt, kernel::strings(), kernel::services().generation(), bindings,
            expected, desired, {}, {}, {}, intrinsic, {}, prepared, error, nullptr,
            {}, {}, {}, {}, {}, &record_bindings, records);
    };
    ASSERT_TRUE(prepare()) << error;
    EXPECT_EQ(number(item->handle()).integers, expected.integers);
    EXPECT_TRUE(item->comment.empty());
    smalls::RecordPage captured;
    ASSERT_TRUE(rt.capture_propset_record_arrays(record_bindings, {&target, 1}, {&captured, 1}, error)) << error;
    EXPECT_EQ(captured, empty);
    intrinsic[0].expected = "wrong";
    EXPECT_FALSE(prepare());
    EXPECT_TRUE(prepared.ready());
    intrinsic[0].expected.clear();
    records[0].expected = after;
    EXPECT_FALSE(prepare());
    EXPECT_TRUE(prepared.ready());
    ASSERT_TRUE(rt.capture_propset_record_arrays(record_bindings, {&target, 1}, {&captured, 1}, error)) << error;
    EXPECT_EQ(captured, empty);
    EXPECT_EQ(number(item->handle()).integers, expected.integers);
    EXPECT_TRUE(item->comment.empty());
    PreparedObjectFields moved{std::move(prepared)};
    ASSERT_TRUE(publish(moved));
    EXPECT_FALSE(publish(moved));
    EXPECT_EQ(number(item->handle()).integers, desired.integers);
    EXPECT_EQ(item->comment, "updated");
    ASSERT_TRUE(rt.capture_propset_record_arrays(record_bindings, {&target, 1}, {&captured, 1}, error)) << error;
    EXPECT_EQ(captured, after);
    EXPECT_TRUE(std::signbit(captured.reals[0]));
}

TEST_F(ObjectTexts, MixedRecordsShareOwnerBudgetWithText)
{
    auto& rt = kernel::runtime();
    auto* item = make<Item>();
    ASSERT_EQ(rt.get_or_create_propset_ref(schema, item->handle()).storage, smalls::ValueStorage::propset);
    smalls::PropsetRecordBindings record_bindings;
    const smalls::PropsetFieldRequest request{schema, rt.get_struct_def(schema)->field_index("records")};
    ASSERT_TRUE(rt.describe_propset_records({&request, 1}, record_bindings, error)) << error;
    const smalls::PropsetRecordTarget target{item->handle()};
    smalls::RecordPage empty;
    ASSERT_TRUE(rt.capture_propset_record_arrays(record_bindings, {&target, 1}, {&empty, 1}, error)) << error;
    const smalls::PropsetRecordAssignment record{item->handle(), 0, empty, empty};
    std::vector<ObjectStringAssignment> intrinsic;
    for (int i = 0; i < 16; ++i) {
        intrinsic.push_back({{make<Item>()->handle(), ObjectStringSlot::comment}, "", "changed"});
    }
    PreparedObjectFields prepared;
    EXPECT_FALSE(prepare_object_fields(rt, kernel::strings(), kernel::services().generation(), bindings,
        {}, {}, {}, {}, {}, intrinsic, {}, prepared, error, nullptr,
        {}, {}, {}, {}, {}, &record_bindings, {&record, 1}));
    EXPECT_NE(error.find("16 owners"), std::string::npos);
    EXPECT_FALSE(prepared.ready());
}
