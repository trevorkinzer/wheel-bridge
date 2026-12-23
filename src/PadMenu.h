#pragma once

// The in-game menu from a gamepad (DualSense, DualShock, Xbox): the D-pad
// moves, Cross / A selects, Circle / B goes back, and R1 + D-pad right
// (Xbox: holding View + Menu together) opens or closes the menu. A held
// direction repeats, faster the longer it is held, so a value slider fills
// quickly. Pure logic: the wheel thread feeds it the pad and sends the keys
// it returns to the menu.

#include <cstdint>
#include <vector>

namespace wb {
namespace padmenu {

enum Key { kNone = 0, kUp, kDown, kLeft, kRight, kConfirm, kBack, kToggle };

struct Pad {
    bool up = false, down = false, left = false, right = false;
    bool confirm = false, back = false, toggle = false;
};

struct Event {
    Key key;
    bool repeat;   // a repeat of a held key (the menu decides what repeats)
};

// Repeat timing for a held direction: first repeat after 350 ms, then every
// 90 ms, and every 40 ms once held for 1.5 s.
constexpr uint64_t kFirstRepeatMs = 350, kRepeatMs = 90, kFastRepeatMs = 40, kFastAfterMs = 1500;
constexpr uint64_t kToggleHoldMs = 500;

// Which DirectInput buttons a pad uses. Sony pads (VID 054C) report Square,
// Cross, Circle, Triangle as 0-3 and R1 as 5; Xbox-style pads A, B, X, Y as
// 0-3 and View, Menu as 6, 7.
struct Layout {
    int confirm, back;
    int toggleA, toggleB;   // toggleB = -1: one button
    bool withRight;         // the toggle is toggleA + D-pad right, at once (no hold)
};
inline Layout layoutFor(uint16_t vid) {
    if (vid == 0x054C) return {1, 2, 5, -1, true};
    return {0, 1, 6, 7, false};
}

struct Nav {
    Pad last;
    uint64_t heldSince[5] = {};    // up, down, left, right, (unused)
    uint64_t nextRepeat[4] = {};
    uint64_t toggleSince = 0;
    bool toggleFired = false;

    void reset() { *this = Nav{}; }

    // menuShowing: the menu (or its setup guide) is on screen: only then do
    // the D-pad and buttons drive it. The toggle works either way.
    // holdMs: how long the toggle must be held (0: on the press, for a
    // button + D-pad pair). While a pair is held its D-pad direction is not
    // also sent to the menu.
    std::vector<Event> step(const Pad& p, uint64_t now, bool menuShowing, uint64_t holdMs = kToggleHoldMs) {
        std::vector<Event> out;
        // Open / close: once per hold.
        if (p.toggle) {
            if (!last.toggle) { toggleSince = now; toggleFired = false; }
            if (!toggleFired && now - toggleSince >= holdMs) {
                toggleFired = true;
                out.push_back({kToggle, false});
            }
        }
        if (holdMs == 0 && (p.toggle || toggleFired)) {
            // The pair's right press opens or closes; it doesn't also move the menu.
            Pad q = p; q.right = false;
            if (!p.toggle && !p.right) toggleFired = false;
            if (menuShowing) stepDirections(q, now, out);
            last = q; last.toggle = p.toggle;
            return out;
        }
        if (menuShowing) stepDirections(p, now, out);
        last = p;
        return out;
    }

    void stepDirections(const Pad& p, uint64_t now, std::vector<Event>& out) {
        {
            const bool dir[4] = {p.up, p.down, p.left, p.right};
            const bool was[4] = {last.up, last.down, last.left, last.right};
            const Key keys[4] = {kUp, kDown, kLeft, kRight};
            for (int i = 0; i < 4; ++i) {
                if (dir[i] && !was[i]) {
                    heldSince[i] = now;
                    nextRepeat[i] = now + kFirstRepeatMs;
                    out.push_back({keys[i], false});
                } else if (dir[i] && now >= nextRepeat[i]) {
                    const bool fast = now - heldSince[i] >= kFastAfterMs;
                    nextRepeat[i] = now + (fast ? kFastRepeatMs : kRepeatMs);
                    out.push_back({keys[i], true});
                }
            }
            if (p.confirm && !last.confirm) out.push_back({kConfirm, false});
            if (p.back && !last.back) out.push_back({kBack, false});
        }
    }
};

// A held value key: how many steps each repeat takes, so a slider fills
// faster the longer the key is held (keyboard repeats about 30 a second,
// the pad as above).
inline int repeatSteps(int repeats) { return repeats > 30 ? 5 : (repeats > 12 ? 2 : 1); }

}  // namespace padmenu
}  // namespace wb
