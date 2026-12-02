#pragma once

#include <chrono>

namespace tacoma::sim {

// Supplies monotonic wall-clock timestamps for emitted telemetry frames.
class IClock {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    virtual ~IClock() = default;

    virtual TimePoint now() const = 0;
};

// Production timestamp source. Simulation time scale never changes this clock.
class SteadyClock final : public IClock {
public:
    TimePoint now() const override {
        return std::chrono::steady_clock::now();
    }
};

}  // namespace tacoma::sim
