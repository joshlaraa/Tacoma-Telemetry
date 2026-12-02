#pragma once

#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace tacoma::app {

enum class Scenario {
    normal,
    mountain,
};

struct CommandLineOptions {
    Scenario scenario{Scenario::normal};
    double time_scale{1.0};
    bool start_warm{false};
};

enum class ParseStatus {
    options,
    help,
    error,
};

struct ParseResult {
    ParseStatus status{ParseStatus::options};
    CommandLineOptions options{};
    std::string error;
};

ParseResult parse_command_line(
    const std::vector<std::string_view>& arguments);

void print_usage(std::ostream& output);

}  // namespace tacoma::app
