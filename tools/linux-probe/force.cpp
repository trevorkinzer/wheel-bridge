// First contact with the wheel's motors, through the same layer as the mod:
// starts at almost nothing and rises only until the wheel moves.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "../../src/platform/linux/Internal.h"
#include "WheelMapping.h"

#include <dinput.h>

#include <algorithm>
#include <csignal>
#include <vector>

namespace {
volatile std::sig_atomic_t g_quit = 0;

BOOL collect(const DIDEVICEINSTANCEW* d, void* arg) {
    static_cast<std::vector<DIDEVICEINSTANCEW>*>(arg)->push_back(*d);
    return DIENUM_CONTINUE;
}

struct Rig {
    IDirectInputDevice8W* dev = nullptr;
    IDirectInputEffect *spring = nullptr, *damper = nullptr, *wave = nullptr;

    static DIEFFECT effect(void* params, DWORD size) {
        DIEFFECT e{};
        e.dwSize = sizeof(e); e.dwDuration = 300000; e.dwGain = DI_FFNOMINALMAX;
        e.cbTypeSpecificParams = size; e.lpvTypeSpecificParams = params;
        return e;
    }
    bool create() {
        DICONDITION c{};
        DIPERIODIC w{};
        DIEFFECT e = effect(&c, sizeof(c)), s = effect(&w, sizeof(w));
        return SUCCEEDED(dev->CreateEffect(GUID_Spring, &e, &spring, nullptr)) &&
               SUCCEEDED(dev->CreateEffect(GUID_Damper, &e, &damper, nullptr)) &&
               SUCCEEDED(dev->CreateEffect(GUID_Sine, &s, &wave, nullptr));
    }
    void gain(double percent) {
        DIPROPDWORD p{};
        p.dwData = static_cast<DWORD>(percent * 100);
        dev->SetProperty(DIPROP_FFGAIN, &p.diph);
    }
    void play(IDirectInputEffect* what, LONG offset, LONG coefficient, DWORD saturation) {
        DICONDITION c{offset, coefficient, coefficient, saturation, saturation, 0};
        const DIEFFECT e = effect(&c, sizeof(c));
        what->SetParameters(&e, DIEP_TYPESPECIFICPARAMS | DIEP_DURATION | DIEP_START);
    }
    void vibrate(DWORD magnitude) {
        DIPERIODIC w{magnitude, 0, 0, 50000};
        const DIEFFECT e = effect(&w, sizeof(w));
        wave->SetParameters(&e, DIEP_TYPESPECIFICPARAMS | DIEP_DURATION | DIEP_START);
    }
    long steering() {
        DIJOYSTATE2 s{};
        if (FAILED(dev->Poll()) || FAILED(dev->GetDeviceState(sizeof(s), &s))) { g_quit = 1; return 32768; }
        return s.lX;
    }
    void stop() { for (IDirectInputEffect* e : {spring, damper, wave}) if (e) e->Stop(); }
    void release() {
        stop();
        for (IDirectInputEffect** e : {&spring, &damper, &wave}) if (*e) { (*e)->Release(); *e = nullptr; }
        if (dev) { dev->Unacquire(); dev->Release(); dev = nullptr; }
    }
};

void pause(int ms) { for (int t = 0; t < ms && !g_quit; t += 50) Sleep(50); }

// Pulls to one side, a little harder every 0.4 s, until the wheel has turned
// about 25 of 900 degrees. 1 = the right way, -1 = the wrong way, 0 = no movement.
int side(Rig& rig, int to, double most) {
    const long from = rig.steering();
    int result = 0;
    double strength = 5;
    for (int t = 0; !g_quit && !result && strength <= most; t += 20) {
        if (t % 400 == 0 && t) strength += 5;
        if (t % 100 == 0) { rig.gain(std::min(strength, most)); rig.play(rig.spring, to * 10000, 10000, 10000); }
        Sleep(20);
        const long moved = (rig.steering() - from) * to;
        if (moved > 1800) result = 1;
        if (moved < -1800) result = -1;
    }
    rig.stop();
    if (g_quit) return 0;
    std::printf("  pull %-5s: %s", to < 0 ? "left" : "right",
                result > 0 ? "OK" : result < 0 ? "REVERSED, it turned the other way" : "the wheel did not move");
    std::printf(result ? " (at %.0f%%)\n" : " (up to %.0f%%)\n", result ? strength : most);
    std::fflush(stdout);
    pause(700);
    return result;
}
}  // namespace

int forceTest(double most, const std::string& name) {
    std::signal(SIGINT, [](int) { g_quit = 1; });
    std::signal(SIGTERM, [](int) { g_quit = 1; });
    most = std::clamp(most, 5.0, 100.0);
    IDirectInput8W* di = nullptr;
    DirectInput8Create(nullptr, 0x0800, IID_IDirectInput8W, reinterpret_cast<void**>(&di), nullptr);
    std::vector<DIDEVICEINSTANCEW> found;
    di->EnumDevices(DI8DEVCLASS_GAMECTRL, collect, &found, DIEDFL_ATTACHEDONLY);
    Sleep(2500);                             // a wheel just opened needs a moment for its first report
    found.clear();
    di->EnumDevices(DI8DEVCLASS_GAMECTRL, collect, &found, DIEDFL_ATTACHEDONLY);
    Rig rig;
    for (const auto& d : found) {
        const std::string n = wb::lnx::narrow(d.tszProductName);
        if (n.find(name) == std::string::npos || FAILED(di->CreateDevice(d.guidInstance, &rig.dev, nullptr))) continue;
        DIDEVCAPS caps{sizeof(caps), 0};
        rig.dev->GetCapabilities(&caps);
        if (caps.dwFlags & DIDC_FORCEFEEDBACK) { std::printf("%s\n", n.c_str()); break; }
        rig.dev->Release();
        rig.dev = nullptr;
    }
    if (!rig.dev) { std::printf("No wheel with force feedback found (is it plugged in, and moved once?).\n"); return 1; }
    rig.dev->SetCooperativeLevel(nullptr, DISCL_BACKGROUND | DISCL_EXCLUSIVE);
    DIPROPDWORD off{};
    rig.dev->SetProperty(DIPROP_AUTOCENTER, &off.diph);
    rig.gain(0);
    if (FAILED(rig.dev->Acquire()) || !rig.create()) { std::printf("The wheel refused the effects.\n"); rig.release(); return 1; }

    std::printf("At most %.0f%% force. Ctrl+C stops at once.\n\n1. HANDS OFF, wheel about straight. Starting in 4 s.\n", most);
    std::fflush(stdout);
    pause(4000);
    const int left = side(rig, -1, most), right = side(rig, 1, most);
    const bool good = left > 0 && right > 0;

    if (!g_quit && good) {
        std::printf("\n2. Hold the wheel lightly: it hums for 1 s.\n");
        std::fflush(stdout);
        pause(2000);
        rig.gain(most);
        for (int t = 0; t < 1000 && !g_quit; t += 100) { rig.vibrate(4000); Sleep(100); }
        rig.stop();

        std::printf("\n3. Turn it slowly by hand for 8 s: it should resist a little and come back to centre.\n");
        std::fflush(stdout);
        pause(1000);
        for (int t = 0; t < 8000 && !g_quit; t += 20) {
            const long at = rig.steering();
            const double dir = wb::centeringForce(at, 900, 90), pull = std::fabs(dir) * std::min(1.0, t / 1000.0);
            if (t % 100 == 0) rig.play(rig.damper, 0, 6000, 10000);
            rig.play(rig.spring, wb::springOffset(at, dir < 0 ? -1 : 1, pull, 0.55), 5500, static_cast<DWORD>(pull * 10000));
            Sleep(20);
        }
    }
    rig.release();
    std::printf(g_quit ? "\nStopped, forces off.\n" : good ? "\nDone, forces off. Directions are right.\n"
                : left < 0 || right < 0 ? "\nForces off. The direction is reversed: do not use force feedback in the game yet.\n"
                                        : "\nForces off. Not enough force to move it: nothing is wrong, the limit is low.\n");
    return good && !g_quit ? 0 : 1;
}
