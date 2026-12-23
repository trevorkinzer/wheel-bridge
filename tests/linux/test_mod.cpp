// The built mod from start to shutdown: a stand-in PengVIn (fibers, natives,
// overlay) loads WheelBridge.so, a uinput wheel is turned, and the virtual
// gamepad that comes out is read back through evdev.
//
//   test_mod <WheelBridge.so> <WheelBridge.ini> [seconds to keep driving with the real wheel]
//   test_mod <wheel-bridge.so> <WheelBridge.ini> onefile     the build with its files inside
//   test_mod <WheelBridge.so> <WheelBridge.ini> rig          a base, pedals, shifter, handbrake and rim of five makers
//   test_mod <WheelBridge.so> <WheelBridge.ini> base         a base with pedals wired to it, then USB pedals are plugged in
//
// The devices really plugged in are hidden from the mod, except with seconds.
// With the third argument no made-up wheel is used: the first real one drives,
// and the gamepad's state is printed. Its motors stay off.
#include "FakeGame.h"
#include "FakeWheel.h"

#include <pengvin_mod.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <linux/uinput.h>
#include <sstream>
#include <string>
#include <sys/ioctl.h>
#include <sys/utsname.h>
#include <cstdarg>
#include <ucontext.h>
#include <unistd.h>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

// Stands in front of libc's for the mod too: only made-up controllers exist.
static bool g_hideReal = false;
extern "C" __attribute__((visibility("default"))) int open(const char* path, int flags, ...) {
    using Open = int (*)(const char*, int, ...);
    static const Open libc = reinterpret_cast<Open>(dlsym(RTLD_NEXT, "open"));
    va_list more;
    va_start(more, flags);
    const int fd = libc(path, flags, flags & (O_CREAT | O_TMPFILE) ? va_arg(more, int) : 0);
    va_end(more);
    if (fd < 0 || !g_hideReal || std::strncmp(path, "/dev/input/", 11)) return fd;
    char name[64]{};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    if (!std::strncmp(name, "WB Test", 7) || !std::strcmp(name, "Wheel Bridge")) return fd;
    close(fd);
    errno = ENOENT;
    return -1;
}

// --- The stand-in PengVIn ---------------------------------------------------
static ucontext_t g_main, g_fiber;
static pengvin_fiber_fn g_entry;
static bool g_inFiber = false, g_inCar = false;
static float g_speed = 10, g_turn = 0;      // m/s; deg/s, turning left positive
static double g_heading = 0.05;            // radians, 0 to 2 pi, as the game gives it
static int g_texts = 0, g_rects = 0, g_images = 0, g_blocks = 0;
static std::string g_log;

static uint64_t spawn(uintptr_t, pengvin_fiber_fn f, uintptr_t) {
    static std::vector<char> stack(1 << 20);
    g_entry = f;
    getcontext(&g_fiber);
    g_fiber.uc_stack.ss_sp = stack.data();
    g_fiber.uc_stack.ss_size = stack.size();
    g_fiber.uc_link = &g_main;
    makecontext(&g_fiber, reinterpret_cast<void (*)()>(+[] { g_entry(0); }), 0);
    return 1;
}
static bool waitFiber(uintptr_t, double) {
    if (!g_inFiber) return false;
    swapcontext(&g_fiber, &g_main);
    return true;
}
static void toFloat(uint64_t& cell, float a, float b = 0) { const float v[2] = {a, b}; std::memcpy(&cell, v, 8); }
static bool exists(uint64_t id) {
    for (uint64_t k : {0x6471F11FF69D8A77ull, 0x124601077D955A79ull, 0x4C80A64DFE011982ull, 0xE5D157829F6B52FEull,
                       0x8F49AC9944BF22DDull, 0x5ACC207E04945AEFull, 0x91D0AAF83DCF226Aull, 0x95BE623A0D24F67Eull}) if (id == k) return true;
    return false;
}
static bool invoke(uint64_t id, const uint64_t*, size_t, uint64_t* r, size_t) {
    if (!g_inFiber || !exists(id)) return false;
    if (id == 0x6471F11FF69D8A77ull) r[0] = 1;                       // player
    else if (id == 0x124601077D955A79ull) r[0] = g_inCar;            // sitting in a vehicle
    else if (id == 0x4C80A64DFE011982ull) r[0] = !g_inCar;           // on foot
    else if (id == 0xE5D157829F6B52FEull) r[0] = g_inCar ? 2 : 0;    // the vehicle
    else if (id == 0x8F49AC9944BF22DDull) r[0] = g_inCar ? 1 : 0;    // its driver
    else if (id == 0x5ACC207E04945AEFull) toFloat(r[0], g_speed);    // speed
    else if (id == 0x95BE623A0D24F67Eull) toFloat(r[0], 0, g_speed); // speed vector
    else if (id == 0x91D0AAF83DCF226Aull) toFloat(r[0], static_cast<float>(g_heading));
    return true;
}

struct Mod {
    pengvin_host_api_t host{};
    pengvin_mod_callbacks_t cb{};
    std::string dir;
    uint32_t frame = 0;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    void tick(int ms) {
        pengvin_overlay_t o{};
        o.size = sizeof(o); o.width = 1920; o.height = 1080;
        o.rect = [](uintptr_t, float, float, float, float, float, float, float, float, float) { ++g_rects; };
        o.text = [](uintptr_t, float, float, pengvin_utf8_t, float, float, float, float, float, int32_t) { ++g_texts; };
        o.measure = [](uintptr_t, pengvin_utf8_t s, float scale, float* w, float*) { *w = static_cast<float>(s.len) * 8 * scale; };
        o.image = [](uintptr_t, pengvin_utf8_t, float, float, float, float, float, float, float, float) { ++g_images; return 1; };
        for (int t = 0; t < ms; t += 10) {
            // By the clock: a 10 ms sleep takes longer.
            const auto now = std::chrono::steady_clock::now();
            const double dt = std::min(0.1, std::chrono::duration<double>(now - last).count());
            last = now;
            constexpr double kTurn = 6.283185307179586;
            g_heading = std::fmod(g_heading + g_turn / 360 * kTurn * dt + kTurn, kTurn);
            cb.tick(0, frame++, 0.01, true);
            g_inFiber = true;
            swapcontext(&g_main, &g_fiber);
            g_inFiber = false;
            cb.overlay(0, &o);
            usleep(10000);
        }
    }
    template <class F> bool until(int most, F&& done) {
        for (int t = 0; t < most; t += 50) { if (done()) return true; tick(50); }
        return done();
    }
};

static int openPad() {
    for (int i = 0; i < 1024; ++i) {   // the 33rd device and up are event256 and on
        const std::string p = "/dev/input/event" + std::to_string(i);
        const int fd = open(p.c_str(), O_RDWR | O_NONBLOCK);
        if (fd < 0) continue;
        char name[64]{};
        ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
        if (!std::strcmp(name, "Wheel Bridge")) return fd;
        close(fd);
    }
    return -1;
}
static int axis(int fd, int code) { input_absinfo a{}; return ioctl(fd, EVIOCGABS(static_cast<unsigned>(code)), &a) < 0 ? -99999 : a.value; }

// Simucube 2 Pro, VNM pedals and shifter, Simagic handbrake, Conspit rim. The
// names say nothing on purpose, except the rim's, whose ids are not known.
struct Rig {
    Wheel base;
    Gadget pedals, shifter, brake, rim;
    static constexpr const char* kFirst[] = {"Centering=95", "RollingReturn=95", "FullForceAngle=40", "FullCenteringSpeedKmh=75", "Stiffness=30",
        "Damper=50", "GripLoss=90", "CounterSteer=70", "Rumble=20", "KerbKicks=25", "FrontThump=30", "RearVibration=20", "ExtensionLight=35",
        "SuspensionTexture=20", "SurfaceFeel=30", "WetRoads=30", "RoadTexture=33"};   // the last: the driver's own, set in main
    bool open() {
        base.simucube = true;
        utsname u{};
        int major = 0, minor = 0;
        uname(&u);
        std::sscanf(u.release, "%d.%d", &major, &minor);
        base.signedLeft = major > 7 || (major == 7 && minor >= 1);
        // The pedals and handbrake have no button in reality: then only the udev rule in packaging/linux gives access.
        return base.open("WB Test Base") && pedals.open("WB Test A", 0x0483, 0xA3DF, {ABS_X, ABS_Y, ABS_Z}, 4) &&
               shifter.open("WB Test B", 0x0483, 0xA3D7, {}, 16) && brake.open("WB Test C", 0x3670, 0x0A04, {ABS_X}, 4) &&
               rim.open("WB Test Conspit 310", 0x1FC9, 0x0001, {}, 32);
    }
    template <class Log> void drive(Mod& m, Log&& log) {
        const auto said = [&](const char* s) { return log().find(s) != std::string::npos; };
        base.rest();
        CHECK(m.until(9000, [&] { return said("Input devices ready.") && said("Pedals: 'WB Test A'"); }));   // silent pedals show up after 3 s
        CHECK(said("Pedal profile Simucube"));
        CHECK(said("'WB Test B' VID=0x0483 PID=0xA3D7 (its buttons are 64"));
        CHECK(said("'WB Test Conspit 310' VID=0x1FC9 PID=0x0001 (its buttons are 128"));
        CHECK(said("'WB Test C' VID=0x3670 PID=0x0A04 (its buttons are 192 and up, a handbrake"));
        const std::string hidden = getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");
        for (const char* id : {"0x16d0/0x0d60", "0x0483/0xa3df", "0x0483/0xa3d7", "0x3670/0x0a04", "0x1fc9/0x0001"})
            CHECK(hidden.find(id) != std::string::npos);
        m.tick(1000);
        CHECK(base.gain == 13107);                  // 20 %, though the settings said 100
        std::ostringstream ini;
        ini << std::ifstream(m.dir + "/WheelBridge.ini").rdbuf();
        CHECK(ini.str().find("\nStrength=20") != std::string::npos && ini.str().find("StrengthLowered=1") != std::string::npos);
        for (const char* s : kFirst)
            if (ini.str().find("\n" + std::string(s) + "\n") == std::string::npos) { std::printf("not in the INI: %s\n", s); ++failures; }

        const int pad = openPad();
        CHECK(pad >= 0);
        const auto down = [&](int code) {
            std::array<uint8_t, KEY_MAX / 8 + 1> keys{};
            ioctl(pad, EVIOCGKEY(keys.size()), keys.data());
            return (keys[static_cast<size_t>(code / 8)] >> (code % 8) & 1) != 0;
        };
        CHECK(axis(pad, ABS_X) == 0 && axis(pad, ABS_RZ) == 0 && axis(pad, ABS_Z) == 0);
        pedals.set(EV_ABS, ABS_X, 4095); m.tick(200);
        CHECK(axis(pad, ABS_RZ) > 900 && axis(pad, ABS_Z) == 0);
        pedals.set(EV_ABS, ABS_X, 0); pedals.set(EV_ABS, ABS_Y, 4095); m.tick(200);
        CHECK(axis(pad, ABS_Z) > 900 && axis(pad, ABS_RZ) == 0);
        pedals.set(EV_ABS, ABS_Y, 0); m.tick(200);
        CHECK(!down(BTN_EAST) && !down(BTN_SOUTH));
        rim.set(EV_KEY, BTN_JOYSTICK + 5, 1); m.tick(200);
        CHECK(down(BTN_EAST));
        rim.set(EV_KEY, BTN_JOYSTICK + 5, 0); shifter.set(EV_KEY, BTN_JOYSTICK + 2, 1); m.tick(200);
        CHECK(!down(BTN_EAST) && down(BTN_START));
        shifter.set(EV_KEY, BTN_JOYSTICK + 2, 0);
        brake.set(EV_ABS, ABS_X, 4095); m.tick(300);
        CHECK(down(BTN_SOUTH));
        brake.set(EV_ABS, ABS_X, 0); m.tick(300);
        CHECK(!down(BTN_SOUTH));

        const auto pullAt = [&](int x) { base.set(EV_ABS, ABS_X, x); m.tick(700); return base.pull(); };
        g_speed = 40;
        const double right = pullAt(64000); const double left = pullAt(1536);
        std::printf("pull when turned right %.4f, left %.4f\n", right, left);
        CHECK(right < -0.05 && left > 0.05 && std::fabs(left + right) < 0.02);
        const int before = base.made;
        for (float v : {0.0f, 1.0f, 2.0f, 3.0f, 20.0f}) { g_speed = v; m.tick(200); }
        CHECK(base.made == before && base.wrongType == 0 && base.damperUpdates > 0);   // hid-pidff: updated in place
        base.set(EV_ABS, ABS_X, 32768);
        close(pad);
    }
};

// A VRS base, its settings not in the INI (as after an update), with pedals
// wired to it. Then Heusinkveld pedals are plugged in and take over.
// First the base's driver comes up without force feedback.
template <class Log> static void driveBase(Mod& m, Wheel& base, Log&& log) {
    const auto said = [&](const char* s) { return log().find(s) != std::string::npos; };
    {
        Wheel mute;
        mute.vid = base.vid; mute.pid = base.pid; mute.motors = false;
        CHECK(mute.open("WB Test Base"));
        usleep(300000);
        mute.rest();
        CHECK(m.until(9000, [&] { return said("no force feedback."); }));
        m.tick(1500);
        std::ostringstream ini;
        ini << std::ifstream(m.dir + "/WheelBridge.ini").rdbuf();
        CHECK(ini.str().find("\nStrength=20") != std::string::npos);
        CHECK(ini.str().find("StrengthLowered=1") == std::string::npos);   // not felt yet: the next start is low again
    }
    m.tick(500);
    CHECK(base.open("WB Test Base"));
    usleep(300000);
    base.rest();
    CHECK(m.until(9000, [&] { return said("force feedback on"); }));
    CHECK(said("VID=0x0483 PID=0xA355, force feedback on") && said("Pedal profile VRS"));
    const std::string hidden = getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");
    for (const char* id : {"0x0483/0xa355", "0x30b7/0x1001"}) CHECK(hidden.find(id) != std::string::npos);
    m.tick(1000);
    CHECK(base.gain == 13107);                      // 20 %
    std::ostringstream ini;
    ini << std::ifstream(m.dir + "/WheelBridge.ini").rdbuf();
    const size_t own = ini.str().find("[Profile.VRS]");
    CHECK(own != std::string::npos && ini.str().find("StrengthLowered=1", own) != std::string::npos);
    CHECK(ini.str().find("\nRollingReturn=55") != std::string::npos && ini.str().find("\nFullForceAngle=90") != std::string::npos);

    const int pad = openPad();
    CHECK(pad >= 0);
    base.set(EV_ABS, ABS_Y, 0); m.tick(200);
    CHECK(axis(pad, ABS_RZ) > 900 && axis(pad, ABS_Z) == 0);
    base.set(EV_ABS, ABS_Y, 1023); m.tick(200);
    CHECK(axis(pad, ABS_RZ) == 0);

    Gadget pedals;
    CHECK(pedals.open("WB Test A", 0x30B7, 0x1001, {ABS_Y, ABS_RZ, ABS_THROTTLE}, 4));   // buttons: see Rig
    CHECK(m.until(12000, [&] { return said("Pedals: 'WB Test A' VID=0x30B7 PID=0x1001."); }));
    m.tick(500);
    CHECK(axis(pad, ABS_RZ) == 0 && axis(pad, ABS_Z) == 0);
    base.set(EV_ABS, ABS_Y, 0); m.tick(200);
    CHECK(axis(pad, ABS_RZ) == 0);                  // the base's own no longer count
    pedals.set(EV_ABS, ABS_Y, 4095); m.tick(200);
    CHECK(axis(pad, ABS_RZ) > 900 && axis(pad, ABS_Z) == 0);
    pedals.set(EV_ABS, ABS_Y, 0); pedals.set(EV_ABS, ABS_RZ, 4095); m.tick(200);
    CHECK(axis(pad, ABS_Z) > 900 && axis(pad, ABS_RZ) == 0);
    close(pad);
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const bool rig = argc > 3 && !std::strcmp(argv[3], "rig");
    const bool baseOnly = argc > 3 && !std::strcmp(argv[3], "base");
    const int real = argc > 3 ? std::atoi(argv[3]) : 0;
    const bool oneFile = argc > 3 && !std::strcmp(argv[3], "onefile");
    FakeGame::refuse = argc > 3 && !std::strcmp(argv[3], "nohook");   // another build or mod: the gearbox code differs
    g_hideReal = !real;
    if (access("/dev/uinput", R_OK | W_OK) != 0) { std::printf("skipped: no access to /dev/uinput\n"); return 77; }

    namespace fs = std::filesystem;
    char temp[] = "/tmp/wb-mod-XXXXXX";
    if (!mkdtemp(temp)) return 1;
    Mod m;
    m.dir = temp;
    {
        std::ifstream in(argv[2]);
        std::ofstream out(m.dir + "/WheelBridge.ini");
        bool wheel = false, forces = false, simucube = false;
        for (std::string l; std::getline(in, l);) {
            if (l[0] == '[') { wheel = l.rfind("[Wheel]", 0) == 0; forces = l.rfind("[ForceFeedback]", 0) == 0; }
            if (!real && wheel && l.rfind("NameContains=", 0) == 0) l = rig || baseOnly ? "NameContains=" : "NameContains=WB Test";
            if (real && l.rfind("Enabled=", 0) == 0 && forces) l = "Enabled=0";   // never move a real wheel from a test
            if (!real && wheel && l.rfind("PauseForController=", 0) == 0) l = "PauseForController=0";
            if (l[0] == '[') simucube = l.rfind("[Profile.Simucube]", 0) == 0;
            if (rig && simucube && l.rfind("ThrottleAxis=", 0) == 0) l = "ThrottleAxis=X";   // as Calibrate pedals leaves them
            if (rig && simucube && l.rfind("BrakeAxis=", 0) == 0) l = "BrakeAxis=Y";
            if (rig && l.rfind("RoadTexture=", 0) == 0) l = "RoadTexture=33";
            out << l << '\n';
        }
        // The stick on wheel buttons: 1st-3rd on 0-2, reverse on 7; manual/automatic on 12.
        if (rig) out << "\n[Buttons.Simucube.1]\nA=-1\nB=133\nStart=66\n";
        else if (!real) out << "\n[Buttons.Thrustmaster.1]\nA=-1\nShifter1=0\nShifter2=1\nShifter3=2\nShifterR=7\nToggleButton=12\n"
                          "WheelDpad=1\nx=257\nShiftUpButton=4\nShiftDownButton=5\nShiftUpButton2=259\nShiftDownButton2=6\nRadioNext=4\nRadioPrevious=5\nRadioPower=6\n"
                          "[Learned]\nYawSign=1\n";   // learned wrongly from radians read as degrees
    }

    const fs::path repo = fs::absolute(argv[2]).parent_path().parent_path();
    if (!oneFile) fs::create_directory(m.dir + "/WheelBridge");
    if (!oneFile) for (const char* assets : {"skins", "menu", "sounds"}) fs::create_symlink(repo / assets, m.dir + "/WheelBridge/" + assets);

    pengvin_host_api_t& h = m.host;
    h.abi_version = PENGVIN_MOD_ABI_VERSION;
    h.size = sizeof(h);
    h.title_base = FakeGame::kBase;
    h.title_timestamp = 1;
    const std::string nowhere = m.dir + "/not-this-folder";   // each build must use the right one
    const pengvin_utf8_t home{reinterpret_cast<const uint8_t*>(m.dir.data()), m.dir.size()},
                         wrong{reinterpret_cast<const uint8_t*>(nowhere.data()), nowhere.size()};
    h.mod_dir = oneFile ? wrong : home;
    h.data_dir = oneFile ? home : wrong;
    h.log = [](uintptr_t, pengvin_log_level_t, pengvin_utf8_t s) { std::printf("[host] %.*s\n", static_cast<int>(s.len), s.data); };
    h.toast = [](uintptr_t, pengvin_utf8_t s, uint32_t) { std::printf("[toast] %.*s\n", static_cast<int>(s.len), s.data); };
    h.natives.exists = exists;
    h.natives.invoke = invoke;
    h.natives.on_script_thread = [] { return g_inFiber; };
    h.memory.read = FakeGame::read;
    h.hooks.stage_entry = FakeGame::stageEntry;
    h.memory_ext.output_size = [](uintptr_t, uint32_t* w, uint32_t* hh) { *w = 1920; *hh = 1080; };
    h.input.block_title = [](uintptr_t, uint32_t) { ++g_blocks; };
    h.input.is_key_down = [](uint8_t) { return false; };
    h.input_ext.block_key = [](uintptr_t, uint8_t) {};
    h.audio.clip_play_file = [](uintptr_t, uint32_t, pengvin_utf8_t, float) { return true; };
    h.fibers = {0, spawn, nullptr, waitFiber};
    m.cb.size = sizeof(m.cb);

    Rig five;
    if (rig && !five.open()) { std::printf("skipped: uinput refused the test devices\n"); return 77; }
    if (rig) usleep(300000);
    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) { std::printf("%s\n", dlerror()); return 1; }
    auto entry = reinterpret_cast<pengvin_mod_entry_fn>(dlsym(lib, PENGVIN_MOD_ENTRY_SYMBOL));
    if (!entry) return 1;
    CHECK(!entry(&h, &m.cb));                       // another game build: refused
    h.title_timestamp = 1794606036;
    if (!entry(&h, &m.cb)) { std::printf("FAIL: the mod refused to start\n"); return 1; }

    CHECK(!fs::exists(nowhere));
    if (oneFile) for (const char* f : {"/WheelBridge/skins/racing/skin.ini", "/WheelBridge/menu/neon/theme.ini", "/WheelBridge/sounds", "/LICENSE"})
        CHECK(fs::exists(m.dir + f));

    bool stopped = false;
    if (real) {
        g_inCar = true;
        int pad = -1;
        for (int t = 0; t < real * 5; ++t) {
            m.tick(200);
            if (pad < 0) pad = openPad();
            if (pad >= 0) std::printf("steer %6d  throttle %4d  brake %4d\n", axis(pad, ABS_X), axis(pad, ABS_RZ), axis(pad, ABS_Z));
        }
        if (pad >= 0) close(pad);
    } else if (rig) {
        g_inCar = true;
        five.drive(m, [&] { std::ostringstream o; o << std::ifstream(m.dir + "/WheelBridge.log").rdbuf(); return o.str(); });
    } else if (baseOnly) {
        Wheel w;
        w.vid = 0x0483; w.pid = 0xA355;
        g_inCar = true;
        driveBase(m, w, [&] { std::ostringstream o; o << std::ifstream(m.dir + "/WheelBridge.log").rdbuf(); return o.str(); });
    } else {
        Wheel w;
        if (!w.open()) { std::printf("skipped: uinput refused the test wheel\n"); return 77; }
        g_inCar = true;
        m.tick(2500);
        const auto log = [&] { std::ostringstream o; o << std::ifstream(m.dir + "/WheelBridge.log").rdbuf(); return o.str(); };
        CHECK(log().find("WB Test") == std::string::npos);   // silent since plugged in: zeros are not a position
        w.rest();
        CHECK(m.until(4000, [&] { return log().find("WB Test") != std::string::npos; }));
        m.tick(1000);
        const int pad = openPad();
        CHECK(pad >= 0);
        const auto button = [&](int b, bool down, int ms = 250) { w.set(EV_KEY, BTN_JOYSTICK + b, down); m.tick(ms); };
        if (FakeGame::refuse) {
            button(12, true); button(12, false, 500);
            CHECK(log().find("manual gearbox unavailable") != std::string::npos && log().find("Gearbox: manual.") == std::string::npos);
            w.set(EV_ABS, ABS_Y, 0); m.tick(200);
            CHECK(axis(pad, ABS_RZ) > 900);         // the rest still drives
            close(pad);
        } else if (pad >= 0) {
            CHECK(axis(pad, ABS_X) == 0 && axis(pad, ABS_RZ) == 0 && axis(pad, ABS_Z) == 0);
            CHECK(log().find("force feedback on") != std::string::npos && log().find("effects ready") != std::string::npos);
            CHECK(w.gain == 0xFFFF && w.autocenter == 0);   // Strength=100; our own centering only
            w.set(EV_ABS, ABS_X, 60000); m.tick(200);
            CHECK(axis(pad, ABS_X) > 15000);
            m.tick(300);
            CHECK(w.pull() < -0.02 && w.active(FF_DAMPER));   // turned right: pulled back to the left
            w.set(EV_ABS, ABS_X, 5000); m.tick(200);
            CHECK(axis(pad, ABS_X) < -15000);
            m.tick(300);
            CHECK(w.pull() > 0.02);
            // A right turn, across north. No tyre data here, so the cornering
            // weight comes from how fast the heading changes.
            g_speed = 20;
            w.set(EV_ABS, ABS_X, 36000); m.tick(1500);
            const double straight = w.pull();
            g_turn = -20; m.tick(2600);
            const double turning = w.pull();
            g_turn = 0; g_speed = 10;
            std::printf("pull at 72 km/h: straight %.4f, turning %.4f\n", straight, turning);
            CHECK(straight < 0 && turning < straight * 1.4);
            CHECK(log().find("yaw rate is positive turning left") != std::string::npos);   // though an old INI says right
            w.set(EV_ABS, ABS_X, 5000); m.tick(600);
            CHECK(w.longest() <= 300);                        // a dead game lets the wheel go at once
            usleep(1800000);                                  // the game stops ticking (a pause, a hang); the plugin allows it 1.5 s
            CHECK(!w.active(FF_SPRING) && !w.active(FF_DAMPER) && !w.active(FF_PERIODIC));
            m.tick(1500);
            CHECK(w.pull() > 0.02);                           // and back
            w.set(EV_ABS, ABS_X, 32768);
            w.set(EV_ABS, ABS_Y, 0); m.tick(200);
            CHECK(axis(pad, ABS_RZ) > 900 && axis(pad, ABS_Z) == 0);
            w.set(EV_ABS, ABS_Y, 1023);
            w.set(EV_ABS, ABS_RZ, 0); m.tick(200);
            CHECK(axis(pad, ABS_Z) > 900 && axis(pad, ABS_RZ) == 0);
            w.set(EV_ABS, ABS_RZ, 1023); m.tick(100);

            // --- The gearbox, on the game's physics thread ---
            FakeGame game;
            FakeGame::Car &car = game.mine, &other = game.traffic;
            game.start([pad] { return static_cast<float>(axis(pad, ABS_RZ)) / 1023; });   // the game reads the pad
            CHECK(m.until(8000, [&] {                // ours is the one that follows the pedal
                static int n = 0;
                if (++n % 6 == 0) w.set(EV_ABS, ABS_Y, n % 12 ? 800 : 100);
                return log().find("found the car's gearbox") != std::string::npos;
            }));
            w.set(EV_ABS, ABS_Y, 1023); m.tick(200);
            CHECK(car.engaged == 4 && car.drive == 1 && car.lowest == 0 && car.highest == 7);   // automatic: only looking
            button(12, true); button(12, false);
            CHECK(log().find("Gearbox: manual.") != std::string::npos);
            CHECK(car.drive == 3);                   // starts in neutral
            button(1, true);
            CHECK(car.engaged == 2 && car.drive == 1 && car.driveIn == 1);
            button(1, false, 500); CHECK(car.drive == 3);   // the stick between gears, for longer than a shift takes
            button(2, true);
            CHECK(car.engaged == 3 && car.drive == 1);
            w.set(EV_ABS, ABS_THROTTLE, 0); m.tick(250);
            CHECK(car.engaged == 3 && car.drive == 3);   // clutch in
            w.set(EV_ABS, ABS_THROTTLE, 1023); m.tick(250);
            CHECK(car.drive == 1);
            button(2, false);
            button(7, true);
            CHECK(car.engaged != 0 && car.drive == 3);   // reverse at 36 km/h: refused
            g_speed = 0; w.set(EV_ABS, ABS_X, 50000); m.tick(600);   // short of the steering lock, where the endstop begins
            CHECK(std::fabs(w.pull()) < 0.001 && w.active(FF_DAMPER));   // standing still: nothing pulls to the middle
            CHECK(w.damperUpdates == 0);         // though the damping changed with the speed (see devices.cpp)
            w.set(EV_ABS, ABS_X, 32768);
            CHECK(car.engaged == 0 && car.drive == 1);
            button(7, false); g_speed = 10;

            // The D-pad, and the shift paddles on the radio while D-pad left is held.
            const auto padDown = [pad](int code) {
                std::array<uint8_t, KEY_MAX / 8 + 1> keys{};
                ioctl(pad, EVIOCGKEY(keys.size()), keys.data());
                return (keys[static_cast<size_t>(code / 8)] >> (code % 8) & 1) != 0;
            };
            w.set(EV_ABS, ABS_HAT0Y, -1); m.tick(200);
            CHECK(axis(pad, ABS_HAT0Y) == -1 && axis(pad, ABS_HAT0X) == 0);
            w.set(EV_ABS, ABS_HAT0Y, 1); m.tick(200);
            CHECK(axis(pad, ABS_HAT0Y) == 0 && padDown(0x133));   // down has another job: X (0x133), and only that
            w.set(EV_ABS, ABS_HAT0Y, 0); m.tick(200);
            CHECK(!padDown(0x133));
            button(4, true); button(4, false);
            const uint32_t gear = car.engaged;
            CHECK(!padDown(BTN_TR));
            button(4, true); button(4, false);
            CHECK(car.engaged == gear + 1);          // the paddle shifts
            w.set(EV_ABS, ABS_HAT0X, -1); m.tick(300);
            CHECK(axis(pad, ABS_HAT0X) == -1);
            button(4, true);
            CHECK(padDown(BTN_TR) && !padDown(BTN_TL) && car.engaged == gear + 1);
            button(4, false); button(5, true);
            CHECK(padDown(BTN_TL) && !padDown(BTN_TR) && car.engaged == gear + 1);
            button(5, false); button(6, true);
            CHECK(padDown(BTN_SOUTH) && car.engaged == gear + 1);
            button(6, false); button(4, true);
            w.set(EV_ABS, ABS_HAT0X, 0); m.tick(300);   // the radio let go before the paddle
            CHECK(!padDown(BTN_TR) && axis(pad, ABS_HAT0X) == 0 && car.engaged == gear + 1);
            button(4, false);
            CHECK(car.engaged == gear + 1);
            button(5, true); button(5, false);
            CHECK(car.engaged == gear);
            // Second buttons: a D-pad direction, which is then only that, and
            // one that is also the radio's.
            w.set(EV_ABS, ABS_HAT0X, 1); m.tick(250);
            CHECK(car.engaged == gear + 1 && axis(pad, ABS_HAT0X) == 0);
            w.set(EV_ABS, ABS_HAT0X, 0); m.tick(250);
            button(6, true); button(6, false);
            CHECK(car.engaged == gear);
            button(12, true); button(12, false);
            CHECK(log().find("Gearbox: automatic.") != std::string::npos);
            CHECK(car.engaged == 4 && car.drive == 1 && car.lowest == 0 && car.highest == 7);
            CHECK(other.engaged == 4 && other.drive == 1 && other.lowest == 0 && other.highest == 7);
            CHECK(car.badReturns == 0 && other.badReturns == 0);
            CHECK(log().find("running at 300 rad/s") != std::string::npos);   // the engine speed: a stack argument
            game.running = false;

            ff_effect e{};                          // the game's rumble must not hang on the upload
            e.type = FF_RUMBLE; e.id = -1; e.u.rumble.strong_magnitude = 0x4000;
            CHECK(ioctl(pad, EVIOCSFF, &e) >= 0);
            input_event play{};
            play.type = EV_FF; play.code = static_cast<uint16_t>(e.id); play.value = 1;
            CHECK(write(pad, &play, sizeof(play)) == sizeof(play));

            w.set(EV_ABS, ABS_Y, 0); m.tick(100);
            g_inCar = false; m.tick(500);           // out of the car: hands off
            CHECK(axis(pad, ABS_RZ) == 0 && axis(pad, ABS_X) == 0);
            CHECK(!w.active(FF_SPRING) && !w.active(FF_DAMPER) && !w.active(FF_PERIODIC));
            w.set(EV_ABS, ABS_Y, 1023);

            g_texts = 0;
            m.cb.on_key(0, 0xDC, true, 0, 0); m.cb.on_key(0, 0xDC, false, 0, 0);
            m.tick(300);
            CHECK(g_texts + g_images > 50 && g_blocks > 0);   // the menu opened, with its artwork
            CHECK(g_images > 0);
            m.cb.on_key(0, 0xDC, true, 0, 0); m.tick(300);

            g_inCar = true; w.set(EV_ABS, ABS_Y, 0); m.tick(500);
            CHECK(axis(pad, ABS_RZ) > 900);
            w.unplug(); m.tick(500);                // unplugged at full throttle
            const int still = axis(pad, ABS_RZ);
            CHECK(still == 0 || still == -99999);
            close(pad);

            Wheel again;                            // plugged back in, and the game quits mid-corner
            CHECK(again.open());
            again.rest(); m.tick(1000);
            again.set(EV_ABS, ABS_X, 60000);
            CHECK(m.until(8000, [&] { return again.pull() < -0.02; }));
            m.cb.shutdown(0);
            stopped = true;
            usleep(100000);
            CHECK(!again.active(FF_SPRING) && !again.active(FF_DAMPER) && again.effects() == 0 && again.gain == 0xFFFF);
            again.unplug();
        }
    }
    if (!stopped) m.cb.shutdown(0);
    usleep(200000);
    CHECK(openPad() < 0);
    std::ifstream log(m.dir + "/WheelBridge.log");
    std::printf("--- WheelBridge.log\n%s", (std::ostringstream() << log.rdbuf()).str().c_str());
    std::error_code ignored;
    fs::remove_all(m.dir, ignored);
    std::printf(failures ? "%d failure(s)\n" : "mod: ok\n", failures);
    std::fflush(stdout);
    _exit(failures ? 1 : 0);                        // the mod's pause watcher never ends, as in the game
}
