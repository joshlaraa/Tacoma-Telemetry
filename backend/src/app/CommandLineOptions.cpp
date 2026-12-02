#include "tacoma/app/CommandLineOptions.h"

#include <cmath>
#include <ostream>
#include <stdexcept>

namespace tacoma::app {
namespace {

bool parse_time_scale(std::string_view text, double& value) {
    try {
        std::size_t consumed = 0;
        const std::string text_copy{text};
        const double parsed = std::stod(text_copy, &consumed);
        if (consumed != text_copy.size() || !std::isfinite(parsed) ||
            parsed <= 0.0) {
            return false;
        }
        value = parsed;
        return true;
    } catch (const std::invalid_argument&) {
        return false;
    } catch (const std::out_of_range&) {
        return false;
    }
}

}  // namespace

ParseResult parse_command_line(
    const std::vector<std::string_view>& arguments) {
    ParseResult result;

    for (std::size_t index = 0; index < arguments.size(); ++index) {
        const auto argument = arguments[index];
        if (argument == "--help") {
            result.status = ParseStatus::help;
            return result;
        }

        if (argument == "--start-warm") {
            result.options.start_warm = true;
            continue;
        }

        if (argument == "--scenario") {
            if (index + 1 >= arguments.size()) {
                result.status = ParseStatus::error;
                result.error = "--scenario requires normal or mountain";
                return result;
            }

            const auto scenario = arguments[++index];
            if (scenario == "normal") {
                result.options.scenario = Scenario::normal;
            } else if (scenario == "mountain") {
                result.options.scenario = Scenario::mountain;
            } else {
                result.status = ParseStatus::error;
                result.error =
                    "--scenario must be normal or mountain";
                return result;
            }
            continue;
        }

        if (argument == "--time-scale") {
            if (index + 1 >= arguments.size()) {
                result.status = ParseStatus::error;
                result.error = "--time-scale requires a positive finite number";
                return result;
            }

            double time_scale = 0.0;
            if (!parse_time_scale(arguments[++index], time_scale)) {
                result.status = ParseStatus::error;
                result.error =
                    "--time-scale must be positive and finite";
                return result;
            }
            result.options.time_scale = time_scale;
            continue;
        }

        result.status = ParseStatus::error;
        result.error = "unknown argument: " + std::string{argument};
        return result;
    }

    return result;
}

void print_usage(std::ostream& output) {
    output
        << "Usage: tacoma_app [options]\n"
        << "\n"
        << "Options:\n"
        << "  --scenario normal|mountain  Select the drive scenario "
           "(default: normal)\n"
        << "  --time-scale N              Advance 0.1 * N simulated seconds "
           "per frame (default: 1)\n"
        << "  --start-warm                Start coolant at operating "
           "temperature\n"
        << "  --help                      Print this usage text\n";
}

}  // namespace tacoma::app
