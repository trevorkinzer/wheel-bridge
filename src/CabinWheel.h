// The cabin's steering wheel turned 1:1 with the real wheel (0.9). The game
// builds every skeleton's local poses each frame through one function (the
// one ViceHook's pedBoneRotationSet uses: see PoseProbe.h); for the car's
// steering-wheel bone the game's own pose is replaced by its pose at rest
// turned by the real wheel's angle. Which axis the wheel turns about, and
// which way, is learned from the game's own animation: at rest with the wheel
// centred, then the turn it shows when the wheel is turned. Pure math, tested
// in tests/test_cabin_wheel.cpp.
#pragma once
#include <cmath>

namespace wb::cabin {

struct Quat { double x = 0, y = 0, z = 0, w = 1; };
inline Quat mul(const Quat& a, const Quat& b) {   // a then b in a's frame (as ViceHook's pose code)
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat conj(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Quat axisAngle(double ax, double ay, double az, double rad) {
    const double s = std::sin(rad / 2);
    return {ax * s, ay * s, az * s, std::cos(rad / 2)};
}
inline Quat normalized(Quat q) {
    const double n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(n > 1e-9)) return {};
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}

struct Learner {
    Quat rest;
    double ax = 0, ay = 0, az = 0;   // the turn axis in the bone's frame, + = the real wheel turned +
    bool haveRest = false, haveAxis = false;
    int restSeen = 0;
    // For the log: the most the real wheel was turned (fraction of its lock),
    // and the most the game's own pose turned from rest while it was.
    double maxSteer = 0, maxGameTurnDeg = 0;

    // One game pose of the bone. `steer`: the real wheel, -1..1 of its lock;
    // `centred`: it has been held near the middle for a moment.
    void observe(const Quat& game, double steer, bool centred) {
        const Quat q = normalized(game);
        if (centred && std::fabs(steer) < 0.03) {
            // The rest is learned once, from 20 steady poses, then kept: the
            // game's own idle animation (the driver nudging the wheel) must
            // not pull the cabin wheel with it.
            if (haveRest) return;
            if (restSeen) {
                Quat d = mul(conj(rest), q);
                if (d.w < 0) d = {-d.x, -d.y, -d.z, -d.w};
                if (std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) > std::sin(1.0 * 3.14159265358979 / 360.0)) { restSeen = 0; }   // moved over 1 degree: start again
            }
            rest = restSeen ? normalized({rest.x + (q.x - rest.x) * 0.1, rest.y + (q.y - rest.y) * 0.1,
                                          rest.z + (q.z - rest.z) * 0.1, rest.w + (q.w - rest.w) * 0.1}) : q;
            if (++restSeen >= 20) haveRest = true;
            return;
        }
        maxSteer = std::max(maxSteer, std::fabs(steer));
        if (!haveRest || haveAxis) return;
        Quat rel = mul(conj(rest), q);
        if (rel.w < 0) rel = {-rel.x, -rel.y, -rel.z, -rel.w};
        const double s = std::sqrt(rel.x * rel.x + rel.y * rel.y + rel.z * rel.z);
        maxGameTurnDeg = std::max(maxGameTurnDeg, 2.0 * std::asin(std::min(1.0, s)) * 180.0 / 3.14159265358979);
        if (std::fabs(steer) < 0.25) return;
        if (s < std::sin(4.0 * 3.14159265358979 / 360.0)) return;   // under 4 degrees: not turned yet
        const double k = (steer > 0 ? 1.0 : -1.0) / s;
        ax = rel.x * k; ay = rel.y * k; az = rel.z * k;
        haveAxis = true;
    }
    bool ready() const { return haveRest && haveAxis; }
    // The pose for the real wheel at `deg` degrees (+ the way learned).
    Quat pose(double deg) const { return mul(rest, axisAngle(ax, ay, az, deg * 3.14159265358979 / 180.0)); }
};

// Where an H-pattern stick sits for a gear: column (-1 left .. +1 right,
// reverse beyond) and row (+1 forward, -1 back, 0 neutral). `gear`: -1 N,
// 0 R, 1.. forward gears; `gears`: how many forward gears the car has.
struct StickSpot { double col = 0, row = 0; };
inline StickSpot stickSpot(int gear, int gears) {
    if (gear < 0) return {};
    if (gear == 0) return gears >= 6 ? StickSpot{1.5, -1} : StickSpot{1, -1};   // R: right and back
    const int g = gear > 7 ? 7 : gear;
    const double col = (g - 1) / 2 - 1.0;                                       // 1-2 left, 3-4 middle, 5-6 right, 7 beyond
    return {col, (g % 2) ? 1.0 : -1.0};
}

}  // namespace wb::cabin
