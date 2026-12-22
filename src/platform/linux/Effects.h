// DirectInput effects as Linux ones. Pure, tested in tests/linux/test_effects.cpp.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#pragma once
#include <dinput.h>
#include <linux/input.h>

#include <algorithm>
#include <cmath>
#include <string_view>

namespace wb::lnx {

// No effect outlives this, whatever is asked: if the game dies or hangs, the
// wheel itself lets go. The plugin renews its own (300 ms) every 100 ms.
constexpr DWORD kLongestEffectMs = 1000;

inline double share(double v, double full) { return std::clamp(v / full, -1.0, 1.0); }
inline uint16_t milliseconds(DWORD us, DWORD least, DWORD most) {
    return static_cast<uint16_t>(std::clamp<DWORD>(us / 1000 + (us % 1000 >= 500), least, most));
}

// `kind` is FF_SPRING, FF_DAMPER or FF_SINE. False: parameters missing.
// `out.id` is left alone.
inline bool toLinux(uint16_t kind, const DIEFFECT& e, ff_effect& out) {
    const __s16 id = out.id;
    out = ff_effect{};
    out.id = id;
    out.direction = 0x4000;   // along the axis; the wheel drivers scale by its sine, so 0 would mute every wave
    out.replay.length = milliseconds(e.dwDuration, 1, kLongestEffectMs);
    if (!e.lpvTypeSpecificParams) return false;
    const double gain = share(e.dwGain, DI_FFNOMINALMAX);
    if (kind == FF_SINE) {
        if (e.cbTypeSpecificParams < sizeof(DIPERIODIC)) return false;
        const auto& p = *static_cast<const DIPERIODIC*>(e.lpvTypeSpecificParams);
        const auto level = [&](double v) { return std::lround(share(v, DI_FFNOMINALMAX) * gain * 0x7FFF); };
        out.type = FF_PERIODIC;
        out.u.periodic.waveform = FF_SINE;
        out.u.periodic.period = milliseconds(p.dwPeriod, 1, 0x7FFF);
        out.u.periodic.magnitude = static_cast<__s16>(level(p.dwMagnitude));
        out.u.periodic.offset = static_cast<__s16>(level(static_cast<double>(p.lOffset)));
        out.u.periodic.phase = static_cast<__u16>(static_cast<uint64_t>(p.dwPhase % 36000) * 0x10000 / 36000);
        if (const DIENVELOPE* v = e.lpEnvelope) {
            ff_envelope& to = out.u.periodic.envelope;
            to.attack_length = milliseconds(v->dwAttackTime, 0, out.replay.length);
            to.attack_level = static_cast<__u16>(level(v->dwAttackLevel));
            to.fade_length = milliseconds(v->dwFadeTime, 0, out.replay.length);
            to.fade_level = static_cast<__u16>(level(v->dwFadeLevel));
        }
        return true;
    }
    if (e.cbTypeSpecificParams < sizeof(DICONDITION)) return false;
    const auto& c = *static_cast<const DICONDITION*>(e.lpvTypeSpecificParams);
    out.type = kind;
    // hid-tmff2 reads saturation 0 as "no limit": full force where DirectInput
    // means none. A side without saturation gets no coefficient either, and
    // never the value 0 (2 is the least that does not round to it there).
    const auto side = [&](LONG coefficient, DWORD saturation, __s16& k, __u16& limit) {
        limit = static_cast<__u16>(std::max(2L, std::lround(share(saturation, DI_FFNOMINALMAX) * gain * 0xFFFF)));
        k = saturation ? static_cast<__s16>(std::lround(share(static_cast<double>(coefficient), DI_FFNOMINALMAX) * 0x7FFF)) : 0;
    };
    ff_condition_effect& to = out.u.condition[0];
    side(c.lPositiveCoefficient, c.dwPositiveSaturation, to.right_coeff, to.right_saturation);
    side(c.lNegativeCoefficient, c.dwNegativeSaturation, to.left_coeff, to.left_saturation);
    to.center = static_cast<__s16>(std::lround(share(static_cast<double>(c.lOffset), DI_FFNOMINALMAX) * 0x7FFF));
    to.deadband = static_cast<__u16>(std::lround(std::max(0.0, share(static_cast<double>(c.lDeadBand), DI_FFNOMINALMAX)) * 0xFFFF));
    out.u.condition[1] = to;
    return true;
}

// The kernel's generic driver (hid-pidff), from Linux 7.1, reads a condition's
// left limit as signed: past half it falls again, to no force at full. Up to
// two thirds the limit is never less than asked, and two thirds itself is
// right with or without the fault. Both sides alike, so neither pulls harder.
constexpr __u16 kPidffLimit = 43690;
inline void keepPidffLimits(ff_effect& e) {
    if (e.type != FF_SPRING && e.type != FF_DAMPER) return;
    for (ff_condition_effect& c : e.u.condition) {
        c.left_saturation = std::min(c.left_saturation, kPidffLimit);
        c.right_saturation = std::min(c.right_saturation, kPidffLimit);
    }
}

// The driver's own project (universal-pidff, installed with DKMS) has the same
// fault on any kernel: a module from outside the kernel's source counts as faulty.
inline bool pidffFaulty(std::string_view driver, int major, int minor, bool outOfTree) {
    const bool since71 = major > 7 || (major == 7 && minor >= 1);
    return (driver == "hid-generic" && since71) || (driver == "hid-universal-pidff" && (since71 || outOfTree));
}

}  // namespace wb::lnx
