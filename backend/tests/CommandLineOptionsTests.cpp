#include "tacoma/app/CommandLineOptions.h"

#include <gtest/gtest.h>

#include <initializer_list>
#include <string_view>
#include <vector>

namespace {

tacoma::app::ParseResult parse(
    std::initializer_list<std::string_view> arguments) {
    return tacoma::app::parse_command_line(
        std::vector<std::string_view>{arguments});
}

void expect_rejected(std::initializer_list<std::string_view> arguments) {
    EXPECT_EQ(
        parse(arguments).status,
        tacoma::app::ParseStatus::error);
}

}  // namespace

TEST(CommandLineOptionsTest, ParsesMountainScenarioAndWarmStart) {
    const auto result = parse(
        {"--scenario", "mountain", "--time-scale", "10", "--start-warm"});

    ASSERT_EQ(result.status, tacoma::app::ParseStatus::options);
    EXPECT_EQ(result.options.scenario, tacoma::app::Scenario::mountain);
    EXPECT_DOUBLE_EQ(result.options.time_scale, 10.0);
    EXPECT_TRUE(result.options.start_warm);
}

TEST(CommandLineOptionsTest, DefaultsToNormalColdScaleOne) {
    const auto result = parse({});

    ASSERT_EQ(result.status, tacoma::app::ParseStatus::options);
    EXPECT_EQ(result.options.scenario, tacoma::app::Scenario::normal);
    EXPECT_DOUBLE_EQ(result.options.time_scale, 1.0);
    EXPECT_FALSE(result.options.start_warm);
}

TEST(CommandLineOptionsTest, HelpReturnsHelpStatus) {
    EXPECT_EQ(
        parse({"--help"}).status,
        tacoma::app::ParseStatus::help);
}

TEST(CommandLineOptionsTest, RejectsInvalidArguments) {
    expect_rejected({"--scenario", "desert"});
    expect_rejected({"--scenario"});
    expect_rejected({"--time-scale"});
    expect_rejected({"--time-scale", "0"});
    expect_rejected({"--time-scale", "-1"});
    expect_rejected({"--time-scale", "nan"});
    expect_rejected({"--time-scale", "inf"});
    expect_rejected({"--time-scale", "not-a-number"});
    expect_rejected({"--time-scale", "2x"});
    expect_rejected({"--unknown"});
}
