#include "HillPhysics.h"
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace wb::hill;
int main() {
    // 10% uphill, clutch in, stopped: rolls back, about 0.8 m/s^2.
    Roll r;
    double v = 0;
    for (int i = 0; i < 30; ++i) { double o = r.step(true, 0.10, v, 1 / 30.0); assert(!std::isnan(o)); v = o; }
    assert(v < -0.7 && v > -1.0);
    // Downhill (nose down): rolls forward.
    Roll d; v = 0;
    for (int i = 0; i < 30; ++i) v = d.step(true, -0.10, v, 1 / 30.0);
    assert(v > 0.7);
    // Gentle slope: stays put.
    Roll g; assert(std::isnan(g.step(true, 0.015, 0, 1 / 30.0)));
    // Brake or clutch out: let go.
    assert(std::isnan(r.step(false, 0.10, v, 1 / 30.0)) && !r.active);
    // A wall: measured speed jumps to 0 while rolling -> release, cool down.
    Roll w; v = 0;
    for (int i = 0; i < 60; ++i) v = w.step(true, 0.15, v, 1 / 30.0);
    assert(std::isnan(w.step(true, 0.15, 0.0, 1 / 30.0)) && w.cooldown > 0);
    assert(std::isnan(w.step(true, 0.15, 0.0, 1 / 30.0)));
    // Already moving fast: not ours.
    Roll f; assert(std::isnan(f.step(true, 0.10, 5.0, 1 / 30.0)));
    // Rolling past 8 m/s: let the game carry it.
    Roll s; v = 0; double out = 0;
    for (int i = 0; i < 600 && !std::isnan(out); ++i) { out = s.step(true, 0.30, v, 1 / 30.0); if (!std::isnan(out)) v = out; }
    assert(std::isnan(out) && std::fabs(v) > 7.5);

    // Labour: flat road and 1st on a mild hill barely change; 2nd and 3rd on 10% bog.
    assert(labour(1, 0.0, 1.0, 0, 1.0, 1.0) == 1.0);
    const double l1 = labour(1, 0.10, 1.0, 0, 1.0, 1.0), l2 = labour(2, 0.10, 1.0, 0, 1.0, 1.0), l3 = labour(3, 0.10, 1.0, 0, 1.0, 1.0);
    assert(l1 > 0.85 && l2 < l1 && l3 < l2 && l3 <= 0.45);
    // A slipping clutch helps; speed fades it out; downhill and clutch in don't touch it.
    assert(labour(2, 0.10, 0.5, 0, 1.0, 1.0) > l2);
    assert(labour(2, 0.10, 1.0, 30, 1.0, 1.0) == 1.0);
    assert(labour(2, -0.10, 1.0, 0, 1.0, 1.0) == 1.0);
    assert(labour(2, 0.10, 0.1, 0, 1.0, 1.0) == 1.0);
    // Reverse uphill = nose down while backing up the slope.
    assert(labour(0, -0.10, 1.0, 0, 1.0, 1.0) < 1.0);
    // Heavier car, harder; Hill load 0 = off.
    assert(labour(2, 0.10, 1.0, 0, 1.4, 1.0) < l2);
    assert(labour(2, 0.10, 1.0, 0, 1.0, 0.0) == 1.0);
    std::printf("hill: all tests passed (1st %.2f, 2nd %.2f, 3rd %.2f on 10%%)\n", l1, l2, l3);
}
