#include "DriverInput.h"
#include "ForceTiming.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

#define CHECK(x) do { if (!(x)) { std::printf("Failed line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static void testShifter() {
    wb::HPattern stick;
    int gears[8] = {17, 11, 12, 13, 14, 15, 16, -1};
    uint64_t accessories[3]{};
    bool online[3]{};
    auto read = [&](uint64_t t, uint64_t bits = 0, bool paddle = false) {
        return stick.sample(t, gears, bits, accessories, online, paddle);
    };
    CHECK(read(0) == -1);
    // Issue #5, wheel-base buttons 11–17. Repeat with an unrelated
    // handbrake present, and exercise direct shifts through a short gap.
    for (int i = 0; i < 21; ++i) {
        online[2] = i % 2 != 0;
        const uint64_t t = 100 + i * 200;
        CHECK(read(t, 1ull << 11) == 1);
        CHECK(read(t + 22) == 1);
        CHECK(read(t + 30, 1ull << 12) == 2);
        CHECK(read(t + 89) == 2);
        CHECK(read(t + 90) == -1);
        CHECK(read(t + 100, 1ull << 17) == 0);
        CHECK(read(t + 160) == -1);
    }
    {   // a longer hold: 2 -> 3 through the gap without neutral, neutral when left there
        wb::HPattern h; h.holdMs = 350;
        CHECK(h.sample(0, gears, 1ull << 12, accessories, online, false) == 2);
        CHECK(h.sample(200, gears, 0, accessories, online, false) == 2);
        CHECK(h.sample(300, gears, 1ull << 13, accessories, online, false) == 3);
        CHECK(h.sample(400, gears, 0, accessories, online, false) == 3);
        CHECK(h.sample(760, gears, 0, accessories, online, false) == -1);
    }
    CHECK(read(5000, 1ull << 13) == 3);
    CHECK(read(5001, 1ull << 13, true) == -2);
    CHECK(read(5005, 1ull << 13) == -2);
    CHECK(read(5200) == -2);
    CHECK(read(5300, 1ull << 14) == 4);
    for (int& b : gears) b = -1;
    CHECK(read(5320) == -2);
    gears[3] = 130; // third button, second accessory
    online[0] = true;
    CHECK(read(5400) == -2);
    online[1] = true;
    CHECK(read(5410) == -1);
    accessories[1] = 4;
    CHECK(read(5420) == 3);
    online[1] = false;
    CHECK(read(5421) == -2);
    gears[3] = 256;  // out of range
    CHECK(read(5430) == -2);
}

static void testClutch() {
    wb::ClutchRelease c;
    CHECK(!c.dumpStalls(100, .16, .10, .30, 0, 0));
    CHECK(!c.dumpStalls(110, .14, .10, .30, 0, 0)); // still disconnected
    CHECK(!c.dumpStalls(160, .075, .10, .30, 0, 0));
    CHECK(c.dumpStalls(200, 0, .10, .30, 0, 0));
    CHECK(!c.dumpStalls(210, 0, .10, .30, 0, 0));
    for (double bite : {.05, .1, .50, .95}) {
        for (double travel : {0., .05, .30, .95}) {
            CHECK(!c.dumpStalls(1000, 1, bite, travel, 0, 0));
            CHECK(!c.dumpStalls(1350, 0, bite, travel, 0, 0));
            CHECK(!c.dumpStalls(2000, 1, bite, travel, 0, 0));
            CHECK(c.dumpStalls(2050, 0, bite, travel, 0, 0));
            CHECK(!c.dumpStalls(2200, 1, bite, travel, 0, 0));
            CHECK(!c.dumpStalls(2300, 0, bite, travel, 0, .50));
            CHECK(!c.dumpStalls(2400, 1, bite, travel, 0, 0));
            CHECK(!c.dumpStalls(2450, 0, bite, travel, 8, 0));
        }
    }
}

static void testG920() {
    CHECK(wb::smoothG920(0x046d, 0xc262, true));
    CHECK(!wb::smoothG920(0x046d, 0xc262, false));
    CHECK(!wb::smoothG920(0x046d, 0xc24f, true));
    CHECK(!wb::smoothG920(0x346e, 4, true));
    CHECK(wb::effectLifeMs == 300);
    for (int dt : {1, 4, 7, 16, 20}) {
        wb::G920Schedule schedule;
        uint64_t sent = 0, lastRenew = 0;
        int renewals = 0, writes = 0;
        for (uint64_t now = 0; now < 10000; now += dt) {
            long wheel = 30000 + (now / dt % 100) * 40;
            const bool renew = schedule.renew(now, wheel, now != 0, sent);
            CHECK(now - lastRenew < wb::effectLifeMs);
            if (renew) {
                CHECK(!now || now - lastRenew >= 224);
                ++renewals;
                lastRenew = now;
            }
            if (renew || now - sent >= wb::g920UpdateMs) {
                CHECK(!now || now - sent >= 16);
                sent = now;
                ++writes;
            }
        }
        CHECK(renewals >= 40 && renewals <= 45);
        CHECK(writes <= 625);
        if (dt == 4) std::printf("10 s simulated continuous turn at 4 ms ticks: %d renewals, %d spring writes\n", renewals, writes);
        CHECK(schedule.renew(10000, 30000, false, sent)); // resume
        CHECK(!schedule.renew(10159, 30000, true, 10000));
        CHECK(schedule.renew(10160, 30000, true, 10000));
    }
}

static void testHat() {
    const uint32_t bits[8] = {1, 1 | 8, 8, 8 | 2, 2, 2 | 4, 4, 4 | 1};
    for (uint32_t i = 0; i < 8; ++i) CHECK(wb::hatDirections(i * 4500) == bits[i]);
    CHECK(wb::hatDirections(0xFFFFFFFFu) == 0 && wb::hatDirections(0xFFFF) == 0);
}

static void testRadio() {
    using Keys = bool[wb::RadioKeys::kCount];
    const Keys none = {false, false, false}, next = {true, false, false}, both = {true, true, false};
    wb::RadioKeys r;
    r.step(false, next);                       // the radio is closed: a shift paddle shifts
    CHECK(!r.taken[0] && !r.send[0]);
    r.step(true, next);                        // still down when the radio opens: not the radio's
    CHECK(!r.taken[0] && !r.send[0]);
    r.step(true, none);
    r.step(true, next);
    CHECK(r.taken[0] && r.send[0] && !r.taken[1]);
    r.step(true, both);
    CHECK(r.send[0] && r.send[1] && !r.send[2]);
    r.step(false, both);                       // the radio is let go first: nothing goes out, no gear either
    CHECK(r.taken[0] && r.taken[1] && !r.send[0] && !r.send[1]);
    r.step(false, none);
    r.step(false, next);
    CHECK(!r.taken[0]);
}

static void testAnalogHandbrake() {
    // Off at rest, held at full pull, about half the time at half pull.
    int on = 0;
    for (uint64_t t = 0; t < 1000; ++t) on += wb::handbrakePulse(45.0, t);
    CHECK(on > 400 && on < 600);
    bool any = false, all = true;
    for (uint64_t t = 0; t < 1000; ++t) { any = any || wb::handbrakePulse(3.0, t); all = all && wb::handbrakePulse(95.0, t); }
    CHECK(!any && all);
}

int main() {
    testHat();
    testRadio();
    testAnalogHandbrake();
    testShifter();
    testClutch();
    testG920();
    std::puts("Driver input tests passed");
}
