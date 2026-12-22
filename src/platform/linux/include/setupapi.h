// See windows.h. Serial and HID enumeration (wheel LEDs) is not ported: always empty.
#pragma once
#include <windows.h>
constexpr DWORD DIGCF_PRESENT = 2, DIGCF_DEVICEINTERFACE = 0x10, SPDRP_HARDWAREID = 1, DICS_FLAG_GLOBAL = 1, DIREG_DEV = 1;
struct SP_DEVINFO_DATA { DWORD cbSize; };
struct SP_DEVICE_INTERFACE_DATA { DWORD cbSize; };
struct SP_DEVICE_INTERFACE_DETAIL_DATA_W { DWORD cbSize; wchar_t DevicePath[1]; };
inline HDEVINFO SetupDiGetClassDevsW(const GUID*, const wchar_t*, HWND, DWORD) { return INVALID_HANDLE_VALUE; }
inline BOOL SetupDiEnumDeviceInfo(HDEVINFO, DWORD, SP_DEVINFO_DATA*) { return FALSE; }
inline BOOL SetupDiGetDeviceRegistryPropertyW(HDEVINFO, SP_DEVINFO_DATA*, DWORD, DWORD*, BYTE*, DWORD, DWORD*) { return FALSE; }
inline HKEY SetupDiOpenDevRegKey(HDEVINFO, SP_DEVINFO_DATA*, DWORD, DWORD, DWORD, DWORD) { return INVALID_HANDLE_VALUE; }
inline BOOL SetupDiDestroyDeviceInfoList(HDEVINFO) { return TRUE; }
inline BOOL SetupDiEnumDeviceInterfaces(HDEVINFO, SP_DEVINFO_DATA*, const GUID*, DWORD, SP_DEVICE_INTERFACE_DATA*) { return FALSE; }
inline BOOL SetupDiGetDeviceInterfaceDetailW(HDEVINFO, SP_DEVICE_INTERFACE_DATA*, SP_DEVICE_INTERFACE_DETAIL_DATA_W*, DWORD,
                                             DWORD*, SP_DEVINFO_DATA*) { return FALSE; }
