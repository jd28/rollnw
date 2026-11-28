#include <gtest/gtest.h>

#include <nlohmann/json.hpp>
#include <nw/server/dependency_protocol.hpp>
#include <nw/server/protocol.hpp>

namespace {
using namespace nw::server;
using Json = nlohmann::json;

Status decode(std::string_view text, ClientMessage& output)
{
    const std::array input{text};
    std::array<Status, 1> results{};
    EXPECT_TRUE(decode_client_messages(input, std::span{&output, 1}, results));
    return results[0];
}

TEST(ServerProtocol, TokenlessHelloRetainsVersionAndSchemaValidation)
{
    ClientMessage message;
    message.token.fill(0x11);
    ASSERT_EQ(decode(R"({"version":2,"kind":"hello"})", message), Status::ok);
    EXPECT_EQ(message.kind, MessageKind::hello);
    EXPECT_EQ(message.token, AccessToken{});
    for (std::string_view bad : {
             R"({"version":1,"kind":"hello"})",
             R"({"version":2,"kind":"hello","bypass_authentication":true})",
             R"({"version":2,"kind":"hello","token":""})",
             R"({"version":2,"kind":"hello","token":null})"}) {
        EXPECT_EQ(decode(bad, message), Status::invalid_input);
    }
}

TEST(ServerProtocol, DependencyBatchesRoundTripWithoutPathsOrWorldObjects)
{
    std::array messages{ModuleDependencyMessage{1, {}, {}},
        ModuleDependencyMessage{UINT64_MAX, {"~catacomb", "pk_top_v2.2"}, "custom"}};
    std::array<std::string, 2> encoded;
    ASSERT_TRUE(encode_module_dependencies(messages, encoded));
    EXPECT_EQ(Json::parse(encoded[0])["haks"], Json::array());
    EXPECT_EQ(Json::parse(encoded[0])["tlk"], "");
    const std::array<std::string_view, 2> input{encoded[0], encoded[1]};
    std::array<ModuleDependencyMessage, 2> decoded;
    ASSERT_TRUE(decode_module_dependencies(input, decoded));
    EXPECT_TRUE(decoded[0].haks.empty());
    EXPECT_TRUE(decoded[0].tlk.empty());
    EXPECT_EQ(decoded[1].world, UINT64_MAX);
    EXPECT_EQ(decoded[1].haks, messages[1].haks);
    EXPECT_EQ(decoded[1].tlk, messages[1].tlk);
    messages[0].haks.resize(module_hak_limit + 1, "valid");
    EXPECT_FALSE(encode_module_dependencies(messages, encoded));
    EXPECT_TRUE(encoded[0].empty());
    EXPECT_FALSE(encoded[1].empty());
    EXPECT_FALSE(encode_module_dependencies(messages, std::span{encoded}.first(1)));
}

TEST(ServerProtocol, DependencyBoundaryRejectsMalformedAndLegacyMessages)
{
    const Json base{{"version", protocol_version}, {"kind", "module_dependencies"}, {"world", "1"},
        {"haks", Json::array()}, {"tlk", ""}};
    const auto rejected = [&](const Json& value) {
        const auto encoded = value.dump();
        const std::array<std::string_view, 2> input{encoded, "{}"};
        std::array<ModuleDependencyMessage, 2> output;
        EXPECT_FALSE(decode_module_dependencies(input, output));
        EXPECT_EQ(output[0].world, 0u);
        EXPECT_TRUE(output[0].haks.empty());
    };
    auto value = base;
    value["version"] = 1;
    rejected(value);
    value = base;
    value["world"] = "0";
    rejected(value);
    for (const std::string& name : std::vector<std::string>{"../escape", "C:\\escape", "/escape", "..", "", std::string(module_dependency_name_limit + 1, 'a')}) {
        value = base;
        value["haks"] = Json::array({name});
        rejected(value);
        if (!name.empty()) {
            value = base;
            value["tlk"] = name;
            rejected(value);
        }
    }
    value = base;
    value["haks"] = std::vector<std::string>(module_hak_limit + 1, "valid");
    rejected(value);
    value = base;
    value["tlk"] = nullptr;
    rejected(value);
    value = base;
    value["haks"] = Json::array({42});
    rejected(value);
    value = base;
    value["local_path"] = "/server/private";
    rejected(value);
    ClientMessage ready;
    EXPECT_EQ(decode(R"({"version":2,"kind":"dependencies_ready","world":"1"})", ready), Status::ok);
    EXPECT_EQ(ready.kind, MessageKind::dependencies_ready);
    EXPECT_EQ(decode(R"({"version":2,"kind":"dependencies_ready","world":"0"})", ready), Status::invalid_input);
    EXPECT_EQ(decode(R"({"version":1,"kind":"dependencies_ready","world":"1"})", ready), Status::invalid_input);
}

TEST(ServerProtocol, PreservesFullWidthIncarnationsAndRejectsRetiredOperations)
{
    ClientMessage output;
    Json value{{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", "18446744073709551615"}};
    ASSERT_EQ(decode(value.dump(), output), Status::ok);
    EXPECT_EQ(output.world, UINT64_MAX);
    for (const Json& bad : {Json(3), Json("03"), Json("-1"), Json("18446744073709551616")}) {
        value["world"] = bad;
        EXPECT_EQ(decode(value.dump(), output), Status::invalid_input);
    }
    for (const auto* kind : {"inspect", "subscribe", "equipment"}) {
        value = {{"version", protocol_version}, {"kind", kind}, {"world", "1"}, {"actor", "2"}};
        EXPECT_EQ(decode(value.dump(), output), Status::invalid_input);
        EXPECT_EQ(output.world, 0u);
    }
    EXPECT_EQ(decode(R"({"version":2,"kind":"equipment","operation":"assign","world":"1","sequence":"1","grant_generation":"1","actor":"2","expected_revision":0,"changes":[{"slot":10,"before":"0","after":"3"}]})", output), Status::invalid_input);
}

TEST(ServerProtocol, RejectsMalformedOversizedAndAuthorityFields)
{
    ClientMessage output;
    for (std::string_view text : {"", "{", "[]", "null", "[[[[[[[[[0]]]]]]]]]",
             R"({"version":3,"kind":"hello"})",
             R"({"version":3,"version":2,"kind":"hello"})",
             R"({"version":2,"kind":"hello","permissions":7})",
             R"({"version":2,"kind":"hello","session_index":0})",
             R"({"version":2,"kind":"hello","token":"xyz"})"}) {
        EXPECT_EQ(decode(text, output), Status::invalid_input) << text;
        EXPECT_EQ(output.token, AccessToken{});
    }
    EXPECT_EQ(decode(std::string(max_message_bytes + 1, ' '), output), Status::invalid_input);
}

TEST(ServerProtocol, MixedBatchesHaveIndependentErrorsAndCapacityIsCheckedFirst)
{
    const std::array<std::string_view, 2> input{
        R"({"version":2,"kind":"dependencies_ready","world":"2"})", "bad"};
    std::array<ClientMessage, 2> output;
    std::array<Status, 2> results{};
    ASSERT_TRUE(decode_client_messages(input, output, results));
    EXPECT_EQ(results[0], Status::ok);
    EXPECT_EQ(results[1], Status::invalid_input);
    EXPECT_EQ(output[0].world, 2u);
    EXPECT_FALSE(decode_client_messages(input, std::span{output}.first(1), results));
    EXPECT_EQ(output[0].world, 2u);
}

TEST(ServerProtocol, StatusResponsesContainNoPrivateState)
{
    const std::array input{Status::forbidden, Status::ok};
    std::array<std::string, 2> output;
    ASSERT_TRUE(encode_statuses(input, output));
    for (size_t i = 0; i < input.size(); ++i) {
        const auto value = Json::parse(output[i]);
        EXPECT_EQ(value, (Json{{"version", protocol_version}, {"kind", "error"}, {"status", status_name(input[i])}}));
    }
}
} // namespace
