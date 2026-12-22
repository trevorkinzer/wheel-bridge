// DirectInput effects as Linux ones (src/platform/linux/Effects.h).
#include "Effects.h"

#include <cstdio>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)
using wb::lnx::toLinux;

int main() {
    DIEFFECT e{};
    e.dwDuration = 300000; e.dwGain = 10000;
    DICONDITION c{};
    e.cbTypeSpecificParams = sizeof(c); e.lpvTypeSpecificParams = &c;
    ff_effect f{};
    f.id = 7;

    c = {-5000, 5500, 5500, 4000, 4000, 0};
    CHECK(toLinux(FF_SPRING, e, f) && f.type == FF_SPRING && f.id == 7 && f.replay.length == 300);
    CHECK(f.u.condition[0].center == -16384 && f.u.condition[0].right_coeff == 18022 && f.u.condition[0].left_saturation == 26214);

    c.dwPositiveSaturation = c.dwNegativeSaturation = 0;   // no force: 0 would be full force on hid-tmff2
    CHECK(toLinux(FF_SPRING, e, f));
    CHECK(f.u.condition[0].right_coeff == 0 && f.u.condition[0].left_coeff == 0);
    CHECK(f.u.condition[0].right_saturation == 2 && f.u.condition[0].left_saturation == 2);

    c = {99999, 99999, -99999, 99999, 99999, 0};           // out of range
    CHECK(toLinux(FF_DAMPER, e, f) && f.type == FF_DAMPER);
    CHECK(f.u.condition[0].center == 32767 && f.u.condition[0].right_coeff == 32767 && f.u.condition[0].left_coeff == -32767);
    CHECK(f.u.condition[0].right_saturation == 65535);

    for (DWORD d : {0u, 0xFFFFFFFFu}) { e.dwDuration = d; CHECK(toLinux(FF_SPRING, e, f) && f.replay.length >= 1 && f.replay.length <= 1000); }

    DIPERIODIC w{5000, 0, 18000, 22222};
    DIENVELOPE v{sizeof(v), 5000, 0, 0, 119000};
    e.dwDuration = 170000; e.cbTypeSpecificParams = sizeof(w); e.lpvTypeSpecificParams = &w; e.lpEnvelope = &v;
    CHECK(toLinux(FF_SINE, e, f) && f.type == FF_PERIODIC && f.u.periodic.waveform == FF_SINE);
    CHECK(f.direction == 0x4000 && f.u.periodic.magnitude == 16384 && f.u.periodic.period == 22 && f.u.periodic.phase == 0x8000);
    CHECK(f.u.periodic.envelope.fade_length == 119 && f.u.periodic.envelope.fade_level == 0 && f.u.periodic.envelope.attack_length == 0);
    w.dwPeriod = 0;                                        // the driver refuses 0
    CHECK(toLinux(FF_SINE, e, f) && f.u.periodic.period == 1);
    e.lpvTypeSpecificParams = nullptr;
    CHECK(!toLinux(FF_SINE, e, f));
    // What hid-pidff makes of the left limit, before Linux 7.1 and since (0..1).
    const auto plain = [](__u16 v) { return v / 65535.0; };
    const auto faulty = [](__u16 v) { const int s = static_cast<__s16>(v); return s < 0 ? -s / 32768.0 : s / 32767.0; };
    e.cbTypeSpecificParams = sizeof(c); e.lpEnvelope = nullptr;
    for (DWORD ask = 0; ask <= 10000; ask += 100) {
        c = {0, 10000, 10000, ask, ask, 0};
        e.lpvTypeSpecificParams = &c;
        CHECK(toLinux(FF_SPRING, e, f));
        if (ask == 10000) CHECK(faulty(f.u.condition[0].left_saturation) < 0.001);   // the fault
        wb::lnx::keepPidffLimits(f);
        const auto& k = f.u.condition[0];
        const double least = std::min(ask / 10000.0, 2 / 3.0) - 0.001;
        CHECK(plain(k.left_saturation) >= least && faulty(k.left_saturation) >= least && plain(k.right_saturation) >= least);
        CHECK(k.left_saturation == k.right_saturation && f.u.condition[1].left_saturation == k.left_saturation);
    }
    using wb::lnx::pidffFaulty;
    CHECK(!pidffFaulty("hid-generic", 7, 0, false) && pidffFaulty("hid-generic", 7, 1, false) && pidffFaulty("hid-generic", 8, 0, false));
    CHECK(!pidffFaulty("hid-universal-pidff", 6, 18, false) && pidffFaulty("hid-universal-pidff", 7, 3, false));
    CHECK(pidffFaulty("hid-universal-pidff", 6, 18, true));   // installed with DKMS
    CHECK(!pidffFaulty("hid-generic", 6, 18, true) && !pidffFaulty("simagic-ff", 7, 3, true) && !pidffFaulty("tmff2", 7, 3, true));
    std::printf(failures ? "%d failure(s)\n" : "effects: ok\n", failures);
    return failures != 0;
}
