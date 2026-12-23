#include "ShiftOverlap.h"
#include <cassert>
#include <cstdio>
using namespace wb::overlap;
int main() {
    Shared s; bool tap;
    // H mode by default: a held shared button becomes the gear after 250 ms.
    assert(!s.step(64, true, true, 0, tap) && !tap);
    assert(!s.step(64, true, true, 200, tap) && !tap);
    assert(s.step(64, true, true, 260, tap) && !tap && !s.sequential);
    assert(s.step(64, true, true, 2000, tap));
    assert(!s.step(64, true, false, 2100, tap) && !tap);
    // A quick tap is a sequential shift and switches to sequential mode.
    assert(!s.step(64, true, true, 3000, tap) && !tap);
    assert(!s.step(64, true, false, 3120, tap) && tap && s.sequential);
    // In sequential mode a press shifts at once.
    assert(!s.step(65, true, true, 4000, tap) && tap);
    assert(!s.step(65, true, true, 4050, tap) && !tap);
    assert(!s.step(65, true, false, 4100, tap) && !tap);
    // Held for a second in sequential mode: back to H, the gear engages.
    s.step(64, true, true, 5000, tap); assert(tap);
    assert(s.step(64, true, true, 6100, tap) && !s.sequential);
    s.step(64, true, false, 6200, tap);
    // Another gear held puts it back in H mode.
    s.sequential = true; s.gearHeld(300); assert(!s.sequential);
    // Unshared buttons pass straight through.
    assert(s.step(66, false, true, 7000, tap) && !tap);
    assert(!s.step(66, false, false, 7010, tap) && !tap);
    // So does the wheel's D-pad (256 to 259).
    s.sequential = false;
    assert(!s.step(259, true, true, 8000, tap) && !tap);
    assert(!s.step(259, true, false, 8100, tap) && tap && s.sequential);
    std::puts("Shift overlap: taps, holds and mode memory passed");
}
