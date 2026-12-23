#include "Bindings.h"
#include <cassert>
#include <cstdio>
using namespace wb::bind;
int main() {
    assert(combo(13, 0) == combo(0, 13) && comboA(combo(13, 0)) == 0 && comboB(combo(13, 0)) == 13);
    assert(combo(3, 3) == -1 && combo(-1, 2) == -1 && combo(1, 40) == -1 && !valid(-1));
    assert(comboMask(combo(1, kPovUp)) == ((1ull << 1) | (1ull << kPovUp)));
    unsigned char b[128] = {};
    b[13] = 0x80;
    assert(padMask(b, 0xFFFF) == (1ull << 13));
    assert(padMask(b, 9000) == ((1ull << 13) | (1ull << kPovRight)));
    assert(padMask(b, 4500) & (1ull << kPovUp) && padMask(b, 4500) & (1ull << kPovRight));
    // Learning: a button held at the start doesn't count; two together is a combo.
    ComboLearner l; int got, single;
    l.begin(1ull << 1);                                     // Cross still down from opening the item
    assert(l.step(1ull << 1, got, single) == ComboLearner::Waiting);
    assert(l.step(0, got, single) == ComboLearner::Waiting);
    assert(l.step(1ull << 13, got, single) == ComboLearner::Waiting);
    assert(l.step((1ull << 13) | 1ull, got, single) == ComboLearner::Waiting);
    assert(l.step(1ull << 13, got, single) == ComboLearner::Waiting);
    assert(l.step(0, got, single) == ComboLearner::Got && got == combo(0, 13));
    // One button alone is refused (the game uses it).
    assert(l.step(1ull << 2, got, single) == ComboLearner::Waiting);
    assert(l.step(0, got, single) == ComboLearner::Single && single == 2);
    assert(comboName(combo(0, 13), true) == "Square + Touchpad");
    assert(comboName(combo(0, 1), false) == "A + B");
    assert(gameKeyUse('W') && gameKeyUse('H') && !gameKeyUse('K') && gameKeyUse(0x76));
    assert(menuOnlyKey(0x1B) && menuOnlyKey(0x0D) && !menuOnlyKey('K'));
    assert(notAKey(195) && notAKey(0xDA) && notAKey(1) && !notAKey('K') && !notAKey(0x70));
    puts("Bindings: combos, pad mask, learning, names and key checks passed");
}
