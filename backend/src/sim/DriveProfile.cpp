#include "tacoma/sim/DriveProfile.h"

#include <algorithm>
#include <cmath>

namespace tacoma::sim {

DriveCommand NormalDriveProfile::command_at(double elapsed_seconds,
                                             double current_speed_kmh) const {
    // Use a fixed launch target, then add a slow cruise oscillation so the
    // simulator exercises both acceleration and steady-state behavior.
    const double target_speed_kmh =
        elapsed_seconds < 8.0
            ? 55.0
            : 78.0 + 8.0 * std::sin((elapsed_seconds - 8.0) * 0.18);

    // This is a deliberately small proportional controller: the farther the
    // vehicle is below target, the more throttle it requests.
    const double speed_error = target_speed_kmh - current_speed_kmh;
    const double throttle_pct =
        std::clamp(14.0 + speed_error * 0.55, 10.0, 55.0);

    return {
        target_speed_kmh,
        throttle_pct,
        90.0,
    };
}

DriveCommand MountainClimbProfile::command_at(
    double elapsed_seconds,
    double current_speed_kmh) const {
    // Hold a loaded uphill cruise below the fifth-gear upshift threshold.
    const double target_speed_kmh =
        84.0 + 3.0 * std::sin(elapsed_seconds * 0.08);
    const double speed_error = target_speed_kmh - current_speed_kmh;
    const double throttle_pct =
        std::clamp(42.0 + speed_error * 0.45, 32.0, 68.0);

    // The simulator applies the same simplified warm-up response to this
    // higher, load-dependent target; it is not a full heat-balance model.
    return {
        target_speed_kmh,
        throttle_pct,
        105.0,
    };
}

}  // namespace tacoma::sim
