#include <cmath>
// Host-side unit tests for WheelMapping.h. Build: g++ -std=c++17 -I.. test_mapping.cpp
#include "WheelMapping.h"
#include <cstdio>
#include <cstdlib>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

int main() {
    using namespace wb;
    {
        CHECK(clutchDrive(.8, .8, .5, .3) == .8); // free rev
        CHECK(clutchDrive(.8, .4, .5, 0) == .8);
        CHECK(std::fabs(clutchDrive(.8, .35, .5, .3) - .4) < 1e-8);
        CHECK(clutchDrive(0, .25, .5, .3) == 0);
        for (double bite : {.05, .50, .95}) {
            double previous = 0;
            for (int i = 100; i >= 0; --i) {
                const double c = clutchCoupling(i / 100., bite, .30);
                CHECK(c >= previous && c <= 1);
                previous = c;
            }
            CHECK(previous == 1);
        }
        for (int fps : {30, 60, 120}) {
            DriftFeedback left, right, spin, slow;
            const double dt = 1. / fps;
            for (int i = 0; i < fps; ++i) {
                left.step(-5, 15, .8, dt);
                right.step(5, 15, -.8, dt);
                spin.step(30, 7, -1, dt);
                slow.step(3, 2.5, -.2, dt);
            }
            CHECK(left.amount > .99 && left.target < -14);
            CHECK(std::fabs(left.target + right.target) < 1e-8);
            CHECK(left.amount == right.amount && spin.amount == 0 && slow.amount < .05);
            for (int i = 0; i < fps / 5; ++i) {
                left.step(5, 15, -.8, dt);
                right.step(0, 15, 0, dt);
            }
            CHECK(left.target > 10 && right.amount < .05 && right.target < .2);
            left.step(5, -5, 0, dt);
            CHECK(left.target == 0 && left.amount == 0);
        }
    }
    SteeringConfig s;
    CHECK(steeringToStick(32768, s) == 0);
    {   // High-speed boost: base gain at rest, full boost at and above boostFullKmh.
        SteeringConfig b; b.gain = 1.2; b.speedBoost = 0.5; b.boostFullKmh = 100;
        CHECK(std::fabs(steeringGainAtSpeed(b, 0) - 1.2) < 1e-9);
        CHECK(std::fabs(steeringGainAtSpeed(b, 100) - 1.8) < 1e-9);
        CHECK(std::fabs(steeringGainAtSpeed(b, 200) - 1.8) < 1e-9);
        CHECK(steeringGainAtSpeed(b, 30) > 1.2 && steeringGainAtSpeed(b, 30) < steeringGainAtSpeed(b, 60));
        b.speedBoost = 0; CHECK(std::fabs(steeringGainAtSpeed(b, 150) - 1.2) < 1e-9);
    }
    CHECK(steeringToStick(0, s) == -32767);
    CHECK(steeringToStick(65535, s) == 32767);
    CHECK(steeringToStick(-500, s) == -32767);   // out of range clamps
    CHECK(steeringToStick(99999, s) == 32767);
    s.invert = true;
    CHECK(steeringToStick(0, s) == 32767);
    s = {}; s.gain = 2.0;
    CHECK(steeringToStick(32768 + 16384, s) > 32700);  // half rotation -> full lock
    s = {}; s.deadzoneComp = 0.2;
    CHECK(steeringToStick(32768, s) == 0);              // center stays zero
    CHECK(steeringToStick(32769, s) > 0 && steeringToStick(32769, s) < 2000);   // no step at the middle (0.9)
    CHECK(steeringToStick(32768 + 132, s) >= 6553);     // past the game's dead zone within 0.4% of the travel
    for (long r = 32768; r < 32768 + 400; ++r)          // and smoothly: no jump between neighbours
        CHECK(steeringToStick(r + 1, s) - steeringToStick(r, s) < 200);
    s = {}; s.innerDeadzone = 0.05;
    CHECK(steeringToStick(32768 + 1000, s) == 0);
    {   // Softer around center: half the slope there, the same full lock, still no step or dead zone.
        SteeringConfig a, b; a.deadzoneComp = b.deadzoneComp = 0.24; b.centerSoftness = 0.5;
        const auto past = [](long raw, const SteeringConfig& c) { return steeringToStick(raw, c) / 32767.0 - 0.24; };
        CHECK(std::fabs(past(32768 + 1500, b) / past(32768 + 1500, a) - 0.5) < 0.01);
        CHECK(steeringToStick(65535, b) == 32767 && steeringToStick(0, b) == -32767 && steeringToStick(32768, b) == 0);
        CHECK(steeringToStick(32768 + 140, b) >= 7864);     // still past the game's dead zone at once
        for (long r = 32768; r < 65535; r += 7) CHECK(steeringToStick(r + 7, b) >= steeringToStick(r, b));
        for (double y : {0.0, 0.1, 0.5, 0.9, 1.0}) CHECK(std::fabs(softCenter(softCenterInverse(y, 0.6), 0.6) - y) < 1e-6);
        CHECK(std::fabs(wheelForSteer(softCenter(0.5, 0.6) * 40.0, 40.0, 1.0, 0.0, 0.6) - 0.5) < 1e-6);
        CHECK(wheelForSteer(0.0, 40.0, 1.0, 0.0, 0.6) == 0.0);
    }

    long rest = -1, full = -1;
    CHECK(resolveAutoCalibration(0, rest, full) && rest == 0 && full == 65535);
    CHECK(resolveAutoCalibration(65535, rest, full) && rest == 65535 && full == 0);
    CHECK(!resolveAutoCalibration(32768, rest, full));  // half-pressed: rejected

    CHECK(pedalPressure(0, 0, 65535, 0.03) == 0.0);
    CHECK(pedalPressure(65535, 0, 65535, 0.03) == 1.0);
    CHECK(pedalPressure(65535, 65535, 0, 0.03) == 0.0);  // inverted pedal at rest
    CHECK(pedalPressure(0, 65535, 0, 0.03) == 1.0);      // inverted pedal fully pressed
    CHECK(pedalPressure(1000, 0, 65535, 0.03) == 0.0);   // inside deadzone
    CHECK(pedalPressure(100, 100, 100, 0.0) == 0.0);     // degenerate calibration

    CHECK(pressureToTrigger(0.0) == -32768);
    CHECK(pressureToTrigger(1.0) == 32767);
    CHECK(pressureToTrigger(5.0) == 32767);

    CHECK(centeringFactor(0.0, 25.0, 0.25) == 0.25);
    CHECK(centeringFactor(25.0, 25.0, 0.25) == 1.0);
    CHECK(centeringFactor(100.0, 25.0, 0.25) == 1.0);
    CHECK(std::fabs(centeringFactor(12.5, 25.0, 0.0) - 0.5) < 1e-9);
    CHECK(centeringFactor(-25.0, 25.0, 0.25) == 1.0);       // reversing counts too
    CHECK(centeringFactor(10.0, 0.0, 0.25) == 1.0);         // degenerate config
    CHECK(ffbMagnitude(40.0, 1.0) == 4000);
    CHECK(ffbMagnitude(150.0, 1.0) == 10000);               // clamped
    CHECK(ffbMagnitude(50.0, -1.0) == 0);
    CHECK(rumbleStrength(0, 0) == 0.0);
    CHECK(rumbleStrength(65535, 100) == 1.0);

    // 900 deg wheel: raw 32768 + 32767*(45/450) is 45 deg right of center.
    const long right45 = 32768 + 3277, left45 = 32768 - 3277;
    CHECK(centeringForce(32768, 900, 45) == 0.0);
    CHECK(centeringForce(right45, 900, 45) < -0.99);          // full force, back to the left
    CHECK(centeringForce(left45, 900, 45) > 0.99);            // full force, back to the right
    CHECK(centeringForce(65535, 900, 45) == -1.0);            // saturates
    CHECK(centeringForce(32768 + 328, 900, 45) < -0.05);      // 4.5 deg: ~6.4 %, gentle near center
    CHECK(centeringForce(32768 + 328, 900, 45) > -0.08);
    CHECK(std::fabs(centeringForce(32768 + 1638, 900, 45) + 0.5) < 0.01); // half way: half force
    CHECK(centeringForce(40000, 900, 0) == 0.0);              // degenerate config

    // The spring center always sits on the center side of the wheel.
    CHECK(springOffset(32768, 0.0, 0.5) == 0);
    {
        const long raw = 32768 + 3277;                        // 45 deg right
        const double dir = centeringForce(raw, 900, 45);      // -1: back to the left
        const long off = springOffset(raw, dir, 0.3);
        const long pos = static_cast<long>(std::lround(3277 / 32767.0 * 10000.0));
        CHECK(off < pos);                                     // pulls left
        CHECK(std::labs((pos - off) - 3000) <= 2);            // 30 % of full force
    }
    {
        const long raw = 32768 - 3277;                        // 45 deg left
        const long off = springOffset(raw, centeringForce(raw, 900, 45), 0.3);
        CHECK(off > -1000);                                   // pulls right
    }
    CHECK(springOffset(0, 1.0, 1.0) == 0);                    // full left lock, full pull -> axis center
    CHECK(springOffset(65535, -0.5, 1.0) == 5000);            // clamped inside the axis

    CHECK(std::fabs(headingDegrees(1.)-57.295779513)<1e-8);
    CHECK(std::fabs(headingDelta(headingDegrees(6.27),headingDegrees(.02))-1.90137864)<1e-5);
    CHECK(std::fabs(headingDelta(headingDegrees(.02),headingDegrees(6.27))+1.90137864)<1e-5);
    CHECK(std::fabs(headingDelta(headingDegrees(3.13),headingDegrees(-3.13))-1.32842025)<1e-5);
    CHECK(headingDelta(350, 10) == 20.0);
    CHECK(headingDelta(10, 350) == -20.0);
    CHECK(corneringLoad(0, 30) == 0.0);
    CHECK(std::fabs(corneringLoad(15.28, 30) - 1.0) < 0.01);   // 8 m/s^2 at 108 km/h
    CHECK(corneringLoad(100, 30) == 1.0);
    CHECK(slipAngleDeg(1, 1) == 0.0);                          // too slow
    CHECK(std::fabs(slipAngleDeg(5, 28.36) - 10.0) < 0.05);
    CHECK(gripFactor(3, 0.7) == 1.0);
    CHECK(std::fabs(gripFactor(16, 0.7) - 0.3) < 1e-9);
    CHECK(std::fabs(dynamicScale(1.0, 0.0, 0.5, 1.0) - 0.5) < 1e-9);   // straight: half weight
    CHECK(std::fabs(dynamicScale(1.0, 1.0, 0.5, 1.0) - 1.0) < 1e-9);   // hard corner: full
    CHECK(std::fabs(dynamicScale(1.0, 1.0, 0.5, 0.3) - 0.3) < 1e-9);   // sliding: light

    CHECK(std::fabs(rumbleStrength(16384, 0) - 0.5) < 0.01);  // a quarter of the motor feels like half
    CHECK(roadRoughness(0.0) == 0.0);
    CHECK(roadRoughness(0.35) == 1.0);
    CHECK(std::fabs(roadRoughness(-0.175) - 0.5) < 1e-9);

    {
        // Softer spring: same pull, center point twice as far.
        const long raw = 32768 + 3277;
        const long pos = static_cast<long>(std::lround(3277 / 32767.0 * 10000.0));
        const long off = springOffset(raw, -1.0, 0.2, 0.5);
        CHECK(std::labs((pos - off) - 4000) <= 2);
    }

    // Gearbox: 7 indices, reverse 0, first 1, top 6.
    CHECK(stepGear(1, +1, 1, 6) == 2);
    CHECK(stepGear(6, +1, 1, 6) == 6);                        // top stays top
    CHECK(stepGear(1, -1, 1, 6) == 1);                        // no shifting into reverse
    CHECK(stepGear(3, +1, 1, 3) == 3);                        // mission cap at 3rd wins
    CHECK(std::fabs(revsAfterShift(400, 1.0, 1.5) - 600) < 1e-9);
    CHECK(overRevs(500, 1.0, 1.5, 628.3, 1.15));              // 750 > 722: refused
    CHECK(!overRevs(400, 1.0, 1.5, 628.3, 1.15));             // 600: fine
    CHECK(!overRevs(400, 1.0, 1.5, 0.0, 1.15));               // unknown top: allowed
    { int lo, hi; heldLimits(1, 1, 0, true, lo, hi); CHECK(lo == 0 && hi == 1); }   // stock: brake reverses
    { int lo, hi; heldLimits(1, 1, 0, false, lo, hi); CHECK(lo == 1 && hi == 1); }  // brake only brakes
    { int lo, hi; heldLimits(4, 1, 0, true, lo, hi); CHECK(lo == 4 && hi == 4); }
    { int lo, hi; heldLimits(0, 1, 0, false, lo, hi); CHECK(lo == 0 && hi == 0); }  // R
    { auto st = seqShift({1, true}, -1, 1, 6, 0); CHECK(!st.neutral && st.held == 0); }  // N -> R
    { auto st = seqShift({0, false}, -1, 1, 6, 0); CHECK(!st.neutral && st.held == 0); } // R stays R
    { auto st = seqShift({0, false}, +1, 1, 6, 0); CHECK(st.neutral); }                  // R -> N
    { auto st = seqShift({1, true}, -1, 1, 6, -1); CHECK(st.neutral); }                  // no reverse gear
    CHECK(clutchDumpStalls(120, 0.2, 0.0));
    CHECK(!clutchDumpStalls(800, 0.2, 0.0));     // eased out
    CHECK(!clutchDumpStalls(120, 0.2, 0.5));     // enough throttle
    CHECK(lugStalls(3, 2.0, 0.0));               // 3rd at 7 km/h
    CHECK(!lugStalls(3, 5.0, 0.0));              // 3rd at 18 km/h
    CHECK(lugStalls(1, 0.1, 0.0));               // stopped in 1st, clutch out
    CHECK(!lugStalls(1, 0.1, 0.4));
    CHECK(throttleEvidence(0.5, 0.48, false) == 2);
    CHECK(throttleEvidence(0.5, 0.0, false) == -3);
    CHECK(throttleEvidence(0.5, 0.0, true) == 0);             // game cut the throttle (shift)
    CHECK(throttleEvidence(0.0, 0.0, false) == 1);
    CHECK(throttleEvidence(1.0, 0.2, false) == -1);

    { auto st = seqShift({1, false}, -1, 1, 6); CHECK(st.neutral && st.held == 1); }     // 1st -> N
    { auto st = seqShift({1, true}, -1, 1, 6); CHECK(st.neutral); }                      // N stays N going down
    { auto st = seqShift({1, true}, +1, 1, 6); CHECK(!st.neutral && st.held == 1); }     // N -> 1st
    { auto st = seqShift({3, false}, +1, 1, 6); CHECK(!st.neutral && st.held == 4); }
    { auto st = seqShift({3, false}, -1, 1, 6); CHECK(!st.neutral && st.held == 2); }
    CHECK(dropToFirstForReverse(0.2, 0.8, 0.0));
    CHECK(!dropToFirstForReverse(5.0, 0.8, 0.0));    // still rolling
    CHECK(!dropToFirstForReverse(0.2, 0.8, 0.3));    // throttle on

    {   // Tyre limit: weight peaks before the limit, then drops off.
        CHECK(alignLoad(0.0, 1.0, 0.4) == 0.0);
        CHECK(std::fabs(alignLoad(0.4, 1.0, 0.4) - 0.5) < 1e-9);
        CHECK(std::fabs(alignLoad(0.8, 1.0, 0.4) - 1.0) < 1e-9);
        CHECK(alignLoad(1.05, 1.0, 0.4) < 1.0 && alignLoad(1.05, 1.0, 0.4) > alignLoad(1.3, 1.0, 0.4));
        CHECK(std::fabs(alignLoad(1.3, 1.0, 0.4) - 0.6) < 1e-9);
        CHECK(std::fabs(alignLoad(2.0, 1.0, 0.0) - 1.0) < 1e-9);      // no drop-off: stays full
        CHECK(std::fabs(alignLoad(-0.8, 1.0, 0.4) - 1.0) < 1e-9);     // either direction
    }
    {   // AWD: throttle in a slide takes back part of the lightness.
        CHECK(std::fabs(awdGripFactor(16, 0.7, 0.0, 1.0) - 0.3) < 1e-9);
        CHECK(std::fabs(awdGripFactor(16, 0.7, 1.0, 0.0) - 0.3) < 1e-9);   // off throttle: none
        CHECK(std::fabs(awdGripFactor(16, 0.7, 0.5, 1.0) - 0.65) < 1e-9);
        CHECK(std::fabs(awdGripFactor(3, 0.7, 0.5, 1.0) - 1.0) < 1e-9);    // not sliding
    }
    {   // Engine: off is silent, idle shakes, the limiter bounces, an I6 is smoother than a V8.
        CHECK(engineBuzz(0, 0, 6, 0, true).magnitude == 0.0);
        CHECK(engineBuzz(3000, 0.4, 6, 0.5, false).magnitude == 0.0);
        const EngineBuzz idle = engineBuzz(900, 0.12, 6, 0.0, true);
        CHECK(idle.magnitude > 0.0 && std::fabs(idle.hz - 45.0) < 1e-9);
        CHECK(engineBuzz(7000, 0.9, 6, 1.0, true).hz == 90.0);
        CHECK(engineBuzz(8000, 0.99, 6, 1.0, true).hz == 15.0);
        CHECK(engineBuzz(4000, 0.5, 6, 0.5, true).magnitude < engineBuzz(4000, 0.5, 8, 0.5, true).magnitude);
        CHECK(engineBuzz(4000, 0.5, 4, 1.0, true).magnitude > engineBuzz(4000, 0.5, 4, 0.0, true).magnitude);
        CHECK(engineBuzz(9000, 1.1, 2, 1.0, true).magnitude <= 1.0);
    }
    {   // Landings, bumps, surfaces.
        CHECK(landingJolt(5.0, 0.1) == 0.0);
        CHECK(std::fabs(landingJolt(1.0, 0.3) - 0.15) < 1e-9);
        CHECK(std::fabs(landingJolt(1.0, 0.8) - 0.35) < 1e-9);
        CHECK(std::fabs(landingJolt(-8.0, 1.0) - 1.0) < 1e-9);
        CHECK(bumpJolt(30.0) == 0.0);
        CHECK(std::fabs(bumpJolt(150.0) - 1.0) < 1e-9);
        CHECK(bumpJolt(-100.0) > 0.4);
        CHECK(surfaceHz(0.1) == 45.0 && surfaceHz(1.0) == 18.0 && surfaceHz(0.5) < 45.0);
    }

    {   // Counter-steer target: straight is centre; a left-hand drift (rotating left,
        // travelling right of the nose) asks for right lock; a right-hand drift for left.
        CHECK(counterSteerDeg(0.0, 20.0, 0.0) == 0.0);
        const double leftDrift = counterSteerDeg(7.5, 13.0, -0.6, 1.2);
        CHECK(leftDrift > 20.0 && leftDrift < 35.0);
        CHECK(counterSteerDeg(-7.5, 13.0, 0.6, 1.2) < -20.0);
        CHECK(counterSteerDeg(0.0, 20.0, 0.3, 1.2) > 0.5 && counterSteerDeg(0.0, 20.0, 0.3, 1.2) < 2.0);  // clean right turn: a little right
        CHECK(counterSteerDeg(5.0, -10.0, 0.0) == 0.0);   // reversing: none
        CHECK(counterSteerDeg(0.5, 1.0, 0.0) == 0.0);     // crawling: none
        CHECK(slideAmount(5.0) == 0.0 && slideAmount(16.0) == 1.0 && std::fabs(slideAmount(11.0) - 0.5) < 1e-9);
        CHECK(slideAmount(-30.0) == 1.0);
        CHECK(std::fabs(wheelForSteer(20.0, 40.0, 2.0) - 0.25) < 1e-9);
        CHECK(std::fabs(wheelForSteer(-20.0, 40.0, 2.0) + 0.25) < 1e-9);
        CHECK(wheelForSteer(40.0, 40.0, 0.5) == 1.0);                         // never past the wheel's end
        CHECK(std::fabs(wheelForSteer(20.0, 40.0, 1.0, 0.1) - 0.55) < 1e-9);  // inner deadzone
        CHECK(wheelForSteer(0.0, 40.0, 1.0, 0.1) == 0.0);
        CHECK(wheelForSteer(80.0, 40.0, 1.0) == 1.0);
    }

    CHECK(impactKick(800.0) == 0.0);                       // hard cornering: no kick
    CHECK(std::fabs(impactKick(3750.0) - 0.5) < 1e-9);
    CHECK(impactKick(-9000.0) == 1.0);                     // either direction

    {   // Nitro bar from physics.
        NitroModel n;
        const double dt = 0.02;
        auto run = [&](double secs, bool held, double thr, double acc, double spd, bool shift = false) {
            int ev = 0;
            for (double t = 0; t < secs; t += dt) { nitroStep(n, dt, held, thr, acc, spd, shift); if (n.event) ev = n.event; }
            return ev;
        };
        run(2.0, false, 1.0, 2.0, 20.0);                 // cruising, 2 m/s2
        CHECK(n.level == 1.0);
        CHECK(run(0.6, true, 1.0, 6.0, 22.0) == 1);       // press: +4 m/s2, it fires
        CHECK(n.firing && n.level < 1.0);
        run(3.4, true, 1.0, 6.0, 30.0);                  // 4 s of push in all
        CHECK(n.firing && n.level > 0.0);
        CHECK(run(0.3, true, 1.0, 2.0, 35.0) == 0);       // a short dip is not running out
        CHECK(run(0.8, true, 1.0, 2.0, 35.0) == 2);       // push gone for good: ran out
        CHECK(n.level == 0.0 && !n.firing);
        CHECK(n.learnedBurn > 3.5 && n.learnedBurn < 4.8);   // about 4 s for a full bottle
        run(1.0, false, 1.0, 2.0, 35.0);                 // released: refills slowly
        CHECK(n.level > 0.0 && n.level < 0.1);
        NitroModel e;  e.level = 0.6;                    // a press that gives no push: empty
        for (double t = 0; t < 1.0; t += dt) nitroStep(e, dt, false, 1.0, 2.0, 20.0, false);
        int ev = 0;
        for (double t = 0; t < 1.5; t += dt) { nitroStep(e, dt, true, 1.0, 2.0, 20.0, false); if (e.event) ev = e.event; }
        CHECK(ev == 3 && e.level == 0.0);
        NitroModel p;  p.level = 0.8;                    // held while parked: no drain, no verdict
        for (double t = 0; t < 3.0; t += dt) nitroStep(p, dt, true, 0.0, 0.0, 0.0, false);
        CHECK(p.level == 0.8 && !p.firing);
        NitroModel s;                                    // a gear change while firing is not "ran out"
        for (double t = 0; t < 1.0; t += dt) nitroStep(s, dt, false, 1.0, 2.0, 20.0, false);
        for (double t = 0; t < 1.0; t += dt) nitroStep(s, dt, true, 1.0, 6.0, 22.0, false);
        for (double t = 0; t < 0.5; t += dt) nitroStep(s, dt, true, 1.0, 1.0, 25.0, true);
        CHECK(s.firing);
        NitroModel q;                                    // a 1 s press teaches nothing
        for (double t = 0; t < 1.0; t += dt) nitroStep(q, dt, false, 1.0, 2.0, 20.0, false);
        for (double t = 0; t < 1.0; t += dt) nitroStep(q, dt, true, 1.0, 6.0, 22.0, false);
        int qe = 0;
        for (double t = 0; t < 1.0; t += dt) { nitroStep(q, dt, true, 1.0, 2.0, 25.0, false); if (q.event) qe = q.event; }
        CHECK(qe == 2 && q.learnedBurn == 0.0);
    }

    if (failures == 0) std::puts("all mapping tests passed");
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
