// The game's gearbox update as PengVIn's entry hook presents it: a physics
// thread updates the player's car and one of the traffic, calling the staged
// callbacks with the registers and stack of a Windows x64 call.
#pragma once
#include <pengvin_mod.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <sys/uio.h>
#include <thread>
#include <unistd.h>
#include <vector>

struct FakeGame {
    static constexpr uintptr_t kBase = 0x140000000, kGearboxUpdate = kBase + 0x5199c60;
    inline static pengvin_hook_callback_fn before = nullptr, after = nullptr;
    inline static uintptr_t user = 0;
    inline static const uint64_t* gate = nullptr;
    inline static bool refuse = false;

    static bool stageEntry(uintptr_t, uintptr_t at, const uint8_t* expected, size_t n, pengvin_hook_callback_fn b,
                           pengvin_hook_callback_fn a, uintptr_t u, const uint64_t* g) {
        static const uint8_t code[8] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54};
        if (refuse || at != kGearboxUpdate || n != 8 || std::memcmp(expected, code, 8) != 0) return false;
        before = b; after = a; user = u; gate = g;
        return true;
    }
    static bool read(uintptr_t at, uint8_t* out, size_t n) {   // fails on a bad address, as PengVIn's does
        const iovec to{out, n}, from{reinterpret_cast<void*>(at), n};
        return process_vm_readv(getpid(), &to, 1, &from, 1, 0) == static_cast<ssize_t>(n);
    }

    struct Car {
        std::vector<uint8_t> object = std::vector<uint8_t>(0x20000), box = std::vector<uint8_t>(0x1000);
        float ratios[8] = {-3.2f, 3.3f, 2.1f, 1.5f, 1.2f, 1.0f, 0.8f, 0.7f};
        std::atomic<int> engaged{0}, driveIn{0}, drive{0}, lowest{0}, highest{0}, badReturns{0};   // as the game sees them
        int& at(size_t off) { return *reinterpret_cast<int*>(box.data() + off); }
        uint8_t* self() { return object.data() + 0x8000; }
        Car() {
            const float* r = ratios;
            uint8_t* const b = box.data();
            std::memcpy(b + 0x28, &r, 8);
            std::memcpy(self() + 0x2A8, &b, 8);
            at(0x50) = 1;                        // drive: normal
            at(0xc4) = at(0xcc) = 2;             // engaged, wanted
            at(0xd4) = 8; at(0xd8) = 7; at(0xdc) = 0;   // gears, highest and lowest allowed
            at(0xe4) = 0; at(0xe8) = 1;          // reverse, first
        }
        void update(float throttle) {
            alignas(16) uint64_t stack[16]{};
            stack[0] = kBase + 0x1234;
            const float engine = 300, top = 700;
            std::memcpy(&stack[5], &engine, 4);  // the fifth argument
            pengvin_regs_t r{};
            std::memcpy(&r.xmm[1], &throttle, 4);
            std::memcpy(&r.xmm[3], &top, 4);
            r.rcx = reinterpret_cast<uint64_t>(box.data());
            r.r14 = reinterpret_cast<uint64_t>(self());
            r.rsp = reinterpret_cast<uint64_t>(stack);
            r.ret = stack[0];
            const bool on = gate && __atomic_load_n(gate, __ATOMIC_ACQUIRE) && before;
            if (on) before(user, &r);
            if (r.ret != stack[0]) ++badReturns;   // PengVIn owns the return address
            // The game's own choice is 4th, within what it is allowed.
            driveIn = at(0x50); lowest = at(0xdc); highest = at(0xd8);
            at(0xcc) = std::clamp(4, at(0xdc), at(0xd8));
            at(0xc4) = at(0xcc);
            engaged = at(0xc4);
            if (on) after(user, &r);
            drive = at(0x50);
        }
    };
    Car mine, traffic;
    std::atomic<bool> running{false};
    std::thread physics;
    template <class F> void start(F throttle) {
        running = true;
        physics = std::thread([this, throttle] {
            while (running) { traffic.update(0.5f); mine.update(throttle()); std::this_thread::sleep_for(std::chrono::milliseconds(8)); }
        });
    }
    ~FakeGame() { running = false; if (physics.joinable()) physics.join(); }
};
