// DirectInput 8 (include/dinput.h) over Linux evdev.
//
// Every game controller is opened once and stays open, so a wheel whose driver
// has not reported yet can be told apart from one at rest: until the first
// report every axis reads 0, which on a T300RS means full left lock and all
// pedals pressed. Such a device is not listed yet.
//
// Force feedback goes to the wheel's own effects (Effects.h). Every one is
// short and renewed while driving, so a crash or a hang lets the wheel go.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "Effects.h"
#include "InputPolicy.h"
#include "Internal.h"

#include <dinput.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <map>
#include <memory>
#include <mutex>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <vector>

namespace wb::lnx {
namespace {

constexpr int kAxes = 8;                    // X Y Z RX RY RZ S0 S1
constexpr uint16_t kVidThrustmaster = 0x044F, kVidSony = 0x054C, kVidSimucube = 0x16D0, kVidOwn = 0x1209, kPidOwn = 0x0001;
constexpr uint64_t kFirstReportMs = 3000;   // devices without motors may stay silent until used

template <size_t N> bool bit(const std::array<uint8_t, N>& b, int i) { return b[static_cast<size_t>(i / 8)] >> (i % 8) & 1; }

struct Node {
    int fd = -1;
    std::string path, name;
    uint16_t vid = 0, pid = 0;
    GUID id{};
    uint64_t openedAt = 0;
    bool motors = false, writable = false;
    bool pidffFault = false;                // see keepPidffLimits
    std::array<uint8_t, FF_MAX / 8 + 1> ff{};
    std::vector<int> playing;               // effects started and not stopped since
    std::atomic<bool> gone{false}, reported{false};
    std::array<int, kAxes> axis{};          // evdev code behind each DirectInput axis, -1 = none
    std::vector<int> buttons;               // evdev codes, in DirectInput order
    bool hat = false;
    ~Node() { if (fd >= 0) close(fd); }

    bool send(int code, int value) const {   // an effect (its id), FF_GAIN or FF_AUTOCENTER
        input_event e{};
        e.type = EV_FF;
        e.code = static_cast<uint16_t>(code);
        e.value = value;
        ssize_t n;
        do n = write(fd, &e, sizeof(e)); while (n < 0 && errno == EINTR);
        return n == sizeof(e);
    }
    bool start(int effect) {
        if (std::find(playing.begin(), playing.end(), effect) == playing.end()) playing.push_back(effect);
        return send(effect, 1);
    }
    void stop(int effect) {
        const auto at = std::find(playing.begin(), playing.end(), effect);
        if (at == playing.end()) return;
        playing.erase(at);
        send(effect, 0);
    }
    void stopAll() { while (!playing.empty()) stop(playing.back()); }

    bool abs(int code, input_absinfo& a) const { return ioctl(fd, EVIOCGABS(static_cast<unsigned>(code)), &a) >= 0; }

    // Has this device sent anything since it was plugged in?
    bool ready() {
        if (reported) return true;
        int axes = 0;
        bool moved = false;
        for (int code : axis) {
            input_absinfo a{};
            if (code < 0 || !abs(code, a)) continue;
            ++axes;
            moved |= a.value != 0;
        }
        if (moved || axes < 2 || (!motors && GetTickCount64() - openedAt > kFirstReportMs)) reported = true;
        return reported;
    }
};
using NodePtr = std::shared_ptr<Node>;

std::mutex g_lock;
std::vector<NodePtr> g_nodes;               // every open controller
std::vector<NodePtr> g_acquired;            // those that wake waitForInput

uint64_t fnv(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}

// The Linux driver with force feedback (hid-tmff2) names the T300RS pedals
// differently from Windows. The plugin's Thrustmaster profile expects
// throttle Y, brake RZ, clutch S0.
void thrustmasterPedals(Node& n) {
    if (n.vid != kVidThrustmaster || n.axis[2] != ABS_Z || n.axis[6] >= 0) return;
    if (n.pid == 0xB66E) { n.axis[1] = ABS_Z; n.axis[6] = ABS_Y; n.axis[2] = -1; }          // PS3 mode: gas Z, brake RZ, clutch Y
    else if (n.pid == 0xB66D) { n.axis[5] = ABS_Z; n.axis[6] = ABS_RZ; n.axis[2] = -1; }    // PS4 mode: gas Y, brake Z, clutch RZ
}

std::string lowered(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Run by the kernel's generic force feedback driver, in a version with the fault?
bool hasPidffFault(const Node& n) {
    utsname u{};
    int major = 0, minor = 0;
    if (uname(&u) != 0 || std::sscanf(u.release, "%d.%d", &major, &minor) != 2) return false;
    char driver[256]{};
    const std::string link = "/sys/class/input/" + n.path.substr(n.path.rfind('/') + 1) + "/device/device/driver";
    if (readlink(link.c_str(), driver, sizeof(driver) - 1) <= 0) return n.vid == kVidSimucube && pidffFaulty("hid-generic", major, minor, false);
    const char* name = std::strrchr(driver, '/');
    name = name ? name + 1 : driver;
    char taint[16]{};
    if (FILE* f = std::fopen("/sys/module/hid_universal_pidff/taint", "r")) {
        if (!std::fgets(taint, sizeof(taint), f)) taint[0] = 0;
        std::fclose(f);
    }
    return pidffFaulty(name, major, minor, std::strchr(taint, 'O') != nullptr);
}

NodePtr openNode(const std::string& path) {
    int fd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    const bool writable = fd >= 0;
    if (fd < 0) fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return nullptr;
    auto n = std::make_shared<Node>();
    n->fd = fd;
    n->path = path;
    n->writable = writable;
    std::array<uint8_t, KEY_MAX / 8 + 1> keys{};
    std::array<uint8_t, ABS_MAX / 8 + 1> abs{};
    std::array<uint8_t, INPUT_PROP_MAX / 8 + 1> props{};
    input_id id{};
    char name[256]{}, phys[256]{};
    if (ioctl(fd, EVIOCGID, &id) < 0) return nullptr;
    ioctl(fd, EVIOCGBIT(EV_KEY, keys.size()), keys.data());
    ioctl(fd, EVIOCGBIT(EV_ABS, abs.size()), abs.data());
    ioctl(fd, EVIOCGBIT(EV_FF, n->ff.size()), n->ff.data());
    ioctl(fd, EVIOCGPROP(props.size()), props.data());
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    ioctl(fd, EVIOCGPHYS(sizeof(phys) - 1), phys);
    n->name = name;
    n->vid = id.vendor;
    n->pid = id.product;

    bool joystick = false;
    for (int k = BTN_JOYSTICK; k < BTN_DIGI; ++k) joystick |= bit(keys, k);
    for (int k = BTN_TRIGGER_HAPPY1; k <= BTN_TRIGGER_HAPPY40; ++k) joystick |= bit(keys, k);
    const std::string lower = lowered(n->name);
    // Pedals and handbrakes can be axes only.
    bool anyKey = false, anyAbs = false;
    for (int k = 0; k <= KEY_MAX; ++k) anyKey |= bit(keys, k);
    for (int a = ABS_X; a <= ABS_BRAKE; ++a) anyAbs |= bit(abs, a);
    if (!joystick && !(anyAbs && (!anyKey || lower.find("brake") != std::string::npos || lower.find("pedal") != std::string::npos))) return nullptr;
    if (bit(props, INPUT_PROP_ACCELEROMETER) || bit(props, INPUT_PROP_POINTER) || bit(props, INPUT_PROP_DIRECT) ||
        bit(keys, BTN_TOUCH) || bit(keys, BTN_TOOL_FINGER) || bit(keys, BTN_TOOL_PEN)) return nullptr;
    if (n->vid == kVidOwn && n->pid == kPidOwn) return nullptr;   // our own virtual gamepad

    n->axis.fill(-1);
    const int direct[kAxes] = {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, ABS_THROTTLE, ABS_RUDDER};
    for (int i = 0; i < kAxes; ++i) if (bit(abs, direct[i])) n->axis[static_cast<size_t>(i)] = direct[i];
    for (int code : {ABS_WHEEL, ABS_GAS, ABS_BRAKE})              // no DirectInput name of their own: the first free ones
        if (bit(abs, code)) {
            const auto slot = std::find(n->axis.begin(), n->axis.end(), -1);
            if (slot != n->axis.end()) *slot = code;
        }
    thrustmasterPedals(*n);
    n->hat = bit(abs, ABS_HAT0X) && bit(abs, ABS_HAT0Y);

    // HID buttons 1.. arrive in code order; two gamepad families differ from Windows.
    if (n->vid == kVidSony && bit(keys, BTN_SOUTH) && bit(keys, BTN_MODE)) {
        // Square, cross, circle, triangle (hid-playstation: square 0x134, triangle 0x133).
        n->buttons = {0x134, BTN_SOUTH, BTN_EAST, 0x133, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2,
                      BTN_SELECT, BTN_START, BTN_THUMBL, BTN_THUMBR, BTN_MODE};
    } else {
        for (int k = BTN_JOYSTICK; k <= KEY_MAX; ++k)
            if (bit(keys, k) && k != BTN_MODE) n->buttons.push_back(k);
        for (int k = BTN_MISC; k < BTN_MOUSE; ++k) if (bit(keys, k)) n->buttons.push_back(k);
        if (bit(keys, BTN_MODE)) {
            // A plain joystick numbers all its buttons in order; on a gamepad the guide button comes last.
            if (bit(keys, BTN_JOYSTICK)) n->buttons.insert(std::upper_bound(n->buttons.begin(), n->buttons.end(), BTN_MODE), BTN_MODE);
            else n->buttons.push_back(BTN_MODE);
        }
    }
    if (n->buttons.size() > 128) n->buttons.resize(128);
    for (int e : {FF_CONSTANT, FF_SPRING}) n->motors |= bit(n->ff, e);
    n->pidffFault = n->motors && hasPidffFault(*n);

    // The same controller in the same port keeps its identity.
    const uint64_t place = fnv(std::string(phys) + "|" + n->name);
    n->id = {static_cast<uint32_t>(place), n->vid, n->pid, {}};
    std::memcpy(n->id.Data4, &place, sizeof(place));
    n->openedAt = GetTickCount64();
    return n;
}

// Keyboards and mice, looked at once: closing an input device can take tens of
// milliseconds, and this runs on the wheel's thread every few seconds. A node
// made again, or with other permissions, has another change time.
struct Seen { ino_t inode; int64_t changed; };
std::map<std::string, Seen> g_notOurs;

void refresh() {   // g_lock held
    std::vector<std::string> paths;
    if (DIR* d = opendir("/dev/input")) {
        while (const dirent* e = readdir(d))
            if (!std::strncmp(e->d_name, "event", 5)) paths.push_back(std::string("/dev/input/") + e->d_name);
        closedir(d);
    }
    for (auto& n : g_nodes) {
        char probe[8];
        if (ioctl(n->fd, EVIOCGNAME(sizeof(probe)), probe) < 0) n->gone = true;
    }
    g_nodes.erase(std::remove_if(g_nodes.begin(), g_nodes.end(), [](const NodePtr& n) { return n->gone.load(); }), g_nodes.end());
    std::sort(paths.begin(), paths.end());
    for (const std::string& p : paths) {
        if (std::any_of(g_nodes.begin(), g_nodes.end(), [&](const NodePtr& n) { return n->path == p; })) continue;
        struct stat s{};
        if (stat(p.c_str(), &s) != 0) continue;
        const Seen now{s.st_ino, s.st_ctim.tv_sec * 1000000000LL + s.st_ctim.tv_nsec};
        const auto seen = g_notOurs.find(p);
        if (seen != g_notOurs.end() && seen->second.inode == now.inode && seen->second.changed == now.changed) continue;
        if (NodePtr n = openNode(p)) g_nodes.push_back(std::move(n));
        else if (access(p.c_str(), R_OK) == 0) g_notOurs[p] = now;
    }
}

LONG scaled(const input_absinfo& a) {
    if (a.maximum <= a.minimum) return 0;
    const double t = (static_cast<double>(a.value) - a.minimum) / (static_cast<double>(a.maximum) - a.minimum);
    return static_cast<LONG>(std::clamp(t, 0.0, 1.0) * 65535.0 + 0.5);
}

struct Effect final : IDirectInputEffect {
    Effect(NodePtr n, uint16_t k) : node(std::move(n)), kind(k) { now.id = -1; }
    NodePtr node;
    uint16_t kind;
    ff_effect now{};

    HRESULT SetParameters(const DIEFFECT* e, DWORD flags) override {   // always the whole effect
        if (node->gone) return DIERR_INPUTLOST;
        ff_effect next = now;
        if (!toLinux(kind, *e, next)) return DIERR_GENERIC;
        if (node->pidffFault) keepPidffLimits(next);
        // hid-tmff2 marks every update of a condition as a spring, a damper's
        // too: a changed damper goes up as a new effect instead. Not on other
        // drivers: hid-pidff makes effects slowly, and before Linux 7.2 gives
        // later updates the type of the last one made.
        const int old = now.id;
        const bool renew = node->vid == kVidThrustmaster && kind == FF_DAMPER && old >= 0 && std::memcmp(&next, &now, sizeof(now)) != 0;
        if (renew) next.id = -1;
        int r;
        do r = ioctl(node->fd, EVIOCSFF, &next); while (r < 0 && errno == EINTR);
        if (r < 0) return DIERR_GENERIC;
        now = next;
        if (renew) { node->stop(old); ioctl(node->fd, EVIOCRMFF, old); }
        return !(flags & DIEP_START) || node->start(now.id) ? DI_OK : DIERR_GENERIC;
    }
    HRESULT Stop() override { if (now.id >= 0) node->stop(now.id); return DI_OK; }
    ULONG Release() override {
        Stop();
        if (now.id >= 0) ioctl(node->fd, EVIOCRMFF, static_cast<int>(now.id));
        delete this;
        return 0;
    }
};

// The wheel driver's own limits (hid-tmff2), in the log: they multiply everything here.
void logDriverLimits(const Node& n) {
    const std::string base = "/sys/class/input/" + n.path.substr(n.path.rfind('/') + 1) + "/device/device/";
    std::string line;
    for (const char* name : {"gain", "spring_level", "damper_level"}) {
        FILE* f = std::fopen((base + name).c_str(), "r");
        if (!f) continue;
        int v = 0;
        if (std::fscanf(f, "%d", &v) == 1) {
            if (!std::strcmp(name, "gain")) v = static_cast<int>(v * 100L / 65535);
            line += (line.empty() ? "" : ", ") + std::string(name) + " " + std::to_string(v) + "%";
        }
        std::fclose(f);
    }
    if (!line.empty()) hostLog("wheel driver limits: " + line);
}

struct Device final : IDirectInputDevice8W {
    explicit Device(NodePtr n) : node(std::move(n)) {}
    NodePtr node;
    bool acquired = false, fresh = false, forces = false;
    DIJOYSTATE2 state{};

    HRESULT SetDataFormat(const DIDATAFORMAT*) override { return DI_OK; }
    HRESULT GetCapabilities(DIDEVCAPS* caps) override {
        caps->dwFlags = node->motors && node->writable ? DIDC_FORCEFEEDBACK : 0;
        if (node->motors && !node->writable) hostLog(node->name + " has motors, but this user may not write to " + node->path + ": no force feedback.");
        return DI_OK;
    }
    HRESULT SetCooperativeLevel(HWND, DWORD level) override {
        forces = level & DISCL_EXCLUSIVE;
        if (forces) logDriverLimits(*node);
        return DI_OK;
    }
    HRESULT SetProperty(DiProperty which, const DIPROPHEADER* value) override {
        if (which == DIPROP_RANGE) return DI_OK;
        if (!forces) return DIERR_UNSUPPORTED;
        const double v = std::clamp(reinterpret_cast<const DIPROPDWORD*>(value)->dwData / 10000.0, 0.0, 1.0);
        const int code = which == DIPROP_FFGAIN ? FF_GAIN : FF_AUTOCENTER;
        return bit(node->ff, code) && node->send(code, static_cast<int>(v * 0xFFFF)) ? DI_OK : DIERR_UNSUPPORTED;
    }
    HRESULT SetEventNotification(HANDLE) override { return DI_OK; }   // waitForInput watches every acquired device
    HRESULT Acquire() override {
        std::lock_guard<std::mutex> lock(g_lock);
        if (node->gone) return DIERR_INPUTLOST;
        if (!acquired) g_acquired.push_back(node);
        acquired = true;
        fresh = false;
        return DI_OK;
    }
    HRESULT Unacquire() override {
        if (forces) {                                                  // leave the wheel as other games expect it
            node->stopAll();
            if (bit(node->ff, FF_GAIN)) node->send(FF_GAIN, 0xFFFF);
            forces = false;
        }
        std::lock_guard<std::mutex> lock(g_lock);
        const auto at = std::find(g_acquired.begin(), g_acquired.end(), node);
        if (acquired && at != g_acquired.end()) g_acquired.erase(at);
        acquired = false;
        return DI_OK;
    }
    HRESULT Poll() override {
        if (node->gone) return DIERR_INPUTLOST;
        if (!acquired) return DIERR_NOTACQUIRED;
        input_event events[64];
        for (;;) {
            const ssize_t n = read(node->fd, events, sizeof(events));
            if (n > 0) { fresh = false; if (n == sizeof(events)) continue; break; }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && errno == EAGAIN) break;
            node->gone = true;
            return DIERR_INPUTLOST;
        }
        if (fresh) return DI_OK;
        return update() ? DI_OK : DIERR_INPUTLOST;
    }
    HRESULT GetDeviceState(DWORD size, void* out) override {
        if (!acquired || size != sizeof(state)) return DIERR_GENERIC;
        if (!fresh && !update()) return DIERR_INPUTLOST;
        std::memcpy(out, &state, sizeof(state));
        return DI_OK;
    }
    HRESULT CreateEffect(const GUID& guid, const DIEFFECT* e, IDirectInputEffect** out, void*) override {
        *out = nullptr;
        const uint16_t kind = IsEqualGUID(guid, GUID_Spring) ? FF_SPRING : IsEqualGUID(guid, GUID_Damper) ? FF_DAMPER :
                              IsEqualGUID(guid, GUID_Sine) ? FF_SINE : 0;
        if (!forces || !kind || !bit(node->ff, kind) || (kind == FF_SINE && !bit(node->ff, FF_PERIODIC))) return DIERR_UNSUPPORTED;
        auto* made = new Effect(node, kind);
        const HRESULT hr = made->SetParameters(e, 0);                  // on the wheel, not playing
        if (FAILED(hr)) { made->Release(); return hr; }
        *out = made;
        return DI_OK;
    }
    HRESULT SendForceFeedbackCommand(DWORD command) override {
        if (!forces || command != DISFFC_STOPALL) return DIERR_UNSUPPORTED;
        node->stopAll();
        return DI_OK;
    }
    ULONG Release() override { Unacquire(); delete this; return 0; }

    // The whole state from the kernel, so a dropped event cannot leave a button stuck.
    bool update() {
        DIJOYSTATE2 s{};
        LONG* const axes[kAxes] = {&s.lX, &s.lY, &s.lZ, &s.lRx, &s.lRy, &s.lRz, &s.rglSlider[0], &s.rglSlider[1]};
        std::array<uint8_t, KEY_MAX / 8 + 1> keys{};
        bool ok = ioctl(node->fd, EVIOCGKEY(keys.size()), keys.data()) >= 0;
        for (size_t i = 0; ok && i < kAxes; ++i) {
            input_absinfo a{};
            if (node->axis[i] >= 0 && (ok = node->abs(node->axis[i], a))) *axes[i] = scaled(a);
        }
        for (DWORD& p : s.rgdwPOV) p = 0xFFFFFFFFu;
        input_absinfo x{}, y{};
        if (ok && node->hat && (ok = node->abs(ABS_HAT0X, x) && node->abs(ABS_HAT0Y, y))) {
            static const int angle[3][3] = {{31500, 0, 4500}, {27000, -1, 9000}, {22500, 18000, 13500}};
            const auto sign = [](int v) { return v < 0 ? 0 : v > 0 ? 2 : 1; };
            s.rgdwPOV[0] = static_cast<DWORD>(angle[sign(y.value)][sign(x.value)]);
        }
        if (!ok) { node->gone = true; return false; }
        for (size_t b = 0; b < node->buttons.size(); ++b) s.rgbButtons[b] = bit(keys, node->buttons[b]) ? 0x80 : 0;
        state = s;
        fresh = true;
        return true;
    }
};

struct DirectInput final : IDirectInput8W {
    HRESULT EnumDevices(DWORD, DIENUMDEVICESCALLBACKW each, void* arg, DWORD) override {
        std::vector<DIDEVICEINSTANCEW> list;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            refresh();
            for (const NodePtr& n : g_nodes) {
                if (!n->ready()) continue;
                DIDEVICEINSTANCEW d{};
                d.guidInstance = n->id;
                d.guidProduct.Data1 = static_cast<uint32_t>(n->pid) << 16 | n->vid;
                wcsncpy_s(d.tszProductName, widen(n->name).c_str(), _TRUNCATE);
                list.push_back(d);
            }
        }
        for (const auto& d : list) if (each(&d, arg) != DIENUM_CONTINUE) break;
        return DI_OK;
    }
    HRESULT CreateDevice(const GUID& instance, IDirectInputDevice8W** out, void*) override {
        std::lock_guard<std::mutex> lock(g_lock);
        for (const NodePtr& n : g_nodes)
            if (!n->gone && IsEqualGUID(n->id, instance)) { *out = new Device(n); return DI_OK; }
        *out = nullptr;
        return DIERR_GENERIC;
    }
    ULONG Release() override { return 0; }
};

}  // namespace

void waitForInput(int eventFd, int ms) {
    std::vector<NodePtr> nodes;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        nodes = g_acquired;
    }
    std::vector<pollfd> fds;
    if (eventFd >= 0) fds.push_back({eventFd, POLLIN, 0});
    for (const NodePtr& n : nodes) if (!n->gone) fds.push_back({n->fd, POLLIN, 0});
    if (poll(fds.data(), fds.size(), ms) <= 0) return;
    uint64_t count;
    if (eventFd >= 0 && fds[0].revents && read(eventFd, &count, sizeof(count)) < 0) {}   // auto-reset
}

std::string ignoredPads(const std::string& already) {
    std::string out = already;
    const auto add = [&](uint16_t vid, uint16_t pid) {
        char id[16];
        std::snprintf(id, sizeof(id), "0x%04x/0x%04x", vid, pid);
        if (out.find(id) == std::string::npos) out += (out.empty() ? "" : ",") + std::string(id);
    };
    add(0x044F, 0xB66E); add(0x044F, 0xB66D); add(0x044F, 0xB660); add(0x1021, 0x1888);
    for (const SimDeviceId& d : kSimDevices) add(static_cast<uint16_t>(d.vid), static_cast<uint16_t>(d.pid));
    for (const WheelId& w : kSimWheels) add(w.vid, w.pid);
    std::lock_guard<std::mutex> lock(g_lock);
    refresh();
    for (const NodePtr& n : g_nodes) {
        bool sim = n->motors || n->vid == kVidThrustmaster;
        for (const char* word : {"pedal", "shifter", "handbrake", "conspit"}) sim |= lowered(n->name).find(word) != std::string::npos;
        if (sim) add(n->vid, n->pid);
    }
    return out;
}

}  // namespace wb::lnx

HRESULT DirectInput8Create(HMODULE, DWORD, const GUID&, void** out, void*) {
    static wb::lnx::DirectInput one;
    *out = static_cast<IDirectInput8W*>(&one);
    return DI_OK;
}

UINT GetRawInputDeviceList(RAWINPUTDEVICELIST* list, UINT* count, UINT) {
    using namespace wb::lnx;
    std::lock_guard<std::mutex> lock(g_lock);
    refresh();
    std::vector<HANDLE> ready;
    for (const NodePtr& n : g_nodes) if (n->ready()) ready.push_back(n.get());
    const UINT n = static_cast<UINT>(ready.size());
    if (!list) { *count = n; return 0; }
    if (*count < n) { *count = n; return static_cast<UINT>(-1); }
    for (UINT i = 0; i < n; ++i) list[i] = {ready[i], 0};
    return n;
}
