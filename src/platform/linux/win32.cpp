// The Win32 calls of include/windows.h on POSIX and PengVIn.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "Internal.h"
#include "IniFile.h"

#include <pengvin_mod.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <poll.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <thread>
#include <vector>

namespace wb::lnx {

std::string narrow(std::wstring_view s) {
    std::string out;
    for (wchar_t w : s) {
        uint32_t c = static_cast<uint32_t>(w);
        if (c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) { out += static_cast<char>(0xC0 | c >> 6); out += static_cast<char>(0x80 | (c & 63)); }
        else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | c >> 12); out += static_cast<char>(0x80 | (c >> 6 & 63)); out += static_cast<char>(0x80 | (c & 63));
        } else {
            out += static_cast<char>(0xF0 | c >> 18); out += static_cast<char>(0x80 | (c >> 12 & 63));
            out += static_cast<char>(0x80 | (c >> 6 & 63)); out += static_cast<char>(0x80 | (c & 63));
        }
    }
    return out;
}

std::wstring widen(std::string_view s) {
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i++]);
        const int more = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        uint32_t cp = c;
        if (c >= 0x80) {
            cp = more ? c & (0x3Fu >> more) : 0xFFFD;
            int k = 0;
            for (; k < more && i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80; ++k, ++i)
                cp = cp << 6 | (static_cast<unsigned char>(s[i]) & 63);
            if (k < more || cp > 0x10FFFF) cp = 0xFFFD;
        }
        out += static_cast<wchar_t>(cp);
    }
    return out;
}

std::string findPath(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    if (access(path.c_str(), F_OK) == 0) return path;
    std::string at = !path.empty() && path[0] == '/' ? "/" : "";
    for (size_t i = 0; i < path.size();) {
        const size_t end = std::min(path.find('/', i), path.size());
        std::string name = path.substr(i, end - i);
        i = end + 1;
        if (name.empty()) continue;
        if (access((at + name).c_str(), F_OK) != 0) {
            if (DIR* d = opendir(at.empty() ? "." : at.c_str())) {
                while (const dirent* e = readdir(d))
                    if (strcasecmp(e->d_name, name.c_str()) == 0) { name = e->d_name; break; }
                closedir(d);
            }
        }
        at += name;
        if (end < path.size()) at += '/';
    }
    return at;
}

namespace {

struct ThreadState { std::mutex lock; std::condition_variable ended; bool done = false; };
struct Object {
    enum Kind { File, Event, Thread, Find, Mapping } kind;
    explicit Object(Kind k) : kind(k) {}
    int fd = -1;
    bool manualReset = false;
    std::shared_ptr<ThreadState> thread;
    std::vector<WIN32_FIND_DATAW> found;
    size_t next = 0;
};
thread_local DWORD t_error = 0;

Object* object(HANDLE h, Object::Kind kind) {
    auto* o = h && h != INVALID_HANDLE_VALUE ? static_cast<Object*>(h) : nullptr;
    return o && o->kind == kind ? o : nullptr;
}
BOOL result(bool ok) { if (!ok) t_error = static_cast<DWORD>(errno); return ok; }
std::string pathOf(const wchar_t* p) { return findPath(narrow(p ? p : L"")); }
DWORD attributes(const struct stat& st) { return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL; }

const int kModule = 0, kSelf = 0, kVice = 0, kSdl = 0;   // only their addresses are used
HMODULE handleOf(const int& tag) { return const_cast<int*>(&tag); }
HWND gameWindow() { return reinterpret_cast<HWND>(const_cast<int*>(&kModule)); }
uint64_t monotonic() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<uint64_t>(t.tv_sec) * 1000000000ull + static_cast<uint64_t>(t.tv_nsec);
}

}  // namespace
}  // namespace wb::lnx

using namespace wb::lnx;

// --- Strings ---------------------------------------------------------------
int WideCharToMultiByte(UINT, DWORD, const wchar_t* in, int inLen, char* out, int cap, const char*, BOOL*) {
    std::string s = narrow(inLen < 0 ? std::wstring_view(in) : std::wstring_view(in, static_cast<size_t>(inLen)));
    if (inLen < 0) s += '\0';
    const int n = static_cast<int>(s.size());
    if (!cap) return n;
    if (n > cap) {                       // too small: as much as fits, terminated, and 0 as on Windows
        std::memcpy(out, s.data(), static_cast<size_t>(cap));
        out[cap - 1] = '\0';
        return 0;
    }
    std::memcpy(out, s.data(), s.size());
    return n;
}
int MultiByteToWideChar(UINT, DWORD, const char* in, int inLen, wchar_t* out, int cap) {
    std::wstring s = widen(inLen < 0 ? std::string_view(in) : std::string_view(in, static_cast<size_t>(inLen)));
    if (inLen < 0) s += L'\0';
    const int n = static_cast<int>(s.size());
    if (!cap) return n;
    const int fits = std::min(n, cap);
    std::copy_n(s.data(), fits, out);
    if (n > cap) { out[cap - 1] = L'\0'; return 0; }
    return n;
}
int wbVswprintf(wchar_t* out, size_t cap, const wchar_t* format, va_list args) {
    out[0] = L'\0';
    const int n = vswprintf(out, cap, format, args);
    out[cap - 1] = L'\0';                // truncated: glibc returns -1 but keeps what fit
    return n;
}
FILE* _wfopen(const wchar_t* path, const wchar_t* mode) { return std::fopen(pathOf(path).c_str(), narrow(mode).c_str()); }
DWORD GetLastError() { return t_error; }

// --- Time ------------------------------------------------------------------
uint64_t GetTickCount64() { return monotonic() / 1000000ull; }
BOOL QueryPerformanceCounter(LARGE_INTEGER* v) { v->QuadPart = static_cast<int64_t>(monotonic()); return TRUE; }
BOOL QueryPerformanceFrequency(LARGE_INTEGER* v) { v->QuadPart = 1000000000; return TRUE; }
void GetLocalTime(SYSTEMTIME* out) {
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    tm t{};
    localtime_r(&now.tv_sec, &t);
    *out = {static_cast<WORD>(t.tm_year + 1900), static_cast<WORD>(t.tm_mon + 1), static_cast<WORD>(t.tm_wday), static_cast<WORD>(t.tm_mday),
            static_cast<WORD>(t.tm_hour), static_cast<WORD>(t.tm_min), static_cast<WORD>(t.tm_sec), static_cast<WORD>(now.tv_nsec / 1000000)};
}
void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// --- Files -----------------------------------------------------------------
HANDLE CreateFileW(const wchar_t* path, DWORD access, DWORD, void*, DWORD disposition, DWORD flags, HANDLE) {
    const bool write = access & GENERIC_WRITE, append = access & FILE_APPEND_DATA;
    int how = O_CLOEXEC | (append ? O_WRONLY | O_APPEND : write && (access & GENERIC_READ) ? O_RDWR : write ? O_WRONLY : O_RDONLY);
    if (disposition == CREATE_NEW) how |= O_CREAT | O_EXCL;
    else if (disposition == CREATE_ALWAYS) how |= O_CREAT | O_TRUNC;
    else if (disposition == OPEN_ALWAYS) how |= O_CREAT;
    if (flags & FILE_FLAG_OPEN_REPARSE_POINT) how |= O_NOFOLLOW;
    const int fd = open(pathOf(path).c_str(), how, 0644);
    if (fd < 0) { result(false); return INVALID_HANDLE_VALUE; }
    auto* o = new Object(Object::File);
    o->fd = fd;
    return o;
}
BOOL ReadFile(HANDLE h, void* out, DWORD n, DWORD* got, void*) {
    if (got) *got = 0;
    Object* o = object(h, Object::File);
    if (!o) return FALSE;
    DWORD done = 0;
    while (done < n) {
        const ssize_t r = read(o->fd, static_cast<char*>(out) + done, n - done);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return result(false);
        if (r == 0) break;
        done += static_cast<DWORD>(r);
    }
    if (got) *got = done;
    return TRUE;
}
BOOL WriteFile(HANDLE h, const void* data, DWORD n, DWORD* wrote, void*) {
    if (wrote) *wrote = 0;
    Object* o = object(h, Object::File);
    if (!o) return FALSE;
    DWORD done = 0;
    while (done < n) {
        const ssize_t r = write(o->fd, static_cast<const char*>(data) + done, n - done);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return result(false);
        done += static_cast<DWORD>(r);
    }
    if (wrote) *wrote = done;
    return TRUE;
}
BOOL CloseHandle(HANDLE h) {
    if (!h || h == INVALID_HANDLE_VALUE) return FALSE;
    auto* o = static_cast<Object*>(h);
    if (o->fd >= 0) close(o->fd);
    delete o;
    return TRUE;
}
BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER* size) {
    Object* o = object(h, Object::File);
    struct stat st{};
    if (!o || fstat(o->fd, &st) != 0) return result(false);
    size->QuadPart = st.st_size;
    return TRUE;
}
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER* at, DWORD from) {
    Object* o = object(h, Object::File);
    const off_t r = o ? lseek(o->fd, to.QuadPart, from == FILE_END ? SEEK_END : from == 1 ? SEEK_CUR : SEEK_SET) : -1;
    if (r >= 0 && at) at->QuadPart = r;
    return result(r >= 0);
}
BOOL GetFileInformationByHandle(HANDLE h, BY_HANDLE_FILE_INFORMATION* info) {
    Object* o = object(h, Object::File);
    struct stat st{};
    if (!o || fstat(o->fd, &st) != 0) return result(false);
    info->dwFileAttributes = attributes(st);
    return TRUE;
}
DWORD GetFileAttributesW(const wchar_t* path) {
    struct stat st{};
    return result(stat(pathOf(path).c_str(), &st) == 0) ? attributes(st) : INVALID_FILE_ATTRIBUTES;
}
BOOL GetFileAttributesExW(const wchar_t* path, GET_FILEEX_INFO_LEVELS, void* data) {
    struct stat st{};
    if (stat(pathOf(path).c_str(), &st) != 0) return result(false);
    *static_cast<WIN32_FILE_ATTRIBUTE_DATA*>(data) = {attributes(st), static_cast<DWORD>(static_cast<uint64_t>(st.st_size) >> 32),
                                                      static_cast<DWORD>(st.st_size)};
    return TRUE;
}
BOOL MoveFileExW(const wchar_t* from, const wchar_t* to, DWORD flags) {
    const std::string a = pathOf(from), b = pathOf(to);
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && access(b.c_str(), F_OK) == 0) { errno = EEXIST; return result(false); }
    return result(std::rename(a.c_str(), b.c_str()) == 0);
}
BOOL MoveFileW(const wchar_t* from, const wchar_t* to) { return MoveFileExW(from, to, 0); }
BOOL DeleteFileW(const wchar_t* path) { return result(unlink(pathOf(path).c_str()) == 0); }
BOOL CreateDirectoryW(const wchar_t* path, void*) { return result(mkdir(pathOf(path).c_str(), 0755) == 0); }

// Only "folder\*" is ever asked for.
HANDLE FindFirstFileW(const wchar_t* pattern, WIN32_FIND_DATAW* found) {
    std::string dir = narrow(pattern);
    std::replace(dir.begin(), dir.end(), '\\', '/');
    dir = findPath(dir.substr(0, dir.find_last_of('/') + 1));
    DIR* d = opendir(dir.c_str());
    if (!d) { result(false); return INVALID_HANDLE_VALUE; }
    auto o = std::make_unique<Object>(Object::Find);
    while (const dirent* e = readdir(d)) {
        struct stat st{};
        if (stat((dir + e->d_name).c_str(), &st) != 0) continue;
        WIN32_FIND_DATAW f{attributes(st), {}};
        wcsncpy_s(f.cFileName, widen(e->d_name).c_str(), _TRUNCATE);
        o->found.push_back(f);
    }
    closedir(d);
    if (!FindNextFileW(o.get(), found)) return INVALID_HANDLE_VALUE;
    return o.release();
}
BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW* found) {
    Object* o = object(h, Object::Find);
    if (!o || o->next >= o->found.size()) return FALSE;
    *found = o->found[o->next++];
    return TRUE;
}
BOOL FindClose(HANDLE h) { return CloseHandle(h); }

// --- Ini files -------------------------------------------------------------
namespace {
DWORD copyOut(const std::wstring& s, wchar_t* out, DWORD cap) {
    if (!cap) return 0;
    const DWORD n = std::min<DWORD>(static_cast<DWORD>(s.size()), cap - 1);
    std::copy_n(s.data(), n, out);
    out[n] = L'\0';
    return n;
}
// A list of strings, each ended by a NUL and the list by one more.
DWORD copyList(const std::vector<std::string>& items, wchar_t* out, DWORD cap) {
    std::wstring all;
    for (const std::string& s : items) { all += widen(s); all += L'\0'; }
    if (cap < 2) return 0;
    const DWORD n = std::min<DWORD>(static_cast<DWORD>(all.size()), cap - 2);
    std::copy_n(all.data(), n, out);
    out[n] = out[n + 1] = L'\0';
    return n;
}
}  // namespace

DWORD GetPrivateProfileStringW(const wchar_t* section, const wchar_t* key, const wchar_t* def, wchar_t* out, DWORD cap, const wchar_t* file) {
    if (!key) {
        std::vector<std::string> keys;
        for (const auto& e : wb::ini::section(pathOf(file), narrow(section))) keys.push_back(e.first);
        return copyList(keys, out, cap);
    }
    const auto v = wb::ini::get(pathOf(file), narrow(section), narrow(key));
    return copyOut(v ? widen(*v) : std::wstring(def ? def : L""), out, cap);
}
UINT GetPrivateProfileIntW(const wchar_t* section, const wchar_t* key, int def, const wchar_t* file) {
    const auto v = wb::ini::get(pathOf(file), narrow(section), narrow(key));
    return static_cast<UINT>(v && !v->empty() ? static_cast<int>(std::strtol(v->c_str(), nullptr, 10)) : def);
}
DWORD GetPrivateProfileSectionW(const wchar_t* section, wchar_t* out, DWORD cap, const wchar_t* file) {
    std::vector<std::string> lines;
    for (const auto& e : wb::ini::section(pathOf(file), narrow(section))) lines.push_back(e.first + "=" + e.second);
    return copyList(lines, out, cap);
}
BOOL WritePrivateProfileStringW(const wchar_t* section, const wchar_t* key, const wchar_t* value, const wchar_t* file) {
    if (!section || !key) return FALSE;
    return result(wb::ini::set(pathOf(file), narrow(section), narrow(key),
                               value ? std::optional<std::string>(narrow(value)) : std::nullopt));
}

// --- Threads and events ----------------------------------------------------
HANDLE CreateEventW(void*, BOOL manualReset, BOOL initial, const wchar_t*) {
    const int fd = eventfd(initial ? 1 : 0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (fd < 0) { result(false); return nullptr; }
    auto* o = new Object(Object::Event);
    o->fd = fd;
    o->manualReset = manualReset;
    return o;
}
BOOL SetEvent(HANDLE h) {
    Object* o = object(h, Object::Event);
    const uint64_t one = 1;
    return o && write(o->fd, &one, sizeof(one)) == sizeof(one);
}
HANDLE CreateThread(void*, size_t, DWORD (*entry)(void*), void* arg, DWORD, DWORD*) {
    auto state = std::make_shared<ThreadState>();
    // The game's own signals are not for this thread.
    sigset_t mine, before;
    sigfillset(&mine);
    for (int s : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGABRT}) sigdelset(&mine, s);
    pthread_sigmask(SIG_SETMASK, &mine, &before);
    bool ok = true;
    try {
        std::thread([state, entry, arg] {
            pthread_setname_np(pthread_self(), "wheel-bridge");
            try { entry(arg); }
            catch (const ThreadExit&) {}
            catch (const std::exception& e) { hostLog(std::string("a thread ended with an error: ") + e.what()); }
            std::lock_guard<std::mutex> lock(state->lock);
            state->done = true;
            state->ended.notify_all();
        }).detach();
    } catch (const std::exception&) { ok = false; }
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
    if (!ok) return nullptr;
    auto* o = new Object(Object::Thread);
    o->thread = state;
    return o;
}
DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    if (Object* o = object(h, Object::Thread)) {
        std::unique_lock<std::mutex> lock(o->thread->lock);
        const auto done = [&] { return o->thread->done; };
        if (ms == INFINITE) { o->thread->ended.wait(lock, done); return WAIT_OBJECT_0; }
        return o->thread->ended.wait_for(lock, std::chrono::milliseconds(ms), done) ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
    }
    Object* o = object(h, Object::Event);
    if (!o) return 0xFFFFFFFFu;
    pollfd p{o->fd, POLLIN, 0};
    if (poll(&p, 1, ms == INFINITE ? -1 : static_cast<int>(ms)) <= 0) return WAIT_TIMEOUT;
    uint64_t n;
    if (!o->manualReset && read(o->fd, &n, sizeof(n)) < 0) return WAIT_TIMEOUT;
    return WAIT_OBJECT_0;
}
DWORD MsgWaitForMultipleObjects(DWORD n, const HANDLE* handles, BOOL, DWORD ms, DWORD) {
    Object* o = n ? object(handles[0], Object::Event) : nullptr;
    waitForInput(o ? o->fd : -1, static_cast<int>(ms));
    return WAIT_OBJECT_0;
}
DWORD GetCurrentProcessId() { return static_cast<DWORD>(getpid()); }
DWORD GetCurrentThreadId() { return static_cast<DWORD>(syscall(SYS_gettid)); }
HANDLE GetCurrentProcess() { return INVALID_HANDLE_VALUE; }

// --- Modules: this library, "ViceHook.dll" (host.cpp) and "SDL3.dll" (VirtualPad.cpp) ---
HMODULE GetModuleHandleW(const wchar_t* name) {
    if (!name) return handleOf(kSelf);
    if (!wcscasecmp(name, L"ViceHook.dll")) return handleOf(kVice);
    if (!wcscasecmp(name, L"SDL3.dll")) return handleOf(kSdl);
    return nullptr;
}
BOOL GetModuleHandleExW(DWORD, const wchar_t*, HMODULE* out) { *out = handleOf(kSelf); return TRUE; }
DWORD GetModuleFileNameW(HMODULE, wchar_t* out, DWORD cap) { return copyOut(widen(moduleFile()), out, cap); }
HMODULE LoadLibraryW(const wchar_t*) { return nullptr; }   // no Windows libraries
BOOL FreeLibrary(HMODULE) { return TRUE; }                  // PengVIn never unloads a mod
void FreeLibraryAndExitThread(HMODULE, DWORD) { throw ThreadExit{}; }
BOOL DisableThreadLibraryCalls(HMODULE) { return TRUE; }
void* GetProcAddress(HMODULE m, const char* name) {
    return m == handleOf(kVice) ? viceHookProc(name) : m == handleOf(kSdl) ? sdlProc(name) : nullptr;
}
// Only the reload counter: one copy per process, so private memory will do.
HANDLE CreateFileMappingW(HANDLE, void*, DWORD, DWORD, DWORD, const wchar_t*) { return new Object(Object::Mapping); }
void* MapViewOfFile(HANDLE, DWORD, DWORD, DWORD, size_t) { static LONG counter = 0; return &counter; }

// --- Memory ----------------------------------------------------------------
BOOL ReadProcessMemory(HANDLE, const void* at, void* out, size_t n, size_t* got) {
    const bool ok = g_host && g_host->memory.read(reinterpret_cast<uintptr_t>(at), static_cast<uint8_t*>(out), n);
    if (got) *got = ok ? n : 0;
    return ok;
}
void GetSystemInfo(SYSTEM_INFO* info) { *info = {4096, 65536}; }

// --- The game's window and the keyboard ------------------------------------
BOOL EnumWindows(WNDENUMPROC each, LPARAM arg) { each(gameWindow(), arg); return TRUE; }
DWORD GetWindowThreadProcessId(HWND, DWORD* pid) { if (pid) *pid = GetCurrentProcessId(); return 1; }
BOOL IsWindow(HWND w) { return w == gameWindow(); }
BOOL IsWindowVisible(HWND w) { return w == gameWindow(); }
HWND GetWindow(HWND, UINT) { return nullptr; }
HWND GetForegroundWindow() { return gameWindow(); }
int GetClassNameW(HWND, wchar_t* out, int cap) { return static_cast<int>(copyOut(L"PengVIn", out, static_cast<DWORD>(cap))); }
BOOL GetClientRect(HWND, RECT* r) { *r = {}; windowSize(r->right, r->bottom); return TRUE; }
BOOL ShowWindowAsync(HWND, int) { return TRUE; }
HWND CreateWindowExW(DWORD, const wchar_t*, const wchar_t*, DWORD, int, int, int, int, HWND, void*, HMODULE, void*) { return nullptr; }
BOOL DestroyWindow(HWND) { return TRUE; }
BOOL PeekMessageW(MSG*, HWND, UINT, UINT, UINT) { return FALSE; }
BOOL TranslateMessage(const MSG*) { return FALSE; }
LONG DispatchMessageW(const MSG*) { return 0; }
int16_t GetAsyncKeyState(int vk) {
    return g_host && g_host->input.is_key_down(static_cast<uint8_t>(vk)) ? static_cast<int16_t>(0x8000) : int16_t{0};
}
UINT MapVirtualKeyW(UINT vk, UINT) { return vk; }          // GetKeyNameTextW takes it back from there
int GetKeyNameTextW(LONG scan, wchar_t* out, int cap) {
    const UINT vk = static_cast<UINT>(scan >> 16) & 0xFF;
    std::wstring name;
    static const struct { UINT vk; const wchar_t* name; } names[] = {
        {VK_BACK, L"Backspace"}, {0x09, L"Tab"}, {VK_RETURN, L"Enter"}, {VK_SHIFT, L"Shift"}, {0x11, L"Ctrl"}, {0x12, L"Alt"},
        {0x13, L"Pause"}, {0x14, L"Caps Lock"}, {VK_ESCAPE, L"Esc"}, {0x20, L"Space"}, {VK_PRIOR, L"Page Up"},
        {VK_NEXT, L"Page Down"}, {VK_END, L"End"}, {VK_HOME, L"Home"}, {VK_LEFT, L"Left"}, {VK_UP, L"Up"}, {VK_RIGHT, L"Right"},
        {VK_DOWN, L"Down"}, {VK_INSERT, L"Insert"}, {VK_DELETE, L"Delete"}, {0x6A, L"Num *"}, {0x6B, L"Num +"}, {0x6D, L"Num -"},
        {0x6E, L"Num ."}, {0x6F, L"Num /"}, {0xBA, L";"}, {0xBB, L"="}, {0xBC, L","}, {0xBD, L"-"}, {0xBE, L"."}, {0xBF, L"/"},
        {0xC0, L"`"}, {0xDB, L"["}, {0xDD, L"]"}, {0xDE, L"'"}};
    for (const auto& n : names) if (n.vk == vk) name = n.name;
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) name = static_cast<wchar_t>(vk);
    else if (vk >= 0x60 && vk <= 0x69) name = L"Num " + std::to_wstring(vk - 0x60);
    else if (vk >= 0x70 && vk <= 0x87) name = L"F" + std::to_wstring(vk - 0x6F);
    return static_cast<int>(copyOut(name, out, static_cast<DWORD>(cap)));
}
