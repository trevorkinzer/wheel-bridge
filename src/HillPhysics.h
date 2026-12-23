// Hill physics (0.9.1): rolling back on a slope, and the engine labouring on
// a hill start. Pure logic, tested in tests/test_hill.cpp.
//
// GTA holds a stopped car on a slope, and pulls away from it in any gear as
// if the road were flat. Two parts put the hill back:
//  - Roll: with the clutch in (or in neutral), off the brake and the
//    handbrake, gravity rolls the car back down at g*sin(slope), less rolling
//    resistance. Integrated from the car's own speed, then written back.
//    Gentle slopes (under ~2.5%) stay put, like a real car's drag.
//  - Labour: pulling away uphill the engine has less to give at the wheels in
//    a taller gear. The game's throttle is scaled down near a standstill: a
//    hill start in 2nd needs revs and a slipping clutch; 3rd mostly won't go.
#pragma once
#include <algorithm>
#include <cmath>

namespace wb::hill {

constexpr double kG = 9.81;

// Torque at the wheels relative to 1st, for a typical 5-6 speed gearbox.
inline double gearDemand(int gear) {
    static const double k[] = {1.0, 1.0, 1.65, 2.4, 3.2, 4.0, 4.8, 5.6};   // 0 = reverse (like 1st)
    return gear >= 0 && gear <= 7 ? k[gear] : 5.6;
}

struct Roll {
    bool active = false;
    double v = 0;            // our rolling speed along the car's forward axis, m/s (+ = forward)
    double cooldown = 0;
    // want: clutch in / neutral, off the brake and handbrake, on the ground,
    // manual gearbox. grade: + = nose up. measured: the car's forward speed.
    // Returns the forward speed to write, or NAN to leave the car alone.
    double step(bool want, double grade, double measured, double dt) {
        if (cooldown > 0) cooldown -= dt;
        if (!want || !(dt > 0 && dt < 0.2) || !std::isfinite(grade) || !std::isfinite(measured) || cooldown > 0) {
            active = false; return NAN;
        }
        const double s = std::clamp(grade, -0.35, 0.35) / std::sqrt(1 + grade * grade);
        const double pull = -kG * s;                    // gravity along the car, + = forward
        if (!active) {
            // Static friction and the game's own drag: gentle slopes and a
            // car already moving faster than a roll are left to the game.
            if (std::fabs(pull) < 0.25 || std::fabs(measured) > 3.0) return NAN;
            active = true; v = measured;
        }
        // Something stopped or pushed the car (a wall, another car): let go.
        if (std::fabs(measured - v) > 1.5) { active = false; cooldown = 1.0; return NAN; }
        const double dir = std::fabs(v) > 0.05 ? (v > 0 ? 1.0 : -1.0) : (pull > 0 ? 1.0 : -1.0);
        const double rr = 0.15;                          // rolling resistance, m/s^2
        double a = pull - dir * rr;
        if (std::fabs(v) <= 0.05 && std::fabs(pull) <= rr) a = 0;
        v += a * dt;
        if (std::fabs(v) > 8.0) { active = false; return NAN; }   // rolling freely now: the game carries it
        return v;
    }
};

// The share of throttle the game gets near a standstill on a hill.
// grade: + = nose up; gear: 0 reverse, 1.. forward; coupling 0..1;
// kmh: road speed; mass: ~1 for 1450 kg; hill: the Hill load setting 0..1.5.
inline double labour(int gear, double grade, double coupling, double kmh, double mass, double hill) {
    if (gear < 0 || !std::isfinite(grade) || !std::isfinite(kmh) || coupling < 0.3) return 1.0;
    const double dir = gear == 0 ? -1.0 : 1.0;
    const double uphill = std::clamp(grade * dir, 0.0, 0.3);
    if (uphill < 0.02) return 1.0;
    const double d = uphill * gearDemand(gear) * std::clamp(mass, 0.7, 1.5) * std::clamp(hill, 0.0, 1.5) * 8.0;
    const double slip = std::clamp((1.0 - coupling) / 0.7, 0.0, 1.0) * 0.8;   // revs through a slipping clutch help
    const double fade = std::clamp(1.0 - kmh / (12.0 + 6.0 * std::max(0, gear - 1)), 0.0, 1.0);
    const double cut = std::clamp(0.4 * std::max(0.0, d - 0.5) * (1.0 - slip), 0.0, 0.75) * fade;
    return 1.0 - cut;
}

}  // namespace wb::hill
