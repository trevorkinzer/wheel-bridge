// Runs "linux-probe force" on a made-up wheel whose motor turns it. The name
// filter keeps it away from any real wheel. With "kill" the program is killed
// while it pulls, as in a crash: the wheel has to let go by itself.
//
//   test_force <linux-probe> [kill]
#include "FakeWheel.h"

#include <cstdlib>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const bool kill = argc > 2;
    const std::string name = kill ? "WB Kill" : "WB Force";
    Wheel w;
    if (access("/dev/uinput", R_OK | W_OK) != 0 || !w.open((name + " Racing").c_str())) { std::printf("skipped: no uinput\n"); return 77; }
    w.motor = true;
    std::atomic<bool> done{false};
    std::thread report([&] { while (!done && w.gain < 0) { w.rest(); usleep(300000); } });   // first reports, once opened
    std::atomic<bool> pulled{false};
    std::thread watch([&] { while (!done) { if (w.active(FF_SPRING) && w.active(FF_DAMPER)) pulled = true; usleep(5000); } });
    const int r = std::system(((kill ? "timeout -s KILL 17 '" : "'") + std::string(argv[1]) + "' force 100 '" + name + "'").c_str());
    const bool atOnce = w.active(FF_SPRING) || w.active(FF_DAMPER) || w.active(FF_PERIODIC);
    usleep(350000);                                 // the longest an effect lasts by itself
    done = true;
    report.join(); watch.join();
    const bool still = w.active(FF_SPRING) || w.active(FF_DAMPER) || w.active(FF_PERIODIC);
    std::printf("exit %d; pulled %d; on right after %d, after 0.35 s %d; effects left %zu; gain %d\n",
                r, pulled.load(), atOnce, still, w.effects(), w.gain.load());
    if (kill) return r != 0 && pulled && !still && w.effects() == 0 ? 0 : 1;   // nobody is left to restore the gain
    return r == 0 && pulled && !atOnce && w.effects() == 0 && w.gain == 0xFFFF ? 0 : 1;
}
