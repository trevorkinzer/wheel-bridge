// Clutch shock (0.9.2): letting the clutch up roughly after a gear change, or
// from neutral into first, jolts the car. How rough is measured by how fast
// the pedal goes through its engagement (from just biting to fully up) and
// how much throttle is on as it locks. A smooth release gives nothing.
// Pure logic, tested in tests/test_clutch_shock.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wb::shock {

struct Detector {
    bool open = false;          // the clutch was down (not driving the wheels)
    bool releasing = false;     // on its way up through the bite
    uint64_t releaseFrom = 0;   // when it started biting

    void reset() { *this = Detector{}; }

    // coupling: 0 clutch down .. 1 fully up (the pedal's own curve, no lag).
    // gear: 1.. forward, 0 reverse, below 0 neutral. switchMode: the clutch
    // has no travel (a switch), so there is no release to judge.
    // Returns the shock, 0..1, on the tick the clutch locks up.
    double step(uint64_t now, double coupling, int gear, double throttle, bool switchMode) {
        if (!std::isfinite(coupling) || switchMode || gear < 0) { open = releasing = false; return 0.0; }
        if (coupling < 0.15) { open = true; releasing = false; return 0.0; }
        if (!open) return 0.0;
        if (!releasing) { releasing = true; releaseFrom = now; }
        if (coupling < 0.9) return 0.0;
        open = releasing = false;
        const double ms = static_cast<double>(now - releaseFrom);
        // Under 80 ms is a dump; 350 ms or more is smooth.
        const double rough = std::clamp((350.0 - ms) / 270.0, 0.0, 1.0);
        if (rough <= 0.0) return 0.0;
        const double power = 0.35 + 0.65 * std::clamp(throttle, 0.0, 1.0);
        const double gearFactor = gear <= 1 ? 1.0 : gear == 2 ? 0.85 : 0.7;   // low gears snatch hardest
        return std::clamp(rough * power * gearFactor, 0.0, 1.0);
    }
};

// The car's jolt after a shock: a fore-and-aft offset in m/s that swings and
// dies away in about half a second. Applied as the change since last tick, so
// the car ends up where it would have been.
inline double lurch(double shock, double seconds) {
    if (!(seconds >= 0.0) || seconds > 0.6) return 0.0;
    return 3.2 * shock * std::exp(-seconds / 0.14) * std::sin(2.0 * 3.14159265358979 * 6.0 * seconds);
}

// Engine judder: the throttle the game gets, cut in pulses for 0.3 s.
inline double judder(double shock, double seconds) {
    if (!(seconds >= 0.0) || seconds > 0.3) return 1.0;
    const bool cut = std::fmod(seconds, 1.0 / 12.0) < 0.5 / 12.0;
    return cut ? 1.0 - 0.8 * shock * (1.0 - seconds / 0.3) : 1.0;
}

}  // namespace wb::shock
