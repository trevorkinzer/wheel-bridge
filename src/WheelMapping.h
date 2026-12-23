// Pure input-mapping math for the MOZA wheel bridge.
// No Windows or SDL dependencies, so it can be unit-tested on any platform.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wb {

// DirectInput axes are normalized by the plugin to this range.
constexpr long kAxisMin = 0;
constexpr long kAxisMax = 65535;
constexpr long kAxisCenter = 32768;

// SDL virtual axis values.
constexpr int16_t kStickNeutral = 0;
constexpr int16_t kTriggerReleased = -32768;  // maps to SDL trigger 0

struct SteeringConfig {
    double gain = 1.0;          // >1 reaches full lock with less wheel rotation
    double deadzoneComp = 0.0;  // 0..0.5, offsets the game's stick deadzone
    double innerDeadzone = 0.0; // 0..0.5, ignored wheel movement around center
    double centerSoftness = 0.0; // 0..0.8, less steering per degree around center, same full lock
    bool invert = false;
    double speedBoost = 0.0;    // extra gain at speed: 0.5 = +50% at boostFullKmh
    double boostFullKmh = 100;  // speed where the boost is complete
};

// Steering gain at a speed: the game cuts steering at speed, so the gain
// rises smoothly from the base at a standstill to base * (1 + boost) at
// boostFullKmh and stays there.
inline double steeringGainAtSpeed(const SteeringConfig& c, double speedKmh) {
    const double full = std::max(c.boostFullKmh, 1.0);
    const double t = std::clamp(speedKmh / full, 0.0, 1.0);
    const double s = t * t * (3.0 - 2.0 * t);
    return c.gain * (1.0 + std::clamp(c.speedBoost, 0.0, 3.0) * s);
}

// Softer steering around center: the slope there drops by `softness`, with no
// dead zone, and full lock stays where it was. `x` is 0..1.
inline double softCenter(double x, double softness) {
    const double c = std::clamp(softness, 0.0, 0.8);
    return (1.0 - c) * x + c * x * x * x;
}

// The input that gives `y` through softCenter (it always rises, so halving finds it).
inline double softCenterInverse(double y, double softness) {
    if (!(softness > 0.0)) return y;
    double lo = 0.0, hi = 1.0;
    for (int i = 0; i < 30; ++i) {
        const double mid = (lo + hi) / 2.0;
        (softCenter(mid, softness) < y ? lo : hi) = mid;
    }
    return (lo + hi) / 2.0;
}

// Steering: 0..65535 wheel position -> -32768..32767 stick X.
inline int16_t steeringToStick(long raw, const SteeringConfig& c) {
    double x = (static_cast<double>(std::clamp(raw, kAxisMin, kAxisMax)) - kAxisCenter) / 32767.0;
    x = std::clamp(x, -1.0, 1.0);
    if (c.invert) x = -x;
    x = std::clamp(x * c.gain, -1.0, 1.0);
    const double mag = std::fabs(x);
    const double inner = std::clamp(c.innerDeadzone, 0.0, 0.5);
    if (mag <= inner) return kStickNeutral;
    double scaled = (mag - inner) / (1.0 - inner);
    const double comp = std::clamp(c.deadzoneComp, 0.0, 0.5);
    // The jump over the game's stick dead zone is spread over the first 0.4%
    // of the wheel's travel (about 2 degrees on 900): straight through zero,
    // no step from nothing to the boost when the rim crosses the middle.
    constexpr double kRamp = 0.004;
    const auto curve = [&](double v) { return comp + (1.0 - comp) * softCenter(v, c.centerSoftness); };
    scaled = scaled >= kRamp ? curve(scaled) : scaled / kRamp * curve(kRamp);
    const double out = std::copysign(std::clamp(scaled, 0.0, 1.0), x) * 32767.0;
    return static_cast<int16_t>(std::lround(out));
}

// A pedal's calibration. rest/full may be in either order (inverted pedals).
// rest < 0 or full < 0 means "auto": learned from the device at startup.
struct PedalConfig {
    long rest = -1;
    long full = -1;
    double deadzone = 0.03;  // fraction of travel ignored at rest
};

// Auto calibration only accepts a resting value near either end of the range,
// so a pedal held half-way at startup is never taken as "rest".
constexpr long kAutoRestTolerance = 6554;  // 10% of the range

inline bool autoRestCandidate(long raw) {
    return raw <= kAxisMin + kAutoRestTolerance || raw >= kAxisMax - kAutoRestTolerance;
}

// Resolves an auto calibration from a resting sample. Returns false if the
// sample is not near either end of the range.
inline bool resolveAutoCalibration(long restSample, long& rest, long& full) {
    if (!autoRestCandidate(restSample)) return false;
    if (restSample <= kAxisCenter) { rest = kAxisMin; full = kAxisMax; }
    else { rest = kAxisMax; full = kAxisMin; }
    return true;
}

// Pedal: raw value -> 0..1 pressure, with rest/full in either order.
inline double pedalPressure(long raw, long rest, long full, double deadzone) {
    if (rest == full) return 0.0;
    double p = (static_cast<double>(raw) - rest) / (static_cast<double>(full) - rest);
    p = std::clamp(p, 0.0, 1.0);
    const double dz = std::clamp(deadzone, 0.0, 0.5);
    if (p <= dz) return 0.0;
    return std::clamp((p - dz) / (1.0 - dz), 0.0, 1.0);
}

// 0..1 pressure -> SDL virtual axis. A full-range joystick axis bound to a
// gamepad trigger is mapped by SDL from -32768..32767 to trigger 0..32767.
inline int16_t pressureToTrigger(double p) {
    p = std::clamp(p, 0.0, 1.0);
    return static_cast<int16_t>(std::lround(-32768.0 + p * 65535.0));
}

// Force feedback: centering spring strength (0..1) for a vehicle speed.
// At a standstill the wheel keeps `standstill` of the full strength; it grows
// linearly to 1 at `fullSpeed` (same unit as `speed`) and stays there.
inline double centeringFactor(double speed, double fullSpeed, double standstill) {
    standstill = std::clamp(standstill, 0.0, 1.0);
    if (!(fullSpeed > 0.0)) return 1.0;
    const double t = std::clamp(std::fabs(speed) / fullSpeed, 0.0, 1.0);
    return standstill + (1.0 - standstill) * t;
}

// Force feedback: self-centering force for a wheel position, -1..1, always
// pointing back toward center (negative for a wheel turned right). `raw` is
// the 0..65535 steering axis, `rotationDeg` the wheel's full lock-to-lock
// rotation, and the force reaches full strength at `fullAngleDeg` from
// center. Builds smoothly from center, like a car's self-aligning torque,
// instead of a spring spread over the whole rotation.
inline double centeringForce(long raw, double rotationDeg, double fullAngleDeg) {
    const double norm = std::clamp((static_cast<double>(raw) - kAxisCenter) / 32767.0, -1.0, 1.0);
    const double angle = norm * rotationDeg / 2.0;
    if (!(fullAngleDeg > 0.0)) return 0.0;
    const double x = std::clamp(std::fabs(angle) / fullAngleDeg, 0.0, 1.0);
    // Half linear, half smoothstep: gentle around center (no hard edge to
    // bounce off), firm further out, flat at full force.
    const double shaped = 0.5 * x + 0.5 * x * x * (3.0 - 2.0 * x);
    return angle > 0 ? -shaped : (angle < 0 ? shaped : 0.0);
}

// Force feedback through the wheel's own spring: the spring's center point
// (DirectInput condition offset, -10000..10000 over the axis) that gives a
// pull of `strength` (0..1 of full force, with coefficient 10000) toward
// center, for a centering direction `dir` (-1..1, from centeringForce). The
// device decides which way "toward the offset" is, on the same axis it
// reports, so the force cannot come out reversed.
// `stiffness` (0.05..1) is the spring coefficient as a fraction of maximum:
// a softer spring needs its center point further away for the same pull,
// and lets the wheel give a little under the hands instead of feeling locked.
inline long springOffset(long raw, double dir, double strength, double stiffness = 1.0) {
    const double pos = std::clamp((static_cast<double>(raw) - kAxisCenter) / 32767.0, -1.0, 1.0) * 10000.0;
    const double k = std::clamp(stiffness, 0.05, 1.0);
    const double offset = pos + std::clamp(dir, -1.0, 1.0) * std::clamp(strength, 0.0, 1.0) * 10000.0 / k;
    return static_cast<long>(std::lround(std::clamp(offset, -10000.0, 10000.0)));
}

// Percent (0..100) times a 0..1 factor -> DirectInput magnitude 0..10000.
inline long ffbMagnitude(double percent, double factor) {
    const double v = std::clamp(percent, 0.0, 100.0) * 100.0 * std::clamp(factor, 0.0, 1.0);
    return static_cast<long>(std::lround(v));
}

// Game rumble motors (0..65535 each) -> 0..1 vibration strength. Square
// root: the light rumble the game sends on rough ground is still felt.
inline double rumbleStrength(uint16_t low, uint16_t high) {
    return std::sqrt(std::max(low, high) / 65535.0);
}

// Road texture 0..1 from how much the car's vertical velocity changes per
// game tick (m/s, smoothed): `full` m/s of change is full strength.
inline double roadRoughness(double verticalChange, double full = 0.35) {
    if (!(full > 0.0)) return 0.0;
    return std::clamp(std::fabs(verticalChange) / full, 0.0, 1.0);
}

// ---------------------------------------------------------------------------
// Vehicle dynamics for force feedback (Assetto Corsa-style weight).

// VODKA's entity heading wraps every 2*pi. All consumers use degrees.
inline double headingDegrees(double radians) {
    return radians * (180.0 / 3.14159265358979323846);
}

// Heading difference in degrees, wrapped to -180..180.
inline double headingDelta(double fromDeg, double toDeg) {
    double d = std::fmod(toDeg - fromDeg, 360.0);
    if (d > 180.0) d -= 360.0;
    if (d < -180.0) d += 360.0;
    return d;
}

// Cornering load 0..1: lateral acceleration (yaw rate x speed) relative to
// `refAccel` m/s^2 (about 0.8 g for a road car at its limit).
inline double corneringLoad(double yawRateDegS, double speedMs, double refAccel = 8.0) {
    if (!(refAccel > 0.0)) return 0.0;
    const double a = std::fabs(yawRateDegS * 3.14159265358979 / 180.0 * speedMs);
    return std::clamp(a / refAccel, 0.0, 1.0);
}

// Slip angle in degrees from the car's own-axis velocity (x sideways,
// y forward). Below 3 m/s there is no meaningful slip.
inline double slipAngleDeg(double vx, double vy) {
    if (std::hypot(vx, vy) < 3.0) return 0.0;
    return std::atan2(std::fabs(vx), std::fabs(vy)) * 180.0 / 3.14159265358979;
}

// Grip factor 0..1: 1 while the car tracks, falling by `loss` (0..1) as the
// slip angle grows from 6 to 16 degrees: the wheel goes light in a slide.
inline double gripFactor(double slipDeg, double loss) {
    const double t = std::clamp((slipDeg - 6.0) / 10.0, 0.0, 1.0);
    return 1.0 - std::clamp(loss, 0.0, 1.0) * t;
}

// ---------------------------------------------------------------------------
// Driving feel: tyre limit, AWD, engine, bumps and surfaces.

// Steering weight from cornering, 0..1, with the front tyres' limit: the
// aligning torque builds with lateral g, peaks a little before the grip
// limit (80 %), then drops off by `dropOff` (0..1) by 130 % of the limit.
// That drop is the cue a real wheel gives just before the front washes wide.
inline double alignLoad(double latG, double gripLimitG, double dropOff) {
    if (!(gripLimitG > 0.05)) return 0.0;
    const double x = std::fabs(latG) / gripLimitG;
    const double rise = std::clamp(x / 0.8, 0.0, 1.0);
    const double over = std::clamp((x - 0.8) / 0.5, 0.0, 1.0);
    return std::clamp(rise * (1.0 - std::clamp(dropOff, 0.0, 1.0) * over), 0.0, 1.0);
}

// Grip factor for an all-wheel-drive car: under throttle the driven front
// wheels pull the car straight in a slide, so part (`awdPull` 0..1, times
// throttle 0..1) of the lightness from sliding is taken back.
inline double awdGripFactor(double slipDeg, double loss, double awdPull, double throttle) {
    const double take = std::clamp(awdPull, 0.0, 1.0) * std::clamp(throttle, 0.0, 1.0);
    return gripFactor(slipDeg, std::clamp(loss, 0.0, 1.0) * (1.0 - take));
}

// Engine vibration felt through the wheel: strength 0..1 and frequency (Hz).
struct EngineBuzz { double magnitude = 0.0; double hz = 0.0; };

// How much an engine layout shakes: an inline-6 or a V12 is smooth, a big V8
// or a twin lumpy.
inline double engineCharacter(int cylinders) {
    if (cylinders <= 1) return 1.4;
    if (cylinders == 2) return 1.3;
    if (cylinders == 3) return 1.2;
    if (cylinders == 4) return 1.0;
    if (cylinders <= 6) return 0.75;
    if (cylinders <= 8) return 1.15;
    return 0.5;
}

// From the engine speed (rpm), its fraction of the redline (0..1), the
// cylinder count and throttle (0..1). The firing frequency of a four-stroke
// (rpm / 60 x cylinders / 2), kept to 20..90 Hz where a wheel can show it;
// a little extra shake at idle, and a 15 Hz bounce on the rev limiter.
inline EngineBuzz engineBuzz(double rpm, double rpmFrac, int cylinders, double throttle, bool running) {
    EngineBuzz b;
    if (!running || !(rpm > 100.0)) return b;
    const double frac = std::clamp(rpmFrac, 0.0, 1.2);
    const double fire = rpm / 60.0 * std::max(1, cylinders) / 2.0;
    b.hz = std::clamp(fire, 20.0, 90.0);
    double m = (0.45 + 0.55 * std::clamp(throttle, 0.0, 1.0)) * (0.6 + 0.4 * std::min(frac, 1.0));
    if (frac < 0.25) m += 0.15;
    if (frac >= 0.985) { b.hz = 15.0; m *= 1.8; }
    b.magnitude = std::clamp(m * engineCharacter(cylinders), 0.0, 1.0);
    return b;
}

// Landing after air time, 0..1, from the falling speed at touchdown (m/s).
// Short hops do nothing; a real jump always gives at least a firm thump.
inline double landingJolt(double fallSpeedMs, double airSeconds) {
    if (airSeconds < 0.15) return 0.0;
    const double floor = airSeconds > 0.5 ? 0.35 : 0.15;
    return std::clamp((std::fabs(fallSpeedMs) - 1.0) / 7.0, floor, 1.0);
}

// A bump (kerb, pothole, crest), 0..1, from a spike of vertical
// acceleration (m/s^2) beyond what smooth driving gives.
inline double bumpJolt(double verticalAccel) {
    return std::clamp((std::fabs(verticalAccel) - 45.0) / 105.0, 0.0, 1.0);
}

// Road texture frequency (Hz): fine grain buzzes fast, rough ground thuds.
inline double surfaceHz(double rough) {
    const double t = std::clamp((rough - 0.2) / 0.6, 0.0, 1.0);
    return 45.0 - 27.0 * t;
}

// ---------------------------------------------------------------------------
// Counter-steer. In a slide the front tyres still grip, and their aligning
// torque turns the steering toward where the front axle is travelling: the
// wheel spins into opposite lock by itself, the way drifters feel it.

// Front-wheel angle (degrees, right positive) that points the front wheels
// along the front axle's travel, from the car's own-axis velocity (vxRight:
// m/s to the right; vyFwd: m/s forward), its yaw rate (rad/s, positive
// rotating right) and the distance from the centre of mass to the front
// axle (m). Slow or going backwards there is no target.
inline double counterSteerDeg(double vxRight, double vyFwd, double yawRightRadS, double frontAxleM = 1.2) {
    if (vyFwd < 2.0 || std::hypot(vxRight, vyFwd) < 3.0) return 0.0;
    return std::atan2(vxRight + yawRightRadS * frontAxleM, vyFwd) * 180.0 / 3.14159265358979;
}

// How far into a slide the car is, 0..1: nothing up to 6 degrees of body
// slip, fully from 16 degrees (smoothstep in between).
inline double slideAmount(double slipDeg) {
    const double t = std::clamp((std::fabs(slipDeg) - 6.0) / 10.0, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

inline double smoothFraction(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

// Pedal 1 = pressed. Bite marks the start of contact on release.
inline double clutchCoupling(double pedal, double bite, double travel) {
    if (travel <= 0) return pedal < bite ? 1.0 : 0.0;
    return smoothFraction((bite - pedal) / std::min(bite, travel));
}

// A disconnected gearbox can free-rev. Only scale the connected portion.
inline double clutchDrive(double throttle, double pedal, double bite, double travel) {
    return pedal >= bite ? throttle : throttle * clutchCoupling(pedal, bite, travel);
}

// Approximate axle velocities by rigid body rotation around the centre.
// A loaded rear axle sliding outward calls for opposite lock. Reduce the
// pull as the front washes out, or as the car rotates past recovery.
struct DriftFeedback {
    double target = 0, amount = 0;
    void step(double side, double forward, double yaw, double dt, bool roadCar=false) {
        if (!(dt > 0 && dt < 0.25) || !std::isfinite(side) ||
            !std::isfinite(forward) || !std::isfinite(yaw) || forward <= 2) {
            *this = {};
            return;
        }
        const double front = counterSteerDeg(side, forward, yaw);
        const double rear = std::atan2(side - 1.4 * yaw, forward) * 57.295779513;
        const double speedFade = smoothFraction((forward - 2) / 4);
        const double frontGrip = 1 - smoothFraction((std::fabs(front) - 40) / 35);
        // Continuous rear slip confidence. Small cornering angles have little influence.
        // Avoid a discrete onset or a centre snap as rear grip returns.
        const double slip = roadCar ? rear*rear/(rear*rear+36.) : slideAmount(rear);
        const double wanted = slip * speedFade * frontGrip;
        // Shed old lock faster during a transition than we build it.
        const bool crossing=front*target<0;
        const bool easing=std::fabs(front)<std::fabs(target);
        const double tau = roadCar ? (crossing?.030:easing?.042:.050) : ((crossing||easing)?.042:.080);
        target += (front - target) * (1 - std::exp(-dt / tau));
        const double response=roadCar ? (wanted<amount?.075:.055) : (wanted<amount?.065:.105);
        amount += (wanted - amount) * (1 - std::exp(-dt / response));
    }
};

// The wheel position (fraction of half the rotation, right positive) that
// steers the front wheels `steerDeg`, with full lock at `lockDeg`, through
// the current steering mapping (gain at this speed, inner deadzone).
inline double wheelForSteer(double steerDeg, double lockDeg, double gain, double innerDeadzone = 0.0, double softness = 0.0) {
    if (!(lockDeg > 1.0) || !(gain > 0.01)) return 0.0;
    const double s = softCenterInverse(std::clamp(std::fabs(steerDeg) / lockDeg, 0.0, 1.0), softness);
    if (!(std::fabs(steerDeg) > 0.0)) return 0.0;
    const double inner = std::clamp(innerDeadzone, 0.0, 0.5);
    const double f = (s * (1.0 - inner) + inner) / gain;
    return std::copysign(std::clamp(f, 0.0, 1.0), steerDeg);
}

// A hit that shoves the car's nose sideways makes its yaw rate jump: 0..1
// from that yaw acceleration (deg/s^2). Hard cornering stays well below
// 1,500; a solid side or corner hit gives several thousand.
inline double impactKick(double yawAccelDegS2) {
    return std::clamp((std::fabs(yawAccelDegS2) - 1500.0) / 4500.0, 0.0, 1.0);
}

// ---------------------------------------------------------------------------
// Nitro bar from the car's own physics (the game does not report nitro):
// nitro firing gives a sudden extra push. The bar drains only while it fires,
// snaps to empty when the push ends (learning how long a full bottle lasts),
// and reads empty when a press gives no push at all.
struct NitroModel {
    double level = 1.0;                  // 0..1
    double burnS = 5.0, refillS = 25.0;  // seconds for a full bottle to burn / refill
    double acc = 0.0;                    // forward acceleration, smoothed (m/s^2)
    double baseline = 0.0;               // acceleration before the press
    double firingAcc = 0.0;              // acceleration while it fires
    double sincePress = -1.0;            // seconds since the button went down; -1 up
    double lowFor = 0.0;                 // seconds the push has been gone
    double fireLevel = 1.0, fireTime = 0.0;
    bool firing = false;
    int event = 0;                       // set by a step: 1 fired, 2 ran out, 3 no push (empty)
    double learnedBurn = 0.0;            // set with event 2 when a full-enough bottle ran out
};

constexpr double kNitroJump = 1.5;       // m/s^2 more than before the press: it fires
constexpr double kNitroDrop = 1.5;       // m/s^2 less than while firing: it ran out

// One step of `dt` seconds: the button, throttle 0..1, forward acceleration
// (m/s^2), speed (m/s), and whether a gear change happened just now (a shift
// changes the acceleration too, so nothing is judged then).
inline void nitroStep(NitroModel& n, double dt, bool held, double throttle, double accel, double speed, bool shifting) {
    n.event = 0;
    if (!(dt > 0.0)) return;
    n.acc += (accel - n.acc) * (1.0 - std::exp(-dt / 0.12));
    if (!held) {
        n.firing = false;
        n.sincePress = -1.0;
        n.lowFor = 0.0;
        n.baseline += (n.acc - n.baseline) * (1.0 - std::exp(-dt / 0.4));
        n.level = std::min(1.0, n.level + dt / std::max(1.0, n.refillS));
        return;
    }
    n.sincePress = n.sincePress < 0.0 ? 0.0 : n.sincePress + dt;
    if (!n.firing) {
        if (n.sincePress <= 1.0 && throttle > 0.4 && n.acc - n.baseline >= kNitroJump) {
            n.firing = true;
            n.level = std::max(n.level, 0.15);   // it had nitro, whatever the bar said
            n.fireLevel = n.level;
            n.fireTime = 0.0;
            n.firingAcc = n.acc;
            n.lowFor = 0.0;
            n.event = 1;
        } else if (n.sincePress > 1.0 && throttle > 0.6 && speed > 5.0 && !shifting && n.level > 0.0) {
            n.level = 0.0;                        // full throttle, no push: empty
            n.event = 3;
        }
        return;
    }
    n.fireTime += dt;
    n.level = std::max(0.02, n.level - dt / std::max(1.0, n.burnS));   // still pushing: not empty yet
    if (n.acc > n.firingAcc) n.firingAcc = n.acc;
    else n.firingAcc += (n.acc - n.firingAcc) * (1.0 - std::exp(-dt / 1.5));
    const bool dropped = n.acc < n.firingAcc - kNitroDrop && throttle > 0.6 && !shifting;
    n.lowFor = dropped ? n.lowFor + dt : 0.0;
    // Ran out: the push has been gone for 0.6 s while you still hold the
    // button (a short dip, a bump or the speed climbing is not running out).
    // Only a long use (2 s or more from a well-filled bottle) teaches the
    // bottle size.
    if (n.lowFor >= 0.6) {
        const double used = n.fireTime - n.lowFor;
        n.learnedBurn = (n.fireLevel >= 0.7 && used >= 2.0) ? std::clamp(used / n.fireLevel, 2.0, 30.0) : 0.0;
        n.level = 0.0;
        n.firing = false;
        n.event = 2;
    }
}

// Final centering scale 0..1: the speed-based weight, of which `cornering`
// (0..1) only comes with cornering load, times grip.
inline double dynamicScale(double speedFactor, double load, double cornering, double grip) {
    cornering = std::clamp(cornering, 0.0, 1.0);
    return std::clamp(speedFactor * ((1.0 - cornering) + cornering * std::clamp(load, 0.0, 1.0)) * grip, 0.0, 1.0);
}

// ---------------------------------------------------------------------------
// Manual gearbox (the game's own gearbox, told which gear to hold).

// Engine speed after a shift: revs scale with the gear ratio.
inline double revsAfterShift(double engineRadS, double ratioEngaged, double ratioNew) {
    if (ratioEngaged == 0.0) return engineRadS;
    return engineRadS * std::fabs(ratioNew / ratioEngaged);
}

// A downshift that would take the engine past `limit` x its top speed is refused.
inline bool overRevs(double engineRadS, double ratioEngaged, double ratioNew, double topRadS, double limit) {
    if (!(topRadS > 0.0)) return false;
    return revsAfterShift(engineRadS, ratioEngaged, ratioNew) > topRadS * limit;
}

// The gear held after one shift step, kept between the first forward gear and
// the highest gear the game allows now (mission caps win).
inline int stepGear(int held, int dir, int firstForward, int highestAllowed) {
    const int hi = std::max(firstForward, highestAllowed);
    return std::clamp(held + (dir > 0 ? 1 : -1), firstForward, hi);
}

// The gear limits written for a held gear: both = held, so the brake only
// brakes. With `brakeReverses` (stock behavior) 1st keeps the game's own
// lowest gear (reverse), so holding the brake when stopped backs up.
inline void heldLimits(int held, int firstForward, int gameLowest, bool brakeReverses, int& lo, int& hi) {
    hi = held;
    lo = (brakeReverses && held == firstForward) ? gameLowest : held;
}

// Sequential shifting R <-> N <-> 1 <-> 2 ... `held` is a gear index;
// held == reverseIndex is R. Without a reverse gear (reverseIndex < 0),
// down from N stays N.
struct SeqState { int held; bool neutral; };
inline bool inReverse(const SeqState& s, int reverseIndex) { return !s.neutral && reverseIndex >= 0 && s.held == reverseIndex; }
inline SeqState seqShift(SeqState s, int dir, int firstForward, int highestAllowed, int reverseIndex = -1) {
    const bool rev = inReverse(s, reverseIndex);
    if (dir < 0) {
        if (rev) return s;
        if (s.neutral) return reverseIndex >= 0 ? SeqState{reverseIndex, false} : s;
        if (s.held <= firstForward) return {firstForward, true};
        return {stepGear(s.held, -1, firstForward, highestAllowed), false};
    }
    if (rev) return {firstForward, true};
    if (s.neutral) return {firstForward, false};
    return {stepGear(s.held, +1, firstForward, highestAllowed), false};
}

// Engine stall checks (all off unless the stall option is on).
// Clutch dumped: released from the bite point to nearly out in under 0.3 s,
// almost stopped, with little throttle.
inline bool clutchDumpStalls(double clutchDropMs, double speedMs, double throttle) {
    return clutchDropMs >= 0 && clutchDropMs < 300 && std::fabs(speedMs) < 1.5 && throttle < 0.25;
}
// Lugging: too slow for the gear (1st: stopped) with the clutch out and
// little throttle. gear: 1 = 1st.
inline bool lugStalls(int gear, double speedMs, double throttle) {
    if (gear < 1) return false;
    const double minKmh = gear == 1 ? 2.0 : 6.0 * (gear - 1);
    return std::fabs(speedMs) * 3.6 < minKmh && throttle < 0.15;
}

// Stopped with the brake held and no throttle: drop to 1st so the game backs
// up as stock (it only reverses from 1st).
inline bool dropToFirstForReverse(double speedMs, double brake, double throttle) {
    return std::fabs(speedMs) < 0.8 && brake > 0.3 && throttle < 0.05;
}

// Finding the player's gearbox by its throttle: evidence for one sample.
// `pad` is the throttle we send (0..1), `game` the throttle the gearbox got.
// Returns +2 strong agreement, +1 weak, 0 nothing to learn, -3 disagreement.
inline int throttleEvidence(double pad, double game, bool gameHoldsThrottle) {
    const bool partial = pad > 0.15 && pad < 0.85;
    const bool agree = std::fabs(pad - game) < 0.12;
    if (partial) return agree ? 2 : (gameHoldsThrottle ? 0 : -3);
    if (agree) return 1;
    return gameHoldsThrottle ? 0 : -1;
}

}  // namespace wb
