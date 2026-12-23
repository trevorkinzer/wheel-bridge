#include "CabinWheel.h"
#include <cassert>
#include <cstdio>
using namespace wb::cabin;
static bool near(double a, double b, double e = 1e-6) { return std::fabs(a - b) < e; }
static void stickSpots() {
    using namespace wb::cabin;
    auto at = [](int g, int n, double c, double r) { const auto s = stickSpot(g, n); return std::fabs(s.col - c) < 1e-9 && std::fabs(s.row - r) < 1e-9; };
    assert(at(-1, 6, 0, 0));                         // neutral: the middle
    assert(at(1, 6, -1, 1) && at(2, 6, -1, -1));    // 1 forward-left, 2 back-left
    assert(at(3, 6, 0, 1) && at(4, 6, 0, -1));
    assert(at(5, 6, 1, 1) && at(6, 6, 1, -1));
    assert(at(7, 7, 2, 1));
    assert(at(0, 5, 1, -1) && at(0, 6, 1.5, -1));   // reverse: right and back
}
static void idleAnimation() {
    using namespace wb::cabin;
    Learner l;
    for (int i = 0; i < 25; ++i) l.observe({}, 0.0, true);       // rest: identity
    assert(l.haveRest);
    const Quat nudged = axisAngle(0, 0, 1, 10 * 3.14159265358979 / 180);
    for (int i = 0; i < 50; ++i) l.observe(nudged, 0.0, true);   // the game's idle nudge
    assert(std::fabs(l.rest.w - 1.0) < 1e-9);                     // the rest stays put
}
int main() {
    stickSpots();
    idleAnimation();
    // A rest pose tilted like a steering column; the game turns the wheel
    // about the bone's own y axis, the other way to our steering sign.
    const Quat rest = normalized(axisAngle(1, 0, 0, 0.4));
    Learner l;
    for (int i = 0; i < 25; ++i) l.observe(rest, 0.0, true);
    assert(l.haveRest && !l.haveAxis);
    // The real wheel at +0.5; the game shows its wheel turned -60 deg about y.
    l.observe(mul(rest, axisAngle(0, 1, 0, -60 * 3.14159265358979 / 180)), 0.5, false);
    assert(l.ready());
    assert(near(l.ax, 0) && near(l.ay, -1) && near(l.az, 0));
    // 450 degrees of real wheel: rest turned 450 deg the learned way.
    const Quat want = mul(rest, axisAngle(0, -1, 0, 450 * 3.14159265358979 / 180));
    const Quat got = l.pose(450);
    assert(near(std::fabs(got.x * want.x + got.y * want.y + got.z * want.z + got.w * want.w), 1, 1e-9));
    // Small turns don't teach the axis; a fresh learner waits for the rest.
    Learner m;
    m.observe(rest, 0.5, false);
    assert(!m.haveRest && !m.haveAxis);
    for (int i = 0; i < 25; ++i) m.observe(rest, 0.0, true);
    m.observe(mul(rest, axisAngle(0, 1, 0, 0.03)), 0.5, false);
    assert(!m.haveAxis);
    std::puts("cabin wheel: all tests passed");
}
