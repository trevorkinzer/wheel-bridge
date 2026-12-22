// The gearbox hook, through PengVIn instead of the plugin's own machine code.
//
// The plugin can take over a hook "left by an earlier copy" (a ViceHook
// reload): it finds a jump at the function's entry, checks the block it leads
// to and stores the address of its routine there. It is shown exactly that,
// in memory of ours. The real hook in the game is PengVIn's, staged before
// the game starts; its callbacks lay the registers out as the plugin's own
// thunk would, and call the stored routine.
//
// Nothing here runs the plugin's machine code: it is Windows x64, while the
// routines it would call are compiled for Linux.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "Internal.h"
#include "WheelHook.h"

#include <pengvin_mod.h>

#include <atomic>
#include <cstddef>
#include <sys/mman.h>

namespace wb::lnx {
namespace {

using hook::Regs;
constexpr uint8_t kPrologue[] = {WB_GEARBOX_PROLOGUE};   // from WheelBridge.cpp, by cmake/Linux.cmake
static_assert(sizeof(kPrologue) == 8, "gearbox prologue");

// What the plugin sees: the function's first bytes, and the block they jump to.
struct alignas(16) Shown {
    uint8_t entry[16];
    uint8_t block[512];
} g_shown;

// The plugin's frame around Regs (WheelHook.h).
struct Frame {
    uint64_t callee[hook::kCalleeCount];    // rbx rbp rsi rdi r12-r15
    uint8_t xmm[6][16];
    uint64_t pad;
    Regs regs;
    uint64_t stack[8];                      // the caller's shadow space, then arguments 5-8
};
static_assert(offsetof(Frame, regs) - offsetof(Frame, callee) == 0xA8 && offsetof(Frame, regs) - offsetof(Frame, xmm) == 0x68 &&
              offsetof(Frame, stack) - offsetof(Frame, regs) == sizeof(Regs), "frame layout");

alignas(8) uint64_t g_gate = 0;             // PengVIn skips the callbacks while 0
bool g_staged = false;
std::atomic<uint64_t (*)()> g_after{nullptr};
std::atomic<uint64_t> g_stub{0};
thread_local bool t_after = false;          // this thread's call in flight wants the after routine

void before(uintptr_t, pengvin_regs_t* p) noexcept {
    t_after = false;
    uint64_t routine;
    __atomic_load(reinterpret_cast<uint64_t*>(g_shown.block + hook::kBlockRoutineOffset), &routine, __ATOMIC_ACQUIRE);
    if (!routine || !g_after.load(std::memory_order_acquire)) return;
    Frame f;
    const uint64_t callee[hook::kCalleeCount] = {p->rbx, p->rbp, p->rsi, p->rdi, p->r12, p->r13, p->r14, p->r15};
    std::memcpy(f.callee, callee, sizeof(callee));
    std::memcpy(f.xmm, p->xmm, sizeof(f.xmm));
    f.pad = 0;
    f.regs = {p->r11, p->r10, p->r9, p->r8, p->rdx, p->rcx, p->rax, p->flags, p->ret};
    std::memcpy(f.stack, reinterpret_cast<const void*>(p->rsp + 8), sizeof(f.stack));
    reinterpret_cast<void (*)(Regs*)>(routine)(&f.regs);
    // The plugin asks for its after routine by replacing the return address;
    // it changes nothing else there.
    t_after = f.regs.ret == g_stub.load(std::memory_order_relaxed);
}

void after(uintptr_t, pengvin_regs_t*) noexcept {
    if (!t_after) return;
    t_after = false;
    g_after.load(std::memory_order_acquire)();   // returns the return address, which PengVIn keeps itself
}

}  // namespace

void stageGearHook() {   // inside pengvin_mod_entry only
    const pengvin_hooks_api_t& h = g_host->hooks;
    g_staged = h.stage_entry && h.stage_entry(h.ctx, g_host->title_base + WB_GEARBOX_RVA, kPrologue, sizeof(kPrologue), before, after, 0, &g_gate);
    if (!g_staged) { hostLog("the game's gearbox code is not as expected, or another mod changed it: no manual gearbox"); return; }
    const auto block = reinterpret_cast<uint64_t>(g_shown.block), entry = reinterpret_cast<uint64_t>(g_shown.entry);
    std::memcpy(g_shown.block, &hook::kBlockMagic, 8);
    const auto thunk = hook::entryThunk(block, kPrologue, sizeof(kPrologue), entry + 8);   // only looked at, never run
    static_assert(sizeof(g_shown.block) >= 400, "room for the thunk");
    if (thunk.size() > sizeof(g_shown.block) - hook::kBlockCodeOffset || !hook::entryJump(entry, block + hook::kBlockCodeOffset, g_shown.entry)) {
        g_staged = false;
        return;
    }
    std::memcpy(g_shown.block + hook::kBlockCodeOffset, thunk.data(), thunk.size());
}

// getGameBase, for the plugin's hook installation, its only user: a base from
// which the function's address comes out at what it is shown.
void* gearHookBase() {
    if (!g_staged) return nullptr;
    __atomic_store_n(&g_gate, 1, __ATOMIC_RELEASE);
    return reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(g_shown.entry) - WB_GEARBOX_RVA);
}

}  // namespace wb::lnx

// --- The few memory calls of the plugin's hook installation -----------------
using namespace wb::lnx;

size_t VirtualQuery(const void* at, MEMORY_BASIC_INFORMATION* info, size_t size) {
    if (at != g_shown.block) return 0;
    *info = {g_shown.block, g_shown.block, sizeof(g_shown.block), MEM_COMMIT, PAGE_EXECUTE_READWRITE};
    return size;
}
// Never executable: the plugin's after-stub is read, not run (FlushInstructionCache).
// Memory near the game's code is for the plugin's own hook, which must not happen.
void* VirtualAlloc(void* at, size_t n, DWORD, DWORD) {
    if (at || !g_staged) return nullptr;
    void* p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? nullptr : p;
}
BOOL VirtualProtect(void*, size_t, DWORD, DWORD*) { return FALSE; }
BOOL FlushInstructionCache(HANDLE, const void* at, size_t n) {   // the after-stub is complete
    constexpr size_t kRoutineAt = 13;                            // see wb::hook::afterStub
    uint64_t routine = 0;
    if (n < kRoutineAt + 8) return TRUE;
    std::memcpy(&routine, static_cast<const uint8_t*>(at) + kRoutineAt, 8);
    const auto stub = wb::hook::afterStub(routine);
    if (stub.size() != n || std::memcmp(stub.data(), at, n) != 0) return TRUE;
    g_stub = reinterpret_cast<uint64_t>(at);
    g_after.store(reinterpret_cast<uint64_t (*)()>(routine), std::memory_order_release);
    return TRUE;
}
