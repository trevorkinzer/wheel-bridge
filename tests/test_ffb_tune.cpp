#include "FfbTune.h"
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace wb::tune;
int main() {
    assert(detect("MOZA R5 Base", 0x346E) == Base::Direct);
    assert(detect("Simucube 2 Pro",0x16D0)==Base::Direct);
    assert(detect("OpenFFBoard",0x1209)==Base::Direct);
    assert(detect("PXN V12",0x11FF)==Base::Direct);
    assert(detect("Lite Star GT987",0x11FF)==Base::Gear);
    assert(detect("Logitech G HUB G923 Racing Wheel for PlayStation and PC", 0x046D) == Base::Gear);
    assert(detect("Logitech G PRO Racing Wheel", 0x046D) == Base::Direct);
    assert(detect("Thrustmaster T300RS Racing wheel", 0x044F) == Base::Belt);
    assert(detect("FANATEC CSL DD", 0x0EB7) == Base::Direct);
    assert(detect("FANATEC CSL Elite Wheel Base", 0x0EB7) == Base::Belt);
    assert(detect("PXN V99", 0x11FF) == Base::Gear);
    assert(detect("Simagic Alpha Mini", 0x0483) == Base::Direct);

    // Minimum force: no step at zero, small forces lifted, big ones unchanged-ish.
    assert(minForce(0.0, 0.08) == 0.0);
    assert(std::fabs(minForce(0.0001, 0.08)) < 0.001);
    assert(minForce(0.02, 0.08) > 0.09 && minForce(0.02, 0.08) < 0.11);
    assert(minForce(-0.02, 0.08) < -0.09);
    assert(std::fabs(minForce(1.0, 0.08) - 1.0) < 1e-9);
    assert(minForce(0.5, 0.0) == 0.5);
    double prev = 0;   // monotonic
    for (int i = 1; i <= 1000; ++i) { const double v = minForce(i / 1000.0, 0.08); assert(v >= prev); prev = v; }

    // Tuner: clipping all the time (peaks at 1.2) -> level down, strength up.
    Tuner t; t.start();
    for (int i = 0; i < 2000; ++i) t.add(0.6 + 0.6 * ((i % 10) / 9.0), i % 10 >= 7, 0.03, true);
    assert(t.ready());
    auto r = t.result(100, 60);
    assert(r.p95 > 1.1 && r.level < 70 && r.level >= 60 && r.strength > 85 && !r.capped);
    // Weak signal (peaks at 0.3) -> level up, strength down.
    Tuner w; w.start();
    for (int i = 0; i < 2000; ++i) w.add(0.3 * ((i % 10) / 9.0), false, 0.03, true);
    auto q = w.result(100, 80);
    assert(q.level >= 150 && q.strength < 60);
    // Already at full strength: capped.
    auto c = t.result(100, 90);
    assert(c.capped && c.strength == 100);
    // Parked or paused: no samples, not ready.
    Tuner p; p.start();
    for (int i = 0; i < 3000; ++i) p.add(0.5, false, 0.03, false);
    assert(!p.ready() && p.n == 0);
    std::puts("ffb tune: all tests passed");
}
