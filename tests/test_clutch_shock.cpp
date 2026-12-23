#include "ClutchShock.h"
#include <cassert>
#include <cstdio>

using namespace wb::shock;

// Clutch down, then up over `ms`, ticking every 4 ms. Returns the shock.
static double release(int gear, double throttle, int ms, bool switchMode = false) {
    Detector d;
    uint64_t t = 1000;
    for (int i = 0; i < 20; ++i, t += 4) d.step(t, 0.0, gear, throttle, switchMode);
    double shock = 0;
    for (int i = 0; i <= ms; i += 4, t += 4) {
        const double c = 0.15 + 0.85 * (ms ? static_cast<double>(i) / ms : 1.0);
        shock = std::max(shock, d.step(t, c, gear, throttle, switchMode));
    }
    for (int i = 0; i < 5; ++i, t += 4) shock = std::max(shock, d.step(t, 1.0, gear, throttle, switchMode));
    return shock;
}

int main() {
    // A dump into first with throttle: a big shock. A slow release: none.
    assert(release(1, 0.8, 40) > 0.75);
    assert(release(1, 0.8, 500) == 0.0);
    // Rougher is bigger; more throttle is bigger; higher gears snatch less.
    assert(release(2, 0.5, 100) > release(2, 0.5, 250));
    assert(release(2, 0.9, 120) > release(2, 0.1, 120));
    assert(release(1, 0.5, 120) > release(4, 0.5, 120));
    // Neutral and a switch-style clutch never shock.
    assert(release(-1, 0.8, 40) == 0.0);
    assert(release(1, 0.8, 40, true) == 0.0);
    // Clutch never pressed: nothing.
    {
        Detector d;
        double s = 0;
        for (uint64_t t = 0; t < 500; t += 4) s = std::max(s, d.step(t, 1.0, 2, 1.0, false));
        assert(s == 0.0);
    }
    // The lurch swings and dies away; nothing after 0.6 s.
    assert(lurch(1.0, 0.04) > 0.5 && lurch(1.0, 0.12) < 0.0 && lurch(1.0, 0.7) == 0.0 && lurch(0.0, 0.04) == 0.0);
    // Judder cuts the throttle in pulses, only for 0.3 s.
    assert(judder(1.0, 0.01) < 0.3 && judder(1.0, 0.06) == 1.0 && judder(1.0, 0.5) == 1.0);
    std::puts("clutch shock: all tests passed");
    return 0;
}
