#include "server_rule_catalogue_fixtures.hpp"

#include <gtest/gtest.h>

#include <array>
#include <limits>

namespace {
using namespace rule_test;

void u32(std::string& bytes, size_t offset, uint32_t value)
{
    for (size_t i = 0; i < 4; ++i) {
        bytes[offset + i] = char((value >> (i * 8)) & 255);
    }
}

TEST(RuleCatalogueProtocol, Utf8TextRejectsAtomicBatchesWithoutChangingContentPolicy)
{
    auto source = pages();
    source.pages[0].strings[0] = "café 日本語 🎲";
    std::string bytes, error;
    ASSERT_TRUE(encode_rule_catalogue_pages({&source, 1}, {&bytes, 1}, error)) << error;
    const std::string_view wire{bytes};
    RuleCataloguePagesView decoded;
    ASSERT_TRUE(decode_rule_catalogue_pages({&wire, 1}, {&decoded, 1}, error)) << error;
    ASSERT_EQ(decoded, source);
    const std::array<std::string_view, 7> invalid{"\xc0\x80", "\xe0\x9f\xbf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf1\x80\x80", "\xff", {"\0x", 2}};
    for (const auto text : invalid) {
        SCOPED_TRACE(std::string{text});
        auto bad = source;
        bad.pages[0].strings[0] = text;
        const std::array input{source, bad};
        std::array<std::string, 2> output{"keep", "both"};
        EXPECT_FALSE(encode_rule_catalogue_pages(input, output, error));
        EXPECT_EQ(output, (std::array<std::string, 2>{"keep", "both"}));
        EXPECT_NE(error.find("[server/view-wire]"), error.npos);

        bad.pages[0].strings[0] = "utf8_" + std::string(text.size(), '~');
        std::string malformed;
        ASSERT_TRUE(encode_rule_catalogue_pages({&bad, 1}, {&malformed, 1}, error)) << error;
        const auto offset = malformed.find(bad.pages[0].strings[0]);
        ASSERT_NE(offset, malformed.npos);
        malformed.replace(offset + 5, text.size(), text);
        const std::array<std::string_view, 2> inputs{bytes, malformed};
        std::array results{source, source};
        EXPECT_FALSE(decode_rule_catalogue_pages(inputs, results, error));
        EXPECT_EQ(results, (std::array{source, source}));
        EXPECT_NE(error.find("[server/view-wire]"), error.npos);
    }
}

TEST(RuleCatalogueProtocol, StaticSchemasRejectRuntimeReferenceColumns)
{
    RuleCatalogueManifestView input{{7, 10, 1}, 9,
        {{"r", "p.R", PropsetClient::shared, LanguageID::invalid, 0, {{"key", "int", "int"}, {"target", "object", "object", DataValueType::object}}}}};
    std::string bytes = "prior", error;
    EXPECT_FALSE(encode_rule_catalogue_manifests({&input, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "prior");
    input.catalogues[0].columns[1].type = DataValueType::integer;
    ASSERT_TRUE(encode_rule_catalogue_manifests({&input, 1}, {&bytes, 1}, error));
    bytes[bytes.size() - 6] = char(DataValueType::object);
    const std::string_view wire = bytes;
    auto output = input;
    EXPECT_FALSE(decode_rule_catalogue_manifests({&wire, 1}, {&output, 1}, error));
    EXPECT_EQ(output, input);
}

TEST(RuleCatalogueProtocol, CanonicalVersionedLayoutAndOwnedRoundTrips)
{
    const RuleCatalogueManifestView input{{7, 10, 1}, 9,
        {{"r", "p.R", PropsetClient::shared, LanguageID::invalid, 2, {{"key", "int", "int"}}}}};
    std::string bytes, error;
    ASSERT_TRUE(encode_rule_catalogue_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    ASSERT_EQ(bytes.size(), 96u);
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNWV\1\0\14\0", 8));
    EXPECT_EQ(uint8_t(bytes[32]), 9);
    EXPECT_EQ(uint8_t(bytes[40]), 1);
    EXPECT_EQ(uint8_t(bytes[56]), 3);
    EXPECT_EQ(uint8_t(bytes[61]), 2);
    EXPECT_EQ(uint8_t(bytes[90]), 0);
    EXPECT_EQ(uint8_t(bytes[92]), 1);
    std::string_view wire = bytes;
    RuleCatalogueManifestView decoded;
    ASSERT_TRUE(decode_rule_catalogue_manifests({&wire, 1}, {&decoded, 1}, error)) << error;
    bytes.clear();
    EXPECT_EQ(decoded, input);

    const RuleCataloguePagesView source{{7, 11, 1}, 9, 10, {{1, 0, {-7, 42}}}};
    ASSERT_TRUE(encode_rule_catalogue_pages({&source, 1}, {&bytes, 1}, error)) << error;
    ASSERT_EQ(bytes.size(), 84u);
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNWV\1\0\15\0", 8));
    EXPECT_EQ(uint8_t(bytes[40]), 10);
    EXPECT_EQ(uint8_t(bytes[48]), 1);
    EXPECT_EQ(uint8_t(bytes[60]), 2);
    EXPECT_EQ(uint8_t(bytes[68]), 42);
    wire = bytes;
    RuleCataloguePagesView page;
    ASSERT_TRUE(decode_rule_catalogue_pages({&wire, 1}, {&page, 1}, error)) << error;
    bytes.clear();
    EXPECT_EQ(page, source);
    ASSERT_TRUE(validate_rule_catalogue_pages(decoded, requests(source), page, error)) << error;
}

TEST(RuleCatalogueProtocol, AllPrimitiveColumnsFixedArraysAndFinalEmptyPages)
{
    auto metadata = manifest();
    std::string bytes, error;
    ASSERT_TRUE(encode_rule_catalogue_manifests({&metadata, 1}, {&bytes, 1}, error)) << error;
    std::string_view wire = bytes;
    RuleCatalogueManifestView decoded;
    ASSERT_TRUE(decode_rule_catalogue_manifests({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, metadata);
    auto input = pages();
    input.pages.push_back(pages(2).pages[0]);
    ASSERT_TRUE(encode_rule_catalogue_pages({&input, 1}, {&bytes, 1}, error)) << error;
    wire = bytes;
    RuleCataloguePagesView result;
    ASSERT_TRUE(decode_rule_catalogue_pages({&wire, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result, input);
    ASSERT_TRUE(validate_rule_catalogue_pages(decoded, requests(input), result, error)) << error;
    decoded.catalogues[0].total = 0;
    input.pages = {{1, 0}};
    ASSERT_TRUE(validate_rule_catalogue_pages(decoded, requests(input), input, error)) << error;
    decoded.catalogues.clear();
    ASSERT_TRUE(validate_rule_catalogue_manifests({&decoded, 1}, error)) << error;
    EXPECT_FALSE(validate_rule_catalogue_pages(decoded, requests(input), input, error));
}

TEST(RuleCatalogueProtocol, TruncatedMalformedAndOversizedWirePreservesEntireOutputBatch)
{
    const RuleCatalogueManifestView input{{7, 10, 1}, 9,
        {{"r", "p.R", PropsetClient::shared, LanguageID::invalid, 2, {{"key", "int", "int"}}}}};
    std::string bytes, error;
    ASSERT_TRUE(encode_rule_catalogue_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    std::array<RuleCatalogueManifestView, 2> output{manifest(), manifest()};
    const auto prior = output;
    const auto reject = [&](std::string_view bad) {
        const std::array<std::string_view, 2> inputs{bytes, bad};
        EXPECT_FALSE(decode_rule_catalogue_manifests(inputs, output, error));
        EXPECT_EQ(output, prior);
    };
    for (size_t count = 0; count < bytes.size(); ++count) {
        reject(std::string_view{bytes}.substr(0, count));
    }
    for (size_t offset : {40u, 44u, 49u, 57u, 61u, 65u, 69u, 76u, 83u, 92u}) {
        auto bad = bytes;
        u32(bad, offset, UINT32_MAX);
        // LanguageID::invalid is the supported language-independent sentinel.
        if (offset == 57) { u32(bad, offset, 99); }
        reject(bad);
    }
    for (size_t offset : {0u, 4u, 6u, 7u, 48u, 56u, 90u, 91u}) {
        auto bad = bytes;
        bad[offset] = '\xff';
        reject(bad);
    }
    auto trailing = bytes + 'x';
    reject(trailing);
    reject(std::string(rule_catalogue_view_bytes_limit + 1, 'x'));

    const RuleCataloguePagesView source{{7, 11, 1}, 9, 10, {{1, 0, {-7, 42}, {1.0f}, {1}, {"ok"}}}};
    ASSERT_TRUE(encode_rule_catalogue_pages({&source, 1}, {&bytes, 1}, error)) << error;
    RuleCataloguePagesView page = pages();
    const auto before = page;
    const auto reject_page = [&](std::string_view bad) {
        EXPECT_FALSE(decode_rule_catalogue_pages({&bad, 1}, {&page, 1}, error));
        EXPECT_EQ(page, before);
    };
    for (size_t count = 0; count < bytes.size(); ++count) {
        reject_page(std::string_view{bytes}.substr(0, count));
    }
    for (size_t offset : {48u, 52u, 56u, 60u, 72u, 80u, 85u, 89u}) {
        auto bad = bytes;
        u32(bad, offset, UINT32_MAX);
        reject_page(bad);
    }
    auto bad = bytes;
    u32(bad, 76, 0x7f800000); // Nonfinite float.
    reject_page(bad);
    bad = bytes;
    bad[84] = 2; // Noncanonical bool.
    reject_page(bad);
    bad = bytes;
    bad[93] = '\xff'; // Invalid UTF-8.
    reject_page(bad);
}

TEST(RuleCatalogueProtocol, RejectsInvalidMetadataAndUncorrelatedOrMisShapedValues)
{
    const auto valid = manifest();
    std::string error;
    for (int mode = 0; mode < 13; ++mode) {
        auto bad = valid;
        auto& row = bad.catalogues[0];
        switch (mode) {
        case 0:
            bad.generation = 0;
            break;
        case 1:
            row.name.clear();
            break;
        case 2:
            row.schema.assign(257, 'x');
            break;
        case 3:
            row.clients = static_cast<PropsetClient>(0);
            break;
        case 4:
            row.total = 65537;
            break;
        case 5:
            row.columns.clear();
            break;
        case 6:
            row.columns[0].type = DataValueType::string;
            break;
        case 7:
            row.columns[0].fixed_array = true;
            break;
        case 8:
            row.columns[1].extent = 2;
            break;
        case 9:
            row.columns[1].offset = 1;
            break;
        case 10:
            row.columns[1].name = row.columns[0].name;
            break;
        case 11:
            row.columns[5].extent = 129;
            break;
        case 12:
            bad.catalogues.push_back(row);
            break;
        }
        EXPECT_FALSE(validate_rule_catalogue_manifests({&bad, 1}, error)) << mode;
    }
    auto input = pages();
    const auto requested = requests(input);
    for (int mode = 0; mode < 13; ++mode) {
        auto bad = input;
        switch (mode) {
        case 0:
            bad.context.world = 8;
            break;
        case 1:
            bad.generation = 10;
            break;
        case 2:
            bad.manifest_subscription = 9;
            break;
        case 3:
            bad.context.sequence = 0;
            break;
        case 4:
            bad.pages[0].catalogue = 2;
            break;
        case 5:
            bad.pages[0].page = 1;
            break;
        case 6:
            bad.pages[0].integers.pop_back();
            break;
        case 7:
            bad.pages[0].reals.push_back(0);
            break;
        case 8:
            bad.pages[0].booleans[0] = 2;
            break;
        case 9:
            bad.pages[0].strings[0] = std::string("x\0y", 3);
            break;
        case 10:
            bad.pages[0].integers[1] = bad.pages[0].integers[0];
            break;
        case 11:
            bad.pages.push_back(bad.pages[0]);
            break;
        case 12:
            bad.pages[0].strings[128].assign(Resref::maximum_size + 1, 'x');
            break;
        }
        EXPECT_FALSE(validate_rule_catalogue_pages(valid, requested, bad, error)) << mode;
    }
    input.pages.push_back(pages(1).pages[0]);
    input.pages[1].integers[0] = input.pages[0].integers[0];
    EXPECT_FALSE(validate_rule_catalogue_pages(valid, requests(input), input, error));
    EXPECT_NE(error.find("Repeated rule catalogue key"), error.npos) << error;
    auto reversed = requested;
    ++reversed[0].generation;
    EXPECT_FALSE(validate_rule_catalogue_pages(valid, reversed, pages(), error));
}

TEST(RuleCatalogueProtocol, EnforcesBatchAndAggregateStorageLimitsBeforePublication)
{
    const auto metadata = manifest();
    std::array<RuleCatalogueManifestView, 17> manifests;
    manifests.fill(metadata);
    std::array<std::string, 17> output;
    output.fill("preserved");
    std::string error;
    EXPECT_FALSE(encode_rule_catalogue_manifests(manifests, output, error));
    EXPECT_EQ(output[0], "preserved");
    ASSERT_TRUE(encode_rule_catalogue_manifests({manifests.data(), 16}, {output.data(), 16}, error)) << error;
    auto large = pages();
    for (auto& value : large.pages[0].strings) {
        value.assign(16 * 1024, 'x');
    }
    std::string bytes = "preserved";
    EXPECT_FALSE(encode_rule_catalogue_pages({&large, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, "preserved");
    EXPECT_NE(error.find("storage limit"), error.npos) << error;
}
} // namespace
