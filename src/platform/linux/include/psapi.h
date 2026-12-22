// See windows.h. No other Windows modules exist here: the list is always refused.
#pragma once
#include <windows.h>
inline BOOL K32EnumProcessModules(HANDLE, HMODULE*, DWORD, DWORD*) { return FALSE; }
