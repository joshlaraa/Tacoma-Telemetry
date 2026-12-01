#include "tacoma/transport/TelemetrySerializer.h"

#include <cmath>
#include <stdexcept>

namespace tacoma::transport {
namespace {

void require_finite(double value, const char* field_name) {
    if (!std::isfinite(value)) {
        throw std::invalid_argument(
            std::string("telemetry field is not finite: ") + field_name);
    }
}

std::optional<double> read_finite_number(
    const nlohmann::json& value,
    const char* field_name) {
    if (!value.contains(field_name) || !value.at(field_name).is_number()) {
        return std::nullopt;
    }

    try {
        const double number = value.at(field_name).get<double>();
        if (!std::isfinite(number)) {
            return std::nullopt;
        }
        return number;
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}

}  // namespace

nlohmann::json TelemetrySerializer::serialize(
    const core::TelemetryFrame& frame,
    TimePoint server_start) {
    const double timestamp =
        std::chrono::duration<double>(frame.timestamp - server_start).count();
    require_finite(timestamp, "timestamp");
    if (timestamp < 0.0) {
        throw std::invalid_argument("telemetry timestamp precedes server start");
    }

    require_finite(frame.speed_kmh, "speedKmh");
    require_finite(frame.rpm, "rpm");
    require_finite(frame.coolant_temp_c, "coolantTempC");
    require_finite(frame.throttle_pct, "throttlePct");
    require_finite(frame.engine_load_pct, "engineLoadPct");

    return nlohmann::json{
        {"v", 1},
        {"timestamp", timestamp},
        {"speedKmh", frame.speed_kmh},
        {"rpm", frame.rpm},
        {"coolantTempC", frame.coolant_temp_c},
        {"throttlePct", frame.throttle_pct},
        {"engineLoadPct", frame.engine_load_pct},
    };
}

std::optional<core::TelemetryFrame> TelemetrySerializer::deserialize(
    const nlohmann::json& value,
    TimePoint server_start) {
    if (!value.is_object() || !value.contains("v") ||
        !value.at("v").is_number_integer() || value.at("v").get<int>() != 1) {
        return std::nullopt;
    }

    const auto timestamp = read_finite_number(value, "timestamp");
    const auto speed_kmh = read_finite_number(value, "speedKmh");
    const auto rpm = read_finite_number(value, "rpm");
    const auto coolant_temp_c = read_finite_number(value, "coolantTempC");
    const auto throttle_pct = read_finite_number(value, "throttlePct");
    const auto engine_load_pct = read_finite_number(value, "engineLoadPct");

    if (!timestamp || !speed_kmh || !rpm || !coolant_temp_c ||
        !throttle_pct || !engine_load_pct || *timestamp < 0.0) {
        return std::nullopt;
    }

    core::TelemetryFrame frame;
    frame.timestamp =
        server_start +
        std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>{*timestamp});
    frame.speed_kmh = *speed_kmh;
    frame.rpm = *rpm;
    frame.coolant_temp_c = *coolant_temp_c;
    frame.throttle_pct = *throttle_pct;
    frame.engine_load_pct = *engine_load_pct;
    return frame;
}

}  // namespace tacoma::transport
