// Lists the game controllers as Wheel Bridge sees them on Linux and prints
// what moves: axis names as in WheelBridge.ini, buttons as in the menu.
//
//   linux-probe [seconds]                  reads only (default 30; 0 = list only)
//   linux-probe force [most %] [name]      moves the wheel, gently (force.cpp; default 50)
//   linux-probe still [name]               what pulls the wheel back at a standstill (still.cpp)
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "../../src/platform/linux/Internal.h"

#include <dinput.h>

#include <cstdlib>
#include <vector>

namespace wb::lnx {   // the parts of host.cpp the Win32 layer needs, without PengVIn
const pengvin_host_api* g_host = nullptr;
void hostLog(const std::string& line) { std::fprintf(stderr, "%s\n", line.c_str()); }
void* viceHookProc(const char*) { return nullptr; }
std::string moduleFile() { return "./linux-probe"; }
void windowSize(long& w, long& h) { w = 1920; h = 1080; }
}  // namespace wb::lnx

int forceTest(double most, const std::string& name);
int stillTest(const std::string& name);

struct Seen { std::string name; IDirectInputDevice8W* dev; DIJOYSTATE2 last; };

static BOOL collect(const DIDEVICEINSTANCEW* d, void* arg) {
    static_cast<std::vector<DIDEVICEINSTANCEW>*>(arg)->push_back(*d);
    return DIENUM_CONTINUE;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "still") return stillTest(argc > 2 ? argv[2] : "");
    if (argc > 1 && std::string(argv[1]) == "force") return forceTest(argc > 2 ? std::atof(argv[2]) : 50, argc > 3 ? argv[3] : "");
    const long seconds = argc > 1 ? std::strtol(argv[1], nullptr, 10) : 30;
    IDirectInput8W* di = nullptr;
    DirectInput8Create(nullptr, 0x0800, IID_IDirectInput8W, reinterpret_cast<void**>(&di), nullptr);
    std::vector<DIDEVICEINSTANCEW> found;
    di->EnumDevices(DI8DEVCLASS_GAMECTRL, collect, &found, DIEDFL_ATTACHEDONLY);
    Sleep(2500);                             // a wheel just opened needs a moment for its first report
    found.clear();
    di->EnumDevices(DI8DEVCLASS_GAMECTRL, collect, &found, DIEDFL_ATTACHEDONLY);

    std::vector<Seen> all;
    const char* const names[8] = {"X", "Y", "Z", "RX", "RY", "RZ", "S0", "S1"};
    const auto axis = [](const DIJOYSTATE2& s, int i) {
        const long v[8] = {s.lX, s.lY, s.lZ, s.lRx, s.lRy, s.lRz, s.rglSlider[0], s.rglSlider[1]};
        return v[i];
    };
    for (const auto& d : found) {
        Seen s{wb::lnx::narrow(d.tszProductName), nullptr, {}};
        if (FAILED(di->CreateDevice(d.guidInstance, &s.dev, nullptr)) || FAILED(s.dev->Acquire())) continue;
        if (FAILED(s.dev->GetDeviceState(sizeof(s.last), &s.last))) continue;
        std::printf("%s (%04X:%04X)\n   ", s.name.c_str(), LOWORD(d.guidProduct.Data1), HIWORD(d.guidProduct.Data1));
        for (int i = 0; i < 8; ++i) std::printf(" %s=%ld", names[i], axis(s.last, i));
        std::printf("\n");
        all.push_back(s);
    }
    if (all.empty()) std::printf("No game controller found (or none has reported yet).\n");
    std::fflush(stdout);

    for (const uint64_t end = GetTickCount64() + static_cast<uint64_t>(seconds) * 1000; !all.empty() && GetTickCount64() < end;) {
        wb::lnx::waitForInput(-1, 100);
        for (Seen& s : all) {
            DIJOYSTATE2 now{};
            if (FAILED(s.dev->Poll()) || FAILED(s.dev->GetDeviceState(sizeof(now), &now))) continue;
            for (int i = 0; i < 8; ++i)
                if (std::labs(axis(now, i) - axis(s.last, i)) > 6000) std::printf("%-32s axis %-2s %5ld\n", s.name.c_str(), names[i], axis(now, i));
            for (int b = 0; b < 128; ++b)
                if (now.rgbButtons[b] != s.last.rgbButtons[b])
                    std::printf("%-32s button %d %s\n", s.name.c_str(), b, now.rgbButtons[b] ? "down" : "up");
            if (now.rgdwPOV[0] != s.last.rgdwPOV[0]) std::printf("%-32s hat %d\n", s.name.c_str(), static_cast<int>(now.rgdwPOV[0]));
            // Axes keep their last printed value, so a slow movement still shows.
            DIJOYSTATE2 keep = now;
            LONG* const k[8] = {&keep.lX, &keep.lY, &keep.lZ, &keep.lRx, &keep.lRy, &keep.lRz, &keep.rglSlider[0], &keep.rglSlider[1]};
            for (int i = 0; i < 8; ++i) if (std::labs(axis(now, i) - axis(s.last, i)) <= 6000) *k[i] = axis(s.last, i);
            s.last = keep;
        }
        std::fflush(stdout);
    }
    return 0;
}
