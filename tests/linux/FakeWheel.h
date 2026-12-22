// A made-up racing wheel on uinput: Thrustmaster-like axes, pedals at 1023 when
// released, and motors. It keeps the effects it is sent, as the wheel would,
// including letting each one end by itself; with `motor` it also turns.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/uinput.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>

struct Wheel {
    int fd = -1;
    bool motor = false;
    bool updatedDamperPulls = false;     // what hid-tmff2 may make of a damper that is updated
    bool simucube = false;               // a pedal-less base run by the kernel's hid-pidff, with its faults
    uint16_t vid = 0, pid = 0;           // another maker's wheel; 0 = a Thrustmaster
    bool motors = true;                  // false: the driver came up without force feedback
    bool signedLeft = false;             // hid-pidff from Linux 7.1: the left limit is read as signed
    std::atomic<int> damperUpdates{0}, made{0}, wrongType{0};
    std::atomic<int> gain{-1}, autocenter{-1}, x{0};

    bool open(const char* name = "WB Test Racing") {
        fd = ::open("/dev/uinput", O_RDWR | O_NONBLOCK);
        if (fd < 0) return false;
        ioctl(fd, UI_SET_EVBIT, EV_KEY); ioctl(fd, UI_SET_EVBIT, EV_ABS);
        if (motors) ioctl(fd, UI_SET_EVBIT, EV_FF);
        if (motors) for (int f : {FF_CONSTANT, FF_SPRING, FF_DAMPER, FF_PERIODIC, FF_SINE, FF_GAIN, FF_AUTOCENTER}) ioctl(fd, UI_SET_FFBIT, f);
        for (int b = 0; b < 13; ++b) ioctl(fd, UI_SET_KEYBIT, BTN_JOYSTICK + b);
        for (int a : {ABS_X, ABS_Y, ABS_RZ, ABS_THROTTLE}) {
            uinput_abs_setup s{};
            s.code = static_cast<uint16_t>(a);
            s.absinfo.maximum = a == ABS_X || simucube ? 65535 : 1023;
            ioctl(fd, UI_SET_ABSBIT, a); ioctl(fd, UI_ABS_SETUP, &s);
        }
        for (int a : {ABS_HAT0X, ABS_HAT0Y}) {
            uinput_abs_setup s{};
            s.code = static_cast<uint16_t>(a);
            s.absinfo.minimum = -1; s.absinfo.maximum = 1;
            ioctl(fd, UI_SET_ABSBIT, a); ioctl(fd, UI_ABS_SETUP, &s);
        }
        uinput_setup s{};
        s.id = {BUS_VIRTUAL, 0x044F, 0xFFF0, 1};
        if (simucube) s.id = {BUS_VIRTUAL, 0x16D0, 0x0D60, 1};
        if (vid) s.id = {BUS_VIRTUAL, vid, pid, 1};
        s.ff_effects_max = motors ? 16 : 0;
        std::snprintf(s.name, sizeof(s.name), "%s", name);
        if (ioctl(fd, UI_DEV_SETUP, &s) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) return false;
        running = true;
        served = std::thread([this] { serve(); });
        return true;
    }
    void set(int type, int code, int value) {
        if (code == ABS_X && type == EV_ABS) x = value;
        input_event e[2]{};
        e[0].type = static_cast<uint16_t>(type); e[0].code = static_cast<uint16_t>(code); e[0].value = value;
        if (write(fd, e, sizeof(e)) != sizeof(e)) std::printf("test wheel: event lost\n");
    }
    void rest() { if (simucube) { set(EV_ABS, ABS_X, 32768); set(EV_ABS, ABS_Y, 32768); return; } set(EV_ABS, ABS_X, 32768); for (int a : {ABS_Y, ABS_RZ, ABS_THROTTLE}) set(EV_ABS, a, 1023); }
    void unplug() {
        if (fd < 0) return;
        ioctl(fd, UI_DEV_DESTROY);
        running = false;
        served.join();
        close(fd);
        fd = -1;
    }
    ~Wheel() { unplug(); }

    // The motor's pull now, -1 (left) .. 1 (right), from the spring alone.
    double pull() {
        std::lock_guard<std::mutex> l(lock);
        double sum = 0;
        for (const auto& [id, s] : all) {
            if (!(s.e.type == FF_SPRING || (updatedDamperPulls && s.updated)) || !on(s)) continue;
            const ff_condition_effect& c = s.e.u.condition[0];
            const double off = (x - 32768) / 32768.0 - c.center / 32767.0;
            double limit = (off > 0 ? c.right_saturation : c.left_saturation) / 65535.0;
            if (signedLeft && off <= 0) limit = std::abs(static_cast<int>(static_cast<int16_t>(c.left_saturation))) / 32768.0;
            sum -= std::clamp(off * (off > 0 ? c.right_coeff : c.left_coeff) / 32767.0, -limit, limit);
        }
        return sum * std::max(0, gain.load()) / 65535.0;
    }
    bool active(int type) {
        std::lock_guard<std::mutex> l(lock);
        for (const auto& [id, s] : all) if (s.e.type == type && on(s)) return true;
        return false;
    }
    int longest() {   // ms; 0 (forever) counts as the longest
        std::lock_guard<std::mutex> l(lock);
        int most = 0;
        for (const auto& [id, s] : all) most = std::max(most, s.e.replay.length ? static_cast<int>(s.e.replay.length) : 1 << 20);
        return most;
    }
    size_t effects() { std::lock_guard<std::mutex> l(lock); return all.size(); }

private:
    using Clock = std::chrono::steady_clock;
    struct Slot { ff_effect e{}; bool playing = false, updated = false; Clock::time_point at; };
    std::map<int, Slot> all;
    int lastType = 0;
    std::mutex lock;
    std::atomic<bool> running{false};
    std::thread served;

    static bool on(const Slot& s) {
        return s.playing && (!s.e.replay.length || Clock::now() - s.at < std::chrono::milliseconds(s.e.replay.length));
    }
    void serve() {
        while (running) {
            pollfd p{fd, POLLIN, 0};
            poll(&p, 1, 5);
            input_event ev;
            while (read(fd, &ev, sizeof(ev)) == sizeof(ev)) {
                if (ev.type == EV_UINPUT && ev.code == UI_FF_UPLOAD) {
                    uinput_ff_upload u{};
                    u.request_id = static_cast<__u32>(ev.value);
                    ioctl(fd, UI_BEGIN_FF_UPLOAD, &u);
                    {
                        std::lock_guard<std::mutex> l(lock);
                        const auto was = all.find(u.effect.id);
                        const bool changed = was != all.end() && u.effect.type == FF_DAMPER &&
                                             std::memcmp(&was->second.e.u.condition[0], &u.effect.u.condition[0], sizeof(ff_condition_effect)) != 0;
                        // hid-pidff before Linux 7.2: an update of the effect itself takes the type of the last one made.
                        if (was == all.end()) { ++made; lastType = u.effect.type; }
                        else if (was->second.e.replay.length != u.effect.replay.length && lastType != u.effect.type) ++wrongType;
                        all[u.effect.id].e = u.effect;
                        if (changed) { all[u.effect.id].updated = true; ++damperUpdates; }
                    }
                    u.retval = 0;
                    ioctl(fd, UI_END_FF_UPLOAD, &u);
                } else if (ev.type == EV_UINPUT && ev.code == UI_FF_ERASE) {
                    uinput_ff_erase u{};
                    u.request_id = static_cast<__u32>(ev.value);
                    ioctl(fd, UI_BEGIN_FF_ERASE, &u);
                    { std::lock_guard<std::mutex> l(lock); all.erase(static_cast<int>(u.effect_id)); }
                    u.retval = 0;
                    ioctl(fd, UI_END_FF_ERASE, &u);
                } else if (ev.type == EV_FF && ev.code == FF_GAIN) gain = ev.value;
                else if (ev.type == EV_FF && ev.code == FF_AUTOCENTER) autocenter = ev.value;
                else if (ev.type == EV_FF) {
                    std::lock_guard<std::mutex> l(lock);
                    if (const auto s = all.find(ev.code); s != all.end()) { s->second.playing = ev.value > 0; s->second.at = Clock::now(); }
                }
            }
            if (!motor || !running) continue;
            const double f = pull();
            if (std::fabs(f) > 0.15) set(EV_ABS, ABS_X, std::clamp(static_cast<int>(x + f * 800), 0, 65535));   // friction, then motion
        }
    }
};

// Pedals, a shifter, a handbrake, a rim on its own cable: axes and buttons only.
struct Gadget {
    int fd = -1;
    bool open(const char* name, uint16_t vid, uint16_t pid, std::initializer_list<int> axes, int buttons) {
        fd = ::open("/dev/uinput", O_RDWR | O_NONBLOCK);
        if (fd < 0) return false;
        if (buttons) ioctl(fd, UI_SET_EVBIT, EV_KEY);
        if (axes.size()) ioctl(fd, UI_SET_EVBIT, EV_ABS);
        for (int b = 0; b < buttons; ++b) ioctl(fd, UI_SET_KEYBIT, BTN_JOYSTICK + b);
        for (int a : axes) {
            uinput_abs_setup s{};
            s.code = static_cast<uint16_t>(a);
            s.absinfo.maximum = 4095;
            ioctl(fd, UI_SET_ABSBIT, a); ioctl(fd, UI_ABS_SETUP, &s);
        }
        uinput_setup s{};
        s.id = {BUS_VIRTUAL, vid, pid, 1};
        std::snprintf(s.name, sizeof(s.name), "%s", name);
        return ioctl(fd, UI_DEV_SETUP, &s) >= 0 && ioctl(fd, UI_DEV_CREATE) >= 0;
    }
    void set(int type, int code, int value) {
        input_event e[2]{};
        e[0].type = static_cast<uint16_t>(type); e[0].code = static_cast<uint16_t>(code); e[0].value = value;
        if (write(fd, e, sizeof(e)) != sizeof(e)) std::printf("test device: event lost\n");
    }
    ~Gadget() { if (fd >= 0) { ioctl(fd, UI_DEV_DESTROY); close(fd); } }
};
