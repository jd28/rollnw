#include "nw/util/error_context.hpp"

#include <gtest/gtest.h>

#include <stdexcept>
#include <thread>

using namespace std::literals;

TEST(ErrorContext, Basics)
{
    EXPECT_EQ(nw::error_context_stack, nullptr);
    const auto first_line = __LINE__ + 1;
    ERRARE("This is a test {}", 1);
    EXPECT_NE(nw::error_context_stack, nullptr);
    const auto second_line = __LINE__ + 1;
    ERRARE("This is a string test {}", "string"sv);
    EXPECT_NE(nw::error_context_stack, nullptr);
    auto test = fmt::format("[ec] {:>23}:{:<6} This is a test 1\n[ec] {:>23}:{:<6} This is a string test string",
        "util_error_context.cpp", first_line, "util_error_context.cpp", second_line);
    auto temp = nw::get_error_context();
    EXPECT_EQ(temp, test);
}

TEST(ErrorContext, CapturesBeforeUnwindAndDoesNotRepeatLiveOuterFrames)
{
    EXPECT_EQ(nw::error_context_stack, nullptr);
    std::string captured;
    {
        ERRARE("request {}", 17);
        try {
            ERRARE("resource '{}' tile {}", "forest.are"sv, 9);
            nw::require_with_context(false, "Invalid tile");
        } catch (const std::exception& ex) {
            captured = nw::error_with_context(ex.what());
            EXPECT_EQ(captured, ex.what());
        }
        const auto live = nw::get_error_context();
        EXPECT_EQ(live.find("forest.are"), live.npos);
    }
    EXPECT_EQ(nw::error_context_stack, nullptr);
    EXPECT_TRUE(captured.starts_with("Invalid tile\n"));
    EXPECT_NE(captured.find("request 17"), captured.npos);
    EXPECT_NE(captured.find("resource 'forest.are' tile 9"), captured.npos);
    EXPECT_NE(captured.find("util_error_context.cpp:"), captured.npos);
    EXPECT_EQ(nw::error_with_context("next failure"), "next failure");
}

TEST(ErrorContext, SuccessfulValidationDoesNotFormatAndReturnsUseTheSameContext)
{
    {
        ERRARE("invalid format {", 1);
        EXPECT_NO_THROW(nw::require_with_context(true, "unused"));
    }
    ERRARE("ordinary false return row={}", 3);
    const auto error = nw::error_with_context("Rejected");
    EXPECT_NE(error.find("ordinary false return row=3"), error.npos);
}

TEST(ErrorContext, ThreadsDoNotShareFramesOrCapturedErrors)
{
    ERRARE("parent thread");
    std::string child_error;
    std::thread child([&] {
        EXPECT_EQ(nw::error_context_stack, nullptr);
        try {
            ERRARE("child thread");
            nw::require_with_context(false, "Failure");
        } catch (const std::exception& ex) {
            child_error = ex.what();
        }
        EXPECT_EQ(nw::error_context_stack, nullptr);
    });
    child.join();
    EXPECT_NE(child_error.find("child thread"), child_error.npos);
    EXPECT_EQ(child_error.find("parent thread"), child_error.npos);
    EXPECT_EQ(nw::get_error_context().find("child thread"), std::string::npos);
}
