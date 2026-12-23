#pragma once
// Keyboard and controller bindings for Wheel Bridge's own functions, kept
// apart from the wheel button of the same function. A function fires from
// whichever is used: its wheel button, its key, or its controller combo.
//
// The game reads the controller itself and Wheel Bridge can't hide a press
// from it, so a controller binding is always two buttons held together: the
// combo does our job, and each button alone keeps doing the game's. A key
// can be taken from the game (ViceHook inputClaim) while driving, but it is
// still checked against the game's usual keys first.
#include <cstdint>
#include <cstdio>
#include <string>

namespace wb::bind {

// The functions that can have a key or a combo (ids; bits in a mask).
enum Fn {
    kShiftUp, kShiftDown, kReverse, kGearboxToggle,
    kCarFirst,                       // + CarFn (headlights .. limiter)
    kCarLast = kCarFirst + 14,
    kCamNext, kCamCockpit, kCamTracked, kCamGame,
    kCount
};
static_assert(kCount <= 32, "one bit per function");

// Controller buttons: DirectInput 0..31, then the D-pad as 32..35.
constexpr int kPovUp = 32, kPovRight = 33, kPovDown = 34, kPovLeft = 35, kPadButtons = 36;

// A combo: two different buttons, stored as a*64+b with a < b; -1 none.
inline int combo(int a, int b) {
    if (a < 0 || b < 0 || a == b || a >= kPadButtons || b >= kPadButtons) return -1;
    if (a > b) { const int t = a; a = b; b = t; }
    return a * 64 + b;
}
inline int comboA(int c) { return c < 0 ? -1 : c / 64; }
inline int comboB(int c) { return c < 0 ? -1 : c % 64; }
inline bool valid(int c) { return c >= 0 && comboA(c) < comboB(c) && comboB(c) < kPadButtons; }
inline uint64_t comboMask(int c) { return valid(c) ? (1ull << comboA(c)) | (1ull << comboB(c)) : 0; }

// The held controller buttons as a mask (bits 0..35) from DirectInput's
// buttons and the D-pad angle (hundredths of a degree, 0xFFFF centred).
inline uint64_t padMask(const unsigned char* buttons, unsigned long pov) {
    uint64_t m = 0;
    for (int b = 0; b < 32; ++b) if (buttons[b] & 0x80) m |= 1ull << b;
    if ((pov & 0xFFFF) != 0xFFFF) {
        if (pov >= 31500 || pov <= 4500) m |= 1ull << kPovUp;
        if (pov >= 4500 && pov <= 13500) m |= 1ull << kPovRight;
        if (pov >= 13500 && pov <= 22500) m |= 1ull << kPovDown;
        if (pov >= 22500 && pov <= 31500) m |= 1ull << kPovLeft;
    }
    return m;
}

// Learning a combo: buttons already down when learning starts don't count
// until released. The most buttons held at once, once all are let go, is
// the answer: two is a combo, one is refused (the game uses it alone).
struct ComboLearner {
    uint64_t baseline = 0, peak = 0;
    bool started = false;
    enum Result { Waiting, Got, Single, TooMany };
    void begin(uint64_t held) { baseline = held; peak = 0; started = true; }
    Result step(uint64_t held, int& out, int& single) {
        out = -1; single = -1;
        if (!started) { begin(held); return Waiting; }
        baseline &= held;
        const uint64_t fresh = held & ~baseline;
        if (__builtin_popcountll(fresh) > __builtin_popcountll(peak)) peak = fresh;
        if (fresh || !peak) return Waiting;
        const int n = __builtin_popcountll(peak);
        const uint64_t got = peak;
        peak = 0;
        if (n == 1) { single = __builtin_ctzll(got); return Single; }
        if (n > 2) return TooMany;
        const int a = __builtin_ctzll(got);
        out = combo(a, 63 - __builtin_clzll(got));
        return Got;
    }
};

// Button names for the pad's layout (Sony or Xbox, DirectInput order).
inline const char* padButtonName(int b, bool sony) {
    static const char* const ds[] = {"Square", "Cross", "Circle", "Triangle", "L1", "R1", "L2", "R2",
                                     "Share", "Options", "L3", "R3", "PS", "Touchpad"};
    static const char* const xb[] = {"A", "B", "X", "Y", "LB", "RB", "View", "Menu", "LS", "RS"};
    static const char* const pov[] = {"D-pad up", "D-pad right", "D-pad down", "D-pad left"};
    if (b >= kPovUp && b <= kPovLeft) return pov[b - kPovUp];
    if (sony && b >= 0 && b < 14) return ds[b];
    if (!sony && b >= 0 && b < 10) return xb[b];
    return nullptr;
}
inline std::string comboName(int c, bool sony) {
    if (!valid(c)) return "";
    auto one = [&](int b) {
        const char* n = padButtonName(b, sony);
        if (n) return std::string(n);
        char buf[16]; std::snprintf(buf, sizeof(buf), "Pad %d", b); return std::string(buf);
    };
    return one(comboA(c)) + " + " + one(comboB(c));
}

// Keys the game (or the mod itself) already uses while driving. A key here
// can still be chosen, with a warning; the menu's own keys can't.
struct KeyUse { unsigned vk; const char* what; };
inline const char* gameKeyUse(unsigned vk) {
    static const KeyUse uses[] = {
        {'W', "accelerate"}, {'S', "brake / reverse"}, {'A', "steer left"}, {'D', "steer right"},
        {0x20, "handbrake"}, {'E', "horn"}, {'H', "headlights"}, {'F', "exit the vehicle"},
        {'Q', "radio"}, {'X', "duck"}, {'C', "look behind"}, {'V', "change camera"}, {'R', "vehicle special"},
        {0x09, "weapon wheel"}, {'P', "pause"}, {'M', "interaction menu"}, {'Z', "radar"}, {'G', "vehicle action"},
        {0x10, "drive-by / nitro"}, {0xA0, "drive-by / nitro"}, {0x11, "aim"}, {0xA2, "aim"}, {0x12, "look / menu"},
        {0x26, "phone"}, {0x28, "phone"}, {0x25, "phone"}, {0x27, "phone"},
        {0x76, "VODKA's menu (F7)"}, {0x2D, "Wheel Bridge reload (Insert)"},
    };
    for (const auto& u : uses) if (u.vk == vk) return u.what;
    return nullptr;
}
// Keys a binding can never be: they run the menu.
inline bool menuOnlyKey(unsigned vk) {
    return vk == 0x1B || vk == 0x08 || vk == 0x0D || vk == 0x2E;   // Esc, Backspace, Enter, Delete
}
// Not keyboard keys: mouse buttons, and the VK_GAMEPAD_* codes Windows also
// sends for a controller (Wheel Bridge's own virtual pad included: its A is
// the handbrake, so a "key" 195 shifted up on every handbrake press).
inline bool notAKey(unsigned vk) {
    return vk == 0 || (vk >= 0x01 && vk <= 0x06) || (vk >= 0xC3 && vk <= 0xDA) || vk > 0xFE;
}

} // namespace wb::bind
