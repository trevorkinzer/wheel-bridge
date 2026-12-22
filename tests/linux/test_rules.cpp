// The udev rule for pedals and handbrakes names every one the mod knows.
//
//   test_rules <70-sim-racing.rules>
#include "InputPolicy.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::ostringstream all;
    all << std::ifstream(argv[1]).rdbuf();
    const std::string rules = all.str();
    int missing = 0;
    for (const wb::SimDeviceId& d : wb::kSimDevices) {
        if (d.kind != wb::SimDevice::Pedals && d.kind != wb::SimDevice::Handbrake) continue;
        char line[128];
        std::snprintf(line, sizeof(line), "\nATTRS{idVendor}==\"%04x\", ATTRS{idProduct}==\"%04x\", TAG+=\"uaccess\"\n", d.vid, d.pid);
        if (rules.find(line) == std::string::npos) { std::printf("no rule for %04x:%04x\n", d.vid, d.pid); ++missing; }
    }
    if (!missing) std::printf("rules: ok\n");
    return missing != 0;
}
