#pragma once

#include <chrono>

namespace tacoma::core {

// The backend keeps telemetry in the units used by OBD-II and converts units
// only at presentation boundaries, such as the future React dashboard.
struct TelemetryFrame {
    // This is a monotonic wall-clock timestamp. Simulator time scale affects
    // model state only; it must not change the protocol's real-time timeline.
    std::chrono::steady_clock::time_point timestamp{};
    double rpm{0.0};  // Engine speed in revolutions per minute.
    double speed_kmh{0.0};  // Vehicle speed in kilometers per hour.
    double coolant_temp_c{20.0};  // Coolant temperature in degrees Celsius.
    double throttle_pct{0.0};  // Throttle position as a percentage.
    double engine_load_pct{0.0};  // Estimated engine load as a percentage.
};

}  // namespace tacoma::core
