// Shared by the Linux layer's sources; WheelBridge.cpp never sees this.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#pragma once
#include <windows.h>
#include <string>
#include <string_view>

struct pengvin_host_api;

namespace wb::lnx {

// host.cpp
extern const pengvin_host_api* g_host;      // null outside PengVIn (tools, tests)
void hostLog(const std::string& line);
void* viceHookProc(const char* name);       // the ViceHook functions the plugin looks up
std::string moduleFile();                   // <the folder with the mod's files>/WheelBridge.so
void windowSize(long& w, long& h);

// InFolder.cpp or InOneFile.cpp, by the way the mod is packaged
std::string homeDir();                      // settings, log, artwork and sounds
bool prepareHome();                         // false: its files are not there, so do not start

// GearHook.cpp
void stageGearHook();                       // inside pengvin_mod_entry only
void* gearHookBase();

// VirtualPad.cpp
void* sdlProc(const char* name);            // the SDL3 functions the plugin looks up
bool padOpen();

// devices.cpp (wheel thread)
void waitForInput(int eventFd, int ms);     // a device report, the event, or ms
std::string ignoredPads(const std::string& already);   // SDL_GAMECONTROLLER_IGNORE_DEVICES value

// win32.cpp
std::string narrow(std::wstring_view s);
std::wstring widen(std::string_view s);
std::string findPath(std::string path);     // '\\' to '/', and names in any case

struct ThreadExit {};                       // FreeLibraryAndExitThread unwinds with this

}  // namespace wb::lnx
