#pragma once
// One shifter, two ways to use it. A shifter like the VelocityOne Multi-Shift
// reports the same buttons in H mode (a gear held while the stick sits in its
// gate) and in sequential mode (a quick tap forward or back), and doesn't say
// which mode it is in. When a button is both an H gear and a Shift up / down /
// Reverse button, this tells them apart by how it is pressed:
//   - a tap (let go within kTapMs) is a sequential shift, and the shifter is
//     taken to be in sequential mode: later presses shift at once;
//   - a hold (still down after kTapMs) is that H gear, and the shifter is
//     taken to be in H mode;
//   - any other H gear held for a moment also means H mode.
// Wheel paddles and buttons that aren't shared work exactly as before.
#include <cstdint>

namespace wb::overlap {

constexpr uint64_t kTapMs = 250;
constexpr int kMaxButtons = 320;   // the wheel's D-pad counts as buttons too (256 to 259)

struct Shared {
    bool sequential = false;                 // the shifter's mode, as last seen
    uint64_t pressAt[kMaxButtons]{};
    uint8_t state[kMaxButtons]{};            // 0 up, 1 deciding, 2 an H gear, 3 a sequential press
    // One button this pass. `shared`: it is both an H gear and a shift button.
    // Returns whether the H-pattern should see it held; `tap` is set on the
    // pass a sequential shift should fire.
    bool step(int b, bool shared, bool down, uint64_t now, bool& tap) {
        tap = false;
        if (b < 0 || b >= kMaxButtons) return down;
        if (!shared) { state[b] = 0; return down; }
        uint8_t& s = state[b];
        if (!down) {
            if (s == 1) { tap = true; sequential = true; }   // let go quickly: a sequential tap
            s = 0;
            return false;
        }
        if (s == 0) {
            pressAt[b] = now;
            if (sequential) { s = 3; tap = true; return false; }
            s = 1;
        }
        if (s == 1 && now - pressAt[b] >= kTapMs) { s = 2; sequential = false; }
        if (s == 3 && now - pressAt[b] >= 4 * kTapMs) { s = 2; sequential = false; }   // held long: it's H after all
        return s == 2;
    }
    // Another (unshared) H gear held a moment: the shifter is in H mode.
    void gearHeld(uint64_t heldMs) { if (heldMs >= kTapMs) sequential = false; }
};

}  // namespace wb::overlap
