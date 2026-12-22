// The part of DirectInput 8 that Wheel Bridge uses, over Linux evdev
// (../devices.cpp). Axes always read 0..65535, buttons and the hat are
// numbered as on Windows.
#pragma once
#include <windows.h>

constexpr HRESULT DI_OK = 0, DI_POLLEDDEVICE = 2;
constexpr HRESULT DIERR_INPUTLOST = static_cast<HRESULT>(0x8007001Eu), DIERR_NOTACQUIRED = static_cast<HRESULT>(0x8007000Cu);
constexpr HRESULT DIERR_UNSUPPORTED = static_cast<HRESULT>(0x80004001u), DIERR_GENERIC = static_cast<HRESULT>(0x80004005u);
constexpr DWORD DI8DEVCLASS_GAMECTRL = 4, DIEDFL_ATTACHEDONLY = 1;
constexpr BOOL DIENUM_CONTINUE = 1;
constexpr DWORD DISCL_EXCLUSIVE = 1, DISCL_NONEXCLUSIVE = 2, DISCL_FOREGROUND = 4, DISCL_BACKGROUND = 8;
constexpr DWORD DIDC_POLLEDDATAFORMAT = 8, DIDC_FORCEFEEDBACK = 0x100, DISFFC_STOPALL = 2;
constexpr LONG DI_FFNOMINALMAX = 10000;
constexpr DWORD DIEFF_OBJECTOFFSETS = 2, DIEFF_CARTESIAN = 0x10, DIEB_NOTRIGGER = 0xFFFFFFFFu;
constexpr DWORD DIEP_DURATION = 1, DIEP_ENVELOPE = 0x80, DIEP_TYPESPECIFICPARAMS = 0x100, DIEP_START = 0x20000000u,
                DIEP_NORESTART = 0x40000000u;
constexpr DWORD DIPH_DEVICE = 0, DIPH_BYOFFSET = 1, DIPROPAUTOCENTER_OFF = 0;
enum DiProperty { DIPROP_RANGE, DIPROP_AUTOCENTER, DIPROP_FFGAIN };

struct DIJOYSTATE2 {
    LONG lX, lY, lZ, lRx, lRy, lRz, rglSlider[2];
    DWORD rgdwPOV[4];
    BYTE rgbButtons[128];
};
#define DIJOFS_X offsetof(DIJOYSTATE2, lX)
#define DIJOFS_Y offsetof(DIJOYSTATE2, lY)
#define DIJOFS_Z offsetof(DIJOYSTATE2, lZ)
#define DIJOFS_RX offsetof(DIJOYSTATE2, lRx)
#define DIJOFS_RY offsetof(DIJOYSTATE2, lRy)
#define DIJOFS_RZ offsetof(DIJOYSTATE2, lRz)
#define DIJOFS_SLIDER(n) (offsetof(DIJOYSTATE2, rglSlider) + (n) * sizeof(LONG))
struct DIDATAFORMAT {};
inline const DIDATAFORMAT c_dfDIJoystick2{};

struct DIDEVICEINSTANCEW { GUID guidInstance, guidProduct; wchar_t tszProductName[MAX_PATH]; };
struct DIDEVCAPS { DWORD dwSize, dwFlags; };
struct DIPROPHEADER { DWORD dwSize, dwHeaderSize, dwObj, dwHow; };
struct DIPROPRANGE { DIPROPHEADER diph; LONG lMin, lMax; };
struct DIPROPDWORD { DIPROPHEADER diph; DWORD dwData; };
struct DIENVELOPE { DWORD dwSize, dwAttackLevel, dwAttackTime, dwFadeLevel, dwFadeTime; };
struct DICONDITION { LONG lOffset, lPositiveCoefficient, lNegativeCoefficient; DWORD dwPositiveSaturation, dwNegativeSaturation; LONG lDeadBand; };
struct DIPERIODIC { DWORD dwMagnitude; LONG lOffset; DWORD dwPhase, dwPeriod; };
struct DIEFFECT {
    DWORD dwSize, dwFlags, dwDuration, dwSamplePeriod, dwGain, dwTriggerButton, dwTriggerRepeatInterval, cAxes;
    DWORD* rgdwAxes; LONG* rglDirection; DIENVELOPE* lpEnvelope; DWORD cbTypeSpecificParams; void* lpvTypeSpecificParams;
};
inline constexpr GUID GUID_Spring{0x13541C27, 0x8E33, 0x11D0, {0x9A, 0xD0, 0, 0xA0, 0xC9, 0xA0, 0x6E, 0x35}};
inline constexpr GUID GUID_Damper{0x13541C28, 0x8E33, 0x11D0, {0x9A, 0xD0, 0, 0xA0, 0xC9, 0xA0, 0x6E, 0x35}};
inline constexpr GUID GUID_Sine{0x13541C23, 0x8E33, 0x11D0, {0x9A, 0xD0, 0, 0xA0, 0xC9, 0xA0, 0x6E, 0x35}};

struct IDirectInputEffect {
    virtual HRESULT SetParameters(const DIEFFECT* e, DWORD flags) = 0;
    virtual HRESULT Stop() = 0;
    virtual ULONG Release() = 0;
protected:
    ~IDirectInputEffect() = default;
};
struct IDirectInputDevice8W {
    virtual HRESULT SetDataFormat(const DIDATAFORMAT*) = 0;
    virtual HRESULT GetCapabilities(DIDEVCAPS* caps) = 0;
    virtual HRESULT SetCooperativeLevel(HWND, DWORD) = 0;
    virtual HRESULT SetProperty(DiProperty which, const DIPROPHEADER* value) = 0;
    virtual HRESULT SetEventNotification(HANDLE event) = 0;
    virtual HRESULT Acquire() = 0;
    virtual HRESULT Unacquire() = 0;
    virtual HRESULT Poll() = 0;
    virtual HRESULT GetDeviceState(DWORD size, void* out) = 0;
    virtual HRESULT CreateEffect(const GUID& kind, const DIEFFECT* e, IDirectInputEffect** out, void*) = 0;
    virtual HRESULT SendForceFeedbackCommand(DWORD command) = 0;
    virtual ULONG Release() = 0;
protected:
    ~IDirectInputDevice8W() = default;
};
using DIENUMDEVICESCALLBACKW = BOOL (*)(const DIDEVICEINSTANCEW*, void*);
struct IDirectInput8W {
    virtual HRESULT EnumDevices(DWORD kind, DIENUMDEVICESCALLBACKW each, void* arg, DWORD flags) = 0;
    virtual HRESULT CreateDevice(const GUID& instance, IDirectInputDevice8W** out, void*) = 0;
    virtual ULONG Release() = 0;
protected:
    ~IDirectInput8W() = default;
};
inline constexpr GUID IID_IDirectInput8W{0xBF798031, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};
HRESULT DirectInput8Create(HMODULE, DWORD version, const GUID&, void** out, void*);
