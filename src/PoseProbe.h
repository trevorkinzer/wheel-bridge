// Pose probe (research, changes nothing in the game): does the game build a
// car's pose through the same per-frame function as a character's? ViceHook's
// pedBoneRotationSet turns a character's bone there (ViceHook src/pose.cpp,
// MIT, Ethan Aldrich: the patterns and the call redirection follow it). If a
// car's bones pass through it too, the cabin steering wheel can be turned 1:1
// with the real wheel the same way.
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "CabinWheel.h"

namespace wb::probe {

inline bool readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mi{};
    if (!p || !VirtualQuery(p, &mi, sizeof(mi)) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return static_cast<const char*>(p) + n <= static_cast<const char*>(mi.BaseAddress) + mi.RegionSize;
}

// One match of a "48 8B ? ?" pattern in the executable regions of the
// allocation that holds `inside` (the game image, however a layer mapped it).
inline uint8_t* findOnce(const void* inside, const char* text, int* count) {
    std::vector<int> pat;
    for (const char* s = text; *s;) {
        if (*s == ' ') { ++s; continue; }
        if (*s == '?') { pat.push_back(-1); ++s; continue; }
        pat.push_back(static_cast<int>(std::strtoul(std::string(s, 2).c_str(), nullptr, 16)));
        s += 2;
    }
    MEMORY_BASIC_INFORMATION mi{};
    if (!VirtualQuery(inside, &mi, sizeof(mi))) return nullptr;
    void* base = mi.AllocationBase;
    uint8_t* found = nullptr;
    *count = 0;
    for (auto* p = static_cast<uint8_t*>(base); VirtualQuery(p, &mi, sizeof(mi)) && mi.AllocationBase == base; p += mi.RegionSize) {
        const DWORD x = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (mi.State != MEM_COMMIT || !(mi.Protect & x) || (mi.Protect & PAGE_GUARD)) continue;
        auto* r = static_cast<uint8_t*>(mi.BaseAddress);
        const size_t n = mi.RegionSize;
        for (size_t i = 0; i + pat.size() <= n; ++i) {
            if (r[i] != pat[0]) continue;
            size_t k = 1;
            while (k < pat.size() && (pat[k] < 0 || r[i + k] == pat[k])) ++k;
            if (k == pat.size()) { if (!found) found = r + i; if (++*count > 1) return nullptr; }
        }
    }
    return *count == 1 ? found : nullptr;
}

using LocalFn = void(__fastcall*)(float*, const void*, const uint16_t*, const float*);
inline LocalFn g_local = nullptr;
inline std::atomic<uintptr_t> g_carLo{0}, g_carHi{0}, g_pedLo{0}, g_pedHi{0};
// Each part's records exactly: [start, start + count * 0x50), on a record's start.
struct Parts { uintptr_t at[8]{}; uint32_t n[8]{}; int count = 0;
    bool has(uintptr_t r) const {
        for (int i = 0; i < count; ++i)
            if (r >= at[i] && r < at[i] + uintptr_t(n[i]) * 0x50 && (r - at[i]) % 0x50 == 0) return true;
        return false;
    } };
inline Parts g_car, g_ped;   // written before the hook is on, read only while it is
inline std::atomic<uint64_t> g_calls{0}, g_carHits{0}, g_pedHits{0};

// The cabin wheel (CabinWheel.h): the car's steering-wheel bone record, the
// real wheel (-1..1 of its lock, and degrees), and whether it has been held
// near the middle for a moment. Written by Wheel Bridge's threads.
inline std::atomic<uintptr_t> g_wheelRec{0};
inline std::atomic<float> g_wheelFrac{0.0f}, g_wheelDeg{0.0f};
inline std::atomic<bool> g_wheelCentred{false}, g_wheelApply{true};
inline std::atomic<uint64_t> g_wheelSeen{0}, g_wheelSet{0};
inline wb::cabin::Learner g_wheelLearn;
inline wb::cabin::Learner g_wheelPose;            // the learned rest and axis, once ready (fixed after that)
inline std::atomic<bool> g_wheelReady{false};
inline std::atomic_flag g_wheelLock = ATOMIC_FLAG_INIT;
inline std::atomic<bool> g_probing{false};

// The cabin gear stick: its bone record, its pose at rest (the game doesn't
// move it), and the tilt for the gear held (degrees: forward +, right +).
// Up to four bones at the stick's place (a car can carry copies of a part).
constexpr int kStickRecs = 4;
inline std::atomic<uintptr_t> g_stickRecs[kStickRecs]{};
inline std::atomic<float> g_stickForward{0.0f}, g_stickRight{0.0f};
inline std::atomic<bool> g_stickRestOk[kStickRecs]{};
inline wb::cabin::Quat g_stickRest[kStickRecs];
inline std::atomic<uint64_t> g_stickSet[kStickRecs]{};
inline void stickClear() { for (auto& r : g_stickRecs) r.store(0); }
// The stick's pose: its rest tilted in its parent's (the car's) frame, x
// right, y forward, z up: forward is a turn about -x, right about +y.
inline wb::cabin::Quat stickPose(const wb::cabin::Quat& rest, double forwardDeg, double rightDeg) {
    using namespace wb::cabin;
    const double k = 3.14159265358979 / 180.0;
    return normalized(mul(axisAngle(1, 0, 0, -forwardDeg * k), mul(axisAngle(0, 1, 0, rightDeg * k), rest)));
}

inline void __fastcall hkLocal(float* out, const void* output, const uint16_t* places, const float* record) {
    g_local(out, output, places, record);
    const auto r = reinterpret_cast<uintptr_t>(record);
    if (r && r == g_wheelRec.load(std::memory_order_relaxed)) {
        g_wheelSeen.fetch_add(1, std::memory_order_relaxed);
        if (!g_wheelLock.test_and_set(std::memory_order_acquire)) {
            auto& l = g_wheelLearn;
            l.observe({out[0], out[1], out[2], out[3]}, g_wheelFrac.load(std::memory_order_relaxed), g_wheelCentred.load(std::memory_order_relaxed));
            if (l.ready() && !g_wheelReady.load(std::memory_order_relaxed)) { g_wheelPose = l; g_wheelReady.store(true, std::memory_order_release); }
            g_wheelLock.clear(std::memory_order_release);
        }
        // Set it every time the game poses it, even when another thread is
        // learning at that moment (else that frame shows the game's own pose).
        if (g_wheelReady.load(std::memory_order_acquire) && g_wheelApply.load(std::memory_order_relaxed)) {
            const auto q = g_wheelPose.pose(g_wheelDeg.load(std::memory_order_relaxed));
            out[0] = float(q.x); out[1] = float(q.y); out[2] = float(q.z); out[3] = float(q.w);
            g_wheelSet.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (r) for (int k = 0; k < kStickRecs; ++k) {
        if (r != g_stickRecs[k].load(std::memory_order_relaxed)) continue;
        if (!g_stickRestOk[k].load(std::memory_order_acquire)) {
            g_stickRest[k] = wb::cabin::normalized({out[0], out[1], out[2], out[3]});
            g_stickRestOk[k].store(true, std::memory_order_release);
        }
        const auto q = stickPose(g_stickRest[k], g_stickForward.load(std::memory_order_relaxed), g_stickRight.load(std::memory_order_relaxed));
        out[0] = float(q.x); out[1] = float(q.y); out[2] = float(q.z); out[3] = float(q.w);
        g_stickSet[k].fetch_add(1, std::memory_order_relaxed);
        break;
    }
    if (!g_probing.load(std::memory_order_relaxed)) return;
    g_calls.fetch_add(1, std::memory_order_relaxed);
    if (g_car.has(r)) g_carHits.fetch_add(1, std::memory_order_relaxed);
    if (g_ped.has(r)) g_pedHits.fetch_add(1, std::memory_order_relaxed);
}

// The pass's call of the fetch, pointed at a stub of ours (a 12-byte absolute
// jump within 2 GB of the call) and back. Four bytes in one aligned 8-byte
// store, so a thread running the pass sees the old call or the new one.
inline uint8_t* g_stub = nullptr;
inline bool setRel(uint8_t* call, int32_t rel) {
    DWORD old;
    if (!VirtualProtect(call, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    auto* q = reinterpret_cast<volatile int64_t*>(reinterpret_cast<uintptr_t>(call + 1) & ~uintptr_t(7));
    const size_t off = (call + 1) - reinterpret_cast<uint8_t*>(const_cast<int64_t*>(q));
    bool ok = off <= 4;
    if (ok) {
        const int64_t was = *q;
        int64_t now = was;
        std::memcpy(reinterpret_cast<uint8_t*>(&now) + off, &rel, 4);
        ok = _InterlockedCompareExchange64(q, now, was) == was;
    }
    VirtualProtect(call, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    return ok;
}
// The call's current target (the fetch, or ViceHook's own stub if its bone
// poses are hooked already this session): ours runs it, so both work.
inline void* target(uint8_t* call) {
    return call[0] == 0xE8 ? call + 5 + *reinterpret_cast<int32_t*>(call + 1) : nullptr;
}
inline bool redirect(uint8_t* call, void* expected, void* to) {
    if (call[0] != 0xE8 || target(call) != expected) return false;
    if (!g_stub) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        const uintptr_t step = si.dwAllocationGranularity;
        for (uintptr_t a = (reinterpret_cast<uintptr_t>(call) & ~(step - 1)) - step, n = 0; n < 0x7000 && !g_stub; a -= step, n++)
            g_stub = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(a), si.dwPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        if (!g_stub) return false;
        g_stub[0] = 0x48, g_stub[1] = 0xB8;
        std::memcpy(g_stub + 2, &to, 8);
        g_stub[10] = 0xFF, g_stub[11] = 0xE0;
        FlushInstructionCache(GetCurrentProcess(), g_stub, 12);
    }
    const int64_t rel = g_stub - (call + 5);
    return rel == static_cast<int32_t>(rel) && setRel(call, static_cast<int32_t>(rel));
}
inline bool restore(uint8_t* call, void* original) {
    if (call[0] != 0xE8 || !g_stub || call + 5 + *reinterpret_cast<int32_t*>(call + 1) != g_stub) return false;
    return setRel(call, static_cast<int32_t>(static_cast<uint8_t*>(original) - (call + 5)));
}

// An entity's skeleton records: [lo, hi) over its parts' bone records.
inline bool recordRange(const void* entity, uintptr_t& lo, uintptr_t& hi, int& bones, Parts* parts_out = nullptr) {
    if (!readable(entity, 8)) return false;
    void* const* vt = *static_cast<void* const* const*>(entity);
    if (!readable(vt, 0xB0)) return false;
    using SkelFn = void*(__fastcall*)(const void*);
    auto* skel = static_cast<const uint8_t*>(reinterpret_cast<SkelFn>(vt[0xA8 / 8])(entity));
    if (!skel || !readable(skel, 0x1E0)) return false;
    const int parts = *reinterpret_cast<const int*>(skel + 0x14);
    lo = ~uintptr_t(0); hi = 0; bones = 0;
    for (int p = 0; p < parts && p < 8; ++p) {
        auto* part = *reinterpret_cast<const uint8_t* const*>(skel + 0x18 + p * 8);
        if (!readable(part, 0x70)) return false;
        const int count = *reinterpret_cast<const uint16_t*>(part + 0x6C);
        const auto rec = reinterpret_cast<uintptr_t>(*reinterpret_cast<const uint8_t* const*>(part + 0x28));
        if (!count || !rec) continue;
        lo = std::min(lo, rec); hi = std::max(hi, rec + static_cast<uintptr_t>(count) * 0x50);
        if (parts_out && parts_out->count < 8) { parts_out->at[parts_out->count] = rec; parts_out->n[parts_out->count] = count; ++parts_out->count; }
        bones += count;
    }
    return bones > 0;
}

}  // namespace wb::probe
