// PengVIn's side: the mod entry point, and the ViceHook functions that
// WheelBridge.cpp looks up, on PengVIn's mod API.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "Internal.h"

#include <pengvin_mod.h>

#include <atomic>
#include <cmath>
#include <exception>
#include <mutex>
#include <vector>

BOOL DllMain(HMODULE module, DWORD reason, LPVOID reserved);   // WheelBridge.cpp

namespace wb::lnx {

const pengvin_host_api_t* g_host = nullptr;

namespace {

constexpr uint32_t kGameTimestamp = 1794606036;   // GTA VI 1.0.2.1: native ids and game offsets are for this build only
constexpr uint64_t kFrozenMs = 250;               // no script ticks for this long: the game is paused, draw nothing

using Script = void (*)();
using KeyHandler = void (*)(DWORD, WORD, BYTE, BOOL, BOOL, BOOL, BOOL);
Script g_script = nullptr, g_unload = nullptr;
std::atomic<KeyHandler> g_keys{nullptr};

pengvin_utf8_t utf8(const std::string& s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }
std::string text(pengvin_utf8_t s) { return {reinterpret_cast<const char*>(s.data), s.len}; }

// --- Script and natives (script thread) ------------------------------------
void scriptRegister(HMODULE, Script s) { g_script = s; }
void scriptUnregister(HMODULE) {}
void scriptWait(DWORD ms) {
    if (!g_host->fibers.wait(g_host->fibers.ctx, ms)) Sleep(ms ? ms : 1);   // not on the script's fiber
}
struct Call { uint64_t id = 0, args[32]{}, results[16]{}; size_t count = 0; };
thread_local Call t_call;
void nativeInit(uint64_t id) { t_call.id = id; t_call.count = 0; }
void nativePush(uint64_t v) { if (t_call.count < 32) t_call.args[t_call.count++] = v; }
uint64_t* nativeCall() {
    std::memset(t_call.results, 0, sizeof(t_call.results));
    if (!g_host->natives.on_script_thread()) return nullptr;
    return g_host->natives.invoke(t_call.id, t_call.args, t_call.count, t_call.results, 16) ? t_call.results : nullptr;
}
BOOL nativeExists(uint64_t id) { return g_host->natives.exists(id); }

// --- Drawing: collected by the script, drawn by the overlay ----------------
struct Shape { enum { Rect, Text, Image } kind; float x, y, w, h; uint32_t rgba; int align; std::string text; };
std::mutex g_drawLock;
std::vector<Shape> g_pending, g_shown;       // pending: script thread only
std::vector<std::string> g_textures;         // script thread only
std::atomic<uint64_t> g_tickAt{0};

void drawRect(float x, float y, float w, float h, uint32_t rgba) { g_pending.push_back({Shape::Rect, x, y, w, h, rgba, 0, {}}); }
void drawText(const char* s, float x, float y, float size, uint32_t rgba, int align) {
    if (s && *s) g_pending.push_back({Shape::Text, x, y, 0, size, rgba, align, s});
}
int createTexture(const char* path) {
    const std::string p = findPath(path ? path : "");
    if (access(p.c_str(), R_OK) != 0) return -1;
    for (size_t i = 0; i < g_textures.size(); ++i) if (g_textures[i] == p) return static_cast<int>(i) + 1;
    g_textures.push_back(p);
    return static_cast<int>(g_textures.size());
}
void drawImage(int id, float x, float y, float w, float h, float opacity) {
    if (id < 1 || static_cast<size_t>(id) > g_textures.size()) return;
    const auto a = static_cast<uint32_t>(std::fmin(std::fmax(opacity, 0.0f), 1.0f) * 255.0f + 0.5f);
    g_pending.push_back({Shape::Image, x, y, w, h, 0xFFFFFF00u | a, 0, g_textures[static_cast<size_t>(id) - 1]});
}

void onTick(uintptr_t, uint32_t, double, bool) {   // runs before the script's own turn
    std::lock_guard<std::mutex> lock(g_drawLock);
    g_shown.swap(g_pending);
    g_pending.clear();
    g_tickAt = GetTickCount64();
}

// ViceHook's text size is the em of Segoe UI Semibold as a part of the screen
// height; this finds the overlay scale that draws text as wide.
float textScale(const pengvin_overlay_t* s, float size) {
    const auto fit = [](float v) { return std::fmin(std::fmax(v, 0.25f), 16.0f); };
    const float want = 20.764f * size * s->height;
    float scale = fit(size * s->height / 16.0f), best = scale, miss = INFINITY;
    for (int i = 0; i < 4; ++i) {
        float width = 0;
        s->measure(s->ctx, PENGVIN_UTF8_LIT("The quick brown fox jumps over the lazy dog"), scale, &width, nullptr);
        if (!std::isfinite(width) || width <= 0) break;
        if (std::fabs(width - want) < miss) { miss = std::fabs(width - want); best = scale; }
        scale = fit(scale * want / width);
    }
    return best;
}

std::atomic<uint32_t> g_width{0}, g_height{0};

void onOverlay(uintptr_t, const pengvin_overlay_t* s) {
    if (!(s->width > 0) || !(s->height > 0)) return;
    g_width = static_cast<uint32_t>(s->width);
    g_height = static_cast<uint32_t>(s->height);
    std::lock_guard<std::mutex> lock(g_drawLock);
    if (GetTickCount64() - g_tickAt > kFrozenMs) return;
    static std::vector<std::pair<float, float>> scales;   // size -> scale, for this height
    static float scalesFor = 0;
    if (scalesFor != s->height || scales.size() > 64) { scales.clear(); scalesFor = s->height; }
    for (const Shape& d : g_shown) {
        const float x = d.x * s->width, y = d.y * s->height;
        const float r = static_cast<float>(d.rgba >> 24) / 255, g = static_cast<float>(d.rgba >> 16 & 255) / 255,
                    b = static_cast<float>(d.rgba >> 8 & 255) / 255, a = static_cast<float>(d.rgba & 255) / 255;
        if (d.kind == Shape::Rect) s->rect(s->ctx, x, y, d.w * s->width, d.h * s->height, r, g, b, a, 0);
        else if (d.kind == Shape::Image) s->image(s->ctx, utf8(d.text), x, y, d.w * s->width, d.h * s->height, r, g, b, a);
        else {
            float scale = 0;
            for (const auto& k : scales) if (k.first == d.h) scale = k.second;
            if (scale <= 0) scales.push_back({d.h, scale = textScale(s, d.h)});
            s->text(s->ctx, x, y, utf8(d.text), scale, r, g, b, a, d.align);
        }
    }
}

// --- Keyboard, messages, sound ---------------------------------------------
void blockGameInput(uint32_t what) {
    g_host->input.block_title(g_host->input.ctx, (what & 1 ? PENGVIN_BLOCK_KEYBOARD : 0u) | (what & 2 ? PENGVIN_BLOCK_PAD_NAV : 0u));
}
void blockGameKey(int vk) { g_host->input_ext.block_key(g_host->input_ext.ctx, static_cast<uint8_t>(vk)); }
void keyboardHandlerRegister(KeyHandler h) { g_keys = h; }
void keyboardHandlerUnregister(KeyHandler) { g_keys = nullptr; }
bool onKey(uintptr_t, uint8_t vk, bool down, uint16_t repeats, uint8_t modifiers) {
    if (KeyHandler h = g_keys) h(vk, 1, 0, FALSE, (modifiers & PENGVIN_MOD_ALT) != 0, !down || repeats > 0, !down);
    return false;                            // the menu keeps its keys from the game with blockGameKey
}
void showNotification(const char* s) { g_host->toast(g_host->ctx, utf8(s ? s : ""), 4000); }
int getHookBuild(char* out, int cap) {
    return std::snprintf(out, static_cast<size_t>(cap), "stand-in on PengVIn, mod API %u.%u", PENGVIN_MOD_ABI_VERSION, PENGVIN_MOD_ABI_MINOR);
}
void unloadHandlerRegister(HMODULE, Script s) { g_unload = s; }
int audioPlay(const wchar_t* path, float volume, BOOL) {
    static uint32_t slot = 0;                // eight clips can sound at once
    slot = (slot + 1) % 8;
    return g_host->audio.clip_play_file(g_host->audio.ctx, slot, utf8(findPath(narrow(path))), volume);
}

// --- Entry -----------------------------------------------------------------
void runScript(uintptr_t) {
    try { g_script(); }
    catch (const ThreadExit&) {}
    catch (const std::exception& e) { hostLog(std::string("the script ended with an error: ") + e.what()); }
}

void onShutdown(uintptr_t) {
    if (g_unload) g_unload();                // the wheel thread lets the wheel and pad go and ends
    for (int i = 0; i < 200 && padOpen(); ++i) Sleep(10);
    if (padOpen()) hostLog("the virtual gamepad was still in use at shutdown");
}

}  // namespace

void hostLog(const std::string& line) {
    if (g_host) g_host->log(g_host->ctx, PENGVIN_LOG_INFO, utf8(line));
    else std::fprintf(stderr, "%s\n", line.c_str());
}

std::string moduleFile() { return (g_host ? text(g_host->mod_dir) : std::string(".")) + "/WheelBridge.so"; }

void windowSize(long& w, long& h) {
    w = g_width; h = g_height;
    if (w && h) return;
    uint32_t ow = 0, oh = 0;
    if (g_host) g_host->memory_ext.output_size(g_host->memory_ext.ctx, &ow, &oh);
    w = ow ? ow : 1920; h = oh ? oh : 1080;
}

void* viceHookProc(const char* name) {
    // Not offered: gameFn, worldGetAll, inputClaim.
    static const struct { const char* name; void* fn; } table[] = {
        {"scriptRegister", reinterpret_cast<void*>(scriptRegister)},
        {"scriptUnregister", reinterpret_cast<void*>(scriptUnregister)},
        {"scriptWait", reinterpret_cast<void*>(scriptWait)},
        {"nativeInit", reinterpret_cast<void*>(nativeInit)},
        {"nativePush64", reinterpret_cast<void*>(nativePush)},
        {"nativeCall", reinterpret_cast<void*>(nativeCall)},
        {"nativeExists", reinterpret_cast<void*>(nativeExists)},
        {"drawRect", reinterpret_cast<void*>(drawRect)},
        {"drawText", reinterpret_cast<void*>(drawText)},
        {"createTexture", reinterpret_cast<void*>(createTexture)},
        {"drawImage", reinterpret_cast<void*>(drawImage)},
        {"blockGameInput", reinterpret_cast<void*>(blockGameInput)},
        {"blockGameKey", reinterpret_cast<void*>(blockGameKey)},
        {"keyboardHandlerRegister", reinterpret_cast<void*>(keyboardHandlerRegister)},
        {"keyboardHandlerUnregister", reinterpret_cast<void*>(keyboardHandlerUnregister)},
        {"showNotification", reinterpret_cast<void*>(showNotification)},
        {"getHookBuild", reinterpret_cast<void*>(getHookBuild)},
        {"unloadHandlerRegister", reinterpret_cast<void*>(unloadHandlerRegister)},
        {"getGameBase", reinterpret_cast<void*>(gearHookBase)},
        {"audioPlay", reinterpret_cast<void*>(audioPlay)}};
    for (const auto& t : table) if (!std::strcmp(t.name, name)) return t.fn;
    return nullptr;
}

}  // namespace wb::lnx

extern "C" __attribute__((visibility("default"))) bool pengvin_mod_entry(const pengvin_host_api_t* host, pengvin_mod_callbacks_t* callbacks) {
    using namespace wb::lnx;
    if (!host || !callbacks || host->abi_version != PENGVIN_MOD_ABI_VERSION || host->size < sizeof(*host) ||
        callbacks->size < sizeof(*callbacks) || g_host) return false;
    g_host = host;
    if (host->title_timestamp != kGameTimestamp) {
        hostLog("this game build is not 1.0.2.1: Wheel Bridge stays off");
        g_host = nullptr;
        return false;
    }
    // The wheel, shifter and handbrake would otherwise also be seated as
    // gamepads (gears pressing A, B, X...). PengVIn reads this list once, when
    // it first looks for controllers, which is after the mods start.
    const char* already = getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");
    const std::string ignored = ignoredPads(already ? already : "");
    setenv("SDL_GAMECONTROLLER_IGNORE_DEVICES", ignored.c_str(), 1);
    hostLog("not used as gamepads by the game: " + ignored);

    if (!DllMain(GetModuleHandleW(nullptr), DLL_PROCESS_ATTACH, nullptr) || !g_script) return false;
    stageGearHook();
    callbacks->tick = onTick;
    callbacks->overlay = onOverlay;
    callbacks->on_key = onKey;
    callbacks->shutdown = onShutdown;
    return host->fibers.spawn(host->fibers.ctx, runScript, 0) != 0;
}
