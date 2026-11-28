#include <nw/server/propset_replication.hpp>

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <iomanip>
#include <limits>
#include <sstream>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::smalls;

PropsetManifest manifest()
{
    return {7, 9, {{"p.S", ObjectType::creature, {{"x", PropsetPrimitive::integer, PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "int"}}}}}}};
}

void u32(std::string& bytes, size_t offset, uint32_t value)
{
    for (size_t i = 0; i < 4; ++i) {
        bytes[offset + i] = static_cast<char>((value >> (i * 8)) & 255);
    }
}

TEST(PropsetManifestProtocol, ResourceActionsAreVersionedBoundedAndAtomic)
{
    auto input = manifest();
    input.record_schemas = {{"p.Row", {{"value", "int", "int", DataValueType::integer}}}};
    input.schemas[0].fields = {{"rows", PropsetPrimitive::integer, PropsetFieldShape::record_array, 0, 128, {}, 1}};
    input.resource_preparations = {{"append_source", 1, 1}};
    std::string error, encoded;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&encoded, 1}, error)) << error;
    EXPECT_EQ(encoded[4], 1);
    std::string_view wire = encoded;
    PropsetManifest output;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    for (size_t size = 0; size < encoded.size(); ++size) {
        wire = std::string_view{encoded}.substr(0, size);
        EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    auto downgraded = encoded;
    downgraded[4] = 9;
    wire = downgraded;
    EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error));
    EXPECT_EQ(output, input);
    for (int mode = 0; mode < 9; ++mode) {
        SCOPED_TRACE(mode);
        auto invalid = input;
        auto& action = invalid.resource_preparations[0];
        if (mode == 0) { action.name.clear(); }
        if (mode == 1) { action.name.assign(257, 'a'); }
        if (mode == 2) { action.name = std::string{"a\0b", 3}; }
        if (mode == 3) { action.name = std::string(1, char(0xff)); }
        if (mode == 4) { action.schema = 2; }
        if (mode == 5) { action.field = 0; }
        if (mode == 6) { invalid.resource_preparations.push_back(action); }
        if (mode == 7) { invalid.resource_preparations.push_back({"other", 1, 1}); }
        if (mode == 8) { invalid.schemas[0].fields = manifest().schemas[0].fields; }
        std::string preserved = "unchanged";
        EXPECT_FALSE(encode_propset_manifests({&invalid, 1}, {&preserved, 1}, error));
        EXPECT_EQ(preserved, "unchanged");
    }
    input.resource_preparations.clear();
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&encoded, 1}, error)) << error;
    EXPECT_EQ(encoded[4], 1);
}

TEST(PropsetManifestProtocol, ResourceArraysRequireVersionElevenAndDynamicShape)
{
    auto input = manifest();
    input.schemas[0].fields = {{"resources", PropsetPrimitive::resref, PropsetFieldShape::dynamic_array,
        0, 1024, {{PropsetTypeKind::primitive, "core.types.ResRef"}}}};
    std::string encoded, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&encoded, 1}, error)) << error;
    ASSERT_EQ(encoded[4], 1);
    std::string_view wire = encoded;
    PropsetManifest output;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    for (size_t count = 0; count < encoded.size(); ++count) {
        wire = std::string_view{encoded}.substr(0, count);
        EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    for (int version : {8, 9, 10}) {
        auto invalid = encoded;
        invalid[4] = char(version);
        wire = invalid;
        EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    for (int mode = 0; mode < 4; ++mode) {
        auto invalid = input;
        auto& field = invalid.schemas[0].fields[0];
        if (mode == 0) {
            field.shape = PropsetFieldShape::scalar;
            field.extent = field.total_limit = 1;
        }
        if (mode == 1) {
            field.shape = PropsetFieldShape::fixed_array;
            field.extent = field.total_limit = 2;
        }
        if (mode == 2) { field.types[0].name = "string"; }
        if (mode == 3) { field.primitive = static_cast<PropsetPrimitive>(4); }
        std::string preserved = "unchanged";
        EXPECT_FALSE(encode_propset_manifests({&invalid, 1}, {&preserved, 1}, error));
        EXPECT_EQ(preserved, "unchanged");
    }
}

TEST(PropsetBaselineProtocol, ResourceValuesAreVersionedOwnedAndBounded)
{
    const ObjectHandle owner{ObjectID{3}, ObjectType::creature, 1};
    PropsetBaseline input{7, 9, 11};
    input.fields = {{{owner, 1, 1}, PropsetPrimitive::resref, true, 3, 0, 0, 3},
        {{owner, 1, 2}, PropsetPrimitive::integer, true, 1, 0, 0, 1}};
    input.resources = {"bell", "bell", ""};
    input.integers = {-3};
    std::string encoded, error;
    ASSERT_TRUE(encode_propset_baselines({&input, 1}, {&encoded, 1}, error)) << error;
    ASSERT_EQ(encoded[4], 1);
    std::string_view wire = encoded;
    PropsetBaseline output;
    ASSERT_TRUE(decode_propset_baselines({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    for (size_t count = 0; count < encoded.size(); ++count) {
        wire = std::string_view{encoded}.substr(0, count);
        EXPECT_FALSE(decode_propset_baselines({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    auto old = encoded;
    old[4] = 2;
    wire = old;
    EXPECT_FALSE(decode_propset_baselines({&wire, 1}, {&output, 1}, error));
    EXPECT_EQ(output, input);
    for (int mode = 0; mode < 6; ++mode) {
        auto invalid = input;
        if (mode == 0) { invalid.resources[0].assign(Resref::maximum_size + 1, 'a'); }
        if (mode == 1) { invalid.resources[0] = std::string{"a\0b", 3}; }
        if (mode == 2) { invalid.resources[0] = std::string(1, char(0xff)); }
        if (mode == 3) { invalid.resources.push_back("unused"); }
        if (mode == 4) { invalid.fields[0].offset = 1; }
        if (mode == 5) { invalid.resources.pop_back(); }
        std::string preserved = "unchanged";
        EXPECT_FALSE(encode_propset_baselines({&invalid, 1}, {&preserved, 1}, error));
        EXPECT_EQ(preserved, "unchanged");
    }
    for (bool present : {false, true}) {
        auto empty = input;
        empty.fields.resize(1);
        empty.fields[0].present = present;
        empty.fields[0].total = empty.fields[0].count = 0;
        empty.resources.clear();
        empty.integers.clear();
        ASSERT_TRUE(encode_propset_baselines({&empty, 1}, {&encoded, 1}, error)) << error;
        EXPECT_EQ(encoded[4], 1);
        wire = encoded;
        ASSERT_TRUE(decode_propset_baselines({&wire, 1}, {&output, 1}, error)) << error;
        EXPECT_EQ(output, empty);
    }
    input.fields.clear();
    input.integers.clear();
    input.resources.assign(128 * 128, std::string(Resref::maximum_size, 'a'));
    for (uint32_t i = 0; i < 128; ++i) {
        const ObjectHandle object{ObjectID{3 + i / 8}, ObjectType::creature, 1};
        input.fields.push_back({{object, 1, 1}, PropsetPrimitive::resref, true, 1024, (i % 8) * 128, i * 128, 128});
    }
    std::string preserved = "unchanged";
    EXPECT_FALSE(encode_propset_baselines({&input, 1}, {&preserved, 1}, error));
    EXPECT_EQ(preserved, "unchanged");
}

TEST(PropsetManifestProtocol, ObjectColumnsUseCurrentLayoutAndRejectDowngrades)
{
    auto input = manifest();
    input.views = {{"relations", {}, 0, {3, "other.Relations", {{"targets", "object[2]", "object", DataValueType::object, true, 2}}, {}}}};
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNPS\1\0\1\0", 8));
    PropsetManifest output;
    const std::string_view wire = bytes;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    for (const auto version : {4, 5, 6}) {
        bytes[4] = char(version);
        EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
        EXPECT_NE(error.find("Invalid propset manifest version/kind"), error.npos) << error;
    }
    bytes[4] = 1;
    for (size_t end = 0; end < bytes.size(); ++end) {
        const auto truncated = wire.substr(0, end);
        EXPECT_FALSE(decode_propset_manifests({&truncated, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    auto invalid = input;
    invalid.views[0].records.columns[0].type = DataValueType{6};
    std::string retained = "prior";
    EXPECT_FALSE(encode_propset_manifests({&invalid, 1}, {&retained, 1}, error));
    EXPECT_EQ(retained, "prior");
}

TEST(PropsetManifestProtocol, CanonicalLayoutAndOwnedRoundTrip)
{
    const auto input = manifest();
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests(std::span{&input, 1}, std::span{&bytes, 1}, error)) << error;
    ASSERT_EQ(bytes.size(), 83);
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNPS\1\0\1\0", 8));
    EXPECT_EQ(static_cast<uint8_t>(bytes[8]), 7);
    EXPECT_EQ(static_cast<uint8_t>(bytes[16]), 9);
    EXPECT_EQ(static_cast<uint8_t>(bytes[28]), 1);
    EXPECT_EQ(static_cast<uint8_t>(bytes[39]), uint8_t(ObjectType::creature));
    EXPECT_EQ(bytes.substr(72, 3), "int");
    std::string_view wire = bytes;
    PropsetManifest output;
    ASSERT_TRUE(decode_propset_manifests(std::span{&wire, 1}, std::span{&output, 1}, error)) << error;
    bytes.clear();
    EXPECT_EQ(output, input);
}

TEST(PropsetManifestProtocol, NamedViewsHaveVersionedCanonicalMembershipAndNoLocalBindings)
{
    auto input = manifest();
    input.views = {{"status", {{1, 1, PropsetClient::shared}}}};
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNPS\1\0\1\0", 8));
    EXPECT_EQ(bytes.size(), 108);
    EXPECT_EQ(static_cast<uint8_t>(bytes[75]), 1); // View count follows schema rows.
    EXPECT_EQ(bytes.substr(83, 6), "status");
    EXPECT_EQ(static_cast<uint8_t>(bytes[95]), 1);  // Schema ID.
    EXPECT_EQ(static_cast<uint8_t>(bytes[99]), 1);  // Field ID.
    EXPECT_EQ(static_cast<uint8_t>(bytes[103]), 3); // Shared mask.
    const std::string_view wire = bytes;
    PropsetManifest output;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << error;
    bytes.clear();
    EXPECT_EQ(output, input);
    const PropsetViewSelection selected{{ObjectID{3}, ObjectType::creature, 7}, 1, PropsetClient::game, 12, 128};
    PropsetCaptureRequest request;
    ASSERT_TRUE(select_propset_views(output, 11, {&selected, 1}, request, error)) << error;
    EXPECT_EQ(request, (PropsetCaptureRequest{7, 9, 11, {{{selected.owner, 1, 1}, 0, 1}}}));
}

TEST(PropsetManifestProtocol, NamedViewWireRejectsTruncationBadCountsAndDanglingMembersAtomically)
{
    auto input = manifest();
    input.views = {{"status", {{1, 1, PropsetClient::shared}}}};
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    auto output = manifest();
    const auto before = output;
    for (size_t count = 0; count < bytes.size(); ++count) {
        const std::string_view wire{bytes.data(), count};
        EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << count;
        EXPECT_EQ(output, before);
    }
    for (size_t offset : {75u, 79u, 91u, 95u, 99u}) {
        auto invalid = bytes;
        u32(invalid, offset, UINT32_MAX);
        const std::string_view wire = invalid;
        EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << offset;
        EXPECT_EQ(output, before);
    }
    for (size_t offset : {83u, 103u}) { // UTF-8/name and audience.
        for (const char value : {'\0', '\xff'}) {
            auto invalid = bytes;
            invalid[offset] = value;
            const std::string_view wire = invalid;
            EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error));
            EXPECT_EQ(output, before);
        }
    }
    auto empty = bytes.substr(0, 79);
    u32(empty, 75, 0); // Missing the required resource-preparation table.
    const std::string_view empty_wire = empty;
    EXPECT_FALSE(decode_propset_manifests({&empty_wire, 1}, {&output, 1}, error));
    bytes.push_back(0);
    const std::string_view trailing = bytes;
    EXPECT_FALSE(decode_propset_manifests({&trailing, 1}, {&output, 1}, error));
    EXPECT_EQ(output, before);
}

TEST(PropsetManifestProtocol, NamedViewsRejectInvalidMembershipBeforeSelectionOrBatchPublication)
{
    auto valid = manifest();
    valid.views = {{"status", {{1, 1, PropsetClient::shared}}}};
    const PropsetViewSelection selected{{ObjectID{3}, ObjectType::creature, 7}, 1};
    PropsetCaptureRequest request{123, 456, 7, {}};
    const auto prior = request;
    for (int mode = 0; mode < 11; ++mode) {
        auto bad = valid;
        auto& view = bad.views[0];
        switch (mode) {
        case 0:
            view.name.clear();
            break;
        case 1:
            view.name.assign(257, 'a');
            break;
        case 2:
            view.fields.clear();
            break;
        case 3:
            view.fields[0].schema = 0;
            break;
        case 4:
            view.fields[0].schema = 2;
            break;
        case 5:
            view.fields[0].field = 0;
            break;
        case 6:
            view.fields[0].field = 2;
            break;
        case 7:
            view.fields[0].clients = static_cast<PropsetClient>(4);
            break;
        case 8:
            view.fields.push_back(view.fields[0]);
            break;
        case 9:
            bad.views.push_back(view);
            break;
        case 10:
            bad.views.push_back({"earlier", view.fields});
            break;
        }
        const std::array inputs{valid, bad};
        std::array<std::string, 2> outputs{"old-first", "old-second"};
        const auto before = outputs;
        std::string error;
        EXPECT_FALSE(encode_propset_manifests(inputs, outputs, error)) << mode;
        EXPECT_EQ(outputs, before);
        EXPECT_FALSE(select_propset_views(bad, 7, {&selected, 1}, request, error)) << mode;
        EXPECT_EQ(request, prior);
        EXPECT_NE(error.find("server/propset-wire"), std::string::npos) << error;
    }
}

TEST(PropsetManifestProtocol, NamedViewsBoundTotalMembersAndReuseTheManifestByteBudget)
{
    auto input = manifest();
    auto& fields = input.schemas[0].fields;
    const auto sample = fields[0];
    fields.clear();
    for (uint32_t i = 0; i < 16; ++i) {
        auto field = sample;
        field.name = "f" + std::to_string(100 + i);
        fields.push_back(std::move(field));
    }
    for (uint32_t i = 0; i < 256; ++i) {
        PropsetInformationView view{"v" + std::to_string(1000 + i), {}};
        for (uint32_t f = 1; f <= 16; ++f) {
            view.fields.push_back({1, f, PropsetClient::shared});
        }
        input.views.push_back(std::move(view));
    }
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    RecordProperty("manifest_4096_view_members_bytes", bytes.size());
    const std::string_view wire = bytes;
    PropsetManifest decoded;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, input);
    auto extra = sample;
    extra.name = "f999";
    input.schemas[0].fields.push_back(extra);
    input.views.back().fields.push_back({1, 17, PropsetClient::shared});
    EXPECT_FALSE(validate_propset_manifests({&input, 1}, error));
    input.views.back().fields.pop_back();
    input.views.push_back({"v9999", {{1, 1, PropsetClient::shared}}});
    EXPECT_FALSE(validate_propset_manifests({&input, 1}, error));
    input.views.pop_back();
    input.schemas[0].fields.clear();
    for (uint32_t i = 0; i < 4096; ++i) {
        auto field = sample;
        field.name = "f" + std::to_string(10000 + i) + std::string(23, 'x');
        input.schemas[0].fields.push_back(std::move(field));
    }
    EXPECT_FALSE(validate_propset_manifests({&input, 1}, error)); // Metadata shares one 256 KiB wire budget.
    input.views.clear();
    EXPECT_TRUE(validate_propset_manifests({&input, 1}, error)) << error;
}

TEST(PropsetManifestProtocol, TruncationTrailingDataAndInvalidHeaderAreAtomic)
{
    const auto input = manifest();
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests(std::span{&input, 1}, std::span{&bytes, 1}, error)) << error;
    PropsetManifest output = input;
    output.world = 123;
    const auto before = output;
    for (size_t count = 0; count < bytes.size(); ++count) {
        const std::string_view wire(bytes.data(), count);
        EXPECT_FALSE(decode_propset_manifests(std::span{&wire, 1}, std::span{&output, 1}, error)) << count;
        EXPECT_EQ(output, before);
    }
    for (size_t offset : {size_t{0}, size_t{4}, size_t{6}}) {
        auto invalid = bytes;
        invalid[offset] = '\xff';
        const std::string_view wire = invalid;
        EXPECT_FALSE(decode_propset_manifests(std::span{&wire, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, before);
    }
    bytes.push_back(0);
    const std::string_view wire = bytes;
    EXPECT_FALSE(decode_propset_manifests(std::span{&wire, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output, before);
}

TEST(PropsetManifestProtocol, RejectsUntrustedCountsTagsAndStringsBeforePublication)
{
    const auto input = manifest();
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests(std::span{&input, 1}, std::span{&bytes, 1}, error)) << error;
    for (size_t offset : {size_t{24}, size_t{28}, size_t{32}, size_t{40}, size_t{44}, size_t{63}, size_t{68}}) {
        auto invalid = bytes;
        u32(invalid, offset, UINT32_MAX);
        const std::string_view wire = invalid;
        PropsetManifest output = input;
        EXPECT_FALSE(decode_propset_manifests(std::span{&wire, 1}, std::span{&output, 1}, error)) << offset;
        EXPECT_EQ(output, input);
    }
    for (size_t offset : {size_t{39}, size_t{49}, size_t{50}, size_t{67}, size_t{36}}) {
        auto invalid = bytes;
        invalid[offset] = '\xff'; // Bad object/primitive/shape/type tags, or UTF-8.
        const std::string_view wire = invalid;
        PropsetManifest output = input;
        EXPECT_FALSE(decode_propset_manifests(std::span{&wire, 1}, std::span{&output, 1}, error)) << offset;
        EXPECT_EQ(output, input);
    }
    auto invalid = bytes;
    invalid[36] = 0; // Embedded NUL is never a schema identifier.
    const std::string_view wire = invalid;
    PropsetManifest output = input;
    EXPECT_FALSE(decode_propset_manifests(std::span{&wire, 1}, std::span{&output, 1}, error));
}

TEST(PropsetManifestProtocol, ValidatesCanonicalNamesAndFullTypeChains)
{
    auto input = manifest();
    auto& schema = input.schemas[0];
    auto& field = schema.fields[0];
    field.types.insert(field.types.begin(), {PropsetTypeKind::newtype, "p.Token"});
    field.types.insert(field.types.begin(), {PropsetTypeKind::alias, "p.Label"});
    std::string error;
    EXPECT_TRUE(validate_propset_manifests(std::span{&input, 1}, error)) << error;
    auto bad = input;
    bad.schemas[0].fields[0].types[1].name = "p.Label";
    EXPECT_FALSE(validate_propset_manifests(std::span{&bad, 1}, error));
    bad = input;
    bad.schemas[0].fields[0].types[0].kind = PropsetTypeKind::primitive;
    EXPECT_FALSE(validate_propset_manifests(std::span{&bad, 1}, error));
    bad = input;
    bad.schemas[0].fields[0].types.back().name = "float";
    EXPECT_FALSE(validate_propset_manifests(std::span{&bad, 1}, error));
    bad = input;
    bad.schemas[0].fields.push_back(field);
    EXPECT_FALSE(validate_propset_manifests(std::span{&bad, 1}, error));
    bad.schemas[0].fields[1].name = "a"; // Unique but out of canonical order.
    EXPECT_FALSE(validate_propset_manifests(std::span{&bad, 1}, error));
    bad = input;
    bad.schemas.push_back(schema);
    EXPECT_FALSE(validate_propset_manifests(std::span{&bad, 1}, error));
    field.types.clear();
    for (int i = 0; i < 7; ++i) {
        field.types.push_back({PropsetTypeKind::newtype, "p.Type" + std::to_string(i)});
    }
    field.types.push_back({PropsetTypeKind::primitive, "int"});
    EXPECT_TRUE(validate_propset_manifests(std::span{&input, 1}, error)) << error;
    field.types.insert(field.types.begin(), {PropsetTypeKind::newtype, "p.TooDeep"});
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
}

TEST(PropsetManifestProtocol, ChecksShapesLimitsAndEmptyExports)
{
    auto input = manifest();
    auto& field = input.schemas[0].fields[0];
    std::string error;
    field.shape = PropsetFieldShape::fixed_array;
    field.extent = field.total_limit = 65536;
    EXPECT_TRUE(validate_propset_manifests(std::span{&input, 1}, error)) << error;
    field.extent = field.total_limit = 65537;
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
    field.shape = PropsetFieldShape::dynamic_array;
    field.extent = 0;
    field.total_limit = 65536;
    EXPECT_TRUE(validate_propset_manifests(std::span{&input, 1}, error)) << error;
    field.total_limit = 0;
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
    field.shape = PropsetFieldShape::scalar;
    field.extent = field.total_limit = 1;
    EXPECT_TRUE(validate_propset_manifests(std::span{&input, 1}, error)) << error;
    field.extent = 2;
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
    input.schemas.clear();
    EXPECT_TRUE(validate_propset_manifests(std::span{&input, 1}, error)) << error;
    input.world = 0;
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
}

TEST(PropsetManifestProtocol, BoundsFieldsSchemasIdentifiersAndTotalBytes)
{
    auto input = manifest();
    const auto sample = input.schemas[0].fields[0];
    auto& fields = input.schemas[0].fields;
    fields.clear();
    for (size_t i = 0; i < propset_fields_limit; ++i) {
        auto row = sample;
        std::ostringstream name;
        name << 'f' << std::setw(4) << std::setfill('0') << i;
        row.name = name.str();
        fields.push_back(std::move(row));
    }
    std::string encoded, error;
    ASSERT_TRUE(encode_propset_manifests(std::span{&input, 1}, std::span{&encoded, 1}, error)) << error;
    RecordProperty("manifest_4096_fields_bytes", encoded.size());
    PropsetManifest decoded;
    const std::string_view wire = encoded;
    ASSERT_TRUE(decode_propset_manifests(std::span{&wire, 1}, std::span{&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, input);
    fields.push_back(sample);
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
    input = manifest();
    input.schemas[0].name.assign(256, 's');
    EXPECT_TRUE(validate_propset_manifests(std::span{&input, 1}, error)) << error;
    input.schemas[0].name.push_back('s');
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
    input.schemas.clear();
    for (size_t i = 0; i < propset_schemas_limit; ++i) {
        auto row = manifest().schemas[0];
        row.name = "s" + std::to_string(1000 + i);
        input.schemas.push_back(std::move(row));
    }
    EXPECT_TRUE(validate_propset_manifests(std::span{&input, 1}, error)) << error;
    input.schemas.push_back(manifest().schemas[0]);
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
    input = manifest();
    input.schemas[0].fields.clear();
    for (int i = 0; i < 1000; ++i) {
        auto row = sample;
        row.name = std::to_string(1000 + i) + std::string(252, 'x');
        input.schemas[0].fields.push_back(std::move(row));
    }
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
    EXPECT_NE(error.find("storage limit"), std::string::npos);
}

TEST(PropsetManifestProtocol, BatchFailuresPreserveEveryOutput)
{
    std::array input{manifest(), manifest()};
    input[1].generation = 0;
    std::array<std::string, 2> encoded{"prior one", "prior two"};
    std::string error;
    EXPECT_FALSE(encode_propset_manifests(input, encoded, error));
    EXPECT_EQ(encoded[0], "prior one");
    EXPECT_EQ(encoded[1], "prior two");
    EXPECT_FALSE(encode_propset_manifests(input, std::span{encoded.data(), 1}, error));
    std::array<PropsetManifest, 17> many;
    many.fill(manifest());
    EXPECT_FALSE(validate_propset_manifests(many, error));
    input[1] = manifest();
    ASSERT_TRUE(encode_propset_manifests(input, encoded, error)) << error;
    encoded[1].push_back(0);
    const std::array<std::string_view, 2> wire{encoded[0], encoded[1]};
    const auto prior = input;
    EXPECT_FALSE(decode_propset_manifests(wire, input, error));
    EXPECT_EQ(input, prior);
}

TEST(PropsetManifestProtocol, BoundsOwnedMetadataIndependentlyOfWireBytes)
{
    auto input = manifest();
    auto sample = input.schemas[0].fields[0];
    sample.types.clear();
    for (char name = 'a'; name <= 'g'; ++name) {
        sample.types.push_back({PropsetTypeKind::newtype, std::string(1, name)});
    }
    sample.types.push_back({PropsetTypeKind::primitive, "int"});
    auto& fields = input.schemas[0].fields;
    fields.clear();
    for (int i = 0; i < 2200; ++i) {
        auto row = sample;
        row.name = "f" + std::to_string(1000 + i);
        fields.push_back(std::move(row));
    }
    std::string error;
    EXPECT_FALSE(validate_propset_manifests(std::span{&input, 1}, error));
    EXPECT_NE(error.find("limit=1048576"), std::string::npos) << error;
}

PropsetManifest baseline_manifest()
{
    return {7, 9, {{"server_only.State", ObjectType::creature, {
                                                                   {"awake", PropsetPrimitive::boolean, PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "bool"}}},
                                                                   {"bands", PropsetPrimitive::integer, PropsetFieldShape::fixed_array, 3, 3, {{PropsetTypeKind::primitive, "int"}}},
                                                                   {"charge", PropsetPrimitive::integer, PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "int"}}},
                                                                   {"history", PropsetPrimitive::integer, PropsetFieldShape::dynamic_array, 0, 65536, {{PropsetTypeKind::newtype, "server_only.Token"}, {PropsetTypeKind::primitive, "int"}}},
                                                                   {"phase", PropsetPrimitive::real, PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "float"}}},
                                                               }}}};
}

PropsetBaseline baseline()
{
    const ObjectHandle owner{ObjectID{123}, ObjectType::creature, 4};
    return {7, 9, 11, {
                          {{owner, 1, 3}, PropsetPrimitive::integer, true, 1, 0, 0, 1},
                          {{owner, 1, 4}, PropsetPrimitive::integer, true, 6, 2, 1, 3},
                          {{owner, 1, 2}, PropsetPrimitive::integer, true, 3, 1, 4, 2},
                          {{owner, 1, 1}, PropsetPrimitive::boolean, true, 1, 0, 0, 1},
                          {{owner, 1, 5}, PropsetPrimitive::real, true, 1, 0, 0, 1},
                      },
        {INT32_MIN, INT32_MAX, 7, 7, 9, -2}, {-0.0f}, {1}};
}

PropsetCaptureRequest baseline_request()
{
    PropsetCaptureRequest request{7, 9, 11, {}};
    for (const auto& row : baseline().fields) {
        request.fields.push_back({row.target, row.first, row.count});
    }
    request.fields[2].count = 128; // Fixed array tail clips to two values.
    return request;
}

TEST(PropsetBaselineProtocol, ServerOnlySchemaNeedsNoRuntimeOrLocalObjects)
{
    const auto input = baseline();
    const auto request = baseline_request();
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_baselines(std::span{&input, 1}, std::span{&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.size(), 223);
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNPB\1\0\1\0", 8));
    std::string_view wire = bytes;
    PropsetBaseline output;
    ASSERT_TRUE(decode_propset_baselines(std::span{&wire, 1}, std::span{&output, 1}, error)) << error;
    bytes.clear();
    EXPECT_EQ(output, input);
    EXPECT_EQ(std::bit_cast<uint32_t>(output.reals[0]), 0x80000000u);
    ASSERT_TRUE(validate_propset_baselines(baseline_manifest(), std::span{&request, 1}, std::span{&output, 1}, error)) << error;
}

TEST(PropsetBaselineProtocol, PreservesAbsentEmptyAndEndPages)
{
    auto input = baseline();
    input.fields = {input.fields[1]};
    input.integers.clear();
    input.reals.clear();
    input.booleans.clear();
    auto& row = input.fields[0];
    row.offset = row.count = 0;
    const auto check = [&] {
        const PropsetCaptureRequest request{7, 9, 11, {{row.target, row.first, 128}}};
        std::string bytes, error;
        EXPECT_TRUE(validate_propset_baselines(baseline_manifest(), std::span{&request, 1}, std::span{&input, 1}, error)) << error;
        ASSERT_TRUE(encode_propset_baselines(std::span{&input, 1}, std::span{&bytes, 1}, error)) << error;
        const std::string_view wire = bytes;
        PropsetBaseline output;
        ASSERT_TRUE(decode_propset_baselines(std::span{&wire, 1}, std::span{&output, 1}, error)) << error;
        EXPECT_EQ(output, input);
    };
    row.present = false;
    row.total = 0;
    row.first = 65536;
    check();
    row.present = true;
    row.first = 0; // Present empty array.
    check();
    row.total = row.first = 65536; // End page of nonempty array.
    check();
}

TEST(PropsetBaselineProtocol, TruncationInvalidHeadersAndTrailingBytesAreAtomic)
{
    const auto input = baseline();
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_baselines(std::span{&input, 1}, std::span{&bytes, 1}, error)) << error;
    auto output = input;
    output.world = 99;
    const auto before = output;
    // The current layout is shared by numeric, empty and resource baselines.
    // Reject all other versions before publishing either member of a batch.
    const std::array original{output, output};
    for (uint16_t version : std::array<uint16_t, 7>{0, 2, 3, 4, 255, 256, UINT16_MAX}) {
        auto invalid = bytes;
        invalid[4] = static_cast<char>(version & 0xff);
        invalid[5] = static_cast<char>(version >> 8);
        const std::array<std::string_view, 2> wires{bytes, invalid};
        auto outputs = original;
        EXPECT_FALSE(decode_propset_baselines(wires, outputs, error)) << version;
        EXPECT_EQ(outputs, original) << version;
    }
    for (size_t count = 0; count < bytes.size(); ++count) {
        const std::string_view wire(bytes.data(), count);
        EXPECT_FALSE(decode_propset_baselines(std::span{&wire, 1}, std::span{&output, 1}, error)) << count;
        EXPECT_EQ(output, before);
    }
    for (size_t offset : {size_t{0}, size_t{4}, size_t{6}, size_t{60}, size_t{61}}) {
        auto invalid = bytes;
        invalid[offset] = '\xff'; // Header, primitive or presence.
        const std::string_view wire = invalid;
        EXPECT_FALSE(decode_propset_baselines(std::span{&wire, 1}, std::span{&output, 1}, error)) << offset;
        EXPECT_EQ(output, before);
    }
    for (size_t offset : {size_t{40}, size_t{52}, size_t{56}, size_t{62}, size_t{66}, size_t{70}}) {
        auto invalid = bytes;
        u32(invalid, offset, UINT32_MAX); // Count, IDs, total, first, page count.
        const std::string_view wire = invalid;
        EXPECT_FALSE(decode_propset_baselines(std::span{&wire, 1}, std::span{&output, 1}, error)) << offset;
        EXPECT_EQ(output, before);
    }
    bytes.push_back(0);
    const std::string_view wire = bytes;
    EXPECT_FALSE(decode_propset_baselines(std::span{&wire, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output, before);
}

TEST(PropsetBaselineProtocol, RejectsWrongRequestsEvenWhenWireIsStructurallyValid)
{
    const auto input = baseline();
    const auto original = baseline_request();
    for (int mode = 0; mode < 14; ++mode) {
        SCOPED_TRACE(mode);
        auto request = original;
        auto schema = baseline_manifest();
        switch (mode) {
        case 0:
            ++request.world;
            break;
        case 1:
            ++request.generation;
            break;
        case 2:
            ++request.source_sequence;
            break;
        case 3:
            ++request.fields[0].target.owner.version;
            break;
        case 4:
            request.fields[0].target.field = 4;
            break;
        case 5:
            ++request.fields[1].first;
            break;
        case 6:
            --request.fields[1].count;
            break;
        case 7:
            request.fields.pop_back();
            break;
        case 8:
            request.fields[0].count = 2;
            break;
        case 9:
            schema.schemas[0].object_type = ObjectType::item;
            break;
        case 10:
            schema.schemas[0].fields[1].extent = schema.schemas[0].fields[1].total_limit = 4;
            break;
        case 11:
            schema.schemas[0].fields[3].total_limit = 5;
            break;
        case 12:
            ++request.fields[1].count; // A truncated reply is not complete coverage.
            break;
        case 13:
            schema.schemas[0].fields[2].primitive = PropsetPrimitive::boolean;
            schema.schemas[0].fields[2].types.back().name = "bool";
            break;
        }
        std::string error;
        EXPECT_FALSE(validate_propset_baselines(schema, std::span{&request, 1}, std::span{&input, 1}, error)) << error;
        EXPECT_FALSE(error.empty());
    }
}

TEST(PropsetBaselineProtocol, RejectsInvalidValuesRangesOwnersAndUnusedBuffers)
{
    for (int mode = 0; mode < 15; ++mode) {
        SCOPED_TRACE(mode);
        auto input = baseline();
        switch (mode) {
        case 0:
            input.reals[0] = std::numeric_limits<float>::infinity();
            break;
        case 1:
            input.reals[0] = std::numeric_limits<float>::quiet_NaN();
            break;
        case 2:
            input.booleans[0] = 2;
            break;
        case 3:
            input.fields[1].offset = 0;
            break;
        case 4:
            input.integers.push_back(3);
            break;
        case 5:
            input.fields[1].count = 129;
            break;
        case 6:
            input.fields[1].count = 5;
            break;
        case 7:
            input.fields[0].target.owner = ObjectHandle{};
            break;
        case 8:
            input.fields[0].target.owner.type = ObjectType::invalid;
            break;
        case 9:
            input.fields[0].present = false;
            break;
        case 10:
            input.fields.push_back(input.fields[1]);
            break;
        case 11:
            input.source_sequence = UINT64_MAX;
            break;
        case 12:
            input.fields[1].total = 65537;
            break;
        case 13:
            input.fields[1].first = 65537;
            break;
        case 14:
            input.fields[1].primitive = static_cast<PropsetPrimitive>(255);
            break;
        }
        std::string output = "preserved", error;
        EXPECT_FALSE(encode_propset_baselines(std::span{&input, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, "preserved");
    }
}

TEST(PropsetBaselineProtocol, RejectsCorruptFloatAndBooleanWireValues)
{
    const auto input = baseline();
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_baselines(std::span{&input, 1}, std::span{&bytes, 1}, error)) << error;
    auto invalid = bytes;
    u32(invalid, invalid.size() - 4, 0x7f800000); // Infinity.
    PropsetBaseline output = input;
    std::string_view wire = invalid;
    EXPECT_FALSE(decode_propset_baselines(std::span{&wire, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output, input);
    invalid = bytes;
    invalid[188] = 2; // Boolean value before the final float field.
    wire = invalid;
    EXPECT_FALSE(decode_propset_baselines(std::span{&wire, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output, input);
}

TEST(PropsetBaselineProtocol, RejectsConflictingAndOverlappingPages)
{
    auto input = baseline();
    input.fields = {input.fields[1], input.fields[1]};
    input.fields[0].offset = 0;
    input.fields[1].offset = 3;
    input.fields[1].first = 5;
    input.fields[1].count = 1;
    input.integers = {1, 2, 3, 4};
    input.reals.clear();
    input.booleans.clear();
    const PropsetCaptureRequest request{7, 9, 11, {{input.fields[0].target, 2, 3}, {input.fields[1].target, 5, 128}}};
    std::string bytes, error;
    ASSERT_TRUE(validate_propset_baselines(baseline_manifest(), std::span{&request, 1}, std::span{&input, 1}, error)) << error;
    ASSERT_TRUE(encode_propset_baselines(std::span{&input, 1}, std::span{&bytes, 1}, error)) << error;
    for (int mode = 0; mode < 4; ++mode) {
        auto invalid = input;
        switch (mode) {
        case 0:
            invalid.fields[1].first = 4;
            break;
        case 1:
            ++invalid.fields[1].total;
            break;
        case 2:
            invalid.fields[1].present = false;
            invalid.fields[1].total = invalid.fields[1].offset = invalid.fields[1].count = 0;
            invalid.integers.pop_back();
            break;
        case 3:
            invalid.fields[1].primitive = PropsetPrimitive::boolean;
            break;
        }
        EXPECT_FALSE(encode_propset_baselines(std::span{&invalid, 1}, std::span{&bytes, 1}, error)) << mode;
    }
    auto overlapping = request;
    auto end_page = input;
    overlapping.fields[0].count = 128;
    overlapping.fields[1].first = 6;
    end_page.fields[0].count = 4;
    end_page.fields[1].first = 6;
    end_page.fields[1].offset = 4;
    end_page.fields[1].count = 0;
    // Returned pages are complete and disjoint; the requested ranges overlap.
    ASSERT_TRUE(encode_propset_baselines(std::span{&end_page, 1}, std::span{&bytes, 1}, error)) << error;
    EXPECT_FALSE(validate_propset_baselines(baseline_manifest(), std::span{&overlapping, 1}, std::span{&end_page, 1}, error));
    EXPECT_NE(error.find("Overlapping requested"), std::string::npos) << error;
    auto unknown = request;
    auto unknown_data = input;
    for (auto& field : unknown.fields) {
        field.target.schema = 2;
    }
    for (auto& field : unknown_data.fields) {
        field.target.schema = 2;
    }
    EXPECT_FALSE(validate_propset_baselines(baseline_manifest(), std::span{&unknown, 1}, std::span{&unknown_data, 1}, error));
    EXPECT_NE(error.find("Unknown propset baseline schema"), std::string::npos) << error;
}

TEST(PropsetBaselineProtocol, BoundsFieldsOwnersPagesAndBatches)
{
    auto input = baseline();
    input.fields.clear();
    input.integers.clear();
    input.reals.clear();
    input.booleans.clear();
    PropsetCaptureRequest request{7, 9, 11, {}};
    for (uint32_t i = 0; i < 128; ++i) {
        const PropsetGrantedField target{{ObjectID{i / 8}, ObjectType::creature, 1}, 1, 4};
        input.fields.push_back({target, PropsetPrimitive::integer, true, 65536, (i % 8) * 128, i * 128, 128});
        request.fields.push_back({target, (i % 8) * 128, 128});
        input.integers.insert(input.integers.end(), 128, -7);
    }
    std::string bytes, error;
    ASSERT_TRUE(validate_propset_baselines(baseline_manifest(), std::span{&request, 1}, std::span{&input, 1}, error)) << error;
    ASSERT_TRUE(encode_propset_baselines(std::span{&input, 1}, std::span{&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.size(), 44 + 128 * 30 + 16384 * 4);
    const std::string_view wire = bytes;
    PropsetBaseline output;
    ASSERT_TRUE(decode_propset_baselines(std::span{&wire, 1}, std::span{&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    auto invalid = input;
    invalid.fields[0].target.owner.id = ObjectID{200}; // Seventeenth distinct owner.
    EXPECT_FALSE(encode_propset_baselines(std::span{&invalid, 1}, std::span{&bytes, 1}, error));
    invalid = input;
    invalid.fields.push_back(input.fields[0]);
    EXPECT_FALSE(encode_propset_baselines(std::span{&invalid, 1}, std::span{&bytes, 1}, error));
    std::array<PropsetBaseline, 17> many;
    std::array<std::string, 17> encoded;
    many.fill(input);
    EXPECT_FALSE(encode_propset_baselines(many, encoded, error));
    ASSERT_TRUE(encode_propset_baselines(std::span{many.data(), 16}, std::span{encoded.data(), 16}, error)) << error;
    EXPECT_FALSE(encode_propset_baselines(std::span{many.data(), 1}, std::span{encoded.data(), 2}, error));
    const std::string huge(propset_snapshot_bytes_limit + 1, 0);
    const std::string_view huge_wire = huge;
    EXPECT_FALSE(decode_propset_baselines(std::span{&huge_wire, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output, input);
}

TEST(PropsetBaselineProtocol, AtomicBatchFailureAndEmptyBatches)
{
    std::array<PropsetBaseline, 2> input{baseline(), baseline()};
    std::array<std::string, 2> encoded{"first", "second"};
    std::string error;
    input[1].fields[0].target.field = 0;
    const auto before = encoded;
    EXPECT_FALSE(encode_propset_baselines(input, encoded, error));
    EXPECT_EQ(encoded, before);
    input[1] = baseline();
    ASSERT_TRUE(encode_propset_baselines(input, encoded, error)) << error;
    encoded[1].pop_back();
    const std::array<std::string_view, 2> wire{encoded[0], encoded[1]};
    const auto prior = input;
    EXPECT_FALSE(decode_propset_baselines(wire, input, error));
    EXPECT_EQ(input, prior);
    EXPECT_TRUE(encode_propset_baselines({}, {}, error));
    EXPECT_TRUE(decode_propset_baselines({}, {}, error));
    EXPECT_TRUE(validate_propset_baselines(baseline_manifest(), {}, {}, error));
    EXPECT_TRUE(error.empty());
}

} // namespace

namespace {

TEST(PropsetManifestProtocol, PresentationAudiencesAreVersionedAndNeverInferredFromRawMembership)
{
    auto input = manifest();
    input.views = {{"status", {{1, 1, PropsetClient::shared}}, 2}};
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNPS\1\0\1\0", 8));
    EXPECT_EQ(bytes.size(), 108);
    EXPECT_EQ(uint8_t(bytes[89]), 2);
    const std::string_view wire = bytes;
    PropsetManifest output;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    const ObjectHandle owner{ObjectID{3}, ObjectType::creature, 7};
    NamedInspectionSelection selection{owner, "status", 1};
    EXPECT_FALSE(validate_information_selections(output, {&selection, 1}, error));
    selection.client = 2;
    EXPECT_TRUE(validate_information_selections(output, {&selection, 1}, error)) << error;
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto truncated = wire.substr(0, length);
        EXPECT_FALSE(decode_propset_manifests({&truncated, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    for (const auto mask : {4, 255}) {
        auto invalid = bytes;
        invalid[89] = char(mask);
        const std::string_view bad = invalid;
        EXPECT_FALSE(decode_propset_manifests({&bad, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    input.views[0].presentation_clients = 0;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error));
    EXPECT_EQ(uint8_t(bytes[4]), 1);
    EXPECT_FALSE(validate_information_selections(input, {&selection, 1}, error));
}

TEST(PropsetManifestProtocol, PresentationOnlyViewsNeedNoInventedRawFields)
{
    const PropsetManifest input{41, 7, {}, {{"summary", {}, 2}}};
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNPS\1\0\1\0", 8));
    ASSERT_EQ(bytes.size(), 57u);
    std::string_view wire = bytes;
    PropsetManifest received;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, input);
    const ObjectHandle owner{ObjectID{10}, ObjectType::item, 2};
    NamedInspectionSelection selection{owner, "summary", 2};
    EXPECT_TRUE(validate_information_selections(received, {&selection, 1}, error)) << error;
    selection.client = 1;
    EXPECT_FALSE(validate_information_selections(received, {&selection, 1}, error));
    const PropsetViewSelection raw{owner, 1, PropsetClient::toolset};
    PropsetCaptureRequest raw_request{99, 99, 99, {}};
    const auto saved_request = raw_request;
    EXPECT_FALSE(select_propset_views(received, 1, {&raw, 1}, raw_request, error));
    EXPECT_EQ(raw_request, saved_request);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto truncated = wire.substr(0, length);
        EXPECT_FALSE(decode_propset_manifests({&truncated, 1}, {&received, 1}, error));
        EXPECT_EQ(received, input);
    }
    for (const auto version : {3, 4, 6}) {
        auto bad = bytes;
        bad[4] = char(version);
        const std::string_view invalid = bad;
        EXPECT_FALSE(decode_propset_manifests({&invalid, 1}, {&received, 1}, error));
        EXPECT_EQ(received, input);
    }
    for (const auto audience : {0, 4}) {
        auto bad = input;
        bad.views[0].presentation_clients = uint8_t(audience);
        const auto saved = bytes;
        EXPECT_FALSE(encode_propset_manifests({&bad, 1}, {&bytes, 1}, error));
        EXPECT_EQ(bytes, saved);
    }
    auto ordinary = manifest();
    ordinary.views = {{"summary", {{1, 1, PropsetClient::shared}}, 2}};
    ASSERT_TRUE(encode_propset_manifests({&ordinary, 1}, {&bytes, 1}, error));
    bytes[4] = 5;
    wire = bytes;
    EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&received, 1}, error));
    EXPECT_EQ(received, input);
}

}

TEST(PropsetBaselineProtocol, RulesGenerationIsIndependentOfSchemaAndOldWireIsRejected)
{
    auto input = baseline();
    input.catalogue_generation = UINT64_MAX;
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_baselines({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(32, 8), std::string(8, char(0xff)));
    PropsetBaseline output;
    std::string_view wire = bytes;
    ASSERT_TRUE(decode_propset_baselines({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    const auto request = baseline_request();
    EXPECT_TRUE(validate_propset_baselines(baseline_manifest(), {&request, 1}, {&output, 1}, error));
    bytes[4] = 2;
    bytes.erase(32, 8); // Truncated frame with wrong version rejects.
    wire = bytes;
    EXPECT_FALSE(decode_propset_baselines({&wire, 1}, {&output, 1}, error));
    EXPECT_EQ(output, input);
}

namespace {
PropsetManifest record_manifest()
{
    InformationRecordSchema records{3, "alternate.Readings",
        {{"label", "string", "string", DataValueType::string},
            {"samples", "float[2]", "float", DataValueType::floating, true, 2},
            {"active", "bool", "bool", DataValueType::boolean}},
        {"channel", "mode"}};
    return {7, 9, {}, {{"readings", {}, 0, std::move(records)}}};
}

TEST(PropsetManifestProtocol, RecordOnlyMetadataRoundTripsWithoutLocalTypesOrIntegerKeys)
{
    const auto input = record_manifest();
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNPS\1\0\1\0", 8));
    EXPECT_EQ(uint8_t(bytes[28]), 0); // No propset schemas.
    EXPECT_EQ(uint8_t(bytes[32]), 1); // One named view.
    EXPECT_EQ(bytes.substr(40, 8), "readings");
    EXPECT_EQ(uint8_t(bytes[48]), 0); // No presentation-string permission.
    EXPECT_EQ(uint8_t(bytes[49]), 3); // Shared record audience.
    const std::string_view wire = bytes;
    PropsetManifest output;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << error;
    bytes.clear();
    EXPECT_EQ(output, input);
    const ObjectHandle owner{ObjectID{3}, ObjectType::creature, 7};
    NamedInspectionSelection presentation{owner, "readings", 1};
    EXPECT_FALSE(validate_information_selections(output, {&presentation, 1}, error));
    const PropsetViewSelection fields{owner, 1, PropsetClient::game};
    PropsetCaptureRequest prior{123, 456, 7, {}};
    auto request = prior;
    EXPECT_FALSE(select_propset_views(output, 7, {&fields, 1}, request, error));
    EXPECT_EQ(request, prior); // Records imply no raw-field or presentation access.
}

TEST(PropsetManifestProtocol, RecordsCoexistWithFieldsUsingOneLayout)
{
    auto input = manifest();
    auto view = record_manifest().views[0];
    view.fields = {{1, 1, PropsetClient::toolset}};
    view.presentation_clients = 1;
    input.views = {view};
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    PropsetManifest output;
    const std::string_view wire = bytes;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    input.views[0].records = {};
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[4]), 1);
    input.views[0].presentation_clients = 0;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[4]), 1);
    input.views.clear();
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[4]), 1);
}

TEST(PropsetManifestProtocol, RecordMetadataRejectsMalformedSchemasAndPreservesWholeBatches)
{
    const auto good = record_manifest();
    for (int mode = 0; mode < 16; ++mode) {
        auto bad = good;
        auto& record = bad.views[0].records;
        switch (mode) {
        case 0:
            record.clients = 4;
            break;
        case 1:
            record.schema.clear();
            break;
        case 2:
            record.columns.clear();
            break;
        case 3:
            record.columns.push_back(record.columns[0]);
            break;
        case 4:
            record.columns[0].offset = 1;
            break;
        case 5:
            record.columns[0].extent = 2;
            break;
        case 6:
            record.columns[1].extent = 129;
            break;
        case 7:
            record.columns[0].type = static_cast<DataValueType>(6);
            break;
        case 8:
            record.columns[0].name.assign(257, 'x');
            break;
        case 9:
            record.columns[0].declared_type = "\xff";
            break;
        case 10:
            record.parameters[0] = std::string("a\0b", 3);
            break;
        case 11:
            record.parameters[0] = record.parameters[1];
            break;
        case 12:
            record.parameters.insert(record.parameters.end(), {"extra", "overflow"});
            break;
        case 13:
            record.parameters[0].clear();
            break;
        case 14:
            record.clients = 0;
            break; // Hidden metadata cannot be dropped by an old encoding.
        case 15:
            record.columns[0].element_type.clear();
            break;
        }
        const std::array batch{good, bad};
        std::array<std::string, 2> bytes{"previous-a", "previous-b"};
        const auto prior = bytes;
        std::string error;
        EXPECT_FALSE(encode_propset_manifests(batch, bytes, error)) << mode;
        EXPECT_EQ(bytes, prior);
        EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
    }
}

TEST(PropsetManifestProtocol, RecordWireRejectsTruncationCorruptCountsVersionsAndTrailingData)
{
    const auto input = record_manifest();
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    auto output = input;
    for (size_t length = 0; length < bytes.size(); ++length) {
        const std::string_view truncated{bytes.data(), length};
        EXPECT_FALSE(decode_propset_manifests({&truncated, 1}, {&output, 1}, error)) << length;
        EXPECT_EQ(output, input);
    }
    for (size_t offset : {32u, 36u, 50u, 72u}) { // View, name, schema and column counts.
        auto invalid = bytes;
        u32(invalid, offset, UINT32_MAX);
        const std::string_view wire = invalid;
        EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << offset;
        EXPECT_EQ(output, input);
    }
    for (const auto [offset, value] : {std::pair{4u, 5u}, {49u, 255u}}) {
        auto invalid = bytes;
        invalid[offset] = char(value);
        const std::string_view wire = invalid;
        EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    bytes.push_back(0);
    const std::string_view trailing = bytes;
    EXPECT_FALSE(decode_propset_manifests({&trailing, 1}, {&output, 1}, error));
    EXPECT_EQ(output, input);
}

TEST(PropsetManifestProtocol, RecordCountsAndSharedMetadataBudgetStayBounded)
{
    auto input = record_manifest();
    const auto prototype = input.views[0];
    input.views.clear();
    for (int i = 0; i < 256; ++i) {
        auto view = prototype;
        view.name = fmt::format("record_{:03}", i);
        view.records.parameters.clear();
        input.views.push_back(std::move(view));
    }
    std::string bytes, error;
    ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
    const auto previous = bytes;
    input.views.push_back(prototype);
    EXPECT_FALSE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes, previous);
    input.views.pop_back();
    input.views.resize(16);
    for (auto& view : input.views) {
        auto& columns = view.records.columns;
        columns.clear();
        for (int i = 0; i < 64; ++i) {
            const auto name = std::to_string(i) + std::string(250, 'x');
            columns.push_back({name, std::string(256, 't'), std::string(256, 'e'), DataValueType::integer});
        }
    }
    EXPECT_FALSE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error));
    EXPECT_NE(error.find("storage limit"), error.npos) << error;
    EXPECT_EQ(bytes, previous);
}

TEST(PropsetManifestProtocol, ExpandedRecordDeclarationsKeepRequestLimits)
{
    const auto prototype = record_manifest().views[0];
    for (const size_t count : {16u, 17u, 255u, 256u}) {
        auto input = record_manifest();
        input.views.clear();
        for (size_t i = 0; i < count; ++i) {
            auto view = prototype;
            view.name = fmt::format("record_{:03}", i);
            view.records.parameters.clear();
            input.views.push_back(std::move(view));
        }
        for (const bool presentation : {false, true}) {
            if (presentation) {
                input.views.push_back({"text_only", {}, 3});
                if (count == 256) { input.views.erase(input.views.begin()); }
            }
            std::string bytes, error;
            ASSERT_TRUE(encode_propset_manifests({&input, 1}, {&bytes, 1}, error)) << error;
            EXPECT_EQ(uint8_t(bytes[4]), 1);
            PropsetManifest output;
            const std::string_view wire = bytes;
            ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&output, 1}, error)) << error;
            EXPECT_EQ(output, input);
            const ObjectHandle owner{ObjectID{3}, ObjectType::creature, 7};
            std::vector<InformationRecordSelection> selections;
            for (uint32_t i = 1; i <= 16; ++i) {
                selections.push_back({owner, i, 1, {}});
            }
            EXPECT_TRUE(validate_record_selections(output, selections, error)) << error;
            selections.push_back({owner, 17, 1, {}});
            EXPECT_FALSE(validate_record_selections(output, selections, error));
            EXPECT_NE(error.find("1..16"), std::string::npos) << error;

            const auto previous = output;
            for (const uint8_t version : std::array<uint8_t, 4>{4, 5, 6, 7}) {
                if (version == uint8_t(bytes[4])) { continue; }
                auto invalid = bytes;
                invalid[4] = char(version);
                const std::string_view bad_wire = invalid;
                EXPECT_FALSE(decode_propset_manifests({&bad_wire, 1}, {&output, 1}, error)) << int(version);
                EXPECT_EQ(output, previous);
            }
        }
    }
}
} // namespace
