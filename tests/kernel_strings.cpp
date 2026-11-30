#include "test_kernel_restore.hpp"
#include "test_nwn_root.hpp"

#include <gtest/gtest.h>

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/log.hpp>

#include <algorithm>
#include <array>
#include <type_traits>
#include <utility>
#include <vector>

TEST(KernelStrings, LoadTLk)
{
    nw::kernel::strings().load_dialog_tlk(nw::test::dedicated_dialog_tlk().value());
    nw::kernel::strings().load_custom_tlk(nw::test::dedicated_dialog_tlk().value());

    EXPECT_EQ(nw::kernel::strings().get(1000), "Silence");
    EXPECT_EQ(nw::kernel::strings().get(0x01001000), "Stay here and don't move until I return.");
    EXPECT_EQ(nw::kernel::strings().get(0xFFFFFFFF), "");

    nw::LocString test{1000};
    EXPECT_EQ(nw::kernel::strings().get(test), "Silence");
    test.add(nw::LanguageID::english, "Silencio");
    EXPECT_EQ(nw::kernel::strings().get(test), "Silencio");
}

TEST(KernelStrings, Intern)
{
    auto str = nw::kernel::strings().intern("This is a Test");
    EXPECT_EQ(str.view(), "This is a Test");

    auto str2 = nw::kernel::strings().get_interned("asdf;lkj");
    EXPECT_FALSE(str2);

    auto str3 = nw::kernel::strings().get_interned("This is a Test");
    EXPECT_TRUE(str3);
    EXPECT_EQ(str3, str);

    auto str4 = nw::kernel::strings().intern("");
    EXPECT_FALSE(str4);

    auto str5 = nw::kernel::strings().intern(0);
    EXPECT_TRUE(str5);
    EXPECT_EQ(str5.view(), "Bad Strref");
}

TEST(KernelStrings, TextRefResolution)
{
    nw::kernel::strings().load_dialog_tlk(nw::test::dedicated_dialog_tlk().value());

    nw::TextRef ref = nw::kernel::strings().make_text_ref(1000);
    EXPECT_EQ(nw::kernel::strings().get(ref), "Silence");

    EXPECT_TRUE(nw::kernel::strings().set_text(ref, nw::LanguageID::english, "Inline Silence"));
    EXPECT_EQ(nw::kernel::strings().get(ref), "Inline Silence");

    EXPECT_TRUE(nw::kernel::strings().set_text_override(ref, nw::LanguageID::english, "Runtime Silence"));
    EXPECT_EQ(nw::kernel::strings().get(ref), "Runtime Silence");

    nw::kernel::strings().clear_text_override(ref, nw::LanguageID::english);
    EXPECT_EQ(nw::kernel::strings().get(ref), "Inline Silence");

    nw::TextRef copy = nw::kernel::strings().clone_text_ref(ref);
    EXPECT_TRUE(nw::kernel::strings().set_text_override(copy, nw::LanguageID::english, "Copy Silence"));
    EXPECT_EQ(nw::kernel::strings().get(copy), "Copy Silence");
    EXPECT_EQ(nw::kernel::strings().get(ref), "Inline Silence");
}

TEST(KernelStrings, AuthoredInspectionResolutionDoesNotChangeGameplayText)
{
    auto& strings = nw::kernel::strings();
    nw::LocString authored;
    authored.add(nw::LanguageID::english, "");
    authored.add(nw::LanguageID::french, "Français");
    authored.add(nw::LanguageID::german, "Deutsch");
    EXPECT_EQ(strings.get_authored(authored, nw::LanguageID::english), "Français");
    EXPECT_EQ(strings.get_authored(authored, nw::LanguageID::german), "Deutsch");
    EXPECT_EQ(strings.get_authored(authored, nw::LanguageID::invalid), "");
    auto ref = strings.make_text_ref(authored);
    ASSERT_TRUE(strings.set_text_override(ref, nw::LanguageID::french, "Runtime"));
    EXPECT_EQ(strings.get_authored(ref, nw::LanguageID::french), "Français");
    EXPECT_EQ(strings.get(ref, nw::LanguageID::french), "Runtime");
    EXPECT_EQ(strings.get_authored(nw::TextRef{}, nw::LanguageID::english), "");
    strings.load_dialog_tlk(nw::test::dedicated_dialog_tlk().value());
    authored.set_strref(1000);
    EXPECT_EQ(strings.get_authored(authored, nw::LanguageID::french), "Français");
    EXPECT_EQ(strings.get_authored(authored, nw::LanguageID::english), "Silence");
    authored.add(nw::LanguageID::english, "Inline Silence");
    ref = strings.make_text_ref(authored);
    ASSERT_TRUE(strings.set_text_override(ref, nw::LanguageID::english, "Runtime Silence"));
    EXPECT_EQ(strings.get_authored(ref, nw::LanguageID::english), "Inline Silence");
    EXPECT_EQ(strings.get(ref, nw::LanguageID::english), "Runtime Silence");
    EXPECT_EQ(strings.get_authored(nw::LocString{}, nw::LanguageID::english), "");
}

namespace {

using namespace nw;
using namespace nw::kernel;

LocString text_value(std::string_view value)
{
    LocString result;
    result.add(LanguageID::english, value);
    return result;
}

class PreparedTextReferences : public ::testing::Test {
protected:
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        services().shutdown();
        services().create();
    }

    void TearDown() override { services().shutdown(); }
};

} // namespace

TEST(KernelStrings, RetainedTextStorageIncludesCapacityAfterRemoval)
{
    LocString text;
    EXPECT_EQ(text.retained_bytes(), 0u);
    ASSERT_TRUE(text.add(LanguageID::english, "tiny"));
    EXPECT_GE(text.retained_bytes(), sizeof(LocString::LocStringPair) + text.begin()->second.capacity() + 1);
    text.begin()->second.reserve(4096);
    const auto retained = text.retained_bytes();
    EXPECT_GE(retained, sizeof(LocString::LocStringPair) + 4097);
    text.remove(LanguageID::english);
    EXPECT_GE(text.retained_bytes(), sizeof(LocString::LocStringPair));
    EXPECT_LT(text.retained_bytes(), retained);
}

TEST_F(PreparedTextReferences, PublishesOwnedPostimagesAndPreservesIndependentOverrides)
{
    auto& service = strings();
    LocString original{1000};
    ASSERT_TRUE(original.add(LanguageID::english, "Original"));
    ASSERT_TRUE(original.add(LanguageID::french, ""));
    const auto source = service.make_text_ref(original);
    ASSERT_TRUE(service.set_text_override(source, LanguageID::english, "Runtime"));
    // Legacy storage accepts this variant even though English has no feminine
    // TLK. Preserving an existing override is separate from selected-write policy.
    ASSERT_TRUE(service.set_text_override(source, LanguageID::english, "Runtime feminine", true));
    PreparedTextRefs prepared;
    std::string error;
    TextRef first;
    TextRef second;
    {
        std::array replacements{
            TextRefReplacement{source, original},
            TextRefReplacement{TextRef{}, LocString{UINT32_MAX}}};
        ASSERT_TRUE(replacements[0].authored.add(LanguageID::english, "Updated"));
        ASSERT_TRUE(replacements[0].authored.add(LanguageID::french, "Féminin", true));
        ASSERT_TRUE(service.prepare_text_refs(replacements, prepared, error)) << error;
        ASSERT_TRUE(prepared.ready());
        ASSERT_EQ(prepared.references().size(), 2u);
        first = prepared.references()[0];
        second = prepared.references()[1];
        EXPECT_EQ(first.value, source.value + 1);
        EXPECT_EQ(second.value, source.value + 2);
        EXPECT_EQ(service.authored_text(first), nullptr);
        EXPECT_EQ(service.authored_text(second), nullptr);
        EXPECT_EQ(service.authoring_text_ref_count(), 0u);
        EXPECT_EQ(service.authoring_text_bytes(), 0u);
        replacements[0].authored.add(LanguageID::english, "Released input");
    }
    ASSERT_TRUE(service.publish_text_refs(std::move(prepared)));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(service.authoring_text_ref_count(), 2u);
    EXPECT_GT(service.authoring_text_bytes(), 0u);
    ASSERT_NE(service.authored_text(first), nullptr);
    EXPECT_EQ(service.authored_text(first)->get(LanguageID::english), "Updated");
    EXPECT_TRUE(service.authored_text(first)->contains(LanguageID::french));
    EXPECT_EQ(service.authored_text(first)->get(LanguageID::french), "");
    EXPECT_EQ(service.authored_text(first)->get(LanguageID::french, true), "Féminin");
    EXPECT_EQ(service.authored_text(first)->strref(), 1000u);
    EXPECT_EQ(service.get(first, LanguageID::english), "Runtime");
    EXPECT_EQ(service.get(first, LanguageID::english, true), "Runtime feminine");
    EXPECT_EQ(service.to_locstring(source), original);
    EXPECT_EQ(service.get(source, LanguageID::english), "Runtime");
    EXPECT_EQ(service.to_locstring(second), LocString{});
    EXPECT_EQ(prepared.references()[0], first);
    const auto bytes = service.authoring_text_bytes();
    EXPECT_FALSE(service.publish_text_refs(std::move(prepared)));
    EXPECT_EQ(service.authoring_text_ref_count(), 2u);
    EXPECT_EQ(service.authoring_text_bytes(), bytes);
}

TEST_F(PreparedTextReferences, DiscardDoesNotConsumeReferencesOrQuotaAndEmptyConsumesOnce)
{
    auto& service = strings();
    std::array replacements{TextRefReplacement{TextRef{}, text_value("Discarded")}};
    std::string error;
    TextRef proposed;
    {
        PreparedTextRefs prepared;
        ASSERT_TRUE(service.prepare_text_refs(replacements, prepared, error)) << error;
        proposed = prepared.references()[0];
    }
    EXPECT_EQ(service.authored_text(proposed), nullptr);
    EXPECT_EQ(service.authoring_text_ref_count(), 0u);
    EXPECT_EQ(service.authoring_text_bytes(), 0u);
    EXPECT_EQ(service.make_text_ref(), proposed);
    PreparedTextRefs empty;
    EXPECT_FALSE(service.publish_text_refs(std::move(empty)));
    ASSERT_TRUE(service.prepare_text_refs({}, empty, error)) << error;
    EXPECT_TRUE(empty.ready());
    EXPECT_TRUE(empty.references().empty());
    EXPECT_TRUE(service.publish_text_refs(std::move(empty)));
    EXPECT_FALSE(service.publish_text_refs(std::move(empty)));
    EXPECT_EQ(service.authoring_text_ref_count(), 0u);
    EXPECT_EQ(service.authoring_text_bytes(), 0u);
}

TEST_F(PreparedTextReferences, SameOutputReplacementIsAtomic)
{
    auto& service = strings();
    std::array replacements{TextRefReplacement{TextRef{}, text_value("First")}};
    PreparedTextRefs prepared;
    std::string error;
    ASSERT_TRUE(service.prepare_text_refs(replacements, prepared, error)) << error;
    const auto ref = prepared.references()[0];
    replacements[0].source = TextRef{UINT32_MAX};
    EXPECT_FALSE(service.prepare_text_refs(replacements, prepared, error));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.references()[0], ref);
    EXPECT_EQ(service.authored_text(ref), nullptr);
    replacements[0] = TextRefReplacement{TextRef{}, text_value("Replacement")};
    ASSERT_TRUE(service.prepare_text_refs(replacements, prepared, error)) << error;
    EXPECT_EQ(prepared.references()[0], ref);
    ASSERT_TRUE(service.publish_text_refs(std::move(prepared)));
    EXPECT_EQ(service.get(ref, LanguageID::english), "Replacement");
    EXPECT_EQ(service.authoring_text_ref_count(), 1u);
}

TEST_F(PreparedTextReferences, MovesAndSelfMoveTransferReadinessOnce)
{
    static_assert(!std::is_copy_constructible_v<PreparedTextRefs>);
    static_assert(std::is_nothrow_move_constructible_v<PreparedTextRefs>);
    static_assert(std::is_nothrow_move_assignable_v<PreparedTextRefs>);
    std::array replacements{TextRefReplacement{TextRef{}, text_value("Moved")}};
    PreparedTextRefs first;
    std::string error;
    ASSERT_TRUE(strings().prepare_text_refs(replacements, first, error)) << error;
    const auto ref = first.references()[0];
    PreparedTextRefs second{std::move(first)};
    EXPECT_FALSE(first.ready());
    EXPECT_TRUE(first.references().empty());
    EXPECT_FALSE(strings().publish_text_refs(std::move(first)));
    PreparedTextRefs third;
    third = std::move(second);
    EXPECT_FALSE(second.ready());
    auto& alias = third;
    third = std::move(alias);
    ASSERT_TRUE(third.ready());
    ASSERT_EQ(third.references().size(), 1u);
    EXPECT_EQ(third.references()[0], ref);
    ASSERT_TRUE(strings().publish_text_refs(std::move(third)));
    EXPECT_EQ(strings().get(ref, LanguageID::english), "Moved");
}

TEST_F(PreparedTextReferences, RejectsForeignReceiverWithoutConsumingPreparation)
{
    auto& service = strings();
    Strings foreign{service.allocator()};
    std::array replacements{TextRefReplacement{TextRef{}, text_value("Active")}};
    PreparedTextRefs prepared;
    std::string error;
    EXPECT_FALSE(foreign.prepare_text_refs(replacements, prepared, error));
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(service.prepare_text_refs(replacements, prepared, error)) << error;
    EXPECT_FALSE(foreign.publish_text_refs(std::move(prepared)));
    EXPECT_TRUE(prepared.ready());
    ASSERT_TRUE(service.publish_text_refs(std::move(prepared)));
    EXPECT_EQ(service.authoring_text_ref_count(), 1u);
    EXPECT_EQ(foreign.authoring_text_ref_count(), 0u);
}

TEST_F(PreparedTextReferences, ServiceReplacementRejectsOldTokenAndResetsQuota)
{
    std::array replacements{TextRefReplacement{TextRef{}, text_value("Old service")}};
    PreparedTextRefs prepared;
    std::string error;
    ASSERT_TRUE(strings().prepare_text_refs(replacements, prepared, error)) << error;
    ASSERT_TRUE(strings().publish_text_refs(std::move(prepared)));
    ASSERT_TRUE(strings().prepare_text_refs(replacements, prepared, error)) << error;
    const auto previous_generation = services().generation();
    services().shutdown();
    services().create();
    ASSERT_NE(services().generation(), previous_generation);
    EXPECT_FALSE(strings().publish_text_refs(std::move(prepared)));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(strings().authoring_text_ref_count(), 0u);
    EXPECT_EQ(strings().authoring_text_bytes(), 0u);
    EXPECT_EQ(strings().make_text_ref().value, 1u);
}

TEST_F(PreparedTextReferences, InterveningLegacyAppendRejectsBeforeMutation)
{
    std::array replacements{TextRefReplacement{TextRef{}, text_value("Prepared")}};
    PreparedTextRefs prepared;
    std::string error;
    ASSERT_TRUE(strings().prepare_text_refs(replacements, prepared, error)) << error;
    const auto ref = prepared.references()[0];
    // Deliberately violate the exclusive interval to exercise the size guard.
    EXPECT_EQ(strings().make_text_ref(text_value("Legacy")), ref);
    EXPECT_FALSE(strings().publish_text_refs(std::move(prepared)));
    EXPECT_EQ(strings().get(ref, LanguageID::english), "Legacy");
    EXPECT_EQ(strings().authoring_text_ref_count(), 0u);
    EXPECT_EQ(strings().authoring_text_bytes(), 0u);
}

TEST_F(PreparedTextReferences, RejectsMalformedStoredVariantsAndPreservesReadyOutput)
{
    std::array good{TextRefReplacement{TextRef{}, text_value("Original preparation")}};
    PreparedTextRefs prepared;
    std::string error;
    ASSERT_TRUE(strings().prepare_text_refs(good, prepared, error)) << error;
    const auto ref = prepared.references()[0];
    std::vector<LocString> invalid;
    invalid.push_back(text_value(std::string{"x\0y", 3}));
    invalid.push_back(text_value(std::string{"\xc0\xaf", 2}));
    invalid.push_back(text_value(std::string(16 * 1024 + 1, 'x')));
    invalid.push_back(text_value("Unknown locale"));
    invalid.back().begin()->first = 4000;
    invalid.push_back(text_value("Duplicate locale"));
    invalid.back().add(LanguageID::french, "French");
    (invalid.back().begin() + 1)->first = invalid.back().begin()->first;
    invalid.push_back(text_value("Unsorted locale"));
    invalid.back().add(LanguageID::french, "French");
    std::swap(invalid.back().begin()->first, (invalid.back().begin() + 1)->first);
    for (const auto& text : invalid) {
        std::array bad{TextRefReplacement{TextRef{}, text}};
        EXPECT_FALSE(strings().prepare_text_refs(bad, prepared, error));
        EXPECT_FALSE(error.empty());
        EXPECT_TRUE(prepared.ready());
        EXPECT_EQ(prepared.references()[0], ref);
        EXPECT_EQ(strings().authored_text(ref), nullptr);
        EXPECT_EQ(strings().authoring_text_ref_count(), 0u);
    }
    ASSERT_TRUE(strings().publish_text_refs(std::move(prepared)));
    EXPECT_EQ(strings().get(ref, LanguageID::english), "Original preparation");
}

TEST_F(PreparedTextReferences, RejectsInvalidOrOversizedPreservedOverrides)
{
    auto& service = strings();
    const auto invalid = service.make_text_ref();
    const auto oversized = service.make_text_ref();
    ASSERT_TRUE(service.set_text_override(invalid, LanguageID::french, std::string{"\xed\xa0\x80", 3}));
    ASSERT_TRUE(service.set_text_override(oversized, LanguageID::english, std::string(16 * 1024 + 1, 'x')));
    PreparedTextRefs prepared;
    std::string error;
    for (const auto source : {invalid, oversized, TextRef{UINT32_MAX}}) {
        std::array replacements{TextRefReplacement{source, text_value("Valid postimage")}};
        EXPECT_FALSE(service.prepare_text_refs(replacements, prepared, error));
        EXPECT_FALSE(prepared.ready());
        EXPECT_EQ(service.authoring_text_ref_count(), 0u);
        EXPECT_EQ(service.authoring_text_bytes(), 0u);
    }
    EXPECT_EQ(service.to_locstring(invalid, true).get(LanguageID::french), (std::string{"\xed\xa0\x80", 3}));
}

TEST_F(PreparedTextReferences, EnforcesBatchCountBytesAndRetainedCapacityBounds)
{
    PreparedTextRefs prepared;
    std::string error;
    std::vector<TextRefReplacement> replacements(text_ref_batch_limit + 1);
    EXPECT_FALSE(strings().prepare_text_refs(replacements, prepared, error));
    replacements.resize(text_ref_batch_limit);
    for (auto& row : replacements) {
        row.authored = text_value(std::string(16 * 1024, 'x'));
    }
    EXPECT_FALSE(strings().prepare_text_refs(replacements, prepared, error));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(strings().authoring_text_ref_count(), 0u);
    replacements.resize(1);
    replacements[0].authored = text_value("Small logical value with large retained capacity");
    replacements[0].authored.begin()->second.reserve(text_ref_batch_bytes_limit);
    EXPECT_FALSE(strings().prepare_text_refs(replacements, prepared, error));
    replacements.assign(text_ref_batch_limit, TextRefReplacement{TextRef{}, LocString{}});
    ASSERT_TRUE(strings().prepare_text_refs(replacements, prepared, error)) << error;
    EXPECT_EQ(prepared.references().size(), text_ref_batch_limit);
    ASSERT_TRUE(strings().publish_text_refs(std::move(prepared)));
    EXPECT_EQ(strings().authoring_text_ref_count(), text_ref_batch_limit);
}

TEST_F(PreparedTextReferences, PublishedEntryQuotaRejectsWithoutChargingOrBlockingLegacyLoads)
{
    std::vector<TextRefReplacement> replacements(text_ref_batch_limit);
    PreparedTextRefs prepared;
    std::string error;
    for (size_t published = 0; published < text_ref_authoring_count_limit;) {
        replacements.resize(std::min(text_ref_batch_limit, text_ref_authoring_count_limit - published));
        ASSERT_TRUE(strings().prepare_text_refs(replacements, prepared, error)) << error;
        ASSERT_TRUE(strings().publish_text_refs(std::move(prepared)));
        published += replacements.size();
        ASSERT_EQ(strings().authoring_text_ref_count(), published);
    }
    const auto bytes = strings().authoring_text_bytes();
    replacements.resize(1);
    EXPECT_FALSE(strings().prepare_text_refs(replacements, prepared, error));
    EXPECT_NE(error.find("count quota"), std::string::npos);
    EXPECT_EQ(strings().authoring_text_ref_count(), text_ref_authoring_count_limit);
    EXPECT_EQ(strings().authoring_text_bytes(), bytes);
    const auto legacy = text_value(std::string(16 * 1024 + 1, 'x'));
    const auto legacy_ref = strings().make_text_ref(legacy);
    EXPECT_EQ(legacy_ref.value, text_ref_authoring_count_limit + 1);
    EXPECT_EQ(strings().to_locstring(legacy_ref), legacy);
    ASSERT_TRUE(strings().prepare_text_refs({}, prepared, error)) << error;
    EXPECT_TRUE(strings().publish_text_refs(std::move(prepared)));
    EXPECT_EQ(strings().authoring_text_bytes(), bytes);
}

TEST_F(PreparedTextReferences, PublishedByteQuotaRejectsWithoutChargingAndDoesNotEvictReferences)
{
    const auto large = text_value(std::string(16 * 1024, 'x'));
    std::vector<TextRefReplacement> replacements(32, TextRefReplacement{TextRef{}, large});
    PreparedTextRefs prepared;
    std::string error;
    TextRef first;
    bool rejected = false;
    for (size_t i = 0; i <= text_ref_authoring_bytes_limit / (32 * 16 * 1024); ++i) {
        if (!strings().prepare_text_refs(replacements, prepared, error)) {
            rejected = true;
            break;
        }
        if (!first.valid()) { first = prepared.references()[0]; }
        ASSERT_TRUE(strings().publish_text_refs(std::move(prepared)));
    }
    ASSERT_TRUE(rejected);
    EXPECT_NE(error.find("byte quota"), std::string::npos);
    replacements.resize(1);
    rejected = false;
    for (size_t i = 0; i <= 32; ++i) {
        if (!strings().prepare_text_refs(replacements, prepared, error)) {
            rejected = true;
            break;
        }
        ASSERT_TRUE(strings().publish_text_refs(std::move(prepared)));
    }
    ASSERT_TRUE(rejected);
    const auto count = strings().authoring_text_ref_count();
    const auto bytes = strings().authoring_text_bytes();
    EXPECT_GT(count, 0u);
    EXPECT_LT(count, text_ref_authoring_count_limit);
    EXPECT_LE(bytes, text_ref_authoring_bytes_limit);
    EXPECT_LT(text_ref_authoring_bytes_limit - bytes, 17 * 1024u);
    EXPECT_NE(error.find("byte quota"), std::string::npos);
    EXPECT_FALSE(strings().prepare_text_refs(replacements, prepared, error));
    EXPECT_EQ(strings().authoring_text_ref_count(), count);
    EXPECT_EQ(strings().authoring_text_bytes(), bytes);
    EXPECT_EQ(strings().to_locstring(first), large);
    EXPECT_EQ(strings().make_text_ref(large).value, count + 1);
    EXPECT_EQ(strings().authoring_text_bytes(), bytes);
    ASSERT_TRUE(strings().prepare_text_refs({}, prepared, error)) << error;
    EXPECT_TRUE(strings().publish_text_refs(std::move(prepared)));
    EXPECT_EQ(strings().authoring_text_bytes(), bytes);
}
