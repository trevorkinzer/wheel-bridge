// The part of the Win32 API that Wheel Bridge uses, declared for Linux.
// Lets WheelBridge.cpp build unmodified; implemented in ../win32.cpp.
// These types never cross into the game or PengVIn, so LONG follows the C++
// `long` (the plugin mixes both freely) instead of being 32 bits wide.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#pragma once
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <unistd.h>

#define WINAPI
#define APIENTRY
#define CALLBACK
#define __stdcall
#define __fastcall __attribute__((ms_abi))   // only ever used for functions inside the game
#define __declspec(x)

using BOOL = int; using BYTE = uint8_t; using BOOLEAN = uint8_t; using WORD = uint16_t; using USHORT = uint16_t;
using DWORD = uint32_t; using UINT = uint32_t; using ULONG = uint32_t; using LONG = long; using LONG64 = int64_t;
using LONGLONG = int64_t; using SIZE_T = size_t; using VOID = void; using HRESULT = int32_t;
using LPARAM = intptr_t; using WPARAM = uintptr_t;
using LPVOID = void*; using LPCVOID = const void*; using LPCWSTR = const wchar_t*; using LPWSTR = wchar_t*;
using HANDLE = void*; using HMODULE = void*; using HKEY = void*; using HDEVINFO = void*;
struct HWND__; using HWND = HWND__*;

#define TRUE 1
#define FALSE 0
#define MAX_PATH 260
#define MAXDWORD 0xFFFFFFFFu
#define INVALID_HANDLE_VALUE (reinterpret_cast<void*>(static_cast<intptr_t>(-1)))
#define LOWORD(v) (static_cast<uint16_t>(static_cast<uint32_t>(v) & 0xFFFF))
#define HIWORD(v) (static_cast<uint16_t>((static_cast<uint32_t>(v) >> 16) & 0xFFFF))
#define SUCCEEDED(hr) ((hr) >= 0)
#define FAILED(hr) ((hr) < 0)

struct GUID { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; };
inline bool IsEqualGUID(const GUID& a, const GUID& b) { return std::memcmp(&a, &b, sizeof(GUID)) == 0; }

union LARGE_INTEGER { struct { uint32_t LowPart; int32_t HighPart; }; int64_t QuadPart; };
struct RECT { LONG left, top, right, bottom; };
struct MSG { HWND hwnd; UINT message; };
struct SYSTEMTIME { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; };

// Strings and errors.
constexpr UINT CP_UTF8 = 65001;
int WideCharToMultiByte(UINT cp, DWORD flags, const wchar_t* in, int inLen, char* out, int cap, const char*, BOOL*);
int MultiByteToWideChar(UINT cp, DWORD flags, const char* in, int inLen, wchar_t* out, int cap);
DWORD GetLastError();
constexpr size_t _TRUNCATE = static_cast<size_t>(-1);
int wbVswprintf(wchar_t* out, size_t cap, const wchar_t* format, va_list args);
template <size_t N> int _vsnwprintf_s(wchar_t (&out)[N], size_t, const wchar_t* format, va_list args) {
    return wbVswprintf(out, N, format, args);
}
template <size_t N> int swprintf_s(wchar_t (&out)[N], const wchar_t* format, ...) {
    va_list args; va_start(args, format);
    const int n = wbVswprintf(out, N, format, args);
    va_end(args);
    return n;
}
template <size_t N> int wcsncpy_s(wchar_t (&out)[N], const wchar_t* in, size_t count) {
    size_t i = 0;
    for (; i + 1 < N && i < count && in[i]; ++i) out[i] = in[i];
    out[i] = L'\0';
    return 0;
}
#define swscanf_s swscanf   // same as long as no %s, %c or %[ is read
inline int _wcsicmp(const wchar_t* a, const wchar_t* b) { return wcscasecmp(a, b); }
FILE* _wfopen(const wchar_t* path, const wchar_t* mode);

// Time.
uint64_t GetTickCount64();
BOOL QueryPerformanceCounter(LARGE_INTEGER* v);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* v);
void GetLocalTime(SYSTEMTIME* t);
void Sleep(DWORD ms);

// Files. Both path separators are accepted; names match in any case.
constexpr DWORD GENERIC_READ = 0x80000000u, GENERIC_WRITE = 0x40000000u, FILE_APPEND_DATA = 4;
constexpr DWORD FILE_SHARE_READ = 1, FILE_SHARE_WRITE = 2, FILE_SHARE_DELETE = 4;
constexpr DWORD CREATE_NEW = 1, CREATE_ALWAYS = 2, OPEN_EXISTING = 3, OPEN_ALWAYS = 4;
constexpr DWORD FILE_ATTRIBUTE_DIRECTORY = 0x10, FILE_ATTRIBUTE_NORMAL = 0x80, FILE_ATTRIBUTE_REPARSE_POINT = 0x400;
constexpr DWORD FILE_FLAG_OPEN_REPARSE_POINT = 0x00200000, INVALID_FILE_ATTRIBUTES = 0xFFFFFFFFu;
constexpr DWORD FILE_END = 2, MOVEFILE_REPLACE_EXISTING = 1;
struct FILETIME { DWORD dwLowDateTime, dwHighDateTime; };
struct WIN32_FILE_ATTRIBUTE_DATA { DWORD dwFileAttributes; DWORD nFileSizeHigh, nFileSizeLow; };
struct BY_HANDLE_FILE_INFORMATION { DWORD dwFileAttributes; };
struct WIN32_FIND_DATAW { DWORD dwFileAttributes; wchar_t cFileName[MAX_PATH]; };
enum GET_FILEEX_INFO_LEVELS { GetFileExInfoStandard };
HANDLE CreateFileW(const wchar_t* path, DWORD access, DWORD share, void*, DWORD disposition, DWORD flags, HANDLE);
BOOL ReadFile(HANDLE h, void* out, DWORD n, DWORD* got, void*);
BOOL WriteFile(HANDLE h, const void* data, DWORD n, DWORD* wrote, void*);
BOOL CloseHandle(HANDLE h);
BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER* size);
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER* at, DWORD from);
BOOL GetFileInformationByHandle(HANDLE h, BY_HANDLE_FILE_INFORMATION* info);
DWORD GetFileAttributesW(const wchar_t* path);
BOOL GetFileAttributesExW(const wchar_t* path, GET_FILEEX_INFO_LEVELS, void* data);
BOOL MoveFileW(const wchar_t* from, const wchar_t* to);
BOOL MoveFileExW(const wchar_t* from, const wchar_t* to, DWORD flags);
BOOL DeleteFileW(const wchar_t* path);
BOOL CreateDirectoryW(const wchar_t* path, void*);
HANDLE FindFirstFileW(const wchar_t* pattern, WIN32_FIND_DATAW* found);
BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW* found);
BOOL FindClose(HANDLE h);

// Ini files (IniFile.h).
DWORD GetPrivateProfileStringW(const wchar_t* section, const wchar_t* key, const wchar_t* def, wchar_t* out, DWORD cap, const wchar_t* file);
UINT GetPrivateProfileIntW(const wchar_t* section, const wchar_t* key, int def, const wchar_t* file);
DWORD GetPrivateProfileSectionW(const wchar_t* section, wchar_t* out, DWORD cap, const wchar_t* file);
BOOL WritePrivateProfileStringW(const wchar_t* section, const wchar_t* key, const wchar_t* value, const wchar_t* file);

// Threads, events, modules.
constexpr DWORD WAIT_OBJECT_0 = 0, WAIT_TIMEOUT = 258, INFINITE = 0xFFFFFFFFu;
constexpr DWORD GET_MODULE_HANDLE_EX_FLAG_PIN = 1, GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS = 4;
constexpr DWORD DLL_PROCESS_DETACH = 0, DLL_PROCESS_ATTACH = 1;
HANDLE CreateEventW(void*, BOOL manualReset, BOOL initial, const wchar_t*);
BOOL SetEvent(HANDLE h);
HANDLE CreateThread(void*, size_t, DWORD (*entry)(void*), void* arg, DWORD, DWORD*);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
DWORD GetCurrentProcessId();
DWORD GetCurrentThreadId();
HANDLE GetCurrentProcess();
HMODULE GetModuleHandleW(const wchar_t* name);
BOOL GetModuleHandleExW(DWORD flags, const wchar_t* address, HMODULE* out);
DWORD GetModuleFileNameW(HMODULE m, wchar_t* out, DWORD cap);
HMODULE LoadLibraryW(const wchar_t* name);
BOOL FreeLibrary(HMODULE m);
[[noreturn]] void FreeLibraryAndExitThread(HMODULE m, DWORD code);
BOOL DisableThreadLibraryCalls(HMODULE m);
void* GetProcAddress(HMODULE m, const char* name);
HANDLE CreateFileMappingW(HANDLE, void*, DWORD, DWORD, DWORD size, const wchar_t* name);
void* MapViewOfFile(HANDLE h, DWORD, DWORD, DWORD, size_t);
constexpr DWORD FILE_MAP_ALL_ACCESS = 0xF001F;
inline LONG InterlockedIncrement(volatile LONG* v) { return __atomic_add_fetch(v, 1, __ATOMIC_SEQ_CST); }
inline LONG64 InterlockedExchange64(volatile LONG64* v, LONG64 to) { return __atomic_exchange_n(v, to, __ATOMIC_SEQ_CST); }
inline int64_t _InterlockedCompareExchange64(volatile int64_t* v, int64_t to, int64_t expected) {
    __atomic_compare_exchange_n(v, &expected, to, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

// Memory. Reads go through PengVIn, which refuses unmapped addresses. The
// others always fail here: game code is only changed through PengVIn's hooks.
constexpr DWORD MEM_COMMIT = 0x1000, MEM_RESERVE = 0x2000;
constexpr DWORD PAGE_NOACCESS = 1, PAGE_READONLY = 2, PAGE_READWRITE = 4, PAGE_WRITECOPY = 8, PAGE_EXECUTE = 0x10,
                PAGE_EXECUTE_READ = 0x20, PAGE_EXECUTE_READWRITE = 0x40, PAGE_EXECUTE_WRITECOPY = 0x80, PAGE_GUARD = 0x100;
struct MEMORY_BASIC_INFORMATION { void *BaseAddress, *AllocationBase; size_t RegionSize; DWORD State, Protect; };
struct SYSTEM_INFO { DWORD dwPageSize, dwAllocationGranularity; };
BOOL ReadProcessMemory(HANDLE, const void* at, void* out, size_t n, size_t* got);
size_t VirtualQuery(const void* at, MEMORY_BASIC_INFORMATION* info, size_t size);
BOOL VirtualProtect(void* at, size_t n, DWORD protect, DWORD* old);
void* VirtualAlloc(void* at, size_t n, DWORD type, DWORD protect);
BOOL FlushInstructionCache(HANDLE, const void*, size_t);
void GetSystemInfo(SYSTEM_INFO* info);

// Windows and keys. One stand-in window: the game's.
constexpr DWORD WS_EX_TOOLWINDOW = 0x80, WS_POPUP = 0x80000000u;
constexpr UINT GW_OWNER = 4, PM_REMOVE = 1, QS_ALLINPUT = 0x04FF, MAPVK_VK_TO_VSC = 0;
constexpr int SW_HIDE = 0, SW_SHOWNOACTIVATE = 4;
using WNDENUMPROC = BOOL (*)(HWND, LPARAM);
BOOL EnumWindows(WNDENUMPROC each, LPARAM arg);
DWORD GetWindowThreadProcessId(HWND w, DWORD* pid);
BOOL IsWindow(HWND w);
BOOL IsWindowVisible(HWND w);
HWND GetWindow(HWND w, UINT what);
HWND GetForegroundWindow();
int GetClassNameW(HWND w, wchar_t* out, int cap);
BOOL GetClientRect(HWND w, RECT* r);
BOOL ShowWindowAsync(HWND w, int how);
HWND CreateWindowExW(DWORD, const wchar_t*, const wchar_t*, DWORD, int, int, int, int, HWND, void*, HMODULE, void*);
BOOL DestroyWindow(HWND w);
// No clipboard and no reading of the screen here: setup codes and Auto
// brightness say so, or do nothing.
struct HDC__; using HDC = HDC__*; using HGLOBAL = void*; using COLORREF = DWORD;
constexpr UINT CF_UNICODETEXT = 13, GMEM_MOVEABLE = 2;
constexpr COLORREF CLR_INVALID = 0xFFFFFFFF;
inline BOOL OpenClipboard(HWND) { return FALSE; }
inline BOOL EmptyClipboard() { return FALSE; }
inline BOOL CloseClipboard() { return FALSE; }
inline HANDLE SetClipboardData(UINT, HANDLE) { return nullptr; }
inline HANDLE GetClipboardData(UINT) { return nullptr; }
inline HGLOBAL GlobalAlloc(UINT, size_t) { return nullptr; }
inline HGLOBAL GlobalFree(HGLOBAL h) { return h; }
inline void* GlobalLock(HGLOBAL) { return nullptr; }
inline BOOL GlobalUnlock(HGLOBAL) { return FALSE; }
inline size_t GlobalSize(HGLOBAL) { return 0; }
inline BOOL IsIconic(HWND) { return FALSE; }
inline HDC GetDC(HWND) { return nullptr; }
inline int ReleaseDC(HWND, HDC) { return 0; }
inline COLORREF GetPixel(HDC, int, int) { return CLR_INVALID; }
constexpr BYTE GetRValue(COLORREF c) { return static_cast<BYTE>(c); }
constexpr BYTE GetGValue(COLORREF c) { return static_cast<BYTE>(c >> 8); }
constexpr BYTE GetBValue(COLORREF c) { return static_cast<BYTE>(c >> 16); }
BOOL PeekMessageW(MSG* m, HWND, UINT, UINT, UINT);
BOOL TranslateMessage(const MSG* m);
LONG DispatchMessageW(const MSG* m);
DWORD MsgWaitForMultipleObjects(DWORD n, const HANDLE* handles, BOOL all, DWORD ms, DWORD);
int16_t GetAsyncKeyState(int vk);
UINT MapVirtualKeyW(UINT vk, UINT how);
int GetKeyNameTextW(LONG scan, wchar_t* out, int cap);
constexpr UINT VK_BACK = 0x08, VK_RETURN = 0x0D, VK_SHIFT = 0x10, VK_ESCAPE = 0x1B, VK_PRIOR = 0x21, VK_NEXT = 0x22, VK_END = 0x23,
               VK_HOME = 0x24, VK_LEFT = 0x25, VK_UP = 0x26, VK_RIGHT = 0x27, VK_DOWN = 0x28, VK_INSERT = 0x2D,
               VK_DELETE = 0x2E, VK_F7 = 0x76, VK_OEM_5 = 0xDC, VK_OEM_102 = 0xE2;

// Connected input devices, as opaque handles that change with the set.
struct RAWINPUTDEVICELIST { HANDLE hDevice; DWORD dwType; };
UINT GetRawInputDeviceList(RAWINPUTDEVICELIST* list, UINT* count, UINT size);

// Serial ports and the registry: LED support is not ported, these always fail.
constexpr LONG ERROR_SUCCESS = 0;
constexpr DWORD REG_SZ = 1, KEY_READ = 0x20019;
constexpr BYTE NOPARITY = 0, ONESTOPBIT = 0;
constexpr DWORD DTR_CONTROL_ENABLE = 1, RTS_CONTROL_ENABLE = 1;
struct DCB { DWORD DCBlength, BaudRate; BYTE ByteSize, Parity, StopBits; DWORD fDtrControl, fRtsControl; };
struct COMMTIMEOUTS { DWORD ReadIntervalTimeout, WriteTotalTimeoutConstant; };
inline BOOL GetCommState(HANDLE, DCB*) { return FALSE; }
inline BOOL SetCommState(HANDLE, DCB*) { return FALSE; }
inline BOOL SetCommTimeouts(HANDLE, COMMTIMEOUTS*) { return FALSE; }
inline LONG RegQueryValueExW(HKEY, const wchar_t*, DWORD*, DWORD*, BYTE*, DWORD*) { return 2; }
inline LONG RegCloseKey(HKEY) { return ERROR_SUCCESS; }
