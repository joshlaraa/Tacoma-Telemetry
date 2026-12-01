#include "tacoma/transport/TelemetrySerializer.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <stdexcept>

namespace {

using tacoma::core::TelemetryFrame;
using tacoma::transport::TelemetrySerializer;

TelemetryFrame sample_frame(TelemetrySerializer::TimePoint origin) {
    TelemetryFrame frame;
    frame.timestamp = origin + std::chrono::milliseconds{1250};
    frame.speed_kmh = 42.5;
    frame.rpm = 2150.0;
    frame.coolant_temp_c = 88.25;
    frame.throttle_pct = 31.0;
    frame.engine_load_pct = 47.5;
    return frame;
}

}  // namespace

TEST(TelemetrySerializerTest, RoundTripsFrameRelativeToServerStart) {
    const auto server_start = TelemetrySerializer::TimePoint{};
    const auto original = sample_frame(server_start);
    const auto encoded =
        TelemetrySerializer::serialize(original, server_start);

    const auto decoded =
        TelemetrySerializer::deserialize(encoded, server_start);

    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->timestamp, original.timestamp);
    EXPECT_DOUBLE_EQ(decoded->speed_kmh, original.speed_kmh);
    EXPECT_DOUBLE_EQ(decoded->rpm, original.rpm);
    EXPECT_DOUBLE_EQ(decoded->coolant_temp_c, original.coolant_temp_c);
    EXPECT_DOUBLE_EQ(decoded->throttle_pct, original.throttle_pct);
    EXPECT_DOUBLE_EQ(decoded->engine_load_pct, original.engine_load_pct);
}

TEST(TelemetrySerializerTest, EmitsExactVersionedNativeUnitFields) {
    const auto server_start = TelemetrySerializer::TimePoint{};
    const auto encoded =
        TelemetrySerializer::serialize(sample_frame(server_start), server_start);

    std::set<std::string> field_names;
    for (const auto& item : encoded.items()) {
        field_names.insert(item.key());
    }
    EXPECT_EQ(
        field_names,
        (std::set<std::string>{
            "v",
            "timestamp",
            "speedKmh",
            "rpm",
            "coolantTempC",
            "throttlePct",
            "engineLoadPct",
        }));
    EXPECT_EQ(encoded.at("v"), 1);
    EXPECT_DOUBLE_EQ(encoded.at("speedKmh").get<double>(), 42.5);
    EXPECT_DOUBLE_EQ(encoded.at("coolantTempC").get<double>(), 88.25);
    EXPECT_DOUBLE_EQ(encoded.at("throttlePct").get<double>(), 31.0);
    EXPECT_DOUBLE_EQ(encoded.at("engineLoadPct").get<double>(), 47.5);
}

TEST(TelemetrySerializerTest, IgnoresUnknownFieldsWhenDecoding) {
    const auto server_start = TelemetrySerializer::TimePoint{};
    auto encoded =
        TelemetrySerializer::serialize(sample_frame(server_start), server_start);
    encoded["futureField"] = "ignored";

    EXPECT_TRUE(
        TelemetrySerializer::deserialize(encoded, server_start).has_value());
}

TEST(TelemetrySerializerTest, RejectsNonFiniteValues) {
    const auto server_start = TelemetrySerializer::TimePoint{};
    auto frame = sample_frame(server_start);
    frame.engine_load_pct = std::numeric_limits<double>::infinity();

    EXPECT_THROW(
        TelemetrySerializer::serialize(frame, server_start),
        std::invalid_argument);

    auto encoded =
        TelemetrySerializer::serialize(sample_frame(server_start), server_start);
    encoded["rpm"] = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FALSE(
        TelemetrySerializer::deserialize(encoded, server_start).has_value());
}
