#pragma once

#include "tacoma/core/TelemetryFrame.h"

#include <chrono>
#include <optional>

#include <nlohmann/json.hpp>

namespace tacoma::transport {

// Converts TelemetryFrame values to and from the versioned wire representation.
// The functions have no shared state; the caller supplies the server-start
// origin so wall-clock timestamps remain monotonic and relative to one server
// instance, regardless of simulator time scale.
class TelemetrySerializer final {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    static nlohmann::json serialize(
        const core::TelemetryFrame& frame,
        TimePoint server_start);

    static std::optional<core::TelemetryFrame> deserialize(
        const nlohmann::json& value,
        TimePoint server_start);
};

}  // namespace tacoma::transport
