// The SDL3 virtual gamepad calls of WheelBridge.cpp, on a uinput device.
// PengVIn sees it as one more Xbox-style controller.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "Internal.h"

#include <atomic>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <linux/uinput.h>
#include <memory>
#include <mutex>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <thread>

namespace wb::lnx {
namespace {

using JoystickID = uint32_t;
struct Guid { uint8_t data[16]; };
struct VirtualDesc {                       // SDL_VirtualJoystickDesc, 136 bytes
    uint32_t version;
    uint16_t type, padding, vendor_id, product_id;
    uint16_t naxes, nbuttons, nballs, nhats, ntouchpads, nsensors, padding2[2];
    uint32_t button_mask, axis_mask;
    const char* name;
    const void *touchpads, *sensors;
    void* userdata;
    void (*Update)(void*);
    void (*SetPlayerIndex)(void*, int);
    bool (*Rumble)(void*, uint16_t, uint16_t);
    void* others[5];
};
static_assert(sizeof(VirtualDesc) == 136);

constexpr int kButtons = 15, kAxes = 6, kDpad = 11;   // SDL order; the d-pad is a hat on Linux
constexpr int kButtonCode[kDpad] = {BTN_SOUTH, BTN_EAST, 0x133, 0x134, BTN_SELECT, BTN_MODE, BTN_START,
                                    BTN_THUMBL, BTN_THUMBR, BTN_TL, BTN_TR};
constexpr int kAxisCode[kAxes] = {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ};
constexpr int kTriggerMax = 1023;

struct Pad {
    int fd = -1, stop = -1;
    std::thread rumble;
    bool (*onRumble)(void*, uint16_t, uint16_t) = nullptr;
    void* user = nullptr;
    std::array<int, kAxes> axis{};
    std::array<bool, kButtons> button{};
    std::string error;

    bool emit(int type, int code, int value) {
        input_event e[2]{};
        e[0].type = static_cast<uint16_t>(type); e[0].code = static_cast<uint16_t>(code); e[0].value = value;
        e[1].type = EV_SYN;
        return write(fd, e, sizeof(e)) == sizeof(e);
    }

    bool open(const VirtualDesc& d) {
        fd = ::open("/dev/uinput", O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) { error = std::string("/dev/uinput: ") + std::strerror(errno); return false; }
        bool ok = ioctl(fd, UI_SET_EVBIT, EV_KEY) >= 0 && ioctl(fd, UI_SET_EVBIT, EV_ABS) >= 0 &&
                  ioctl(fd, UI_SET_EVBIT, EV_FF) >= 0 && ioctl(fd, UI_SET_FFBIT, FF_RUMBLE) >= 0;
        for (int code : kButtonCode) ok = ok && ioctl(fd, UI_SET_KEYBIT, code) >= 0;
        const auto axisSetup = [&](int code, int low, int high) {
            uinput_abs_setup a{};
            a.code = static_cast<uint16_t>(code);
            a.absinfo.minimum = low; a.absinfo.maximum = high;
            ok = ok && ioctl(fd, UI_SET_ABSBIT, code) >= 0 && ioctl(fd, UI_ABS_SETUP, &a) >= 0;
        };
        for (int i = 0; i < 4; ++i) axisSetup(kAxisCode[i], -32768, 32767);
        for (int i = 4; i < kAxes; ++i) axisSetup(kAxisCode[i], 0, kTriggerMax);
        axisSetup(ABS_HAT0X, -1, 1);
        axisSetup(ABS_HAT0Y, -1, 1);
        uinput_setup s{};
        s.id.bustype = BUS_VIRTUAL; s.id.vendor = d.vendor_id; s.id.product = d.product_id; s.id.version = 1;
        s.ff_effects_max = 16;
        std::snprintf(s.name, sizeof(s.name), "%s", d.name ? d.name : "Wheel Bridge");
        ok = ok && ioctl(fd, UI_DEV_SETUP, &s) >= 0 && ioctl(fd, UI_DEV_CREATE) >= 0;
        if (!ok) { error = std::string("uinput: ") + std::strerror(errno); ::close(fd); fd = -1; return false; }
        onRumble = d.Rumble;
        user = d.userdata;
        stop = eventfd(0, EFD_CLOEXEC);
        // Uploading an effect blocks the game until it is answered: a thread of its own.
        rumble = std::thread([this] { serveRumble(); });
        return true;
    }

    void serveRumble() {
        struct Effect { uint16_t strong = 0, weak = 0, ms = 0; };
        std::array<Effect, 16> effects{};
        int playing = -1;
        uint64_t until = 0;                // 0 = until stopped
        const auto play = [&](uint16_t strong, uint16_t weak) { if (onRumble) onRumble(user, strong, weak); };
        for (;;) {
            pollfd p[2] = {{fd, POLLIN, 0}, {stop, POLLIN, 0}};
            const uint64_t now = GetTickCount64();
            const int wait = playing >= 0 && until ? static_cast<int>(until > now ? until - now : 0) : -1;
            const int n = poll(p, 2, wait);
            if (n < 0 && errno != EINTR) return;
            if (p[1].revents) return;
            if (n == 0) { playing = -1; until = 0; play(0, 0); continue; }
            input_event e;
            while (read(fd, &e, sizeof(e)) == sizeof(e)) {
                if (e.type == EV_UINPUT && e.code == UI_FF_UPLOAD) {
                    uinput_ff_upload u{};
                    u.request_id = static_cast<uint32_t>(e.value);
                    if (ioctl(fd, UI_BEGIN_FF_UPLOAD, &u) < 0) continue;
                    const auto id = static_cast<size_t>(u.effect.id);
                    u.retval = u.effect.type == FF_RUMBLE && id < effects.size() ? 0 : -EINVAL;
                    if (!u.retval) effects[id] = {u.effect.u.rumble.strong_magnitude, u.effect.u.rumble.weak_magnitude, u.effect.replay.length};
                    ioctl(fd, UI_END_FF_UPLOAD, &u);
                    if (!u.retval && playing == static_cast<int>(id)) play(effects[id].strong, effects[id].weak);
                } else if (e.type == EV_UINPUT && e.code == UI_FF_ERASE) {
                    uinput_ff_erase u{};
                    u.request_id = static_cast<uint32_t>(e.value);
                    if (ioctl(fd, UI_BEGIN_FF_ERASE, &u) < 0) continue;
                    u.retval = 0;
                    ioctl(fd, UI_END_FF_ERASE, &u);
                    if (playing == static_cast<int>(u.effect_id)) { playing = -1; play(0, 0); }
                } else if (e.type == EV_FF && e.code < effects.size()) {
                    if (e.value) {
                        playing = e.code;
                        until = effects[e.code].ms ? GetTickCount64() + effects[e.code].ms : 0;
                        play(effects[e.code].strong, effects[e.code].weak);
                    } else if (playing == e.code) { playing = -1; play(0, 0); }
                }
            }
        }
    }

    ~Pad() {
        const uint64_t one = 1;
        if (stop >= 0 && write(stop, &one, sizeof(one)) < 0) {}
        if (rumble.joinable()) rumble.join();
        if (fd >= 0) { ioctl(fd, UI_DEV_DESTROY); ::close(fd); }
        if (stop >= 0) ::close(stop);
    }
};

std::mutex g_lock;
std::unique_ptr<Pad> g_pad;                 // the plugin makes one at a time
JoystickID g_id = 0;
std::string g_error;

JoystickID attach(const VirtualDesc* d) {
    std::lock_guard<std::mutex> lock(g_lock);
    auto pad = std::make_unique<Pad>();
    if (!pad->open(*d)) { g_error = pad->error; return 0; }
    g_pad = std::move(pad);
    return ++g_id;
}
bool detach(JoystickID) { std::lock_guard<std::mutex> lock(g_lock); g_pad.reset(); return true; }
void* openPad(JoystickID) { return g_pad.get(); }
void closePad(void*) {}
bool setAxis(void* h, int i, int16_t v) {
    auto* p = static_cast<Pad*>(h);
    if (!p || i < 0 || i >= kAxes) return false;
    const auto n = static_cast<size_t>(i);
    const int out = i < 4 ? v : static_cast<int>((static_cast<int64_t>(v) + 32768) * kTriggerMax / 65535);
    if (p->axis[n] == out) return true;
    p->axis[n] = out;
    return p->emit(EV_ABS, kAxisCode[i], out);
}
bool setButton(void* h, int i, bool down) {
    auto* p = static_cast<Pad*>(h);
    if (!p || i < 0 || i >= kButtons) return false;
    if (p->button[static_cast<size_t>(i)] == down) return true;
    p->button[static_cast<size_t>(i)] = down;
    if (i < kDpad) return p->emit(EV_KEY, kButtonCode[i], down);
    const auto held = [p](int b) { return static_cast<int>(p->button[static_cast<size_t>(kDpad + b)]); };   // up, down, left, right
    return i < kDpad + 2 ? p->emit(EV_ABS, ABS_HAT0Y, held(1) - held(0)) : p->emit(EV_ABS, ABS_HAT0X, held(3) - held(2));
}
Guid guidForId(JoystickID) { return {}; }
void guidToString(Guid, char* out, int cap) { if (cap > 0) std::snprintf(out, static_cast<size_t>(cap), "uinput"); }
bool setMapping(JoystickID, const char*) { return true; }   // the buttons already have their standard names
const char* getError() { return g_error.c_str(); }
int getVersion() { return 3002000; }

}  // namespace

void* sdlProc(const char* name) {
    static const struct { const char* name; void* fn; } table[] = {
        {"SDL_AttachVirtualJoystick", reinterpret_cast<void*>(attach)},
        {"SDL_DetachVirtualJoystick", reinterpret_cast<void*>(detach)},
        {"SDL_OpenJoystick", reinterpret_cast<void*>(openPad)},
        {"SDL_CloseJoystick", reinterpret_cast<void*>(closePad)},
        {"SDL_SetJoystickVirtualAxis", reinterpret_cast<void*>(setAxis)},
        {"SDL_SetJoystickVirtualButton", reinterpret_cast<void*>(setButton)},
        {"SDL_GetJoystickGUIDForID", reinterpret_cast<void*>(guidForId)},
        {"SDL_GUIDToString", reinterpret_cast<void*>(guidToString)},
        {"SDL_SetGamepadMapping", reinterpret_cast<void*>(setMapping)},
        {"SDL_GetError", reinterpret_cast<void*>(getError)},
        {"SDL_GetVersion", reinterpret_cast<void*>(getVersion)}};
    for (const auto& t : table) if (!std::strcmp(t.name, name)) return t.fn;
    return nullptr;
}

bool padOpen() { std::lock_guard<std::mutex> lock(g_lock); return g_pad != nullptr; }

}  // namespace wb::lnx
