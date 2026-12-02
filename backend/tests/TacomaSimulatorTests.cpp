#include "tacoma/sim/TacomaSimulator.h"
#include "tacoma/transport/TelemetrySerializer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <vector>

namespace {

// The callback runs on the simulator worker, so the test harness must protect
// both the captured frames and the condition-variable predicate.
struct FrameCapture {
    std::mutex mutex;  // Protects frames while the simulator callback thread writes them.
    std::condition_variable condition;
    std::vector<tacoma::core::TelemetryFrame> frames;
};

// Waiting on a predicate avoids flaky fixed sleeps and handles spurious
// wake-ups correctly.
void wait_for_frames(FrameCapture& capture, std::size_t count) {
    std::unique_lock lock(capture.mutex);
    ASSERT_TRUE(capture.condition.wait_for(
        lock, std::chrono::seconds{4},
        [&capture, count] { return capture.frames.size() >= count; }));
}

class RecordingProfile final : public tacoma::sim::IDriveProfile {
public:
    tacoma::sim::DriveCommand command_at(
        double elapsed_seconds,
        double /*current_speed_kmh*/) const override {
        // Protect recorded simulated times while the simulator worker writes.
        std::lock_guard lock(mutex_);
        elapsed_seconds_.push_back(elapsed_seconds);
        return {80.0, 30.0, 90.0};
    }

    std::vector<double> elapsed_seconds() const {
        std::lock_guard lock(mutex_);
        return elapsed_seconds_;
    }

private:
    mutable std::mutex mutex_;
    mutable std::vector<double> elapsed_seconds_;
};

class IncrementingClock final : public tacoma::sim::IClock {
public:
    TimePoint now() const override {
        std::lock_guard lock(mutex_);
        const auto current = current_;
        current_ += std::chrono::milliseconds{100};
        return current;
    }

private:
    // Protect the fake wall clock because simulator worker tests call now().
    mutable std::mutex mutex_;
    mutable TimePoint current_{};
};

}  // namespace

// Verify the real-time producer publishes near its documented 10 Hz cadence.
TEST(TacomaSimulatorTest, ProducesFramesAtTenHertz) {
    FrameCapture capture;
    tacoma::sim::TacomaSimulator simulator;
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        {
            std::lock_guard lock(capture.mutex);
            capture.frames.push_back(frame);
        }
        capture.condition.notify_one();
    });

    simulator.start();
    wait_for_frames(capture, 7);
    simulator.stop();

    std::vector<tacoma::core::TelemetryFrame> frames;
    {
        std::lock_guard lock(capture.mutex);
        frames = capture.frames;
    }

    ASSERT_GE(frames.size(), 7U);
    for (std::size_t index = 1; index < frames.size(); ++index) {
        const double interval_seconds = std::chrono::duration<double>(
            frames[index].timestamp - frames[index - 1].timestamp).count();
        EXPECT_GT(interval_seconds, 0.05);
        EXPECT_LT(interval_seconds, 0.25);
    }
}

// Verify all externally visible values remain inside the simulator's safety
// bounds while the worker is running.
TEST(TacomaSimulatorTest, KeepsValuesInRealisticRanges) {
    FrameCapture capture;
    tacoma::sim::TacomaSimulator simulator;
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        {
            std::lock_guard lock(capture.mutex);
            capture.frames.push_back(frame);
        }
        capture.condition.notify_one();
    });

    simulator.start();
    wait_for_frames(capture, 20);
    simulator.stop();

    std::lock_guard lock(capture.mutex);
    ASSERT_GE(capture.frames.size(), 20U);
    for (const auto& frame : capture.frames) {
        EXPECT_GE(frame.rpm, 650.0);
        EXPECT_LE(frame.rpm, 5800.0);
        EXPECT_GE(frame.speed_kmh, 0.0);
        EXPECT_LE(frame.speed_kmh, 160.0);
        EXPECT_GE(frame.coolant_temp_c, 0.0);
        EXPECT_LE(frame.coolant_temp_c, 110.0);
        EXPECT_GE(frame.throttle_pct, 0.0);
        EXPECT_LE(frame.throttle_pct, 100.0);
        EXPECT_GE(frame.engine_load_pct, 0.0);
        EXPECT_LE(frame.engine_load_pct, 100.0);
    }
}

// The model should warm slowly enough that a cold start remains visibly cold
// during the first 30 simulated seconds.
TEST(TacomaSimulatorTest, CoolantIsStillColdAfterThirtySimulatedSeconds) {
    FrameCapture capture;
    tacoma::sim::TacomaSimulator simulator;
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        std::lock_guard lock(capture.mutex);
        capture.frames.push_back(frame);
    });

    simulator.advance_simulated_time(30.0);

    std::lock_guard lock(capture.mutex);
    ASSERT_FALSE(capture.frames.empty());
    EXPECT_LT(capture.frames.back().coolant_temp_c, 40.0);
}

// The warm-up curve should be plausibly midway to operating temperature, not
// merely satisfy the cold-start and long-run endpoint checks.
TEST(TacomaSimulatorTest, CoolantIsMidCurveAfterThreeSimulatedMinutes) {
    FrameCapture capture;
    tacoma::sim::TacomaSimulator simulator;
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        std::lock_guard lock(capture.mutex);
        capture.frames.push_back(frame);
    });

    simulator.advance_simulated_time(180.0);

    std::lock_guard lock(capture.mutex);
    ASSERT_FALSE(capture.frames.empty());
    EXPECT_GE(capture.frames.back().coolant_temp_c, 55.0);
    EXPECT_LE(capture.frames.back().coolant_temp_c, 75.0);
}

// A long manual run should reach normal operating temperature without waiting
// fifteen real-time minutes.
TEST(TacomaSimulatorTest, ReachesOperatingTemperatureWithinFifteenMinutes) {
    FrameCapture capture;
    tacoma::sim::TacomaSimulator simulator;
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        std::lock_guard lock(capture.mutex);
        capture.frames.push_back(frame);
    });

    simulator.advance_simulated_time(900.0);

    std::lock_guard lock(capture.mutex);
    ASSERT_FALSE(capture.frames.empty());
    EXPECT_GE(capture.frames.back().coolant_temp_c, 85.0);
}

TEST(TacomaSimulatorTest, MountainCoolantCrossesHotThresholdAndStabilizes) {
    FrameCapture capture;
    auto profile =
        std::make_shared<const tacoma::sim::MountainClimbProfile>();
    tacoma::sim::TacomaSimulator simulator(profile, 1.0, true);
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        std::lock_guard lock(capture.mutex);
        capture.frames.push_back(frame);
    });

    simulator.advance_simulated_time(600.0);

    std::lock_guard lock(capture.mutex);
    ASSERT_FALSE(capture.frames.empty());
    ASSERT_NEAR(capture.frames.front().coolant_temp_c, 90.0, 0.5);

    std::optional<std::size_t> first_hot_frame;
    double maximum_coolant = 0.0;
    for (std::size_t index = 0; index < capture.frames.size(); ++index) {
        const auto coolant = capture.frames[index].coolant_temp_c;
        maximum_coolant = std::max(maximum_coolant, coolant);
        if (!first_hot_frame && coolant > 102.0) {
            first_hot_frame = index;
        }
    }

    ASSERT_TRUE(first_hot_frame.has_value());
    EXPECT_LT(
        static_cast<double>(*first_hot_frame) * 0.1 / 60.0,
        10.0);
    EXPECT_LE(maximum_coolant, 115.0);
    EXPECT_NEAR(capture.frames.back().coolant_temp_c, 105.0, 2.0);
}

TEST(TacomaSimulatorTest, MountainFramesStayWithinFrontendProtocolRanges) {
    for (const bool start_warm : {false, true}) {
        FrameCapture capture;
        auto profile =
            std::make_shared<const tacoma::sim::MountainClimbProfile>();
        tacoma::sim::TacomaSimulator simulator(profile, 1.0, start_warm);
        simulator.set_callback(
            [&capture](const tacoma::core::TelemetryFrame& frame) {
                std::lock_guard lock(capture.mutex);
                capture.frames.push_back(frame);
            });

        simulator.advance_simulated_time(600.0);

        std::lock_guard lock(capture.mutex);
        ASSERT_FALSE(capture.frames.empty());
        for (const auto& frame : capture.frames) {
            EXPECT_GE(frame.speed_kmh, 0.0);
            EXPECT_LE(frame.speed_kmh, 180.0);
            EXPECT_GE(frame.rpm, 0.0);
            EXPECT_LE(frame.rpm, 6000.0);
            EXPECT_GE(frame.coolant_temp_c, 0.0);
            EXPECT_LE(frame.coolant_temp_c, 120.0);
            EXPECT_GE(frame.throttle_pct, 0.0);
            EXPECT_LE(frame.throttle_pct, 100.0);
            EXPECT_GE(frame.engine_load_pct, 0.0);
            EXPECT_LE(frame.engine_load_pct, 100.0);
        }
    }
}

TEST(TacomaSimulatorTest, MountainHasHigherRpmAndLoadAtEqualSimulatedTimes) {
    FrameCapture normal_capture;
    FrameCapture mountain_capture;
    tacoma::sim::TacomaSimulator normal_simulator;
    auto mountain_profile =
        std::make_shared<const tacoma::sim::MountainClimbProfile>();
    tacoma::sim::TacomaSimulator mountain_simulator(
        mountain_profile,
        1.0,
        true);
    normal_simulator.set_callback(
        [&normal_capture](const tacoma::core::TelemetryFrame& frame) {
            std::lock_guard lock(normal_capture.mutex);
            normal_capture.frames.push_back(frame);
        });
    mountain_simulator.set_callback(
        [&mountain_capture](const tacoma::core::TelemetryFrame& frame) {
            std::lock_guard lock(mountain_capture.mutex);
            mountain_capture.frames.push_back(frame);
        });

    normal_simulator.advance_simulated_time(180.0);
    mountain_simulator.advance_simulated_time(180.0);

    const auto mean_of_tail = [](const auto& frames, auto selector) {
        constexpr std::size_t tail_count = 600;
        const auto start = frames.size() - tail_count;
        const double total = std::accumulate(
            frames.begin() + static_cast<std::ptrdiff_t>(start),
            frames.end(),
            0.0,
            [&selector](double sum, const auto& frame) {
                return sum + selector(frame);
            });
        return total / static_cast<double>(tail_count);
    };

    std::lock_guard normal_lock(normal_capture.mutex);
    std::lock_guard mountain_lock(mountain_capture.mutex);
    ASSERT_GE(normal_capture.frames.size(), 600U);
    ASSERT_GE(mountain_capture.frames.size(), 600U);
    const auto normal_rpm =
        mean_of_tail(normal_capture.frames, [](const auto& frame) {
            return frame.rpm;
        });
    const auto mountain_rpm =
        mean_of_tail(mountain_capture.frames, [](const auto& frame) {
            return frame.rpm;
        });
    const auto normal_load =
        mean_of_tail(normal_capture.frames, [](const auto& frame) {
            return frame.engine_load_pct;
        });
    const auto mountain_load =
        mean_of_tail(mountain_capture.frames, [](const auto& frame) {
            return frame.engine_load_pct;
        });

    EXPECT_GT(mountain_rpm, normal_rpm + 200.0);
    EXPECT_GT(mountain_load, normal_load + 10.0);
}

// Once warm, coolant should remain inside the thermostat's requested operating
// band rather than continuing to rise indefinitely.
TEST(TacomaSimulatorTest, ThermostatHoldsCoolantAfterWarmup) {
    FrameCapture capture;
    tacoma::sim::TacomaSimulator simulator;
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        std::lock_guard lock(capture.mutex);
        capture.frames.push_back(frame);
    });

    simulator.advance_simulated_time(900.0);
    std::size_t warm_frame_count;
    {
        std::lock_guard lock(capture.mutex);
        warm_frame_count = capture.frames.size();
    }
    simulator.advance_simulated_time(120.0);

    std::lock_guard lock(capture.mutex);
    ASSERT_GT(capture.frames.size(), warm_frame_count);
    for (std::size_t index = warm_frame_count; index < capture.frames.size();
         ++index) {
        EXPECT_GE(capture.frames[index].coolant_temp_c, 88.0);
        EXPECT_LE(capture.frames[index].coolant_temp_c, 92.0);
    }
}

// This checks the observable signature of an upshift: RPM drops while road
// speed continues to increase.
TEST(TacomaSimulatorTest, GearShiftDropsRpmWhileSpeedContinuesToRise) {
    FrameCapture capture;
    tacoma::sim::TacomaSimulator simulator;
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        std::lock_guard lock(capture.mutex);
        capture.frames.push_back(frame);
    });

    simulator.advance_simulated_time(8.0);

    std::lock_guard lock(capture.mutex);
    ASSERT_GT(capture.frames.size(), 1U);
    bool found_gear_shift = false;
    for (std::size_t index = 1; index < capture.frames.size(); ++index) {
        const auto& previous = capture.frames[index - 1];
        const auto& current = capture.frames[index];
        if (current.speed_kmh > previous.speed_kmh &&
            previous.rpm - current.rpm >= 500.0) {
            found_gear_shift = true;
            break;
        }
    }
    EXPECT_TRUE(found_gear_shift);
}

TEST(TacomaSimulatorTest, TimeScaleKeepsTenHertzFramesAndAdvancesSimulatedTime) {
    FrameCapture capture;
    auto profile = std::make_shared<RecordingProfile>();
    tacoma::sim::TacomaSimulator simulator(profile, 10.0);
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        {
            std::lock_guard lock(capture.mutex);
            capture.frames.push_back(frame);
        }
        capture.condition.notify_one();
    });

    simulator.start();
    wait_for_frames(capture, 8);
    simulator.stop();

    std::vector<tacoma::core::TelemetryFrame> frames;
    {
        std::lock_guard lock(capture.mutex);
        frames = capture.frames;
    }
    const auto simulated_times = profile->elapsed_seconds();

    ASSERT_GE(frames.size(), 8U);
    ASSERT_GE(simulated_times.size(), 8U);
    for (std::size_t index = 1; index < frames.size(); ++index) {
        const double wall_interval_seconds = std::chrono::duration<double>(
            frames[index].timestamp - frames[index - 1].timestamp).count();
        EXPECT_GT(wall_interval_seconds, 0.05);
        EXPECT_LT(wall_interval_seconds, 0.25);
    }
    for (std::size_t index = 1; index < simulated_times.size(); ++index) {
        EXPECT_DOUBLE_EQ(
            simulated_times[index] - simulated_times[index - 1],
            1.0);
    }
}

TEST(TacomaSimulatorTest, TimeScaleTenKeepsProtocolTimestampsMonotonic) {
    FrameCapture capture;
    auto profile = std::make_shared<RecordingProfile>();
    auto clock = std::make_shared<IncrementingClock>();
    tacoma::sim::TacomaSimulator simulator(
        profile,
        10.0,
        false,
        clock,
        std::optional<std::uint32_t>{1234U});
    simulator.set_callback([&capture](const tacoma::core::TelemetryFrame& frame) {
        {
            std::lock_guard lock(capture.mutex);
            capture.frames.push_back(frame);
        }
        capture.condition.notify_one();
    });

    simulator.start();
    wait_for_frames(capture, 8);
    simulator.stop();

    std::vector<tacoma::core::TelemetryFrame> frames;
    {
        std::lock_guard lock(capture.mutex);
        frames = capture.frames;
    }

    ASSERT_GE(frames.size(), 8U);
    const auto server_start = frames.front().timestamp;
    double previous_protocol_timestamp = -1.0;
    for (std::size_t index = 0; index < frames.size(); ++index) {
        const auto encoded =
            tacoma::transport::TelemetrySerializer::serialize(
                frames[index],
                server_start);
        const double protocol_timestamp =
            encoded.at("timestamp").get<double>();
        EXPECT_GT(protocol_timestamp, previous_protocol_timestamp);
        EXPECT_NEAR(
            protocol_timestamp,
            static_cast<double>(index) * 0.1,
            1e-9);
        previous_protocol_timestamp = protocol_timestamp;
    }
}

TEST(TacomaSimulatorTest, FixedRandomSeedReplaysManualFrames) {
    FrameCapture first_capture;
    FrameCapture second_capture;
    auto first_clock = std::make_shared<IncrementingClock>();
    auto second_clock = std::make_shared<IncrementingClock>();
    tacoma::sim::TacomaSimulator first_simulator(
        nullptr,
        1.0,
        false,
        first_clock,
        std::optional<std::uint32_t>{5678U});
    tacoma::sim::TacomaSimulator second_simulator(
        nullptr,
        1.0,
        false,
        second_clock,
        std::optional<std::uint32_t>{5678U});
    first_simulator.set_callback(
        [&first_capture](const tacoma::core::TelemetryFrame& frame) {
            first_capture.frames.push_back(frame);
        });
    second_simulator.set_callback(
        [&second_capture](const tacoma::core::TelemetryFrame& frame) {
            second_capture.frames.push_back(frame);
        });

    first_simulator.advance_simulated_time(2.0);
    second_simulator.advance_simulated_time(2.0);

    ASSERT_EQ(first_capture.frames.size(), second_capture.frames.size());
    ASSERT_FALSE(first_capture.frames.empty());
    for (std::size_t index = 0; index < first_capture.frames.size(); ++index) {
        const auto& first = first_capture.frames[index];
        const auto& second = second_capture.frames[index];
        EXPECT_EQ(first.timestamp, second.timestamp);
        EXPECT_DOUBLE_EQ(first.rpm, second.rpm);
        EXPECT_DOUBLE_EQ(first.speed_kmh, second.speed_kmh);
        EXPECT_DOUBLE_EQ(first.coolant_temp_c, second.coolant_temp_c);
        EXPECT_DOUBLE_EQ(first.throttle_pct, second.throttle_pct);
        EXPECT_DOUBLE_EQ(first.engine_load_pct, second.engine_load_pct);
    }
}
