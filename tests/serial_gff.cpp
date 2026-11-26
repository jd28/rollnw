#include <gtest/gtest.h>

#include <nw/log.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/serialization/gff_conversion.hpp>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstring>
#include <fstream>
#include <limits>
#include <utility>

using namespace std::literals;

TEST(Gff, Validation)
{
    nw::Gff g("test_data/user/development/nw_chicken.utc");
    EXPECT_TRUE(g.valid());
    auto top = g.toplevel();
    EXPECT_TRUE(top.size() > 0);

    EXPECT_TRUE(g.toplevel().has_field("TemplateResRef"));

    auto field = g.toplevel()["TemplateResRef"];
    EXPECT_TRUE(field.valid());
    EXPECT_EQ(field.name(), "TemplateResRef");
    EXPECT_EQ(field.type(), nw::SerializationType::resref);

    nw::Resref r;
    EXPECT_TRUE(field.get_to(r));
    EXPECT_EQ(r.view(), "nw_chicken");

    EXPECT_TRUE(top[0].valid());
    EXPECT_EQ(top[0].name(), "Deity");
}

TEST(Gff, ParseErrorMessage)
{
    nw::ResourceData data;
    data.name = {"bad"sv, nw::ResourceType::utc};

    nw::Gff g{std::move(data)};
    EXPECT_FALSE(g.valid());
    EXPECT_NE(g.error().find("header out of bounds"), std::string::npos);
}

TEST(Gff, IndirectFieldIndexBounds)
{
    nw::GffBuilder builder{"GFF"};
    builder.top.add_field("First", uint32_t{11}).add_field("Second", uint32_t{22});
    builder.build();

    for (uint32_t field_count : {0u, 2u}) {
        for (uint32_t field_index : {0u, 1u, 2u, std::numeric_limits<uint32_t>::max()}) {
            for (size_t position : {0u, 1u}) {
                SCOPED_TRACE(::testing::Message() << "count=" << field_count
                                                  << ", index=" << field_index << ", position=" << position);
                nw::ResourceData data;
                data.bytes = builder.to_byte_array();
                std::memcpy(data.bytes.data() + offsetof(nw::GffHeader, field_count), &field_count, sizeof(field_count));
                std::memcpy(data.bytes.data() + builder.header.field_idx_offset + position * sizeof(uint32_t),
                    &field_index, sizeof(field_index));

                nw::Gff g{std::move(data)};
                ASSERT_TRUE(g.valid());
                auto top = g.toplevel();
                ASSERT_EQ(top.size(), 2u);
                auto field = top[position];
                ASSERT_EQ(field.valid(), field_index < field_count);
                if (field.valid()) {
                    EXPECT_EQ(field.get<uint32_t>(), field_index == 0 ? 11u : 22u);
                }
                EXPECT_FALSE(top[2].valid());
            }
        }
    }
}

TEST(Gff, ListOffsetBounds)
{
    nw::GffBuilder builder{"GFF"};
    builder.top.add_list("List").push_back(1);
    builder.build();

    for (uint32_t byte_count : {0u, 4u, 8u}) {
        for (uint32_t offset : {1u, 8u, 0xfffffffcu, 0xffffffffu}) {
            SCOPED_TRACE(::testing::Message() << "bytes=" << byte_count << ", offset=" << offset);
            nw::ResourceData data;
            data.bytes = builder.to_byte_array();
            std::memcpy(data.bytes.data() + offsetof(nw::GffHeader, list_idx_count),
                &byte_count, sizeof(byte_count));
            std::memcpy(data.bytes.data() + builder.header.field_offset + offsetof(nw::GffFieldEntry, data_or_offset),
                &offset, sizeof(offset));

            nw::Gff g{std::move(data)};
            ASSERT_TRUE(g.valid());
            auto list = g.toplevel()["List"];
            ASSERT_TRUE(list.valid());
            EXPECT_EQ(list.size(), 0u);
            EXPECT_FALSE(list[0].valid());
        }
    }
}

TEST(Gff, ListSpanBounds)
{
    nw::GffBuilder builder{"GFF"};
    builder.top.add_list("Empty");
    builder.top.add_list("List").push_back(1);
    builder.build();

    for (uint32_t length : {0u, 1u, 2u, 0xffffffffu}) {
        SCOPED_TRACE(::testing::Message() << "length=" << length);
        nw::ResourceData data;
        data.bytes = builder.to_byte_array();
        // The empty list occupies the first word; the second list starts at word one.
        std::memcpy(data.bytes.data() + builder.header.list_idx_offset + sizeof(uint32_t),
            &length, sizeof(length));

        nw::Gff g{std::move(data)};
        ASSERT_TRUE(g.valid());
        EXPECT_EQ(g.toplevel()["Empty"].size(), 0u);
        EXPECT_FALSE(g.toplevel()["Empty"][0].valid());
        auto list = g.toplevel()["List"];
        ASSERT_TRUE(list.valid());
        EXPECT_EQ(list.size(), length);
        EXPECT_EQ(list[0].valid(), length == 1u);
        EXPECT_FALSE(list[1].valid());
        EXPECT_FALSE(list[std::numeric_limits<size_t>::max()].valid());
    }
}

TEST(Gff, Lists)
{
    nw::Gff g("test_data/user/development/nw_chicken.utc");
    EXPECT_TRUE(g.valid());
    auto top = g.toplevel();
    auto skills = top["SkillList"];
    EXPECT_TRUE(skills.valid());
    EXPECT_TRUE(skills.size() > 0);
    auto skillrank = skills[0];
    uint8_t val;
    EXPECT_TRUE(skillrank.valid());
    EXPECT_TRUE(skillrank["Rank"].get_to(val));
    EXPECT_EQ(val, 0);
    EXPECT_TRUE(skillrank["Rank"].get<uint8_t>());
    EXPECT_EQ(*skillrank["Rank"].get<uint8_t>(), 0);
    EXPECT_TRUE(top["ClassList"].valid());
    EXPECT_EQ(top["ClassList"].name(), "ClassList");
    EXPECT_EQ(top["ClassList"].size(), 1);
    EXPECT_TRUE(top["ClassList"][0].valid());
    EXPECT_TRUE(top["ClassList"][0]["Class"].valid());
    EXPECT_EQ(top["ClassList"][0]["Class"].name(), "Class");
    int32_t i32;
    EXPECT_TRUE(top["ClassList"][0]["Class"].get_to(i32));
    EXPECT_EQ(i32, 12);
    EXPECT_EQ(*top["ClassList"][0]["Class"].get<int32_t>(), 12);
    EXPECT_EQ(*top["ClassList"][0]["Class"].get<int64_t>(), 12);
}

TEST(Gff, IntegerPromotion)
{
    nw::Gff g("test_data/user/development/nw_chicken.utc");
    EXPECT_TRUE(g.valid());
    auto top = g.toplevel();
    EXPECT_EQ(*top["Int"].get<uint8_t>(), 3);
    EXPECT_FALSE(top["Int"].get<int8_t>());
    EXPECT_FALSE(top["Int"].get<int32_t>());
    EXPECT_EQ(*top["Int"].get<uint64_t>(), 3);
    EXPECT_EQ(*top["Int"].get<uint16_t>(), 3);
    EXPECT_TRUE(*top["Int"].get<bool>());
    EXPECT_FALSE(top["ClassList"][0]["Class"].get<uint8_t>());
    EXPECT_FALSE(top["ClassList"][0]["Class"].get<uint32_t>());
    EXPECT_FALSE(top["ClassList"][0]["Class"].get<int16_t>());
    EXPECT_TRUE(top["ClassList"][0]["Class"].get<int32_t>());
    EXPECT_TRUE(top["ClassList"][0]["Class"].get<int64_t>());
}

TEST(Gff, GffJsonConversion)
{
    nw::Gff g("test_data/user/development/nw_chicken.utc");
    EXPECT_TRUE(g.valid());
    auto j = nw::gff_to_gffjson(g);
    std::ofstream f{"tmp/nw_chicken.utc.json", std::ios_base::binary};
    f << std::setw(4) << j;
}

TEST(Gff, ObjectPoisoning)
{
    nw::Gff g("test_data/user/development/nw_chicken.utc");
    EXPECT_TRUE(g.valid());
    auto top = g.toplevel();
    int32_t nonextant;
    EXPECT_FALSE(top["thisdoesn't exist"][2000]["Or this"][1000000000]["Maybe this?"].get_to(nonextant));
}

TEST(GffBuilder, Construction)
{
    nw::GffBuilder oa("UTC");
    EXPECT_EQ(std::memcmp(oa.header.type, "UTC ", 4), 0);
    EXPECT_EQ(std::memcmp(oa.header.version, "V3.2", 4), 0);
}

TEST(GffBuilder, Labels)
{
    nw::GffBuilder oa("UTC");
    auto idx1 = oa.add_label("ThisIsTest1");
    oa.add_label("ThisIsTest2");
    oa.add_label("ThisIsTest3");
    auto idx4 = oa.add_label("ThisIsTest4");
    EXPECT_EQ(idx4, 3);
    auto idx1_2 = oa.add_label("ThisIsTest1");
    EXPECT_EQ(oa.labels.size(), 4);
    EXPECT_EQ(idx1, idx1_2);

    std::string s{"hello world"};
    int32_t i = 0;
    oa.top.add_field("temp", s)
        .add_field("another", i);

    auto& skills = oa.top.add_list("SkillList");
    for (int j = 0; j < 10; ++j) {
        skills.push_back(0x3432).add_field("Rank", j);
    }

    EXPECT_EQ(skills.size(), 10);
}

TEST(Gff, ListsNested)
{
    uint32_t temp = 0;
    nw::GffBuilder out{"GFF"};
    auto& list1 = out.top.add_list("list1");
    auto& str1 = list1.push_back(1).add_field("test1", temp);
    str1.add_field("hellow", 1);
    str1.add_field("this", "dfs"s);

    auto& list2 = str1.add_list("list2");
    list2.push_back(2).add_field("test2", temp);
    auto& list3 = out.top.add_list("list3");
    list3.push_back(3).add_field("test3", temp);

    out.build();
    EXPECT_EQ(out.struct_entries[0].field_count, 2u);
    EXPECT_EQ(out.struct_entries.size(), 4u);

    out.write_to("tmp/test.gff");

    nw::Gff in{"tmp/test.gff"};
    auto j = nw::gff_to_gffjson(in);
    std::ofstream f{"tmp/test.gffjson", std::ios::binary};
    f << std::setw(4) << j;
}

TEST(Gff, Read64BitAndSignedPromotion)
{
    nw::GffBuilder out{"GFF"};
    const int64_t expected_i64 = -0x123456789ABCDEF0LL;
    const uint64_t expected_u64 = 0xFEDCBA9876543210ULL;
    const double expected_f64 = -3.141592653589793;
    const int8_t expected_i8 = -42;
    const int16_t expected_i16 = -12345;

    out.top.add_field("i64", expected_i64)
        .add_field("u64", expected_u64)
        .add_field("f64", expected_f64)
        .add_field("i8", expected_i8)
        .add_field("i16", expected_i16);
    out.build();
    out.write_to("tmp/test_64bit.gff");

    nw::Gff in{"tmp/test_64bit.gff"};
    ASSERT_TRUE(in.valid());
    auto top = in.toplevel();

    int64_t got_i64 = 0;
    uint64_t got_u64 = 0;
    double got_f64 = 0.0;
    ASSERT_TRUE(top["i64"].get_to(got_i64));
    ASSERT_TRUE(top["u64"].get_to(got_u64));
    ASSERT_TRUE(top["f64"].get_to(got_f64));
    EXPECT_EQ(got_i64, expected_i64);
    EXPECT_EQ(got_u64, expected_u64);
    EXPECT_DOUBLE_EQ(got_f64, expected_f64);

    int32_t promoted_i8 = 0;
    int32_t promoted_i16 = 0;
    ASSERT_TRUE(top["i8"].get_to(promoted_i8));
    ASSERT_TRUE(top["i16"].get_to(promoted_i16));
    EXPECT_EQ(promoted_i8, static_cast<int32_t>(expected_i8));
    EXPECT_EQ(promoted_i16, static_cast<int32_t>(expected_i16));
}
