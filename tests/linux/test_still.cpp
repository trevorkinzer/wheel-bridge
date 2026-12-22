// "linux-probe still" on a made-up wheel that treats an updated damper as a
// spring: only that part may be blamed.
//
//   test_still <linux-probe>
#include "FakeWheel.h"

#include <cstdlib>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Wheel w;
    if (access("/dev/uinput", R_OK | W_OK) != 0 || !w.open("WB Still Racing")) { std::printf("skipped: no uinput\n"); return 77; }
    w.motor = w.updatedDamperPulls = true;
    usleep(500000);
    std::atomic<bool> done{false};
    std::thread hand([&] {                          // each part starts by switching the wheel's own centring off
        while (!done) { if (w.autocenter == 0) { w.autocenter = -1; w.set(EV_ABS, ABS_X, 60000); } usleep(10000); }
    });
    std::string out;
    FILE* p = popen(("'" + std::string(argv[1]) + "' still 'WB Still'").c_str(), "r");
    char line[256];
    while (p && std::fgets(line, sizeof(line), p)) { std::printf("%s", line); out += line; }
    const int r = p ? pclose(p) : -1;
    done = true;
    hand.join();
    return r == 0 && out.find("Result: 1=free 2=free 3=PULLS 4=free") != std::string::npos && w.effects() == 0 ? 0 : 1;
}
