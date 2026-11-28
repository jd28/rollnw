#include "server_information_record_fixtures.hpp"
#include "server_view_fixtures.hpp"

#include <nw/server/view_interest.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw::server;
ViewInterestMessage request()
{
    ViewInterestMessage value{ViewInterestOp::open, {ViewKind::inspections, {UINT64_MAX, 0, 0}}, 1, view_test::area().view.area};
    value.inspections = {{value.area}};
    return value;
}

std::array<ViewInterestMessage, 7> standalone_requests()
{
    using namespace nw;
    const std::array kinds{ViewKind::lists, ViewKind::variables, ViewKind::inventory_pages,
        ViewKind::item_icons, ViewKind::propset_baseline, ViewKind::information_records, ViewKind::inspections};
    std::array<ViewInterestMessage, kinds.size()> result;
    for (size_t i = 0; i < result.size(); ++i) {
        auto& value = result[i];
        value = {ViewInterestOp::open, {kinds[i], {7, 0, 0}}, i + 1};
        value.object = ObjectHandle{ObjectID{20}, ObjectType::item, 3};
        value.source_sequence = 3;
    }
    result[0].lists = {{result[0].object, ObjectListSurface::item_properties, LanguageID::english, 0, 1}};
    result[1].variables = {{result[1].object, 0, 1}};
    result[2].inventory_pages = {{result[2].object, 0}};
    result[3].icon_items = {result[3].object};
    result[4].propset_fields = {{{result[4].object, 1, 1}, 0, 1}};
    result[5].records = {{result[5].object, 1, 2, {-7, 42}}};
    result[5].catalogue_generation = 11;
    result[6].information = {{result[6].object, "details", 2, LanguageID::english}};
    for (size_t i = 4; i < result.size(); ++i) {
        result[i].propset_generation = 9;
        result[i].manifest_subscription = 1;
    }
    return result;
}

TEST(ViewInterestProtocol, ObjectLifetimeControlsRetainIdentityAndRejectSelectedData)
{
    using namespace nw;
    ViewInterestMessage source{ViewInterestOp::open, {ViewKind::object, {7, 0, 0}}, 1};
    source.object = ObjectHandle{ObjectID{20}, ObjectType::item, 3};
    std::string error;
    for (auto op : {ViewInterestOp::open, ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close,
             ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
        auto input = source;
        input.op = op;
        if (op != ViewInterestOp::open) { input.key.context = {7, 2, 3}; }
        if (op == ViewInterestOp::rejected || op == ViewInterestOp::resync) { input.status = ViewInterestStatus::stale; }
        std::string encoded;
        ASSERT_TRUE(encode_view_interests({&input, 1}, {&encoded, 1}, error)) << error;
        EXPECT_EQ(uint8_t(encoded[4]), view_interest_version);
        EXPECT_EQ(encoded.size(), 54u);
        const std::string_view bytes = encoded;
        ViewInterestMessage decoded;
        ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(input, decoded);
        for (auto version : {0, 2, 16}) {
            encoded[4] = static_cast<char>(version);
            EXPECT_FALSE(decode_view_interests({&bytes, 1}, {&decoded, 1}, error));
            EXPECT_EQ(input, decoded);
        }
    }
    for (int mode = 0; mode < 6; ++mode) {
        auto invalid = source;
        if (mode == 0) { invalid.toolset = true; }
        if (mode == 1) { invalid.source_sequence = 1; }
        if (mode == 2) { invalid.variables = {{source.object}}; }
        if (mode == 3) { invalid.propset_generation = 1; }
        if (mode == 4) { invalid.object.type = ObjectType::module; }
        if (mode == 5) { invalid.area = request().area; }
        EXPECT_FALSE(valid_view_interest(invalid, error)) << mode;
    }
}

TEST(ViewInterestProtocol, StandaloneScopesReusePayloadsAndRetainIdentityThroughEveryControl)
{
    using namespace nw;
    std::string error;
    for (const auto& selected : standalone_requests()) {
        SCOPED_TRACE(uint32_t(selected.key.kind));
        auto legacy = selected;
        legacy.object = ObjectHandle{};
        legacy.area = request().area;
        std::string old_wire, new_wire;
        ASSERT_TRUE(encode_view_interests({&legacy, 1}, {&old_wire, 1}, error)) << error;
        ASSERT_TRUE(encode_view_interests({&selected, 1}, {&new_wire, 1}, error)) << error;
        EXPECT_EQ(static_cast<uint8_t>(new_wire[4]), view_interest_version);
        old_wire.replace(40, 8, new_wire.substr(40, 8));
        EXPECT_EQ(old_wire, new_wire); // Only the existing scope position differs.
        std::vector<ViewInterestMessage> values{selected};
        for (auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close,
                 ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
            ViewInterestMessage control{op, {selected.key.kind, {7, 3, 3}}, selected.request};
            control.object = selected.object;
            control.propset_generation = selected.propset_generation;
            control.manifest_subscription = selected.manifest_subscription;
            control.catalogue_generation = selected.catalogue_generation;
            control.status = op == ViewInterestOp::rejected || op == ViewInterestOp::resync ? ViewInterestStatus::stale : ViewInterestStatus::ok;
            values.push_back(control);
        }
        std::vector<std::string> encoded(values.size());
        ASSERT_TRUE(encode_view_interests(values, encoded, error)) << error;
        const std::vector<std::string_view> wire{encoded.begin(), encoded.end()};
        std::vector<ViewInterestMessage> decoded(values.size());
        ASSERT_TRUE(decode_view_interests(wire, decoded, error)) << error;
        EXPECT_EQ(decoded, values);
        for (const auto& value : decoded) {
            EXPECT_EQ(view_scope(value), selected.object);
        }
    }
}

TEST(ViewInterestProtocol, StandaloneVersionsAndMixedScopesRejectAtomically)
{
    using namespace nw;
    std::string error;
    for (auto selected : standalone_requests()) {
        SCOPED_TRACE(uint32_t(selected.key.kind));
        std::string bytes;
        ASSERT_TRUE(encode_view_interests({&selected, 1}, {&bytes, 1}, error)) << error;
        const std::array previous{request(), request()};
        auto output = previous;
        for (size_t length = 0; length < bytes.size(); ++length) {
            const std::array<std::string_view, 2> wire{bytes, std::string_view{bytes}.substr(0, length)};
            EXPECT_FALSE(decode_view_interests(wire, output, error)) << length;
            EXPECT_EQ(output, previous);
        }
        for (int mode = 0; mode < 8; ++mode) {
            auto bad = selected;
            if (mode == 0) { bad.area = request().area; }
            if (mode == 1) { bad.module = ObjectHandle{ObjectID{2}, ObjectType::module, 1}; }
            if (mode == 2) { bad.object.type = ObjectType::area; }
            if (mode == 3) { bad.object.type = ObjectType::module; }
            if (mode == 4) { bad.object.type = ObjectType::player; }
            if (mode == 5) { bad.object.version = ObjectHandle::max_version; }
            if (mode == 6) { bad.toolset = true; }
            if (mode == 7) { bad.key.kind = ViewKind::propset_manifest; }
            std::array<std::string, 2> encoded{"first", "second"};
            const auto saved = encoded;
            const std::array input{selected, bad};
            EXPECT_FALSE(encode_view_interests(input, encoded, error)) << mode;
            EXPECT_EQ(encoded, saved);
        }
        auto legacy = selected;
        legacy.area = request().area;
        legacy.object = ObjectHandle{};
        std::string old_wire;
        ASSERT_TRUE(encode_view_interests({&legacy, 1}, {&old_wire, 1}, error)) << error;
        for (int mode = 0; mode < 4; ++mode) {
            auto bad = bytes;
            if (mode == 0) { bad[4] = 0; }
            if (mode == 1) { bad[48] = char(0x80); }
            if (mode == 2) { bad[4] = 15; }
            if (mode == 3) { bad.push_back('\0'); }
            const std::array<std::string_view, 2> wire{bytes, bad};
            EXPECT_FALSE(decode_view_interests(wire, output, error)) << mode;
            EXPECT_EQ(output, previous);
        }
    }
    auto fixed = request();
    fixed.key.kind = ViewKind::inspections;
    fixed.inspections.clear();
    fixed.area = ObjectHandle{};
    fixed.object = ObjectHandle{ObjectID{20}, ObjectType::item, 1};
    fixed.inspections = {{fixed.object}};
    EXPECT_FALSE(valid_view_interest(fixed, error));
}

TEST(ViewInterestProtocol, RetiredNameKindRejectsBeforeReadingSelections)
{
    const auto valid = request();
    auto retired = valid;
    retired.key.kind = static_cast<ViewKind>(2);
    std::string error, bytes;
    const std::array<std::string, 2> previous{"first", "second"};
    auto encoded = previous;
    const std::array values{valid, retired};
    EXPECT_FALSE(encode_view_interests(values, encoded, error));
    EXPECT_EQ(encoded, previous);
    ASSERT_TRUE(encode_view_interests({&valid, 1}, {&bytes, 1}, error)) << error;
    for (const char version : {char(1)}) {
        auto bad = bytes;
        bad[4] = version;
        bad[7] = 2;
        // Only the header is needed to reject the retired kind; never allocate
        // or inspect a legacy attacker-supplied field-count/payload.
        bad.resize(8);
        const std::array<std::string_view, 2> input{bytes, bad};
        const std::array saved{valid, valid};
        auto output = saved;
        EXPECT_FALSE(decode_view_interests(input, output, error));
        EXPECT_EQ(output, saved);
        EXPECT_NE(error.find("retired view kind"), error.npos) << error;
    }
}

TEST(ViewInterestProtocol, RetiredClassKindAndVersionRejectWholeBatches)
{
    const auto valid = request();
    auto retired = valid;
    retired.key.kind = static_cast<ViewKind>(7);
    retired.inspections.clear();
    const std::array input{valid, retired};
    const std::array<std::string, 2> previous{"first", "second"};
    auto encoded = previous;
    std::string error, bytes;
    EXPECT_FALSE(encode_view_interests(input, encoded, error));
    EXPECT_EQ(encoded, previous);
    ASSERT_TRUE(encode_view_interests({&valid, 1}, {&bytes, 1}, error)) << error;
    for (int mode = 0; mode < 3; ++mode) {
        SCOPED_TRACE(mode);
        auto bad = bytes;
        if (mode != 1) { bad[7] = 7; } // Retired kind, including with a current version.
        if (mode != 0) { bad[4] = 6; } // Retired version, including with a current kind.
        const std::array<std::string_view, 2> wire{bytes, bad};
        const std::array saved{valid, valid};
        auto output = saved;
        EXPECT_FALSE(decode_view_interests(wire, output, error));
        EXPECT_EQ(output, saved);
        EXPECT_FALSE(error.empty());
    }
    // Removing a variant must never renumber later protocol identities.
    EXPECT_EQ(static_cast<uint8_t>(ViewKind::propset_manifest), 8);
    EXPECT_EQ(static_cast<uint8_t>(ViewKind::propset_baseline), 9);
    EXPECT_EQ(static_cast<uint8_t>(ViewKind::inventory_pages), 10);
    EXPECT_EQ(static_cast<uint8_t>(ViewKind::item_icons), 11);
    EXPECT_EQ(static_cast<uint8_t>(ViewKind::rule_catalogue_manifest), 12);
    EXPECT_EQ(static_cast<uint8_t>(ViewKind::rule_catalogue_pages), 13);
    EXPECT_EQ(static_cast<uint8_t>(ViewKind::information_records), 14);
}

TEST(ViewInterestProtocol, RuleCatalogueInterestsRoundTripWithoutNativeScope)
{
    ViewInterestMessage manifest{ViewInterestOp::open, {ViewKind::rule_catalogue_manifest, {7, 0, 0}}, 1};
    ViewInterestMessage pages{ViewInterestOp::open, {ViewKind::rule_catalogue_pages, {7, 0, 0}}, 2};
    pages.catalogue_generation = 9;
    pages.manifest_subscription = 10;
    for (uint32_t i = 0; i < 16; ++i) {
        pages.catalogue_pages.push_back({7, 9, i + 1, 511});
    }
    std::vector<ViewInterestMessage> messages{manifest, pages};
    for (auto value : {manifest, pages}) {
        value.catalogue_pages.clear();
        value.catalogue_generation = 9;
        value.key.context = {7, 11, 0};
        for (auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close, ViewInterestOp::closed, ViewInterestOp::resync}) {
            value.op = op;
            value.status = op == ViewInterestOp::resync ? ViewInterestStatus::stale : ViewInterestStatus::ok;
            messages.push_back(value);
        }
    }
    std::vector<std::string> bytes(messages.size());
    std::string error;
    ASSERT_TRUE(encode_view_interests(messages, bytes, error)) << error;
    EXPECT_EQ(bytes[0].substr(0, 8), std::string("RNVI\1\0\1\14", 8));
    EXPECT_EQ(bytes[0].size(), 70u);
    EXPECT_EQ(bytes[1].size(), 70u + 16u * 8u);
    std::vector<std::string_view> wire{bytes.begin(), bytes.end()};
    std::vector<ViewInterestMessage> decoded(messages.size());
    ASSERT_TRUE(decode_view_interests(wire, decoded, error)) << error;
    EXPECT_EQ(decoded, messages);
    const auto previous = decoded[0];
    for (size_t length = 0; length < bytes[1].size(); ++length) {
        const auto truncated = std::string_view{bytes[1]}.substr(0, length);
        EXPECT_FALSE(decode_view_interests({&truncated, 1}, {&decoded[0], 1}, error));
        EXPECT_EQ(decoded[0], previous);
    }
    for (size_t offset : {size_t{4}, size_t{7}, size_t{48}, size_t{66}, size_t{70}, size_t{76}}) {
        auto corrupt = bytes[1];
        corrupt[offset] = char(255);
        const std::string_view input = corrupt;
        EXPECT_FALSE(decode_view_interests({&input, 1}, {&decoded[0], 1}, error)) << offset;
    }
    for (int mode = 0; mode < 14; ++mode) {
        auto bad = pages;
        if (mode == 0) { bad.area = request().area; }
        if (mode == 1) { bad.source_sequence = 1; }
        if (mode == 2) { bad.propset_generation = 1; }
        if (mode == 3) { bad.catalogue_generation = 0; }
        if (mode == 4) { bad.manifest_subscription = 0; }
        if (mode == 5) { bad.catalogue_pages.clear(); }
        if (mode == 6) { bad.catalogue_pages.push_back(bad.catalogue_pages[0]); }
        if (mode == 7) { bad.catalogue_pages[1] = bad.catalogue_pages[0]; }
        if (mode == 8) { bad.catalogue_pages[0].world = 8; }
        if (mode == 9) { bad.catalogue_pages[0].generation = 8; }
        if (mode == 10) { bad.catalogue_pages[0].catalogue = 0; }
        if (mode == 11) { bad.catalogue_pages[0].page = 512; }
        if (mode == 12) { bad.key.kind = ViewKind::rule_catalogue_manifest; }
        if (mode == 13) { bad.inspections = request().inspections; }
        std::string output = "retained";
        EXPECT_FALSE(encode_view_interests({&bad, 1}, {&output, 1}, error)) << mode;
        EXPECT_EQ(output, "retained");
    }
}

TEST(ViewInterestProtocol, CommonControlRoundTripsAndUsesExplicitHeader)
{
    std::vector<ViewInterestMessage> messages{request()};
    auto value = request();
    value.inspections.clear();
    value.key.context.subscription = 2;
    value.key.context.sequence = 0;
    for (const auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close,
             ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
        value.op = op;
        value.status = op == ViewInterestOp::rejected || op == ViewInterestOp::resync ? ViewInterestStatus::stale : ViewInterestStatus::ok;
        messages.push_back(value);
    }
    auto area = request();
    area.inspections.clear();
    area.key.kind = ViewKind::area;
    area.toolset = true;
    messages.push_back(area);
    std::vector<std::string> bytes(messages.size());
    std::string error;
    ASSERT_TRUE(encode_view_interests(messages, bytes, error)) << error;
    EXPECT_EQ(bytes[0].substr(0, 4), "RNVI");
    EXPECT_EQ(bytes[0].size(), 67u);
    EXPECT_EQ(bytes[1].size(), 54u);
    std::vector<std::string_view> input;
    for (const auto& wire : bytes) {
        input.push_back(wire);
    }
    std::vector<ViewInterestMessage> output(messages.size());
    ASSERT_TRUE(decode_view_interests(input, output, error)) << error;
    EXPECT_EQ(output, messages);
}
TEST(ViewInterestProtocol, InvalidSelectionsContextAndTagsRejectWithoutPublication)
{
    const auto valid = request();
    std::string error, output = "retained";
    for (int variation = 0; variation < 12; ++variation) {
        auto bad = valid;
        if (variation == 0) { bad.key.context.subscription = 1; }
        if (variation == 1) { bad.key.context.sequence = 1; }
        if (variation == 2) { bad.key.context.world = 0; }
        if (variation == 3) { bad.request = 0; }
        if (variation == 4) { bad.request = UINT64_MAX; }
        if (variation == 5) { bad.inspections.clear(); }
        if (variation == 6) { bad.inspections.push_back(bad.inspections[0]); }
        if (variation == 7) { bad.inspections[0].object.type = nw::ObjectType::invalid; }
        if (variation == 8) { bad.op = ViewInterestOp::accepted; }
        if (variation == 9) { bad.status = ViewInterestStatus::denied; }
        if (variation == 10) { bad.toolset = true; }
        if (variation == 11) { bad.area.type = nw::ObjectType::creature; }
        EXPECT_FALSE(encode_view_interests(std::span{&bad, 1}, std::span{&output, 1}, error)) << variation;
        EXPECT_EQ(output, "retained");
    }
    std::string bytes;
    ASSERT_TRUE(encode_view_interests(std::span{&valid, 1}, std::span{&bytes, 1}, error));
    ViewInterestMessage decoded = valid;
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto input = std::string_view{bytes}.substr(0, length);
        EXPECT_FALSE(decode_view_interests(std::span{&input, 1}, std::span{&decoded, 1}, error));
        EXPECT_EQ(decoded, valid);
    }
    for (size_t offset : {size_t{0}, size_t{4}, size_t{6}, size_t{7}, size_t{48}, size_t{49}, size_t{50}}) {
        auto bad = bytes;
        bad[offset] = static_cast<char>(255);
        const std::string_view input = bad;
        EXPECT_FALSE(decode_view_interests(std::span{&input, 1}, std::span{&decoded, 1}, error)) << offset;
    }
    bytes += 'x';
    const std::string_view input = bytes;
    EXPECT_FALSE(decode_view_interests(std::span{&input, 1}, std::span{&decoded, 1}, error));
}
TEST(ViewInterestProtocol, BatchAndFieldLimitsAreEnforcedBeforeAllocation)
{
    auto value = request();
    value.inspections.clear();
    for (uint32_t i = 0; i < nw::object_inspection_batch_limit; ++i) {
        auto handle = value.area;
        handle.id = nw::ObjectID{i};
        value.inspections.push_back({handle});
    }
    std::string bytes, error;
    ASSERT_TRUE(encode_view_interests(std::span{&value, 1}, std::span{&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.size(), 54 + nw::object_inspection_batch_limit * 13);
    const std::string_view input = bytes;
    ViewInterestMessage decoded;
    ASSERT_TRUE(decode_view_interests(std::span{&input, 1}, std::span{&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, value);
    value.inspections.push_back(value.inspections[0]);
    EXPECT_FALSE(encode_view_interests(std::span{&value, 1}, std::span{&bytes, 1}, error));
    std::array<ViewInterestMessage, view_batch_limit + 1> too_many;
    std::array<std::string, view_batch_limit + 1> outputs;
    EXPECT_FALSE(encode_view_interests(too_many, outputs, error));
    EXPECT_FALSE(encode_view_interests(std::span{&decoded, 1}, {}, error));
    EXPECT_TRUE(encode_view_interests({}, {}, error));
    EXPECT_TRUE(decode_view_interests({}, {}, error));
}
} // namespace

TEST(ViewInterestProtocol, InspectionV2IsBoundedAndDoesNotChangeV1Controls)
{
    auto value = request();
    value.key.kind = ViewKind::inspections;
    value.inspections.clear();
    for (const auto& view : view_test::inspections().views) {
        value.inspections.push_back(view.selection);
    }
    std::string bytes, error;
    ASSERT_TRUE(encode_view_interests(std::span{&value, 1}, std::span{&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNVI\1\0\1\3", 8));
    EXPECT_EQ(bytes.size(), 54 + 13 * value.inspections.size());
    ViewInterestMessage output;
    const std::string_view input = bytes;
    ASSERT_TRUE(decode_view_interests(std::span{&input, 1}, std::span{&output, 1}, error)) << error;
    EXPECT_EQ(output, value);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto truncated = input.substr(0, length);
        EXPECT_FALSE(decode_view_interests(std::span{&truncated, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, value);
    }
    for (size_t offset : {4u, 7u, 50u, 62u, 63u}) {
        auto bad = bytes;
        bad[offset] = char(255);
        const std::string_view invalid = bad;
        EXPECT_FALSE(decode_view_interests(std::span{&invalid, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, value);
    }
    for (int mode = 0; mode < 7; ++mode) {
        auto bad = value;
        if (mode == 0) { bad.inspections.clear(); }
        if (mode == 1) { bad.inspections.push_back(bad.inspections[0]); }
        if (mode == 2) { bad.inspections.resize(nw::object_inspection_batch_limit + 1); }
        if (mode == 3) { bad.toolset = true; }
        if (mode == 4) { bad.variables = {{value.area}}; }
        if (mode == 5) { bad.inspections[0].surface = static_cast<nw::ObjectInspectionSurface>(99); }
        if (mode == 6) { bad.inspections[0].language = nw::LanguageID::invalid; }
        std::string retained = "saved";
        EXPECT_FALSE(encode_view_interests(std::span{&bad, 1}, std::span{&retained, 1}, error)) << mode;
        EXPECT_EQ(retained, "saved");
    }
    auto legacy = request();
    legacy.key.kind = ViewKind::area;
    legacy.inspections.clear();
    ASSERT_TRUE(encode_view_interests({&legacy, 1}, {&bytes, 1}, error));
    EXPECT_EQ(bytes[4], 1);
    EXPECT_EQ(bytes.size(), 54u);
    auto control = value;
    control.key.context.subscription = 3;
    control.inspections.clear();
    for (auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close, ViewInterestOp::closed, ViewInterestOp::resync}) {
        control.op = op;
        control.status = op == ViewInterestOp::resync ? ViewInterestStatus::stale : ViewInterestStatus::ok;
        ASSERT_TRUE(encode_view_interests(std::span{&control, 1}, std::span{&bytes, 1}, error)) << error;
        const std::string_view wire = bytes;
        ASSERT_TRUE(decode_view_interests(std::span{&wire, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, control);
        EXPECT_EQ(bytes.size(), 54u);
    }
}

TEST(ViewInterestProtocol, ListV3CarriesExactSourceSequenceAndBoundedPageSelections)
{
    auto value = request();
    value.key.kind = ViewKind::lists;
    value.inspections.clear();
    value.source_sequence = 12;
    value.lists = {view_test::lists().pages[0].selection};
    std::string bytes, error;
    ASSERT_TRUE(encode_view_interests(std::span{&value, 1}, std::span{&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNVI\1\0\1\4", 8));
    EXPECT_EQ(bytes.size(), 83u);
    EXPECT_EQ(bytes[50], 12);
    EXPECT_EQ(bytes[58], 1);
    const std::string_view input = bytes;
    ViewInterestMessage output;
    ASSERT_TRUE(decode_view_interests(std::span{&input, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output, value);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto truncated = input.substr(0, length);
        EXPECT_FALSE(decode_view_interests(std::span{&truncated, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, value);
    }
    for (size_t offset : {4u, 7u, 57u, 58u, 69u, 70u, 71u, 82u}) {
        auto bad = bytes;
        bad[offset] = char(255);
        const std::string_view invalid = bad;
        EXPECT_FALSE(decode_view_interests(std::span{&invalid, 1}, std::span{&output, 1}, error)) << offset;
        EXPECT_EQ(output, value);
    }
    for (int mode = 0; mode < 9; ++mode) {
        auto bad = value;
        if (mode == 0) { bad.lists.clear(); }
        if (mode == 1) { bad.lists.push_back(bad.lists[0]); }
        if (mode == 2) { bad.source_sequence = UINT64_MAX; }
        if (mode == 3) { bad.variables = {{value.area}}; }
        if (mode == 4) { bad.inspections = {{value.area}}; }
        if (mode == 5) { bad.toolset = true; }
        if (mode == 6) { bad.lists[0].count = 0; }
        if (mode == 7) { bad.lists[0].count = nw::object_list_page_limit + 1; }
        if (mode == 8) { bad.lists.resize(nw::object_list_batch_limit + 1); }
        std::string retained = "saved";
        EXPECT_FALSE(encode_view_interests(std::span{&bad, 1}, std::span{&retained, 1}, error)) << mode;
        EXPECT_EQ(retained, "saved");
    }
    auto control = value;
    control.lists.clear();
    control.source_sequence = 0;
    control.key.context.subscription = 3;
    control.key.context.sequence = 12;
    for (auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close, ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
        control.op = op;
        control.status = op == ViewInterestOp::resync || op == ViewInterestOp::rejected ? ViewInterestStatus::stale : ViewInterestStatus::ok;
        ASSERT_TRUE(encode_view_interests(std::span{&control, 1}, std::span{&bytes, 1}, error));
        EXPECT_EQ(bytes.size(), 62u);
        const std::string_view wire = bytes;
        ASSERT_TRUE(decode_view_interests(std::span{&wire, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, control);
        control.source_sequence = 12;
        EXPECT_FALSE(valid_view_interest(control, error));
        control.source_sequence = 0;
    }
    value.source_sequence = 0;
    EXPECT_TRUE(valid_view_interest(value, error));
    for (auto kind : {ViewKind::area, ViewKind::inspections}) {
        auto bad = request();
        bad.key.kind = kind;
        if (kind == ViewKind::area) { bad.inspections.clear(); }
        bad.source_sequence = 12;
        EXPECT_FALSE(valid_view_interest(bad, error));
    }
}

TEST(ViewInterestProtocol, InventoryV9CarriesOnlyBoundedSelectedPages)
{
    auto value = request();
    value.key.kind = ViewKind::inventory_pages;
    value.inspections.clear();
    value.source_sequence = 12;
    value.inventory_pages = {view_test::inventory_pages().pages[0].selection,
        view_test::inventory_pages().pages[1].selection};
    std::string bytes, error;
    ASSERT_TRUE(encode_view_interests(std::span{&value, 1}, std::span{&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNVI\1\0\1\12", 8));
    EXPECT_EQ(bytes.size(), 62 + 9 * value.inventory_pages.size());
    ViewInterestMessage decoded;
    const std::string_view input = bytes;
    ASSERT_TRUE(decode_view_interests(std::span{&input, 1}, std::span{&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, value);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto truncated = input.substr(0, length);
        EXPECT_FALSE(decode_view_interests(std::span{&truncated, 1}, std::span{&decoded, 1}, error));
        EXPECT_EQ(decoded, value);
    }
    for (size_t offset : {4u, 7u, 58u, 69u}) {
        auto corrupt = bytes;
        corrupt[offset] = char(255);
        const std::string_view invalid = corrupt;
        EXPECT_FALSE(decode_view_interests(std::span{&invalid, 1}, std::span{&decoded, 1}, error)) << offset;
        EXPECT_EQ(decoded, value);
    }
    auto extended = bytes + 'x';
    const std::string_view trailing = extended;
    EXPECT_FALSE(decode_view_interests(std::span{&trailing, 1}, std::span{&decoded, 1}, error));
    EXPECT_EQ(decoded, value);
    for (int mode = 0; mode < 9; ++mode) {
        auto invalid = value;
        if (mode == 0) { invalid.inventory_pages.clear(); }
        if (mode == 1) { invalid.inventory_pages.push_back(invalid.inventory_pages[0]); }
        if (mode == 2) { invalid.inventory_pages.resize(view_batch_limit + 1); }
        if (mode == 3) { invalid.inventory_pages[0].owner.type = nw::ObjectType::area; }
        if (mode == 4) { invalid.inventory_pages[0].owner.version = nw::ObjectHandle::max_version; }
        if (mode == 5) { invalid.inspections = request().inspections; }
        if (mode == 6) { invalid.toolset = true; }
        if (mode == 7) { invalid.source_sequence = UINT64_MAX; }
        if (mode == 8) { invalid.area.type = nw::ObjectType::creature; }
        std::string retained = "saved";
        EXPECT_FALSE(encode_view_interests(std::span{&invalid, 1}, std::span{&retained, 1}, error)) << mode;
        EXPECT_EQ(retained, "saved");
    }
    auto control = value;
    control.key.context.subscription = 3;
    control.key.context.sequence = 12;
    control.inventory_pages.clear();
    control.source_sequence = 0;
    for (auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close,
             ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
        control.op = op;
        control.status = op == ViewInterestOp::rejected || op == ViewInterestOp::resync
            ? ViewInterestStatus::stale
            : ViewInterestStatus::ok;
        ASSERT_TRUE(encode_view_interests(std::span{&control, 1}, std::span{&bytes, 1}, error)) << error;
        EXPECT_EQ(bytes.size(), 62u);
        const std::string_view wire = bytes;
        ASSERT_TRUE(decode_view_interests(std::span{&wire, 1}, std::span{&decoded, 1}, error));
        EXPECT_EQ(decoded, control);
        control.inventory_pages = value.inventory_pages;
        EXPECT_FALSE(valid_view_interest(control, error));
        control.inventory_pages.clear();
    }
}

TEST(ViewInterestProtocol, ItemIconV10CarriesOrderedFullHandlesAndVariant)
{
    auto value = request();
    value.key.kind = ViewKind::item_icons;
    value.inspections.clear();
    value.source_sequence = 12;
    value.icon_variant = 1;
    value.icon_items = {view_test::item_icons().icons.items[0].item,
        view_test::item_icons().icons.items[1].item};
    std::string bytes, error;
    ASSERT_TRUE(encode_view_interests({&value, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNVI\1\0\1\13", 8));
    EXPECT_EQ(bytes.size(), 63 + 8 * value.icon_items.size());
    const std::string_view wire = bytes;
    ViewInterestMessage decoded;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, value);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto truncated = wire.substr(0, length);
        EXPECT_FALSE(decode_view_interests({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, value);
    }
    auto bad = bytes;
    bad[58] = 2; // Variant follows source sequence.
    std::string_view invalid = bad;
    EXPECT_FALSE(decode_view_interests({&invalid, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded, value);
    for (int mode = 0; mode < 6; ++mode) {
        auto rejected = value;
        if (mode == 0) { rejected.icon_items.clear(); }
        if (mode == 1) { rejected.icon_items.resize(nw::object_list_page_limit + 1); }
        if (mode == 2) { rejected.icon_items[0].type = nw::ObjectType::creature; }
        if (mode == 3) { rejected.icon_items[0].version = nw::ObjectHandle::max_version; }
        if (mode == 4) { rejected.icon_variant = 2; }
        if (mode == 5) { rejected.source_sequence = UINT64_MAX; }
        std::string retained = "saved";
        EXPECT_FALSE(encode_view_interests({&rejected, 1}, {&retained, 1}, error)) << mode;
        EXPECT_EQ(retained, "saved");
    }
    auto control = value;
    control.op = ViewInterestOp::accepted;
    control.key.context.subscription = 3;
    control.key.context.sequence = 12;
    control.source_sequence = 0;
    control.icon_items.clear();
    ASSERT_TRUE(encode_view_interests({&control, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.size(), 63u);
    const std::string_view accepted_wire = bytes;
    ASSERT_TRUE(decode_view_interests({&accepted_wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, control);
}

TEST(ViewInterestProtocol, ModuleV4UsesAnExplicitRootAndOnlyItsOwnDetailsSelection)
{
    const auto source = view_test::module();
    ViewInterestMessage value{ViewInterestOp::open, {ViewKind::module, {456, 0, 0}}, 1};
    value.module = source.view.selection.object;
    value.inspections = {source.view.selection};
    std::string bytes, error;
    ASSERT_TRUE(encode_view_interests(std::span{&value, 1}, std::span{&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNVI\1\0\1\5", 8));
    EXPECT_EQ(bytes.size(), 67u);
    const std::string_view input = bytes;
    ViewInterestMessage output;
    ASSERT_TRUE(decode_view_interests(std::span{&input, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output, value);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto bad = input.substr(0, length);
        EXPECT_FALSE(decode_view_interests(std::span{&bad, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, value);
    }
    for (int mode = 0; mode < 9; ++mode) {
        auto bad = value;
        if (mode == 0) { bad.area = view_test::area().view.area; }
        if (mode == 1) { bad.inspections.clear(); }
        if (mode == 2) { bad.inspections.push_back(bad.inspections[0]); }
        if (mode == 3) { ++bad.inspections[0].object.version; }
        if (mode == 4) { bad.module = view_test::area().view.area; }
        if (mode == 5) { bad.toolset = true; }
        if (mode == 6) { bad.source_sequence = 1; }
        if (mode == 7) { bad.lists = {view_test::lists().pages[0].selection}; }
        if (mode == 8) { bad.inspections[0].language = nw::LanguageID::invalid; }
        std::string saved = "saved";
        EXPECT_FALSE(encode_view_interests(std::span{&bad, 1}, std::span{&saved, 1}, error)) << mode;
        EXPECT_EQ(saved, "saved");
    }
    value.inspections.clear();
    value.key.context.subscription = 4;
    for (auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close, ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
        value.op = op;
        value.status = op == ViewInterestOp::rejected || op == ViewInterestOp::resync ? ViewInterestStatus::stale : ViewInterestStatus::ok;
        ASSERT_TRUE(encode_view_interests(std::span{&value, 1}, std::span{&bytes, 1}, error));
        const std::string_view wire = bytes;
        ASSERT_TRUE(decode_view_interests(std::span{&wire, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(value, output);
        EXPECT_EQ(bytes.size(), 54u);
    }
}

TEST(ViewInterestProtocol, VariablesV5CarriesExplicitScopeAndExactSourceSequence)
{
    std::vector<ViewInterestMessage> source;
    for (bool module : {false, true}) {
        const auto snapshot = view_test::variables(false, module);
        ViewInterestMessage value{ViewInterestOp::open, {ViewKind::variables, {456, 0, 0}}, 1};
        if (module) {
            value.module = snapshot.scope;
        } else {
            value.area = snapshot.scope;
        }
        value.source_sequence = 12;
        value.variables = {snapshot.pages[0].selection};
        source.push_back(value);
        value.variables.clear();
        value.source_sequence = 0;
        value.key.context = snapshot.context;
        for (auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close,
                 ViewInterestOp::closed, ViewInterestOp::rejected, ViewInterestOp::resync}) {
            value.op = op;
            value.status = op == ViewInterestOp::rejected || op == ViewInterestOp::resync ? ViewInterestStatus::stale : ViewInterestStatus::ok;
            source.push_back(value);
        }
    }
    std::vector<std::string> bytes(source.size());
    std::string error;
    ASSERT_TRUE(encode_view_interests(source, bytes, error)) << error;
    EXPECT_EQ(bytes[0].substr(0, 8), std::string("RNVI\1\0\1\6", 8));
    EXPECT_EQ(bytes[0].size(), 78u);
    EXPECT_EQ(bytes[1].size(), 62u);
    std::vector<std::string_view> input;
    for (const auto& wire : bytes) {
        input.push_back(wire);
    }
    std::vector<ViewInterestMessage> output(source.size());
    ASSERT_TRUE(decode_view_interests(input, output, error)) << error;
    EXPECT_EQ(output, source);
    auto decoded = source[0];
    for (size_t length = 0; length < bytes[0].size(); ++length) {
        const std::string_view truncated{bytes[0].data(), length};
        EXPECT_FALSE(decode_view_interests({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, source[0]);
    }
    for (size_t offset : {4u, 7u, 58u, 74u}) {
        auto bad = bytes[0];
        bad[offset] = static_cast<char>(255);
        const std::string_view wire = bad;
        EXPECT_FALSE(decode_view_interests({&wire, 1}, {&decoded, 1}, error)) << offset;
        EXPECT_EQ(decoded, source[0]);
    }
}

TEST(ViewInterestProtocol, VariablesRejectMixedScopesSelectionsAndUnsupportedControls)
{
    ViewInterestMessage good{ViewInterestOp::open, {ViewKind::variables, {456, 0, 0}}, 1};
    good.module = view_test::module().view.selection.object;
    good.variables = {{good.module}};
    std::string error;
    for (int mode = 0; mode < 12; ++mode) {
        auto bad = good;
        if (mode == 0) { bad.area = view_test::area().view.area; }
        if (mode == 1) { bad.variables[0].owner = view_test::area().view.area; }
        if (mode == 2) { bad.source_sequence = UINT64_MAX; }
        if (mode == 3) { bad.toolset = true; }
        if (mode == 4) { bad.variables.push_back(bad.variables[0]); }
        if (mode == 5) { bad.variables.clear(); }
        if (mode == 6) { bad.variables[0].count = nw::scalar_variable_page_limit + 1; }
        if (mode == 7) { bad.variables[0].first = UINT32_MAX; }
        if (mode == 8) { bad.inspections = {{good.module}}; }
        if (mode == 9) { bad.lists = {view_test::lists().pages[0].selection}; }
        if (mode == 10) {
            bad.key.kind = ViewKind::module;
            bad.inspections = {{good.module}};
        }
        if (mode == 11) {
            bad.op = ViewInterestOp::close;
            bad.key.context.subscription = 1;
            bad.variables.clear();
            bad.source_sequence = 1;
        }
        const std::array input{good, bad};
        std::array<std::string, 2> output{"one", "two"};
        EXPECT_FALSE(encode_view_interests(input, output, error)) << mode;
        EXPECT_EQ(output[0], "one");
        EXPECT_EQ(output[1], "two");
    }
}

TEST(ViewInterestProtocol, ValueListSelectionsUseExistingV3LayoutAndExactSequence)
{
    auto snapshot = view_test::value_lists();
    snapshot.pages.push_back(view_test::property_lists().pages[0]);
    ViewInterestMessage value{ViewInterestOp::open, {ViewKind::lists, {456, 0, 0}}, 1, snapshot.scope};
    value.source_sequence = 12;
    for (const auto& page : snapshot.pages) {
        value.lists.push_back(page.selection);
    }
    std::string bytes, error;
    ASSERT_TRUE(encode_view_interests({&value, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNVI\1\0\1\4", 8));
    const std::string_view wire = bytes;
    ViewInterestMessage output;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&output, 1}, error));
    EXPECT_EQ(output, value);
    output.lists.back().owner.type = nw::ObjectType::creature;
    EXPECT_FALSE(valid_view_interest(output, error));
    output = value;
    output.lists[0].owner.type = nw::ObjectType::sound;
    EXPECT_FALSE(valid_view_interest(output, error));
}

TEST(ViewInterestProtocol, PropsetManifestAndSelectedPagesUseTheirExplicitVersions)
{
    using namespace nw;
    ViewInterestMessage manifest{ViewInterestOp::open, {ViewKind::propset_manifest, {456, 0, 0}}, 1};
    auto baseline = manifest;
    baseline.key.kind = ViewKind::propset_baseline;
    baseline.area = view_test::area().view.area;
    baseline.propset_generation = 9;
    baseline.manifest_subscription = 1;
    baseline.source_sequence = 12;
    const ObjectHandle owner{ObjectID{2}, ObjectType::creature, 1};
    for (uint32_t i = 0; i < 128; ++i) {
        baseline.propset_fields.push_back({{owner, 1, 2}, i * 128, 128});
    }
    std::array<ViewInterestMessage, 2> input{manifest, baseline}, output;
    std::array<std::string, 2> bytes;
    std::string error;
    ASSERT_TRUE(encode_view_interests(input, bytes, error)) << error;
    EXPECT_EQ(bytes[0].size(), 78);
    EXPECT_EQ(bytes[1].size(), 86 + 128 * 24);
    EXPECT_EQ(static_cast<uint8_t>(bytes[1][4]), 1);
    EXPECT_EQ(static_cast<uint8_t>(bytes[0][4]), 1);
    std::array<std::string_view, 2> wire{bytes[0], bytes[1]};
    ASSERT_TRUE(decode_view_interests(wire, output, error)) << error;
    EXPECT_EQ(output, input);
    for (auto value : input) {
        value.key.context = {456, 2, 12};
        value.propset_generation = 9;
        value.source_sequence = 0;
        value.propset_fields.clear();
        for (auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close, ViewInterestOp::closed, ViewInterestOp::resync}) {
            value.op = op;
            value.status = op == ViewInterestOp::resync ? ViewInterestStatus::stale : ViewInterestStatus::ok;
            ASSERT_TRUE(encode_view_interests(std::span{&value, 1}, std::span{bytes}.first(1), error)) << error;
            wire[0] = bytes[0];
            ASSERT_TRUE(decode_view_interests(std::span{wire}.first(1), std::span{output}.first(1), error)) << error;
            EXPECT_EQ(output[0], value);
        }
    }
}

TEST(ViewInterestProtocol, PropsetMalformedContextsAndSelectionsPreserveOutput)
{
    using namespace nw;
    ViewInterestMessage valid{ViewInterestOp::open, {ViewKind::propset_baseline, {456, 0, 0}}, 1, view_test::area().view.area};
    valid.propset_generation = 9;
    valid.manifest_subscription = 1;
    const ObjectHandle owner{ObjectID{2}, ObjectType::creature, 1};
    valid.propset_fields = {{{owner, 1, 2}, 0, 128}};
    std::string error, bytes;
    ASSERT_TRUE(encode_view_interests(std::span{&valid, 1}, std::span{&bytes, 1}, error)) << error;
    auto output = valid;
    for (int mode = 0; mode < 10; ++mode) {
        auto bad = valid;
        switch (mode) {
        case 0:
            bad.propset_generation = 0;
            break;
        case 1:
            bad.manifest_subscription = 0;
            break;
        case 2:
            bad.manifest_subscription = UINT64_MAX;
            break;
        case 3:
            bad.propset_fields[0].count = 129;
            break;
        case 4:
            bad.propset_fields[0].first = 65537;
            break;
        case 5:
            bad.propset_fields[0].target.schema = 0;
            break;
        case 6:
            bad.propset_fields.push_back(bad.propset_fields[0]);
            break;
        case 7:
            bad.propset_fields.clear();
            break;
        case 8:
            bad.key.kind = ViewKind::propset_manifest;
            break;
        case 9:
            for (uint32_t i = 0; i < 16; ++i) {
                auto field = bad.propset_fields[0];
                field.target.owner.id = ObjectID{3 + i};
                bad.propset_fields.push_back(field);
            }
            break;
        }
        std::string preserved = "before";
        EXPECT_FALSE(encode_view_interests(std::span{&bad, 1}, std::span{&preserved, 1}, error)) << mode;
        EXPECT_EQ(preserved, "before");
    }
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto wire = std::string_view{bytes}.substr(0, length);
        EXPECT_FALSE(decode_view_interests(std::span{&wire, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output, valid);
    }
    for (size_t offset : {size_t{4}, size_t{7}, size_t{82}, size_t{93}, size_t{97}}) {
        auto changed = bytes;
        changed[offset] = char(255);
        const std::string_view wire = changed;
        EXPECT_FALSE(decode_view_interests(std::span{&wire, 1}, std::span{&output, 1}, error)) << offset;
        EXPECT_EQ(output, valid);
    }
    bytes += 'x';
    const std::string_view wire = bytes;
    EXPECT_FALSE(decode_view_interests(std::span{&wire, 1}, std::span{&output, 1}, error));
}

namespace {

TEST(ViewInterestProtocol, NamedPresentationsUseVersionEightAndPreserveControlIdentity)
{
    using namespace nw;
    ViewInterestMessage input{ViewInterestOp::open, {ViewKind::inspections, {456, 0, 0}}, 5, view_test::area().view.area};
    input.propset_generation = 9;
    input.manifest_subscription = 3;
    input.source_sequence = 12;
    for (uint32_t i = 0; i < 16; ++i) {
        auto name = std::string(256, 'x');
        name.back() = char('a' + i);
        input.information.push_back({view_test::inspections().views[0].selection.object, name, uint8_t(i % 2 + 1)});
    }
    ViewInterestMessage output;
    std::string bytes, error;
    ASSERT_TRUE(encode_view_interests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[4]), 1);
    EXPECT_EQ(uint8_t(bytes[48]), 0x10u);
    EXPECT_EQ(bytes.size(), view_interest_message_limit);
    std::string_view wire = bytes;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    for (size_t size = 0; size < bytes.size(); ++size) {
        wire = std::string_view{bytes}.substr(0, size);
        EXPECT_FALSE(decode_view_interests({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    for (int mode = 0; mode < 8; ++mode) {
        auto bad = input;
        switch (mode) {
        case 0:
            bad.propset_generation = 0;
            break;
        case 1:
            bad.manifest_subscription = 0;
            break;
        case 2:
            bad.information[0].client = 3;
            break;
        case 3:
            bad.information[0].view = std::string("bad\xff", 4);
            break;
        case 4:
            bad.information[0].view += 'x';
            break;
        case 5:
            bad.information[0] = bad.information[1];
            break;
        case 6:
            bad.inspections = {{bad.area}};
            break;
        case 7:
            bad.source_sequence = UINT64_MAX;
            break;
        }
        std::string preserved = "before";
        EXPECT_FALSE(encode_view_interests({&bad, 1}, {&preserved, 1}, error)) << mode;
        EXPECT_EQ(preserved, "before");
    }
    input.information.clear();
    input.source_sequence = 0;
    input.key.context = {456, 4, 12};
    for (const auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close, ViewInterestOp::closed, ViewInterestOp::resync}) {
        input.op = op;
        input.status = op == ViewInterestOp::resync ? ViewInterestStatus::stale : ViewInterestStatus::ok;
        ASSERT_TRUE(encode_view_interests({&input, 1}, {&bytes, 1}, error));
        wire = bytes;
        ASSERT_TRUE(decode_view_interests({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
        bytes[48] = 0; // Never reinterpret as fixed inspection controls.
        EXPECT_FALSE(decode_view_interests({&wire, 1}, {&output, 1}, error));
    }
}

}

TEST(ViewInterestProtocol, PropsetRulesGenerationRoundTripsAcrossAcceptanceAndControls)
{
    using namespace nw;
    ViewInterestMessage input{ViewInterestOp::open, {ViewKind::propset_baseline, {456, 0, 0}}, 1, view_test::area().view.area};
    input.propset_generation = 9;
    input.manifest_subscription = 1;
    input.catalogue_generation = UINT64_MAX;
    input.propset_fields = {{{view_test::area().view.area, 1, 1}, 0, 1}};
    std::string bytes, error;
    ASSERT_TRUE(encode_view_interests({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(74, 8), std::string(8, char(0xff)));
    EXPECT_EQ(bytes.size(), 86 + 24);
    ViewInterestMessage output;
    std::string_view wire = bytes;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    bytes[4] = 7;
    bytes.erase(74, 8); // Former baseline layout is not silently treated as current.
    wire = bytes;
    EXPECT_FALSE(decode_view_interests({&wire, 1}, {&output, 1}, error));
    EXPECT_EQ(output, input);
    input.key.context.subscription = 2;
    input.propset_fields.clear();
    for (const auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close, ViewInterestOp::closed, ViewInterestOp::resync}) {
        input.op = op;
        input.status = op == ViewInterestOp::resync ? ViewInterestStatus::stale : ViewInterestStatus::ok;
        ASSERT_TRUE(encode_view_interests({&input, 1}, {&bytes, 1}, error)) << error;
        wire = bytes;
        ASSERT_TRUE(decode_view_interests({&wire, 1}, {&output, 1}, error)) << error;
        EXPECT_EQ(output, input);
    }
}

namespace {
TEST(ViewInterestProtocol, TypedRecordRequestsAndControlsRoundTripWithoutProfileEnums)
{
    auto open = record_test::request();
    std::vector<ViewInterestMessage> input{open};
    auto module = open;
    module.module = nw::ObjectHandle{nw::ObjectID{7}, nw::ObjectType::module, 1};
    module.area = nw::ObjectHandle{};
    module.records[0].owner = module.module;
    input.push_back(module);
    for (auto op : {ViewInterestOp::accepted, ViewInterestOp::applied, ViewInterestOp::close,
             ViewInterestOp::closed, ViewInterestOp::resync, ViewInterestOp::rejected}) {
        auto control = open;
        control.op = op;
        control.records.clear();
        control.source_sequence = 0;
        control.key.context = {7, 2, 3};
        if (op == ViewInterestOp::resync || op == ViewInterestOp::rejected) { control.status = ViewInterestStatus::stale; }
        input.push_back(control);
    }
    std::vector<std::string> bytes(input.size());
    std::string error;
    ASSERT_TRUE(encode_view_interests(input, bytes, error)) << error;
    EXPECT_EQ(bytes[0].substr(0, 8), std::string("RNVI\1\0\1\16", 8));
    EXPECT_EQ(bytes[0].size(), 111u);
    std::vector<std::string_view> wire(bytes.begin(), bytes.end());
    std::vector<ViewInterestMessage> output(input.size());
    ASSERT_TRUE(decode_view_interests(wire, output, error)) << error;
    EXPECT_EQ(output, input);
    for (size_t length = 0; length < bytes[0].size(); ++length) {
        const auto truncated = wire[0].substr(0, length);
        EXPECT_FALSE(decode_view_interests({&truncated, 1}, {&output[0], 1}, error));
        EXPECT_EQ(output[0], open);
    }
    for (auto scope : {nw::ObjectType::area, nw::ObjectType::module, nw::ObjectType::creature}) {
        auto extended = open;
        extended.area = nw::ObjectHandle{};
        const nw::ObjectHandle owner{nw::ObjectID{1}, scope, 2};
        if (scope == nw::ObjectType::area) {
            extended.area = owner;
        } else if (scope == nw::ObjectType::module) {
            extended.module = owner;
        } else {
            extended.object = owner;
        }
        extended.records[0].owner = owner;
        extended.records[0].arguments.push_back(-19);
        std::string encoded;
        ASSERT_TRUE(encode_view_interests({&extended, 1}, {&encoded, 1}, error)) << error;
        EXPECT_EQ(uint8_t(encoded[4]), view_interest_version);
        std::string_view view = encoded;
        ViewInterestMessage decoded;
        ASSERT_TRUE(decode_view_interests({&view, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(decoded, extended);
        encoded[4] = 2;
        EXPECT_FALSE(decode_view_interests({&view, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, extended);
    }
    for (int mode = 0; mode < 14; ++mode) {
        auto bad = open;
        if (mode == 0) { bad.records.clear(); }
        if (mode == 1) { bad.records.resize(17, bad.records[0]); }
        if (mode == 2) { bad.records.push_back(bad.records[0]); }
        if (mode == 3) { bad.records[0].client = 3; }
        if (mode == 4) { bad.records[0].view = 0; }
        if (mode == 5) { bad.records[0].arguments.resize(4); }
        if (mode == 6) { bad.records[0].owner = module.module; }
        if (mode == 7) { bad.propset_generation = 0; }
        if (mode == 8) { bad.manifest_subscription = 0; }
        if (mode == 9) { bad.catalogue_generation = 0; }
        if (mode == 10) { bad.key.kind = ViewKind::area; }
        if (mode == 11) { bad.source_sequence = UINT64_MAX; }
        if (mode == 12) { bad.records[0].owner.version = nw::ObjectHandle::max_version; }
        if (mode == 13) { bad.records[0].view = 257; }
        std::string retained = "retained";
        EXPECT_FALSE(encode_view_interests({&bad, 1}, {&retained, 1}, error)) << mode;
        EXPECT_EQ(retained, "retained");
    }
}
} // namespace
