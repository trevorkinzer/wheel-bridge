// Wheel Bridge's own cameras: a first-person seat camera with a driver's
// head that moves (looks into the slide and the corner, sways with the
// g-forces, keeps the horizon steadier than the car), and head tracking
// from opentrack. Pure math, no Windows, so it is tested on any platform.
//
// Axes: the car's own axes are x right, y forward, z up (the game's entity
// offsets). Angles are degrees. Yaw is positive turning left (the game's
// heading counts up turning left), pitch positive looking up.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace wb::cam {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;

// ---------------------------------------------------------------------------
// The camera button: one button goes through the game's own car cameras,
// then the cockpit camera, then the head-tracked one, and back to the game.
enum Mode { kGame = 0, kCockpit = 1, kTracked = 2 };

struct CycleConfig {
    bool enabled = true;       // Wheel Bridge cameras in the cycle
    int gameViews = 3;         // how many car cameras the game itself cycles through
    bool headTracking = false; // the head-tracked stop is in the cycle
};

// The game's camera button cycles its views in a ring, so after `gameViews`
// presses it shows the view it started from. Ours come right after the last
// of them; leaving ours presses the game's button once more, so every game
// view is shown before ours come round again, whichever view it started on.
struct Cycle {
    int mode = kGame;
    int gameLeft = -1;   // game presses before ours; -1 until the first press

    // A press. True: pass it to the game (its own camera button).
    bool press(const CycleConfig& c) {
        const int views = std::clamp(c.gameViews, 1, 8);
        if (!c.enabled) { mode = kGame; gameLeft = -1; return true; }
        if (mode == kCockpit && c.headTracking) { mode = kTracked; return false; }
        if (mode != kGame) { mode = kGame; gameLeft = views - 1; return true; }
        if (gameLeft < 0) gameLeft = views - 1;
        if (gameLeft > 0) { --gameLeft; return true; }
        mode = kCockpit;
        return false;
    }
    // Settings changed: a stop that is gone falls back.
    void settle(const CycleConfig& c) {
        if (!c.enabled) { mode = kGame; gameLeft = -1; }
        else if (mode == kTracked && !c.headTracking) mode = kCockpit;
    }
};

// ---------------------------------------------------------------------------
// Vectors and rotations.
struct Vec { double x = 0, y = 0, z = 0; };
inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec operator*(Vec a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline double length(Vec a) { return std::sqrt(dot(a, a)); }
inline Vec unit(Vec a) { const double l = length(a); return l > 1e-9 ? a * (1.0 / l) : Vec{}; }

// An orientation as its three axes in the parent's frame: right, forward, up.
struct Basis { Vec r{1, 0, 0}, f{0, 1, 0}, u{0, 0, 1}; };

// The game's rotation (order 2): pitch about x, roll about y, yaw about z,
// applied as R = Rz(yaw) * Rx(pitch) * Ry(roll).
struct Euler { double pitch = 0, roll = 0, yaw = 0; };

inline Vec rotX(Vec v, double a) { const double c = std::cos(a), s = std::sin(a); return {v.x, v.y * c - v.z * s, v.y * s + v.z * c}; }
inline Vec rotY(Vec v, double a) { const double c = std::cos(a), s = std::sin(a); return {v.x * c + v.z * s, v.y, -v.x * s + v.z * c}; }
inline Vec rotZ(Vec v, double a) { const double c = std::cos(a), s = std::sin(a); return {v.x * c - v.y * s, v.x * s + v.y * c, v.z}; }

inline Basis fromEuler(const Euler& e) {
    auto R = [&](Vec v) { return rotZ(rotX(rotY(v, e.roll * kDeg), e.pitch * kDeg), e.yaw * kDeg); };
    return {R({1, 0, 0}), R({0, 1, 0}), R({0, 0, 1})};
}

// ATTACH_CAM_TO_ENTITY and POINT_CAM_AT_ENTITY share the same local frame.
// Move both ends with the driver's eyes so seat movement cannot steer the view.
inline Vec aimTarget(Vec eye, Euler head) {
    return eye + fromEuler(head).f * 20.0;
}

inline Euler toEuler(const Basis& b) {
    Euler e;
    e.pitch = std::asin(std::clamp(b.f.z, -1.0, 1.0)) / kDeg;
    e.yaw = std::atan2(-b.f.x, b.f.y) / kDeg;
    e.roll = std::atan2(-b.r.z, b.u.z) / kDeg;
    return e;
}

// `local` expressed in `parent`'s frame, brought to the world.
inline Vec apply(const Basis& parent, Vec v) { return parent.r * v.x + parent.f * v.y + parent.u * v.z; }
inline Basis compose(const Basis& parent, const Basis& local) {
    return {apply(parent, local.r), apply(parent, local.f), apply(parent, local.u)};
}

// A car's axes as measured (offset points minus its position), made exactly
// square: forward kept, up made square to it, right from the two.
inline bool squareUp(Vec right, Vec forward, Vec up, Basis& out) {
    const Vec f = unit(forward);
    if (length(f) < 0.5) return false;
    Vec u = up - f * dot(up, f);
    u = unit(u);
    if (length(u) < 0.5) {   // no usable up: rebuild from right
        u = unit(cross(right, f));
        if (length(u) < 0.5) return false;
    }
    out = {cross(f, u), f, u};
    return true;
}

inline double wrap180(double a) {
    a = std::fmod(a + 180.0, 360.0);
    if (a < 0) a += 360.0;
    return a - 180.0;
}

// The game's own reading of a car's rotation, against ours from its axes:
// learns whether its pitch, roll and yaw count the same way (a sign each).
// Until a sign is clear, ours is used (+1).
struct ConventionCheck {
    double pitchEv = 0, rollEv = 0, yawEv = 0;
    int pitchSign = 0, rollSign = 0, yawSign = 0;
    static void vote(double ours, double game, double& ev, int& sign) {
        if (sign || std::fabs(ours) < 2.0 || std::fabs(game) < 2.0 || std::fabs(ours) > 60.0) return;
        if (std::fabs(std::fabs(ours) - std::fabs(game)) > 0.25 * std::fabs(ours) + 1.0) return;   // not the same angle
        ev += (ours > 0) == (game > 0) ? 1.0 : -1.0;
        if (ev >= 30) sign = 1;
        if (ev <= -30) sign = -1;
    }
    void observe(const Euler& ours, const Euler& game) {
        vote(ours.pitch, game.pitch, pitchEv, pitchSign);
        vote(ours.roll, game.roll, rollEv, rollSign);
        if (!yawSign && std::fabs(wrap180(ours.yaw)) > 10.0 && std::fabs(wrap180(ours.yaw)) < 170.0) {
            if (std::fabs(wrap180(ours.yaw - game.yaw)) < 3.0) yawEv += 1.0;
            else if (std::fabs(wrap180(ours.yaw + game.yaw)) < 3.0) yawEv -= 1.0;
            if (yawEv >= 30) yawSign = 1;
            if (yawEv <= -30) yawSign = -1;
        }
    }
    bool settled() const { return pitchSign && rollSign && yawSign; }
    Euler toGame(Euler e) const {
        if (pitchSign < 0) e.pitch = -e.pitch;
        if (rollSign < 0) e.roll = -e.roll;
        if (yawSign < 0) e.yaw = -e.yaw;
        return e;
    }
};

// ---------------------------------------------------------------------------
// The driver's head: a mass on a spring (a neck), so it follows where it
// is drawn with a little lag and, with swing, a little overshoot.
struct Spring {
    double x = 0, v = 0;
    void step(double target, double dt, double hz, double zeta) {
        const double w = 2.0 * kPi * std::max(hz, 0.05);
        // Small steps keep it stable at any frame rate.
        const int n = std::clamp(static_cast<int>(std::ceil(dt / 0.004)), 1, 50);
        const double h = dt / n;
        for (int i = 0; i < n; ++i) {
            v += (w * w * (target - x) - 2.0 * zeta * w * v) * h;
            x += v * h;
        }
    }
    void reset(double to = 0) { x = to; v = 0; }
};

// The native view consumes a look speed, not an absolute angle. Follow changes
// in the spring's angle, then release the stick for native recentering.
inline double smooth01(double lo, double hi, double v);
struct NativeSwing {
    double angle = 0, burst = 0, rest = 0;
    int step(double dt, double forward, double side, double leftRate,
             double strength, double drift, double ahead) {
        if (!(dt > 0 && dt <= 0.12 && forward > 2 && strength > 0) ||
            !std::isfinite(forward) || !std::isfinite(side) || !std::isfinite(leftRate) ||
            !std::isfinite(strength) || !std::isfinite(drift) || !std::isfinite(ahead)) {
            *this = {};
            return 0;
        }
        const double slip = std::atan2(side, forward) / kDeg;
        const double target = std::clamp((slip * drift - leftRate * 0.25 * ahead)
            * smooth01(2, 7, forward) * strength, -12.0, 12.0);
        const double delta = (target - angle) * (1 - std::exp(-dt / 0.16));
        angle += delta;
        const double rate = delta / dt;
        if (rest > 0) { rest -= dt; return 0; }
        if (std::fabs(rate) < 4) { burst = 0; return 0; }
        burst += dt;
        if (burst > 0.34) { burst = 0; rest = 0.18; return 0; }
        return int(std::lround(std::copysign(std::min(0.43, 0.22 + 0.005 * std::fabs(rate)), rate) * 32767));
    }
};

// Differentiate once per physics reading. A camera switch or stale reading
// starts a new baseline, even if the car is already moving at speed.
struct ForwardAccel {
    double at = 0, speed = 0, value = 0;
    double step(double stamp, double velocity, double now) {
        if (!(stamp > 0 && now >= stamp && now - stamp < 0.3) || !std::isfinite(velocity)) {
            *this = {};
            return 0;
        }
        const double dt = stamp - at;
        if (dt == 0) return value;
        if (at > 0 && dt > 0 && dt < 0.3)
            value += ((velocity - speed) / dt - value) * (1.0 - std::exp(-dt / 0.12));
        else value = 0;
        speed = velocity;
        at = stamp;
        return value;
    }
};

// Holding the game's own first-person view (VODKA's F7: the camera the phone
// uses in a car) where we want it. The game takes only a look speed (the
// right stick), so this is a feedback loop: it reads where the view points,
// pushes the stick toward the aim, eases off near it and stops inside a
// small dead band. Which way the stick turns the view is learned: when a
// push keeps making the error larger, the sign flips.
struct AxisHold {
    int sign = 1;
    double wrong = 0, prevErr = 0, lastOut = 0, stuck = 0, kick = 0;
    bool havePrev = false;
    int flips = 0;
    void reset() { wrong = prevErr = lastOut = stuck = 0; havePrev = false; }
    // err: aim minus view, degrees. Out: stick, -1..1.
    double step(double err, double dt, double dead, double minOut, double full) {
        if (!std::isfinite(err) || !(dt > 0 && dt <= 0.15)) { reset(); return 0; }
        if (havePrev && std::fabs(lastOut) > 0) {
            const double better = std::fabs(prevErr) - std::fabs(err);
            if (better < -0.15) wrong += dt; else if (better > 0.15) wrong = 0;
            if (wrong > 0.35) { sign = -sign; wrong = 0; ++flips; }
            // Pushing and nothing moves: the game's stick dead zone is wider.
            if (std::fabs(better) < 0.05) stuck += dt; else stuck = 0;
            if (stuck > 0.4) { kick = std::min(kick + 0.05, 0.3); stuck = 0; }
        } else {
            wrong = stuck = 0;
        }
        minOut = std::min(0.9, minOut + kick);
        prevErr = err; havePrev = true;
        const double a = std::fabs(err);
        double out = 0;
        if (a > dead) out = std::copysign(minOut + (1 - minOut) * std::min(1.0, (a - dead) / full), err) * sign;
        lastOut = out;
        return out;
    }
};

struct MotionInput {
    double dt = 0;
    double speed = 0;       // m/s
    double vRight = 0;      // sideways speed, m/s, + to the right
    double vForward = 0;    // m/s along the car
    double yawRate = 0;     // deg/s, + turning left
    double accelForward = 0;// m/s^2, + speeding up
    double carRoll = 0;     // the car's roll against the world (deg, ours)
};

struct MotionConfig {
    double driftLook = 0.6;   // 0..1: look along the travel in a slide
    double lookAhead = 0.4;   // 0..1: look into the corner the car turns into
    double gForce = 0.5;      // 0..1: the head shifts and nods with the g-forces
    double horizon = 0.5;     // 0..1: the head holds the horizon against the car's roll
    double swing = 0.5;       // 0..1: 0 = settles without overshoot, 1 = loose neck
    double returnSpeed = 2.0; // how fast the head turns back to the road ahead (1 = as fast as it turns away)
    double maxYaw = 20;       // degrees: the furthest the head turns left or right (slides and corners together)
};

struct HeadPose { double yaw = 0, pitch = 0, roll = 0, x = 0, y = 0, z = 0; };

inline double smooth01(double lo, double hi, double v) {
    const double t = std::clamp((v - lo) / (hi - lo), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// The travel direction against the nose: + when the car moves to the right
// of where it points. 0 below walking pace or going backward.
inline double slipDeg(double vRight, double vForward) {
    if (!(vForward > 0.5)) return 0.0;
    return std::clamp(std::atan2(vRight, vForward) / kDeg, -85.0, 85.0);
}

struct HeadMotion {
    Spring yaw, pitch, roll, x, y;
    HeadPose target;   // last aim, for tests and logs
    double slipPeak = 0;      // the slide's biggest angle so far (degrees, signed)
    bool returning = false;   // turning back toward the road ahead
    double backMix = 0;       // 0 turning away .. 1 turning back, eased so the speed never jumps

    void reset() { yaw.reset(); pitch.reset(); roll.reset(); x.reset(); y.reset(); target = {}; slipPeak = 0; returning = false; backMix = 0; }

    HeadPose step(const MotionInput& in, const MotionConfig& c) {
        const double dt = std::clamp(in.dt, 0.0, 0.1);
        const double moving = smooth01(3.0, 8.0, in.speed);
        // Look into the drift: a drifter looks out of the inside window,
        // toward the corner (in a slide to the right, the car drifts left
        // and the head turns left), a little more than the slide angle.
        // At most 45 degrees at 100%: past that the far side of the road is gone.
        // As the slide fades the look lets go sooner than the slide itself: at
        // half the slide's peak it looks a quarter as far (with a quick return).
        const double slip = slipDeg(in.vRight, in.vForward) * moving;
        if (slip * slipPeak <= 0 || std::fabs(slip) > std::fabs(slipPeak)) slipPeak = slip;
        else slipPeak += (slip - slipPeak) * (1.0 - std::exp(-dt / 1.5));   // a new, smaller slide later starts fresh
        const double rel = std::fabs(slipPeak) > 1.0 ? std::clamp(std::fabs(slip) / std::fabs(slipPeak), 0.0, 1.0) : 1.0;
        const double release = std::pow(rel, std::clamp(c.returnSpeed, 0.5, 4.0) - 0.0);
        const double limit = std::clamp(c.maxYaw, 5.0, 90.0);
        const double look = std::clamp(slip * 0.9, -limit, limit) * release * c.driftLook;
        // Look into the corner: about a third of a second of the car's turning.
        const double ahead = std::clamp(in.yawRate * 0.3, -25.0, 25.0) * c.lookAhead * smooth01(2.0, 6.0, in.speed);
        target.yaw = std::clamp(look + ahead, -limit, limit);
        // G-forces: cornering pushes the head to the outside, braking forward
        // and down, speeding up back and up.
        const double aSide = in.yawRate * kDeg * in.speed;   // + toward the left (the turn)
        target.x = std::clamp(aSide * 0.006 * c.gForce, -0.07, 0.07);          // pushed right in a left turn
        target.y = std::clamp(-in.accelForward * 0.006 * c.gForce, -0.06, 0.06);
        target.pitch = std::clamp(in.accelForward * 0.3 * c.gForce, -4.0, 4.0);
        // Horizon: the eyes hold the world level a little against body roll.
        target.roll = std::clamp(-in.carRoll * c.horizon, -15.0, 15.0);
        // Swing: a looser neck overshoots a little in quick changes.
        const double zeta = 1.0 - 0.55 * std::clamp(c.swing, 0.0, 1.0);
        // Turning back toward the road ahead is quicker than turning away, so
        // the view is forward again as the slide ends.
        const bool back = std::fabs(target.yaw) < std::fabs(yaw.x) - 1.0 || target.yaw * yaw.x < 0;
        returning = back && std::fabs(yaw.x) > 3.0;
        // Ease between turning away and turning back over about a fifth of a
        // second, so the head's speed changes smoothly (no hitch as it turns).
        backMix += ((back ? 1.0 : 0.0) - backMix) * (1.0 - std::exp(-dt / 0.2));
        const double rs = std::clamp(c.returnSpeed, 0.5, 4.0);
        const double hz = 1.6 * (1.0 + (rs - 1.0) * backMix);
        const double z = zeta + (std::max(zeta, 0.9) - zeta) * backMix;   // no overshoot past the middle
        yaw.step(target.yaw, dt, hz, z);
        pitch.step(target.pitch, dt, 2.2, zeta);
        roll.step(target.roll, dt, 2.0, zeta);
        x.step(target.x, dt, 2.0, zeta);
        y.step(target.y, dt, 2.0, zeta);
        return {yaw.x, pitch.x, roll.x, x.x, y.x, 0.0};
    }
};

// ---------------------------------------------------------------------------
// opentrack: its "UDP over network" output sends six doubles (x, y, z in
// cm, then yaw, pitch, roll in degrees), 48 bytes, to 127.0.0.1:4242.
struct TrackPose { double x = 0, y = 0, z = 0, yaw = 0, pitch = 0, roll = 0; };

inline bool parseOpentrack(const uint8_t* buf, size_t n, TrackPose& out) {
    if (!buf || n < 48) return false;
    double d[6];
    std::memcpy(d, buf, sizeof(d));
    for (double v : d) if (!std::isfinite(v)) return false;
    for (int i = 0; i < 3; ++i) if (std::fabs(d[i]) > 200.0) return false;       // cm
    for (int i = 3; i < 6; ++i) if (std::fabs(d[i]) > 360.0) return false;       // deg
    out = {d[0], d[1], d[2], d[3], d[4], d[5]};
    return true;
}

struct TrackConfig {
    double turn = 1.0;        // rotation scale
    double move = 1.0;        // translation scale
    double smoothMs = 30;     // extra smoothing (opentrack has its own filter)
    bool invertYaw = false, invertPitch = false;
};

// The tracked head with light smoothing; with no packets for a second it
// glides back to the centre (the tracker stopped or lost the face).
struct TrackSmooth {
    TrackPose v;
    TrackPose target;
    double quiet = 0;
    void step(const TrackPose* fresh, double dt, double smoothMs) {
        const double a = smoothMs > 0.5 ? 1.0 - std::exp(-dt * 1000.0 / smoothMs) : 1.0;
        // Filter every render frame, including those between UDP packets.
        if (fresh) { quiet = 0; target = *fresh; }
        else quiet += dt;
        const bool lost = quiet > 1.0;
        const TrackPose t = lost ? TrackPose{} : target;
        const double k = lost ? 1.0 - std::exp(-dt / 0.4) : a;
        v.x += (t.x - v.x) * k; v.y += (t.y - v.y) * k; v.z += (t.z - v.z) * k;
        v.yaw += (t.yaw - v.yaw) * k; v.pitch += (t.pitch - v.pitch) * k; v.roll += (t.roll - v.roll) * k;
    }
};

// opentrack's pose -> the head, in our axes. Taken as: a head turned right
// gives a positive opentrack yaw (yaw is left-positive here), looking up a
// positive pitch, x to the right, y up, z toward the screen negative. Not
// yet checked against a tracker: if one moves the wrong way, its Invert box
// in opentrack (or here, for turn and up/down) fixes it.
inline HeadPose fromTrack(const TrackPose& t, const TrackConfig& c) {
    HeadPose h;
    h.yaw = -t.yaw * c.turn * (c.invertYaw ? -1.0 : 1.0);
    h.pitch = t.pitch * c.turn * (c.invertPitch ? -1.0 : 1.0);
    h.roll = t.roll * c.turn;
    h.x = t.x / 100.0 * c.move;
    h.z = t.y / 100.0 * c.move;
    h.y = -t.z / 100.0 * c.move;
    return h;
}

// ---------------------------------------------------------------------------
// Where the eyes are: the driver's seat point in the car (the seated
// ped's position in the car's axes) plus the head above it. A reading that
// can't be a seat gives the fallback.
constexpr double kEyeUp = 0.60, kEyeForward = 0.10;
inline Vec eyeFromSeat(Vec seat, bool& plausible) {
    plausible = std::fabs(seat.x) < 1.5 && seat.y > -3.0 && seat.y < 2.0 && seat.z > -1.0 && seat.z < 1.6;
    if (!plausible) seat = {-0.35, -0.2, 0.0};
    return {seat.x, seat.y + kEyeForward, seat.z + kEyeUp};
}

// ---------------------------------------------------------------------------
// Keep projection stable as the driver looks around. Allow room for hair,
// the face and the displacement from acceleration and cornering.
inline double nearClip(bool hideHead, double /*headYawDeg*/) {
    return hideHead ? 0.16 : 0.05;
}

// The game's own first person, as a camera position: inside the car, near
// where the driver's eyes are (within half a metre of our seat estimate).
inline bool looksFirstPerson(Vec camInCar, Vec eyeEstimate) {
    return length(camInCar - eyeEstimate) < 0.5;
}

// Cinematic cameras can report first person even outside the vehicle.
inline bool cabinEye(Vec p) {
    return std::fabs(p.x) < 1.5 && std::fabs(p.y) < 3 && std::fabs(p.z) < 2;
}
inline bool driverView(Vec p, Vec reference, bool interior) {
    return cabinEye(p) && length(p - reference) < (interior ? 0.65 : 0.50);
}

// Learns a car's eye point and field of view from the game's own first
// person: samples that agree (within 8 cm of their average: the game's own
// head bob stays inside that) for half a second. A sample that jumps starts
// it again.
struct EyeLearner {
    Vec sum; double fovSum = 0, time = 0; int n = 0;
    bool done = false;
    Vec eye; double fov = 0;
    void reset() { *this = EyeLearner{}; }
    // True when this sample finished the learning.
    bool add(Vec p, double f, double dt) {
        if (done) return false;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
            !(f > 10 && f < 130) || !(dt > 0 && dt <= 0.1)) {
            reset();
            return false;
        }
        if (n > 0 && length(p - sum * (1.0 / n)) > 0.08) { sum = {}; fovSum = 0; time = 0; n = 0; }
        sum = sum + p; fovSum += f; time += dt; ++n;
        if (n >= 20 && time >= 0.5) {
            eye = sum * (1.0 / n);
            fov = fovSum / n;
            done = true;
            return true;
        }
        return false;
    }
};

// Taking over the game's own first person: when it comes on in a car,
// the cockpit camera takes its place (same eye point and view, with the
// head's movement added); it hands back when the game's camera under ours
// leaves the driver's eyes, or on the camera button or the first-person
// key. After such a hand-back it waits for the game's first person to go
// and come back before taking over again.
struct FpTakeover {
    bool on = false, armed = true;
    double seen = 0, away = 0;
    void reset() { *this = FpTakeover{}; }
    // enabled: the option; gameFp: the game shows its first person now (only
    // meaningful while ours is not on screen); ours: ours is on screen for
    // the camera button's stop; handBack: the camera button or the key was
    // pressed; underKnown / underAway: whether the game's camera under ours
    // can be read, and whether it has left the eyes.
    bool step(bool enabled, bool gameFp, bool ours, bool handBack, bool underKnown, bool underAway, double dt) {
        if (!enabled) { reset(); return false; }
        if (on) {
            if (handBack) { on = false; armed = false; away = 0; return false; }
            away = (underKnown && underAway) ? away + dt : 0;
            if (away > 0.3) { on = false; armed = true; away = 0; return false; }
            return true;
        }
        if (ours) { seen = 0; return false; }
        if (!gameFp) { armed = true; seen = 0; return false; }
        if (!armed) return false;
        seen += dt;
        if (seen >= 0.5) { on = true; seen = 0; away = 0; return true; }
        return false;
    }
};

}  // namespace wb::cam
