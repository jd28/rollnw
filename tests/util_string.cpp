#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <nw/util/platform.hpp>
#include <nw/util/string.hpp>
#include <nw/util/utf8.hpp>

#include <array>

using namespace std::literals;

TEST(String, Utf8ScalarBoundariesAndMalformedSequences)
{
    for (const auto text : {""sv, "\0"sv, "\x7f"sv, "\xc2\x80"sv, "\xdf\xbf"sv,
             "\xe0\xa0\x80"sv, "\xed\x9f\xbf"sv, "\xee\x80\x80"sv, "\xef\xbf\xbf"sv,
             "\xf0\x90\x80\x80"sv, "\xf4\x8f\xbf\xbf"sv, "café 日本語 🎲"sv}) {
        EXPECT_TRUE(nw::string::valid_utf8(text));
    }
    EXPECT_TRUE(nw::string::valid_utf8({}));
    for (const auto text : {"\x80"sv, "\xc0\x80"sv, "\xc1\xbf"sv, "\xc2"sv,
             "\xc2\x7f"sv, "\xe0\x9f\xbf"sv, "\xe1\x80"sv, "\xed\xa0\x80"sv,
             "\xed\xbf\xbf"sv, "\xef\xbf"sv, "\xf0\x8f\xbf\xbf"sv,
             "\xf1\x80\x80"sv, "\xf4\x90\x80\x80"sv, "\xf5\x80\x80\x80"sv,
             "\xf8\x88\x80\x80\x80"sv, "\xff"sv}) {
        EXPECT_FALSE(nw::string::valid_utf8(text));
        EXPECT_FALSE(nw::string::valid_utf8("valid prefix"s + std::string{text}));
    }
}

TEST(String, Utf8MatchesStrictJsonAcceptance)
{
    const auto check = [](std::string_view text) {
        bool accepted = true;
        try {
            (void)nlohmann::json(text).dump();
        } catch (const nlohmann::json::exception&) {
            accepted = false;
        }
        return nw::string::valid_utf8(text) == accepted;
    };
    ASSERT_TRUE(check({}));
    // Exhaustive one- and two-byte inputs, including embedded NUL.
    std::array<char, 32> bytes{};
    for (uint32_t first = 0; first < 256; ++first) {
        bytes[0] = char(first);
        ASSERT_TRUE(check({bytes.data(), 1})) << first;
        for (uint32_t second = 0; second < 256; ++second) {
            bytes[1] = char(second);
            ASSERT_TRUE(check({bytes.data(), 2})) << first << ", " << second;
        }
    }
    // Fixed-seed byte corpus for longer/mixed sequences; reproducible everywhere.
    uint32_t seed = 0x17435abc;
    for (size_t sample = 0; sample < 16384; ++sample) {
        const size_t count = 3 + sample % 30;
        for (size_t i = 0; i < count; ++i) {
            seed = seed * 1664525u + 1013904223u;
            bytes[i] = char(seed >> 24);
        }
        ASSERT_TRUE(check({bytes.data(), count})) << sample;
    }
}

TEST(String, split)
{
    auto v = nw::string::split("a,b", ',');
    EXPECT_EQ(v[0], "a");
    EXPECT_EQ(v[1], "b");
}

TEST(String, join)
{
    std::vector<std::string> v{"a", "b", "c"};
    std::string s = nw::string::join(v, "::");
    EXPECT_EQ(s, "a::b::c");
}

TEST(String, NumericConversion)
{
    auto o1 = nw::string::from<double>("1.0");
    EXPECT_TRUE(o1);
    EXPECT_EQ(*o1, 1.0);

    o1 = nw::string::from<double>("abcdf");
    EXPECT_TRUE(!o1);

    auto o2 = nw::string::from<int32_t>("1");
    EXPECT_TRUE(o2);
    EXPECT_EQ(*o2, 1);

    auto o3 = nw::string::from<bool>("1");
    EXPECT_TRUE(o3);
    EXPECT_EQ(*o3, true);

    auto o4 = nw::string::from<int32_t>("0x10");
    EXPECT_TRUE(o4);
    EXPECT_EQ(*o4, 16);

    auto o5 = nw::string::from<int32_t>("0b11");
    EXPECT_TRUE(o5);
    EXPECT_EQ(*o5, 3);

    auto o6 = nw::string::from<int32_t>("0O777");
    EXPECT_TRUE(o6);
    EXPECT_EQ(*o6, 511);
}

TEST(String, trim)
{
    std::string s{"   a"};
    nw::string::ltrim_in_place(&s);
    EXPECT_EQ(s, "a");
    s = "a   ";
    nw::string::rtrim_in_place(&s);
    EXPECT_EQ(s, "a");
    s = "   a   ";
    nw::string::trim_in_place(&s);
    EXPECT_EQ(s, "a");
}

TEST(String, Comparisons)
{
    EXPECT_TRUE(nw::string::endswith("test.dds"sv, ".dds"));
    EXPECT_TRUE(nw::string::endswith("test.dds", ".dds"s));
    EXPECT_TRUE(nw::string::endswith("test.dds"s, ".dds"sv));
    EXPECT_TRUE(nw::string::endswith("test.dds"sv, ".dds"s));

    EXPECT_TRUE(nw::string::startswith("test.dds"sv, "test"));
    EXPECT_TRUE(nw::string::startswith("test.dds", "test"s));
    EXPECT_TRUE(nw::string::startswith("test.dds"s, "test"sv));
    EXPECT_TRUE(nw::string::startswith("test.dds"sv, "test"s));
}

TEST(String, Glob2Regex)
{
    auto match = [](std::string_view glob, const char* target) -> bool {
        auto re = nw::string::glob_to_regex(glob);
        return std::regex_match(target, re);
    };

    EXPECT_EQ(match("nwscript.nss", "nwscript.nss"), true);
    EXPECT_EQ(match("a", "b"), false);
    EXPECT_EQ(match("test.ut[cmti]*"s, "test.utc"), true);
    EXPECT_EQ(match("a?", "a"), false);
    EXPECT_EQ(match("a?", "ab"), true);
    EXPECT_EQ(match("a*b", "ab"), true);
    EXPECT_EQ(match("a*b", "acb"), true);
    EXPECT_EQ(match("a*b", "abc"), false);
    EXPECT_TRUE(match("*a*??????a?????????a???????????????",
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
}

TEST(String, ColorConversion)
{
    std::string test{"<c\x01\x11\xFE>"};
    auto s = nw::string::sanitize_colors(test);
    EXPECT_EQ(s, "<c0111FE>");
    auto ds = nw::string::desanitize_colors("<c0111FE>");
    EXPECT_EQ(ds, test);

    std::string test2{"<cab>"};
    auto s2 = nw::string::sanitize_colors(test2);
    EXPECT_EQ(s2, "<cab>");

    std::string test3{"<cabc>test</c>"};
    auto s3 = nw::string::sanitize_colors(test3);
    EXPECT_EQ(s3, "<c616263>test</c>");
    auto ds2 = nw::string::desanitize_colors("<c616263>test</c>");
    EXPECT_EQ(ds2, test3);
}

TEST(String, CompleteFileSuffix)
{
    EXPECT_EQ(nw::complete_file_suffix("archive.tar.gz"), ".tar.gz");
    EXPECT_EQ(nw::complete_file_suffix("archive.dlg.json"), ".dlg.json");
    EXPECT_EQ(nw::complete_file_suffix("archive"), "");
}
