// What pulls the wheel back when nothing should? Each part plays one thing the
// mod sends to a car standing still and watches whether the turned wheel, let
// go, comes back. Straight to the kernel, so both ways to change a damper show.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "../../src/platform/linux/Effects.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {
volatile std::sig_atomic_t g_stop = 0;

struct Raw {
    int fd = -1;
    input_absinfo x{};
    void send(int code, int value) const {
        input_event e{};
        e.type = EV_FF; e.code = static_cast<__u16>(code); e.value = value;
        if (write(fd, &e, sizeof(e)) != sizeof(e)) g_stop = 1;
    }
    double degrees() {                             // of 900, from the middle
        if (ioctl(fd, EVIOCGABS(ABS_X), &x) < 0) { g_stop = 1; return 0; }
        return ((x.value - x.minimum) / static_cast<double>(x.maximum - x.minimum) - 0.5) * 900;
    }
    bool open(const std::string& name) {
        for (int i = 0; i < 1024; ++i) {   // the 33rd device and up are event256 and on
            fd = ::open(("/dev/input/event" + std::to_string(i)).c_str(), O_RDWR | O_CLOEXEC);
            if (fd < 0) continue;
            char n[256] = "";
            unsigned char ff[FF_MAX / 8 + 1]{};
            ioctl(fd, EVIOCGNAME(sizeof(n)), n);
            ioctl(fd, EVIOCGBIT(EV_FF, sizeof(ff)), ff);
            if (std::strstr(n, name.c_str()) && ff[FF_DAMPER / 8] >> (FF_DAMPER % 8) & 1 && ioctl(fd, EVIOCGABS(ABS_X), &x) >= 0 && x.maximum > x.minimum) {
                std::printf("%s\n", n);
                return true;
            }
            ::close(fd);
            fd = -1;
        }
        return false;
    }
};

ff_effect condition(uint16_t kind, LONG offset, LONG coefficient, DWORD saturation) {
    DICONDITION c{offset, coefficient, coefficient, saturation, saturation, 0};
    DIEFFECT e{};
    e.dwDuration = 300000; e.dwGain = DI_FFNOMINALMAX;
    e.cbTypeSpecificParams = sizeof(c); e.lpvTypeSpecificParams = &c;
    ff_effect out{};
    out.id = -1;
    wb::lnx::toLinux(kind, e, out);
    return out;
}

void wait(int ms) { for (int t = 0; t < ms && !g_stop; t += 20) usleep(20000); }

enum Part { nothing, zeroSpring, updatedDamper, newDamper };

// Degrees the wheel came back by itself in 3 s.
double part(Raw& w, Part p) {
    w.send(FF_AUTOCENTER, 0);
    w.send(FF_GAIN, 0xFFFF);
    if (std::fabs(w.degrees()) < 300) { std::printf("   Turn the wheel about one full turn, either way...\n"); std::fflush(stdout); }
    while (!g_stop && std::fabs(w.degrees()) < 300) wait(20);
    std::printf("   LET GO, hands off.\n"); std::fflush(stdout);
    wait(2500);
    const double from = w.degrees();
    ff_effect e = condition(p == zeroSpring ? FF_SPRING : FF_DAMPER, p == zeroSpring ? std::lround(from / 450 * 10000) : 0,
                            p == zeroSpring ? 5500 : p == newDamper ? 10000 : 0, p == zeroSpring ? 0 : 10000);
    if (p != nothing && ioctl(w.fd, EVIOCSFF, &e) < 0) { std::printf("   The wheel refused the effect.\n"); g_stop = 1; return 0; }
    if (p == updatedDamper) {
        const __s16 id = e.id;
        wait(200);                                 // the driver has sent the empty one by now
        e = condition(FF_DAMPER, 0, 10000, 10000);
        e.id = id;
        if (ioctl(w.fd, EVIOCSFF, &e) < 0) g_stop = 1;
    }
    for (int t = 0; t < 3000 && !g_stop; t += 100) { if (p != nothing) w.send(e.id, 1); wait(100); }
    const double back = std::fabs(from) - std::fabs(w.degrees());
    if (p != nothing) { w.send(e.id, 0); ioctl(w.fd, EVIOCRMFF, static_cast<int>(e.id)); }
    std::printf("   came back %.0f degrees: %s\n\n", back, back > 8 ? "IT PULLS" : "free");
    std::fflush(stdout);
    return back;
}
}  // namespace

int stillTest(const std::string& name) {
    std::signal(SIGINT, [](int) { g_stop = 1; });
    std::signal(SIGTERM, [](int) { g_stop = 1; });
    Raw w;
    if (!w.open(name)) { std::printf("No wheel with force feedback found.\n"); return 1; }
    std::printf("Four parts, none should move the wheel. Ctrl+C stops at once.\n\n");
    const char* const what[] = {"nothing at all", "the mod's spring at zero force", "a damper, updated (the old way)", "a damper, sent anew (the new way)"};
    double back[4]{};
    for (int i = 0; i < 4 && !g_stop; ++i) {
        std::printf("%d. %s\n", i + 1, what[i]);
        back[i] = part(w, static_cast<Part>(i));
    }
    w.send(FF_GAIN, 0xFFFF);
    ::close(w.fd);                                 // the kernel drops what is left
    if (g_stop) { std::printf("Stopped, forces off.\n"); return 1; }
    std::printf("Result:");
    for (int i = 0; i < 4; ++i) std::printf(" %d=%s", i + 1, back[i] > 8 ? "PULLS" : "free");
    std::printf("\n");
    return 0;
}
