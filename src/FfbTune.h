// Force feedback tuning (0.9.1): the wheel base's type and an automatic
// force-level tuner. Pure logic, tested in tests/test_ffb_tune.cpp.
//
// Wheel type: gear-driven bases (Logitech G29/G923, Thrustmaster T150) have a
// dead band around small forces and their own friction, so they want a
// minimum force and less damping; belt bases sit between; direct drive wants
// no minimum force and a little more damping to stay calm.
//
// Tuner: while you drive, it records how strong the requested force is
// (before clipping). From the 95th percentile it sets the internal force
// level so peaks sit at 75% of the limit, and moves Overall strength the
// other way so the wheel feels as strong as before, with more detail and
// less clipping.
#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>

namespace wb::tune {

enum class Base { Auto = 0, Gear = 1, Belt = 2, Direct = 3 };

inline const char* baseName(Base b) {
    switch (b) {
        case Base::Gear: return "Gear driven";
        case Base::Belt: return "Belt driven";
        case Base::Direct: return "Direct drive";
        default: return "Auto";
    }
}

inline std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// From the wheel's name and USB vendor id; Gear when unknown (the most
// common, and a minimum force is the safer guess for an unknown base).
inline Base detect(const std::string& name, unsigned vid) {
    const std::string n = lower(name);
    auto has = [&](const char* k) { return n.find(k) != std::string::npos; };
    if (vid == 0x346E) return Base::Direct;                    // MOZA
    if (has("moza") || has("simagic") || has("simucube") || has("cammus") || has("asetek") ||
        has("conspit") || has("vrs") || has("direct drive") || has("dd pro") || has("csl dd") ||
        has("gt dd") || has("podium dd") || has(" dd1") || has(" dd2") || has("g pro") ||
        has("pro racing") || has("t818") || has("openffb") || has("ffbeast") || has("accuforce") ||
        has("mmos") || has("v12") || has("vd6"))
        return Base::Direct;
    if (has("t300") || has("tx racing") || has("ts-pc") || has("ts-xw") || has("t-gt") || has("t248") ||
        has("csl elite") || has("clubsport") || has("t500") || has("t-rs"))
        return Base::Belt;
    return Base::Gear;
}

struct Recommended { double minForce, damper, stiffness, softClip; };

inline Recommended recommended(Base b) {
    switch (b) {
        case Base::Direct: return {0, 60, 40, 85};
        case Base::Belt: return {4, 45, 45, 80};
        default: return {8, 30, 50, 75};
    }
}

// A minimum force: small forces jump past the base's dead band, faded in
// over the first 2% so the centre stays smooth (no step at zero).
inline double minForce(double f, double m) {
    if (!(m > 0)) return f;
    const double a = std::fabs(f);
    if (!(a > 0)) return 0.0;
    const double k = std::min(1.0, a / 0.02);
    return std::copysign(std::min(1.0, k * m + (1.0 - m) * a), f);
}

struct Tuner {
    static constexpr int kBins = 100;
    std::array<unsigned, kBins> bins{};
    unsigned n = 0, clipped = 0;
    double drivingS = 0;
    bool active = false;
    static constexpr double kNeedS = 45;   // seconds of driving to decide

    void start() { *this = Tuner{}; active = true; }
    // One sample: the requested force (0..any, before clipping), whether it
    // clipped, the time since the last sample, and whether the car is moving.
    void add(double requested, bool clip, double dt, bool driving) {
        if (!active || !driving || !(dt > 0 && dt < 0.2) || !std::isfinite(requested)) return;
        drivingS += dt;
        const int b = std::clamp(static_cast<int>(requested * kBins / 2.0), 0, kBins - 1);  // 0..2 in 2% steps
        ++bins[b]; ++n;
        if (clip) ++clipped;
    }
    bool ready() const { return active && drivingS >= kNeedS && n >= 200; }
    double progress() const { return std::clamp(drivingS / kNeedS, 0.0, 1.0); }
    double percentile(double p) const {
        if (!n) return 0;
        const unsigned want = static_cast<unsigned>(std::ceil(p * n));
        unsigned acc = 0;
        for (int i = 0; i < kBins; ++i) { acc += bins[i]; if (acc >= want) return (i + 1) * 2.0 / kBins; }
        return 2.0;
    }
    double clipShare() const { return n ? static_cast<double>(clipped) / n : 0; }

    struct Result { double level, strength, p95, clip; bool capped; };
    // From the current level (%) and Overall strength (%).
    Result result(double level, double strength) const {
        Result r{};
        r.p95 = percentile(0.95);
        r.clip = clipShare();
        double scale = r.p95 > 0.02 ? 0.75 / r.p95 : 1.0;
        r.level = std::clamp(std::round(level * scale / 5.0) * 5.0, 40.0, 160.0);
        const double actual = r.level / std::max(1.0, level);
        double s = strength / actual;
        r.capped = s > 100.0;
        r.strength = std::clamp(std::round(s), 10.0, 100.0);
        return r;
    }
};

}  // namespace wb::tune
