// Wheel Bridge: racing wheels (MOZA, Logitech, Thrustmaster, Fanatec) for GTA VI
// under VODKA, as a ViceHook .asi plugin (Windows x64): steering and pedals as a
// virtual gamepad, force feedback, and a manual gearbox with clutch.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later (LICENSE).
// The manual gearbox uses game facts documented by Manual 6
// (github.com/jackonick/Manual-6, GPL-3.0-or-later). See NOTICE.md.
//
// Two parts:
//  - The ViceHook script (a fiber on the game's script thread) asks the game,
//    every tick, whether the player sits in a vehicle's driver seat and how
//    fast it goes, and leaves a heartbeat. Natives may only be called there.
//  - A wheel thread of its own owns everything else: VODKA's SDL3 virtual
//    gamepad, the DirectInput wheel and its force feedback. It wakes whenever
//    the wheel reports, so steering is not tied to the game's script ticks.
//    Without a fresh heartbeat it goes neutral and stops all forces; after
//    5 s without one it closes everything and ends, and the script starts it
//    again when ticks resume. It holds a reference on this module, so a
//    ViceHook reload never unloads code it is still running.
//
// Settings: WheelBridge.ini beside the plugin. Never writes VODKA files.
#define DIRECTINPUT_VERSION 0x0800
// Research tools (the Record ... menu actions, [Debug] WheelResearch and
// NitroScan) are left out of release builds. Build with -DWB_RESEARCH=1 to
// bring them back for development.
#ifndef WB_RESEARCH
#define WB_RESEARCH 0
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "DashTools.h"
#include "MouseLayout.h"
#include "Bindings.h"
#include "ShiftOverlap.h"
#include "CityClutch.h"
#include "GearStudy.h"
#include "VehicleCatalog.h"
#include <psapi.h>
#include <dinput.h>
#include <setupapi.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

#include "WheelHook.h"
#include "WheelLink.h"
#include "Latency.h"
#include "WheelMapping.h"
#include "Downshift.h"
#include "PedalLearn.h"
#include "Handbrake.h"
#include "Ignition.h"
#include "DriverInput.h"
#include "ForceTiming.h"
#include "Assists.h"
#include "TyreFeel.h"
#include "StabilityStudy.h"
#include "PadMenu.h"
#include "FfbLimits.h"
#include "LogiLeds.h"
#include "Camera.h"
#include "CameraKeys.h"
#include "InputWatch.h"
#include "Cabin.h"
#include "Drift2.h"
#include "RoadFeel.h"
#include "Session.h"
#include "LocalReport.h"
#include "PoseProbe.h"
#include "SimFeel.h"
#include "InputPolicy.h"
#include "SuspensionResearch.h"
#include "SuspFeel.h"
#include "FfbTune.h"
#include "HillPhysics.h"
#include "ClutchShock.h"

namespace {

template <class T> T proc(HMODULE m, const char* name) {
    return reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(m, name)));
}

// ---------------------------------------------------------------------------
// ViceHook SDK (sdk/inc/main.h): extern "C" exports.
using Script = void (*)();
using RegisterScript = void (*)(HMODULE, Script);
using UnregisterScript = void (*)(HMODULE);
using ScriptWait = void (*)(DWORD);
using NativeInit = void (*)(uint64_t);
using NativePush = void (*)(uint64_t);
using NativeCall = uint64_t* (*)();
using NativeExists = BOOL (*)(uint64_t);
using KeyboardHandler = void (*)(DWORD key, WORD repeats, BYTE scanCode, BOOL isExtended, BOOL isWithAlt,
                                 BOOL wasDownBefore, BOOL isUpNow);
using KeyboardHandlerRegister = void (*)(KeyboardHandler);
using VhDrawRect = void (*)(float x, float y, float w, float h, uint32_t rgba);
using VhDrawText = void (*)(const char* utf8, float x, float y, float size, uint32_t rgba, int align);
using BlockGameInput = void (*)(uint32_t what);
using ShowNotification = void (*)(const char* utf8);
using VhCreateTexture = int (*)(const char* utf8Path);   // -1 when the file is missing
using VhDrawImage = void (*)(int texture, float x, float y, float w, float h, float opacity);
using GetGameBase = void* (*)();
constexpr uint32_t kBlockKeyboard = 1;  // VH_BLOCK_KEYBOARD
constexpr uint32_t kBlockPadNav = 2;    // VH_BLOCK_PAD_NAV: a pad's D-pad, A and B (XInput, SDL 3 pads)
using BlockGameKey = void (*)(int vk);                       // ViceHook 0.7+
using GetHookBuild = int (*)(char* out, int cap);            // ViceHook 0.9.1+
using GetHookVersion = uint32_t (*)();
using UnloadHandlerRegister = void (*)(HMODULE module, void (*handler)());   // newer than 0.9.1
BlockGameKey g_blockKey{};

// GTA VI 1.0.2.1 native ids (ViceHook sdk/inc/natives.h). Entities are two cells.
constexpr uint64_t kPlayerPedId = 0x6471F11FF69D8A77ull;
constexpr uint64_t kIsPedSittingInAnyVehicle = 0x124601077D955A79ull;
constexpr uint64_t kIsPedOnFoot = 0x4C80A64DFE011982ull;
constexpr uint64_t kGetVehiclePedIsUsing = 0xE5D157829F6B52FEull;
constexpr uint64_t kGetPedInVehicleSeat = 0x8F49AC9944BF22DDull;
constexpr uint64_t kGetVehiclePedIsEntering = 0x27C85A0306D96E51ull;  // (ped) -> vehicle being entered
constexpr uint64_t kGetEntitySpeed = 0x5ACC207E04945AEFull;
constexpr uint64_t kGetEntityHeading = 0x91D0AAF83DCF226Aull;      // radians
constexpr uint64_t kGetEntityCoords = 0x6C660BB25792A0F9ull;       // (entity, alive) -> x, y, z
constexpr uint64_t kGetEntitySpeedVector = 0x95BE623A0D24F67Eull;  // (entity, relative): x,y in cell 0
constexpr uint64_t kSetVehicleEngineOn = 0x3465D18749B305EBull;    // (vehicle, on, instantly, disableAutoStart)
// Car functions (ids from the ViceHook SDK for build 1.0.2.1).
constexpr uint64_t kSetVehicleLights = 0x6AD351829D60F5F1ull;       // (vehicle, 0 game / 1 off / 2 on)
constexpr uint64_t kSetVehicleFullbeam = 0x9408EC238C9C66B2ull;     // (vehicle, on)
constexpr uint64_t kSetVehicleIndicatorLights = 0x1561A233A564614Aull;  // (vehicle, 0 right / 1 left, on)
constexpr uint64_t kSetVehicleInteriorlight = 0x0A0EB658A09199B2ull;    // (vehicle, on)
constexpr uint64_t kSetVehicleDoorOpen = 0x5B98DBEDAAF31C6Dull;     // (vehicle, door, loose, instantly)
constexpr uint64_t kSetVehicleDoorShut = 0xE02F15F695C3DB46ull;     // (vehicle, door, instantly)
constexpr uint64_t kIsVehicleDoorFullyOpen = 0xC3856EF8851E6EEBull; // (vehicle, door)
constexpr uint64_t kRollDownWindows = 0x96BAA334B9DDFC73ull;        // (vehicle)
constexpr uint64_t kRollUpWindow = 0xDA11EA31D6B94BA3ull;           // (vehicle, window)
constexpr uint64_t kGetEntityHealth = 0x158C3F087DC97878ull;   // (entity) -> int
constexpr uint64_t kGetPedMaxHealth = 0x17CDB10CB8FF5BE9ull;   // (ped) -> int
constexpr uint64_t kIsFirstPersonVehicleCam = 0x7A1B32DF74B52D9Aull; // IS_CINEMATIC_FIRST_PERSON_VEHICLE_INTERIOR_CAM_RENDERING
constexpr uint64_t kGetEntityModel = 0x6DEF2C9A2589560Cull;          // GET_ENTITY_MODEL (entity): 64-bit model key
constexpr uint64_t kIsEntityInAir = 0xB68DFF497791C813ull;           // IS_ENTITY_IN_AIR (entity)
constexpr uint64_t kIsLoadingScreenActive = 0x6F9A64F38E2B40A7ull;   // GET_IS_LOADING_SCREEN_ACTIVE ()
constexpr uint64_t kIsScreenFadedOut = 0x20D007B80AB8D37Full;        // IS_SCREEN_FADED_OUT ()
constexpr uint64_t kIsPlayerSwitching = 0xAD6886E212DF34E0ull;       // IS_PLAYER_SWITCH_IN_PROGRESS ()
constexpr uint64_t kIsPedUsingPhone = 0x7D0DA88AD501AD08ull;         // IS_PED_RUNNING_MOBILE_PHONE_TASK (ped, bool)
constexpr uint64_t kModelElegy = 0xD3A19CECE719C563ull;              // "elegy": every '90 Annis Elegy
constexpr uint64_t kModelFuto = 0x4C4015FEB328AF2Cull;               // "futo": the '85 Karin Futo

// Car functions a wheel button can trigger (script fiber).
enum CarFn {
    kFnHeadlights, kFnHighBeam, kFnFlash, kFnIndicatorLeft, kFnIndicatorRight, kFnHazards,
    kFnInteriorLight, kFnDriverDoor, kFnPassengerDoor, kFnHood, kFnTrunk, kFnWindows, kFnEngine,
    kFnCruise, kFnLimiter,       // wheel thread (they act on the throttle)
    kCarFnCount
};

struct Entity {
    uint64_t a = 0, b = 0;
    bool valid() const { return a || b; }
    bool operator==(const Entity& o) const { return a == o.a && b == o.b; }
};

// ---------------------------------------------------------------------------
// SDL3 ABI (SDL 3.2+ public headers).
using SDLJoystickID = uint32_t;
struct SDLJoystick;
struct SDLGUID { uint8_t data[16]; };
struct SDLVirtualTouchpadDesc { uint16_t nfingers; uint16_t padding[3]; };
struct SDLVirtualSensorDesc { int type; float rate; };
struct SDLVirtualDesc {
    uint32_t version;
    uint16_t type, padding, vendor_id, product_id;
    uint16_t naxes, nbuttons, nballs, nhats, ntouchpads, nsensors;
    uint16_t padding2[2];
    uint32_t button_mask, axis_mask;
    const char* name;
    const SDLVirtualTouchpadDesc* touchpads;
    const SDLVirtualSensorDesc* sensors;
    void* userdata;
    void (*Update)(void*);
    void (*SetPlayerIndex)(void*, int);
    bool (*Rumble)(void*, uint16_t, uint16_t);
    bool (*RumbleTriggers)(void*, uint16_t, uint16_t);
    bool (*SetLED)(void*, uint8_t, uint8_t, uint8_t);
    bool (*SendEffect)(void*, const void*, int);
    bool (*SetSensorsEnabled)(void*, bool);
    void (*Cleanup)(void*);
};
static_assert(sizeof(SDLVirtualDesc) == 136, "SDL_VirtualJoystickDesc must be 136 bytes on x64");
static_assert(sizeof(SDLVirtualTouchpadDesc) == 8, "SDL_VirtualJoystickTouchpadDesc size");

constexpr int kSdlMinVersion = 3002000;  // SDL_VERSIONNUM(3, 2, 0)
constexpr uint16_t kSdlJoystickTypeGamepad = 1;

enum PadAxis { kLeftX = 0, kLeftY, kRightX, kRightY, kLeftTrigger, kRightTrigger, kPadAxisCount };
constexpr int kPadButtonCount = 15;  // SDL_GamepadButton south .. dpad right
const wchar_t* const kPadButtonNames[kPadButtonCount] = {
    L"a", L"b", L"x", L"y", L"back", L"guide", L"start", L"leftstick", L"rightstick",
    L"leftshoulder", L"rightshoulder", L"dpup", L"dpdown", L"dpleft", L"dpright"};
constexpr const char* kMappingBody =
    "a:b0,b:b1,x:b2,y:b3,back:b4,guide:b5,start:b6,leftstick:b7,rightstick:b8,"
    "leftshoulder:b9,rightshoulder:b10,dpup:b11,dpdown:b12,dpleft:b13,dpright:b14,"
    "leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5";

struct Sdl {
    HMODULE module{};
    SDLJoystickID (*attach)(const SDLVirtualDesc*){};
    bool (*detach)(SDLJoystickID){};
    SDLJoystick* (*open)(SDLJoystickID){};
    void (*close)(SDLJoystick*){};
    bool (*setAxis)(SDLJoystick*, int, int16_t){};
    bool (*setButton)(SDLJoystick*, int, bool){};
    SDLGUID (*guidForId)(SDLJoystickID){};
    void (*guidToString)(SDLGUID, char*, int){};
    bool (*setMapping)(SDLJoystickID, const char*){};
    const char* (*getError)(){};
    int (*getVersion)(){};
    SDLJoystickID* (*getGamepads)(int*){};
    void (*sdlFree)(void*){};
};

// ---------------------------------------------------------------------------
// Configuration (read once by the script before the wheel thread starts;
// read-only afterwards).
enum AxisId { kX = 0, kY, kZ, kRx, kRy, kRz, kSlider0, kSlider1, kAxisIdCount };
const wchar_t* const kAxisNames[kAxisIdCount] = {L"X", L"Y", L"Z", L"RX", L"RY", L"RZ", L"S0", L"S1"};
const DWORD kAxisOffsets[kAxisIdCount] = {DIJOFS_X, DIJOFS_Y, DIJOFS_Z, DIJOFS_RX, DIJOFS_RY, DIJOFS_RZ,
                                          DIJOFS_SLIDER(0), DIJOFS_SLIDER(1)};

struct DeviceMatch {
    std::wstring nameContains;
    std::vector<std::wstring> excludeNames;
    uint16_t vendorId = 0, productId = 0;
};

struct FfbConfig {
    bool enabled = true;
    bool smoothG920 = true;
    double strength = 80;        // % master gain
    double centering = 50;       // % self-centering force at full speed
    double standstill = 30;      // % of centering kept at a standstill
    double fullSpeedKmh = 60;    // speed where centering reaches 100 %
    double fullForceAngle = 120;  // degrees from center where centering is at full force
    double damper = 50;          // %
    double rumble = 60;          // % of the game's rumble as vibration
    double cornering = 50;       // % of the centering that only comes with cornering load
    double gripLoss = 70;        // % lighter when the car slides
    double stiffness = 40;       // % spring coefficient: lower gives under the hands
    double contactDetail = 50;   // % tyre load detail (0.9: 50 after the 2026-12-21 drive; 25 was hard to feel)
    double roadTexture = 60;     // % vibration from the car bouncing over rough ground
    bool invert = false;         // flip the centering direction (wheels that report it reversed)
    double style = 0;            // centering: 0 realistic (cornering weight, none at rest), 1 classic spring, 2 off
    double caster = 55;          // realistic: % of the centering that returns the wheel once rolling (caster)
    bool muteHurt = true;        // no game rumble while the player is hurt (the heartbeat), except after impacts
    double hurtBelow = 50;       // % of max health counted as hurt
    // Driving feel.
    double gripLimit = 1.2;      // g: lateral grip where the front tyres reach their limit
    double gripDrop = 25;        // % the weight drops off past that limit (the front washing wide)
    double awdPull = 0;          // % of the slide lightness taken back under throttle (driven front wheels)
    double engineVib = 0;        // % engine vibration: hum with the revs, limiter bounce (off by default)
    double cylinders = 4;        // engine layout for the vibration (6 = smooth inline-6, 8 = lumpy V8)
    double jolts = 60;           // % thump from bumps, kerbs and landings
    double shiftKick = 30;       // % kick through the rim on a gear change
    bool airLight = true;        // the wheel goes light while the car is in the air
    double selfSteer = 35;       // % pull toward opposite lock in a slide (front tyres aligning with the travel)
    double frontLock = 40;       // degrees: the front wheels' full lock in the game (for the counter-steer angle)
    double impactKick = 50;      // % yank through the rim when a hit shoves the nose sideways
    double crashJolt = 60;       // % a hard jolt through the rim in any crash (head-on and rear hits too)
    double absPulse = 30;        // % pulse through the rim when braking hard at speed
    double standstillWeight = 30; // % extra damping when stopped (tyres scrubbing), gone by 3.5 m/s
    bool tyreData = true;        // the feel from the game's own tyre forces (menu: Force feedback > Tyre force feedback)
    double tyreLimitLight = 50;  // % lighter as the front tyres reach their grip limit
    double wheelspinRumble = 10; // % rumble as the tyres break loose (tyre data)
    double softClip = 80;        // % of the limit where strong forces start to bend instead of clipping (0 = off)
    double forceLevel = 100;     // % internal force level before clipping (set by the force tuner)
    double minForce = 0;         // % minimum force: small forces lifted past a gear-driven base's dead band
    double wheelType = 0;        // 0 auto, 1 gear, 2 belt, 3 direct drive (for the recommended settings)
    double endstop = 60;         // % push back past the car's steering lock (0 = off)
    // Simulation (0.9, all off by default).
    double wetRoads = 50;        // % how much a wet road changes the feel (lighter, aquaplaning at speed)
    double kerbKicks = 50;       // % a kerb or pothole under one front wheel turns the rim toward it (suspension data)
    double surfaceFeel = 50;     // % each surface's own feel: cobble chatter, grass wobble, gravel crunch (learned per surface)
    double frontThump = 50;      // % both front wheels hitting together: a central thump
    double rearVibration = 40;   // % the rear wheels' hits as a soft chassis vibration
    double extensionLight = 50;  // % the fronts extending fast (a crest) makes the steering light
    double suspTexture = 40;     // % small quick suspension movements as road texture
    double rackFriction = 0;     // % steering rack friction: resists every turn of the rim
    double rackInertia = 0;      // % rack and wheel mass: resists speeding up and stopping a turn
    double tyreScrub = 0;        // % buzz through the rim past the front tyres' grip limit (needs tyre data)
    double weightTransfer = 0;   // % heavier under braking, lighter under power
};

// A car's own feel, on top of your settings. Strength-like values are % of
// your own setting (100 = the same), so your taste stays the base and the
// car adds its character; the rest describe the car itself.
struct CarProfile {
    bool known = false;          // a car's model was read
    bool enabled = false;        // its own feel applies
    bool builtIn = false;        // Wheel Bridge ships a profile for it
    std::wstring name;
    double force = 100, weight = 100, caster = 100, damper = 100, stiffness = 100, texture = 100;
    double steerSpeed = 100, speedBoost = 100, engineVib = 100, jolts = 100, shiftKick = 100;
    double gripLimit = 1.2, gripDrop = 25, awdPull = 0, cylinders = 4, shiftAt = 92;
    double selfSteer = 35, frontLock = 40;   // counter-steer pull (%) and front-wheel lock (deg)
    bool realLock = false;       // steering lock as in the real car (wheel turns lock to lock)
    double lockDeg = 900;
    double centerSoft = 0;       // % softer steering around center (variable-ratio road cars)
};
wchar_t g_carSection[40] = L"";                 // [Preset.<name>] of the chosen preset; empty when off
char g_carHeader[64] = "Driving feel preset";
const wchar_t* const kPresetNames[] = {L"Off", L"Elegy", L"Futo", L"City", L"Muscle", L"Supercar", L"Rally", L"SUV"};
constexpr int kPresetCount = 8;   // driving feel presets (0 = off)
uint64_t g_carModel = 0;

struct GearConfig {
    bool manual = false;         // manual gearbox on (saved as the start mode)
    int upButton = -1, downButton = -1, toggleButton = -1;  // wheel button numbers
    int reverseButton = -1;      // sequential: straight into R (stopped), again for N
    double bite = 50;            // % clutch travel where the engine disconnects
    double engagement = 30;      // pedal percentage points from contact to lock
    double clutchShock = 70;     // % jolt for letting the clutch up roughly (0 = off)
    double overRev = 115;        // % of top revs a downshift may reach
    bool brakeReverses = false;  // stock: holding the brake when stopped reverses (else only via R)
    double hillLoad=100;
    bool stall = false;          // the engine can stall
    bool hillRoll = true;        // clutch in or neutral on a slope: the car rolls back (HillPhysics.h)
    bool display = true;         // gear display at the bottom right
    // Driving assists (Assists.h).
    bool creep = false;          // idle creep in 1st, 2nd and reverse (manual gearbox); revs the engine (no idle torque in the game)
    double creepStrength = 15;   // % throttle that stands in for idle torque
    bool autoBlip = false;        // a blip of throttle on downshifts off the brake
    bool ignitionCut = true;     // the throttle cut for a moment on upshifts with it held
    bool launch = false;          // launch control: clutch (or brake) + full throttle in 1st when stopped
    double launchRevs = 65;      // % of top revs held during a launch
    double driftMode = 0, weightFeel = 60, clutchLoad = 0;
    double engineBraking = 0, clutchInertia = 0;   // % (Simulation, off by default)
    bool tandem = false;
    double csAssist = 0;         // % of the way to opposite lock added to your steering in a slide
    double limiterKmh = 50;      // speed limiter (its button switches it on)
};

// Per function (wb::bind::Fn): a second device button, a key and a
// controller combo, beside its main wheel button.
struct BindSet {
    int alt[wb::bind::kCount], key[wb::bind::kCount], pad[wb::bind::kCount];
    BindSet() { for (int i = 0; i < wb::bind::kCount; ++i) { alt[i] = -1; key[i] = 0; pad[i] = -1; } }
    bool any(int f) const { return alt[f] >= 0 || key[f] > 0 || pad[f] >= 0; }
};
// Their ini names (the wheel button's own key; [Keyboard] / [Controller], and +"2" in the button layout).
const wchar_t* const kBindKey[wb::bind::kCount] = {
    L"ShiftUpButton", L"ShiftDownButton", L"ReverseButton", L"ToggleButton",
    L"CarHeadlights", L"CarHighBeam", L"CarFlash", L"CarIndicatorLeft", L"CarIndicatorRight", L"CarHazards",
    L"CarInteriorLight", L"CarDriverDoor", L"CarPassengerDoor", L"CarHood", L"CarTrunk", L"CarWindows", L"CarEngine",
    L"CarCruise", L"CarLimiter", L"CameraCycle", L"CameraCockpit", L"CameraTracked", L"CameraGame"};

struct Config {
    GearConfig gear;
    AxisId clutchAxis = kSlider0;
    wb::PedalConfig clutch;
    DeviceMatch wheel;
    bool separatePedals = false;
    std::vector<std::wstring> extraNames;   // more devices whose buttons count, by name (a rim with its own USB cable)
    bool pauseForController = true;  // a gamepad (DualSense, Xbox...) in use pauses the wheel
    bool padButtonsOnly = true;      // only its buttons and D-pad do: a drifting stick never takes over (0.9)
    bool switchMessages = false;     // on-screen message when the wheel pauses / takes over
    bool drivingTips = false;        // on-screen driving tips (clutch in to start, stall, lugging)
    DeviceMatch pedals;
    AxisId steeringAxis = kX, throttleAxis = kZ, brakeAxis = kRz;
    wb::SteeringConfig steering;
    wb::PedalConfig throttle, brake;
    wb::cam::Bindings cameraKeys;
    BindSet binds;
    int buttonSource[kPadButtonCount];
    int carButton[kCarFnCount];  // wheel button per car function, -1 = none
    int radioKey[wb::RadioKeys::kCount] = {-1, -1, -1};   // next, previous, on / off, while the radio is held open
    bool swapIndicators = false; // left and right indicator swapped
    bool engineKeyOnly = true;   // the engine starts and stops only with the Engine button (when one is set)
    // A separate shifter / handbrake (e.g. Turtle Beach VelocityOne Multi-Shift).
    // Button numbers 64 and up are the shifter's buttons (64 = its button 0).
    DeviceMatch shifter;         // [Shifter]; empty = any controller named like a shifter
    int shifterGear[8] = {-1,-1,-1,-1,-1,-1,-1,-1}; // [0] reverse, [1..7] gears, -1 = unmapped
    double shifterHbDevice = 0;  // which extra device has the handbrake: 0 automatic, 1..3
    double shifterHbAxis = 0;    // its analog handbrake axis: 0 none (any axis on a device named like a handbrake), 1 X .. 8 S1
    double shifterHbAt = 30;     // % pulled that counts as the handbrake
    bool shifterHbAnalog = true; // a handbrake lever's pull sets how much it brakes (pulsed), not just on/off
    bool shifterClutch = false;  // H-pattern: a gear goes in only with the clutch pressed (else it grinds)
    bool povDpad = false;        // the wheel's D-pad (POV hat) acts as the gamepad D-pad
    bool onlyWhenDriving = true;
    double wheelRotation = 900;  // lock-to-lock degrees, as set in Pit House
    FfbConfig ffb;
    bool logRawAxes = false;
    double cabinVolume = 0;
    bool cabinWheel = true;      // the cabin's steering wheel turns 1:1 with the real wheel
    bool cabinStick = true;      // the cabin's gear stick moves to the gear held
    bool soundShift = false, soundGrind = true, soundTick = true, gameNotices = false;
    bool gearboxLog = false;     // once-a-second gearbox diagnostics
    bool wheelResearch = false;  // record the car's object for finding wheel data (changes nothing)
    bool nitroScan = false;      // research: look for the nitro amount near the gearbox
    bool feelLog = false;        // log bumps, landings, shift kicks and peak g (tuning)
    CarProfile car;              // the chosen driving feel preset, applied to every car
    double feelPreset = 0;       // 0 off, 1 Elegy, 2 Futo, 3 City, 4 Muscle, 5 Supercar, 6 Rally, 7 SUV
    double menuTheme = 0;        // 0 Racing (black, white, red), 1 Neon (pink, purple, cyan)
    struct Hud {
        bool preview = true, autoDim = false;
        double darkLevel = 65;
        bool enabled = false;
        bool mph = false;
        double size = 24;        // % of the screen height
        double x = 79, y = 84;   // centre, % of the screen
        double shiftAt = 92;     // shift light from this % of the redline
        double opacity = 100;
        double portraitOpacity = 60;  // % for a skin's portrait.png (see-through)
        double skinIndex = 0;    // menu choice among the skins found
        std::wstring skin = L"default";
        bool logRevs = false;    // [Debug] HudLog: revs and redline once a second
        bool hideFirstPerson = false;   // hidden while the first-person camera is on
        double phoneMode = 2;    // with the phone out: 0 stays, 1 dimmed, 2 hidden
        double phoneDim = 30;    // % opacity when dimmed
        bool hideOnPause = false; // hide the overlay while the game is paused (it would stay frozen on screen)
        bool animatePortrait = true;    // portrait bobs with the revs, hops on shifts, shakes on hits
        bool nitroLive = false;  // nitro bar follows nitro use (off: always full and lit)
        double nitroBurn = 3;    // estimated nitro bar: seconds from full to empty
        double nitroRefill = 30; // and from empty back to full
    } hud;
    struct Leds {
        bool enabled = true;
        double from = 70, full = 94;   // % of the redline where the strip starts / is full
        bool flash = true;             // flash past "full"
        double protocol = 0;           // 0 both, 1 older firmware (base), 2 newer firmware (wheel)
        bool logitech = false;         // Logitech G27 / G29 / G923 (PlayStation/PC) rev lights (opt-in test)
    } leds;
    struct Telemetry {
        bool enabled = false;
        bool inputs = false, gmeter = false, graph = false, drift = true, tyres = false, radar = true;
        double driftStyle = 0;   // drift block: 0 points, 1 analysis (signed angle, time, steering; then how it ended)
        double size = 16;        // panel height, % of the screen
        double x = 1.5, y = 58;  // top-left corner, % of the screen
        double opacity = 85;
        // Each block's own place (pedals, G-meter, drift, tyres, graph) once
        // moved apart in the HUD editor; x < 0: it sits in the strip above.
        wb::layout::Place part[wb::layout::kTeleParts] = {{-1, 0, 0}, {-1, 0, 0}, {-1, 0, 0}, {-1, 0, 0}, {-1, 0, 0}, {-1, 0, 0}};
    } tele;
    struct Camera {
        bool enabled = true;           // the camera button also goes through Wheel Bridge's cameras
        double gameViews = 3;          // car cameras the game cycles through before ours
        double fov = 55;               // first-person field of view (deg)
        double seatForward = 0, seatHeight = 0, seatSide = 0;   // cm from where the driver's eyes are
        double lookDown = 0;           // deg the view tips down (to see the dash)
        double driftLook = 80, lookAhead = 40, gForce = 50, horizon = 50, swing = 50;   // %
        bool headTracking = false;     // opentrack over UDP (its own stop in the cycle)
        double port = 4242;
        double turn = 100, move = 100, smooth = 30;   // %, %, ms
        bool invertYaw = false, invertPitch = false;
        bool hideHead = true;          // leave out the driver's own head (near clip)
        bool hideDriver = true;       // hide the whole driver while the cockpit camera shows
        bool nativeSwing = false;     // old test (Codex): pulsed right-stick swing; replaced by holdFirstPerson
        bool holdFirstPerson = false; // keep VODKA's first person (F7) pointed ahead, with the head swing
        bool freezeTest = false;
        bool headSwing = false;       // experimental: the cockpit camera moves with the head
        double maxYaw = 20;           // deg: the furthest the head turns left or right (a little, by default)
        double returnSpeed = 200;     // % how fast the head turns back to the road after a turn or a slide
        double swingGlide = 200;      // ms: head swing by two cameras the game glides between (0 = move ours directly, flickers)
        bool turnOnlyTest = false;
        bool rotTest = false;
        bool swayOnlyTest = false;
        bool headBoneTest = true;     // test: the camera rides the driver's head bone; the game moves it, we never do    // test: the camera moves (g-forces) but never turns or re-aims         // test: turn with SET_CAM_ROT from the car's own angles, never re-aim    // test: head turns, but the camera never moves (attached once)      // test: no head motion at all, so the camera is never moved after it is placed
        bool takeOverGameFp = false;    // the game's own first person (VODKA F7, Kerosene): ours takes its place
    } cam;
};

// The settings the in-game menu changes while driving. The script edits them
// in g_cfg under g_cfgLock; the wheel thread copies them into g_live once per
// pass and reads only that copy.
struct Live {
    wb::cam::CycleConfig cameraCycle;
    wb::SteeringConfig steering;
    double wheelRotation = 900;
    FfbConfig ffb;
    GearConfig gear;
    wb::cam::Bindings cameraKeys;
    BindSet binds;
    int buttonSource[kPadButtonCount];
    int carButton[kCarFnCount];
    int radioKey[wb::RadioKeys::kCount];
    bool povDpad = false;
    uint32_t hatTaken = 0;       // D-pad directions with a job of their own
    int shifterGear[8];
    int shifterHbAxis = 0;
    int shifterHbDevice = 0;
    double shifterHbAt = 30;
    bool shifterHbAnalog = true;
};

// ---------------------------------------------------------------------------
// State shared between the script and the wheel thread.
HMODULE g_module{};
ScriptWait g_wait{};
std::wstring g_dir, g_logPath;
Config g_cfg;
std::mutex g_cfgLock;

// The feel that applies in the current car: your settings, with the car's
// profile on top when it has one.
void applyCar(const Config& c, FfbConfig& f, wb::SteeringConfig& s, double rotation) {
    const CarProfile& p = c.car;
    if (!(p.known && p.enabled)) return;
    auto rel = [](double v, double pctOf, double lo, double hi) { return std::clamp(v * pctOf / 100.0, lo, hi); };
    f.strength = rel(f.strength, p.force, 0, 100);
    f.centering = rel(f.centering, p.weight, 0, 100);
    f.caster = rel(f.caster, p.caster, 0, 100);
    f.damper = rel(f.damper, p.damper, 0, 100);
    f.stiffness = rel(f.stiffness, p.stiffness, 5, 100);
    f.roadTexture = rel(f.roadTexture, p.texture, 0, 100);
    f.engineVib = rel(f.engineVib, p.engineVib, 0, 100);
    f.jolts = rel(f.jolts, p.jolts, 0, 100);
    f.shiftKick = rel(f.shiftKick, p.shiftKick, 0, 100);
    f.gripLimit = p.gripLimit;
    f.gripDrop = p.gripDrop;
    f.awdPull = p.awdPull;
    f.cylinders = p.cylinders;
    f.selfSteer = p.selfSteer;
    f.frontLock = p.frontLock;
    s.gain = s.gain * p.steerSpeed / 100.0;
    s.speedBoost = s.speedBoost * p.speedBoost / 100.0;
    // Real lock: full lock where the real car has it (never past the wheel's own end).
    if (p.realLock && p.lockDeg > 0) s.gain = std::max(1.0, rotation / p.lockDeg);
    // Softer around center: the preset's or your own (Steering page), whichever is more.
    s.centerSoftness = std::clamp(std::max(s.centerSoftness, p.centerSoft / 100.0), 0.0, 0.8);
}
double shiftPoint(const Config& c) { return (c.car.known && c.car.enabled) ? c.car.shiftAt : c.hud.shiftAt; }
Live g_live;  // wheel thread only
std::atomic<uint64_t> g_heartbeat{0};    // GetTickCount64 of the last script tick
std::atomic<bool> g_driving{false};      // the player sits in a driver seat
std::atomic<float> g_speedMs{0.0f};      // the player's vehicle speed, m/s
std::atomic<uint32_t> g_rumble{0};       // game rumble: low << 16 | high
std::atomic<float> g_load{1.0f};         // cornering load 0..1 (1 when unknown)
std::atomic<float> g_grip{1.0f};         // grip 0..1 (1 when unknown)
std::atomic<uint64_t> g_roadAt{0}, g_bumpAt{0};
std::atomic<float> g_rough{0.0f};
std::atomic<float> g_simWet{0}, g_simWetScale{1}, g_simRack{0}, g_simScrub{0}, g_simTransfer{1};
std::atomic<float> g_simRT{0}, g_simLT{0}, g_simCoupling{1};
std::atomic<uint64_t> g_shockAt{0};       // wheel thread -> script: a rough clutch release (the car lurches)
std::atomic<float> g_shockMag{0};
std::atomic<float> g_suspKick{0.0f};      // suspension: last kerb kick (+ right), script thread -> wheel thread
std::atomic<uint64_t> g_suspKickAt{0};
std::atomic<float> g_surfRough{0.0f}, g_surfSoft{0.0f}, g_surfLoose{0.0f};   // front wheels on each surface kind, 0..1
std::atomic<float> g_suspThump{0.0f};     // last central thump 0..0.5
std::atomic<uint64_t> g_suspThumpAt{0};
std::atomic<float> g_suspRear{0.0f};      // rear vibration level 0..1
std::atomic<float> g_suspLight{1.0f};     // steering weight scale 0.6..1
std::atomic<float> g_suspTexture{0.0f};   // road texture level 0..1
std::atomic<float> g_rain{0.0f};          // the game's rain level 0..1 (script thread, once a second)
std::atomic<float> g_hillGrade{0}, g_lugWarning{0};
std::atomic<bool> g_hasClutch{false};
std::atomic<bool> g_roadCar{false};
// Force tuner (FfbTune.h): the wheel thread samples, the menu applies.
wb::tune::Tuner g_tuner;
std::mutex g_tuneLock;
std::atomic<bool> g_tuning{false};
std::atomic<bool> g_airborne{false};      // the player's car is in the air
std::atomic<uint64_t> g_alignAt{0};
std::atomic<int> g_studyPadX{-1},g_studyPadRx{-1},g_studyPadRy{-1};
std::atomic<unsigned> g_studyFace{0};
std::atomic<bool> g_studyHandbrake{false};
std::atomic<uint64_t> g_studyPadAt{0};
std::atomic<float> g_studyStick{0},g_studyRimTarget{0},g_studyForce{0},g_studyForcePre{0};
std::atomic<float> g_csTarget{0.0f};      // counter-steer: front-wheel angle along the travel (deg, right +)
std::atomic<float> g_csAmount{0.0f};      // how much the wheel pulls toward it, 0..1 (0 = to centre)
std::atomic<float> g_vibOut{0.0f};        // vibration now sent (road, rumble, ABS, engine), 0..1 of full force
std::atomic<int> g_inputProblem{0};       // wheel thread -> script: 1 throttle, 2 brake don't reach the game (toast)
std::atomic<bool> g_noSdlNotice{false};   // wheel thread -> script: the runtime has no SDL3 loaded (toast, once)

// Which compatibility runtime runs the game. Wheel Bridge needs the same two
// things from each: ViceHook, and SDL3.dll loaded by the runtime (it reads its
// pads with SDL_GetGamepads, where our virtual controller appears). Only the
// advice on where SDL3 comes from differs.
enum class Runtime { Unknown, Vodka, Larp, Revive, Kelvaroq, Victory };
Runtime g_runtime = Runtime::Unknown;
const wchar_t* runtimeName(Runtime r) {
    switch (r) {
        case Runtime::Vodka: return L"VODKA";
        case Runtime::Larp: return L"larp (or a larp fork such as larp-more-better)";
        case Runtime::Revive: return L"Project ReVIve";
        case Runtime::Kelvaroq: return L"Kelvaroq";
        case Runtime::Victory: return L"a VIctory-family runtime";
        default: return L"an unknown runtime";
    }
}
Runtime detectRuntime(const std::string& layer) {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring path = buf;
    for (auto& ch : path) ch = static_cast<wchar_t>(towlower(ch));
    std::string l = layer;
    for (auto& ch : l) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
    auto has = [&](const wchar_t* w, const char* a) { return path.find(w) != std::wstring::npos || l.find(a) != std::string::npos; };
    if (has(L"kelvaroq", "kelvaroq")) return Runtime::Kelvaroq;
    if (has(L"revive", "revive") || has(L"victoryx", "victoryx")) return Runtime::Revive;
    if (has(L"vodka", "vodka")) return Runtime::Vodka;
    if (has(L"larp", "larp")) return Runtime::Larp;
    if (has(L"victory", "victory")) return Runtime::Victory;
    return Runtime::Unknown;
}
// Where SDL3.dll comes from, for the message when it isn't loaded.
const wchar_t* sdlAdvice(Runtime r) {
    switch (r) {
        case Runtime::Vodka:
            return L"In VODKA's launcher install SDL3 under System > Runtimes and restart the game. If this line comes "
                   L"back, set Settings > Controls > PlayStation controller input to SDL.";
        case Runtime::Larp:
            return L"Put SDL3.dll beside larp.exe (or name its folder in LARP_SDL_PATH) and restart the game.";
        case Runtime::Revive:
            return L"Put SDL3.dll beside revive-runtime.exe (or name its folder in VICTORYX_SDL_PATH) and restart the game.";
        case Runtime::Kelvaroq:
            return L"Put SDL3.dll beside the Kelvaroq engine (or name its folder in KELVAROQ_SDL_PATH) and restart the game.";
        default:
            return L"Your runtime has to load SDL3.dll for its controllers (VODKA: launcher > System > Runtimes > SDL3; "
                   L"larp forks: SDL3.dll beside the program). Restart the game after adding it.";
    }
}
const char* sdlToast(Runtime r) {
    switch (r) {
        case Runtime::Vodka: return "No SDL3 in VODKA - install it under System > Runtimes";
        case Runtime::Kelvaroq: case Runtime::Revive: case Runtime::Larp: return "No SDL3 - put SDL3.dll beside the game runtime";
        default: return "No SDL3 loaded - see WheelBridge.log";
    }
}
std::atomic<int> g_nativeLookX{0};
std::atomic<int> g_nativeLookY{0};
std::atomic<uint64_t> g_nativeLookUntil{0};
std::atomic<int> g_camMode{0};             // wheel thread -> script: 0 the game's cameras, 1 cockpit, 2 head-tracked
std::atomic<bool> g_camLookBehind{false};  // the look-behind button is held
std::atomic<int> g_camPresses{0};          // change camera presses (wheel thread counts, script reads)
// Driving assists (wheel thread; the script shows their messages).
std::atomic<int> g_cruiseToggle{0}, g_limiterToggle{0};   // button presses waiting
std::atomic<bool> g_cruiseOn{false}, g_limiterOn{false}, g_creeping{false};
std::atomic<float> g_cruiseKmh{0.0f};
std::atomic<int> g_launchState{0};       // 0 off, 1 armed, 2 launching
std::atomic<uint64_t> g_blipAt{0};       // a downshift was blipped (no shift kick for it)
// Tyre force feedback (0.9): the car's own tyre values (the script reads them,
// the wheel thread and the telemetry use them).
std::atomic<bool> g_tyreLive{false};
std::atomic<float> g_tyreLock{0.0f}, g_tyreSpin{0.0f}, g_tyreMu{0.0f};
std::atomic<float> g_tyreUse[4]{}, g_tyreSlip[4]{};
// Impact kick: 0..1 strength, signed by the steering direction the nose was shoved (right +).
std::atomic<float> g_kickEvent{0.0f};
std::atomic<uint64_t> g_kickAt{0};
// Crash jolt: 0..1 strength of the last crash (any direction), and when.
std::atomic<float> g_crashJolt{0.0f};
std::atomic<uint64_t> g_crashAt{0};
// One-shot thumps for the wheel thread: 0 bump, 1 landing, 2 gear-shift kick.
std::atomic<float> g_joltEvent{0.0f};
std::atomic<int> g_joltKind{0};
std::atomic<unsigned> g_joltSeq{0};
void requestJolt(float event, int kind, bool always = false) {
    static uint64_t last = 0;
    const uint64_t now = GetTickCount64();
    if (!always && now - last < 150) return;   // one thump at a time
    last = now;
    g_joltEvent.store(event);
    g_joltKind.store(kind);
    g_joltSeq.fetch_add(1);
}
std::atomic<bool> g_dynamics{false};     // load and grip come from the game
std::atomic<bool> g_stopWorker{false};
std::atomic<bool> g_unloadAware{false};   // ViceHook tells us before an unload: pauses need not let the wheel go
// Gearbox state shared by the script, the wheel thread and the game's physics
// threads (which run the hook).
std::atomic<bool> g_manualActive{false};  // the hook acts (manual mode, installed)
std::atomic<uint32_t> g_carFnPressed{0};  // car functions pressed (bit per CarFn), script takes them
std::atomic<uint32_t> g_carFnHeld{0};     // car function buttons held down now
// A delayed edge from the previous seat must not toggle a different car.
std::atomic<uint64_t> g_driverSession{0}, g_enginePress{0}, g_engineHeld{0};
std::atomic<bool> g_engineWake{false};

// Milliseconds since `t`, a GetTickCount64 stamp written by another thread:
// it can be one tick newer than `now`, which must count as 0, not wrap.
inline uint64_t ageMs(uint64_t now, uint64_t t) { return now > t ? now - t : 0; }

void log(const std::wstring& message);
std::wstring fmt(const wchar_t* format, ...);
std::atomic<int> g_shiftReq{0};           // pending shift steps (+up / -down)
std::atomic<int> g_reverseReq{0};         // Reverse button presses (sequential: R, again N)
// Keyboard and controller bindings (wb::bind::Fn bits).
std::atomic<uint32_t> g_vKeyHeld{0}, g_vKeyLatch{0};   // keys held / pressed since the wheel thread looked
std::atomic<uint32_t> g_vPadHeld{0};                   // controller combos held
std::atomic<bool> g_padLearnWanted{false};             // the menu waits for a controller combo
std::atomic<int> g_padLearnGot{-1};                    // a learned combo (or -2 - button: one button alone)
std::atomic<int> g_toggleReq{0};          // pending manual/auto toggles
std::atomic<bool> g_clutchIn{false};
std::atomic<float> g_padThrottle{0.0f};   // driver's pedal before clutch modulation
std::atomic<float> g_driveThrottle{0.0f}; // sent to game, for gearbox identification
std::atomic<bool> g_ignitionBlock{false}; // suppress pedal auto-start, never cut a running engine

// Latency meter: how long from the throttle Wheel Bridge sends to the game
// using it (the throttle the game's gearbox update receives). A sharp press
// from rest is timed at 10% and 50%; the gearbox hook stamps when the game's
// throttle reaches the same. QueryPerformanceCounter ticks.
std::atomic<int64_t> g_latArm{0};     // when our throttle passed 10% (0 = not measuring)
std::atomic<int64_t> g_latFirst{0};   // when the game's passed 10%
std::atomic<int64_t> g_latHalf{0};    // when the game's passed 50%
inline int64_t qpcNow() { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }
inline double qpcMs(int64_t ticks) {
    static const double perMs = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart / 1000.0; }();
    return ticks / perMs;
}
// Wheel thread, after sending the throttle: arms a measurement on a sharp
// press from rest (10% to 50% within 150 ms) and logs the results.
void log(const std::wstring& message);
std::wstring fmt(const wchar_t* format, ...);
void latencyWheel(double rt, bool eligible, uint64_t session) {
    static wb::LatencyPress press;
    static uint64_t seat = 0;
    static int64_t t10 = 0, t50 = 0;
    static std::vector<double> firsts, halves;
    static int timeouts = 0;
    static bool reported = false;
    const bool usable = session && eligible && std::isfinite(rt);
    if (session != seat || !usable) {
        if (session != seat) {
            seat = session;
            reported = false;
            firsts.clear();
            halves.clear();
            timeouts = 0;
        }
        press = {};
        t10 = t50 = 0;
        if (g_latArm.load()) g_latArm.store(0);
        // The first neutral sample in a new seat counts toward its rest.
        if (!usable) return;
    }
    const int64_t now = qpcNow();
    const int64_t arm = g_latArm.load();
    if (arm) {
        if (!t50 && rt >= 0.5) {
            t50 = now;
            if (qpcMs(t50 - t10) > 150) { g_latArm.store(0); t10 = t50 = 0; return; }  // not a sharp press
        }
        const int64_t half = g_latHalf.load(), first = g_latFirst.load();
        if (t50 && half > 0 && first > 0) {
            const double h = qpcMs(half - t50), f = qpcMs(first - t10);
            g_latArm.store(0);
            t10 = t50 = 0;
            if (wb::validLatency(f, h)) {
                halves.push_back(h);
                firsts.push_back(f);
                if (!reported && halves.size() <= 3)
                    log(fmt(L"Latency: throttle to the game in %.1f ms (first response %.1f ms).", h, f));
                if (halves.size() == 10) {
                    std::sort(halves.begin(), halves.end());
                    std::sort(firsts.begin(), firsts.end());
                    log(fmt(L"Latency over %d presses: median %.1f ms (best %.1f, worst %.1f); first response median %.1f ms; %d not seen.",
                            static_cast<int>(halves.size()), (halves[4] + halves[5]) / 2, halves.front(), halves.back(),
                            (firsts[4] + firsts[5]) / 2, timeouts));
                    halves.clear();
                    firsts.clear();
                    timeouts = 0;
                    reported = true;
                }
            }
        } else if (qpcMs(now - arm) > 500) {
            if (t50) ++timeouts;   // a sharp press the game's throttle never followed (clutch, neutral, limiter...)
            g_latArm.store(0);
            t10 = t50 = 0;
        }
        return;
    }
    if (press.crossedTen(qpcMs(now), rt)) {
        // An old gearbox callback cannot stamp a later press: each
        // empty slot carries this press's own negative arm timestamp.
        g_latFirst.store(-now);
        g_latHalf.store(-now);
        t10 = now;
        t50 = rt >= 0.5 ? now : 0;
        g_latArm.store(now);
    }
}

// Hook: the game's throttle for the player's car. 8-bit triggers round a
// little down, hence 9% and 48%.
inline void latencyGame(float gameThrottle) {
    const auto arm = g_latArm.load(std::memory_order_acquire);
    if (!arm) return;
    if (gameThrottle >= 0.09f && g_latFirst.load(std::memory_order_relaxed) == -arm) {
        int64_t none = -arm;
        g_latFirst.compare_exchange_strong(none, qpcNow());
    }
    if (gameThrottle >= 0.48f && g_latHalf.load(std::memory_order_relaxed) == -arm) {
        int64_t none = -arm;
        g_latHalf.compare_exchange_strong(none, qpcNow());
    }
}
std::atomic<float> g_padBrake{0.0f};      // brake we send, 0..1
std::atomic<bool> g_neutral{false};       // manual gearbox in neutral
std::atomic<float> g_rollGrade{0};        // the slope under the car (+ = nose up), for hill starts (script thread)
std::atomic<float> g_forwardMs{0};        // the car's speed along its own length, + = forward (script thread)
std::atomic<uint64_t> g_forwardAt{0};
std::atomic<bool> g_brakeReverses{false};
std::atomic<bool> g_stalled{false};        // engine stalled (drive cut until restarted)
std::atomic<int> g_heldGearNo{-2};         // held gear: 0 R, -1 N, 1.. forward, -2 unknown
std::atomic<int> g_forwardGears{6};        // the car's forward gears (manual gearbox)
std::atomic<uint8_t*> g_playerGbPub{nullptr};  // the player's gearbox, once found
std::atomic<bool> g_nitroHeld{false};
std::atomic<float> g_nitroLevel{1.0f};
std::atomic<bool> g_nitroFiring{false};   // nitro is pushing the car right now (seen in its acceleration)    // nitro bar 0..1, from the car's physics (see wb::NitroModel)
std::atomic<bool> g_firstPerson{false};
// Telemetry (written by the wheel thread and the script, read by the overlay).
std::atomic<float> g_steerNorm{0.0f};     // wheel position, -1 full left .. 1 full right
std::atomic<float> g_ffbPull{0.0f};       // centering pull now, 0..1 of full force
std::atomic<uint64_t> g_pullAt{0};
std::atomic<bool> g_ffbClip{false};       // the pull is at its cap (wheel past the full-force angle)
std::atomic<float> g_gLat{0.0f}, g_gLong{0.0f};  // felt g: right +, braking +
std::atomic<bool> g_hurt{false};          // player health below the "hurt" line (game rumbles a heartbeat)
std::atomic<uint64_t> g_impactAt{0};      // last hard hit or bump (game rumble is real then)   // the game's first-person vehicle camera is rendering
std::atomic<float> g_engineRadS{0.0f};    // player's engine speed (rad/s), from the gearbox update
std::atomic<float> g_topRadS{0.0f};       // its top engine speed (redline, rad/s)
std::atomic<uint64_t> g_revsAt{0};        // when they were last updated     // the bridge pad's left stick (horn / nitro) is pressed
std::atomic<bool> g_menuOpenNow{false};   // the menu is open: wheel buttons don't shift
std::atomic<bool> g_menuUiNow{false};     // the menu or its setup guide is on screen (the pad drives it)
std::atomic<uint16_t> g_padVid{0};        // the watched gamepad's vendor (Sony or Xbox-style buttons)
// Menu keys from the gamepad, for the script thread (key, held repeat).
std::mutex g_padKeyLock;
std::vector<std::pair<int, bool>> g_padKeys;
std::atomic<uint64_t> g_ignoreButtons{0}; // buttons ignored until released (just assigned)
// Gearbox diagnostics (logged once a second in manual mode).
std::atomic<int> g_dgEngaged{-1}, g_dgWanted{-1}, g_dgDriveIn{-1}, g_dgDriveOut{-1}, g_dgHeld{-1};
std::atomic<uint64_t> g_dgBefore{0}, g_dgAfter{0};
std::atomic<long> g_clutchRaw{0};
// The menu reads one coherent device report, independently of the virtual
// gamepad. Never use preview values as driving inputs.
struct SetupSample {
    wb::PedalAxes raw{};
    int steering = -1, axes[3]{};
    float wheel = 0, pressure[3]{};
    wchar_t profile[32]{};
    uint64_t at = 0;
    unsigned session = 0;
    bool neutral = false;
};
static_assert(kAxisIdCount == wb::PedalAxes{}.size());
std::mutex g_sampleLock;
SetupSample g_sample;
std::atomic<bool> g_calibrating{false};
std::atomic<bool> g_reloadPedals{false};
unsigned g_inputSession = 0;   // wheel thread only
std::atomic<uint64_t> g_pedalsAt{0}; // a lost pedal device is not a clutch release

SetupSample setupSample() {
    std::lock_guard<std::mutex> lock(g_sampleLock);
    if (ageMs(GetTickCount64(), g_sample.at) > 250) return {};
    return g_sample;
}

void invalidateSample() {
    ++g_inputSession;
    g_pedalsAt.store(0);
    std::lock_guard<std::mutex> lock(g_sampleLock);
    g_sample = {};
}
std::atomic<float> g_clutchPct{0.0f};
std::atomic<uint64_t> g_buttonsDown{0};   // wheel buttons 0..63
// Extra devices next to the wheel: shifters and handbrakes, up to three.
// Device k's buttons are numbered 64 + 64*k .. (the first keeps 64..127, as before).
constexpr int kExtraMax = 3;
// The wheel's own D-pad counts as one more device: 256 up, 257 down, 258 left, 259 right.
constexpr int kHatBank = kExtraMax, kButtonBanks = kExtraMax + 1;
constexpr int kHatFirst = 64 + 64 * kHatBank;
constexpr int kButtonLimit = kHatFirst + 4;
inline int extraSlot(int button) { return button >= 64 && button < kButtonLimit ? (button - 64) / 64 : -1; }
inline const char* hatName(int button) {   // nullptr: not the D-pad
    static const char* const names[] = {"D-pad up", "D-pad down", "D-pad left", "D-pad right"};
    return button >= kHatFirst && button < kButtonLimit ? names[button - kHatFirst] : nullptr;
}
std::atomic<uint64_t> g_extraDown[kButtonBanks]{};   // each extra device's buttons 0..63
std::atomic<uint64_t> g_ignoreExtra[kButtonBanks]{}; // their buttons ignored until released (just assigned)
std::atomic<int> g_hGear{-2};             // H-pattern: -2 not in use, -1 neutral, 0 reverse, 1..7 gear
std::atomic<bool> g_clutchToShift{false}; // H-pattern needs the clutch (copied from the settings)
std::atomic<uint64_t> g_grindAt{0};       // a gear was forced in without the clutch
// Script thread owns the run and handling samples. Worker reads only scalar snapshots.
wb::drift::Meter g_sessionDrift;
wb::drift::Motion g_motion;
double g_tandemDistance=0;
std::atomic<float> g_carKg{0}, g_slideRisk{0};
std::atomic<uint64_t> g_handbrakeAt{0};
double clutchTransfer(double raw,const GearConfig& gear) {
    return gear.clutchLoad>0 ?
        wb::drift::coupling(raw,g_carKg.load(),gear.clutchLoad/100.) : raw;
}
// Drift meter: slide angle, current combo (points, multiplier), best, and how the last one ended.
std::atomic<float> g_driftAngle{0.0f}, g_driftCombo{0.0f}, g_driftBest{0.0f}, g_driftLast{0.0f};
std::atomic<int> g_driftMult{1}, g_driftEnd{0};   // end: 1 banked, 2 crashed, 3 interrupted
std::atomic<float> g_sideslip{0.0f};               // signed body sideslip (deg, + right), while moving
std::atomic<bool> g_sideslipValid{false};
// The last slide, for the analysis view (script thread only).
struct SlideSummary { double entry=0, exit=0, peak=0, lo=0, hi=0, held=0, points=0; int links=0; wb::drift::Outcome outcome{}; uint64_t at=0; bool record=false; };
SlideSummary g_lastSlide;
std::atomic<uint64_t> g_driftEndAt{0};
std::atomic<bool> g_hudBlocked{false};    // a loading screen, a fade to black or a character switch
std::atomic<bool> g_phoneUp{false};       // the player has the phone out (a call, a message)
std::atomic<int> g_shAxisDev{0};          // Button test: the extra device whose axis moved last
std::atomic<int> g_shAxisMoved{-1};       // Button test: the shifter axis that moved last
std::atomic<int> g_shAxisPct{0};
std::atomic<uint64_t> g_shAxisAt{0};
std::atomic<int> g_gearShown{-2};         // -2 none, 0 reverse, 1.. forward, -1 neutral
std::atomic<uint64_t> g_refusedAt{0};     // last refused downshift (GetTickCount64)
ShowNotification g_uiNotify = nullptr;    // ViceHook's notification, set by loadUi
std::atomic<bool> g_wheelConnected{false};
std::atomic<uint64_t> g_connectionChangedAt{0};
std::atomic<int> g_lastButton{-1};
std::atomic<uint64_t> g_lastButtonAt{0};
wchar_t g_wheelName[64] = L"Wheel";
wchar_t g_wheelBrand[32] = L"MOZA";        // the connected wheel's profile (brand)
std::atomic<int> g_wheelBrandVersion{0};
std::mutex g_deviceNamesLock;
HANDLE g_workerThread{};

// Owned by the wheel thread only.
Sdl g_sdl;
SDLJoystickID g_padId{};
SDLJoystick* g_pad{};
IDirectInput8W* g_di{};
IDirectInputDevice8W* g_wheel{};
IDirectInputDevice8W* g_pedals{};
IDirectInputDevice8W* g_extra[kExtraMax]{};  // shifters / handbrakes next to the wheel
GUID g_extraGuid[kExtraMax]{};
std::atomic<bool> g_extraHandbrake[kExtraMax]{};
bool g_extraNeedsRest[kExtraMax]{};
int g_extraCount = 0;
IDirectInputDevice8W* g_gamepadDev{};    // a gamepad (DualSense, Xbox...), watched only to pause the wheel
std::atomic<bool> g_wheelPaused{false};  // the gamepad is in use: the wheel lets go
std::atomic<int> g_pauseNotice{0};       // 1 paused, 2 resumed: shown by the script thread
wchar_t g_extraName[kExtraMax][128]{};
// Button test device panel: every device's raw axes and buttons (wheel thread).
constexpr int kDevPanels = 2 + kExtraMax;          // wheel, separate pedals, extras
std::atomic<int> g_devAxis[kDevPanels][8]{};
std::atomic<uint64_t> g_pedalButtons{0};
std::atomic<uint32_t> g_devPresent{0};
wchar_t g_pedalsName[128] = L"Pedals";
std::atomic<uint16_t> g_wheelVid{0};      // the wheel in use (RPM LEDs: MOZA only)

// Copy names under the lock; hot-plug must not change a string mid-draw.
std::wstring deviceName(const wchar_t* name) {
    std::lock_guard<std::mutex> lock(g_deviceNamesLock);
    return name;
}

template <size_t N> void setDeviceName(wchar_t (&name)[N], const wchar_t* value) {
    std::lock_guard<std::mutex> lock(g_deviceNamesLock);
    wcsncpy_s(name, value, _TRUNCATE);
}
HANDLE g_inputEvent{};
HWND g_ownWindow{};
bool g_padNeutral = false;
bool g_exclusive = false;
struct PedalState { long rest = -1, full = -1; bool ready = false; };
PedalState g_throttle, g_brake, g_clutchPedal;
IDirectInputEffect* g_spring{};      // fallback when constant force is unsupported
IDirectInputEffect* g_constant{};    // self-centering, updated from the wheel angle
long g_constantSent = 0;
uint64_t g_constantSentAt = 0;
bool g_centeringDisabled = false;    // the runaway guard tripped
IDirectInputEffect* g_damper{};
IDirectInputEffect* g_vibration{};
IDirectInputEffect* g_engine{};      // engine hum
IDirectInputEffect* g_jolt{};        // bumps, landings, shift kicks (one-shot)
bool g_ffbRunning = false;
bool g_ffbAvailable = false;
const wchar_t* g_gentleProfile{};  // a strong base whose low first strength is not yet settled (beginGently)
bool g_smoothG920 = false;         // selected on wheel open, wheel thread only

// ---------------------------------------------------------------------------
// Logging: UTF-8, capped at ~1 MB. Both threads log, so it is serialized.
std::mutex g_logLock;

void log(const std::wstring& message) {
    if (g_logPath.empty()) return;
    std::lock_guard<std::mutex> lock(g_logLock);
    HANDLE f = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME t; GetLocalTime(&t);
    wchar_t stamp[32];
    swprintf_s(stamp, L"%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    const std::wstring line = stamp + message + L"\r\n";
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()), nullptr, 0, nullptr, nullptr);
    if (bytes > 0) {
        std::string utf8(static_cast<size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()), utf8.data(), bytes, nullptr, nullptr);
        DWORD written{};
        WriteFile(f, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
    CloseHandle(f);
}

std::wstring fmt(const wchar_t* format, ...) {
    wchar_t buffer[1024];
    va_list args;
    va_start(args, format);
    _vsnwprintf_s(buffer, _TRUNCATE, format, args);
    va_end(args);
    return buffer;
}

std::wstring widen(const char* s) {
    if (!s) return L"(null)";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring w(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

std::wstring trim(const std::wstring& s) {
    const size_t a = s.find_first_not_of(L" \t");
    if (a == std::wstring::npos) return L"";
    const size_t b = s.find_last_not_of(L" \t");
    return s.substr(a, b - a + 1);
}

std::wstring hresult(HRESULT hr) { return fmt(L"0x%08lX", static_cast<unsigned long>(hr)); }

bool g_migratedIni = false;   // MozaWheelBridge.ini was renamed to WheelBridge.ini at this start
std::wstring iniFile() { return g_dir + L"WheelBridge.ini"; }

// Every ini write goes through here, and a value the file already holds is
// not written again. Windows rewrites the whole file for each key written,
// so the in-game menu's auto-save (~150 keys) took up to a second with some
// disk/antivirus setups and froze the game while it ran (issue #6: "the menu
// is slow"). What the file holds is read once per section, then kept up to
// date by our own writes; loading the settings starts over.
std::mutex g_iniCacheLock;
std::map<std::wstring, std::map<std::wstring, std::wstring>> g_iniCache;   // lower-case section -> key -> value

std::wstring iniLower(const wchar_t* s) {
    std::wstring r = s ? s : L"";
    for (wchar_t& c : r) c = static_cast<wchar_t>(towlower(c));
    return r;
}

std::wstring iniTrim(const std::wstring& s) {
    const size_t a = s.find_first_not_of(L" \t");
    if (a == std::wstring::npos) return L"";
    return s.substr(a, s.find_last_not_of(L" \t") - a + 1);
}

void forgetIniCache() {
    std::lock_guard<std::mutex> lock(g_iniCacheLock);
    g_iniCache.clear();
}

BOOL iniWrite(const wchar_t* section, const wchar_t* key, const wchar_t* value, const wchar_t* file) {
    if (!section || !key || !file || _wcsicmp(file, iniFile().c_str()) != 0)
        return WritePrivateProfileStringW(section, key, value, file);
    std::lock_guard<std::mutex> lock(g_iniCacheLock);
    const std::wstring sec = iniLower(section), k = iniLower(key);
    auto found = g_iniCache.find(sec);
    if (found == g_iniCache.end()) {
        std::map<std::wstring, std::wstring> keys;
        std::vector<wchar_t> buf(16384);
        for (;;) {
            const DWORD n = GetPrivateProfileSectionW(section, buf.data(), static_cast<DWORD>(buf.size()), file);
            if (n < buf.size() - 2 || buf.size() >= (1u << 22)) break;
            buf.assign(buf.size() * 4, L'\0');
        }
        for (const wchar_t* line = buf.data(); *line; line += wcslen(line) + 1) {
            const std::wstring l = line;
            const size_t eq = l.find(L'=');
            if (eq == std::wstring::npos) continue;
            const std::wstring name = iniLower(iniTrim(l.substr(0, eq)).c_str());
            if (!keys.count(name)) keys[name] = iniTrim(l.substr(eq + 1));   // the first one is the one read
        }
        found = g_iniCache.emplace(sec, std::move(keys)).first;
    }
    auto& keys = found->second;
    auto have = keys.find(k);
    if (value && have != keys.end() && have->second == iniTrim(value)) return TRUE;
    if (!value && have == keys.end()) return TRUE;
    const BOOL ok = WritePrivateProfileStringW(section, key, value, file);
    if (!ok) g_iniCache.erase(found);   // unsure what the file holds now: read it again next time
    else if (value) keys[k] = iniTrim(value);
    else keys.erase(k);
    return ok;
}

void initPaths() {
    // ViceHook loads plugins from %TEMP% copies but reports the mods-folder
    // path, so the ini and log stay beside the installed plugin.
    std::wstring path(32768, L'\0');
    const DWORD n = GetModuleFileNameW(g_module, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) return;
    path.resize(n);
    const size_t slash = path.find_last_of(L"\\/");
    g_dir = (slash == std::wstring::npos) ? L"" : path.substr(0, slash + 1);
    g_logPath = g_dir + L"WheelBridge.log";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &info) &&
        (info.nFileSizeHigh > 0 || info.nFileSizeLow > 1024u * 1024u)) {
        MoveFileExW(g_logPath.c_str(), (g_dir + L"WheelBridge.old.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    // Settings from before the rename (MozaWheelBridge.ini) move over once.
    if (GetFileAttributesW(iniFile().c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW((g_dir + L"MozaWheelBridge.ini").c_str()) != INVALID_FILE_ATTRIBUTES &&
        MoveFileW((g_dir + L"MozaWheelBridge.ini").c_str(), iniFile().c_str()))
        g_migratedIni = true;
}

// ---------------------------------------------------------------------------
// Ini parsing.
extern thread_local bool g_iniDefaults;
std::wstring iniString(const wchar_t* section, const wchar_t* key, const wchar_t* fallback) {
    if (g_iniDefaults) return trim(fallback);
    const std::wstring ini = iniFile();
    wchar_t buffer[512]{};
    GetPrivateProfileStringW(section, key, fallback, buffer, static_cast<DWORD>(std::size(buffer)), ini.c_str());
    std::wstring value = buffer;
    const size_t comment = value.find_first_of(L";#");
    if (comment != std::wstring::npos) value.resize(comment);
    return trim(value);
}

long iniLong(const wchar_t* section, const wchar_t* key, long fallback) {
    const std::wstring s = iniString(section, key, L"");
    if (s.empty()) return fallback;
    wchar_t* end{};
    const long v = std::wcstol(s.c_str(), &end, 0);
    return (end && *end == L'\0') ? v : fallback;
}

const wchar_t* const kTelePartKey[wb::layout::kTeleParts] = {L"Inputs", L"GMeter", L"Drift", L"Tyres", L"Graph", L"Radar"};
double iniDouble(const wchar_t* section, const wchar_t* key, double fallback) {
    const std::wstring s = iniString(section, key, L"");
    if (s.empty()) return fallback;
    wchar_t* end{};
    const double v = std::wcstod(s.c_str(), &end);
    return (end && *end == L'\0') ? v : fallback;
}

bool iniBool(const wchar_t* section, const wchar_t* key, bool fallback) {
    return iniLong(section, key, fallback ? 1 : 0) != 0;
}

AxisId iniAxis(const wchar_t* section, const wchar_t* key, AxisId fallback) {
    const std::wstring s = iniString(section, key, L"");
    for (int i = 0; i < kAxisIdCount; ++i)
        if (_wcsicmp(s.c_str(), kAxisNames[i]) == 0) return static_cast<AxisId>(i);
    if (!s.empty()) log(fmt(L"Config: unknown axis '%ls' for %ls/%ls; using %ls.", s.c_str(), section, key, kAxisNames[fallback]));
    return fallback;
}

std::vector<std::wstring> splitList(const std::wstring& s) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= s.size()) {
        const size_t comma = s.find(L',', start);
        const std::wstring item = lower(trim(s.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start)));
        if (!item.empty()) out.push_back(item);
        if (comma == std::wstring::npos) break;
        start = comma + 1;
    }
    return out;
}

DeviceMatch readMatch(const wchar_t* section, const wchar_t* defaultName, const wchar_t* defaultExclude) {
    DeviceMatch m;
    m.nameContains = lower(iniString(section, L"NameContains", defaultName));
    m.excludeNames = splitList(iniString(section, L"ExcludeNames", defaultExclude));
    m.vendorId = static_cast<uint16_t>(iniLong(section, L"VendorId", 0));
    m.productId = static_cast<uint16_t>(iniLong(section, L"ProductId", 0));
    return m;
}

wb::PedalConfig readPedal(const wchar_t* section) {
    wb::PedalConfig p;
    p.rest = iniLong(section, L"Rest", -1);
    p.full = iniLong(section, L"Full", -1);
    p.deadzone = std::clamp(iniDouble(section, L"Deadzone", 3.0) / 100.0, 0.0, 0.5);
    if ((p.rest < 0) != (p.full < 0)) {
        log(fmt(L"Config: [%ls] needs both Rest and Full, or neither. Using auto calibration.", section));
        p.rest = p.full = -1;
    }
    return p;
}

double pct(const wchar_t* section, const wchar_t* key, double fallback) {
    return std::clamp(iniDouble(section, key, fallback), 0.0, 100.0);
}

// Reads the settings into `c`. With g_iniDefaults set, every key reads as
// missing: `c` gets the built-in defaults (for the menu's "reset to default").
thread_local bool g_iniDefaults = false;
void loadConfig(Config& c = g_cfg) {
    forgetIniCache();   // the file may have been edited by hand
    const std::wstring ini = iniFile();
    if (!g_iniDefaults && GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES)
        log(L"WheelBridge.ini not found; using built-in defaults.");

    c.wheel = readMatch(L"Wheel", L"", L"hgp,sgp,hbp,shifter,handbrake,pedal");
    c.separatePedals = iniBool(L"Pedals", L"SeparateDevice", false);
    c.pauseForController = iniBool(L"Wheel", L"PauseForController", true);
    c.padButtonsOnly = iniBool(L"Wheel", L"ControllerButtonsOnly", true);
    c.switchMessages = iniBool(L"Wheel", L"SwitchMessages", false);
    c.drivingTips = iniBool(L"Cabin", L"DrivingTips", false);
    c.pedals = readMatch(L"Pedals", L"pedal", L"hgp,sgp,hbp,shifter,handbrake");
    c.shifter = readMatch(L"Shifter", L"", L"");
    c.extraNames = splitList(iniString(L"Shifter", L"AlsoNames", L"conspit"));
    c.shifterHbAxis = std::clamp(std::round(iniDouble(L"Shifter", L"HandbrakeAxis", 0.0)), 0.0, 8.0);
    c.shifterHbDevice = std::clamp(std::round(iniDouble(L"Shifter", L"HandbrakeDevice", 0.0)), 0.0, 3.0);
    c.shifterHbAt = std::clamp(iniDouble(L"Shifter", L"HandbrakeAt", 30.0), 5.0, 90.0);
    c.shifterHbAnalog = iniBool(L"Shifter", L"AnalogHandbrake", true);
    c.shifterClutch = iniBool(L"Shifter", L"ClutchToShift", false);
    c.steeringAxis = iniAxis(L"Steering", L"Axis", kX);
    c.throttleAxis = iniAxis(L"Throttle", L"Axis", kZ);
    c.brakeAxis = iniAxis(L"Brake", L"Axis", kRz);
    c.steering.gain = std::clamp(iniDouble(L"Steering", L"Gain", 1.0), 0.1, 10.0);
    c.steering.innerDeadzone = std::clamp(iniDouble(L"Steering", L"InnerDeadzone", 0.0) / 100.0, 0.0, 0.5);
    c.steering.deadzoneComp = std::clamp(iniDouble(L"Steering", L"GameDeadzoneCompensation", 0.0) / 100.0, 0.0, 0.5);
    c.steering.centerSoftness = std::clamp(iniDouble(L"Steering", L"CenterSoftness", 0.0) / 100.0, 0.0, 0.8);
    c.steering.invert = iniBool(L"Steering", L"Invert", false);
    c.steering.speedBoost = std::clamp(iniDouble(L"Steering", L"SpeedBoost", 150.0) / 100.0, 0.0, 3.0);
    c.steering.boostFullKmh = std::clamp(iniDouble(L"Steering", L"BoostFullSpeedKmh", 80.0), 20.0, 250.0);
    c.throttle = readPedal(L"Throttle");
    c.brake = readPedal(L"Brake");
    for (int i = 0; i < kPadButtonCount; ++i) {
        const long v = iniLong(L"Buttons", kPadButtonNames[i], -1);
        c.buttonSource[i] = (v >= 0 && v < kButtonLimit) ? static_cast<int>(v) : -1;
    }
    for (int& b : c.carButton) b = -1;  // set from the button layout
    c.swapIndicators = iniBool(L"CarFunctions", L"SwapIndicators", false);
    c.engineKeyOnly = iniBool(L"CarFunctions", L"EngineButtonOnly", true);
    c.onlyWhenDriving = iniBool(L"Driving", L"OnlyWhenDriving", true);
    c.povDpad = iniBool(L"Buttons", L"WheelDpad", false);
    c.ffb.enabled = iniBool(L"ForceFeedback", L"Enabled", true);
    c.ffb.smoothG920 = iniBool(L"ForceFeedback", L"G920SmoothFFB", true);
    c.ffb.strength = pct(L"ForceFeedback", L"Strength", 80);
    c.ffb.centering = pct(L"ForceFeedback", L"Centering", 50);
    c.ffb.style = std::clamp(iniDouble(L"ForceFeedback", L"CenteringStyle", 0.0), 0.0, 2.0);
    c.ffb.caster = pct(L"ForceFeedback", L"RollingReturn", 55);
    c.ffb.standstill = pct(L"ForceFeedback", L"CenteringAtStandstill", 30);
    c.ffb.fullSpeedKmh = std::clamp(iniDouble(L"ForceFeedback", L"FullCenteringSpeedKmh", 60), 1.0, 400.0);
    c.ffb.fullForceAngle = std::clamp(iniDouble(L"ForceFeedback", L"FullForceAngle", 120), 5.0, 450.0);
    c.ffb.damper = pct(L"ForceFeedback", L"Damper", 50);
    c.ffb.rumble = pct(L"ForceFeedback", L"Rumble", 60);
    c.ffb.muteHurt = iniBool(L"ForceFeedback", L"MuteRumbleWhenHurt", true);
    c.ffb.hurtBelow = std::clamp(iniDouble(L"ForceFeedback", L"HurtBelow", 50.0), 5.0, 100.0);
    c.ffb.invert = iniBool(L"ForceFeedback", L"Invert", false);
    c.ffb.cornering = pct(L"ForceFeedback", L"CorneringWeight", 50);
    c.ffb.gripLoss = pct(L"ForceFeedback", L"GripLoss", 70);
    c.ffb.contactDetail=pct(L"ForceFeedback",L"ContactDetail",50);
    c.ffb.rackFriction = pct(L"Simulation", L"RackFriction", 0);
    c.ffb.wetRoads = pct(L"Simulation", L"WetRoads", 50);
    c.ffb.kerbKicks = pct(L"Simulation", L"KerbKicks", 50);
    c.ffb.surfaceFeel = pct(L"Simulation", L"SurfaceFeel", 50);
    c.ffb.frontThump = pct(L"Simulation", L"FrontThump", 50);
    c.ffb.rearVibration = pct(L"Simulation", L"RearVibration", 40);
    c.ffb.extensionLight = pct(L"Simulation", L"ExtensionLight", 50);
    c.ffb.suspTexture = pct(L"Simulation", L"SuspensionTexture", 40);
    c.cabinWheel = iniBool(L"Cabin", L"SteeringWheel1to1", true);
    c.cabinStick = iniBool(L"Cabin", L"GearStick", true);
    c.ffb.rackInertia = pct(L"Simulation", L"RackInertia", 0);
    c.ffb.tyreScrub = pct(L"Simulation", L"TyreScrub", 0);
    c.ffb.weightTransfer = pct(L"Simulation", L"WeightTransfer", 0);
    c.gear.engineBraking = pct(L"Simulation", L"EngineBraking", 0);
    c.gear.clutchInertia = pct(L"Simulation", L"ClutchInertia", 0);
    if (!std::isfinite(c.ffb.contactDetail)) c.ffb.contactDetail=0;
    c.ffb.roadTexture = pct(L"ForceFeedback", L"RoadTexture", 60);
    c.ffb.stiffness = std::clamp(iniDouble(L"ForceFeedback", L"Stiffness", 40), 5.0, 100.0);
    c.ffb.gripLimit = std::clamp(iniDouble(L"ForceFeedback", L"GripLimitG", 1.2), 0.5, 2.0);
    c.ffb.gripDrop = pct(L"ForceFeedback", L"GripDropOff", 25);
    c.ffb.engineVib = pct(L"ForceFeedback", L"EngineVibration", 0);
    c.ffb.cylinders = std::clamp(std::round(iniDouble(L"ForceFeedback", L"EngineCylinders", 4.0)), 1.0, 12.0);
    c.ffb.jolts = pct(L"ForceFeedback", L"BumpsAndLandings", 60);
    c.ffb.shiftKick = pct(L"ForceFeedback", L"ShiftKick", 30);
    c.ffb.airLight = iniBool(L"ForceFeedback", L"LightWhenAirborne", true);
    c.ffb.selfSteer = pct(L"ForceFeedback", L"CounterSteer", 35);
    c.ffb.frontLock = std::clamp(iniDouble(L"ForceFeedback", L"FrontWheelLock", 40.0), 20.0, 70.0);
    c.ffb.impactKick = pct(L"ForceFeedback", L"ImpactKick", 50);
    c.ffb.crashJolt = pct(L"ForceFeedback", L"CrashJolt", 60);
    c.ffb.absPulse = pct(L"ForceFeedback", L"AbsPulse", 30);
    c.ffb.standstillWeight = pct(L"ForceFeedback", L"StandstillWeight", 30);
    c.ffb.tyreData = iniBool(L"ForceFeedback", L"TyreData", true);
    c.ffb.tyreLimitLight = pct(L"ForceFeedback", L"TyreLimitLight", 50);
    c.ffb.wheelspinRumble = pct(L"ForceFeedback", L"WheelspinRumble", 10);
    c.ffb.softClip = pct(L"ForceFeedback", L"SoftClip", 80);
    c.ffb.forceLevel = std::clamp(iniDouble(L"ForceFeedback", L"ForceLevel", 100), 40.0, 160.0);
    c.ffb.minForce = std::clamp(iniDouble(L"ForceFeedback", L"MinimumForce", 0), 0.0, 20.0);
    c.ffb.wheelType = std::clamp(std::round(iniDouble(L"ForceFeedback", L"WheelType", 0)), 0.0, 3.0);
    c.ffb.endstop = pct(L"ForceFeedback", L"Endstop", 60);
    c.wheelRotation = std::clamp(iniDouble(L"Steering", L"WheelRotation", 900), 90.0, 2700.0);
    c.logRawAxes = iniBool(L"Debug", L"LogRawAxes", false);
    c.cabinVolume = pct(L"Cabin", L"Volume", 0);
    c.soundShift = iniBool(L"Cabin", L"ShiftBeep", false);
    c.soundGrind = iniBool(L"Cabin", L"GearGrind", true);
    c.soundTick = iniBool(L"Cabin", L"Indicators", true);
    c.gameNotices = iniBool(L"Cabin", L"GameNotices", false);
    c.gearboxLog = iniBool(L"Debug", L"GearboxLog", false);
    c.wheelResearch = WB_RESEARCH && iniBool(L"Debug", L"WheelResearch", false);
    c.nitroScan = WB_RESEARCH && iniBool(L"Debug", L"NitroScan", false);
    c.feelLog = iniBool(L"Debug", L"FeelLog", false);
    c.feelPreset = std::clamp(std::round(iniDouble(L"Feel", L"Preset", 0.0)), 0.0, kPresetCount - 1.0);
    c.menuTheme = std::clamp(std::round(iniDouble(L"Menu", L"Theme", 0.0)), 0.0, 1.0);
    c.hud.enabled = iniBool(L"HUD", L"Enabled", false);
    c.hud.mph = iniBool(L"HUD", L"Mph", false);
    c.hud.size = std::clamp(iniDouble(L"HUD", L"Size", 24.0), 10.0, 70.0);
    c.hud.x = std::clamp(iniDouble(L"HUD", L"X", 79.0), 0.0, 100.0);
    c.hud.y = std::clamp(iniDouble(L"HUD", L"Y", 84.0), 0.0, 100.0);
    c.hud.shiftAt = std::clamp(iniDouble(L"HUD", L"ShiftLightAt", 92.0), 50.0, 100.0);
    c.hud.preview = iniBool(L"HUD", L"LivePreview", true);
    c.hud.autoDim = iniBool(L"HUD", L"AutoDim", false);
    c.hud.darkLevel = std::clamp(iniDouble(L"HUD",L"DarkLevel",65),40.,100.);
    c.hud.opacity = std::clamp(iniDouble(L"HUD", L"Opacity", 100.0), 10.0, 100.0);
    c.hud.portraitOpacity = std::clamp(iniDouble(L"HUD", L"PortraitOpacity", 60.0), 0.0, 100.0);
    c.hud.skin = iniString(L"HUD", L"Skin", L"racing");
    c.hud.logRevs = iniBool(L"Debug", L"HudLog", false);
    c.leds.enabled = iniBool(L"RpmLeds", L"Enabled", true);
    c.leds.from = std::clamp(iniDouble(L"RpmLeds", L"StartAt", 70.0), 0.0, 99.0);
    c.leds.full = std::clamp(iniDouble(L"RpmLeds", L"FullAt", 94.0), 1.0, 100.0);
    c.leds.flash = iniBool(L"RpmLeds", L"Flash", true);
    c.leds.protocol = std::clamp(iniDouble(L"RpmLeds", L"Protocol", 0.0), 0.0, 2.0);
    c.leds.logitech = iniBool(L"RpmLeds", L"Logitech", false);
    c.tele.enabled = iniBool(L"Telemetry", L"Enabled", true);
    c.tele.inputs = iniBool(L"Telemetry", L"Inputs", false);
    c.tele.gmeter = iniBool(L"Telemetry", L"GMeter", false);
    c.tele.graph = iniBool(L"Telemetry", L"Graph", false);
    c.tele.drift = iniBool(L"Telemetry", L"Drift", true);
    c.tele.tyres = iniBool(L"Telemetry", L"Tyres", false);
    c.tele.radar = iniBool(L"Telemetry", L"Radar", true);
    c.tele.driftStyle = std::clamp(std::round(iniDouble(L"Telemetry", L"DriftStyle", 0.0)), 0.0, 1.0);
    c.tele.size = std::clamp(iniDouble(L"Telemetry", L"Size", 16.0), 6.0, 40.0);
    c.tele.x = std::clamp(iniDouble(L"Telemetry", L"X", 1.5), 0.0, 100.0);
    c.tele.y = std::clamp(iniDouble(L"Telemetry", L"Y", 58.0), 0.0, 100.0);
    c.tele.opacity = std::clamp(iniDouble(L"Telemetry", L"Opacity", 85.0), 10.0, 100.0);
    for (int f = 0; f < wb::bind::kCount; ++f) {
        const long k = iniLong(L"Keyboard", kBindKey[f], 0), pd = iniLong(L"Controller", kBindKey[f], -1);
        c.binds.key[f] = (k > 0 && k < 256 && !wb::bind::menuOnlyKey(static_cast<unsigned>(k)) && !wb::bind::notAKey(static_cast<unsigned>(k))) ? static_cast<int>(k) : 0;
        c.binds.pad[f] = wb::bind::valid(static_cast<int>(pd)) ? static_cast<int>(pd) : -1;
    }
    for (int k = 0; k < wb::layout::kTeleParts; ++k) {
        const std::wstring n = kTelePartKey[k];
        const double px = iniDouble(L"Telemetry", (n + L"X").c_str(), -1.0);
        if (px < 0) continue;
        c.tele.part[k] = {std::clamp(px, 0.0, 100.0), std::clamp(iniDouble(L"Telemetry", (n + L"Y").c_str(), c.tele.y), 0.0, 100.0),
                          std::clamp(iniDouble(L"Telemetry", (n + L"Size").c_str(), c.tele.size), 6.0, 40.0)};
    }
    c.cam.enabled = iniBool(L"Camera", L"Enabled", true);
    c.cam.gameViews = std::clamp(iniDouble(L"Camera", L"GameViews", 3.0), 1.0, 6.0);
    c.cam.fov = std::clamp(iniDouble(L"Camera", L"Fov", 55.0), 30.0, 110.0);
    c.cam.seatForward = std::clamp(iniDouble(L"Camera", L"SeatForward", 0.0), -60.0, 60.0);
    c.cam.seatHeight = std::clamp(iniDouble(L"Camera", L"SeatHeight", 0.0), -40.0, 40.0);
    c.cam.seatSide = std::clamp(iniDouble(L"Camera", L"SeatSide", 0.0), -40.0, 40.0);
    c.cam.lookDown = std::clamp(iniDouble(L"Camera", L"LookDown", 0.0), -20.0, 20.0);
    c.cam.driftLook = std::clamp(iniDouble(L"Camera", L"DriftLook", 80.0), 0.0, 100.0);
    c.cam.lookAhead = std::clamp(iniDouble(L"Camera", L"LookAhead", 40.0), 0.0, 100.0);
    c.cam.gForce = std::clamp(iniDouble(L"Camera", L"GForce", 50.0), 0.0, 100.0);
    c.cam.horizon = std::clamp(iniDouble(L"Camera", L"Horizon", 50.0), 0.0, 100.0);
    c.cam.swing = std::clamp(iniDouble(L"Camera", L"Swing", 50.0), 0.0, 100.0);
    c.cam.returnSpeed = std::clamp(iniDouble(L"Camera", L"ReturnSpeed", 200.0), 50.0, 400.0);
    c.cam.maxYaw = std::clamp(iniDouble(L"Camera", L"HeadTurnLimit", 20.0), 10.0, 80.0);
    c.cam.headTracking = iniBool(L"Camera", L"HeadTracking", false);
    c.cam.port = std::clamp(iniDouble(L"Camera", L"TrackPort", 4242.0), 1024.0, 65535.0);
    c.cam.turn = std::clamp(iniDouble(L"Camera", L"TrackTurn", 100.0), 0.0, 300.0);
    c.cam.move = std::clamp(iniDouble(L"Camera", L"TrackMove", 100.0), 0.0, 300.0);
    c.cam.smooth = std::clamp(iniDouble(L"Camera", L"TrackSmoothing", 30.0), 0.0, 300.0);
    c.cam.invertYaw = iniBool(L"Camera", L"TrackInvertTurn", false);
    c.cam.invertPitch = iniBool(L"Camera", L"TrackInvertUpDown", false);
    c.cam.hideHead = iniBool(L"Camera", L"HideHead", true);
    c.cam.hideDriver = iniBool(L"Camera", L"HideDriver", true);
    c.cam.nativeSwing = false;
    c.cam.holdFirstPerson = iniBool(L"Camera", L"HoldFirstPerson", false);
    c.cam.freezeTest = iniBool(L"Camera", L"FreezeTest", false);
    c.cam.turnOnlyTest = iniBool(L"Camera", L"TurnOnlyTest", false);
    c.cam.rotTest = iniBool(L"Camera", L"RotTest", false);
    c.cam.swayOnlyTest = iniBool(L"Camera", L"SwayOnlyTest", false);
    // The cockpit camera rides the driver's head: every camera change from a
    // script makes the game's image smoothing restart and the roadside
    // flickers (tested 2026-12-21), so the camera is placed once and only
    // the head is turned. No tracking or take-over.
    c.cam.headBoneTest = false;   // tried 2026-12-21: the driver's animation pulls the head around
    // Still in the car (the only flicker-free camera) unless the experimental
    // head swing is on: then the camera moves, and the roadside flickers.
    c.cam.headSwing = iniBool(L"Camera", L"HeadSwing", false);
    c.cam.swingGlide = std::clamp(iniDouble(L"Camera", L"SwingGlide", 200), 0.0, 1000.0);
    c.cam.freezeTest = !c.cam.headSwing;
    c.cam.turnOnlyTest = c.cam.rotTest = c.cam.swayOnlyTest = false;
    c.cam.holdFirstPerson = false;
    c.cam.takeOverGameFp = false;
    c.cam.takeOverGameFp = iniBool(L"Camera", L"TakeOverGameFirstPerson", false);
    c.cam.takeOverGameFp = false;   // still cockpit only (see above)
    c.hud.hideFirstPerson = iniBool(L"HUD", L"HideInFirstPerson", false);
    c.hud.phoneMode = std::clamp(std::round(iniDouble(L"HUD", L"PhoneMode", 2.0)), 0.0, 2.0);
    c.hud.phoneDim = std::clamp(iniDouble(L"HUD", L"PhoneDim", 30.0), 0.0, 90.0);
    c.hud.hideOnPause = iniBool(L"HUD", L"HideOnPause", false);
    c.hud.animatePortrait = iniBool(L"HUD", L"AnimatePortrait", true);
    c.hud.nitroLive = iniBool(L"HUD", L"NitroLive", false);
    c.hud.nitroBurn = std::clamp(iniDouble(L"HUD", L"NitroSeconds", 3.0), 1.0, 30.0);
    c.hud.nitroRefill = std::clamp(iniDouble(L"HUD", L"NitroRefillSeconds", 30.0), 1.0, 120.0);
    c.gear.manual = iniBool(L"Gearbox", L"Manual", false);
    c.gear.upButton = static_cast<int>(iniLong(L"Gearbox", L"ShiftUpButton", -1));
    c.gear.downButton = static_cast<int>(iniLong(L"Gearbox", L"ShiftDownButton", -1));
    c.gear.toggleButton = static_cast<int>(iniLong(L"Gearbox", L"ToggleButton", -1));
    c.gear.reverseButton = static_cast<int>(iniLong(L"Gearbox", L"ReverseButton", -1));
    c.gear.bite = std::clamp(iniDouble(L"Gearbox", L"ClutchBite", 50), 5.0, 95.0);
    c.gear.engagement = std::clamp(iniDouble(L"Gearbox", L"ClutchTravel", 30), 0.0, 95.0);
    c.gear.clutchShock = std::clamp(iniDouble(L"Gearbox", L"ClutchShock", 70), 0.0, 100.0);
    c.gear.overRev = std::clamp(iniDouble(L"Gearbox", L"DownshiftRevLimit", 115), 100.0, 160.0);
    c.gear.brakeReverses = iniBool(L"Gearbox", L"BrakeReverses", false);
    c.gear.hillLoad=std::clamp(iniDouble(L"Gearbox",L"HillLoad",100),0.,150.);
    if(!std::isfinite(c.gear.hillLoad)) c.gear.hillLoad=100;
    c.gear.stall = iniBool(L"Gearbox", L"EngineStall", false);
    c.gear.hillRoll = iniBool(L"Gearbox", L"HillRoll", true);
    c.gear.display = iniBool(L"Gearbox", L"GearDisplay", true);
    c.gear.creep = iniBool(L"Assists", L"Creep", false);
    c.gear.creepStrength = std::clamp(iniDouble(L"Assists", L"CreepStrength", 15), 0.0, 40.0);
    c.gear.autoBlip = iniBool(L"Assists", L"AutoBlip", false);
    c.gear.ignitionCut = iniBool(L"Assists", L"IgnitionCut", true);
    c.gear.launch = iniBool(L"Assists", L"LaunchControl", false);
    c.gear.launchRevs = std::clamp(iniDouble(L"Assists", L"LaunchRevs", 65), 30.0, 95.0);
    const UINT driftChoice=GetPrivateProfileIntW(L"Drift2",L"Mode",0,iniFile().c_str());
    c.gear.driftMode=wb::drift::assistChoice(driftChoice);
    c.gear.tandem = iniBool(L"Drift2",L"Tandem",false);
    c.gear.weightFeel = pct(L"Drift2",L"WeightFeel",60);
    if (!std::isfinite(c.gear.weightFeel)) c.gear.weightFeel=0;
    c.gear.clutchLoad = pct(L"Drift2",L"ClutchLoad",0);
    if (!std::isfinite(c.gear.clutchLoad)) c.gear.clutchLoad=0;
    c.gear.csAssist = std::clamp(iniDouble(L"Assists", L"CounterSteerAssist", 0), 0.0, 100.0);
    c.gear.limiterKmh = std::clamp(iniDouble(L"Assists", L"LimiterKmh", 50), 20.0, 250.0);
    c.clutchAxis = iniAxis(L"Gearbox", L"ClutchAxis", kSlider0);
    c.clutch.rest = iniLong(L"Gearbox", L"ClutchRest", -1);
    c.clutch.full = iniLong(L"Gearbox", L"ClutchFull", -1);
    c.clutch.deadzone = 0.02;
    if ((c.clutch.rest < 0) != (c.clutch.full < 0)) c.clutch.rest = c.clutch.full = -1;
    if (g_iniDefaults) return;
    log(fmt(L"Config: gearbox %ls, shift up button %d, down %d, toggle %d, clutch %ls (bite %.0f%%).",
            c.gear.manual ? L"manual" : L"automatic", c.gear.upButton, c.gear.downButton, c.gear.toggleButton,
            kAxisNames[c.clutchAxis], c.gear.bite));

    log(fmt(L"Config: steering=%ls gain=%.2f, throttle=%ls rest=%ld full=%ld, brake=%ls rest=%ld full=%ld (-1 = auto), pedals %ls.",
            kAxisNames[c.steeringAxis], c.steering.gain, kAxisNames[c.throttleAxis], c.throttle.rest, c.throttle.full,
            kAxisNames[c.brakeAxis], c.brake.rest, c.brake.full, c.separatePedals ? L"on a separate device" : L"on the wheelbase"));
    int mapped = 0;
    for (int b : c.buttonSource) mapped += (b >= 0);
    log(fmt(L"Config: %d wheel button(s) mapped; wheel active %ls.", mapped,
            c.onlyWhenDriving ? L"only in a driver seat" : L"always"));
    if (c.ffb.enabled)
        log(fmt(L"Config: force feedback strength %.0f%%, centering %.0f%% (%.0f%% at standstill, full at %.0f km/h and %.0f deg of a %.0f deg wheel%ls), damper %.0f%%, rumble %.0f%%.",
                c.ffb.strength, c.ffb.centering, c.ffb.standstill, c.ffb.fullSpeedKmh, c.ffb.fullForceAngle, c.wheelRotation,
                c.ffb.invert ? L", inverted" : L"", c.ffb.damper, c.ffb.rumble));
    if (c.ffb.enabled)
        log(fmt(L"Config: %.0f%% of centering comes with cornering load; %.0f%% lighter when sliding; road texture %.0f%%.",
                c.ffb.cornering, c.ffb.gripLoss, c.ffb.roadTexture));
    else
        log(L"Config: force feedback off.");
}

// ---------------------------------------------------------------------------
// Virtual gamepad (wheel thread).
bool sdlRumble(void*, uint16_t low, uint16_t high) {
    // Called on VODKA's SDL thread with SDL's lock held: only store it.
    g_rumble.store((static_cast<uint32_t>(low) << 16) | high, std::memory_order_relaxed);
    return true;
}

void writeNeutral() {
    latencyWheel(0, false, 0); // cancel pending timestamps and stats on pause/input loss
    g_simRT.store(0); g_simLT.store(0); g_simCoupling.store(1);
    g_padThrottle.store(0.0f);
    g_driveThrottle.store(0.0f);
    g_padBrake.store(0.0f);
    g_steerNorm.store(0.0f);
    g_nitroHeld.store(false);
    if (!g_pad) return;
    for (int a = 0; a < kPadAxisCount; ++a)
        g_sdl.setAxis(g_pad, a, (a == kLeftTrigger || a == kRightTrigger) ? wb::kTriggerReleased : wb::kStickNeutral);
    for (int b = 0; b < kPadButtonCount; ++b) g_sdl.setButton(g_pad, b, false);
    g_padNeutral = true;
}

// 1 = ready, 0 = not loaded yet, -1 = unusable (permanent).
int loadSdl() {
    HMODULE m = GetModuleHandleW(L"SDL3.dll");
    if (!m) return 0;
    Sdl s;
    s.module = m;
    auto get = [m](auto& fn, const char* name) {
        fn = proc<std::remove_reference_t<decltype(fn)>>(m, name);
        return fn != nullptr;
    };
    bool ok = true;
    ok &= get(s.attach, "SDL_AttachVirtualJoystick");
    ok &= get(s.detach, "SDL_DetachVirtualJoystick");
    ok &= get(s.open, "SDL_OpenJoystick");
    ok &= get(s.close, "SDL_CloseJoystick");
    ok &= get(s.setAxis, "SDL_SetJoystickVirtualAxis");
    ok &= get(s.setButton, "SDL_SetJoystickVirtualButton");
    ok &= get(s.guidForId, "SDL_GetJoystickGUIDForID");
    ok &= get(s.guidToString, "SDL_GUIDToString");
    ok &= get(s.setMapping, "SDL_SetGamepadMapping");
    ok &= get(s.getError, "SDL_GetError");
    ok &= get(s.getVersion, "SDL_GetVersion");
    get(s.getGamepads, "SDL_GetGamepads");
    get(s.sdlFree, "SDL_free");
    if (!ok) { log(L"The loaded SDL3.dll lacks required virtual gamepad functions."); return -1; }
    const int v = s.getVersion();
    log(fmt(L"SDL3.dll version %d.%d.%d.", v / 1000000, (v / 1000) % 1000, v % 1000));
    if (v < kSdlMinVersion) { log(L"SDL 3.2.0 or newer is required."); return -1; }
    g_sdl = s;
    return 1;
}

bool createVirtualPad(bool verbose) {
    SDLVirtualDesc desc{};
    desc.version = sizeof(desc);
    desc.type = kSdlJoystickTypeGamepad;
    desc.vendor_id = 0x1209;
    desc.product_id = 0x0001;
    desc.naxes = kPadAxisCount;
    desc.nbuttons = kPadButtonCount;
    desc.button_mask = (1u << kPadButtonCount) - 1;
    desc.axis_mask = (1u << kPadAxisCount) - 1;
    desc.name = "Wheel Bridge";
    desc.Rumble = sdlRumble;
    g_padId = g_sdl.attach(&desc);
    if (!g_padId) {
        if (verbose) log(L"SDL virtual gamepad creation failed (retrying): " + widen(g_sdl.getError()));
        return false;
    }
    char guid[64]{};
    g_sdl.guidToString(g_sdl.guidForId(g_padId), guid, static_cast<int>(sizeof(guid)));
    char mapping[512]{};
    std::snprintf(mapping, sizeof(mapping), "%s,Wheel Bridge,%s", guid, kMappingBody);
    if (!g_sdl.setMapping(g_padId, mapping)) {
        log(L"SDL refused the gamepad mapping: " + widen(g_sdl.getError()));
        g_sdl.detach(g_padId); g_padId = 0; return false;
    }
    g_pad = g_sdl.open(g_padId);
    if (!g_pad) {
        log(L"Could not open the SDL virtual gamepad: " + widen(g_sdl.getError()));
        g_sdl.detach(g_padId); g_padId = 0; return false;
    }
    writeNeutral();
    log(fmt(L"SDL virtual gamepad created (id %u).", g_padId));
    if (g_sdl.getGamepads && g_sdl.sdlFree) {
        int count = 0;
        SDLJoystickID* ids = g_sdl.getGamepads(&count);
        bool listed = false;
        for (int i = 0; ids && i < count; ++i) listed |= (ids[i] == g_padId);
        if (ids) g_sdl.sdlFree(ids);
        log(fmt(L"SDL gamepad list: %d device(s); bridge pad %ls.", count, listed ? L"listed" : L"NOT listed"));
    }
    return true;
}

void destroyVirtualPad() {
    if (g_pad) { writeNeutral(); g_sdl.close(g_pad); g_pad = nullptr; }
    if (g_padId) { g_sdl.detach(g_padId); g_padId = 0; }
}

// ---------------------------------------------------------------------------
// Road and engine effects keep their own 100 ms cadence on every wheel.
// The spring and damper can renew less frequently on the G920.
constexpr DWORD kFfbRefreshMs = 100;

DIEFFECT makeEffect(DWORD* axis, LONG* direction, void* params, DWORD paramsSize) {
    DIEFFECT e{};
    e.dwSize = sizeof(e);
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.dwDuration = wb::effectLifeMs * 1000;
    e.dwGain = DI_FFNOMINALMAX;
    e.dwTriggerButton = DIEB_NOTRIGGER;
    e.cAxes = 1;
    e.rgdwAxes = axis;
    e.rglDirection = direction;
    e.cbTypeSpecificParams = paramsSize;
    e.lpvTypeSpecificParams = params;
    return e;
}

void releaseEffects() {
    if (g_wheel && g_ffbAvailable) g_wheel->SendForceFeedbackCommand(DISFFC_STOPALL);
    for (IDirectInputEffect** e : {&g_spring, &g_constant, &g_damper, &g_vibration, &g_engine, &g_jolt})
        if (*e) { (*e)->Stop(); (*e)->Release(); *e = nullptr; }
    g_constantSent = 0;
    g_ffbRunning = false;
    g_vibOut.store(0.0f);
}

void stopForces() {
    if (!g_ffbRunning) return;
    for (IDirectInputEffect* e : {g_spring, g_constant, g_damper, g_vibration, g_engine, g_jolt}) if (e) e->Stop();
    g_constantSent = 0;
    g_ffbRunning = false;
    g_vibOut.store(0.0f);
}

bool createEffects() {
    if (!g_ffbAvailable) return false;
    if (g_constant || g_spring || g_damper || g_vibration) return true;
    DWORD axis = kAxisOffsets[g_cfg.steeringAxis];
    LONG direction = 0;
    // Centering is the wheel's own spring with a moving center point
    // (updateCentering): its direction comes from the device itself.
    DICONDITION cond{};
    DIEFFECT e = makeEffect(&axis, &direction, &cond, sizeof(cond));
    HRESULT hr = g_wheel->CreateEffect(GUID_Spring, &e, &g_spring, nullptr);
    if (FAILED(hr)) { log(L"Force feedback: centering spring unavailable, " + hresult(hr) + L"."); g_spring = nullptr; }
    hr = g_wheel->CreateEffect(GUID_Damper, &e, &g_damper, nullptr);
    if (FAILED(hr)) { log(L"Force feedback: damper unavailable, " + hresult(hr) + L"."); g_damper = nullptr; }
    DIPERIODIC wave{};
    wave.dwPeriod = 40000;  // 25 Hz
    DIEFFECT v = makeEffect(&axis, &direction, &wave, sizeof(wave));
    hr = g_wheel->CreateEffect(GUID_Sine, &v, &g_vibration, nullptr);
    if (FAILED(hr)) { log(L"Force feedback: vibration unavailable, " + hresult(hr) + L"."); g_vibration = nullptr; }
    hr = g_wheel->CreateEffect(GUID_Sine, &v, &g_engine, nullptr);
    if (FAILED(hr)) { log(L"Force feedback: engine vibration unavailable, " + hresult(hr) + L"."); g_engine = nullptr; }
    hr = g_wheel->CreateEffect(GUID_Sine, &v, &g_jolt, nullptr);
    if (FAILED(hr)) { log(L"Force feedback: bumps and landings unavailable, " + hresult(hr) + L"."); g_jolt = nullptr; }
    if (!g_constant && !g_spring && !g_damper && !g_vibration) { g_ffbAvailable = false; return false; }
    log(L"Force feedback effects ready.");
    if (g_gentleProfile) {
        iniWrite((std::wstring(L"Profile.") + g_gentleProfile).c_str(), L"StrengthLowered", L"1", iniFile().c_str());
        g_gentleProfile = nullptr;
    }
    return true;
}

double centeringScaleBase() {
    const FfbConfig& f = g_live.ffb;
    const double speedKmh = g_speedMs.load(std::memory_order_relaxed) * 3.6;
    const int style = static_cast<int>(f.style);
    if (style == 2) return 0.0;                                  // off
    if (style == 0) {
        // Realistic: a real car's wheel has no pull at a standstill and stays
        // where it is left. Moving, the weight comes from cornering (the
        // tyres' aligning force) and goes light when they slide; a little
        // caster returns it when rolling straight.
        // Caster: the front wheels steer themselves straight once the car
        // rolls; it comes in quickly (full by about 20 km/h).
        const double r = std::clamp(speedKmh / 20.0, 0.0, 1.0);
        const double rolling = r * r * (3.0 - 2.0 * r);
        const double moving = wb::centeringFactor(speedKmh, f.fullSpeedKmh, 0.0);
        const double caster = std::clamp(f.caster / 100.0, 0.0, 1.0);
        if (!g_dynamics.load(std::memory_order_relaxed)) return std::clamp(rolling * std::max(caster, 0.3) + moving * (1.0 - caster) * 0.5, 0.0, 1.0);
        const double load = std::clamp(static_cast<double>(g_load.load(std::memory_order_relaxed)), 0.0, 1.0);
        // Cornering weight builds on top with speed and load; sliding makes both light.
        return std::clamp((rolling * caster + moving * (1.0 - caster) * load) * g_grip.load(std::memory_order_relaxed), 0.0, 1.0);
    }
    const double base = wb::centeringFactor(speedKmh, f.fullSpeedKmh, f.standstill / 100.0);
    if (!g_dynamics.load(std::memory_order_relaxed)) return base;
    return wb::dynamicScale(base, g_load.load(std::memory_order_relaxed), f.cornering / 100.0,
                              g_grip.load(std::memory_order_relaxed));
}

// With the car in the air the front tyres carry no load: the wheel goes
// light (85 % less weight), easing in and out over about 60 ms.
double centeringScale() {
    static double air = 0.0;
    static uint64_t at = 0;
    const uint64_t now = GetTickCount64();
    const double dt = at ? static_cast<double>(now - at) : 1000.0;
    at = now;
    const double target = (g_live.ffb.airLight && g_airborne.load(std::memory_order_relaxed)) ? 1.0 : 0.0;
    air += (target - air) * (1.0 - std::exp(-dt / 60.0));
    return centeringScaleBase() * (1.0 - 0.85 * air);
}

// Self-centering from the wheel angle, at up to 250 Hz. `refresh` restarts
// the effect so its short lifetime keeps running while driving.
// Returns the centering pull now applied, 0..1 of full force.
double updateCentering(long steeringRaw, uint64_t now, bool refresh, double fade) {
    if (!g_spring || g_centeringDisabled) return 0.0;
    const FfbConfig& f = g_live.ffb;
    // In a slide the wheel pulls toward where the front wheels point along
    // the car's travel (opposite lock) instead of toward centre.
    double targetRaw = 0.0;
    const bool roadCar=g_roadCar.load();
    const bool stale=roadCar && (ageMs(now,g_alignAt.load())>150 || g_airborne.load() ||
        g_menuUiNow.load() || g_wheelPaused.load() || g_hudBlocked.load());
    const double cs = stale?0.:g_csAmount.load(std::memory_order_relaxed);
    if (cs > 0.0) {
        const wb::SteeringConfig& sc = g_live.steering;
        const double gain = wb::steeringGainAtSpeed(sc, g_speedMs.load(std::memory_order_relaxed) * 3.6);
        const double frac = wb::wheelForSteer(g_csTarget.load(std::memory_order_relaxed), f.frontLock, gain, sc.innerDeadzone, sc.centerSoftness);
        targetRaw = frac * 32767.0 * (sc.invert ? -1.0 : 1.0) * std::clamp(cs, 0.0, 1.0);
    }
    double dir = wb::centeringForce(static_cast<long>(std::lround(steeringRaw - targetRaw)), g_live.wheelRotation, f.fullForceAngle);
    if (f.invert) dir = -dir;
    double strength = f.centering / 100.0 * centeringScale() * std::clamp(fade, 0.0, 1.0);
    // In a slide the pull guides the rim toward opposite lock but does not
    // hold it there: a softer spring you can steer past or back to centre.
    if (cs > 0.0) strength *= 1.0 - (roadCar?.48:.6) * std::clamp(cs,0.,1.);
    if(stale)strength*=.25;
    // Simulation: weight transfer, the rack's friction and mass, tyre scrub.
    static wb::drift::Catch catchRim;
    static wb::sim::Rack rack;
    static wb::sim::Scrub scrub;
    static wb::sim::Transfer transfer;
    static int64_t simAt = 0;
    static unsigned simDevice = 0;
    static uint64_t simDriver = 0;
    const auto driver = g_driverSession.load();
    if (simDevice != g_inputSession || simDriver != driver || fade <= 0) {
        simDevice = g_inputSession; simDriver = driver;
        simAt = 0; rack = {}; scrub = {}; transfer = {}; catchRim={};
    }
    const auto simNow = qpcNow();
    const double simDt = simAt ? qpcMs(simNow - simAt) / 1000.0 : 0.0;
    simAt = simNow;
    const double speedNow = g_speedMs.load(std::memory_order_relaxed);
    const double transferScale = transfer.step(speedNow, simDt, f.weightTransfer / 100.0);
    strength *= transferScale;
    strength *= 1.0 - 0.12 * f.surfaceFeel / 100.0 * g_surfSoft.load(std::memory_order_relaxed);   // soft ground: lighter
    strength *= 1.0 - (1.0 - std::clamp(static_cast<double>(g_suspLight.load(std::memory_order_relaxed)), 0.6, 1.0)) * f.extensionLight / 100.0;
    g_simTransfer.store(float(transferScale), std::memory_order_relaxed);
    {
        // Wet roads: the road wets in about 20 s of rain and dries over about
        // 2 minutes. Wet: lighter steering; at speed in heavy wet the front
        // floats now and then (aquaplaning).
        static double wet = 0, t = 0;
        const double rain = std::clamp(static_cast<double>(g_rain.load(std::memory_order_relaxed)), 0.0, 1.0);
        if (simDt > 0 && simDt < 0.2) {
            wet += (rain - wet) * (1.0 - std::exp(-simDt / (rain > wet ? 20.0 : 120.0)));
            t += simDt;
        }
        const double wetScale = wb::sim::wetFactor(wet, speedNow, t, f.wetRoads / 100.0);
        strength *= wetScale;
        g_simWet.store(float(wet), std::memory_order_relaxed);
        g_simWetScale.store(float(wetScale), std::memory_order_relaxed);
    }
    if(roadCar&&!stale){
        const double degrees=g_live.wheelRotation/65534.;
        strength*=catchRim.scale((steeringRaw-wb::kAxisCenter)*degrees,targetRaw*degrees,simDt,cs);
    }else catchRim={};
    double force = dir * strength;
    {
        double r = rack.step((static_cast<double>(steeringRaw) - wb::kAxisCenter) / 32767.0, simDt, f.rackFriction / 100.0, f.rackInertia / 100.0);
        if (f.invert) r = -r;
        double use = 0.0;
        if (g_tyreLive.load(std::memory_order_relaxed))
            use = std::max(g_tyreUse[0].load(std::memory_order_relaxed), g_tyreUse[1].load(std::memory_order_relaxed));
        const double sc = scrub.step(use, speedNow, simDt, f.tyreScrub / 100.0);
        g_simRack.store(float(r), std::memory_order_relaxed);
        g_simScrub.store(float(sc), std::memory_order_relaxed);
        force += (r + sc) * std::clamp(fade, 0.0, 1.0);
    }
    {
        // The suspension (SuspFeel.h): a kerb under one front wheel kicks
        // the rim toward it, fading over about 60 ms; the fronts off the
        // road rumble coarsely.
        const uint64_t at = g_suspKickAt.load(std::memory_order_relaxed);
        const uint64_t nowMs = GetTickCount64();
        if (at && nowMs - at < 300 && f.kerbKicks > 0) {
            double k = g_suspKick.load(std::memory_order_relaxed) * f.kerbKicks / 100.0 *
                       std::exp(-static_cast<double>(nowMs - at) / 60.0);
            if (g_live.steering.invert) k = -k;   // steering right -> axis direction, as the impact kick
            if (f.invert) k = -k;
            force += k * std::clamp(fade, 0.0, 1.0);
        }
        const uint64_t thAt = g_suspThumpAt.load(std::memory_order_relaxed);
        if (thAt && nowMs - thAt < 150 && f.frontThump > 0) {
            // No direction: two quick cycles at about 22 Hz, fading.
            const double age = static_cast<double>(nowMs - thAt) / 1000.0;
            force += g_suspThump.load(std::memory_order_relaxed) * f.frontThump / 100.0 * 0.8 *
                     std::sin(age * 22.0 * 6.283185307) * std::exp(-age / 0.045) * std::clamp(fade, 0.0, 1.0);
        }
        static double rearPhase = 0, texPhase = 0;
        if (simDt > 0 && simDt < 0.1) {
            rearPhase = std::fmod(rearPhase + simDt * 31.0 * 6.283185307, 6.283185307);
            texPhase = std::fmod(texPhase + simDt * (38.0 + std::min(std::fabs(speedNow), 40.0) * 0.6) * 6.283185307, 6.283185307);
            const double rr = g_suspRear.load(std::memory_order_relaxed) * f.rearVibration / 100.0 * 0.05;
            const double tx = g_suspTexture.load(std::memory_order_relaxed) * f.suspTexture / 100.0 * 0.04;
            force += (rr * std::sin(rearPhase) + tx * (0.7 * std::sin(texPhase) + 0.3 * std::sin(texPhase * 1.73 + 2.0))) *
                     std::clamp(fade, 0.0, 1.0);
        }
        // Surfaces (SuspFeel.h): chatter on rough road, a soft wobble and
        // lighter steering off-road on soft ground, crunch on loose ground.
        static double chatPhase = 0, wobPhase = 0, crunchPhase = 0, crunchAmp = 0;
        static uint32_t seed = 12345;
        const double sf = f.surfaceFeel / 100.0;
        if (sf > 0 && simDt > 0 && simDt < 0.1) {
            const double v = std::fabs(speedNow), go = std::clamp(v / 6.0, 0.0, 1.0);
            const double rough = g_surfRough.load(std::memory_order_relaxed);
            const double soft = g_surfSoft.load(std::memory_order_relaxed);
            const double loose = g_surfLoose.load(std::memory_order_relaxed);
            chatPhase = std::fmod(chatPhase + simDt * (18.0 + std::min(v, 30.0) * 0.5) * 6.283185307, 6.283185307);
            wobPhase = std::fmod(wobPhase + simDt * (4.0 + std::min(v, 25.0) * 0.12) * 6.283185307, 6.283185307);
            crunchPhase = std::fmod(crunchPhase + simDt * 52.0 * 6.283185307, 6.283185307);
            seed = seed * 1664525u + 1013904223u;
            const double rnd = static_cast<double>(seed >> 8) / 16777216.0;   // 0..1
            crunchAmp += (rnd - crunchAmp) * 0.5;                              // grains, not a tone
            double add = rough * 0.05 * (std::sin(chatPhase) > 0 ? 1.0 : -1.0) * 0.6
                       + soft * 0.05 * std::sin(wobPhase)
                       + loose * 0.07 * crunchAmp * std::sin(crunchPhase);
            force += add * sf * go * std::clamp(fade, 0.0, 1.0);
        }
    }
    // Impact kick: a hit that shoves the nose sideways yanks the rim the same
    // way for a moment (fading over about 0.1 s), on top of the centering.
    const uint64_t kickAge = now - g_kickAt.load(std::memory_order_relaxed);
    if (kickAge < 350 && f.impactKick > 0.0) {
        double kick = std::min(0.7, f.impactKick / 100.0 * std::fabs(g_kickEvent.load())) *
                      std::exp(-static_cast<double>(kickAge) / 90.0) * std::clamp(fade, 0.0, 1.0);
        if ((g_kickEvent.load() < 0.0) != g_live.steering.invert) kick = -kick;   // steering right -> axis direction
        if (f.invert) kick = -kick;                                               // same device rule as centering
        force += kick;
    }
    // Crash jolt: a hard shake with no set direction (a side hit adds the
    // impact kick's pull on top), about 13 Hz fading over 0.12 s.
    const uint64_t crashAge = now - g_crashAt.load(std::memory_order_relaxed);
    if (crashAge < 450 && f.crashJolt > 0.0) {
        const double a = static_cast<double>(crashAge) / 1000.0;
        force += std::min(0.9, f.crashJolt / 100.0 * g_crashJolt.load(std::memory_order_relaxed)) *
                 std::sin(a * 13.0 * 6.283185307) * std::exp(-a / 0.12) * std::clamp(fade, 0.0, 1.0);
    }
    // Soft clipping: strong forces bend toward the limit instead of hitting
    // it flat, and leave room for the vibrations the wheel adds on top.
    static uint64_t limitAt = 0;
    const double limitDt = limitAt ? static_cast<double>(now - limitAt) / 1000.0 : 1.0;
    limitAt = now;
    force *= f.forceLevel / 100.0;
    g_studyForcePre.store(float(force));   // requested, before soft clipping and the endstop
    const double requested = std::fabs(force);
    double ceiling = 1.0;
    if (f.softClip > 0.0) {
        static double headroom = 0.0;
        headroom += (g_vibOut.load(std::memory_order_relaxed) - headroom) * (1.0 - std::exp(-limitDt / 0.3));
        ceiling = wb::vibrationCeiling(headroom);
        force = wb::softClip(force, f.softClip / 100.0, ceiling);
    } else {
        force = std::clamp(force, -1.0, 1.0);
    }
    const bool clipping = requested > 0.05 && requested >= 0.98 * ceiling;
    if (g_tuning.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lock(g_tuneLock);
        g_tuner.add(requested, clipping, limitDt, std::fabs(speedNow) > 3.0 && fade > 0.5);
    }
    // Endstop at the car's steering lock: where more wheel steers no further
    // (the stick is at full lock for this speed's steering gain).
    static wb::LockGlide lockGlide;
    const double lock = lockGlide.step(wb::lockFraction(wb::steeringGainAtSpeed(g_live.steering,
                                           g_speedMs.load(std::memory_order_relaxed) * 3.6)), limitDt);
    if (f.endstop > 0.0 && g_live.wheelRotation > 1.0) {
        const double pos = std::clamp((static_cast<double>(steeringRaw) - wb::kAxisCenter) / 32767.0, -1.0, 1.0);
        double stop = wb::endstopForce(pos, lock, 6.0 / (g_live.wheelRotation / 2.0), f.endstop / 100.0) * std::clamp(fade, 0.0, 1.0);
        if (f.invert) stop = -stop;                                               // same device rule as centering
        force = std::clamp(force + stop, -1.0, 1.0);
    }
    force = wb::tune::minForce(force, f.minForce / 100.0);
    dir = force >= 0.0 ? 1.0 : -1.0;
    strength = std::fabs(force);
    // Low-pass the spring's center point (30 ms) so it glides instead of
    // stepping; steps feel like grain and feed oscillation.
    static double smoothed = 0.0;
    static uint64_t smoothedAt = 0;
    const double target = static_cast<double>(wb::springOffset(steeringRaw, dir, strength, f.stiffness / 100.0));
    const double dt = smoothedAt ? static_cast<double>(now - smoothedAt) : 1000.0;
    smoothed += (target - smoothed) * (1.0 - std::exp(-dt / 30.0));
    smoothedAt = now;
    const long offset = static_cast<long>(std::lround(smoothed));
    g_studyRimTarget.store(float(targetRaw*g_live.wheelRotation/65534.*(g_live.steering.invert?-1.:1.)));
    g_studyForce.store(float(force));
    g_ffbPull.store(static_cast<float>(std::fabs(dir) * strength), std::memory_order_relaxed);
    g_ffbClip.store(clipping, std::memory_order_relaxed);
    g_pullAt.store(now);
    const uint64_t minInterval = g_smoothG920 ? wb::g920UpdateMs : 4;
    if (!refresh && (now - g_constantSentAt < minInterval || std::labs(offset - g_constantSent) < 30))
        return std::fabs(dir) * strength;
    DWORD axis = kAxisOffsets[g_cfg.steeringAxis];
    LONG direction = 0;
    DICONDITION c{};
    c.lOffset = offset;
    c.lPositiveCoefficient = c.lNegativeCoefficient = static_cast<LONG>(std::lround(f.stiffness / 100.0 * DI_FFNOMINALMAX));
    // The saturation caps the pull at the chosen strength.
    c.dwPositiveSaturation = c.dwNegativeSaturation = static_cast<DWORD>(std::lround(strength * DI_FFNOMINALMAX));
    DIEFFECT e = makeEffect(&axis, &direction, &c, sizeof(c));
    const HRESULT hr = g_spring->SetParameters(&e, refresh ? (DIEP_TYPESPECIFICPARAMS | DIEP_DURATION | DIEP_START)
                                                           : (DIEP_TYPESPECIFICPARAMS | DIEP_NORESTART));
    if (g_smoothG920 && FAILED(hr)) {
        static uint64_t lastWarning = 0;
        if (!lastWarning || now - lastWarning > 10000) {
            lastWarning = now;
            log(L"G920 spring update failed: " + hresult(hr) + L". Try G920SmoothFFB=0 in [ForceFeedback].");
        }
    }
    g_constantSent = offset;
    g_constantSentAt = now;
    return std::fabs(dir) * strength;
}

long g_vibShake = 0, g_vibEngine = 0;   // wheel thread: last vibration magnitudes sent (0..10000)
void updateForces(bool renewDamper, bool refreshWaves) {
    if (!createEffects()) return;
    const FfbConfig& f = g_live.ffb;
    DWORD axis = kAxisOffsets[g_cfg.steeringAxis];
    LONG direction = 0;
    const DWORD flags = DIEP_TYPESPECIFICPARAMS | DIEP_DURATION | DIEP_START;

    if (renewDamper && g_damper) {
        DICONDITION c{};
        // Heavier when stopped (the tyres scrub), back to normal by 3.5 m/s.
        const double damper = wb::standstillDamper(f.damper, f.standstillWeight, g_speedMs.load(std::memory_order_relaxed));
        c.lPositiveCoefficient = c.lNegativeCoefficient = wb::ffbMagnitude(damper, 1.0);
        c.dwPositiveSaturation = c.dwNegativeSaturation = DI_FFNOMINALMAX;
        DIEFFECT e = makeEffect(&axis, &direction, &c, sizeof(c));
        g_damper->SetParameters(&e, flags);
    }
    if (refreshWaves && g_vibration) {
        const uint32_t r = g_rumble.load(std::memory_order_relaxed);
        const uint16_t low = static_cast<uint16_t>(r >> 16), high = static_cast<uint16_t>(r & 0xFFFF);
        DIPERIODIC wave{};
        // While hurt the game rumbles a heartbeat: pass game rumble only
        // within 0.6 s of a hit or over rough ground.
        const uint64_t roadNow=GetTickCount64();
        const bool staleRoad=ageMs(roadNow,g_roadAt.load())>100;
        const double rough = staleRoad || g_airborne.load() || g_menuOpenNow.load() ||
            g_wheelPaused.load() || g_hudBlocked.load() ? 0.0 : g_rough.load();
        const bool physical = ageMs(roadNow,g_impactAt.load()) < 600 || rough > 0.3;
        const bool mute = f.muteHurt && g_hurt.load() && !physical;
        const long fromRumble = mute ? 0 : wb::ffbMagnitude(f.rumble, wb::rumbleStrength(low, high));
        // Suppress texture under a distinct bump or tyre cue.
        long fromRoad = wb::ffbMagnitude(f.roadTexture, rough);
        if (f.jolts>0 && ageMs(roadNow,g_bumpAt.load())<90) fromRoad/=4;
        // Lock-up: with tyre data, the fronts' real lock-up judders the rim;
        // without, braking hard at speed pulses it (ABS). Half force at most.
        const bool tyres = f.tyreData && g_tyreLive.load(std::memory_order_relaxed);
        const double lockNow = tyres ? g_tyreLock.load(std::memory_order_relaxed)
                                     : wb::absPulse(g_padBrake.load(std::memory_order_relaxed),
                                                    g_speedMs.load(std::memory_order_relaxed),
                                                    g_airborne.load(std::memory_order_relaxed));
        const long fromAbs = wb::ffbMagnitude(f.absPulse, 0.5 * lockNow);
        // Wheelspin (tyre data): a fine rumble while the tyres spin up.
        const long fromSpin = tyres ? wb::ffbMagnitude(f.wheelspinRumble, 0.4 * g_tyreSpin.load(std::memory_order_relaxed)) : 0;
        // One periodic effect. Leave the tyre cues readable on rough ground.
        if (fromAbs>0 || fromSpin>0) fromRoad=std::min(fromRoad,std::max(fromAbs,fromSpin));
        const long strongest = std::max({fromRumble, fromRoad, fromAbs, fromSpin});
        g_vibShake = strongest;
        wave.dwMagnitude = static_cast<DWORD>(strongest);
        // Game rumble: low motor 20 Hz, high motor 40 Hz. Road texture: fine
        // grain buzzes at 45 Hz, rough ground thuds down to 18 Hz. Lock-up:
        // 14 Hz. Wheelspin: 32 Hz.
        wave.dwPeriod = strongest > 0 && fromAbs == strongest ? static_cast<DWORD>(1e6 / wb::kAbsHz)
                      : strongest > 0 && fromSpin == strongest ? static_cast<DWORD>(1e6 / 32.0)
                      : fromRoad > fromRumble ? static_cast<DWORD>(1e6 / wb::surfaceHz(rough))
                                              : ((low >= high) ? 50000 : 25000);
        DIEFFECT e = makeEffect(&axis, &direction, &wave, sizeof(wave));
        if (wave.dwMagnitude > 0) g_vibration->SetParameters(&e, flags);
        else g_vibration->Stop();
    }
    if (refreshWaves && g_engine) {
        // Engine hum: the firing pulses of the engine, from the game's own
        // engine speed (the gearbox hook), stronger with throttle.
        const uint64_t t = GetTickCount64();
        const double top = g_topRadS.load(), eng = g_engineRadS.load();
        wb::EngineBuzz b;
        if (t - g_revsAt.load() < 500 && top > 1.0 && f.engineVib > 0.0 && !g_stalled.load())
            b = wb::engineBuzz(eng * 60.0 / (2.0 * 3.14159265358979), eng / top, static_cast<int>(f.cylinders),
                                 g_padThrottle.load(std::memory_order_relaxed), eng > top * 0.03);
        // Stay within the driver's existing engine vibration setting.
        const double strain=g_lugWarning.load();
        if(strain>0 && b.hz>0 && ageMs(t,g_pedalsAt.load())<200 && !g_menuUiNow.load()) {
            b.hz=13.-5.*strain;
            b.magnitude=std::max(b.magnitude,.55*strain);
        }
        const long mag = wb::ffbMagnitude(f.engineVib, b.magnitude);
        g_vibEngine = mag;
        if (mag > 0 && b.hz > 0.0) {
            DIPERIODIC hum{};
            hum.dwMagnitude = static_cast<DWORD>(mag);
            hum.dwPeriod = static_cast<DWORD>(1e6 / b.hz);
            DIEFFECT e = makeEffect(&axis, &direction, &hum, sizeof(hum));
            g_engine->SetParameters(&e, flags);
        } else {
            g_engine->Stop();
        }
    }
    // Vibration on top of the steering force (the wheel adds them): soft
    // clipping keeps this much room free. Master strength applies to both.
    if (refreshWaves) g_vibOut.store(static_cast<float>(std::min(1.0, (g_vibShake + g_vibEngine) / 10000.0)), std::memory_order_relaxed);
    g_ffbRunning = true;
}

// One-shot thump: bumps, landings and gear-shift kicks. A sine burst with
// its own short duration and fade, so it never waits for the 100 ms update.
void fireJolt(double event, int kind) {
    if (!g_jolt) return;
    const FfbConfig& f = g_live.ffb;
    // Capped at half force: a direct-drive wheel shakes hard enough at that.
    // Kinds: 0 bump, 1 landing, 2 shift kick, 3 buzz (gear grind / over-rev warning).
    const long mag = std::min(wb::ffbMagnitude(kind >= 2 ? std::max(f.shiftKick, 25.0) : f.jolts, std::clamp(event, 0.0, 1.0)),
                              DI_FFNOMINALMAX / 2L);
    if (mag <= 0) return;
    const double hz = kind == 3 ? 55.0 : (kind == 2 ? 26.0 : (kind == 1 ? 10.0 : 14.0));
    const DWORD ms = kind == 3 ? 140 : (kind == 2 ? 110 : (kind == 1 ? 280 : 170));
    DWORD axis = kAxisOffsets[g_cfg.steeringAxis];
    LONG direction = 0;
    DIPERIODIC w{};
    w.dwMagnitude = static_cast<DWORD>(mag);
    w.dwPeriod = static_cast<DWORD>(1e6 / hz);
    w.dwPhase = (std::rand() % 2) ? 18000 : 0;   // either way first
    DIENVELOPE env{};
    env.dwSize = sizeof(env);
    env.dwAttackLevel = static_cast<DWORD>(mag);
    env.dwFadeLevel = 0;
    env.dwFadeTime = ms * 700;                    // fades out over the last 70 %
    DIEFFECT e = makeEffect(&axis, &direction, &w, sizeof(w));
    e.dwDuration = ms * 1000;
    e.lpEnvelope = &env;
    g_jolt->SetParameters(&e, DIEP_TYPESPECIFICPARAMS | DIEP_DURATION | DIEP_ENVELOPE | DIEP_START);
    if (g_cfg.feelLog) log(fmt(L"Feel: %ls %.2f.", kind == 3 ? L"buzz" : (kind == 2 ? L"shift kick" : (kind == 1 ? L"landing" : L"bump")), event));
}

// ---------------------------------------------------------------------------
// DirectInput devices (wheel thread).
struct Candidate { GUID instance; std::wstring name; uint16_t vid, pid; };

BOOL CALLBACK collectDevice(const DIDEVICEINSTANCEW* item, VOID* data) {
    auto* list = static_cast<std::vector<Candidate>*>(data);
    list->push_back({item->guidInstance, item->tszProductName,
                     LOWORD(item->guidProduct.Data1), HIWORD(item->guidProduct.Data1)});
    return DIENUM_CONTINUE;
}

// Racing wheels recognized without any setting, and the pedal profile each
// uses. Pedal axes and calibration differ per brand (a Logitech G29 puts
// the throttle on Y and reports its pedals reversed).
using KnownWheel = wb::WheelId;
const KnownWheel kKnownWheels[] = {
    {0x346E, 0, L"MOZA"},
    {0x046D, 0xC24F, L"Logitech"},  // G29
    {0x046D, 0xC262, L"Logitech"},  // G920
    {0x046D, 0xC266, L"Logitech"},  // G923 (PlayStation/PC)
    {0x046D, 0xC26E, L"Logitech"},  // G923 (Xbox/PC)
    {0x046D, 0xC29B, L"Logitech"},  // G27
    {0x046D, 0xC299, L"Logitech"},  // G25
    {0x046D, 0xC29A, L"Logitech"},  // Driving Force GT
    {0x046D, 0xC294, L"Logitech"},  // Driving Force / Pro
    {0x046D, 0xC295, L"Logitech"},  // MOMO
    {0x046D, 0xC298, L"Logitech"},  // Driving Force Pro
    {0x046D, 0xC267, L"Logitech"},  // G923 (PlayStation mode)
    {0x046D, 0xC272, L"Logitech", true},   // G Pro
    {0x044F, 0, L"Thrustmaster"},
    {0x0EB7, 0, L"Fanatec"},
    {0x10F5, 0, L"TurtleBeach"},   // VelocityOne Race (the Multi-Shift is a shifter, below)
};

const KnownWheel* knownWheel(const Candidate& c) {
    if (wb::simDevice(c.vid, c.pid) != wb::SimDevice::None) return nullptr;   // a wheel brand's USB pedals
    for (const KnownWheel& k : kKnownWheels)
        if (c.vid == k.vid && (!k.pid || c.pid == k.pid)) return &k;
    return wb::simWheel(c.vid, c.pid);
}

bool excluded(const Candidate& c, const DeviceMatch& m) {
    const std::wstring n = lower(c.name);
    for (const auto& ex : m.excludeNames) {
        // "Wheel & Pedals" in one device is still the wheel.
        if (ex == L"pedal" && n.find(L"wheel") != std::wstring::npos) continue;
        if (n.find(ex) != std::wstring::npos) return true;
    }
    return false;
}

// Pedal axes and calibration for the wheel in use (wheel thread only).
struct PedalSetup {
    std::wstring profile = L"MOZA";
    AxisId throttleAxis = kZ, brakeAxis = kRz, clutchAxis = kSlider0;
    wb::PedalConfig throttle, brake, clutch;
    bool clutchEnabled = true;
    bool usbPedals = false;   // a separate USB set is used once found, without SeparateDevice=1
    bool ownDevice = false;   // the base has no pedals: only a separate set counts
};
PedalSetup g_setup;

void loadPedalSetup(const std::wstring& profile, bool reconnect = true) {
    PedalSetup p;
    p.profile = profile;
    if (profile == L"MOZA") {
        // Re-read the original sections on reconnect too. The menu may have
        // calibrated these pedals since the plugin loaded.
        p.throttleAxis = iniAxis(L"Throttle", L"Axis", kZ);
        p.brakeAxis = iniAxis(L"Brake", L"Axis", kRz);
        p.throttle = readPedal(L"Throttle");
        p.brake = readPedal(L"Brake");
        p.clutchAxis = iniAxis(L"Gearbox", L"ClutchAxis", kSlider0);
        p.clutch = {iniLong(L"Gearbox", L"ClutchRest", -1), iniLong(L"Gearbox", L"ClutchFull", -1), 0.02};
        if (p.clutch.rest < 0 || p.clutch.full < 0) p.clutch.rest = p.clutch.full = -1;
        p.clutchEnabled = iniBool(L"Gearbox", L"ClutchEnabled", true);
    } else {
        // [Profile.<brand>]; defaults fit Logitech's DirectInput layout, and
        // calibration is automatic (reversed pedals are handled).
        const std::wstring sec = L"Profile." + profile;
        p.usbPedals = wb::simWheelProfile(profile) && !iniBool(sec.c_str(), L"PedalsOnBase", false);
        p.ownDevice = p.usbPedals && profile == L"Simucube";
        p.throttleAxis = iniAxis(sec.c_str(), L"ThrottleAxis", kY);
        p.brakeAxis = iniAxis(sec.c_str(), L"BrakeAxis", kRz);
        p.clutchAxis = iniAxis(sec.c_str(), L"ClutchAxis", kSlider0);
        p.clutchEnabled = iniBool(sec.c_str(), L"ClutchEnabled", true);
        auto cal = [&sec](const wchar_t* restKey, const wchar_t* fullKey, double deadzone) {
            wb::PedalConfig c;
            c.rest = iniLong(sec.c_str(), restKey, -1);
            c.full = iniLong(sec.c_str(), fullKey, -1);
            c.deadzone = deadzone;
            if ((c.rest < 0) != (c.full < 0)) c.rest = c.full = -1;
            return c;
        };
        p.throttle = cal(L"ThrottleRest", L"ThrottleFull", g_cfg.throttle.deadzone);
        p.brake = cal(L"BrakeRest", L"BrakeFull", g_cfg.brake.deadzone);
        p.clutch = cal(L"ClutchRest", L"ClutchFull", 0.02);
    }
    g_setup = p;
    g_throttle = {}; g_brake = {}; g_clutchPedal = {};
    invalidateSample();
    if (reconnect) {
        setDeviceName(g_wheelBrand, profile.c_str());
        g_wheelBrandVersion.fetch_add(1);
    }
    log(fmt(L"Pedal profile %ls: throttle %ls, brake %ls, clutch %ls (rest/full -1 = automatic).",
            p.profile.c_str(), kAxisNames[p.throttleAxis], kAxisNames[p.brakeAxis], kAxisNames[p.clutchAxis]));
}

bool matches(const Candidate& c, const DeviceMatch& m) {
    const std::wstring n = lower(c.name);
    if (!m.nameContains.empty() && n.find(m.nameContains) == std::wstring::npos) return false;
    for (const auto& ex : m.excludeNames) if (n.find(ex) != std::wstring::npos) return false;
    if (m.vendorId && c.vid != m.vendorId) return false;
    if (m.productId && c.pid != m.productId) return false;
    return true;
}

BOOL CALLBACK findOwnWindow(HWND hwnd, LPARAM out) {
    DWORD pid{};
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId() && hwnd != g_ownWindow && IsWindowVisible(hwnd) && !GetWindow(hwnd, GW_OWNER)) {
        *reinterpret_cast<HWND*>(out) = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND cooperativeWindow() {
    HWND found{};
    EnumWindows(findOwnWindow, reinterpret_cast<LPARAM>(&found));
    if (found) return found;
    if (!g_ownWindow)
        g_ownWindow = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"WheelBridge", WS_POPUP,
                                      0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    return g_ownWindow;
}

void setRanges(IDirectInputDevice8W* d) {
    for (int i = 0; i < kAxisIdCount; ++i) {
        DIPROPRANGE range{};
        range.diph.dwSize = sizeof(range); range.diph.dwHeaderSize = sizeof(range.diph);
        range.diph.dwHow = DIPH_BYOFFSET; range.diph.dwObj = kAxisOffsets[i];
        range.lMin = wb::kAxisMin; range.lMax = wb::kAxisMax;
        d->SetProperty(DIPROP_RANGE, &range.diph);
    }
}

// Wheel thread only. A polled device may accept the event but still needs
// Poll() before DirectInput can notice a change (DI_POLLEDDEVICE).
std::vector<IDirectInputDevice8W*> g_polledInputs;

IDirectInputDevice8W* openDevice(const Candidate& c, HWND window, bool wantFfb) {
    IDirectInputDevice8W* d{};
    if (FAILED(g_di->CreateDevice(c.instance, &d, nullptr))) return nullptr;
    if (FAILED(d->SetDataFormat(&c_dfDIJoystick2))) { d->Release(); return nullptr; }
    DIDEVCAPS caps{}; caps.dwSize = sizeof(caps);
    const bool haveCaps = SUCCEEDED(d->GetCapabilities(&caps));
    bool exclusive = false;
    if (wantFfb) {
        if (haveCaps && (caps.dwFlags & DIDC_FORCEFEEDBACK)) {
            // Force feedback needs exclusive access. Background first, so the
            // wheel keeps working with another window in front.
            exclusive = SUCCEEDED(d->SetCooperativeLevel(window, DISCL_BACKGROUND | DISCL_EXCLUSIVE)) ||
                        SUCCEEDED(d->SetCooperativeLevel(window, DISCL_FOREGROUND | DISCL_EXCLUSIVE));
            if (!exclusive) log(L"Force feedback: exclusive access refused; continuing without forces.");
        } else {
            log(L"Force feedback: the wheel reports no DirectInput force feedback.");
        }
    }
    if (!exclusive && FAILED(d->SetCooperativeLevel(window, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE))) {
        d->Release(); return nullptr;
    }
    setRanges(d);
    if (exclusive) {
        DIPROPDWORD p{};
        p.diph.dwSize = sizeof(p); p.diph.dwHeaderSize = sizeof(p.diph); p.diph.dwHow = DIPH_DEVICE;
        p.dwData = DIPROPAUTOCENTER_OFF;
        d->SetProperty(DIPROP_AUTOCENTER, &p.diph);
        p.dwData = static_cast<DWORD>(wb::ffbMagnitude(g_live.ffb.strength, 1.0));
        d->SetProperty(DIPROP_FFGAIN, &p.diph);
    }
    if (wantFfb) { g_exclusive = exclusive; g_ffbAvailable = exclusive; }
    // Register before Acquire. Any report wakes the worker, which reads all
    // the devices, including separate pedals while the wheel is motionless.
    if (!g_inputEvent || d->SetEventNotification(g_inputEvent) != DI_OK ||
        (haveCaps && (caps.dwFlags & DIDC_POLLEDDATAFORMAT)))
        g_polledInputs.push_back(d);
    return d;
}

void closeInputDevice(IDirectInputDevice8W*& d) {
    if (!d) return;
    d->Unacquire();
    d->SetEventNotification(nullptr);
    g_polledInputs.erase(std::remove(g_polledInputs.begin(), g_polledInputs.end(), d), g_polledInputs.end());
    d->Release();
    d = nullptr;
}

void releaseExtra(int k) {
    if (g_extra[k]) --g_extraCount;
    closeInputDevice(g_extra[k]);
    setDeviceName(g_extraName[k], L"");
    g_extraGuid[k] = GUID{};
    g_extraHandbrake[k] = false;
    g_extraDown[k].store(0);
    g_ignoreExtra[k].store(0);
}

void releaseExtras() {
    for (int k = 0; k < kExtraMax; ++k) releaseExtra(k);
    g_hGear.store(-2);
}

void releaseDevices() {
    invalidateSample();
    g_wheelConnected.store(false);
    g_engineHeld.store(0);
    g_buttonsDown.store(0);
    g_extraDown[kHatBank].store(0);
    g_ignoreExtra[kHatBank].store(0);
    g_carFnHeld.store(0);
    g_clutchIn.store(false);
    g_clutchPct.store(0.0f);
    releaseEffects();
    closeInputDevice(g_pedals);
    releaseExtras();
    closeInputDevice(g_gamepadDev);
    closeInputDevice(g_wheel);
    g_throttle = {}; g_brake = {}; g_clutchPedal = {};
    g_ffbAvailable = g_exclusive = false;
}

GUID g_wheelGuid{}, g_pedalGuid{};   // the wheel and pedals in use (not a shifter)

// A shifter / handbrake: the controller [Shifter] names, or else any whose
// name says shifter or handbrake, or the Turtle Beach VelocityOne Multi-Shift.
bool namedHandbrake(const Candidate& c) {
    const std::wstring n = lower(c.name);
    return n.find(L"handbrake") != std::wstring::npos || n.find(L"hand brake") != std::wstring::npos ||
           n.find(L"hand-brake") != std::wstring::npos || n.find(L"e-brake") != std::wstring::npos ||
           n.find(L"ebrake") != std::wstring::npos || n.find(L"hbp") != std::wstring::npos ||
           wb::simDevice(c.vid, c.pid) == wb::SimDevice::Handbrake;
}

bool isShifter(const Candidate& c) {
    const DeviceMatch& m = g_cfg.shifter;
    if (!m.nameContains.empty() || m.vendorId || m.productId) return matches(c, m) || namedHandbrake(c);
    const std::wstring n = lower(c.name);
    if (n.find(L"pedal") == std::wstring::npos)
        for (const auto& also : g_cfg.extraNames) if (n.find(also) != std::wstring::npos) return true;
    // Match the reported hardware without claiming unrelated controllers from the same vendor.
    return n.find(L"shift") != std::wstring::npos || n.find(L"sequential") != std::wstring::npos ||
           wb::extraHardware(n, c.vid, c.pid) ||
           namedHandbrake(c) || (c.vid == 0x10F5 && c.pid == 0x7096);
}

// Every shifter and handbrake next to the wheel, up to three, in a fixed order
// (vendor, product, name) so their button numbers stay the same from one
// session to the next, whichever was plugged in first.
std::vector<Candidate> extraCandidates(const std::vector<Candidate>& all) {
    std::vector<Candidate> out;
    for (const auto& c : all)
        if (!IsEqualGUID(c.instance, g_wheelGuid) && !IsEqualGUID(c.instance, g_pedalGuid) && isShifter(c)) out.push_back(c);
    std::stable_sort(out.begin(), out.end(), [](const Candidate& x, const Candidate& y) {
        if (x.vid != y.vid) return x.vid < y.vid;
        if (x.pid != y.pid) return x.pid < y.pid;
        return x.name < y.name;
    });
    return out;
}

// Keep live devices open across scans. A failed open is retried on the next
// scan even when another device was successfully opened in the same pass.
void openExtras(const std::vector<Candidate>& all, HWND window, bool announce) {
    for (const auto& c : extraCandidates(all)) {
        if (g_extraCount == kExtraMax) break;
        // Fill a free slot without changing another device's button numbers.
        int k = -1;
        bool connected = false;
        for (int i = 0; i < kExtraMax; ++i) {
            if (g_extra[i] && IsEqualGUID(g_extraGuid[i], c.instance)) connected = true;
            if (!g_extra[i] && k < 0) k = i;
        }
        if (connected || k < 0) continue;
        auto* d = openDevice(c, window, false);
        if (!d) continue;
        if (FAILED(d->Acquire())) { closeInputDevice(d); continue; }
        g_extra[k] = d;
        ++g_extraCount;
        g_extraNeedsRest[k] = true;
        g_extraGuid[k] = c.instance;
        g_extraHandbrake[k] = namedHandbrake(c);
        setDeviceName(g_extraName[k], c.name.c_str());
        log(fmt(L"%ls %d: '%ls' VID=0x%04X PID=0x%04X (its buttons are %d and up%ls).",
                announce ? L"Connected: extra device" : L"Extra device", k + 1, c.name.c_str(), c.vid, c.pid, 64 + 64 * k,
                g_extraHandbrake[k] ? L", a handbrake" : L""));
    }
}

void openGamepad(const std::vector<Candidate>& all, HWND window);

// Separate pedals: the controller [Pedals] names, or else known pedals.
const Candidate* findPedals(const std::vector<Candidate>& all, const GUID& wheel) {
    const DeviceMatch& m = g_cfg.pedals;
    if (!m.nameContains.empty() || m.vendorId || m.productId || g_cfg.separatePedals)
        for (const auto& c : all) if (!IsEqualGUID(c.instance, wheel) && matches(c, m)) return &c;
    for (const auto& c : all)
        if (!IsEqualGUID(c.instance, wheel) && wb::simDevice(c.vid, c.pid) == wb::SimDevice::Pedals) return &c;
    return nullptr;
}

bool openPedals(const std::vector<Candidate>& all, const GUID& wheel, HWND window) {
    const Candidate* pedals = findPedals(all, wheel);
    if (!pedals || !(g_pedals = openDevice(*pedals, window, false))) return false;
    g_pedalGuid = pedals->instance;
    wcsncpy_s(g_pedalsName, pedals->name.c_str(), _TRUNCATE);
    log(fmt(L"Pedals: '%ls' VID=0x%04X PID=0x%04X.", pedals->name.c_str(), pedals->vid, pedals->pid));
    return true;
}

// The bases in wb::kSimWheels use a USB set without SeparateDevice=1. Until it is
// there a Simucube, which has no pedals, reads every pedal as released, never
// from its own axes; the others may have pedals wired to the base.
bool pedalsWanted() { return g_wheel && !g_pedals && g_setup.usbPedals; }

// What a Simucube starts with, where the setting is still the factory one of
// config/WheelBridge.ini: at 20 % strength those barely bring the rim back to
// center. Set by a Simucube 2 Pro owner, driving.
struct FirstSetting { const wchar_t *section, *key; double FfbConfig::*value; double factory, first; };
constexpr FirstSetting kSimucubeFirst[] = {
    {L"ForceFeedback", L"Centering", &FfbConfig::centering, 80, 95},
    {L"ForceFeedback", L"RollingReturn", &FfbConfig::caster, 55, 95},
    {L"ForceFeedback", L"FullForceAngle", &FfbConfig::fullForceAngle, 90, 40},
    {L"ForceFeedback", L"FullCenteringSpeedKmh", &FfbConfig::fullSpeedKmh, 60, 75},
    {L"ForceFeedback", L"Stiffness", &FfbConfig::stiffness, 55, 30},
    {L"ForceFeedback", L"Damper", &FfbConfig::damper, 60, 50},
    {L"ForceFeedback", L"GripLoss", &FfbConfig::gripLoss, 70, 90},
    {L"ForceFeedback", L"CounterSteer", &FfbConfig::selfSteer, 35, 70},
    {L"ForceFeedback", L"Rumble", &FfbConfig::rumble, 70, 20},
    {L"ForceFeedback", L"RoadTexture", &FfbConfig::roadTexture, 45, 60},
    {L"Simulation", L"KerbKicks", &FfbConfig::kerbKicks, 50, 25},
    {L"Simulation", L"FrontThump", &FfbConfig::frontThump, 50, 30},
    {L"Simulation", L"RearVibration", &FfbConfig::rearVibration, 40, 20},
    {L"Simulation", L"ExtensionLight", &FfbConfig::extensionLight, 50, 35},
    {L"Simulation", L"SuspensionTexture", &FfbConfig::suspTexture, 40, 20},
    {L"Simulation", L"SurfaceFeel", &FfbConfig::surfaceFeel, 50, 30},
    {L"Simulation", L"WetRoads", &FfbConfig::wetRoads, 50, 30},
};

// A direct-drive base can hurt at full force: the first time, begin low. It
// counts as done only once the base takes our effects (createEffects): with no
// forces to feel, the strength may have been turned all the way up meanwhile.
void beginGently(const wchar_t* profile) {
    const std::wstring sec = std::wstring(L"Profile.") + profile;
    g_gentleProfile = nullptr;
    if (iniBool(sec.c_str(), L"StrengthLowered", false)) return;
    g_gentleProfile = profile;
    constexpr double kFirst = 20;
    std::vector<const FirstSetting*> changed;
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        if (g_cfg.ffb.strength > kFirst) g_cfg.ffb.strength = kFirst;
        g_live.ffb.strength = std::min(g_live.ffb.strength, kFirst);
        if (!std::wcscmp(profile, L"Simucube"))
            for (const FirstSetting& s : kSimucubeFirst)
                if (g_cfg.ffb.*s.value == s.factory) { g_cfg.ffb.*s.value = s.first; changed.push_back(&s); }
    }
    const std::wstring ini = iniFile();
    iniWrite(L"ForceFeedback", L"Strength", std::to_wstring(std::lround(g_live.ffb.strength)).c_str(), ini.c_str());
    for (const FirstSetting* s : changed) iniWrite(s->section, s->key, std::to_wstring(std::lround(s->first)).c_str(), ini.c_str());
    if (!changed.empty()) log(fmt(L"%ls: %u force feedback settings start with values tried on such a base.", profile, static_cast<unsigned>(changed.size())));
    log(fmt(L"%ls: a strong base, so the overall strength starts at %.0f%%. Raise it in the menu.", profile, g_live.ffb.strength));
}

bool openDevices(bool verbose) {
    if (!g_di && FAILED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W,
                                           reinterpret_cast<void**>(&g_di), nullptr))) {
        if (verbose) log(L"DirectInput initialization failed.");
        return false;
    }
    std::vector<Candidate> all;
    g_di->EnumDevices(DI8DEVCLASS_GAMECTRL, collectDevice, &all, DIEDFL_ATTACHEDONLY);
    if (verbose) {
        log(fmt(L"Found %u attached game controller(s):", static_cast<unsigned>(all.size())));
        for (const auto& c : all) log(fmt(L"  '%ls' VID=0x%04X PID=0x%04X", c.name.c_str(), c.vid, c.pid));
    }
    const HWND window = cooperativeWindow();
    if (!window) { if (verbose) log(L"No window available for DirectInput."); return false; }

    const Candidate* wheel{};
    // With no name or ID set in [Wheel], take the first known racing wheel.
    const bool autoPick = g_cfg.wheel.nameContains.empty() && !g_cfg.wheel.vendorId && !g_cfg.wheel.productId;
    for (const auto& c : all) {
        // A shifter or handbrake of a wheel brand (a TH8A next to a T300) is never the wheel.
        if (autoPick ? (knownWheel(c) && !isShifter(c) && !excluded(c, g_cfg.wheel)) : matches(c, g_cfg.wheel)) {
            wheel = &c;
            break;
        }
    }
    if (!wheel) { if (verbose) log(L"No racing wheel found (or none matches [Wheel]). Will keep looking."); return false; }
    const KnownWheel* known = knownWheel(*wheel);
    if (known && known->strong) beginGently(known->profile);
    g_wheel = openDevice(*wheel, window, g_live.ffb.enabled);
    if (!g_wheel) { if (verbose) log(L"Could not open '" + wheel->name + L"'."); return false; }
    setDeviceName(g_wheelName, wheel->name.c_str());
    g_smoothG920 = wb::smoothG920(wheel->vid, wheel->pid, g_live.ffb.smoothG920);
    if (g_smoothG920 && g_ffbAvailable)
        log(L"G920 smooth FFB: 16 ms spring updates, 160-224 ms target renewal, 300 ms effect duration.");
    loadPedalSetup(known ? known->profile : L"MOZA");
    g_wheelVid.store(wheel->vid);
    log(fmt(L"Wheel: '%ls' VID=0x%04X PID=0x%04X, %ls.", wheel->name.c_str(), wheel->vid, wheel->pid,
            g_ffbAvailable ? L"force feedback on" : L"no force feedback"));

    g_pedalGuid = GUID{};
    if ((g_cfg.separatePedals || pedalsWanted()) && !openPedals(all, wheel->instance, window) && g_cfg.separatePedals) {
        if (verbose) log(L"No usable controller matches [Pedals]. Will keep looking.");
        releaseDevices();
        return false;
    }
    g_wheelGuid = wheel->instance;
    g_wheel->Acquire();
    if (g_pedals) g_pedals->Acquire();
    openExtras(all, window, false);
    openGamepad(all, window);   // pauses the wheel (if set) and drives the menu
    return true;
}

// A gamepad: DualSense / DualShock / Xbox and other controllers (not the
// wheel, pedals or shifter). Watched only to know when you pick it up.
bool isGamepad(const Candidate& c) {
    if (IsEqualGUID(c.instance, g_wheelGuid) || IsEqualGUID(c.instance, g_pedalGuid) || isShifter(c) || knownWheel(c) ||
        wb::simDevice(c.vid, c.pid) != wb::SimDevice::None)
        return false;
    const std::wstring n = lower(c.name);
    for (const wchar_t* k : {L"dualsense", L"dualshock", L"wireless controller", L"xbox", L"gamepad", L"controller"})
        if (n.find(k) != std::wstring::npos) return true;
    return c.vid == 0x054C || c.vid == 0x045E;   // Sony, Microsoft
}

void openGamepad(const std::vector<Candidate>& all, HWND window) {
    if (g_gamepadDev) return;
    for (const auto& c : all) {
        if (!isGamepad(c)) continue;
        if ((g_gamepadDev = openDevice(c, window, false))) {
            g_gamepadDev->Acquire();
            g_padVid.store(c.vid);
            const bool sony = c.vid == 0x054C;
            log(fmt(L"Controller '%ls' watched: %lsit drives the menu (D-pad, %ls select, %ls back; %ls to open).",
                    c.name.c_str(), g_cfg.pauseForController ? L"using it pauses the wheel; " : L"",
                    sony ? L"Cross" : L"A", sony ? L"Circle" : L"B", sony ? L"R1 + D-pad right" : L"hold View + Menu"));
            return;
        }
    }
}

// Share a single enumeration and window lookup for all optional devices.
// False when it could not look (no game window yet): try again later.
bool scanOptionalDevices(bool needPad) {
    if (!g_di || !g_wheel) return false;
    const HWND window = cooperativeWindow();
    if (!window) return false;
    std::vector<Candidate> all;
    if (FAILED(g_di->EnumDevices(DI8DEVCLASS_GAMECTRL, collectDevice, &all, DIEDFL_ATTACHEDONLY))) return false;
    if (pedalsWanted() && openPedals(all, g_wheelGuid, window)) {   // plugged in later, or silent until now
        g_pedals->Acquire();
        g_throttle = {}; g_brake = {}; g_clutchPedal = {};
        invalidateSample();
    }
    if (g_extraCount < kExtraMax) openExtras(all, window, true);
    if (needPad) openGamepad(all, window);
    return true;
}

bool readDevice(IDirectInputDevice8W* d, DIJOYSTATE2& s) {
    HRESULT hr = d->Poll();
    if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED) {
        if (FAILED(d->Acquire())) return false;
        if (d == g_wheel) releaseEffects();  // effects are lost with the acquisition
        hr = d->Poll();
    }
    if (FAILED(hr)) return false;
    return SUCCEEDED(d->GetDeviceState(sizeof(s), &s));
}

long axisValue(const DIJOYSTATE2& s, AxisId a) {
    switch (a) {
        case kX: return s.lX;   case kY: return s.lY;   case kZ: return s.lZ;
        case kRx: return s.lRx; case kRy: return s.lRy; case kRz: return s.lRz;
        case kSlider0: return s.rglSlider[0];
        case kSlider1: return s.rglSlider[1];
        default: return 0;
    }
}

// An automatic calibration is kept for the session (same pedal device and
// axis): the devices reopen after every pause, and a pedal held down at that
// moment must not be taken as its resting end (issue #6: a throttle pressed
// while unpausing became "rest", so the released pedal read as full throttle).
struct PedalMemo { const wchar_t* name; long rest, full; AxisId axis; GUID wheel, pedals; };
PedalMemo g_pedalMemo[3]{};

double pedal(const wchar_t* name, const wb::PedalConfig& cfg, PedalState& st, long raw, AxisId axis) {
    if (pedalsWanted() && g_setup.ownDevice) return 0.0;
    if (!st.ready) {
        PedalMemo* memo = nullptr;
        for (PedalMemo& m : g_pedalMemo)
            if (m.name == name || (!memo && !m.name)) { memo = &m; if (m.name == name) break; }
        const bool same = memo && memo->name == name && memo->axis == axis &&
                          IsEqualGUID(memo->wheel, g_wheelGuid) && IsEqualGUID(memo->pedals, g_pedalGuid);
        if (cfg.rest >= 0) { st.rest = cfg.rest; st.full = cfg.full; st.ready = true; }
        else if (same) { st.rest = memo->rest; st.full = memo->full; st.ready = true; }
        else if (wb::resolveAutoCalibration(raw, st.rest, st.full)) {
            st.ready = true;
            if (memo) *memo = {name, st.rest, st.full, axis, g_wheelGuid, g_pedalGuid};
            log(fmt(L"%ls auto-calibrated: rest=%ld full=%ld (raw %ld).", name, st.rest, st.full, raw));
        } else {
            return 0.0;
        }
    }
    return wb::pedalPressure(raw, st.rest, st.full, cfg.deadzone);
}

// ---------------------------------------------------------------------------
// Wheel thread.
// The game can hitch for most of a second (loading, shader compiles): the
// wheel keeps going through that rather than dropping out and back.
constexpr uint64_t kHeartbeatLiveMs = 1500;   // older: neutral, no forces
constexpr uint64_t kHeartbeatReleaseMs = 3000; // older: wheel released
constexpr uint64_t kHeartbeatExitMs = 7000;   // older: close everything and end

// Reloads (Insert): ViceHook 0.3.2 never unloads the old copy (its gearbox
// hook pins it), so its wheel thread would hold the wheel, the gamepad and
// the LED port for seconds. Each copy takes a number from a counter shared
// in the process; a copy whose number is no longer the newest steps aside
// at once and lets everything go.
volatile LONG* g_generationShared = nullptr;
LONG g_myGeneration = 0;
void takeGeneration() {
    wchar_t name[64];
    swprintf_s(name, L"Local\\WheelBridge.Generation.%lu", GetCurrentProcessId());
    HANDLE m = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(LONG), name);
    if (!m) return;
    g_generationShared = static_cast<volatile LONG*>(MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(LONG)));
    if (g_generationShared) g_myGeneration = InterlockedIncrement(g_generationShared);   // the mapping stays open for good
}
bool supersededByReload() { return g_generationShared && *g_generationShared != g_myGeneration; }

void pumpMessages() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
}

// ---------------------------------------------------------------------------
// RPM LEDs on MOZA wheels. The base is a USB serial (COM) port; a short
// message lights the wheel's 10 shift LEDs. Two message forms exist
// (older firmware: to the base, group 0x41 cmd fd de; newer firmware: to the
// wheel, group 0x3f device 0x17 cmd 0x1a); both are sent unless one is chosen.
// Facts from Monocoque (Spacefreak18, GPL-3.0) and Boxflat (Lawstorant,
// GPL-3.0). Only one program can hold the port: if MOZA Pit House has it
// open, the LEDs stay off (logged once).
// The port is only looked for when the wheel is a MOZA (VID 346E): other
// wheels get no scans (Logitech G27 / G29 / G923 PlayStation have their own
// opt-in path below; the on-screen shift light works with any wheel). The port and its writes live on their own
// thread (ledThread), so a slow port never holds up steering: the wheel
// thread only publishes the latest wanted state (g_ledWant), never a queue.
struct MozaLeds {
    HANDLE port = INVALID_HANDLE_VALUE;
    std::wstring name;
    uint64_t lastTry = 0, lastSend = 0;
    uint16_t lastMask = 0xFFFF;
    bool loggedBusy = false, loggedNone = false, loggedOther = false;
} g_leds;   // LED thread only
// The wanted LED state: bit 31 on (enabled, wheel connected), bit 30 the
// wheel is a MOZA, bit 27 a Logitech with Logitech lights chosen, bits
// 28-29 the MOZA message type, bits 0-9 the lit LEDs.
std::atomic<uint32_t> g_ledWant{0};
constexpr uint32_t kLedOn = 1u << 31, kLedMoza = 1u << 30, kLedLogi = 1u << 27;
constexpr uint16_t kVidMoza = 0x346E;

// The "Ports (COM & LPT)" device class.
const GUID kPortsClass = {0x4d36e978, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};

std::wstring findMozaComPort() {
    HDEVINFO set = SetupDiGetClassDevsW(&kPortsClass, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return {};
    std::wstring found;
    SP_DEVINFO_DATA info{}; info.cbSize = sizeof(info);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info) && found.empty(); ++i) {
        wchar_t hw[1024] = {};
        if (!SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_HARDWAREID, nullptr, reinterpret_cast<BYTE*>(hw), sizeof(hw) - 4, nullptr)) continue;
        std::wstring id = hw;
        for (auto& ch : id) ch = static_cast<wchar_t>(towupper(ch));
        if (id.find(L"VID_346E") == std::wstring::npos) continue;   // MOZA
        HKEY key = SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) continue;
        wchar_t portName[64] = {}; DWORD size = sizeof(portName) - 2, type = 0;
        if (RegQueryValueExW(key, L"PortName", nullptr, &type, reinterpret_cast<BYTE*>(portName), &size) == ERROR_SUCCESS && type == REG_SZ)
            found = portName;
        RegCloseKey(key);
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

void ledsClose() {
    if (g_leds.port != INVALID_HANDLE_VALUE) { CloseHandle(g_leds.port); g_leds.port = INVALID_HANDLE_VALUE; }
    g_leds.lastMask = 0xFFFF;
}

bool ledsOpen(uint64_t now) {
    if (g_leds.port != INVALID_HANDLE_VALUE) return true;
    if (g_leds.lastTry && now - g_leds.lastTry < 5000) return false;
    g_leds.lastTry = now;
    const std::wstring name = findMozaComPort();
    if (name.empty()) {
        if (!g_leds.loggedNone) { g_leds.loggedNone = true; log(L"RPM LEDs: no MOZA serial port found (other brands: not supported yet)."); }
        return false;
    }
    HANDLE h = CreateFileW((L"\\\\.\\" + name).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (!g_leds.loggedBusy) {
            g_leds.loggedBusy = true;
            log(fmt(L"RPM LEDs: %ls is in use (error %lu). Close MOZA Pit House while playing to use the LEDs.", name.c_str(), GetLastError()));
        }
        return false;
    }
    DCB dcb{}; dcb.DCBlength = sizeof(dcb);
    if (GetCommState(h, &dcb)) {
        dcb.BaudRate = 115200; dcb.ByteSize = 8; dcb.Parity = NOPARITY; dcb.StopBits = ONESTOPBIT;
        dcb.fDtrControl = DTR_CONTROL_ENABLE; dcb.fRtsControl = RTS_CONTROL_ENABLE;
        SetCommState(h, &dcb);
    }
    COMMTIMEOUTS to{}; to.WriteTotalTimeoutConstant = 15; to.ReadIntervalTimeout = MAXDWORD;
    SetCommTimeouts(h, &to);
    g_leds.port = h; g_leds.name = name; g_leds.loggedBusy = false;
    log(L"RPM LEDs: using " + name + L".");
    return true;
}

bool ledsWrite(uint8_t* msg, size_t n) {
    unsigned sum = 0x0d;                       // MOZA's checksum seed
    for (size_t i = 0; i + 1 < n; ++i) sum += msg[i];
    msg[n - 1] = static_cast<uint8_t>(sum & 0xFF);
    DWORD written = 0;
    if (!WriteFile(g_leds.port, msg, static_cast<DWORD>(n), &written, nullptr) || written != n) {
        log(fmt(L"RPM LEDs: write failed (error %lu); trying again later.", GetLastError()));
        ledsClose();
        return false;
    }
    return true;
}

// mask: bit i = LED i+1 (10 LEDs). True when every message went out.
bool ledsSend(uint16_t mask, int proto) {
    if (proto == 0 || proto == 1) {
        uint8_t m[11] = {0x7e, 0x06, 0x41, 0x13, 0xfd, 0xde, 0, 0, 0, 0, 0};
        m[9] = static_cast<uint8_t>(mask & 0xFF);
        m[8] = static_cast<uint8_t>((mask >> 8) & 0x03);
        if (!ledsWrite(m, sizeof(m))) return false;
    }
    if (proto == 0 || proto == 2) {
        uint8_t m[11] = {0x7e, 0x06, 0x3f, 0x17, 0x1a, 0, 0, 0, 0, 0, 0};
        m[6] = static_cast<uint8_t>(mask & 0xFF);
        m[7] = static_cast<uint8_t>((mask >> 8) & 0x03);
        if (!ledsWrite(m, sizeof(m))) return false;
    }
    return true;
}

// Logitech rev lights (LED thread). The wheel's HID interface takes an
// output report (LogiLeds.h). hid.dll is loaded when first needed, so the
// build links nothing new. Opened shared: G HUB and DirectInput keep it.
struct HidCaps { USHORT usage, usagePage, inLen, outLen, featLen, rest[17 + 10]; };
using HidGetAttributes = BOOLEAN (__stdcall*)(HANDLE, void*);
using HidGetPreparsed = BOOLEAN (__stdcall*)(HANDLE, void**);
using HidFreePreparsed = BOOLEAN (__stdcall*)(void*);
using HidGetCaps = LONG (__stdcall*)(void*, HidCaps*);
using HidSetOutput = BOOLEAN (__stdcall*)(HANDLE, void*, ULONG);
struct LogiLeds {
    HANDLE dev = INVALID_HANDLE_VALUE;
    size_t outLen = 0;
    uint16_t pid = 0;
    uint64_t lastTry = 0, lastSend = 0;
    int lastMask = -1;
    bool loggedNone = false, loggedOther = false, loggedFail = false, loggedOk = false;
    HMODULE hid{};
    HidGetPreparsed getPreparsed{}; HidFreePreparsed freePreparsed{}; HidGetCaps getCaps{}; HidSetOutput setOutput{};
} g_logi;   // LED thread only

// The interface GUID of HID devices (HidD_GetHidGuid).
const GUID kHidClass = {0x4d1e55b2, 0xf16f, 0x11cf, {0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};

void logiClose() {
    if (g_logi.dev != INVALID_HANDLE_VALUE) { CloseHandle(g_logi.dev); g_logi.dev = INVALID_HANDLE_VALUE; }
    g_logi.lastMask = -1;
}

bool logiOpen(uint64_t now) {
    if (g_logi.dev != INVALID_HANDLE_VALUE) return true;
    if (g_logi.lastTry && now - g_logi.lastTry < 5000) return false;
    g_logi.lastTry = now;
    if (!g_logi.hid) {
        g_logi.hid = LoadLibraryW(L"hid.dll");
        if (!g_logi.hid) return false;
        g_logi.getPreparsed = proc<HidGetPreparsed>(g_logi.hid, "HidD_GetPreparsedData");
        g_logi.freePreparsed = proc<HidFreePreparsed>(g_logi.hid, "HidD_FreePreparsedData");
        g_logi.getCaps = proc<HidGetCaps>(g_logi.hid, "HidP_GetCaps");
        g_logi.setOutput = proc<HidSetOutput>(g_logi.hid, "HidD_SetOutputReport");
    }
    if (!g_logi.getPreparsed || !g_logi.freePreparsed || !g_logi.getCaps) return false;
    HDEVINFO set = SetupDiGetClassDevsW(&kHidClass, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return false;
    int otherPid = 0;
    SP_DEVICE_INTERFACE_DATA itf{}; itf.cbSize = sizeof(itf);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &kHidClass, i, &itf) && g_logi.dev == INVALID_HANDLE_VALUE; ++i) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &itf, nullptr, 0, &need, nullptr);
        if (need < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) || need > 4096) continue;
        std::vector<uint8_t> buf(need);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &itf, detail, need, nullptr, nullptr)) continue;
        std::wstring path = detail->DevicePath;
        for (auto& ch : path) ch = static_cast<wchar_t>(towlower(ch));
        if (path.find(L"vid_046d&pid_") == std::wstring::npos) continue;
        const size_t at = path.find(L"pid_") + 4;
        const uint16_t pid = static_cast<uint16_t>(wcstoul(path.substr(at, 4).c_str(), nullptr, 16));
        const int kind = wb::logiLedKind(pid);
        if (kind == 2) otherPid = pid;
        if (kind != 1) continue;
        HANDLE h = CreateFileW(detail->DevicePath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        void* pre = nullptr;
        HidCaps caps{};
        if (g_logi.getPreparsed(h, &pre) && pre) {
            if (g_logi.getCaps(pre, &caps) != 0x00110000) caps.outLen = 0;   // HIDP_STATUS_SUCCESS
            g_logi.freePreparsed(pre);
        }
        if (caps.outLen >= 8 && caps.outLen <= 64) {   // the interface that takes commands
            g_logi.dev = h; g_logi.outLen = caps.outLen; g_logi.pid = pid;
        } else {
            CloseHandle(h);
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    if (g_logi.dev == INVALID_HANDLE_VALUE) {
        if (otherPid && !g_logi.loggedOther) {
            g_logi.loggedOther = true;
            log(fmt(L"Logitech rev lights: this wheel (046D:%04X) uses another kind of command; not supported yet.", otherPid));
        } else if (!otherPid && !g_logi.loggedNone) {
            g_logi.loggedNone = true;
            log(L"Logitech rev lights: no G27, G29 or G923 (PlayStation/PC) found that takes them.");
        }
        return false;
    }
    log(fmt(L"Logitech rev lights: using the wheel 046D:%04X (report %u bytes).", g_logi.pid, static_cast<unsigned>(g_logi.outLen)));
    return true;
}

// True when the lights got the command. A failed write closes the device;
// it is opened again 5 s later.
bool logiSend(uint8_t mask5) {
    uint8_t buf[64];
    const size_t n = wb::logiLedReport(mask5, buf, g_logi.outLen);
    if (!n) return false;
    DWORD written = 0;
    bool ok = WriteFile(g_logi.dev, buf, static_cast<DWORD>(n), &written, nullptr) && written == n;
    if (!ok && g_logi.setOutput) ok = g_logi.setOutput(g_logi.dev, buf, static_cast<ULONG>(n)) != 0;
    if (!ok) {
        if (!g_logi.loggedFail) {
            g_logi.loggedFail = true;
            log(fmt(L"Logitech rev lights: the wheel did not take the command (error %lu); trying again later.", GetLastError()));
        }
        logiClose();
        return false;
    }
    if (!g_logi.loggedOk) { g_logi.loggedOk = true; log(L"Logitech rev lights: the first command went out."); }
    return true;
}

void logiApply(uint32_t want, uint64_t now) {
    const uint8_t mask = (want & kLedOn) ? wb::logiMaskFrom10(static_cast<uint16_t>(want & 0x3FF)) : 0;
    if (!(want & kLedOn) || !(want & kLedLogi)) {
        if (g_logi.dev != INVALID_HANDLE_VALUE) {
            if (g_logi.lastMask > 0) logiSend(0);
            logiClose();
        }
        return;
    }
    if (now - g_logi.lastSend < 33) return;               // 30 updates a second at most
    if (mask == g_logi.lastMask && now - g_logi.lastSend < 1000) return;
    if (!logiOpen(now)) return;
    if (!logiSend(mask)) return;
    g_logi.lastMask = mask;
    g_logi.lastSend = now;
}

// Wheel thread: what the LEDs should show now (no I/O here).
HANDLE g_ledEvent{};
void updateLeds(bool driving, uint64_t now) {
    const Config::Leds& c = g_cfg.leds;
    uint32_t want = 0;
    if (c.enabled && g_wheelConnected.load()) {
        want = kLedOn | (static_cast<uint32_t>(std::clamp(static_cast<int>(c.protocol), 0, 2)) << 28);
        if (g_wheelVid.load() == kVidMoza) want |= kLedMoza;
        else if (g_wheelVid.load() == wb::kVidLogitech && c.logitech) want |= kLedLogi;
    }
    uint16_t mask = 0;
    const bool fresh = now - g_revsAt.load() < 500;
    const double top = g_topRadS.load(), eng = g_engineRadS.load();
    if (driving && fresh && top > 1.0) {
        const double pct = eng / top * 100.0;
        // A car profile sets its own shift point.
        const double full = (g_cfg.car.known && g_cfg.car.enabled) ? g_cfg.car.shiftAt : c.full;
        const double from = std::min(c.from, full - 1.0);
        const int lit = pct < from ? 0 : static_cast<int>(std::clamp(std::ceil((pct - from) / (full - from) * 10.0), 0.0, 10.0));
        mask = static_cast<uint16_t>((1u << lit) - 1u);
        if (c.flash && pct >= full && (now / 90) % 2 == 1) mask = 0;   // flash at the shift point
    }
    if (want) want |= mask;
    if (g_ledWant.exchange(want) != want && g_ledEvent) SetEvent(g_ledEvent);
}

// LED thread: brings the LEDs to the latest wanted state. A write counts as
// sent only when it went out; a failed port is closed and tried again later
// (ledsOpen waits 5 s between tries).
void ledsApply(uint64_t now) {
    const uint32_t want = g_ledWant.load();
    logiApply(want, now);
    if (want & kLedLogi) {
        if (g_leds.port != INVALID_HANDLE_VALUE) ledsClose();
        return;
    }
    if (!(want & kLedOn)) {
        if (g_leds.port != INVALID_HANDLE_VALUE) {
            if (g_leds.lastMask) ledsSend(0, static_cast<int>((want >> 28) & 3));
            ledsClose();
        }
        return;
    }
    if (!(want & kLedMoza)) {
        if (!g_leds.loggedOther) {
            g_leds.loggedOther = true;
            log(g_wheelVid.load() == wb::kVidLogitech
                    ? L"RPM LEDs: Logitech rev lights are a test option: RPM LEDs > Logitech rev lights (test). The on-screen shift light works with any wheel."
                    : L"RPM LEDs: this wheel's LEDs are not supported yet (MOZA and some Logitech wheels); the on-screen shift light works with any wheel.");
        }
        if (g_leds.port != INVALID_HANDLE_VALUE) ledsClose();
        return;
    }
    const uint16_t mask = static_cast<uint16_t>(want & 0x3FF);
    if (now - g_leds.lastSend < 33) return;               // 30 updates a second at most
    if (mask == g_leds.lastMask && now - g_leds.lastSend < 500) return;
    if (!mask && g_leds.lastMask == 0 && now - g_leds.lastSend < 2000) return;
    if (!ledsOpen(now)) return;
    if (!ledsSend(mask, static_cast<int>((want >> 28) & 3))) return;   // not sent: nothing remembered
    g_leds.lastMask = mask;
    g_leds.lastSend = now;
}

// One LED thread at a time. It holds its own reference to this module (it
// may outlive the wheel thread if a write is slow when the wheel thread ends),
// and a new one starts only once the old one has ended, so two never share
// the port state. The event is made once and never closed.
std::atomic<bool> g_ledStop{false};
HANDLE g_ledThread{};
DWORD WINAPI ledThread(void* module) {
    while (!g_ledStop.load()) {
        WaitForSingleObject(g_ledEvent, 40);
        ledsApply(GetTickCount64());
    }
    if (g_leds.port != INVALID_HANDLE_VALUE) {   // off when the wheel thread ends (reload, game paused)
        if (g_leds.lastMask) ledsSend(0, static_cast<int>((g_ledWant.load() >> 28) & 3));
        ledsClose();
    }
    if (g_logi.dev != INVALID_HANDLE_VALUE) {
        if (g_logi.lastMask > 0) logiSend(0);
        logiClose();
    }
    FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
}

// Wheel thread, every pass: an LED thread runs (started when none does,
// including after an old one, still finishing a slow write, has ended).
void ensureLedThread() {
    if (g_ledThread) {
        if (WaitForSingleObject(g_ledThread, 0) != WAIT_OBJECT_0) return;   // running, or an old one finishing
        CloseHandle(g_ledThread);
        g_ledThread = nullptr;
    }
    if (!g_ledEvent) g_ledEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_ledEvent) return;
    HMODULE self{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&ledThread), &self)) return;
    g_ledStop.store(false);
    g_ledThread = CreateThread(nullptr, 0, ledThread, self, 0, nullptr);
    if (!g_ledThread) FreeLibrary(self);
}

// Wheel thread, when it ends: the LEDs off and the thread asked to end. If a
// slow write keeps it past 2 s it is left to end on its own (nothing of it is
// closed or reused meanwhile).
void stopLedThread() {
    g_ledWant.store(0);
    g_ledStop.store(true);
    if (!g_ledThread) return;
    SetEvent(g_ledEvent);
    if (WaitForSingleObject(g_ledThread, 2000) == WAIT_OBJECT_0) {
        CloseHandle(g_ledThread);
        g_ledThread = nullptr;
    } else {
        log(L"RPM LEDs: the LED thread is still finishing a write; it ends on its own.");
    }
}

// Wheel thread: the gamepad's D-pad and buttons, as menu keys for the script
// thread (PadMenu.h). gs null: no pad this pass.
void padMenuTick(const DIJOYSTATE2* gs, uint64_t now) {
    static wb::padmenu::Nav nav;
    static wb::bind::ComboLearner learner;
    static bool learning = false;
    if (!gs) { nav.reset(); g_vPadHeld.store(0); return; }
    const auto lay = wb::padmenu::layoutFor(g_padVid.load());
    const uint64_t held = wb::bind::padMask(gs->rgbButtons, gs->rgdwPOV[0]);
    {   // Combos held (both buttons) for the functions bound to them.
        uint32_t v = 0;
        for (int f = 0; f < wb::bind::kCount; ++f) {
            const uint64_t m = wb::bind::comboMask(g_live.binds.pad[f]);
            if (m && (held & m) == m) v |= 1u << f;
        }
        g_vPadHeld.store(v);
    }
    // The menu waits for a combo: the pad doesn't move the menu meanwhile.
    if (g_padLearnWanted.load()) {
        if (!learning) { learner.begin(held); learning = true; }
        int got = -1, single = -1;
        const auto r = learner.step(held, got, single);
        if (r == wb::bind::ComboLearner::Got) g_padLearnGot.store(got);
        else if (r == wb::bind::ComboLearner::Single) g_padLearnGot.store(-2 - single);
        nav.reset();
        return;
    }
    learning = false;
    wb::padmenu::Pad p;
    const DWORD pov = gs->rgdwPOV[0];
    if (LOWORD(pov) != 0xFFFF) {
        p.up = pov >= 31500 || pov <= 4500;
        p.right = pov >= 4500 && pov <= 13500;
        p.down = pov >= 13500 && pov <= 22500;
        p.left = pov >= 22500 && pov <= 31500;
    }
    p.confirm = (gs->rgbButtons[lay.confirm] & 0x80) != 0;
    p.back = (gs->rgbButtons[lay.back] & 0x80) != 0;
    p.toggle = (gs->rgbButtons[lay.toggleA] & 0x80) && (lay.toggleB < 0 || (gs->rgbButtons[lay.toggleB] & 0x80)) &&
               (!lay.withRight || p.right);
    const auto events = nav.step(p, now, g_menuUiNow.load(), lay.withRight ? 0 : wb::padmenu::kToggleHoldMs);
    if (events.empty()) return;
    std::lock_guard<std::mutex> lock(g_padKeyLock);
    for (const auto& e : events)
        if (g_padKeys.size() < 64) g_padKeys.push_back({static_cast<int>(e.key), e.repeat});
}

void runWheel() {
    g_inputEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_ledWant.store(0);
    ensureLedThread();
    bool sdlUnusable = false, firstOpen = true, wasDriving = false;
    uint64_t lastSdlTry = 0, lastOpenAttempt = 0, failingSince = 0, lastRawLog = 0, lastFfb = 0, pinnedSince = 0;
    uint64_t drivingSince = 0, lastButtons = 0, lastShifter[kButtonBanks]{};
    wb::EngineKey engineKey;
    wb::cam::CameraKeys camera;
    wb::RadioKeys radio;
    unsigned cameraSession=g_inputSession;
    wb::HPattern hPattern;
    wb::G920Schedule g920;
    unsigned shifterSession = g_inputSession;
    unsigned joltSeen = g_joltSeq.load();
    int kickGear = -2;
    int sdlAttempts = 0, padReads = 0;
    uint64_t lastOptionalScan = 0;
    log(L"Wheel thread started.");

    double appliedStrength = -1.0;
    while (!g_stopWorker.load()) {
        {
            std::lock_guard<std::mutex> lock(g_cfgLock);
            g_live.steering = g_cfg.steering;
            g_live.wheelRotation = g_cfg.wheelRotation;
            g_live.ffb = g_cfg.ffb;
            applyCar(g_cfg, g_live.ffb, g_live.steering, g_cfg.wheelRotation);
            g_live.gear = g_cfg.gear;
            std::copy(std::begin(g_cfg.buttonSource), std::end(g_cfg.buttonSource), std::begin(g_live.buttonSource));
            std::copy(std::begin(g_cfg.shifterGear), std::end(g_cfg.shifterGear), std::begin(g_live.shifterGear));
            g_live.shifterHbAxis = static_cast<int>(g_cfg.shifterHbAxis);
            g_live.shifterHbDevice = static_cast<int>(g_cfg.shifterHbDevice);
            g_live.shifterHbAt = g_cfg.shifterHbAt;
            g_live.shifterHbAnalog = g_cfg.shifterHbAnalog;
            // Clutch realism (clutch to shift, grind, rough clutch shock) only with Engine can stall on.
            g_clutchToShift.store(g_cfg.shifterClutch && g_setup.clutchEnabled && g_cfg.gear.stall);
            std::copy(std::begin(g_cfg.carButton), std::end(g_cfg.carButton), std::begin(g_live.carButton));
            std::copy(std::begin(g_cfg.radioKey), std::end(g_cfg.radioKey), std::begin(g_live.radioKey));
            g_live.povDpad = g_cfg.povDpad;
            g_live.cameraKeys=g_cfg.cameraKeys;
            g_live.hatTaken = 0;
            for (int d = 0; d < 4; ++d) {
                const int b = kHatFirst + d;
                const auto has = [b](const auto& list) { return std::find(std::begin(list), std::end(list), b) != std::end(list); };
                if (has(g_live.buttonSource) || has(g_live.carButton) || has(g_live.shifterGear) || g_live.cameraKeys.owns(b) ||
                    b == g_live.gear.upButton || b == g_live.gear.downButton || b == g_live.gear.toggleButton || b == g_live.gear.reverseButton ||
                    has(g_cfg.binds.alt)) g_live.hatTaken |= 1u << d;
            }
            g_live.binds=g_cfg.binds;
            g_live.cameraCycle={g_cfg.cam.enabled,int(std::lround(g_cfg.cam.gameViews)),g_cfg.cam.headTracking};
        }
        if (g_wheel && g_ffbAvailable && g_live.ffb.strength != appliedStrength) {
            DIPROPDWORD p{};
            p.diph.dwSize = sizeof(p); p.diph.dwHeaderSize = sizeof(p.diph); p.diph.dwHow = DIPH_DEVICE;
            p.dwData = static_cast<DWORD>(wb::ffbMagnitude(g_live.ffb.strength, 1.0));
            g_wheel->SetProperty(DIPROP_FFGAIN, &p.diph);
            appliedStrength = g_live.ffb.strength;
        }
        const uint64_t now = GetTickCount64();
        const uint64_t age = ageMs(now, g_heartbeat.load());
        if (supersededByReload()) { log(L"A reloaded copy took over: this copy lets the wheel go and ends."); break; }
        // Issue #6: the pause menu and the map stop the game's ticks. With an
        // unload handler (ViceHook 0.19+) the wheel and the virtual pad stay
        // through them (neutral, no forces), so steering is back the moment
        // the game is: letting them go cost about a second to get them back.
        const bool keepThroughPause = g_unloadAware.load();
        if (age > (keepThroughPause ? 600000 : kHeartbeatExitMs)) { log(L"No game ticks for a long time; wheel thread closing."); break; }
        const bool live = age <= kHeartbeatLiveMs;
        const bool calibrating = g_calibrating.load();
        if (g_wheel && g_reloadPedals.exchange(false)) loadPedalSetup(g_setup.profile, false);
        const bool wasPausedForPad = g_wheelPaused.load();
        const bool driving = live && !calibrating && (!g_cfg.onlyWhenDriving || g_driving.load()) && !wasPausedForPad;
        if (age > kHeartbeatReleaseMs && !keepThroughPause) {
            // No ticks (paused, loading, or this copy was reloaded): give the
            // wheel back so a reloaded copy can take exclusive access.
            // The gamepad goes too, so a reloaded copy never leaves a stale
            // pad in VODKA's list (it reads only a few slots).
            if (g_wheel || g_pad) {
                log(L"No game ticks; wheel and gamepad released until they resume.");
                releaseDevices();
                destroyVirtualPad();
            }
            pumpMessages();
            Sleep(50);
            continue;
        }
        if (driving != wasDriving) {
            log(driving ? L"In the driver seat: wheel active."
                        : g_wheelPaused.load() ? L"Controller in use: wheel neutral, forces off."
                                               : L"Not driving: wheel neutral, forces off.");
            wasDriving = driving;
            drivingSince = driving ? now : 0;
        }

        // The virtual gamepad.
        if (!g_pad && !sdlUnusable && now - lastSdlTry >= 1000) {
            lastSdlTry = now;
            const bool verbose = (sdlAttempts++ % 30) == 0;
            const int r = g_sdl.module ? 1 : loadSdl();
            if (r < 0) { sdlUnusable = true; log(L"Bridge disabled: SDL3 cannot host the virtual gamepad."); }
            else if (r == 0) { if (verbose) log(L"VODKA's SDL3.dll is not loaded yet; retrying."); }
            else createVirtualPad(verbose);
        }
        // Issue #7: VODKA runs without SDL3 (it is an optional runtime there),
        // and then the wheel's throttle, brake and steering can't reach the
        // game. Say so plainly once you sit in a car, not only in the log.
        {
            static bool told = false;
            if (!told && !g_pad && !sdlUnusable && !g_sdl.module && driving && drivingSince && now - drivingSince > 5000) {
                told = true;
                log(std::wstring(L"No virtual controller: ") + runtimeName(g_runtime) +
                    L" hasn't loaded SDL3.dll, so the wheel's throttle, brake and steering can't reach the game (the menu, "
                    L"pedal calibration and the gearbox still work). " + sdlAdvice(g_runtime));
                g_noSdlNotice.store(true);
            }
        }

        // The wheel.
        if (!g_wheel) {
            if (firstOpen || now - lastOpenAttempt >= 2000) {
                lastOpenAttempt = now;
                if (openDevices(firstOpen)) {
                    lastOptionalScan = now;  // openDevices used the same list for all controllers
                    padReads = 0;
                    failingSince = 0;
                    log(L"Input devices ready.");
                    g_wheelConnected.store(true);
                    g_connectionChangedAt.store(now);
                }
                firstOpen = false;
            }
        }

        DIJOYSTATE2 ws{}, ps{};
        const bool ok = g_wheel && readDevice(g_wheel, ws) && (!g_pedals || readDevice(g_pedals, ps));
        const bool needPad = ok && !g_gamepadDev;   // for the menu, and the pause if set
        // Looking for a shifter, handbrake or gamepad plugged in later: only
        // when the set of connected devices changed. Listing DirectInput
        // devices can take about a second with some drivers (Logitech G HUB),
        // stalling this thread and cutting force feedback and input every few
        // seconds (#6); counting raw input devices takes microseconds.
        if (g_wheel && (g_extraCount < kExtraMax || needPad || pedalsWanted()) && now - lastOptionalScan >= 3000) {
            lastOptionalScan = now;
            // The devices Windows knows, as a signature of their handles: a
            // swap (one out, another in) changes it even when the count stays.
            static uint64_t lastSignature = 0;
            uint64_t signature = 0;
            {
                UINT n = 0;
                GetRawInputDeviceList(nullptr, &n, sizeof(RAWINPUTDEVICELIST));
                std::vector<RAWINPUTDEVICELIST> list(n + 8);
                UINT room = static_cast<UINT>(list.size());
                const UINT got = GetRawInputDeviceList(list.data(), &room, sizeof(RAWINPUTDEVICELIST));
                std::vector<uint64_t> handles;
                if (got != static_cast<UINT>(-1))
                    for (UINT i = 0; i < got; ++i) handles.push_back(reinterpret_cast<uint64_t>(list[i].hDevice));
                std::sort(handles.begin(), handles.end());
                signature = 1469598103934665603ull ^ handles.size();   // FNV-1a over the sorted handles
                for (uint64_t h : handles) { signature ^= h; signature *= 1099511628211ull; }
                if (!signature) signature = 1;
            }
            if (signature != lastSignature) {
                lastSignature = signature;
                const uint64_t t0 = GetTickCount64();
                if (!scanOptionalDevices(needPad)) lastSignature = 0;   // look again next time
                const uint64_t took = GetTickCount64() - t0;
                if (took > 100) log(fmt(L"Devices: the device scan took %llu ms (only repeated when devices change).",
                                        static_cast<unsigned long long>(took)));
                if (needPad) padReads = 0;
            }
        }
        // A gamepad picked up pauses the wheel; anything done on the wheel
        // (turn, pedal, button, shifter) takes over again. Both are judged by
        // movement since the last read, never against a "rest" reading (a
        // first read is often all zeros, which looked like a stick held over).
        {
            static uint64_t wheelUsedAt = 0;
            static DIJOYSTATE2 padLast{};
            static long lastSteer = 0, lastThr = 0, lastBrk = 0, lastClutch = 0;
            static bool haveWheel = false;
            const double span = static_cast<double>(wb::kAxisMax - wb::kAxisMin);
            // The gamepad: read once a pass, for the menu and the pause.
            DIJOYSTATE2 gs{};
            bool padRead = false;
            if (g_gamepadDev) {
                if (readDevice(g_gamepadDev, gs)) padRead = ++padReads > 5;   // the first reads may be empty
                else { closeInputDevice(g_gamepadDev); padReads = 0; }        // unplugged
            }
            g_studyPadX.store(padRead ? gs.lX : -1);
            if(padRead){
                g_studyPadRx=gs.lRx;g_studyPadRy=gs.lRy;
                unsigned mask=0;
                for(int i=0;i<4;i++)if(gs.rgbButtons[i]&0x80)mask|=1u<<i;
                g_studyFace=mask;
            }
            g_studyPadAt.store(padRead ? now : 0);
            padMenuTick(padRead ? &gs : nullptr, now);
            if (!g_cfg.pauseForController) {
                if (g_wheelPaused.exchange(false)) g_pauseNotice.store(2);
            } else if (g_wheel && ok) {
                bool padUsed = false;
                int padSource = -1;
                if (padRead) {
                    // The menu's own use of the pad (on screen, or the toggle
                    // button held to open it) is not picking it up to drive.
                    const auto lay = wb::padmenu::layoutFor(g_padVid.load());
                    const bool toggleHeld = (gs.rgbButtons[lay.toggleA] & 0x80) &&
                                            (lay.toggleB < 0 || (gs.rgbButtons[lay.toggleB] & 0x80));
                    const bool baseline = wb::padBaseline(padReads,live,g_menuUiNow.load());
                    uint64_t reserved = 0;   // buttons of a bound combo don't pick the pad up
                    for (int f = 0; f < wb::bind::kCount; ++f) reserved |= wb::bind::comboMask(g_live.binds.pad[f]);
                    if (!baseline) {
                        for (int bt = 0; bt < 32 && !padUsed; ++bt) {
                            if ((reserved >> bt) & 1) continue;
                            if (bt == lay.toggleA && (lay.toggleB < 0 || toggleHeld)) continue;
                            if (bt == lay.toggleB && toggleHeld) continue;
                            if ((gs.rgbButtons[bt] & 0x80) && !(padLast.rgbButtons[bt] & 0x80)) {
                                padUsed = true; padSource = bt;
                            }
                        }
                        if (!padUsed && !(reserved >> wb::bind::kPovUp) && LOWORD(gs.rgdwPOV[0]) != 0xFFFF && gs.rgdwPOV[0] != padLast.rgdwPOV[0]) { padUsed = true; padSource = 32; }
                        for (int ax = 0; ax < kAxisIdCount && !padUsed && !g_cfg.padButtonsOnly; ++ax)
                            if (std::labs(axisValue(gs, static_cast<AxisId>(ax)) - axisValue(padLast, static_cast<AxisId>(ax))) > 0.12 * span) { padUsed = true; padSource = 33 + ax; }
                    }
                    // Compare against a slowly refreshed reading so slow stick moves count too
                    // (kept fresh while the menu has the pad, so closing it is not a pick-up).
                    static uint64_t padLastAt = 0;
                    if (padUsed || baseline || now - padLastAt > 150) { padLast = gs; padLastAt = now; }
                    else {
                        std::memcpy(padLast.rgbButtons, gs.rgbButtons, sizeof(gs.rgbButtons));
                        padLast.rgdwPOV[0] = gs.rgdwPOV[0];
                    }
                }
                // Anything on the wheel: steering, a pedal, a wheel or shifter button.
                const DIJOYSTATE2& pst = g_pedals ? ps : ws;
                const long steer = axisValue(ws, g_cfg.steeringAxis);
                const long thr = axisValue(pst, g_setup.throttleAxis), brk = axisValue(pst, g_setup.brakeAxis);
                const long clu = g_setup.clutchEnabled ? axisValue(pst, g_setup.clutchAxis) : 0;
                bool wheelUsed = false;
                if (haveWheel) {
                    wheelUsed = std::labs(steer - lastSteer) > 0.01 * span || std::labs(thr - lastThr) > 0.05 * span ||
                                std::labs(brk - lastBrk) > 0.05 * span || std::labs(clu - lastClutch) > 0.05 * span;
                }
                // Buttons count when they change (an H-shifter holds one down while in gear).
                {
                    static uint64_t lastButtons = 0, lastShifter = 0;
                    uint64_t buttons = 0;
                    for (int bt = 0; bt < 64; ++bt) if (ws.rgbButtons[bt] & 0x80) buttons |= 1ull << bt;
                    uint64_t shifter = 0;
                    for (int k = 0; k < kButtonBanks; ++k) shifter ^= g_extraDown[k].load() * (k + 1);
                    if (haveWheel && (buttons != lastButtons || shifter != lastShifter)) wheelUsed = true;
                    lastButtons = buttons; lastShifter = shifter;
                }
                // While paused, only a deliberate action takes the wheel back:
                // the rim turned 10 degrees from where it rested, a pedal pressed
                // a quarter past its rest, a button pressed (not released) or a
                // gear changed. Pedal noise and a rim settling never do.
                static long baseSteer = 0, baseThr = 0, baseBrk = 0, baseClutch = 0;
                static uint64_t prevButtons = 0, prevShifter = 0;
                static bool wasPaused = false;
                const wchar_t* why = nullptr;
                {
                    uint64_t buttons = 0;
                    for (int bt = 0; bt < 64; ++bt) if (ws.rgbButtons[bt] & 0x80) buttons |= 1ull << bt;
                    uint64_t shifter = 0;
                    for (int k = 0; k < kButtonBanks; ++k) shifter ^= g_extraDown[k].load() * (k + 1);
                    const bool paused = g_wheelPaused.load();
                    // Not paused, the same test runs against where the wheel was
                    // up to half a second ago: force feedback (centering, road
                    // texture, rumble) jiggles the rim, which must not count as
                    // you using it, or the controller could never take over.
                    static uint64_t baseAt = 0;
                    if ((paused && !wasPaused) || (!paused && now - baseAt > 500)) {
                        baseSteer = steer; baseThr = thr; baseBrk = brk; baseClutch = clu; baseAt = now;
                    } else {
                        const double rot = std::max(90.0, static_cast<double>(g_live.wheelRotation));
                        auto pressed = [&](long v, long base) {
                            // Further from the rest (either way) by a quarter of travel.
                            return std::labs(v - base) > 0.25 * span;
                        };
                        if (std::labs(steer - baseSteer) > 10.0 / rot * span) why = L"the rim turned";
                        else if (pressed(thr, baseThr)) why = L"throttle";
                        else if (pressed(brk, baseBrk)) why = L"brake";
                        else if (g_setup.clutchEnabled && pressed(clu, baseClutch)) why = L"clutch";
                        else if (buttons & ~prevButtons) why = L"a wheel button";
                        else if (shifter != prevShifter) why = L"the shifter";
                    }
                    wasPaused = paused;
                    prevButtons = buttons;
                    prevShifter = shifter;
                }
                static uint64_t wheelRefAt = 0;
                if (!haveWheel || wheelUsed || now - wheelRefAt > 200) {
                    lastSteer = steer; lastThr = thr; lastBrk = brk; lastClutch = clu; wheelRefAt = now; haveWheel = true;
                }
                static const wchar_t* lastWhy = L"";
                if (why) { wheelUsedAt = now; lastWhy = why; }
                if (!g_wheelPaused.load()) {
                    // Pause when the pad is used and the wheel has not been used
                    // on purpose for a second.
                    if (padUsed && g_driving.load() && now - wheelUsedAt > 1000) {
                        g_wheelPaused.store(true);
                        g_pauseNotice.store(1);
                        log(fmt(L"Controller picked up: wheel paused by %ls %d (zero-based).", padSource < 32 ? L"button" : padSource == 32 ? L"D-pad" : L"axis", padSource < 32 ? padSource : padSource == 32 ? 0 : padSource-33));
                    } else if (padUsed && g_driving.load()) {
                        static uint64_t blockedLog = 0;
                        if (now - blockedLog > 5000) {
                            blockedLog = now;
                            log(fmt(L"Controller used, but the wheel was used %llu ms ago (%ls): wheel stays.",
                                    static_cast<unsigned long long>(now - wheelUsedAt), lastWhy));
                        }
                    }
                } else if (why && g_wheelPaused.load()) {
                    g_wheelPaused.store(false);
                    g_pauseNotice.store(2);
                    wheelUsedAt = now;
                    log(fmt(L"Wheel in use again (%ls).", why));
                }
            }
        }
        // Extra devices (shifters, handbrakes): optional. One that stops answering
        // for 2 s (unplugged, USB power saving, a reset) is let go without
        // interrupting another controller's buttons or axes.
        DIJOYSTATE2 ss[kButtonBanks]{};
        bool haveExtra[kButtonBanks]{};
        {
            static uint64_t failSince[kExtraMax]{};
            bool lost = false;
            for (int k = 0; k < kExtraMax; ++k) {
                haveExtra[k] = g_extra[k] && readDevice(g_extra[k], ss[k]);
                if (!g_extra[k] || haveExtra[k]) { failSince[k] = 0; continue; }
                if (!failSince[k]) failSince[k] = now;
                else if (now - failSince[k] > 2000) {
                    releaseExtra(k);
                    lost = true;
                    failSince[k] = 0;
                }
            }
            if (lost) {
                log(L"A shifter or handbrake stopped answering; looking for it again.");
                lastOptionalScan = 0;
            }
        }
        // The handbrake axis: on the chosen device (Handbrake device), or by
        // itself on any device named like a handbrake (any axis pulled), or the
        // set axis on the others.
        bool shHandbrake = false;
        double shHbPulled = 0.0;   // the handbrake lever's pull, %
        {
            using Brake = wb::Handbrake<kAxisIdCount>;
            static Brake::Rests rests;
            static Brake brakes[kExtraMax];
            bool anyNamed = false;
            for (int k = 0; k < kExtraMax; ++k) anyNamed = anyNamed || (g_extra[k] && g_extraHandbrake[k]);
            const double span = static_cast<double>(wb::kAxisMax - wb::kAxisMin);
            for (int k = 0; k < kExtraMax; ++k) {
                if (!haveExtra[k]) continue;
                if (g_extraNeedsRest[k]) {
                    Brake::Device id{};
                    static_assert(sizeof(g_extraGuid[k]) == sizeof(id));
                    std::memcpy(id.data(), &g_extraGuid[k], sizeof(id));
                    Brake::Axes first{};
                    for (int a = 0; a < kAxisIdCount; ++a) first[a] = axisValue(ss[k], static_cast<AxisId>(a));
                    brakes[k].connect(rests, id, first);
                    g_extraNeedsRest[k] = false;
                }
                const int dev = g_live.shifterHbDevice;
                const bool chosen = dev > 0 ? dev - 1 == k : (!anyNamed || g_extraHandbrake[k].load());
                for (int a = 0; a < kAxisIdCount; ++a) {
                    const auto reading = brakes[k].sample(a, axisValue(ss[k], static_cast<AxisId>(a)),
                                                          span, g_live.shifterHbAt, now);
                    const double moved = reading.percent;
                    if (moved > 15.0) {
                        g_shAxisDev.store(k); g_shAxisMoved.store(a); g_shAxisPct.store(static_cast<int>(moved)); g_shAxisAt.store(now);
                    }
                    if (!chosen) continue;
                    const bool isHandbrake = g_live.shifterHbAxis > 0 ? a + 1 == g_live.shifterHbAxis : g_extraHandbrake[k].load();
                    if (isHandbrake) shHbPulled = std::max(shHbPulled, moved);
                    if (!reading.active) continue;
                    if (isHandbrake) shHandbrake = true;
                }
            }
        }
        // The wheel's D-pad, as buttons.
        const uint32_t hat = ok ? wb::hatDirections(ws.rgdwPOV[0]) : 0;
        haveExtra[kHatBank] = ok;
        for (int d = 0; d < 4; ++d) ss[kHatBank].rgbButtons[d] = (hat >> d) & 1 ? 0x80 : 0;
        const uint32_t hatPad = g_live.povDpad ? hat & ~g_live.hatTaken : 0;   // those that act as the gamepad's
        const auto isDown = [&](int src) {
            const int slot = extraSlot(src);
            if (src < 0 || src >= kButtonLimit) return false;
            return src < 64 ? (ws.rgbButtons[src] & 0x80) != 0
                            : haveExtra[slot] && (ss[slot].rgbButtons[(src - 64) % 64] & 0x80) != 0;
        };
        // The radio: the game keeps it open while D-pad left is held, and then
        // the radio's buttons do nothing else.
        {
            const bool open = ok && driving && !g_menuOpenNow.load() && (isDown(g_live.buttonSource[13]) || (hatPad & 4));
            bool down[wb::RadioKeys::kCount];
            for (int i = 0; i < wb::RadioKeys::kCount; ++i) down[i] = isDown(g_live.radioKey[i]);
            radio.step(open, down);
        }
        const auto radioUses = [&](int src) {
            for (int i = 0; i < wb::RadioKeys::kCount; ++i) if (src >= 0 && src == g_live.radioKey[i] && radio.taken[i]) return true;
            return false;
        };
        // Analog handbrake: the pull sets how much of the time the game's
        // (on/off) handbrake is held; a light pull taps it, a full pull holds it.
        if (g_live.shifterHbAnalog && shHbPulled > 0.0) shHandbrake = wb::handbrakePulse(shHbPulled, now);
        // Poll even without an SDL virtual pad. Suppress held keys across
        // learning, pause, reconnect and changes of button layout.
        const bool sameDevice=cameraSession==g_inputSession;
        cameraSession=g_inputSession;
        const bool allowCamera=ok && sameDevice && driving && !g_menuUiNow.load() &&
            !g_menuOpenNow.load() && !g_wheelPaused.load() && !g_hudBlocked.load();
        // Keyboard, controller combos and second buttons: one bit per function.
        auto rawDown=[&](int src)->bool { return (src>=64 || ok) && isDown(src) && !radioUses(src); };
        uint32_t vHeld=g_vKeyHeld.load()|g_vKeyLatch.exchange(0)|g_vPadHeld.load();
        // Buttons that are both an H gear and a shift button (a shifter with
        // H and sequential modes on the same buttons): ShiftOverlap.h decides.
        int sharedFn[kButtonLimit];
        for (int& v:sharedFn) v=-1;
        {
            const int shiftFns[3]={wb::bind::kShiftUp,wb::bind::kShiftDown,wb::bind::kReverse};
            const int mains[3]={g_live.gear.upButton,g_live.gear.downButton,g_live.gear.reverseButton};
            for (int g=0;g<8;++g) {
                const int b=g_live.shifterGear[g];
                if (b<0 || b>=kButtonLimit) continue;
                for (int k=0;k<3;++k) if (b==mains[k] || b==g_live.binds.alt[shiftFns[k]]) sharedFn[b]=shiftFns[k];
            }
        }
        for (int f=0;f<wb::bind::kCount;++f) {
            const int b=g_live.binds.alt[f];
            if (b>=0 && b<kButtonLimit && sharedFn[b]>=0) continue;   // decided below
            if (rawDown(b)) vHeld|=1u<<f;
        }
        static uint32_t vLast=0;
        const uint32_t vPressed=vHeld&~vLast;
        vLast=vHeld;
        constexpr int kVirt=100000;   // a camera key with only a key / combo / second button
        wb::cam::Bindings camKeys=g_live.cameraKeys;
        int* camField[4]={&camKeys.next,&camKeys.cockpit,&camKeys.tracked,&camKeys.game};
        for (int i=0;i<4;++i) if (*camField[i]<0 && g_live.binds.any(wb::bind::kCamNext+i)) *camField[i]=kVirt+wb::bind::kCamNext+i;
        const auto cameraOut=camera.step(g_live.cameraCycle,camKeys,
            g_live.buttonSource[4],g_live.buttonSource[6],allowCamera,[&](int src)->int {
                if (!allowCamera || src<0) return -1;
                if (src>=kVirt) return (vHeld>>(src-kVirt))&1;
                if (src>=kButtonLimit) return -1;
                if (radioUses(src)) return 0;
                int level;
                if (src<64) level=(ws.rgbButtons[src]&0x80)!=0;
                else {
                    const int slot=extraSlot(src);
                    if (slot<0 || !haveExtra[slot]) return -1;
                    level=(ss[slot].rgbButtons[(src-64)%64]&0x80)!=0;
                }
                for (int i=0;i<4;++i) if (src==*camField[i] && ((vHeld>>(wb::bind::kCamNext+i))&1)) level=1;
                return level;
            });
        if (g_camMode.exchange(cameraOut.mode)!=cameraOut.mode)
            log(cameraOut.mode==wb::cam::kCockpit ? L"Camera: cockpit." :
                cameraOut.mode==wb::cam::kTracked ? L"Camera: head-tracked cockpit." : L"Camera: game view.");
        if (cameraOut.pressed) g_camPresses.fetch_add(1);
        if (g_wheel && !ok) {
            engineKey = {};
            g_engineHeld.store(0);
            if (!failingSince) {
                invalidateSample();
                g_clutchIn.store(false);
                g_clutchPct.store(0.0f);
            }
            if (!g_padNeutral) { writeNeutral(); log(L"Input lost; gamepad set to neutral."); }
            stopForces();
            if (!failingSince) failingSince = now;
            else if (now - failingSince > 3000) {
                log(L"Device unavailable for 3 s; releasing it and searching again.");
                releaseDevices();
                g_connectionChangedAt.store(now);
                failingSince = 0;
                lastOpenAttempt = now;
            }
        } else if (ok) {
            if (failingSince) { log(L"Input restored."); failingSince = 0; }
            const DIJOYSTATE2& pedalState = g_pedals ? ps : ws;
            const bool preview = g_menuOpenNow.load(std::memory_order_relaxed);
            const long steerRaw = axisValue(ws, g_cfg.steeringAxis);
            const float wheel = static_cast<float>(std::clamp((steerRaw - 32767.5) / 32767.5, -1.0, 1.0) *
                                                   (g_live.steering.invert ? -1.0 : 1.0));
            {   // the cabin wheel (CabinWheel.h): the real wheel's place, 1:1
                static uint64_t centredSince = 0;
                wb::probe::g_wheelFrac.store(wheel, std::memory_order_relaxed);
                wb::probe::g_wheelDeg.store(static_cast<float>(wheel * g_live.wheelRotation / 2.0), std::memory_order_relaxed);
                if (std::fabs(wheel) > 0.03f) centredSince = 0; else if (!centredSince) centredSince = now;
                wb::probe::g_wheelCentred.store(centredSince && now - centredSince > 400, std::memory_order_relaxed);
            }
            const long clutchRaw = axisValue(pedalState, g_setup.clutchAxis);
            const double clutch = g_setup.clutchEnabled ? pedal(L"Clutch", g_setup.clutch, g_clutchPedal, clutchRaw, g_setup.clutchAxis) : 0.0;
            const double bite = g_live.gear.bite / 100.0;
            g_clutchIn.store(driving && clutch >= bite, std::memory_order_relaxed);
            double throttle = 0.0, brake = 0.0;
            if (preview || (driving && g_pad)) {
                throttle = pedal(L"Throttle", g_setup.throttle, g_throttle, axisValue(pedalState, g_setup.throttleAxis), g_setup.throttleAxis);
                brake = pedal(L"Brake", g_setup.brake, g_brake, axisValue(pedalState, g_setup.brakeAxis), g_setup.brakeAxis);
            }
            if (driving && g_pad) {
                wb::SteeringConfig steer = g_live.steering;
                steer.gain = wb::steeringGainAtSpeed(steer, g_speedMs.load() * 3.6);
                g_steerNorm.store(wheel, std::memory_order_relaxed);
                double stickOut = wb::steeringToStick(steerRaw, steer);
                // Counter-steer assist: in a slide, part of the way to opposite lock is added.
                const double csAmount = g_csAmount.load(std::memory_order_relaxed);
                const double assist=wb::drift::steeringAssist(int(g_live.gear.driftMode),g_live.gear.csAssist/100.,g_slideRisk.load());
                if (assist > 0.0 && csAmount > 0.0) {
                    const double frac = wb::wheelForSteer(g_csTarget.load(std::memory_order_relaxed), g_live.ffb.frontLock,
                                                          steer.gain, steer.innerDeadzone, steer.centerSoftness);
                    const long targetRaw = static_cast<long>(std::lround(wb::kAxisCenter + frac * 32767.0 * (steer.invert ? -1.0 : 1.0)));
                    stickOut = wb::counterSteerAssist(stickOut, wb::steeringToStick(targetRaw, steer), csAmount, assist);
                }
                g_studyStick.store(float(stickOut/32767.));
                g_sdl.setAxis(g_pad, kLeftX, static_cast<int16_t>(std::lround(stickOut)));
                const bool lookOn = allowCamera && cameraOut.mode == wb::cam::kGame && !g_camLookBehind.load() &&
                    !g_phoneUp.load() && now < g_nativeLookUntil.load();
                g_sdl.setAxis(g_pad, kRightX, static_cast<int16_t>(lookOn ? g_nativeLookX.load() : 0));
                g_sdl.setAxis(g_pad, kRightY, static_cast<int16_t>(lookOn ? g_nativeLookY.load() : 0));
                g_padThrottle.store(static_cast<float>(throttle), std::memory_order_relaxed);
                g_padBrake.store(static_cast<float>(brake), std::memory_order_relaxed);
                // GTA picks direction from the triggers: LT when stopped means
                // reverse, and in reverse the triggers swap. In manual (unless
                // "brake reverses"), translate the pedals so the brake only
                // brakes and the throttle drives the way the gear points.
                const int gearNo = g_heldGearNo.load(std::memory_order_relaxed);
                const bool block = g_ignitionBlock.load() || g_stalled.load();
                if (block) throttle = 0.0;
                // Driving assists (Assists.h), in order: cruise and limiter on
                // the pedal, the clutch, then creep, shift cut / blip and launch.
                const GearConfig& gc = g_live.gear;
                const bool manualOn = g_manualActive.load() && g_playerGbPub.load() && gearNo != -2;
                const double speedNow = std::fabs(g_speedMs.load(std::memory_order_relaxed));
                const bool revsKnown = g_playerGbPub.load() && ageMs(now, g_revsAt.load()) < 300;
                const double engNow = g_engineRadS.load(), topNow = g_topRadS.load();
                const bool clutchIn = g_setup.clutchEnabled && clutch >= bite;
                const double pedalThrottle = throttle;
                static uint64_t assistAt = 0;
                const double assistDt = assistAt ? (now - assistAt) / 1000.0 : 0.0;
                assistAt = now;
                {
                    static wb::SpeedHold cruise, limiter;
                    static double cruiseSet = 0.0;
                    if (g_cruiseToggle.exchange(0)) {
                        if (g_cruiseOn.load()) {
                            g_cruiseOn.store(false);
                            log(L"Cruise control off (button).");
                        } else if (wb::cruiseCanSet(speedNow, gearNo) && !wb::cruiseCancels(brake, clutchIn && manualOn, gearNo)) {
                            cruiseSet = speedNow;
                            cruise.reset(throttle);
                            g_cruiseKmh.store(static_cast<float>(cruiseSet * 3.6));
                            g_cruiseOn.store(true);
                            log(fmt(L"Cruise control on at %.0f km/h.", cruiseSet * 3.6));
                        } else {
                            log(L"Cruise control: needs 20 km/h or more in a forward gear, off the brake and clutch.");
                        }
                    }
                    if (g_cruiseOn.load() && (block || wb::cruiseCancels(brake, clutchIn && manualOn, gearNo))) {
                        g_cruiseOn.store(false);
                        log(fmt(L"Cruise control off (%ls).", brake > 0.05 ? L"brake" : clutchIn ? L"clutch" : L"gear"));
                    }
                    if (g_cruiseOn.load()) {
                        const double hold = cruise.throttle(cruiseSet, speedNow, assistDt, throttle < cruise.throttle(cruiseSet, speedNow, 0.0, false));
                        throttle = std::max(throttle, hold);   // the pedal can always ask for more
                    }
                    if (g_limiterToggle.exchange(0)) {
                        g_limiterOn.store(!g_limiterOn.load());
                        if (g_limiterOn.load()) limiter.reset(0.3);
                        log(g_limiterOn.load() ? fmt(L"Speed limiter on at %.0f km/h.", gc.limiterKmh) : std::wstring(L"Speed limiter off."));
                    }
                    if (g_limiterOn.load() && gearNo != 0) {
                        const double limitMs = gc.limiterKmh / 3.6;
                        const double capNow = limiter.throttle(limitMs, speedNow, 0.0, false);
                        const double cap = limiter.throttle(limitMs, speedNow, assistDt, throttle >= capNow);
                        throttle = std::min(throttle, cap);
                    }
                }
                double coupling = 1.0;
                if (g_setup.clutchEnabled && gearNo >= 0 && g_manualActive.load() && g_playerGbPub.load()) {
                    coupling = clutchTransfer(wb::clutchCoupling(clutch,bite,gc.engagement/100.),gc);
                    // Clutch inertia: a dump takes a moment to bite, longer at high revs.
                    static wb::sim::ClutchLag clutchLag;
                    static int64_t lagAt = 0;
                    static unsigned lagDevice = 0;
                    static uint64_t lagDriver = 0;
                    const auto driver = g_driverSession.load();
                    if (lagDevice != g_inputSession || lagDriver != driver) {
                        lagDevice = g_inputSession; lagDriver = driver;
                        lagAt = 0; clutchLag = {};
                    }
                    const auto lagNow = qpcNow();
                    const double top0 = g_topRadS.load(std::memory_order_relaxed);
                    coupling = clutchLag.step(coupling, top0 > 1 ? g_engineRadS.load(std::memory_order_relaxed) / top0 : 0.5,
                        lagAt ? qpcMs(lagNow - lagAt) / 1000.0 : 0.0, gc.clutchInertia / 100.0);
                    lagAt = lagNow;
                    if(gc.stall && g_roadCar.load()) {
                        static wb::city::TakeUp take;
                        static int lastGear=-1;
                        static uint64_t lastDriver=0;
                        coupling=take.step(coupling,assistDt,speedNow,lastGear!=gearNo||lastDriver!=driver);
                        lastDriver=driver;lastGear=gearNo;
                        // The gearbox hook disconnects drive while the clutch is in.
                        throttle=wb::city::freeRev(throttle,clutch,bite,coupling);
                    } else if (clutch < bite || gc.clutchInertia > 0) throttle *= coupling;
                }
                {
                    // Creep: idle pull in 1st, 2nd and reverse with the engine running.
                    const bool canCreep = manualOn && gc.creep && revsKnown && engNow > 30.0 && !g_stalled.load() && !block;
                    static wb::city::Creep idle;
                    const double request=canCreep ? wb::creepThrottle(gearNo,speedNow,brake,coupling,gc.creepStrength/100.) : 0.;
                    const double creep=idle.step(assistDt,gearNo,request,g_hillGrade.load(),brake,
                        !canCreep || clutchIn || shHandbrake || ageMs(now,g_handbrakeAt.load())<100 ||
                        g_menuUiNow.load() || g_airborne.load() || g_hudBlocked.load() || g_neutral.load());
                    g_creeping.store(creep > 0.0, std::memory_order_relaxed);
                    throttle = std::max(throttle, creep);
                    // Hill start (HillPhysics.h): near a standstill uphill the
                    // engine has less to give at the wheels in a taller gear.
                    if (manualOn && !block && gc.hillLoad > 0 && !clutchIn) {
                        const double kg = g_carKg.load(std::memory_order_relaxed);
                        const double mass = kg >= 300 && kg <= 12000 ? std::sqrt(kg / 1450.0) : 1.0;
                        throttle *= wb::hill::labour(gearNo, g_rollGrade.load(std::memory_order_relaxed), coupling,
                                                     std::fabs(speedNow) * 3.6, mass, gc.hillLoad / 100.0);
                    }
                    // Shift cut and blip (no blip when stopped: no road speed to match).
                    static wb::ShiftAssist shifts;
                    if (shifts.onGear(manualOn && !block ? gearNo : -2, now, pedalThrottle, brake, gc.ignitionCut,
                                      gc.autoBlip && speedNow > 3.0) < 0 &&
                        shifts.blippedRecently(now))
                        g_blipAt.store(now);
                    throttle = shifts.apply(throttle, now, brake, coupling);
                    // Launch control.
                    static wb::LaunchControl launch;
                    const auto l = launch.step(now, gc.launch && manualOn, gearNo, speedNow, pedalThrottle, throttle, clutchIn, brake,
                                               revsKnown, engNow, topNow, gc.launchRevs / 100.0);
                    throttle = l.throttle;
                    if (l.changed) {
                        g_launchState.store(static_cast<int>(launch.state));
                        log(launch.state == wb::LaunchState::Armed ? L"Launch control armed: let the clutch (or brake) go to start."
                            : launch.state == wb::LaunchState::Launching ? fmt(L"Launch control: holding %.0f%% of top revs.", gc.launchRevs)
                            : std::wstring(L"Launch control off."));
                    }
                }
                // Clutch shock: a rough release after a gear change (or N into 1st)
                // jolts the wheel, judders the engine and, on the script side,
                // makes the car lurch. A smooth release gives nothing.
                {
                    static wb::shock::Detector shockDet;
                    static uint64_t shockAt = 0;
                    static double shockMag = 0;
                    const bool can = manualOn && g_setup.clutchEnabled && g_playerGbPub.load() && gc.clutchShock > 0 && gc.stall &&
                                     !g_stalled.load() && revsKnown && engNow > 30 && !block;
                    double shock = 0.0;
                    if (!can) shockDet.reset();
                    else shock = shockDet.step(now, wb::clutchCoupling(clutch, bite, gc.engagement / 100.), gearNo, throttle,
                                               gc.engagement < 1.0) * gc.clutchShock / 100.0;
                    if (shock > 0.05) {
                        shockAt = now; shockMag = shock;
                        g_shockMag.store(static_cast<float>(shock)); g_shockAt.store(now);
                        fireJolt(0.4 + 0.6 * shock, 2);
                        if (g_cfg.feelLog) log(fmt(L"Feel: clutch shock %.2f in gear %d (throttle %.0f%%).", shock, gearNo, throttle * 100));
                    }
                    if (shockAt && now - shockAt < 300) throttle *= wb::shock::judder(shockMag, (now - shockAt) / 1000.0);
                }
                if (block) throttle = 0.0;  // Final authority after all assists, before trigger mapping.
                g_driveThrottle.store(static_cast<float>(throttle), std::memory_order_relaxed);
                double rt = throttle, lt = brake;
                bool handbrake = false;
                if (g_manualActive.load(std::memory_order_relaxed) && !g_brakeReverses.load(std::memory_order_relaxed) &&
                    g_playerGbPub.load(std::memory_order_relaxed) && gearNo != -2) {
                    const bool stopped = g_speedMs.load(std::memory_order_relaxed) < 0.4f;
                    const bool reverseGear = gearNo == 0;
                    rt = reverseGear ? 0.0 : throttle;
                    lt = reverseGear ? throttle : 0.0;
                    if (brake > 0.02) {
                        // GTA brakes with the trigger against the motion: LT
                        // while rolling forward, RT while rolling backward
                        // (LT backward is reverse throttle and revs the engine).
                        const bool fresh = ageMs(now, g_forwardAt.load()) < 250;
                        const float fwd = g_forwardMs.load(std::memory_order_relaxed);
                        const bool backward = fresh ? fwd < -0.3f : reverseGear;
                        if (stopped) handbrake = true;           // hold the car, no reverse intent
                        else if (backward) rt = std::max(rt, brake);
                        else lt = std::max(lt, brake);
                    }
                }
                // At rest LT can also start the car in reverse. Preserve
                // braking while rolling, and use the existing stationary hold.
                if (block && std::fabs(g_speedMs.load()) < 0.4f) {
                    rt = lt = 0;
                    handbrake = brake > 0.02;
                }
                // Engine braking: off the throttle in gear with the clutch up.
                if (gc.engineBraking > 0 && g_playerGbPub.load() && revsKnown && !block && !handbrake && gearNo >= 1 && g_manualActive.load() && !g_stalled.load() &&
                    !g_cruiseOn.load() && rt < 0.05) {
                    const double top1 = g_topRadS.load(std::memory_order_relaxed);
                    const double eb = wb::sim::engineBrake(throttle, coupling, gearNo, top1 > 1 ? g_engineRadS.load() / top1 : 0.0,
                                                           g_speedMs.load(std::memory_order_relaxed), gc.engineBraking / 100.0);
                    lt = std::min(1.0, lt + eb);
                }
                g_simRT.store(float(rt),std::memory_order_relaxed);
                g_simLT.store(float(lt),std::memory_order_relaxed);
                g_simCoupling.store(float(coupling),std::memory_order_relaxed);
                g_sdl.setAxis(g_pad, kRightTrigger, wb::pressureToTrigger(rt));
                g_sdl.setAxis(g_pad, kLeftTrigger, wb::pressureToTrigger(lt));
                const int timedGear = g_manualActive.load() ? gearNo : g_gearShown.load();
                // Input check (issue #7): throttle or brake sent, but neither the
                // engine nor the car answers - the game is taking its triggers
                // from another controller. Forward gears only (in reverse the
                // triggers swap), nothing holding the pedals on purpose.
                {
                    static wb::InputWatch watch;
                    static uint64_t watchSession = 0;
                    const auto session = g_driverSession.load();
                    if (watchSession != session) { watch.reset(); watchSession = session; }
                    const bool skip = timedGear <= 0 || block || g_wheelPaused.load() || g_creeping.load() || g_cruiseOn.load() ||
                                      g_limiterOn.load() || g_launchState.load() != 0 || handbrake || g_airborne.load() ||
                                      g_menuOpenNow.load() || (rt > 0.02 && lt > 0.02);
                    const wb::InputProblem problem = watch.step(now, rt, lt, revsKnown, engNow, topNow, speedNow, skip);
                    if (problem != wb::InputProblem::None) {
                        const bool thr = problem == wb::InputProblem::Throttle;
                        log(fmt(L"Input state: gas %.2f brake %.2f clutch %.2f coupling %.2f RT %.2f LT %.2f gear %d linked %d ignition gate %d",
                            double(g_padThrottle.load()),double(g_padBrake.load()),double(clutch),coupling,rt,lt,gearNo,int(g_playerGbPub.load()!=nullptr),int(block)));
                        log(fmt(L"Input check: the %ls goes to the game at %.0f%%, but %ls. The game is probably taking its "
                                L"triggers from another controller: check VODKA > Settings > Controls (PlayStation controller "
                                L"input), and close other wheel or controller tools (another wheel mod, Steam Input, DS4Windows, "
                                L"a G HUB game profile). Steering and clutch can still work, as they don't use the triggers.",
                                thr ? L"throttle" : L"brake", (thr ? rt : lt) * 100.0,
                                thr ? L"the engine and the car don't respond" : L"the car doesn't slow down"));
                        g_inputProblem.store(thr ? 1 : 2);
                    }
                }
                latencyWheel(rt, wb::canTimeThrottle(timedGear, brake, g_playerGbPub.load() != nullptr,
                                                     block || g_wheelPaused.load() || g_creeping.load() ||
                                                     g_cruiseOn.load() || g_launchState.load() != 0), g_driverSession.load());
                for (int b = 0; b < kPadButtonCount; ++b) {
                    const int src = g_live.buttonSource[b];
                    bool down = isDown(src) && !radioUses(src);
                    if (b >= 11) down = down || ((hatPad >> (b - 11)) & 1);  // dpup, dpdown, dpleft, dpright
                    if (b == 0 && (down || shHandbrake)) g_handbrakeAt.store(now);
                    if (b == 0) down = down || handbrake || shHandbrake;   // A: handbrake (also the shifter's)
                    if (b == 0) g_studyHandbrake=down;
                    if (b == 7) g_nitroHeld.store(down);      // left stick: horn / nitro
                    if (b == 8) g_camLookBehind.store(down);  // right stick: look behind (the cockpit camera too)
                    if (b == 4) down = cameraOut.back;
                    if (b == 6) down = cameraOut.start;
                    // The radio's own buttons, on the gamepad: RB, LB and A.
                    if ((b == 10 && radio.send[0]) || (b == 9 && radio.send[1]) || (b == 0 && radio.send[2])) down = true;
                    g_sdl.setButton(g_pad, b, down);
                }
                g_padNeutral = false;
            } else if (!g_padNeutral) {
                writeNeutral();
            }
            // Wheel buttons: published for the menu's button learning; shift
            // and toggle presses while driving.
            uint64_t bits = 0;
            for (int b = 0; b < 64; ++b) if (ws.rgbButtons[b] & 0x80) bits |= (1ull << b);
            // A just-assigned button is ignored until it is released.
            const uint64_t ignore = g_ignoreButtons.load() & bits;
            g_ignoreButtons.store(ignore);
            const uint64_t pressed = bits & ~lastButtons & ~ignore;
            lastButtons = bits;
            g_buttonsDown.store(bits, std::memory_order_relaxed);
            {   // Raw axes and buttons of every device, for the Button test page.
                uint32_t present = 1;
                for (int a = 0; a < 8; ++a) g_devAxis[0][a].store(axisValue(ws, static_cast<AxisId>(a)), std::memory_order_relaxed);
                if (g_pedals) {
                    present |= 2;
                    uint64_t pb = 0;
                    for (int b = 0; b < 64; ++b) if (ps.rgbButtons[b] & 0x80) pb |= 1ull << b;
                    g_pedalButtons.store(pb, std::memory_order_relaxed);
                    for (int a = 0; a < 8; ++a) g_devAxis[1][a].store(axisValue(ps, static_cast<AxisId>(a)), std::memory_order_relaxed);
                }
                for (int k = 0; k < kExtraMax; ++k) if (haveExtra[k]) {
                    present |= 4u << k;
                    for (int a = 0; a < 8; ++a) g_devAxis[2 + k][a].store(axisValue(ss[k], static_cast<AxisId>(a)), std::memory_order_relaxed);
                }
                g_devPresent.store(present, std::memory_order_relaxed);
            }
            if (pressed) {
                int b = 0;
                while (!((pressed >> b) & 1)) ++b;
                g_lastButton.store(b);
                g_lastButtonAt.store(now);
            }
            // Shifter and handbrake buttons: numbers 64 and up (64 per device).
            uint64_t shBits[kButtonBanks]{}, shPressed[kButtonBanks]{};
            for (int k = 0; k < kButtonBanks; ++k) {
                if (haveExtra[k]) for (int b = 0; b < 64; ++b) if (ss[k].rgbButtons[b] & 0x80) shBits[k] |= (1ull << b);
                const uint64_t shIgnore = g_ignoreExtra[k].load() & shBits[k];
                g_ignoreExtra[k].store(shIgnore);
                shPressed[k] = shBits[k] & ~lastShifter[k] & ~shIgnore;
                lastShifter[k] = shBits[k];
                g_extraDown[k].store(shBits[k], std::memory_order_relaxed);
                if (shPressed[k] && !pressed) {
                    int b = 0;
                    while (!((shPressed[k] >> b) & 1)) ++b;
                    g_lastButton.store(64 + 64 * k + b);
                    g_lastButtonAt.store(now);
                }
            }
            auto hit = [pressed, &shPressed, &sharedFn, &radioUses](int button) {
                if (button < 0 || radioUses(button)) return false;
                if (button < kButtonLimit && sharedFn[button] >= 0) return false;   // a shared H / sequential button: decided below
                if (button < 64) return ((pressed >> button) & 1) != 0;
                const int xs = extraSlot(button);
                return xs >= 0 && ((shPressed[xs] >> ((button - 64) % 64)) & 1) != 0;
            };
            // A function's press: its wheel button, or its second button, key or combo.
            auto hitFn = [&](int button, int fn) { return hit(button) || ((vPressed >> fn) & 1) != 0; };
            // H-pattern: the gear the stick sits in (or neutral). A sequential
            // shift (up/down buttons) hands the gear back to sequential shifting.
            {
                if (shifterSession != g_inputSession) {
                    hPattern = {};
                    shifterSession = g_inputSession;
                }
                bool paddle = driving && !g_menuOpenNow.load() &&
                    (hitFn(g_live.gear.upButton, wb::bind::kShiftUp) || hitFn(g_live.gear.downButton, wb::bind::kShiftDown) ||
                     hitFn(g_live.gear.reverseButton, wb::bind::kReverse));
                // Shared buttons: a tap shifts sequentially, a hold is the H gear.
                static wb::overlap::Shared shared;
                uint64_t hBits = bits, hShBits[kButtonBanks];
                for (int k = 0; k < kButtonBanks; ++k) hShBits[k] = shBits[k];
                static uint64_t gearSince = 0;
                bool otherGear = false;
                for (int g = 0; g < 8; ++g) {
                    const int b = g_live.shifterGear[g];
                    if (b < 0 || b >= kButtonLimit) continue;
                    const int xs = extraSlot(b);
                    const bool down = !(sharedFn[b] >= 0 && radioUses(b)) && (b < 64 ? ((bits >> b) & 1) : (xs >= 0 && ((shBits[xs] >> ((b - 64) % 64)) & 1)));
                    bool tap = false;
                    const bool toH = shared.step(b, sharedFn[b] >= 0, down, now, tap);
                    if (sharedFn[b] < 0 && down) otherGear = true;
                    if (!toH) { if (b < 64) hBits &= ~(1ull << b); else if (xs >= 0) hShBits[xs] &= ~(1ull << ((b - 64) % 64)); }
                    if (tap && driving && !g_menuOpenNow.load()) {
                        paddle = true;
                        if (sharedFn[b] == wb::bind::kShiftUp) g_shiftReq.fetch_add(1);
                        else if (sharedFn[b] == wb::bind::kShiftDown) g_shiftReq.fetch_sub(1);
                        else g_reverseReq.fetch_add(1);
                    }
                }
                if (otherGear) { if (!gearSince) gearSince = now; shared.gearHeld(now - gearSince); } else gearSince = 0;
                hPattern.holdMs = 350;   // gate to gate without passing through neutral (DriverInput.h)
                const int hNow = hPattern.sample(now, g_live.shifterGear, hBits, hShBits, haveExtra, paddle);
                g_hGear.store(hNow, std::memory_order_relaxed);
                // What the shifter does, in the log (gear changes and refusals only).
                static int hLogged = -3;
                static uint64_t refusedSeen = 0;
                if (hNow != hLogged && driving) {
                    hLogged = hNow;
                    if (hNow == -2) log(L"Shifter: sequential (Shift up / Shift down).");
                    else if (hNow == -1) log(L"Shifter: neutral.");
                    else if (hNow == 0) log(L"Shifter: reverse.");
                    else log(fmt(L"Shifter: gear %d.", hNow));
                    if (hNow != -2 && !g_manualActive.load())
                        log(L"Shifter: the manual gearbox is off - turn it on (Gearbox & clutch) for the shifter to choose gears.");
                }
                const uint64_t refusedAt = g_refusedAt.load();
                static uint64_t refusedLogAt = 0;
                if (hNow >= 0 && refusedAt != refusedSeen && now - refusedAt < 500 && now - refusedLogAt > 2000) {
                    refusedLogAt = now;
                    log(hNow == 0 ? L"Shifter: reverse waits until the car (nearly) stops."
                                  : fmt(L"Shifter: gear %d waits in neutral - it would over-rev the engine.", hNow));
                }
                refusedSeen = refusedAt;
            }
            // Read the actual key after controller arbitration, including
            // an accessory press that itself returns control to the wheel.
            const int engFn = wb::bind::kCarFirst + kFnEngine;
            const bool vEngine = g_live.binds.any(engFn);
            const int key = g_live.carButton[kFnEngine] >= 0 ? g_live.carButton[kFnEngine] : (vEngine ? 9999 : -1);
            const int slot = extraSlot(key);
            const bool available = vEngine || (key >= 0 && (key < 64 || (slot >= 0 && haveExtra[slot])));
            const uint64_t session = available && live && !calibrating && !g_menuOpenNow.load()
                ? g_driverSession.load() : 0;
            const bool down = available && ((key >= 0 && !radioUses(key) && key < kButtonLimit && ((key < 64 ? bits : (slot >= 0 ? shBits[slot] : 0)) >> (key % 64) & 1)) ||
                                            ((vHeld >> engFn) & 1));
            const bool enginePress = engineKey.sample(session, key, down, hit(key) || ((vPressed >> engFn) & 1));
            g_engineHeld.store(down ? session : 0);
            if (enginePress) {
                if (g_wheelPaused.exchange(false)) g_pauseNotice.store(2);
                g_engineWake.store(wasPausedForPad);
                g_enginePress.store(session);
            }
            if (driving && !g_menuOpenNow.load()) {
                if (hitFn(g_live.gear.upButton, wb::bind::kShiftUp)) g_shiftReq.fetch_add(1);
                if (hitFn(g_live.gear.downButton, wb::bind::kShiftDown)) g_shiftReq.fetch_sub(1);
                if (hitFn(g_live.gear.toggleButton, wb::bind::kGearboxToggle)) g_toggleReq.fetch_add(1);
                if (hitFn(g_live.gear.reverseButton, wb::bind::kReverse)) g_reverseReq.fetch_add(1);
                uint32_t fns = 0;
                for (int f = 0; f < kCarFnCount; ++f)
                    if (f != kFnEngine && f != kFnCruise && f != kFnLimiter && hitFn(g_live.carButton[f], wb::bind::kCarFirst + f)) fns |= 1u << f;
                if (hitFn(g_live.carButton[kFnCruise], wb::bind::kCarFirst + kFnCruise)) g_cruiseToggle.fetch_add(1);
                if (hitFn(g_live.carButton[kFnLimiter], wb::bind::kCarFirst + kFnLimiter)) g_limiterToggle.fetch_add(1);
                if (fns) g_carFnPressed.fetch_or(fns);
            }
            {
                uint32_t held = 0;
                for (int f = 0; f < kCarFnCount; ++f) {
                    const int b = g_live.carButton[f];
                    if (driving && isDown(b) && !radioUses(b)) held |= 1u << f;
                    if (driving && ((vHeld >> (wb::bind::kCarFirst + f)) & 1)) held |= 1u << f;
                }
                g_carFnHeld.store(held);
            }
            if (preview) {
                SetupSample sample;
                sample.at = now;
                sample.session = g_inputSession;
                sample.neutral = calibrating;
                sample.steering = g_pedals ? -1 : static_cast<int>(g_cfg.steeringAxis);
                sample.wheel = wheel;
                sample.axes[0] = g_setup.throttleAxis;
                sample.axes[1] = g_setup.brakeAxis;
                sample.axes[2] = g_setup.clutchEnabled ? static_cast<int>(g_setup.clutchAxis) : -1;
                sample.pressure[0] = static_cast<float>(throttle);
                sample.pressure[1] = static_cast<float>(brake);
                sample.pressure[2] = static_cast<float>(clutch);
                wcsncpy_s(sample.profile, g_setup.profile.c_str(), _TRUNCATE);
                for (int a = 0; a < kAxisIdCount; ++a)
                    sample.raw[a] = axisValue(pedalState, static_cast<AxisId>(a));
                std::lock_guard<std::mutex> lock(g_sampleLock);
                g_sample = sample;
            }
            g_clutchRaw.store(clutchRaw, std::memory_order_relaxed);
            g_clutchPct.store(calibrating ? 0.0f : static_cast<float>(clutch * 100.0), std::memory_order_relaxed);
            g_hasClutch.store(g_setup.clutchEnabled);
            g_pedalsAt.store(driving ? now : 0);
            if (g_cfg.logRawAxes && now - lastRawLog >= 2000) {
                lastRawLog = now;
                log(fmt(L"Raw X=%ld Y=%ld Z=%ld Rx=%ld Ry=%ld Rz=%ld S0=%ld S1=%ld",
                        pedalState.lX, pedalState.lY, pedalState.lZ, pedalState.lRx, pedalState.lRy, pedalState.lRz,
                        pedalState.rglSlider[0], pedalState.rglSlider[1]));
            }
            if (g_ffbAvailable) {
                if (driving && !g_wheelPaused.load() && g_live.ffb.enabled) {
                    const long steer = axisValue(ws, g_cfg.steeringAxis);
                    const bool waves = !g_ffbRunning || now - lastFfb >= kFfbRefreshMs;
                    const bool refresh = g_smoothG920 ? g920.renew(now, steer, g_ffbRunning, g_constantSentAt) : waves;
                    if (waves) lastFfb = now;
                    if (refresh || waves) updateForces(refresh, waves);
                    // Forces fade in over 1 s after getting in, so a wheel
                    // left off center is never yanked.
                    const double fade = std::min(1.0, (now - drivingSince) / 1000.0);
                    const double pull = updateCentering(steer, now, refresh, fade);
                    // Bumps and landings from the script side; a kick on every gear change.
                    const unsigned seq = g_joltSeq.load();
                    if (seq != joltSeen) { joltSeen = seq; if (fade >= 1.0) fireJolt(g_joltEvent.load(), g_joltKind.load()); }
                    const int gear = g_gearShown.load();
                    if (kickGear != -2 && gear >= 0 && gear != kickGear && g_speedMs.load() > 1.5f && fade >= 1.0 &&
                        ageMs(now, g_blipAt.load()) > 300)  // a gear engages (a blipped downshift goes in smoothly)
                        fireJolt(0.55 + 0.45 * g_padThrottle.load(std::memory_order_relaxed), 2);
                    kickGear = gear;
                    // Shifter: a grind when a gear is forced in without the clutch, and a
                    // warning buzz while a downshift waits for the revs to drop.
                    {
                        static uint64_t buzzAt = 0;
                        const uint64_t grindAt = g_grindAt.load(), refusedAt = g_refusedAt.load();
                        const bool grinding = grindAt && now - grindAt < 120;
                        const bool waiting = g_hGear.load() > 0 && refusedAt && now - refusedAt < 120;
                        if (fade >= 1.0 && ((grinding && now - buzzAt > 150) || (waiting && now - buzzAt > 400))) {
                            buzzAt = now;
                            fireJolt(grinding ? 0.75 : 0.4, 3);
                        }
                    }
                    // Runaway guard: a wheel pinned at full lock for 3 s
                    // while centering pulls noticeably means the force is
                    // not doing what it should: switch centering off.
                    const bool pinned = (steer < 1000 || steer > 64535) && pull > 0.15 && !g_centeringDisabled &&
                                        g_csAmount.load() < 0.2;   // full opposite lock in a slide is fine
                    if (!pinned) pinnedSince = 0;
                    else if (!pinnedSince) pinnedSince = now;
                    else if (now - pinnedSince > 3000) {
                        g_centeringDisabled = true;
                        if (g_spring) g_spring->Stop();
                        log(L"Force feedback: the wheel stayed at full lock against the centering force; centering "
                            L"switched off. If the wheel pulled away from center, set Invert=1 in [ForceFeedback].");
                    }
                } else {
                    stopForces();
                    pinnedSince = 0;
                    joltSeen = g_joltSeq.load();
                    kickGear = -2;
                }
            }
        }

        ensureLedThread();
        updateLeds(driving, now);
        pumpMessages();
        // Wake on any controller report. Shorten the fallback only for
        // active polled inputs or a driver that refused event notification.
        const DWORD timeout = !g_wheel ? 100 : (live && !g_polledInputs.empty() ? 4 : 20);
        MsgWaitForMultipleObjects(g_inputEvent ? 1 : 0, g_inputEvent ? &g_inputEvent : nullptr,
                                  FALSE, timeout, QS_ALLINPUT);
    }

    stopLedThread();
    releaseDevices();
    destroyVirtualPad();
    if (g_di) { g_di->Release(); g_di = nullptr; }
    if (g_ownWindow) { DestroyWindow(g_ownWindow); g_ownWindow = nullptr; }
    if (g_inputEvent) { CloseHandle(g_inputEvent); g_inputEvent = nullptr; }
    log(L"Wheel thread ended.");
}

DWORD WINAPI wheelThread(void*) {
    runWheel();
    // Drops the reference taken when the thread started; if ViceHook already
    // let the module go (a reload), this unloads it after the thread is out.
    FreeLibraryAndExitThread(g_module, 0);
}

// ---------------------------------------------------------------------------
// Pause menu and loading screens stop the game's ticks. ViceHook redraws its
// overlay only on a tick, so the last picture (speedometer, telemetry) would
// stay frozen on top of the pause menu. This watcher hides ViceHook's overlay
// window once the ticks stop and shows it again when they come back.
std::vector<HWND> g_pausedOverlays;
HANDLE g_pauseThread{};

BOOL CALLBACK findOverlay(HWND w, LPARAM out) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w)) return TRUE;
    wchar_t cls[64] = L"";
    GetClassNameW(w, cls, 64);
    if (wcscmp(cls, L"ViceHookOverlay") == 0) reinterpret_cast<std::vector<HWND>*>(out)->push_back(w);
    return TRUE;
}

void showPausedOverlays() {
    for (HWND w : g_pausedOverlays) {
        if (!IsWindow(w)) continue;
        // Only over the game in front (not over another program after an alt-tab).
        HWND owner = GetWindow(w, GW_OWNER);
        // Async: ShowWindow on another thread's window waits for that thread,
        // which can stall the game (#4).
        if (!owner || GetForegroundWindow() == owner) ShowWindowAsync(w, SW_SHOWNOACTIVATE);
    }
    g_pausedOverlays.clear();
}

#include "DashLight.inl"

DWORD WINAPI pauseWatch(void*) {
    for (;;) {
        Sleep(50);
        if (supersededByReload()) break;
        const uint64_t beat = g_heartbeat.load();
        if (!beat) continue;
        const uint64_t age = GetTickCount64() - beat;
        sampleLight(age);
        if (g_pausedOverlays.empty()) {
            // 1.5 s: a hitch or streaming stall is shorter; the pause menu stays.
            if (age > 1500 && g_cfg.hud.hideOnPause) {
                EnumWindows(findOverlay, reinterpret_cast<LPARAM>(&g_pausedOverlays));
                for (HWND w : g_pausedOverlays) ShowWindowAsync(w, SW_HIDE);
                if (!g_pausedOverlays.empty()) log(L"Game paused: overlay hidden until it runs again.");
            }
        } else if (age < 150) {
            showPausedOverlays();
            log(L"Game running again: overlay shown.");
        }
    }
    showPausedOverlays();
    FreeLibraryAndExitThread(g_module, 0);
}

void ensurePauseWatch() {
    if (g_pauseThread) return;
    HMODULE self{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&pauseWatch), &self)) return;
    g_pauseThread = CreateThread(nullptr, 0, pauseWatch, nullptr, 0, nullptr);
    if (!g_pauseThread) FreeLibrary(self);
}

void ensureWheelThread() {
    if (g_workerThread) {
        if (WaitForSingleObject(g_workerThread, 0) != WAIT_OBJECT_0) return;
        CloseHandle(g_workerThread);
        g_workerThread = nullptr;
    }
    HMODULE self{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&wheelThread), &self)) return;
    g_workerThread = CreateThread(nullptr, 0, wheelThread, nullptr, 0, nullptr);
    if (!g_workerThread) { FreeLibrary(self); log(L"Could not start the wheel thread."); }
}

// ---------------------------------------------------------------------------
// Manual gearbox. The game's gearbox update (build 1.0.2.1, RVA 0x5199c60;
// facts from Manual 6's SPEC.md by jackonick) runs for every vehicle on the
// physics threads. For the player's gearbox, in manual mode, the hook sets
// the allowed gear range to the held gear for the duration of the call and
// puts the game's range back when it returns; the game's own shifting,
// clutch, torque cut and rev limiter do the rest. The clutch makes the
// drivetrain pass no torque (drive state 3) until the next update.
constexpr uintptr_t kGearboxUpdateRva = 0x5199c60;
const uint8_t kGearboxPrologue[8] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54};
enum : size_t {
    kGbRatios = 0x28, kGbDrive = 0x50, kGbEngaged = 0xc4, kGbWanted = 0xcc, kGbCount = 0xd4,
    kGbHighest = 0xd8, kGbLowest = 0xdc, kGbReverse = 0xe4, kGbFirst = 0xe8,
};
wb::study::Slot gearSlot;
float studyRoad[4]{},studySpin[4]{};
inline int32_t& gbInt(uint8_t* gb, size_t off) { return *reinterpret_cast<int32_t*>(gb + off); }

std::atomic<int> g_hookState{0};          // 0 not installed, 1 installed, -1 refused
uint64_t g_afterStub = 0;
std::atomic<int> g_held{-1};              // the held gear index, -1 = take the engaged one
std::atomic<double> g_overRevLimit{1.15};
wb::HDownshift g_hDownshift;


// Per physics thread: the call in flight (no TLS: a fixed table by thread id).
struct CallSlot {
    std::atomic<DWORD> tid{0};
    uint64_t ret = 0;
    uint8_t* gb = nullptr;
    int32_t hi = 0, lo = 0;
    bool cut = false;  // no drive this update (the game tried to reverse on the brake)
};
CallSlot g_slots[64];
CallSlot* mySlot() {
    const DWORD me = GetCurrentThreadId();
    for (CallSlot& s : g_slots) if (s.tid.load(std::memory_order_relaxed) == me) return &s;
    for (CallSlot& s : g_slots) {
        DWORD none = 0;
        if (s.tid.compare_exchange_strong(none, me)) return &s;
    }
    return nullptr;
}

// The clutch's "no drive" state, put back at the gearbox's next update.
std::atomic<uint8_t*> g_clutchGb{nullptr};
std::atomic<int32_t> g_savedDrive{0};
std::atomic<uint64_t> g_clutchSetAt{0};

// Finding the player's gearbox: the one whose throttle follows ours.
struct GbCandidate { uint8_t* gb; int score; float lastPad; float lastGame = 0; int agree = 0, disagree = 0;
                     uint64_t firstAt = 0, seenAt = 0; int updates = 0;
                     uint64_t regs[8] = {}; bool hasRegs = false; };  // the caller's registers, last update
GbCandidate g_cands[24];
std::atomic_flag g_candLock = ATOMIC_FLAG_INIT;
uint8_t* g_playerGb = nullptr;

std::atomic<uint64_t> g_playerSeenAt{0};
// The gearbox of the car the player just stepped out of: getting back into
// the same car takes it at once instead of finding it again from scratch.
std::atomic<uint8_t*> g_lastCarGb{nullptr};
std::atomic<uint64_t> g_lookingSince{0};   // when the search for this car's gearbox began
std::atomic<const wchar_t*> g_foundHow{nullptr};
std::atomic<uint64_t> g_foundAfterMs{0};

// The car's own object (WheelLink.h): which of the gearbox update caller's
// registers points into it, and where it keeps the car's gearbox pointer.
// Learned once and saved. The hook then takes the gearbox the game gives
// the same car (same object) at once, but only after the link was checked
// on this car (g_ownerOkGb).
std::atomic<bool> g_thunkRegs{false};          // the hook in place saves the caller's registers
std::atomic<int> g_ownerReg{-1};               // 0-7 (rbx, rbp, rsi, rdi, r12-r15), -1 = not known
std::atomic<int> g_ownerOff{0};
std::atomic<uint64_t> g_mineOwner{0};          // that register with the player's gearbox
std::atomic<uint8_t*> g_ownerOkGb{nullptr};    // the player's gearbox the link was checked on
std::atomic<uint64_t> g_lastOwner{0};          // the object of the car the player stepped out of
std::atomic<uint8_t*> g_followedGb{nullptr};   // the gearbox taken as the car's new one
std::atomic<uint64_t> g_followGapMs{0};
std::atomic<uint64_t> g_gbCallAt{0}, g_gbRunSince{0};   // gearbox updates: last one, running since
const wchar_t* const kHowFollowed = L"(the game gave the car a new one)";
std::atomic<uint32_t> g_foundGen{0};           // +1 each time the player's gearbox is (re)found

// For learning, on request of the script thread, filled by the hook under
// g_candLock (it never waits for it): the caller's registers with the
// player's gearbox, and with a few other cars' gearboxes.
std::atomic<bool> g_wantMineRegs{false};
uint8_t* g_mineRegsGb = nullptr;
uint64_t g_mineRegs[8] = {};
constexpr int kOtherMax = 6;
struct OtherRegs { uint8_t* gb; uint64_t regs[8]; };
OtherRegs g_others[kOtherMax];
int g_otherCount = 0;
std::atomic<bool> g_wantOthers{false};
// Probe: does another car's gearbox come with the same register value as ours?
std::atomic<bool> g_probeOn{false};
std::atomic<uint64_t> g_probeVal[8];
std::atomic<int> g_probeClash[8];
std::atomic<int> g_probeOthers{0};

void foundPlayerGearbox(uint8_t* gb, const wchar_t* how) {
    g_playerGb = gb;
    g_playerSeenAt.store(GetTickCount64());
    g_mineOwner.store(0);          // set again by the gearbox's own next update
    g_foundGen.fetch_add(1);
    g_playerGbPub.store(gb);
    // Logged later by the wheel thread: this runs on the game's own thread.
    const uint64_t since = g_lookingSince.exchange(0);
    g_foundAfterMs.store(since ? GetTickCount64() - since : 0);
    g_foundHow.store(how);
}

// Hook: the snapshots and the probe the learning asked for.
void noteRegs(uint8_t* gb, const uint64_t* regs, bool mine) {
    if (mine) {
        if (!g_wantMineRegs.load(std::memory_order_relaxed) || g_candLock.test_and_set(std::memory_order_acquire)) return;
        if (g_wantMineRegs.load(std::memory_order_relaxed)) {
            g_mineRegsGb = gb;
            std::memcpy(g_mineRegs, regs, sizeof(g_mineRegs));
            g_wantMineRegs.store(false, std::memory_order_relaxed);
        }
        g_candLock.clear(std::memory_order_release);
        return;
    }
    if (g_probeOn.load(std::memory_order_relaxed)) {
        g_probeOthers.fetch_add(1, std::memory_order_relaxed);
        for (int j = 0; j < 8; ++j) {
            const uint64_t v = g_probeVal[j].load(std::memory_order_relaxed);
            if (v && regs[j] == v) g_probeClash[j].fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (g_wantOthers.load(std::memory_order_relaxed) && !g_candLock.test_and_set(std::memory_order_acquire)) {
        bool known = false;
        for (int i = 0; i < g_otherCount; ++i) if (g_others[i].gb == gb) { known = true; break; }
        if (!known && g_otherCount < kOtherMax) {
            g_others[g_otherCount].gb = gb;
            std::memcpy(g_others[g_otherCount].regs, regs, sizeof(g_mineRegs));
            if (++g_otherCount == kOtherMax) g_wantOthers.store(false, std::memory_order_relaxed);
        }
        g_candLock.clear(std::memory_order_release);
    }
}

// Hook: true when gb is the player's gearbox, or the one the game just gave
// the same car: the same car object (link checked on this car) while ours
// has been silent for 150 ms. `mine` is the player's gearbox (not null).
bool followPlayerGearbox(uint8_t* gb, uint8_t* mine, uint64_t owner, uint64_t now) {
    if (gb == mine) {
        // Serialize the heartbeat with timeout and replacement decisions.
        // A late report from a previous car must not refresh the new car.
        while (g_candLock.test_and_set(std::memory_order_acquire)) {}
        const bool current = g_playerGb == mine;
        if (current && now >= g_playerSeenAt.load(std::memory_order_relaxed)) {
            g_playerSeenAt.store(now, std::memory_order_relaxed);
            if (owner) g_mineOwner.store(owner, std::memory_order_relaxed);
        }
        g_candLock.clear(std::memory_order_release);
        return current;
    }
    if (!owner || owner != g_mineOwner.load(std::memory_order_relaxed) || g_ownerOkGb.load(std::memory_order_relaxed) != mine)
        return false;
    const uint64_t seen = g_playerSeenAt.load(std::memory_order_relaxed);
    if (now < seen + 150) return false;
    // After a hitch (the whole game stopped, e.g. a slow file write) ours has
    // simply not had its turn yet: only follow once cars have been updating
    // again for 150 ms without it (issue #6 log: right after a menu save the
    // gearbox "followed" belonged to a car 3.6 m away).
    if (ageMs(now, g_gbRunSince.load(std::memory_order_relaxed)) < 150) return false;
    while (g_candLock.test_and_set(std::memory_order_acquire)) {}
    const bool take = g_playerGb == mine && g_playerSeenAt.load() == seen &&
                      g_mineOwner.load() == owner && g_ownerOkGb.load() == mine;
    if (take) {
        g_followGapMs.store(now - seen);
        g_followedGb.store(gb);
        foundPlayerGearbox(gb, kHowFollowed);
        g_mineOwner.store(owner);
    }
    g_candLock.clear(std::memory_order_release);
    return take;
}

bool isPlayerGearbox(uint8_t* gb, float gameThrottle, bool gameHolds, const uint64_t* regs, bool positionOnly=false) {
    {
        const uint64_t t = GetTickCount64();
        const uint64_t last = g_gbCallAt.exchange(t, std::memory_order_relaxed);
        if (ageMs(t, last) > 100) g_gbRunSince.store(t, std::memory_order_relaxed);   // the game had stopped
    }
    const int oj = regs ? g_ownerReg.load(std::memory_order_relaxed) : -1;
    const uint64_t owner = oj >= 0 ? regs[oj] : 0;
    uint8_t* const mine = g_playerGbPub.load(std::memory_order_relaxed);
    if (regs) noteRegs(gb, regs, gb == mine);
    if (mine) return followPlayerGearbox(gb, mine, owner, GetTickCount64());
    // Getting back into the car you just left: the same car object, or (not
    // knowing objects) the same gearbox.
    const uint64_t lastOwner = g_lastOwner.load(std::memory_order_relaxed);
    const bool byOwner = owner && lastOwner;
    if (!positionOnly && (byOwner ? owner == lastOwner : gb == g_lastCarGb.load(std::memory_order_relaxed))) {
        while (g_candLock.test_and_set(std::memory_order_acquire)) {}
        if (!g_playerGb) {
            foundPlayerGearbox(gb, L"again (same car)");
            // By the car's object: checked like a followed gearbox.
            if (byOwner) g_followedGb.store(gb);
        }
        const bool isMine = g_playerGb == gb;
        g_candLock.clear(std::memory_order_release);
        return isMine;
    }
    const double pad = g_driveThrottle.load(std::memory_order_relaxed);
    while (g_candLock.test_and_set(std::memory_order_acquire)) {}
    // Read after taking the lock: every stamp in the table is then <= now.
    const uint64_t now = GetTickCount64();
    GbCandidate* c = nullptr;
    for (GbCandidate& k : g_cands) if (k.gb == gb) { c = &k; break; }
    if (!c) {
        // A free slot, else the car silent the longest (gone or parked), else
        // the lowest score if it is not above 0.
        for (GbCandidate& k : g_cands) if (!k.gb) { c = &k; break; }
        if (!c)
            for (GbCandidate& k : g_cands)
                if (now - k.seenAt > 1000 && (!c || k.seenAt < c->seenAt)) c = &k;
        if (!c) {
            GbCandidate* worst = &g_cands[0];
            for (GbCandidate& k : g_cands) if (k.score < worst->score) worst = &k;
            if (worst->score <= 0) c = worst;
        }
        if (!c) {
            const bool isMine = gb == g_playerGb;
            g_candLock.clear(std::memory_order_release);
            return isMine;
        }
        *c = {gb, 0, -1.0f};
    }
    if (regs) { std::memcpy(c->regs, regs, sizeof(c->regs)); c->hasRegs = true; }
    if(positionOnly){
        // A paused wheel supplies no throttle evidence. Allow only carLinkTick's
        // repeated, unique position match to select a new car.
        if(!c->firstAt)c->firstAt=now;
        c->seenAt=now;
        ++c->updates;
        g_candLock.clear(std::memory_order_release);
        return false;
    }
    // Agreement only counts once our throttle has moved since the last time
    // it counted, so an AI car holding the same steady throttle as the
    // player cannot build up a score; disagreement always counts.
    int evidence = wb::throttleEvidence(pad, gameThrottle, gameHolds);
    c->lastGame = gameThrottle;
    if (!c->firstAt) c->firstAt = now;
    c->seenAt = now;
    ++c->updates;
    if (evidence > 0) ++c->agree; else if (evidence < 0) ++c->disagree;
    if (evidence > 0) {
        if (std::fabs(pad - c->lastPad) < 0.05) evidence = 0;
        else c->lastPad = static_cast<float>(pad);
    }
    c->score = std::clamp(c->score + evidence, -10, 40);
    if (g_lookingSince.load(std::memory_order_relaxed) == 0) g_lookingSince.store(GetTickCount64());
    // Once found, the player's gearbox stays until the player leaves or
    // changes car (forgetPlayerGearbox): the game's own throttle cuts (rev
    // limiter, neutral, clutch, traction) must not lose it mid-drive.
    // Found at 8 (was 10): a partial throttle matching ours four times over (a
    // parked or AI car does not follow our pedal like that).
    if (!g_playerGb && c->score >= 6) foundPlayerGearbox(gb, L"from the throttle");
    // The only car updating at all for 0.75 s, mostly agreeing: it is yours
    // (your own car always updates while you sit in it; this finds it with
    // the pedal at rest, or while the engine is off or starting, when the
    // game's throttle does not follow yours yet).
    if (!g_playerGb && c->updates >= 30 && now - c->firstAt >= 750 && c->agree >= 3 * c->disagree) {
        bool alone = true;
        for (const GbCandidate& k : g_cands)
            if (&k != c && k.gb && now - k.seenAt < 1500) { alone = false; break; }
        if (alone) foundPlayerGearbox(gb, L"(the only car updating)");
    }
    const bool isMine = g_playerGb == gb;
    if (c->score <= -8 && !isMine) *c = {nullptr, 0, -1.0f};
    g_candLock.clear(std::memory_order_release);
    return isMine;
}

// keepForSameCar: the player only stepped out (or the gearbox went silent
// while the car may get a new one); remember the car's object, if the link
// was checked on it, and (keepGearbox) the gearbox itself, for taking the
// same car back at once. A different car forgets both for good.
void forgetPlayerGearboxLocked(bool keepForSameCar, bool keepGearbox) {
    const bool checked = g_playerGb && g_ownerOkGb.load() == g_playerGb;
    g_lastCarGb.store(keepForSameCar && keepGearbox ? g_playerGb : nullptr);
    g_lastOwner.store(keepForSameCar && checked ? g_mineOwner.load() : 0);
    g_mineOwner.store(0);
    g_ownerOkGb.store(nullptr);
    g_followedGb.store(nullptr);
    g_lookingSince.store(0);
    for (GbCandidate& k : g_cands) k = {nullptr, 0, -1.0f};
    g_playerGb = nullptr;
    g_playerGbPub.store(nullptr);
}

void forgetPlayerGearbox(bool keepForSameCar = false) {
    while (g_candLock.test_and_set(std::memory_order_acquire)) {}
    forgetPlayerGearboxLocked(keepForSameCar, true);
    g_candLock.clear(std::memory_order_release);
}

bool forgetStaleGearbox(uint64_t now) {
    constexpr uint64_t staleMs = 2000;
    uint8_t* const mine = g_playerGbPub.load();
    if (!mine || ageMs(now, g_playerSeenAt.load()) <= staleMs) return false;
    // A replacement or a new update can arrive before we take the lock.
    // If busy, leave this check for the next script tick.
    if (g_candLock.test_and_set(std::memory_order_acquire)) return false;
    const bool stale = g_playerGb == mine && ageMs(now, g_playerSeenAt.load()) > staleMs;
    if (stale) forgetPlayerGearboxLocked(true, false);  // remember the owner, not the reused address
    g_candLock.clear(std::memory_order_release);
    return stale;
}

// Where the game calls its gearbox update from (return addresses), logged
// with the code before each call: how the caller finds the gearbox, read
// from the game's own code. A few lock-free slots, each filled once.
std::atomic<uint64_t> g_callSites[8];
uintptr_t g_gameBase = 0;
void noteCallSite(uint64_t ret) {
    for (auto& slot : g_callSites) {
        uint64_t v = slot.load(std::memory_order_relaxed);
        if (v == ret) return;
        if (!v) {
            if (slot.compare_exchange_strong(v, ret) || v == ret) return;
        }
    }
}

// Getting in: which nearby gearboxes update, and how fast their engines
// turn, so the car you are getting into can be told running or parked
// before you sit. Filled by the hook only while the script asks.
struct WatchedGb { uint8_t* gb; uint64_t regs[8]; float engine; uint64_t seenAt; };
WatchedGb g_watch[32];
int g_watchCount = 0;
std::atomic_flag g_watchLock = ATOMIC_FLAG_INIT;
std::atomic<bool> g_watchOn{false};       // the engine probe (research log)
std::atomic<int> g_engineWatch{0};        // the getting-in engine check
void watchGearbox(uint8_t* gb, const uint64_t* regs, float engine) {
    if (g_watchLock.test_and_set(std::memory_order_acquire)) return;   // never wait in the game's thread
    WatchedGb* w = nullptr;
    for (int i = 0; i < g_watchCount; ++i) if (g_watch[i].gb == gb) { w = &g_watch[i]; break; }
    if (!w && g_watchCount < 32) w = &g_watch[g_watchCount++];
    if (!w) {   // full: replace the one silent the longest
        w = &g_watch[0];
        for (int i = 1; i < 32; ++i) if (g_watch[i].seenAt < w->seenAt) w = &g_watch[i];
    }
    if (w) {
        w->gb = gb;
        std::memcpy(w->regs, regs, sizeof(w->regs));
        w->engine = engine;
        w->seenAt = GetTickCount64();
    }
    g_watchLock.clear(std::memory_order_release);
}

// Called by the entry thunk for every vehicle's gearbox update. `regs`: the
// caller's own registers (null with a hook block that does not save them).
void gearCore(wb::hook::Regs* r, const uint64_t* regs) {
    uint8_t* gb = reinterpret_cast<uint8_t*>(r->rcx);
    if (!gb) return;
    noteCallSite(r->ret);
    if (regs && (g_watchOn.load(std::memory_order_relaxed) || g_engineWatch.load(std::memory_order_relaxed) > 0)) {
        float engineNow = 0.0f;
        std::memcpy(&engineNow, wb::hook::stackArg(r, 4), sizeof(engineNow));
        watchGearbox(gb, regs, engineNow);
    }
    // Put back the game's drive state that the clutch/neutral replaced last
    // update, however long ago (the game may have been paused meanwhile).
    if (g_clutchGb.load(std::memory_order_relaxed) == gb) {
        uint8_t* expected = gb;
        if (g_clutchGb.compare_exchange_strong(expected, nullptr) && gbInt(gb, kGbDrive) == 3)
            gbInt(gb, kGbDrive) = g_savedDrive.load();
    }
    if (!g_driving.load(std::memory_order_relaxed)) return;
    if (g_wheelPaused.load(std::memory_order_relaxed)) {
        // Keep position matching and owner telemetry alive even if the driver
        // entered with the controller. Always return before manual gear control.
        if (uint8_t* mine = g_playerGbPub.load(std::memory_order_relaxed)) {
            const int oj = regs ? g_ownerReg.load(std::memory_order_relaxed) : -1;
            if(regs && gb==mine)noteRegs(gb,regs,true);
            followPlayerGearbox(gb, mine, oj >= 0 ? regs[oj] : 0, GetTickCount64());
        } else if(regs && g_roadCar.load(std::memory_order_relaxed)){
            const int count=gbInt(gb,kGbCount),first=gbInt(gb,kGbFirst),engaged=gbInt(gb,kGbEngaged);
            if(count>=2&&count<=16&&first>=0&&first<count&&engaged>=0&&engaged<count)
                isPlayerGearbox(gb,0.f,false,regs,true);
        }
        return;
    }

    const float throttle = wb::hook::savedXmm(r, 1);
    const float top = wb::hook::savedXmm(r, 3);
    float engine = 0.0f;
    std::memcpy(&engine, wb::hook::stackArg(r, 4), sizeof(engine));
    const int engaged = gbInt(gb, kGbEngaged), wanted = gbInt(gb, kGbWanted);
    const int count = gbInt(gb, kGbCount), first = gbInt(gb, kGbFirst), reverse = gbInt(gb, kGbReverse);
    if (count < 2 || count > 16 || first < 0 || first >= count || engaged < 0 || engaged >= count) return;
    const bool gameHolds = engaged != wanted || (top > 0 && engine >= 0.95f * top);
    if (!isPlayerGearbox(gb, throttle, gameHolds, regs)) return;
    if(gearSlot.enabled.load(std::memory_order_relaxed))
        gearSlot.offer({g_driverSession.load(),qpcNow(),reinterpret_cast<uintptr_t>(gb),
            engaged,wanted,count,first,reverse,g_manualActive.load(),engine,top,throttle});
    if (engaged != reverse && engaged >= first) latencyGame(throttle);
    g_engineRadS.store(engine, std::memory_order_relaxed);
    g_topRadS.store(top, std::memory_order_relaxed);
    g_revsAt.store(GetTickCount64(), std::memory_order_relaxed);

    if (!g_manualActive.load(std::memory_order_relaxed)) {
        g_gearShown.store(engaged == reverse ? 0 : (engaged >= first ? engaged - first + 1 : -1), std::memory_order_relaxed);
        return;
    }

    // Self-heal: "no drive" left on the player's gearbox outside a shift, with
    // nothing of ours asking for it, goes back to normal drive (1).
    if (gbInt(gb, kGbDrive) == 3 && engaged == wanted && g_clutchGb.load(std::memory_order_relaxed) != gb)
        gbInt(gb, kGbDrive) = 1;
    g_dgBefore.fetch_add(1, std::memory_order_relaxed);
    g_dgEngaged.store(engaged, std::memory_order_relaxed);
    g_dgWanted.store(wanted, std::memory_order_relaxed);
    g_dgDriveIn.store(gbInt(gb, kGbDrive), std::memory_order_relaxed);
    const int hiGame = gbInt(gb, kGbHighest), loGame = gbInt(gb, kGbLowest);
    if (hiGame < 0 || hiGame >= count || loGame < 0 || loGame >= count) return;
    int held = g_held.load(std::memory_order_relaxed);
    const bool heldValid = (held >= first && held < count) || (reverse >= 0 && held == reverse);
    if (!heldValid) held = std::max(engaged, first);
    const float* ratios = *reinterpret_cast<float* const*>(gb + kGbRatios);
    const bool brakeReverses = g_brakeReverses.load(std::memory_order_relaxed);
    const double speed = g_speedMs.load(std::memory_order_relaxed);
    wb::SeqState st{held, g_neutral.load(std::memory_order_relaxed)};
    const int hGear = g_hGear.load(std::memory_order_relaxed);
    if (hGear != -2) {
        // H-pattern: the gear the stick sits in; nothing engaged is neutral.
        g_shiftReq.store(0);
        wb::SeqState h = st;
        const bool clutchIn = g_clutchIn.load(std::memory_order_relaxed);
        const int target = hGear > 0 ? std::clamp(first + hGear - 1, first, std::max(first, hiGame)) : -1;
        const bool coupled = !st.neutral && !clutchIn && !g_stalled.load(std::memory_order_relaxed) &&
                             st.held == engaged && engaged == wanted;
        // A transient neutral report during the cut must not bypass the
        // road-speed check. Keep the last held forward ratio as fallback.
        const int source = engaged >= first && engaged != reverse ? engaged : held;
        const bool overRev = held >= first && held != reverse &&
            g_hDownshift.refuse(static_cast<uint32_t>(g_driverSession.load(std::memory_order_relaxed)),
                                held, source, target, coupled, ratios, speed, engine, top,
                                g_overRevLimit.load(std::memory_order_relaxed));
        if (hGear < 0) {
            h.neutral = true;
        } else if (hGear == 0) {
            // Reverse only when (nearly) stopped; otherwise it stays in neutral.
            const bool already = !st.neutral && wb::inReverse(st, reverse);
            if (!already && g_clutchToShift.load(std::memory_order_relaxed) && !clutchIn) {
                h.neutral = true;                       // no clutch: it grinds and stays out
                g_grindAt.store(GetTickCount64());
            } else if (reverse >= 0 && (already || std::fabs(speed) <= 1.4)) { h.held = reverse; h.neutral = false; }
            else { h.neutral = true; if (!st.neutral) g_refusedAt.store(GetTickCount64()); }
        } else {
            const bool already = !st.neutral && !wb::inReverse(st, reverse) && st.held == target;
            if (!already && g_clutchToShift.load(std::memory_order_relaxed) && !clutchIn) {
                h.neutral = true;                       // no clutch: it grinds and stays out
                g_grindAt.store(GetTickCount64());
            } else if (!already && overRev) {
                h.neutral = true;
                g_refusedAt.store(GetTickCount64());
            } else {
                h.held = target;
                h.neutral = false;
            }
        }
        st = h;
    } else {
    // Reverse button: straight into R when (nearly) stopped; pressed in R, back to N.
    if (g_reverseReq.exchange(0) > 0 && reverse >= 0) {
        if (!st.neutral && wb::inReverse(st, reverse)) st.neutral = true;
        else if (g_clutchToShift.load(std::memory_order_relaxed) && !g_clutchIn.load(std::memory_order_relaxed)) { st.neutral = true; g_grindAt.store(GetTickCount64()); }
        else if (std::fabs(speed) <= 1.4) { st.held = reverse; st.neutral = false; }
        else g_refusedAt.store(GetTickCount64());
    }
    // Clutch to shift: sequential shifts need the clutch in too, or the gear
    // grinds and stays where it is.
    const bool seqNeedsClutch = g_clutchToShift.load(std::memory_order_relaxed) && !g_clutchIn.load(std::memory_order_relaxed);
    for (int req = g_shiftReq.exchange(0); req != 0; req += (req > 0 ? -1 : 1)) {
        const wb::SeqState next = wb::seqShift(st, req, first, hiGame, reverse);
        if (seqNeedsClutch && (next.neutral != st.neutral || next.held != st.held)) {
            g_grindAt.store(GetTickCount64());
            static uint64_t grindLogAt = 0;
            if (GetTickCount64() - grindLogAt > 3000) { grindLogAt = GetTickCount64(); log(L"Shifter: shift without the clutch - it grinds and stays in gear (Clutch to shift)."); }
            break;
        }
        // Into R only when (nearly) stopped.
        if (wb::inReverse(next, reverse) && !wb::inReverse(st, reverse) && std::fabs(speed) > 1.4) {
            g_refusedAt.store(GetTickCount64());
            break;
        }
        // A real downshift (not into N or R) that would over-rev is refused.
        if (req < 0 && !next.neutral && !wb::inReverse(next, reverse) && ratios && next.held != st.held &&
            wb::overRevs(engine, ratios[engaged], ratios[next.held], top, g_overRevLimit.load(std::memory_order_relaxed))) {
            g_refusedAt.store(GetTickCount64());
            break;
        }
        st = next;
    }
    }
    const bool rev = wb::inReverse(st, reverse);
    // Stock option: stopped, braking, no throttle: back to 1st so the game reverses.
    if (hGear == -2 && brakeReverses && !st.neutral && !rev && st.held > first &&
        wb::dropToFirstForReverse(speed, g_padBrake.load(std::memory_order_relaxed), g_padThrottle.load(std::memory_order_relaxed)))
        st.held = first;
    held = rev ? reverse : std::clamp(st.held, std::max(first, loGame), std::max(first, hiGame));
    g_held.store(held, std::memory_order_relaxed);
    g_dgHeld.store(held, std::memory_order_relaxed);
    g_neutral.store(st.neutral, std::memory_order_relaxed);
    // Shown: the gear we hold. (At the rev limit the game briefly engages the
    // next gear before it is put back, which made the HUD flick 1-2.)
    const int shown = st.neutral ? -1 : (rev ? 0 : held - first + 1);
    g_gearShown.store(shown, std::memory_order_relaxed);
    g_heldGearNo.store(st.neutral ? -1 : (rev ? 0 : held - first + 1), std::memory_order_relaxed);
    g_forwardGears.store(std::max(1, hiGame - first + 1), std::memory_order_relaxed);

    CallSlot* slot = mySlot();
    if (!slot || !g_afterStub) return;
    int lo = 0, hi = 0;
    wb::heldLimits(held, first, loGame, brakeReverses, lo, hi);
    // Brake only brakes: if the game wants reverse while a forward gear is
    // held (brake held when stopped), it gets no drive, so it cannot creep.
    slot->cut = !brakeReverses && !rev && !st.neutral && wanted == reverse && reverse >= 0;
    slot->ret = r->ret;
    slot->gb = gb;
    slot->hi = hiGame;
    slot->lo = loGame;
    gbInt(gb, kGbHighest) = hi;
    gbInt(gb, kGbLowest) = lo;
    r->ret = g_afterStub;
}

// The routines a hook block calls: this version's thunk saves the caller's
// registers; an older block left by an earlier copy (a reload) does not.
void gearBefore(wb::hook::Regs* r) { gearCore(r, wb::hook::calleeSaved(r)); }
void gearBeforeNoRegs(wb::hook::Regs* r) { gearCore(r, nullptr); }

// Called by the after-stub when the player's gearbox update returns.
uint64_t gearAfter() {
    CallSlot* slot = mySlot();
    uint8_t* gb = slot->gb;
    gbInt(gb, kGbHighest) = slot->hi;
    gbInt(gb, kGbLowest) = slot->lo;
    if ((g_clutchIn.load(std::memory_order_relaxed) || g_neutral.load(std::memory_order_relaxed) ||
         g_stalled.load(std::memory_order_relaxed) || slot->cut) &&
        g_manualActive.load(std::memory_order_relaxed)) {
        // Never remember our own "no drive" as the game's value.
        const int32_t current = gbInt(gb, kGbDrive);
        if (current != 3) g_savedDrive.store(current);
        else if (g_savedDrive.load() == 3 || g_savedDrive.load() == 0) g_savedDrive.store(1);
        g_clutchSetAt.store(GetTickCount64());
        gbInt(gb, kGbDrive) = 3;  // no torque to the wheels: the engine revs free
        g_clutchGb.store(gb);
    }
    g_dgAfter.fetch_add(1, std::memory_order_relaxed);
    g_dgDriveOut.store(gbInt(gb, kGbDrive), std::memory_order_relaxed);
    slot->gb = nullptr;
    return slot->ret;
}

uint8_t* allocateNear(uintptr_t target, size_t size) {
    const uintptr_t granularity = 0x10000;
    const uintptr_t aligned = target & ~(granularity - 1);
    for (uintptr_t d = granularity; d < 0x70000000; d += granularity) {
        for (uintptr_t at : {aligned - d, aligned + d}) {
            void* p = VirtualAlloc(reinterpret_cast<void*>(at), size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (p) return static_cast<uint8_t*>(p);
        }
    }
    return nullptr;
}

bool installGearHook() {
    if (g_hookState.load() == 1) return true;
    if (g_hookState.load() == -1) return false;
    auto fail = [](const std::wstring& why) { log(L"Gearbox: " + why); g_hookState.store(-1); return false; };
    HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
    auto gameBase = hook ? proc<GetGameBase>(hook, "getGameBase") : nullptr;
    const uintptr_t base = gameBase ? reinterpret_cast<uintptr_t>(gameBase()) : 0;
    if (!base) return fail(L"the game's address is unknown; manual gearbox unavailable.");
    g_gameBase = base;
    const uintptr_t entry = base + kGearboxUpdateRva;
    if (entry % 8) return fail(L"unexpected function alignment; manual gearbox unavailable.");
    uint8_t now[8];
    std::memcpy(now, reinterpret_cast<const void*>(entry), 8);

    const bool fresh = std::memcmp(now, kGearboxPrologue, 8) == 0;
    uint8_t* existing = nullptr;
    if (!fresh) {
        // Already hooked by an earlier copy of this plugin (an Insert reload)?
        const uint64_t target = wb::hook::jumpTarget(entry, now);
        auto* block = target ? reinterpret_cast<uint8_t*>(target - wb::hook::kBlockCodeOffset) : nullptr;
        MEMORY_BASIC_INFORMATION mbi{};
        uint64_t magic = 0;
        if (block && VirtualQuery(block, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT &&
            mbi.Protect == PAGE_EXECUTE_READWRITE)
            std::memcpy(&magic, block, 8);
        if (magic != wb::hook::kBlockMagic)
            return fail(fmt(L"the game's gearbox code is not what build 1.0.2.1 has (%02X %02X %02X %02X ...); "
                            L"another mod may hook it. Manual gearbox unavailable.", now[0], now[1], now[2], now[3]));
        existing = block;
    }

    // This copy's after-stub (each plugin copy keeps its own).
    auto stub = wb::hook::afterStub(reinterpret_cast<uint64_t>(&gearAfter));
    auto* stubMem = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    if (!stubMem) return fail(L"no memory for the hook.");
    std::memcpy(stubMem, stub.data(), stub.size());
    FlushInstructionCache(GetCurrentProcess(), stubMem, stub.size());
    g_afterStub = reinterpret_cast<uint64_t>(stubMem);

    // Keep this copy loaded for good: the game's threads call into it from now on.
    HMODULE pinned{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                       reinterpret_cast<LPCWSTR>(&gearBefore), &pinned);
    const uint64_t routine = reinterpret_cast<uint64_t>(&gearBefore);

    if (existing) {
        auto* slot = reinterpret_cast<std::atomic<uint64_t>*>(existing + wb::hook::kBlockRoutineOffset);
        const int layout = wb::hook::thunkLayout(existing + wb::hook::kBlockCodeOffset);
        if (layout == 2) {
            slot->store(routine);
            g_thunkRegs.store(true);
            log(L"Gearbox: took over the hook left by an earlier copy (reload).");
            g_hookState.store(1);
            return true;
        }
        // An older block: calls already in it get the routine that does not
        // read the caller's registers (it does not save them).
        slot->store(reinterpret_cast<uint64_t>(&gearBeforeNoRegs));
        if (layout != 1) {
            log(L"Gearbox: took over the hook left by an earlier copy (reload; unknown version, car link off).");
            g_hookState.store(1);
            return true;
        }
        // A copy from before the car link: put this version's hook in front
        // of it (the old block stays in place for calls already in it).
        log(L"Gearbox: the hook left by an earlier copy (reload) is from an older version; replacing it.");
    }
    // Replacing an older hook: if the new one cannot be put in place, the
    // older one keeps working (with this copy's routine), only without the car link.
    auto failNew = [&](const std::wstring& why) {
        if (!existing) return fail(why);
        log(L"Gearbox: could not replace the earlier hook (" + why + L"); keeping it (car link off).");
        g_hookState.store(1);
        return true;
    };

    uint8_t* block = allocateNear(entry, 4096);
    if (!block) return failNew(L"no memory near the game's code for the hook.");
    std::memcpy(block, &wb::hook::kBlockMagic, 8);
    std::memcpy(block + wb::hook::kBlockRoutineOffset, &routine, 8);
    auto thunk = wb::hook::entryThunk(reinterpret_cast<uint64_t>(block), kGearboxPrologue, 8, entry + 8);
    std::memcpy(block + wb::hook::kBlockCodeOffset, thunk.data(), thunk.size());
    FlushInstructionCache(GetCurrentProcess(), block, 4096);
    uint8_t jump[8];
    if (!wb::hook::entryJump(entry, reinterpret_cast<uint64_t>(block + wb::hook::kBlockCodeOffset), jump))
        return failNew(L"hook memory out of reach.");
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(entry), 8, PAGE_EXECUTE_READWRITE, &old))
        return failNew(L"could not unprotect the game's code.");
    // One aligned 8-byte write: no thread ever sees half a jump.
    LONG64 value;
    std::memcpy(&value, jump, 8);
    InterlockedExchange64(reinterpret_cast<volatile LONG64*>(entry), value);
    VirtualProtect(reinterpret_cast<void*>(entry), 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(entry), 8);
    g_thunkRegs.store(true);
    log(fmt(L"Gearbox: hooked the game's gearbox at game+0x%llX.", static_cast<unsigned long long>(kGearboxUpdateRva)));
    g_hookState.store(1);
    return true;
}

// ---------------------------------------------------------------------------
// Car link (script thread). Learns from the gearbox update's caller the car's
// own object, which holds its gearbox, and where the car's position is
// (WheelLink.h); checks what was learned on each new gearbox; recognises a
// car by its position at its gearbox's first update. Game memory is read
// only with ReadProcessMemory: an address that is gone fails, never crashes.
bool readGame(uint64_t addr, void* out, size_t n, void*) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), out, n, &got) && got == n;
}

struct CarLink {
    wb::link::Mem mem{&readGame, nullptr};
    bool loaded = false, offLogged = false;
    // The latest look at the caller's registers with the player's gearbox.
    uint8_t* snapGb = nullptr;
    uint64_t snapRegs[8] = {};
    uint64_t snapAt = 0, askedAt = 0;
    uint64_t othersAt = 0;          // other cars' registers: collected since
    // Learning the car's object.
    struct OwnerHit { int reg, off; };
    std::vector<OwnerHit> ownerHits;
    int ownerStage = 0, ownerFails = 0, ownerTries = 0;
    uint64_t ownerStageAt = 0, ownerNext = 0;
    uint8_t* ownerGb = nullptr;
    uint64_t ownerRegs[8] = {};
    // Checking it on each gearbox found (by find, not address: the game reuses addresses).
    uint32_t ownerCheckedGen = 0;
    int ownerBad = 0;
    bool ownerOkLogged = false;
    // The car's position.
    wb::link::PosPath path;
    std::vector<wb::link::PosPath> posHits;
    int posStage = 0, posFails = 0, pathBad = 0;
    uint64_t stillSince = 0, posNext = 0, posStageAt = 0, lastTick = 0;
    uint32_t pathCheckedGen = 0, farCheckedGen = 0;
    bool readsOk = true;
    int sitesLogged = 0;
    bool pathOkLogged = false;
    uint8_t* scanGb = nullptr;
    uint64_t scanRegs[8] = {};
    float scanPos[3] = {}, lastStop[3] = {};
    int scanReg = 0;
    size_t scanNext = 0;
    std::vector<std::pair<int, uint64_t>> scanPtrs;  // (offset from the register, pointer found there)
    // Require two distinct updates from the same candidate, even when the
    // script runs faster than physics or the game reuses a gearbox address.
    uint8_t* posMatch = nullptr;
    uint64_t posMatchFirstAt = 0;
    int posMatchUpdates = 0;
};
CarLink g_link;
// Learned on build 1.0.2.1 and checked on other cars (2026-12-19).
const wchar_t* const kDefaultGearboxLink = L"r14+0x2A8";
const wchar_t* const kDefaultCarPositionLink = L"r14+0x290";

// Other cars' registers: a new collection when the last one is 10 s old.
void askOthers(CarLink& L, uint64_t now, bool restart = false) {
    if (!restart && L.othersAt && now - L.othersAt < 10000) return;
    while (g_candLock.test_and_set(std::memory_order_acquire)) {}
    g_otherCount = 0;
    g_candLock.clear(std::memory_order_release);
    g_wantOthers.store(true);
    L.othersAt = now;
}
std::vector<OtherRegs> takeOthers() {
    std::vector<OtherRegs> out;
    while (g_candLock.test_and_set(std::memory_order_acquire)) {}
    out.assign(g_others, g_others + g_otherCount);
    g_candLock.clear(std::memory_order_release);
    return out;
}

// Other cars whose own register value (not ours) holds their gearbox at reg + off.
int ownerSupport(const CarLink& L, const std::vector<OtherRegs>& others, int reg, int off, uint64_t ours) {
    int n = 0;
    for (const OtherRegs& o : others) {
        const uint64_t v = o.regs[reg];
        uint64_t held = 0;
        if (v != ours && wb::link::plausiblePtr(v) && L.mem.get(v + static_cast<int64_t>(off), &held, 8) &&
            held == reinterpret_cast<uint64_t>(o.gb))
            ++n;
    }
    return n;
}

// Other cars for which the path gives a position of their own: in the
// world, away from the player's car, and different from each other.
int pathSupport(const CarLink& L, const std::vector<OtherRegs>& others, const wb::link::PosPath& p, const float mine[3]) {
    struct P3 { float v[3]; };
    std::vector<P3> seen;
    for (const OtherRegs& o : others) {
        P3 q;
        if (!wb::link::evalPath(L.mem, o.regs, p, q.v) || wb::link::dist3(q.v, mine) < 1.5f) continue;
        bool same = false;
        for (const P3& s : seen) if (wb::link::dist3(s.v, q.v) < 0.5f) { same = true; break; }
        if (!same) seen.push_back(q);
    }
    return static_cast<int>(seen.size());
}

// Simpler first: right at the register, then the nearest places.
bool betterPath(const wb::link::PosPath& a, const wb::link::PosPath& b) {
    if (a.depth != b.depth) return a.depth < b.depth;
    return std::abs(a.a) + std::abs(a.b) < std::abs(b.a) + std::abs(b.b);
}

void addPosHit(CarLink& L, const wb::link::PosPath& p) {
    if (L.posHits.size() >= 256) return;
    for (const auto& h : L.posHits) if (h == p) return;
    L.posHits.push_back(p);
}

void stopProbe() {
    g_probeOn.store(false);
    for (auto& v : g_probeVal) v.store(0);
}

// The car's object: which register leads to the player's gearbox, checked
// with other cars (their own value, never ours; theirs holds their gearbox).
void learnOwner(CarLink& L, uint8_t* mine, bool fresh, uint64_t now) {
    if (L.ownerStage == 0) {
        if (!fresh || now < L.ownerNext) return;
        L.ownerHits.clear();
        for (int j = 0; j < 8; ++j) {
            const uint64_t v = L.snapRegs[j];
            if (!wb::link::plausiblePtr(v)) continue;
            std::vector<int> offs;
            wb::link::findQword(L.mem, v, 0x4000, reinterpret_cast<uint64_t>(mine), offs);
            for (int off : offs) if (L.ownerHits.size() < 32) L.ownerHits.push_back({j, off});
        }
        if (L.ownerHits.empty()) {
            L.ownerNext = now + 5000;
            if (++L.ownerFails == 3)
                log(L"Car link: no register of the game's caller leads to the gearbox (cars are found by throttle).");
            return;
        }
        L.ownerGb = mine;
        std::memcpy(L.ownerRegs, L.snapRegs, sizeof(L.ownerRegs));
        for (int j = 0; j < 8; ++j) { g_probeVal[j].store(0); g_probeClash[j].store(0); }
        for (const auto& h : L.ownerHits) g_probeVal[h.reg].store(L.ownerRegs[h.reg]);
        g_probeOthers.store(0);
        g_probeOn.store(true);
        askOthers(L, now, true);
        L.ownerStage = 1;
        L.ownerStageAt = now;
        L.ownerNext = now + 1500;
        if (++L.ownerTries <= 3) {
            std::wstring where;
            for (size_t i = 0; i < L.ownerHits.size() && i < 6; ++i)
                where += (i ? L", " : L"") + wb::link::regOff(L.ownerHits[i].reg, L.ownerHits[i].off);
            log(fmt(L"Car link: %d place(s) lead to the gearbox (%ls); checking them on other cars.",
                    static_cast<int>(L.ownerHits.size()), where.c_str()));
        }
        return;
    }
    // Stage 1: the same gearbox, other cars' updates for at least 1.5 s;
    // looked at twice a second.
    if (mine != L.ownerGb) { stopProbe(); L.ownerStage = 0; L.ownerNext = now + 1000; return; }
    if (now < L.ownerNext || !fresh) return;
    L.ownerNext = now + 500;
    const int othersSeen = g_probeOthers.load();
    const std::vector<OtherRegs> others = takeOthers();
    int best = -1, bestSupport = 0;
    for (size_t i = 0; i < L.ownerHits.size(); ++i) {
        const auto& h = L.ownerHits[i];
        const uint64_t v = L.ownerRegs[h.reg];
        uint64_t held = 0;
        // Ours: the same value at every update, still holding the gearbox,
        // and never the value of another car's update.
        if (L.snapRegs[h.reg] != v || !L.mem.get(v + static_cast<int64_t>(h.off), &held, 8) ||
            held != reinterpret_cast<uint64_t>(mine) || g_probeClash[h.reg].load() != 0)
            continue;
        const int support = ownerSupport(L, others, h.reg, h.off, v);
        if (best < 0 || support > bestSupport ||
            (support == bestSupport && std::abs(h.off) < std::abs(L.ownerHits[best].off))) {
            best = static_cast<int>(i);
            bestSupport = support;
        }
    }
    if (best < 0) {
        stopProbe();
        L.ownerStage = 0;
        L.ownerNext = now + 5000;
        log(L"Car link: those places did not hold (they change, or other cars share them); trying again.");
        return;
    }
    if (bestSupport >= 2 && othersSeen >= 30) {
        const auto h = L.ownerHits[best];
        stopProbe();
        L.ownerStage = 0;
        g_ownerOff.store(h.off);
        g_mineOwner.store(L.ownerRegs[h.reg]);
        g_ownerOkGb.store(mine);          // checked on this car just now
        g_ownerReg.store(h.reg);          // last: the hook starts using it
        L.ownerCheckedGen = g_foundGen.load();
        L.ownerBad = 0;
        L.ownerOkLogged = true;
        iniWrite(L"Learned", L"GearboxLink", wb::link::regOff(h.reg, h.off).c_str(), iniFile().c_str());
        log(fmt(L"Car link: learned: %ls holds the car's gearbox (checked on this car and %d others). "
                L"A new gearbox the game gives your car is now followed at once.",
                wb::link::regOff(h.reg, h.off).c_str(), bestSupport));
        return;
    }
    if (now - L.ownerStageAt > 20000) {
        stopProbe();
        L.ownerStage = 0;
        L.ownerNext = now + 10000;
        if (L.ownerTries <= 3)
            log(fmt(L"Car link: not confirmed yet (other cars: %d updates, %d checked); trying again.", othersSeen, bestSupport));
    }
}

// Where the car's position is: looked for while standing still, kept if it
// holds at a later stop (3 m or more away, any car) and gives other cars a
// position of their own.
void learnPosition(CarLink& L, uint8_t* mine, bool fresh, bool still, const float* pos, uint64_t now) {
    using namespace wb::link;
    switch (L.posStage) {
    case 0:
        if (!fresh || !still || !pos || now < L.posNext) return;
        L.scanGb = mine;
        std::memcpy(L.scanRegs, L.snapRegs, sizeof(L.scanRegs));
        std::memcpy(L.scanPos, pos, sizeof(L.scanPos));
        L.scanReg = 0;
        L.scanNext = 0;
        L.scanPtrs.clear();
        L.posHits.clear();
        L.posStage = 1;
        return;
    case 1: {
        // A little each tick, while the car stands exactly where it was.
        if (!still || !pos || mine != L.scanGb || dist3(pos, L.scanPos) > 0.02f) {
            L.posStage = 0;
            L.posNext = now + 2000;
            return;
        }
        if (L.scanReg >= 8) { L.posStage = 2; return; }
        const uint64_t v = L.scanRegs[L.scanReg];
        if (!plausiblePtr(v)) { ++L.scanReg; L.scanNext = 0; L.scanPtrs.clear(); return; }
        if (L.scanNext == 0 && L.scanPtrs.empty()) {
            // At the register itself, and the pointers near it (each once).
            std::vector<int> offs;
            findPos(L.mem, v, -0x4000, 0x4000, L.scanPos, 0.02f, offs);
            for (int a : offs) addPosHit(L, {L.scanReg, 0, a, 0});
            forEachRun(L.mem, v, -0x800 - static_cast<int>(v & 7), 0x800, [&](int off, const uint8_t* p, int n) {
                for (int k = 0; k + 8 <= n; k += 8) {
                    uint64_t q;
                    std::memcpy(&q, p + k, 8);
                    if (plausiblePtr(q)) L.scanPtrs.push_back({off + k, q});
                }
            });
            std::stable_sort(L.scanPtrs.begin(), L.scanPtrs.end(), [](const auto& x, const auto& y) {
                return x.second != y.second ? x.second < y.second : std::abs(x.first) < std::abs(y.first);
            });
            L.scanPtrs.erase(std::unique(L.scanPtrs.begin(), L.scanPtrs.end(),
                                         [](const auto& x, const auto& y) { return x.second == y.second; }),
                             L.scanPtrs.end());
            if (L.scanPtrs.empty()) ++L.scanReg;
            return;
        }
        const size_t end = std::min(L.scanPtrs.size(), L.scanNext + 24);
        for (; L.scanNext < end; ++L.scanNext) {
            const auto& pq = L.scanPtrs[L.scanNext];
            std::vector<int> offs;
            findPos(L.mem, pq.second, -0x100, 0x1000, L.scanPos, 0.02f, offs);
            for (int b : offs) addPosHit(L, {L.scanReg, 1, pq.first, b});
        }
        if (L.scanNext >= L.scanPtrs.size()) { ++L.scanReg; L.scanNext = 0; L.scanPtrs.clear(); }
        return;
    }
    case 2:
        if (L.posHits.empty()) {
            L.posStage = 0;
            L.posNext = now + 30000;
            if (++L.posFails == 2)
                log(L"Car link: the car's position was not found from the game's registers (new cars are found by throttle).");
            return;
        }
        std::memcpy(L.lastStop, L.scanPos, sizeof(L.lastStop));
        log(fmt(L"Car link: %d place(s) hold the car's position (first: %ls); checking them at your next stop and on other cars.",
                static_cast<int>(L.posHits.size()), pathText(L.posHits[0]).c_str()));
        L.posStage = 3;
        L.posStageAt = now;
        return;
    case 3: {
        if (!fresh || !still || !pos || dist3(pos, L.lastStop) < 3.0f) return;
        std::vector<PosPath> keep;
        for (const PosPath& h : L.posHits) {
            float q[3];
            if (evalPath(L.mem, L.snapRegs, h, q) && dist3(q, pos) < 0.05f) keep.push_back(h);
        }
        L.posHits.swap(keep);
        if (L.posHits.empty()) {
            L.posStage = 0;
            L.posNext = now + 30000;
            log(L"Car link: those places did not hold at the next stop; looking again later.");
            return;
        }
        // The simplest 64 are plenty.
        std::stable_sort(L.posHits.begin(), L.posHits.end(), betterPath);
        if (L.posHits.size() > 64) L.posHits.resize(64);
        std::memcpy(L.lastStop, pos, sizeof(L.lastStop));
        askOthers(L, now, true);
        L.posStage = 4;
        L.posStageAt = now;
        L.posNext = now + 1000;
        return;
    }
    case 4: {
        // Once a second: other cars' registers come in as they update.
        if (!pos || now < L.posNext) return;
        L.posNext = now + 1000;
        const std::vector<OtherRegs> others = takeOthers();
        const PosPath* best = nullptr;
        int bestSupport = 0;
        for (const PosPath& h : L.posHits) {
            const int support = pathSupport(L, others, h, pos);
            if (!best || support > bestSupport || (support == bestSupport && betterPath(h, *best))) {
                best = &h;
                bestSupport = support;
            }
        }
        if (best && bestSupport >= 2) {
            L.path = *best;
            L.posStage = 0;
            L.pathCheckedGen = g_foundGen.load();
            L.pathOkLogged = true;
            iniWrite(L"Learned", L"CarPositionLink", pathText(L.path).c_str(), iniFile().c_str());
            log(fmt(L"Car link: learned where the car's position is (%ls; checked at two stops and on %d other cars). "
                    L"New cars are now recognised as soon as their gearbox starts.",
                    pathText(L.path).c_str(), bestSupport));
        } else if (now - L.posStageAt > 15000) {
            askOthers(L, now, true);   // too few other cars around so far: collect again
            L.posStageAt = now;
        }
        return;
    }
    }
}

// Wheel research (records, changes nothing; [Debug] WheelResearch=1): once
// the car moves, 45 s at 10 Hz of the car's own object (the car link's
// register, -0x1000..+0x7000) and the first 0x600 bytes behind each pointer
// near it, with speed, steering, throttle, brake, engine and gear, into
// WheelBridge\research\wheels-*.bin. Read offline to find the wheels.
// Format (little endian): "WBWR", u32 version 1, i32 blockFrom, u32 blockLen,
// u32 ptrLen; then samples: "SMPL", u32 tMs, f32 speed, steer, throttle,
// brake, engineRadS, i32 gear, u64 object, u64 gearbox, f32 pos[3],
// u8 block[blockLen], u32 n, n x {i32 slot offset, u64 pointer, u8 bytes[ptrLen]}.
// Unreadable bytes are zeros.
void wheelResearch(CarLink& L, bool fresh, uint64_t now) {
    static FILE* f = nullptr;
    static uint64_t startAt = 0, lastAt = 0;
    static int samples = 0, recordings = 0;
    static bool done = false;
    static uint64_t doneObj = 0;
    static std::vector<int> slots;
    static std::wstring path;
    constexpr int kFrom = -0x1000, kLen = 0x8000, kPtrLen = 0x600, kSlotSpan = 0x1000, kMaxPtrs = 96;
    if (!g_cfg.wheelResearch) return;
    const int oreg = g_ownerReg.load();
    if (oreg < 0 || !fresh) return;
    const uint64_t obj = L.snapRegs[oreg];
    if (!wb::link::plausiblePtr(obj)) return;
    // One recording per car (a different car starts a new one), 4 per session.
    if (done) {
        if (obj == doneObj || recordings >= 4) return;
        done = false;
        samples = 0;
        slots.clear();
    }
    auto readZero = [&](uint64_t at, uint8_t* out, int n) {
        std::memset(out, 0, static_cast<size_t>(n));
        wb::link::forEachRun(L.mem, at, 0, n, [&](int off, const uint8_t* p, int len) { std::memcpy(out + off, p, static_cast<size_t>(len)); });
    };
    if (!f) {
        if (std::fabs(g_speedMs.load()) < 1.0f) return;   // start once the car moves
        CreateDirectoryW((g_dir + L"WheelBridge").c_str(), nullptr);
        CreateDirectoryW((g_dir + L"WheelBridge\\research").c_str(), nullptr);
        SYSTEMTIME st;
        GetLocalTime(&st);
        path = g_dir + fmt(L"WheelBridge\\research\\wheels-%04d%02d%02d-%02d%02d%02d.bin", st.wYear, st.wMonth, st.wDay,
                           st.wHour, st.wMinute, st.wSecond);
        f = _wfopen(path.c_str(), L"wb");
        if (!f) { done = true; log(L"Wheel research: could not create " + path + L"."); return; }
        // The pointer slots near the object, fixed for the whole recording.
        std::vector<uint8_t> around(2 * kSlotSpan);
        readZero(obj - kSlotSpan, around.data(), 2 * kSlotSpan);
        std::vector<uint64_t> seen;
        for (int k = 0; k + 8 <= 2 * kSlotSpan && static_cast<int>(slots.size()) < kMaxPtrs; k += 8) {
            uint64_t q;
            std::memcpy(&q, around.data() + k, 8);
            if (!wb::link::plausiblePtr(q) || std::find(seen.begin(), seen.end(), q) != seen.end()) continue;
            seen.push_back(q);
            slots.push_back(k - kSlotSpan);
        }
        const uint32_t version = 1, len = kLen, ptrLen = kPtrLen;
        const int32_t from = kFrom;
        std::fwrite("WBWR", 1, 4, f);
        std::fwrite(&version, 4, 1, f);
        std::fwrite(&from, 4, 1, f);
        std::fwrite(&len, 4, 1, f);
        std::fwrite(&ptrLen, 4, 1, f);
        startAt = now;
        log(L"Wheel research: recording 45 s to " + path +
            L". Drive: straight, a few turns, a hard brake, a burnout or a drift, and a stop.");
    }
    if (now - lastAt < 100) return;
    lastAt = now;
    float pos[3] = {0, 0, 0};
    if (L.path.valid()) wb::link::evalPath(L.mem, L.snapRegs, L.path, pos);
    const uint32_t t = static_cast<uint32_t>(now - startAt);
    const float sig[5] = {g_speedMs.load(), g_steerNorm.load(), g_driveThrottle.load(), g_padBrake.load(), g_engineRadS.load()};
    const int32_t gear = g_heldGearNo.load();
    const uint64_t gb = reinterpret_cast<uint64_t>(L.snapGb);
    std::fwrite("SMPL", 1, 4, f);
    std::fwrite(&t, 4, 1, f);
    std::fwrite(sig, 4, 5, f);
    std::fwrite(&gear, 4, 1, f);
    std::fwrite(&obj, 8, 1, f);
    std::fwrite(&gb, 8, 1, f);
    std::fwrite(pos, 4, 3, f);
    static std::vector<uint8_t> block(kLen), behind(kPtrLen);
    readZero(obj + kFrom, block.data(), kLen);
    std::fwrite(block.data(), 1, block.size(), f);
    const uint32_t n = static_cast<uint32_t>(slots.size());
    std::fwrite(&n, 4, 1, f);
    for (int slot : slots) {
        uint64_t q = 0;
        L.mem.get(obj + static_cast<int64_t>(slot), &q, 8);
        if (wb::link::plausiblePtr(q)) readZero(q, behind.data(), kPtrLen);
        else std::fill(behind.begin(), behind.end(), 0);
        const int32_t s32 = slot;
        std::fwrite(&s32, 4, 1, f);
        std::fwrite(&q, 8, 1, f);
        std::fwrite(behind.data(), 1, behind.size(), f);
    }
    ++samples;
    if (now - startAt >= 45000) {
        std::fclose(f);
        f = nullptr;
        done = true;
        doneObj = obj;
        ++recordings;
        log(fmt(L"Wheel research: done, %d samples in ", samples) + path + L". Another car starts a new recording.");
    }
}

void loadCarLink() {
    CarLink& L = g_link;
    if (!L.loaded) {
        L.loaded = true;
        // Reading memory works here at all (or nothing below can be learned).
        static const uint64_t probe = 0x4B4E494C52414300ull;
        uint64_t back = 0;
        L.readsOk = L.mem.get(reinterpret_cast<uint64_t>(&probe), &back, 8) && back == probe;
        if (!L.readsOk) log(L"Car link: off (reading game memory does not work here).");
        // Saved values win; with none saved, the ones learned on build
        // 1.0.2.1 (checked on every car all the same). "none" = relearn.
        int reg = -1, off = 0;
        std::wstring owner = iniString(L"Learned", L"GearboxLink", L"");
        if (owner.empty()) owner = kDefaultGearboxLink;
        if (wb::link::parseOwner(owner, reg, off)) {
            g_ownerOff.store(off);
            g_ownerReg.store(reg);
        }
        wb::link::PosPath p;
        std::wstring where = iniString(L"Learned", L"CarPositionLink", L"");
        if (where.empty()) where = kDefaultCarPositionLink;
        if (wb::link::parsePath(where, p)) L.path = p;
        // The old way (a position near the gearbox) never held: drop its key.
        if (!iniString(L"Learned", L"CarPositionOffset", L"").empty())
            iniWrite(L"Learned", L"CarPositionOffset", nullptr, iniFile().c_str());
        if (reg >= 0 || L.path.valid())
            log(fmt(L"Car link: known: gearbox %ls, position %ls.",
                    reg >= 0 ? wb::link::regOff(reg, off).c_str() : L"not yet",
                    L.path.valid() ? wb::link::pathText(L.path).c_str() : L"not yet"));
    }
}

// Every tick while driving: pos = the car's position (null if unknown).
void carLinkTick(const float* pos, double speed) {
    loadCarLink();
    CarLink& L = g_link;
    const uint64_t now = GetTickCount64();
    if (!L.readsOk) return;
    // New call sites: logged once each, with the 128 bytes of code before
    // the return address (the call and how its gearbox argument is loaded).
    for (int i = L.sitesLogged; i < 8; ++i) {
        const uint64_t ret = g_callSites[i].load();
        if (!ret) break;
        uint8_t code[128];
        std::wstring hex;
        if (L.mem.get(ret - sizeof(code), code, sizeof(code))) {
            static const wchar_t digits[] = L"0123456789ABCDEF";
            for (uint8_t b : code) { hex += digits[b >> 4]; hex += digits[b & 15]; }
        } else {
            hex = L"(not readable)";
        }
        const bool inGame = g_gameBase && ret > g_gameBase && ret - g_gameBase < 0x40000000ull;
        log(fmt(L"Gearbox caller %d: returns to %ls0x%llX; code before: %ls", i + 1, inGame ? L"game+" : L"",
                static_cast<unsigned long long>(inGame ? ret - g_gameBase : ret), hex.c_str()));
        L.sitesLogged = i + 1;
    }
    if (!g_thunkRegs.load()) {
        if (!L.offLogged && g_hookState.load() == 1) {
            L.offLogged = true;
            log(L"Car link: off (the hook in place does not see the game's registers; restart the game).");
        }
        return;
    }
    const uint32_t gen = g_foundGen.load();
    uint8_t* const mine = g_playerGbPub.load();
    const bool live = mine && ageMs(now, g_playerSeenAt.load()) < 300;
    // The latest look at our registers, asked for every 250 ms.
    while (g_candLock.test_and_set(std::memory_order_acquire)) {}
    if (g_mineRegsGb) {
        L.snapGb = g_mineRegsGb;
        std::memcpy(L.snapRegs, g_mineRegs, sizeof(L.snapRegs));
        L.snapAt = now;
        g_mineRegsGb = nullptr;
    }
    g_candLock.clear(std::memory_order_release);
    if (live && now - L.askedAt >= 250 && !g_wantMineRegs.load()) {
        g_wantMineRegs.store(true);
        L.askedAt = now;
    }
    const bool fresh = live && L.snapGb == mine && now - L.snapAt < 400;
    wheelResearch(L, fresh, now);
    // Standing still: only counted across ticks in a row (not from a stop
    // before you got out).
    if (now - L.lastTick > 250) L.stillSince = 0;
    L.lastTick = now;
    if (pos && std::fabs(speed) < 0.15) { if (!L.stillSince) L.stillSince = now; }
    else L.stillSince = 0;
    const bool still = L.stillSince && now - L.stillSince >= 750;

    // The car's object: check it on each new gearbox, or learn it.
    const int oreg = g_ownerReg.load();
    if (oreg >= 0 && fresh && L.ownerCheckedGen != gen) {
        L.ownerCheckedGen = gen;
        const int off = g_ownerOff.load();
        const uint64_t v = L.snapRegs[oreg];
        uint64_t held = 0;
        if (wb::link::plausiblePtr(v) && L.mem.get(v + static_cast<int64_t>(off), &held, 8) &&
            held == reinterpret_cast<uint64_t>(mine)) {
            g_ownerOkGb.store(mine);
            L.ownerBad = 0;
            if (!L.ownerOkLogged) {
                L.ownerOkLogged = true;
                log(fmt(L"Car link: checked on this car (%ls holds its gearbox).", wb::link::regOff(oreg, off).c_str()));
            }
        } else {
            if (mine == g_followedGb.load()) {
                log(L"Car link: the gearbox taken as the car's new one is not held by the car; looking for the car again.");
                forgetPlayerGearbox();
            }
            if (++L.ownerBad >= 3) {
                log(fmt(L"Car link: %ls did not hold the gearbox on 3 cars in a row; learning it again.",
                        wb::link::regOff(oreg, off).c_str()));
                g_ownerReg.store(-1);
                g_ownerOkGb.store(nullptr);
                g_mineOwner.store(0);
                g_lastOwner.store(0);
                iniWrite(L"Learned", L"GearboxLink", L"none", iniFile().c_str());
                L.ownerBad = 0;
                L.ownerFails = 0;
                L.ownerStage = 0;
                L.ownerOkLogged = false;
            }
        }
    } else if (oreg < 0) {
        learnOwner(L, mine, fresh, now);
    }

    // The car's position: check it once per gearbox at a stop, or learn it.
    if (L.path.valid()) {
        if (fresh && still && pos && L.pathCheckedGen != gen) {
            L.pathCheckedGen = gen;
            float q[3];
            if (wb::link::evalPath(L.mem, L.snapRegs, L.path, q) && wb::link::dist3(q, pos) < 0.15f) {
                L.pathBad = 0;
                if (!L.pathOkLogged) { L.pathOkLogged = true; log(L"Car link: the car's position checked on this car."); }
            } else if (++L.pathBad >= 3) {
                log(fmt(L"Car link: %ls did not give the car's position on 3 cars in a row; learning it again.",
                        wb::link::pathText(L.path).c_str()));
                L.path = {};
                iniWrite(L"Learned", L"CarPositionLink", L"none", iniFile().c_str());
                L.pathBad = 0;
                L.posFails = 0;
                L.posStage = 0;
                L.pathOkLogged = false;
            }
        }
    } else if (mine) {
        learnPosition(L, mine, fresh, still, pos, now);
    }

    // A car found another way standing far from yours: logged (to learn
    // whether the throttle search ever takes the wrong car), never acted on.
    if (L.path.valid() && fresh && pos && L.farCheckedGen != gen) {
        L.farCheckedGen = gen;
        float q[3];
        if (wb::link::evalPath(L.mem, L.snapRegs, L.path, q)) {
            const float d = wb::link::dist3(q, pos);
            if (d > 3.0f) log(fmt(L"Car link: the gearbox in use belongs to a car %.1f m from yours (not yours?).", d));
        }
    }

    // Recognising a car by its position, the moment its gearbox updates.
    if (L.path.valid() && !mine && pos) {
        struct Seen { uint8_t* gb; uint64_t regs[8]; uint64_t firstAt; int updates; };
        Seen list[24];
        int n = 0;
        while (g_candLock.test_and_set(std::memory_order_acquire)) {}
        for (const GbCandidate& k : g_cands)
            if (k.gb && k.hasRegs && ageMs(now, k.seenAt) < 400 && n < 24) {
                list[n].gb = k.gb;
                list[n].firstAt = k.firstAt;
                list[n].updates = k.updates;
                std::memcpy(list[n].regs, k.regs, sizeof(k.regs));
                ++n;
            }
        g_candLock.clear(std::memory_order_release);
        const Seen* hit = nullptr;
        int hits = 0;
        const float tol = 0.6f + 0.1f * static_cast<float>(std::fabs(speed));
        for (int i = 0; i < n; ++i) {
            float q[3];
            if (wb::link::evalPath(L.mem, list[i].regs, L.path, q) && wb::link::dist3(q, pos) < tol) { hit = &list[i]; ++hits; }
        }
        if (hits == 1 && hit->gb == L.posMatch && hit->firstAt == L.posMatchFirstAt && hit->updates > L.posMatchUpdates) {
            while (g_candLock.test_and_set(std::memory_order_acquire)) {}
            // The candidate could have been evicted during the position check.
            if (!g_playerGb) {
                const uint64_t checkedAt = GetTickCount64();
                for (const GbCandidate& k : g_cands) {
                    if (k.gb == hit->gb && k.firstAt == hit->firstAt && k.updates >= hit->updates &&
                        ageMs(checkedAt, k.seenAt) < 400) {
                        foundPlayerGearbox(hit->gb, L"by its position");
                        break;
                    }
                }
            }
            g_candLock.clear(std::memory_order_release);
            L.posMatch = nullptr;
        } else if (hits == 1) {
            L.posMatch = hit->gb;
            L.posMatchFirstAt = hit->firstAt;
            L.posMatchUpdates = hit->updates;
        } else {
            L.posMatch = nullptr;
        }
    } else {
        L.posMatch = nullptr;
    }
}

void toast(const char* text);

// Script fiber, every tick: toggles, mode changes.
// ---------------------------------------------------------------------------
// Tyre force feedback (0.9): each tick in the driver seat, the car's own tyre
// forces, loads and wheel speeds, read from its object (TyreFeel.h). The
// object is the one the car link found, checked on every read: it must hold
// the player's gearbox (standing still the registers can show other objects).
// The sideways grip each car model reaches is learned and kept
// ([Learned] TyreSideGrip.*; the older TyreGrip.* also counted launches).
struct TyreFeelState {
    wb::tyre::Sample latest{};
    wb::tyre::Model model;
    wb::tyre::Feel feel;
    uint64_t obj = 0, carObj = 0, lastAt = 0, badSince = 0, logAt = 0, savedAt = 0;
    uint64_t muModel = 0;          // the car model whose grip the model holds
    uint64_t loggedModel = 0;      // the car the messages were given for (once per car)
    double savedMu[wb::tyre::kBands] = {};   // per speed band, as last saved
    bool knownBefore = false;
    double roadLoads[4]{};
    bool live = false, loggedLive = false, loggedBad = false;
};
TyreFeelState g_tyres;

// Saved as three numbers: below 60 km/h, 60-110, above 110.
void saveTyreGrip(TyreFeelState& t) {
    if (!t.muModel || !t.model.started) return;
    bool changed = false;
    for (int b = 0; b < wb::tyre::kBands; ++b) changed = changed || std::fabs(t.model.muBand[b] - t.savedMu[b]) >= 0.01;
    if (!changed) return;
    for (int b = 0; b < wb::tyre::kBands; ++b) t.savedMu[b] = t.model.muBand[b];
    const std::wstring key = fmt(L"TyreSideGrip.%016llX", static_cast<unsigned long long>(t.muModel));
    iniWrite(L"Learned", key.c_str(), fmt(L"%.3f %.3f %.3f", t.model.muBand[0], t.model.muBand[1], t.model.muBand[2]).c_str(),
             iniFile().c_str());
}

void tyreTick(bool driving, double speed) {
    TyreFeelState& t = g_tyres;
    const uint64_t now = GetTickCount64();
    auto off = [&] {
        t.live = false;
        g_tyreLive.store(false);
        g_tyreLock.store(0.0f);
        g_tyreSpin.store(0.0f);
    };
    uint8_t* const mine = g_playerGbPub.load();
    const int oreg = g_ownerReg.load();
    if (!driving || !g_cfg.ffb.tyreData || !mine || oreg < 0 || !g_thunkRegs.load()) {
        if (!driving) {
            saveTyreGrip(t);
            t.obj = t.carObj = 0;     // the next car starts clean, even at the same address
            t.muModel = 0;
            t.loggedModel = 0;
            t.loggedLive = t.loggedBad = false;
        }
        off();
        return;
    }
    CarLink& L = g_link;
    const int ooff = g_ownerOff.load();
    auto holdsMine = [&](uint64_t o) {
        uint64_t held = 0;
        return wb::link::plausiblePtr(o) && L.mem.get(o + static_cast<int64_t>(ooff), &held, 8) &&
               held == reinterpret_cast<uint64_t>(mine);
    };
    if (t.obj && !holdsMine(t.obj)) t.obj = 0;
    if (!t.obj && L.snapGb == mine && holdsMine(L.snapRegs[oreg])) t.obj = L.snapRegs[oreg];
    if (!t.obj) { off(); return; }
    if (t.obj != t.carObj || g_carModel != t.muModel) {
        // Another car (by object or by model): its model's grip, if learned before.
        if (g_cfg.feelLog && t.carObj && g_carModel == t.muModel)
            log(L"Tyres: the game moved this car to another object; what was learned is kept.");
        saveTyreGrip(t);
        t.carObj = t.obj;
        t.muModel = g_carModel;
        double known[wb::tyre::kBands] = {};
        t.knownBefore = false;
        if (t.muModel) {
            const std::wstring v = iniString(L"Learned", fmt(L"TyreSideGrip.%016llX", static_cast<unsigned long long>(t.muModel)).c_str(), L"");
            t.knownBefore = !v.empty() && swscanf_s(v.c_str(), L"%lf %lf %lf", &known[0], &known[1], &known[2]) == 3;
        }
        t.model.reset(t.knownBefore ? known : nullptr);
        for (int b = 0; b < wb::tyre::kBands; ++b) t.savedMu[b] = t.model.muBand[b];
        t.lastAt = 0;
        t.badSince = 0;
        // The game can move a car to another object while you sit in it:
        // the messages are once per car, not per object.
        if (t.loggedModel != t.muModel) { t.loggedModel = t.muModel; t.loggedLive = t.loggedBad = false; }
    }
    // Three reads: the forces, the loads, the wheel speeds.
    namespace ty = wb::tyre;
    float force[16], loads[(ty::kLoadStride * 3 + 4) / 4], wheels[(ty::kWheelStride * 3 + 8) / 4];
    ty::Sample smp;
    bool ok = L.mem.get(t.obj + ty::kForceOff, force, sizeof(force)) &&
              L.mem.get(t.obj + ty::kLoadOff, loads, sizeof(loads)) &&
              L.mem.get(t.obj + ty::kRoadOff, wheels, sizeof(wheels));
    if (ok) {
        for (int w = 0; w < 4; ++w) {
            smp.lat[w] = force[w * ty::kForceStride / 4];
            smp.lon[w] = force[w * ty::kForceStride / 4 + 1];
            smp.load[w] = loads[w * ty::kLoadStride / 4];
            smp.road[w] = wheels[w * ty::kWheelStride / 4];
            smp.spin[w] = wheels[w * ty::kWheelStride / 4 + 1];
        }
        // In the air the tyres carry nothing: wait for the landing (the
        // airborne lightness takes care of the feel meanwhile). A parked car
        // can also show unloaded tyres until it settles: wait for it too.
        if (!ty::plausible(smp) && ty::unloaded(smp) && (g_airborne.load() || std::fabs(speed) < 1.0)) {
            t.badSince = 0;
            off();                    // the weight eases back to the estimates (the air lightness stays)
            return;
        }
        ok = ty::plausible(smp);
    }
    if (!ok) {
        // No fresh values: nothing is felt from old ones (the weight eases
        // back to the estimates). After a second of them, it is said once.
        off();
        if (!t.badSince) t.badSince = now;
        if (now - t.badSince > 1000 && !t.loggedBad) {
            t.loggedBad = true;
            log(L"Tyres: this car's tyre values could not be read; force feedback uses its estimates.");
        }
        return;
    }
    t.badSince = 0;
    const double dt = t.lastAt ? (now - t.lastAt) / 1000.0 : 0.0;
    t.lastAt = now;
    t.latest=smp;
    t.feel = t.model.step(smp, dt, speed, g_cfg.ffb.tyreLimitLight / 100.0);
    t.live = true;
    g_tyreLock.store(static_cast<float>(t.feel.lock));
    // Wheelspin rumble: as the tyres break loose, not through a drift
    // (spinning rears are what a drift is).
    g_tyreSpin.store(g_driftAngle.load() > 0.0f ? 0.0f : static_cast<float>(t.feel.spinCue));
    g_tyreMu.store(static_cast<float>(t.feel.mu));
    for (int w = 0; w < 4; ++w) {
        t.roadLoads[w]=smp.load[w];
        studyRoad[w]=float(smp.road[w]);studySpin[w]=float(smp.spin[w]);
        g_tyreUse[w].store(static_cast<float>(t.feel.use[w]));
        g_tyreSlip[w].store(static_cast<float>(ty::slipRatio(smp.road[w], smp.spin[w])));
    }
    g_tyreLive.store(true);
    if (!t.loggedLive) {
        t.loggedLive = true;
        double total = 0.0;
        for (double l : smp.load) total += l;
        log(fmt(L"Tyres: reading this car's tyres (%.0f kg on the wheels, grip %.2f / %.2f / %.2f below 60 / to 110 / above 110 km/h%ls).",
                total / 9.81, t.model.muAt(0), t.model.muAt(1), t.model.muAt(2), t.knownBefore ? L", learned before" : L", to be learned"));
    }
    if (now - t.savedAt > 10000) { t.savedAt = now; saveTyreGrip(t); }
    if (g_cfg.feelLog && now - t.logAt >= 2000) {
        t.logAt = now;
        log(fmt(L"Tyres: weight %.0f%%, grip factor %.2f, fronts using %.0f%% of their grip (%.2f; learned %.2f/%.2f/%.2f), "
                L"lock-up %.0f%%, wheelspin %.0f%%; FL %.0f%% FR %.0f%% RL %.0f%% RR %.0f%%.",
                t.feel.load * 100.0, t.feel.grip, t.feel.frontUse * 100.0, t.feel.mu, t.model.muAt(0), t.model.muAt(1), t.model.muAt(2),
                t.feel.lock * 100.0, t.feel.spin * 100.0,
                t.feel.use[0] * 100.0, t.feel.use[1] * 100.0, t.feel.use[2] * 100.0, t.feel.use[3] * 100.0));
    }
}

// A preference is not factory transmission data. Unassigned cars use the
// driver's global setting. Only load a profile after recognizing the model.
double g_transmission=0, g_previousTransmission=0;
uint64_t g_profileModel=0;
bool g_excludedVehicle=false;
std::wstring transmissionKey(uint64_t model){return fmt(L"Model.%016llX",static_cast<unsigned long long>(model));}
bool manualForModel(bool global) {
    if(g_excludedVehicle)return false;
    return !g_profileModel || g_transmission==0 ? global : g_transmission==1;
}
void setTransmissionModel(uint64_t model) {
    if(g_profileModel==model)return;
    g_profileModel=model;
    double pref=model?iniDouble(L"Transmission",transmissionKey(model).c_str(),0.):0.;
    g_transmission=g_previousTransmission=(pref==1||pref==2)?pref:0.;
    if(model)log(fmt(L"Gearbox model %016llX: %ls.",static_cast<unsigned long long>(model),
        g_transmission==1?L"saved manual":g_transmission==2?L"saved automatic":L"unknown, use global setting"));
}
bool storeTransmission(double value) {
    if(!g_profileModel || value<0 || value>2)return false;
    if(!iniWrite(L"Transmission",transmissionKey(g_profileModel).c_str(),
                 value==1?L"1":value==2?L"2":L"0",iniFile().c_str()))return false;
    g_transmission=value;
    return true;
}

void updateGearMode(bool driving) {
    if (g_toggleReq.exchange(0) & 1) {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        if(g_excludedVehicle) toast("Gearbox controls unavailable for this vehicle");
        else if(g_profileModel && g_transmission!=0) toast("Change This car gearbox while parked");
        else g_cfg.gear.manual = !g_cfg.gear.manual;
    }
    bool want;
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        want = manualForModel(g_cfg.gear.manual);
        g_overRevLimit.store(g_cfg.gear.overRev / 100.0);
        g_brakeReverses.store(g_cfg.gear.brakeReverses);
    }
    // The speedometer reads engine revs from the same hook; with manual off
    // it only reads.
    static bool hudHooked = false;
    // The RPM LEDs and the engine vibration need the revs too.
    // Tyre force feedback finds the car through the same hook (read only).
    if (!hudHooked && driving && (gearSlot.enabled.load() || g_cfg.hud.enabled || g_cfg.leds.enabled || g_cfg.ffb.engineVib > 0.0 ||
                                  g_cfg.carButton[kFnEngine] >= 0 || (g_cfg.ffb.enabled && g_cfg.ffb.tyreData)) && !want) {
        hudHooked = true;
        if (!installGearHook()) log(L"Engine revs: not available on this game build (no rev needle, RPM LEDs, engine vibration or tyre force feedback).");
    }
    if (want && !g_manualActive.load()) {
        if (installGearHook()) {
            g_held.store(-1);
            g_neutral.store(true);          // a manual car starts in neutral
            g_shiftReq.store(0);
            g_manualActive.store(true);
            log(L"Gearbox: manual.");
        } else {
            std::lock_guard<std::mutex> lock(g_cfgLock);
            g_cfg.gear.manual = false;
            if(g_profileModel&&g_transmission==1)g_transmission=0;
            toast("Manual gearbox unavailable (see WheelBridge.log)");
        }
    } else if (!want && g_manualActive.load()) {
        g_manualActive.store(false);
        g_neutral.store(false);
        log(L"Gearbox: automatic.");
    }
    static uint64_t lastDiag = 0;
    const uint64_t now = GetTickCount64();
    if (g_cfg.gearboxLog && driving && g_manualActive.load() && now - lastDiag >= 1000) {
        lastDiag = now;
        log(fmt(L"Gearbox diag: car %ls, updates %llu, after %llu, engaged %d, wanted %d, held %d%ls, "
                L"drive in %d out %d, clutch raw %ld = %.0f%% (%ls), throttle %.0f%%, %.0f km/h, sent %.0f%%, ignition gate %d",
                g_playerGbPub.load() ? L"found" : L"NOT found",
                static_cast<unsigned long long>(g_dgBefore.exchange(0)), static_cast<unsigned long long>(g_dgAfter.exchange(0)),
                g_dgEngaged.load(), g_dgWanted.load(), g_dgHeld.load(), g_neutral.load() ? L" (N)" : L"",
                g_dgDriveIn.load(), g_dgDriveOut.load(), g_clutchRaw.load(), g_clutchPct.load(),
                g_clutchIn.load() ? L"IN" : L"out", g_padThrottle.load() * 100.0, g_speedMs.load() * 3.6,
                g_driveThrottle.load() * 100.0, static_cast<int>(g_ignitionBlock.load())));
    }
    // Still looking after 8 s of driving: log what the search sees (every 10 s).
    {
        static uint64_t lastLook = 0;
        const uint64_t since = g_lookingSince.load();
        if (driving && !g_playerGbPub.load() && since && ageMs(now, since) > 8000 && now - lastLook > 10000 &&
            !g_candLock.test_and_set(std::memory_order_acquire)) {
            lastLook = now;
            int used = 0;
            GbCandidate best{};
            if (!g_playerGb && g_lookingSince.load() == since) {
                for (const GbCandidate& k : g_cands) if (k.gb) {
                    ++used;
                    if (!best.gb || k.score > best.score) best = k;
                }
            }
            g_candLock.clear(std::memory_order_release);
            if (best.gb)
                log(fmt(L"Gearbox: still looking after %.0f s: %d cars watched; best score %d of 6 "
                        L"(agreed %d, disagreed %d; its throttle %.2f, ours %.2f).",
                        ageMs(now, since) / 1000.0, used, best.score, best.agree, best.disagree,
                        best.lastGame, g_padThrottle.load()));
        }
    }
    if (const wchar_t* how = g_foundHow.exchange(nullptr)) {
        if (how == kHowFollowed)
            log(fmt(L"Gearbox: the game gave the car a new gearbox; followed it (%.2f s without updates).",
                    g_followGapMs.load() / 1000.0));
        else
            log(fmt(L"Gearbox: found the car's gearbox %ls (%.1f s after the first try).", how, g_foundAfterMs.load() / 1000.0));
    }
    if (driving && forgetStaleGearbox(now))
        log(L"Gearbox: the car's gearbox stopped updating; looking for the car again.");
    if (!driving) {
        g_held.store(-1);
        g_neutral.store(true);              // getting in: neutral until you select a gear
        g_shiftReq.store(0);
        g_gearShown.store(-2);
        if (g_playerGbPub.load()) forgetPlayerGearbox(true);
    }
}

// ---------------------------------------------------------------------------
// In-game settings menu (\ key). Drawn with ViceHook's overlay from the
// script fiber; keys arrive on the same thread through ViceHook's keyboard
// handler. Changes apply live and are written to the ini when it closes.
struct Ui {
    VhDrawRect rect{}; VhDrawText text{}; BlockGameInput block{}; ShowNotification notify{};
    KeyboardHandlerRegister reg{}, unreg{};
    bool ok = false;
};
Ui g_ui;

enum class ItemKind { Number, Toggle, Header, Button, Action, Info, ClutchDetect, Sub, Run };  // Sub: a small heading inside a page; Run: an action inside a page
enum MenuAction { kActSave = 1, kActUndo, kActSaveClose, kActDiscardClose, kActMenuKey, kActGuide, kActPedals, kActReport, kActRoad, kActSession, kActSuspension, kActAdvanced, kActCopySetup, kActReadSetup, kActApplySetup, kActGearStudy, kActTune, kActWheelType, kActShifterWizard, kActDetectHandbrake };
UINT g_menuKey = 0;          // 0 = backslash (either \\ key); else a virtual-key code ([Menu] Key)
bool g_keyLearning = false;  // waiting for the new menu key

// A key's name for the screen ("\\", "F8", "Page Up").
std::string keyName(UINT vk) {
    if (vk == 0) return "\\";
    LONG scan = static_cast<LONG>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16;
    if (vk == VK_PRIOR || vk == VK_NEXT || vk == VK_END || vk == VK_HOME || vk == VK_INSERT || vk == VK_DELETE) scan |= 1 << 24;
    wchar_t name[64] = {};
    if (!GetKeyNameTextW(scan, name, 64) || !name[0]) { char b[32]; std::snprintf(b, sizeof(b), "key %u", vk); return b; }
    std::string out;
    for (const wchar_t* p = name; *p; ++p) out += (*p < 128) ? static_cast<char>(*p) : '?';
    return out;
}
struct Item {
    ItemKind kind;
    const char* label;
    const wchar_t* section;
    const wchar_t* key;
    double* value;   // Number: stored value
    bool* flag;      // Toggle
    int* button;     // Button: wheel button number, -1 = none
    double scale;    // shown and saved = stored * scale
    double lo, hi, step;
    const char* unit;
    int decimals;
    int action = 0;  // Action: MenuAction
    const char* help = nullptr;  // shown under the menu for the selected item
};
std::vector<Item> g_items;
// The function (wb::bind::Fn) a Button item is, or -1 (H-pattern gears and
// controller-button mapping have only their wheel button).
int bindIdOf(const Item& it) {
    if (it.kind != ItemKind::Button || !it.button) return -1;
    const Config& c = g_cfg;
    if (it.button == &c.gear.upButton) return wb::bind::kShiftUp;
    if (it.button == &c.gear.downButton) return wb::bind::kShiftDown;
    if (it.button == &c.gear.reverseButton) return wb::bind::kReverse;
    if (it.button == &c.gear.toggleButton) return wb::bind::kGearboxToggle;
    for (int f = 0; f < kCarFnCount; ++f) if (it.button == &c.carButton[f]) return wb::bind::kCarFirst + f;
    if (it.button == &c.cameraKeys.next) return wb::bind::kCamNext;
    if (it.button == &c.cameraKeys.cockpit) return wb::bind::kCamCockpit;
    if (it.button == &c.cameraKeys.tracked) return wb::bind::kCamTracked;
    if (it.button == &c.cameraKeys.game) return wb::bind::kCamGame;
    return -1;
}
bool padIsSony() { return g_padVid.load() == 0x054C || g_padVid.load() == 0; }
bool g_showAdvanced = false;   // the menu shows every setting (Menu > Advanced)
char g_advancedLabel[48] = "Show advanced settings: Off";
double g_buttonSlot = 1;         // button profile slot 1..3 (per wheel brand)
std::wstring g_loadedButtonSection;  // where the current button layout was loaded from

// The ini section of a button layout: per wheel brand and slot.
std::wstring buttonSection() {
    return fmt(L"Buttons.%ls.%d", deviceName(g_wheelBrand).c_str(), static_cast<int>(g_buttonSlot));
}
bool g_menuOpen = false, g_menuDirty = false;
int g_menuSel = 0;
int g_category = -1;             // -1: the category list; else the open category's header item
int g_group = -1;                // -1: the first page; else the open folder's item
int g_groupFirst = 1 << 30;      // the folders' items sit at the end of g_items
// The first page shows these folders (and Save / Undo / close); each folder
// holds pages and tools. "*preset" is the Driving feel preset page.
struct MenuGroup { const char* name; const char* icon; const char* help; std::vector<const char*> members; };
const MenuGroup kGroups[] = {
    {"Wheel & force feedback", "steering", "How the wheel steers and what it makes you feel: steering, force feedback, the per-car feel preset and simulation detail.",
     {"Steering", "Force feedback", "*preset", "Simulation"}},
    {"Driving", "gearbox", "How the car drives: manual gearbox and clutch, stalls and hill starts, driving assists and the handbrake.",
     {"Gearbox & clutch", "Stalls & hill starts", "Assists", "Handbrake"}},
    {"View", "camera", "First-person camera, head swing and tracking, and the cabin (1:1 wheel and sounds).", {"Camera", "Cabin"}},
    {"HUD", "speedo", "Speedometer, RPM LEDs and telemetry. EDIT HUD (or H) moves them with the mouse.", {"Speedometer", "RPM LEDs", "Telemetry"}},
    {"Button mapping", "buttons", "Every wheel and shifter button: gears, car functions, cameras, controller buttons, and the button test.",
     {"Gear buttons", "Car buttons", "Camera buttons", "Controller buttons", "Button test"}},
    {"Setup & tools", "menu", "Setup guide, pedal calibration, setup codes, advanced settings, report ZIP and the menu itself.",
     {"Setup guide", "Calibrate pedals", "*advanced", "Copy setup code", "Read setup code", "Apply setup code",
      "Record drive", "Record gearbox test", "Record suspension test", "Record road test",
      "Create local report ZIP", "Change menu key", "Menu"}},
};
bool isGroup(int i) { return i >= g_groupFirst; }
int g_learning = -1;             // menu item waiting for a wheel button
int g_wizardStep = -1;           // shifter wizard: the gear it asks for next (-1 = off)
int g_tuneShown = -1;            // force tuner: the last progress step shown
uint64_t g_learnBaseline = 0;    // buttons already down when learning began
uint64_t g_learnShBaseline[kButtonBanks]{};  // shifter / handbrake buttons already down when learning began

const struct { const char* label; const char* help; } kHelp[] = {
    {"Drift meter style", "Points: the score (as before). Analysis: during a slide its signed angle, speed, time held and your steering; after it, entry and exit speed, the angle you held, the peak, transitions and how it ended. Both use the same slides; the score never changes how the car drives."},
    {"Record drive", "Records one drive to WheelBridge-session-<n>.csv in mods (inputs, steering, force feedback, tyres, motion and slides on one clock). Press again to stop and save. Open tools\\drive-report.html to read it. Driving is the same with it on or off."},
    {"Car radar", "A spotter like in sim racing: cars around you within 20 m, seen from above, and an orange glow on the side where one is alongside."},
    {"Driving tips", "Pop-up tips while driving: clutch in to start, stalled, engine struggling, didn't start. Off by default."},
    {"Gear stick follows the gear", "The cabin's gear stick moves to the gear you hold: 1 forward-left, 2 back-left ... R right and back, N in the middle. Found by its bone name, or else by its place beside the seat (see the log)."},
    {"ABS pulse", "A fast pulse in the wheel while ABS works under hard braking."},
    {"Standstill weight", "How heavy the wheel feels when the car is stopped (tyres scrubbing on the ground)."},
    {"Tyre force feedback", "Builds the force from the game's own tyre forces: you feel grip build and fade. Off: the simpler speed-and-angle model."},
    {"Light at the grip limit", "How much the wheel goes light when the front tyres reach their grip limit (understeer warning)."},
    {"Wheelspin rumble", "A rumble while the driven wheels spin."},
    {"Creep in 1st, 2nd and R", "With the clutch out and no throttle, the car creeps forward (or back) at idle like a real manual."},
    {"Creep strength", "How hard idle creep pushes the car."},
    {"Handbrake", "An analog or button handbrake on a shifter or separate device: detect it, choose its axis and how hard to pull."},
    {"Detect handbrake", "Enter, then pull the handbrake all the way: its device and axis are set for you (analog on). Save to keep."},
    {"Assists", "Steering assist mode, counter-steer help, auto-blip, ignition cut, launch control and the speed limiter."},
    {"Counter-steer assist", "Helps catch slides by adding counter-steer. 0 = none."},
    {"Auto-blip on downshifts", "Blips the throttle on a downshift so the revs match and the car doesn't lurch."},
    {"Ignition cut on upshifts", "Cuts the engine for a moment on an upshift so you can keep the throttle down. With Clutch to shift on you still need the clutch."},
    {"Launch control", "Holds the revs at Launch revs while you wait at the line; let the clutch (or brake) go to launch."},
    {"Launch revs", "The revs launch control holds, in % of the top revs."},
    {"Speed limit", "The top speed the speed limiter holds (Speed limiter button turns it on)."},
    {"Simulation", "Extra detail on top of the game: steering rack weight and friction, engine braking, clutch inertia, wet roads and road feel."},
    {"Invert head turn", "Turn the other way if opentrack's yaw is reversed."},
    {"Invert head up / down", "Look the other way if opentrack's pitch is reversed."},
    {"Cabin", "The 1:1 in-car steering wheel and Wheel Bridge's own cabin sounds."},
    {"Gear grind", "A grinding sound when a gear is forced in without the clutch."},
    {"Indicator ticks", "A ticking sound while an indicator or the hazards are on."},
    {"Tyres", "Shows each tyre's grip use (green, yellow, red), blue when locking and orange when spinning."},
    {"Gear buttons", "Shift up / down, Reverse, manual / auto, and the H-pattern shifter's gears."},
    {"Car buttons", "Lights, indicators, doors, windows, engine, cruise control and the speed limiter on wheel buttons."},
    {"Cruise control button", "Wheel button that holds your current speed. Brake or press it again to stop."},
    {"Speed limiter button", "Wheel button that turns the speed limiter on and off (Assists > Speed limit)."},
    {"Camera buttons", "Wheel buttons for Wheel Bridge's cameras: first person, cockpit, tracked cockpit and back to the game view."},
    {"Controller buttons", "Which wheel button acts as each controller button in the game."},
    {"A - handbrake", "Wheel button for the game's A / Cross: handbrake."},
    {"B - smash window / melee", "Wheel button for the game's B / Circle."},
    {"X - duck / auto drive", "Wheel button for the game's X / Square."},
    {"Y - exit vehicle", "Wheel button for the game's Y / Triangle: get out."},
    {"LB - holster / trunk menu", "Wheel button for the game's left bumper."},
    {"RB - handbrake alt / drive-by", "Wheel button for the game's right bumper."},
    {"Left stick - horn / nitro", "Wheel button for pressing the left stick: horn, or nitro where the car has it."},
    {"Right stick - look behind", "Wheel button for pressing the right stick: look behind."},
    {"Start / Menu - pause", "Wheel button for Start / Menu: pause."},
    {"D-pad up - phone", "Wheel button for D-pad up: phone."},
    {"D-pad down - radar", "Wheel button for D-pad down: radar zoom."},
    {"D-pad left - vehicle menu", "Wheel button for D-pad left: vehicle menu."},
    {"D-pad right - switch character", "Wheel button for D-pad right: switch character."},
    {"Menu", "The menu's look (theme)."},
    {"Steering", "How the wheel turns into steering."},
    {"Force feedback", "What the wheel pushes back with."},
    {"Gearbox & clutch", "Manual gearbox, clutch, neutral and reverse."},
    {"Stalls & hill starts", "Manual gearbox: stalling, hill starts, rolling back and idle creep."},
    {"Live preview", "Sample speed, gear and revs while parked on this page. Close it or move to exit."},
    {"Auto brightness", "Adjust HUD opacity from light in the game window. Disable if it affects frame rate."},
    {"Dark level", "Minimum percentage of your chosen opacity in dark areas."},
    {"Copy setup code", "Copies steering, feedback, simulation and HUD tuning. No bindings, strength or calibration."},
    {"Read setup code", "Park and copy a WB1 code to the clipboard. Check the summary before applying."},
    {"Apply setup code", "Use the same preset. Applies the code you just read. Undo restores your menu-open settings."},
    {"Speedometer", "Speed, revs, gear and shift light on screen while driving, with skins."},
    {"Speedometer on", "Shows the speedometer while driving. It replaces the small gear display."},
    {"Skin", "The look of the speedometer. Skins are folders in mods\\WheelBridge\\skins."},
    {"Show mph", "Speed in miles per hour instead of km/h."},
    {"Size", "Height of the speedometer, in % of the screen."},
    {"Position left / right", "Where its centre sits across the screen."},
    {"Position up / down", "Where its centre sits down the screen."},
    {"Shift light at", "The shift light flashes from this % of the engine's redline."},
    {"Opacity", "How solid the speedometer is drawn."},
    {"Portrait opacity", "How see-through your portrait picture is (100% = solid, 0% = hidden)."},
    {"Animate portrait", "Your portrait bobs with the revs, hops on gear changes, shakes on crashes and pulses with nitro."},
    {"Hide in first person", "Hides the speedometer while the first-person camera is on (VODKA's F7 view)."},
    {"With the phone out", "When a call or a message brings the phone up: hide the speedometer, dim it, or leave it."},
    {"Dimmed opacity", "How see-through the speedometer gets with the phone out, when set to Dimmed."},
    {"Hide when paused", "The pause menu and loading screens stop the game, which would leave the speedometer frozen on screen. This hides it until the game runs again."},
    {"Nitro bar follows nitro", "Off: the nitro bar is always full and lit (the game does not report nitro). On: it drains while you use nitro and refills (an estimate, 3 s of nitro and 30 s to refill)."},
    {"Nitro bar: full burn", "Seconds a full bottle lasts. The bar reads nitro from the car's push and learns this by itself when a bottle runs out."},
    {"Nitro bar: refill", "Nitro bar: seconds to refill from empty."},
    {"RPM LEDs", "The shift lights on your MOZA wheel follow the engine. Close MOZA Pit House while playing."},
    {"RPM LEDs on", "Lights the wheel's RPM LEDs from the game's engine revs (MOZA wheels; needs Pit House closed)."},
    {"LEDs start at", "The first LED lights at this % of the engine's redline."},
    {"LEDs full at", "All LEDs are lit at this % of the redline: your shift point."},
    {"Flash at the shift point", "All LEDs flash once the revs pass 'LEDs full at'."},
    {"LED message type", "0 = both, 1 = older wheel firmware, 2 = newer firmware. Change only if the LEDs do nothing."},
    {"Logitech rev lights (test)", "Lights the rev LEDs on a Logitech G27, G29 or G923 for PlayStation/PC. New, please tell us if they work. G920 and G923 for Xbox: not yet."},
    {"Camera", "First-person camera: seat, field of view, head swing and opentrack head tracking. Camera buttons are under Button mapping."},
    {"First person on / off", "Switches between the game's camera and Wheel Bridge's first person (and the tracked cockpit, if head tracking is on). Never sends Back or Start."},
    {"Go to cockpit", "Select the Wheel Bridge cockpit directly. Requires Wheel Bridge cameras."},
    {"Go to tracked cockpit", "Select the tracked cockpit directly. Enable head tracking and Wheel Bridge cameras first."},
    {"Return to game view", "Release the Wheel Bridge camera and return to the current game camera."},
    {"Wheel Bridge cameras", "The change camera button goes through the game's car cameras, then the cockpit camera, then the head-tracked one (with head tracking on)."},
    {"Game camera views", "How many car cameras the game itself has. Ours come after the last of them."},
    {"Field of view", "How wide the cockpit camera sees. Taking over the game's first person uses its own field of view (VODKA's slider)."},
    {"Take over the game's first person", "When the game's own first person comes on in a car (VODKA's F7, Kerosene), the cockpit camera takes its place at the same eyes and view, with the head movement and head tracking added. F7 or the change camera button gives it back. Each car's eye point is learned from it."},
    {"Hide the driver's head", "Leaves out your own head (hair, cap, face) right in front of the camera. Your hands on the wheel stay."},
    {"Hide the driver", "Hides the whole driver while the cockpit camera shows. Back when you leave it."},
    {"Seat forward / back", "Moves your eyes from where the driver sits. + is forward."},
    {"Seat height", "Moves your eyes up or down."},
    {"Seat left / right", "Moves your eyes sideways. + is to the right."},
    {"Look down", "Tips the view down to see more of the dash. Negative looks up."},
    {"Look into the slide", "In a drift the head turns toward where the car is going."},
    {"Look into corners", "The head turns a little into the corner the car is turning into."},
    {"G-force sway", "Cornering, braking and speeding up move the head like they move your body."},
    {"Steady horizon", "The head holds the horizon level against the car leaning. 0 = fixed to the car."},
    {"Native first-person swing", "F7 driving view only. Adds brief right-stick look input on turns and slides. Head swing adjusts strength. Leave takeover off."},
    {"Head swing", "How loose the neck is: more swings past and settles in quick changes."},
    {"Head tracking", "opentrack moves your head in the head-tracked camera. In opentrack choose the output UDP over network, 127.0.0.1, port 4242."},
    {"Head turn", "How far the camera turns for your head's turn."},
    {"Head lean", "How far the camera moves when you lean."},
    {"Tracking smoothing", "Extra smoothing on the tracker. opentrack has its own filter."},
    {"opentrack UDP port", "The port opentrack sends to (its output: UDP over network)."},
    {"Back / View - change camera", "The game's camera button. With Wheel Bridge cameras on it also goes through the cockpit and head-tracked cameras."},
    {"Soft clipping from", "Strong forces bend smoothly from this share of the limit instead of hitting a flat wall, and leave room for road and kerb shakes. 0 = off."},
    {"Steering lock endstop", "Past the car's full steering lock, turning further does nothing; the rim pushes back here like a rack at its end. 0 = off."},
    {"Centering style", "Realistic: no pull at a standstill, weight from cornering. Classic spring: always pulls to center. Off: none."},
    {"Return when rolling", "Realistic style: how strongly the wheel unwinds to center once the car rolls (caster); none at a standstill."},
    {"Mute rumble when hurt", "The game rumbles a heartbeat when you are badly hurt. This keeps it off the wheel; crashes still rumble."},
    {"Hurt below", "Health (in % of full) below which the heartbeat rumble is kept off the wheel."},
    {"Telemetry", "Live pedal, steering, force feedback and g-force readouts, like a racing sim."},
    {"Telemetry on", "Shows the telemetry panel while driving."},
    {"Pedals and steering", "Bars for clutch (C), brake (B), throttle (T) and force feedback (F, red when clipping), and the wheel position."},
    {"G-meter", "Where the car pushes you: the dot moves out in corners and forward under braking. Rings at 1 g and 2 g."},
    {"Graph", "The last 5 seconds: throttle (green), brake (red), steering (white) and speed (cyan)."},
    {"Drift meter", "Slide angle and a drift score: angle x speed while sliding, a multiplier (up to x5) for holding it, banked when the slide ends, lost in a crash."},
    {"Telemetry size", "Height of the panel, in % of the screen."},
    {"Telemetry left / right", "Where its left edge sits, in % of the screen. Blocks moved apart in the HUD editor stay where you put them (JOIN there puts them back in one strip)."},
    {"Telemetry up / down", "Where its top edge sits, in % of the screen."},
    {"Telemetry opacity", "How solid the panel is drawn."},
    {"Button mapping", "Which wheel button does what. Select an item, Enter, then press the button."},
    {"Car functions", "Lights, indicators, doors, windows and engine on wheel buttons. Select one, Enter, then press the button."},
    {"Button test", "Press wheel or shifter buttons to see their number and what they do. Pull the shifter's handbrake to see its axis."},
    {"Shifter", "An H-pattern shifter: map each gear, then turn on the manual gearbox. Sequential shifting uses Shift up / Shift down."},
    {"Gear 1", "Press Enter, then put the shifter in 1st."},
    {"Gear 2", "Press Enter, then put the shifter in 2nd."},
    {"Gear 3", "Press Enter, then put the shifter in 3rd."},
    {"Gear 4", "Press Enter, then put the shifter in 4th."},
    {"Gear 5", "Press Enter, then put the shifter in 5th."},
    {"Gear 6", "Press Enter, then put the shifter in 6th. Cars with fewer gears stay in their top gear."},
    {"Gear 7", "Press Enter, then put the shifter in 7th. Cars with fewer gears stay in their top gear."},
    {"Reverse", "Press Enter, then put the shifter in reverse. It engages only when (nearly) stopped."},
    {"Handbrake device", "Which shifter or handbrake has the analog handbrake. Auto: a device named like a handbrake, or else the shifter. Pull it on the Button test page to see its device number."},
    {"Handbrake axis", "The analog handbrake's axis. Auto works for a separate handbrake: pulling any of its axes applies it. For a shifter with a handbrake mode, pull it on the Button test page and set the axis shown."},
    {"Handbrake at", "How far the shifter's handbrake is pulled before it counts as the handbrake."},
    {"Clutch to shift", "Every shift (H-pattern, paddles or sequential) needs the clutch pressed past the bite point; without it, it grinds (a buzz in the wheel) and stays in gear. Needs a clutch pedal and Engine can stall on."},
    {"Headlights", "Cycles the headlights: on, off, then back to the game's automatic lights."},
    {"High beam", "Turns the high beam on or off."},
    {"Flash headlights", "High beam while the button is held: flash to pass."},
    {"Left indicator", "Left turn signal on or off. Cancels the right one."},
    {"Right indicator", "Right turn signal on or off. Cancels the left one."},
    {"Hazard lights", "Both indicators flashing, on or off."},
    {"Interior light", "Cabin light on or off."},
    {"Driver door", "Opens or closes the driver's door."},
    {"Passenger door", "Opens or closes the front passenger door."},
    {"Hood", "Opens or closes the hood."},
    {"Trunk", "Opens or closes the trunk."},
    {"Windows", "Rolls all windows down, or back up."},
    {"Engine on / off", "Tap to start. To stop just after entering or when taking over from a gamepad, hold for half a second."},
    {"Controller pauses the wheel", "Pick up a gamepad (DualSense, Xbox...) and the wheel lets go: no steering, pedals or forces, and the game's own gearbox. Turn the wheel or press a pedal to take over again."},
    {"Show wheel / controller switch", "A short on-screen message when the controller pauses the wheel and when the wheel takes over again."},
    {"Kerb kicks", "A kerb or pothole under one front wheel turns the rim toward that side for a moment, from each wheel's suspension. Needs Tyre force feedback. 0 = off."},
    {"Front thump", "Both front wheels hitting at once (a dip, a speed bump): a short thump with no pull either way. Needs Tyre force feedback. 0 = off."},
    {"Rear vibration", "Bumps under the rear wheels: a softer shake through the car, never a pull on the rim. Needs Tyre force feedback. 0 = off."},
    {"Light over crests", "The front suspension extending fast (over a crest, off a bump) makes the steering go light for a moment. Needs Tyre force feedback. 0 = off."},
    {"Suspension texture", "Many small movements of the front suspension as a fine road texture. Needs Tyre force feedback. 0 = off."},
    {"Surface feel", "Each surface gets its own feel: chatter on cobbles and broken tarmac, a soft wobble and lighter steering on grass and sand, crunch on gravel and dirt. It learns each surface in about 2 s of driving on it. Needs Tyre force feedback. 0 = off."},
    {"Wet roads", "In the rain the road gets wet (and dries slowly after): the steering goes lighter, and at speed in heavy rain the front can float (aquaplaning). 0 = off."},
    {"1:1 steering wheel", "The steering wheel in the car turns exactly as far as yours (your wheel rotation from Pit House). Hold it straight a moment, then turn it once, to teach it."},
    {"Only controller buttons", "On: only a controller's buttons and D-pad pause the wheel; its sticks and triggers never do (a drifting stick can't take over). Off: sticks count too."},
    {"Steering rack friction", "Simulation: the rack resists every turn of the rim, like a real steering column. Try 30%. 0 = off."},
    {"Steering rack weight", "Simulation: the rack and front wheels have mass, so quick turns feel heavier to start and stop. Try 20%. 0 = off."},
    {"Braking weight", "Simulation: braking loads the front tyres (heavier steering), accelerating unloads them (lighter). Try 50%. 0 = off."},
    {"Tyre scrub", "Simulation: a grainy buzz through the rim when the front tyres go past their grip. Needs Tyre force feedback. Try 40%. 0 = off."},
    {"Engine braking", "Simulation: off the throttle in gear, the engine slows the car, more at high revs and in low gears. Manual gearbox. Try 40%. 0 = off."},
    {"Clutch inertia", "Simulation: dumping the clutch takes a moment to bite, longer at high revs. Manual gearbox with a clutch pedal. Try 50%. 0 = off."},
    {"Head swing (experimental)", "Experimental: the cockpit camera looks into slides and corners and sways with the g-forces. The roadside flickers while it moves."},
    {"Head turn limit", "The furthest the head turns left or right, in slides and corners together. Lower keeps more of the road ahead in view."},
    {"Head return speed", "How fast the head turns back to the road after a corner or a slide. 100% = as fast as it turns away; higher snaps back sooner. Also lets go of the slide look sooner as the slide fades."},
    {"Head swing glide", "The view moves by gliding between two cameras, which the game does itself: this stops the roadside flicker. Lower follows sooner. Head tracking uses at most 100 ms. 0 = the old direct way (flickers)."},
    {"Show advanced settings", "Shows every setting. Off: only the main ones on each page."},
    {"Menu theme", "How this menu looks. Racing: black, white and red. Neon: pink, purple and cyan."},
    {"Swap indicators", "Only if the left indicator button lights the right side."},
    {"Engine only with its button", "Blocks pedal starts when parked with the engine off. Entry never switches off a running engine. The game can still start a car itself."},
    {"Steering speed (gain)", "How much the car steers per degree of wheel. Higher = quicker steering."},
    {"Small-turn boost", "Skips the game's stick dead zone so small wheel turns already steer. Lower if the car darts around center."},
    {"High-speed steering boost", "Quicker steering at speed, where the game cuts steering. 0 = same at every speed; 100% = twice as quick, 200% = three times, at full boost."},
    {"Boost complete at", "Speed where the high-speed boost is complete. It builds smoothly from a standstill."},
    {"Softer around center", "Less steering per degree around center, without a dead zone; full lock stays where it is. 0 = the same everywhere."},
    {"Softer center", "This preset's softer steering around center (City and SUV start at 30%, like modern road cars). The Steering page's Softer around center applies too: the higher one wins."},
    {"Center dead zone", "Wheel movement around center that is ignored."},
    {"Wheel rotation (Pit House)", "Must match the rotation set in your wheel's software (Pit House, G HUB)."},
    {"Invert steering", "Swap left and right."},
    {"Force feedback on", "All forces on or off."},
    {"Overall strength", "Master strength of every force. Your wheel's own software scales it too."},
    {"Auto-tune force (drive 45 s)", "Press, then drive normally for about 45 s (corners, a few bumps). It sets Force level so the strongest forces stay below clipping, and moves Overall strength so the wheel feels as strong as before."},
    {"Wheel type", "Your wheel base: Auto detects it from its name. Gear-driven bases (G29, G923, T150) need a little minimum force; direct drive needs none."},
    {"Use settings for this wheel type", "Sets Minimum force, Damper, Spring stiffness and Soft clipping to suit the wheel type above. Undo changes brings back your own."},
    {"Force level", "The forces' level before clipping (the force tuner sets it). Lower: fewer clipped peaks; higher: more detail on a weak base."},
    {"Minimum force", "Lifts small forces past the dead band of gear-driven bases so the centre isn't vague. 0 for direct drive."},
    {"Map gears with the shifter", "Press, then put the shifter in Reverse, 1st, 2nd and so on as the menu asks. Esc stops."},
    {"Centering", "Strongest pull. Realistic: the weight in hard corners. Classic spring: how hard it pulls back to straight."},
    {"Centering at standstill", "Part of the centering kept when stopped: lower = lighter parking."},
    {"Full centering at", "Speed where centering reaches full strength."},
    {"Full force at angle", "Wheel angle where centering is strongest. Lower = firmer around center."},
    {"Spring stiffness", "How rigidly the centering holds. Lower gives under your hands; higher feels tighter."},
    {"Damper (anti-bounce)", "Resists fast wheel movement: stops bouncing and oscillation."},
    {"Cornering weight", "How much of the weight only comes in corners. Higher = light straights, heavy corners."},
    {"Lighter when sliding", "How much lighter the wheel goes when the car slides."},
    {"Road texture", "Vibration measured from vertical motion. Start low when testing a new wheel."},
    {"Tyre load detail", "Adds short changes in four tyre loads. Needs Tyre force feedback. Start at 50% and lower it if the wheel feels too busy."},
    {"Record suspension test", "Research only. Turn on Tyre force feedback. Drive over a kerb on each side. Select again to save or wait 90 seconds."},
    {"Record gearbox test", "Up to 5 minutes in this car. Select again to save. Choose Automatic first for stock shifts."},
    {"Record driving session", "Record up to five minutes. Switch modes between runs. Select again to save early."},
    {"Record road test", "Start a local 45 second CSV on closing the menu in a car. Select again to finish early."},
    {"Front grip limit", "Sideways grip (g) where the front tyres reach their limit. Watch the telemetry g-meter in fast corners and set it a little above what you see."},
    {"Front grip drop-off", "How much lighter the wheel gets past the grip limit, the warning before the front washes wide."},
    {"Engine vibration", "Engine hum through the rim: follows the revs and throttle, with a bounce on the rev limiter."},
    {"Engine cylinders", "Engine type for the hum: 6 is a smooth inline-6, 8 a lumpy V8, 4 a four-cylinder."},
    {"Bumps & landings", "A thump from kerbs, potholes and crests, and a hit when the car lands after a jump."},
    {"Gear shift kick", "A short kick through the rim on every gear change, stronger under throttle."},
    {"Light when airborne", "The wheel goes light while the car is in the air (no load on the front tyres)."},
    {"Counter-steer pull", "In a slide the wheel spins toward opposite lock by itself, like a real car's front tyres. 0% = it just goes light."},
    {"Front wheel lock", "How far the game's front wheels turn at full lock (degrees). Used for the counter-steer angle."},
    {"Crash jolt", "Any crash, head-on and from behind too, jolts the wheel hard for a moment: stronger the more speed the hit took off. 0 = off."},
    {"Impact kick", "A hit that shoves the car's nose sideways yanks the wheel that way for a moment, before the counter-steer takes over."},
    {"Counter-steer", "The preset's pull toward opposite lock in a slide. Drift cars: high."},
    {"Wheel lock", "How far the preset's front wheels turn at full lock in the game (degrees)."},
    {"Preset", "A driving feel for every car. Off: your settings as they are. Elegy: grippy all-wheel-drive sports car (R32 GT-R). Futo: light rear-wheel-drive drift car (AE86). City: light, easy kei car with a manual gearbox. Muscle: heavy V8 rear-wheel drive that steps out under power. Supercar: wide-tyred mid-engine grip, sharp at the limit. Rally: all-wheel drive with lots of road feel, made to slide. SUV: big, soft and calm. The values below customise the preset, as % of your settings."},
    {"Force", "The preset's overall force, % of your normal strength."},
    {"Weight", "The preset's steering weight, % of your normal centering."},
    {"Return to center", "How strongly the preset's wheel unwinds when rolling, % of your normal."},
    {"Damping", "The preset's steering damping, % of your normal damper."},
    {"Stiffness", "The preset's spring stiffness, % of your normal."},
    {"Texture", "How much road the preset's chassis passes to the wheel, % of your normal."},
    {"Steering ratio", "How quick the preset steers, % of your normal steering speed."},
    {"Speed boost", "The preset's high-speed steering boost, % of your normal."},
    {"Real steering lock", "Full lock where the real car has it (Steering lock below), instead of your steering speed."},
    {"Steering lock", "The real car's steering wheel rotation, lock to lock."},
    {"Grip limit", "Sideways grip (g) where the preset's front tyres reach their limit."},
    {"Grip drop-off", "How much lighter the preset's wheel gets past its grip limit."},
    {"AWD pull", "All-wheel drive: under throttle in a slide the front wheels pull straight and the wheel keeps its weight."},
    {"Engine hum", "The preset's engine vibration, % of your normal."},
    {"Cylinders", "The preset's engine type: 6 is a smooth inline-6, 8 a lumpy V8."},
    {"Bumps", "The preset's thumps from bumps and landings, % of your normal (stiff suspension: more)."},
    {"Shift kick", "The preset's kick on gear changes, % of your normal."},
    {"Shift light", "The preset's shift point: speedometer shift light and RPM LEDs, % of the redline."},
    {"Game rumble", "The game's controller rumble (crashes, impacts) as vibration."},
    {"Invert force direction", "Only if the wheel pulls AWAY from center."},
    {"Manual gearbox", "R - N - 1 - 2 ... with your shift buttons. Off = the game shifts."},
    {"Clutch bite point", "Clutch travel where the engine disconnects."},
    {"Clutch travel", "Pedal travel from first bite to full drive. Larger values soften takeoff. 0 restores the switch."},
    {"Downshift rev limit", "A downshift that would rev the engine past this is refused."},
    {"Brake reverses (stock)", "On: holding the brake when stopped reverses. Off: the brake only brakes; shift to R to reverse."},
    {"Rough clutch shock", "Letting the clutch up too fast after a gear change, or from N into 1st, jolts the car, judders the engine and kicks the wheel; more with throttle and in low gears. A smooth release (about a third of a second) gives nothing. 0 = off. Needs Engine can stall on."},
    {"Analog handbrake", "A handbrake lever brakes as much as you pull it: the game's handbrake is pulsed, held longer the further you pull, fully held near the top. Off: on/off at Handbrake at. A handbrake button stays on/off."},
    {"Engine can stall", "Clutch load, slope, gear and revs affect stalls. Restart with Engine, or clutch in / N + tap gas if button-only is off."},
    {"Hill load", "How hard a hill start is: the engine labours and can stall uphill, more in taller gears (2nd needs revs and a slipping clutch). 0 = flat-road behaviour."},
    {"Roll back on hills", "Manual gearbox: with the clutch in or in neutral, off the brake and handbrake, the car rolls back down a slope. Stalled in gear with the clutch up, it holds."},
    {"This car gearbox", "Remember Manual or Automatic for this model. Default follows Manual gearbox. Park first."},
    {"Gear display", "Shows the gear (R, N, 1, 2 ...) and M/A at the bottom right."},
    {"Detect clutch pedal", "Enter, press the clutch fully, then release: finds and calibrates it."},
    {"Shift up", "Wheel button for the next gear up."},
    {"Shift down", "Wheel button for the next gear down (1 - N - R)."},
    {"Reverse button", "Wheel button straight into reverse when stopped (sequential shifting); press it again for neutral."},
    {"Manual / auto gearbox", "Wheel button that switches manual and automatic."},
    {"Wheel D-pad as D-pad", "The wheel's own D-pad acts as the controller D-pad. A direction you give another job does only that."},
    {"D-pad left - radio (hold)", "Hold: the radio stays open. One press is the left indicator, two quick ones turn the radio on or off."},
    {"Radio - next station", "Works while you hold D-pad left. It may be a button with another job, such as a shift paddle."},
    {"Radio - previous station", "Works while you hold D-pad left. It may be a button with another job, such as a shift paddle."},
    {"Radio - on / off", "Works while you hold D-pad left. It may be a button with another job."},
    {"Button profile (per wheel)", "Up to 3 button layouts per wheel brand. The current one is saved before switching."},
    {"Save", "Settings save by themselves a moment after each change; this saves right away."},
    {"Undo changes (since menu opened)", "Put everything back as it was when you opened the menu."},
    {"Save & close", "Save all settings and close the menu (the menu key does the same)."},
    {"Create local report ZIP", "Saves logs and saved INI in mods. Review personal details before sharing."},
    {"Sound volume", "Use 20% to try the cabin sounds. Zero mutes all three."},
    {"Game notifications", "Use game messages for driving assists and missing SDL3 when available."},
    {"Shift beep", "One beep as engine speed crosses the shift light in a forward gear."},
    {"Steering assist", "All cars share wheel feedback. Off leaves steering to you. Custom uses your slider. Street and Training add steering."},
    {"Tandem distance", "Look for another sliding car within 25 m. Experimental, requires ViceHook vehicle queries."},
    {"Weight transfer", "Drift 2.0 only. Scale cornering weight by mass and acceleration. Start at 30%."},
    {"Clutch load", "Drift 2.0 only. Heavier cars take up drive more slowly through the bite zone."},
    {"Turn only, no sway (flicker test)", "Test only: the head still turns and tilts, but the camera stays in one place in the car."},
    {"Turn by rotation (flicker test)", "Test: the head turns by setting the camera's angle instead of re-aiming it."},
    {"Sway only, no turning (flicker test)", "Test: the camera leans with the g-forces but always looks straight ahead."},
    {"Ride the driver's head (test)", "Test: the camera sits on the driver's head and moves with it, moved by the game itself."},
    {"Freeze camera (flicker test)", "Test only: the cockpit camera keeps still in the car (no swing), to see whether the swing causes the flicker."},
    {"Change menu key", "Press Enter, then the key that should open this menu. Default: backslash."},
    {"Setup guide", "The step-by-step setup from the first start: wheel, steering, force feedback, feel, pedals, gears, speedometer."},
    {"Calibrate pedals", "Park first. View live inputs and teach throttle, brake and optional clutch. Only confirmed assignments are saved."},
    {"Close without saving", "Put everything back as it was when you opened the menu, and close it."},
};

extern std::vector<std::wstring> g_skinNames;
void buildMenu() {
    Config& c = g_cfg;
    auto num = [](const char* label, const wchar_t* sec, const wchar_t* key, double* v, double scale,
                  double lo, double hi, double step, const char* unit, int dec) {
        return Item{ItemKind::Number, label, sec, key, v, nullptr, nullptr, scale, lo, hi, step, unit, dec};
    };
    auto tog = [](const char* label, const wchar_t* sec, const wchar_t* key, bool* b) {
        return Item{ItemKind::Toggle, label, sec, key, nullptr, b, nullptr, 1, 0, 1, 1, "", 0};
    };
    auto head = [](const char* label) { return Item{ItemKind::Header, label, nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0}; };
    auto sub = [](const char* label) { return Item{ItemKind::Sub, label, nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0}; };
    auto btn = [](const char* label, const wchar_t* key, int* b, const wchar_t* sec = L"Gearbox") {
        return Item{ItemKind::Button, label, sec, key, nullptr, nullptr, b, 1, 0, 0, 0, "", 0};
    };
    g_items = {
        head("Steering"),
        sub("How it steers"),
        num("Steering speed (gain)", L"Steering", L"Gain", &c.steering.gain, 1, 0.5, 3.0, 0.05, "x", 2),
        num("Small-turn boost", L"Steering", L"GameDeadzoneCompensation", &c.steering.deadzoneComp, 100, 0, 40, 1, "%", 0),
        num("High-speed steering boost", L"Steering", L"SpeedBoost", &c.steering.speedBoost, 100, 0, 300, 10, "%", 0),
        num("Boost complete at", L"Steering", L"BoostFullSpeedKmh", &c.steering.boostFullKmh, 1, 20, 250, 10, " km/h", 0),
        num("Softer around center", L"Steering", L"CenterSoftness", &c.steering.centerSoftness, 100, 0, 80, 5, "%", 0),
        num("Center dead zone", L"Steering", L"InnerDeadzone", &c.steering.innerDeadzone, 100, 0, 10, 0.5, "%", 1),
        sub("Your wheel"),
        num("Wheel rotation (Pit House)", L"Steering", L"WheelRotation", &c.wheelRotation, 1, 180, 1800, 10, " deg", 0),
        tog("Invert steering", L"Steering", L"Invert", &c.steering.invert),
        tog("Controller pauses the wheel", L"Wheel", L"PauseForController", &c.pauseForController),
        tog("Only controller buttons", L"Wheel", L"ControllerButtonsOnly", &c.padButtonsOnly),
        tog("Show wheel / controller switch", L"Wheel", L"SwitchMessages", &c.switchMessages),
        head("Force feedback"),
        sub("Basics"),
        tog("Force feedback on", L"ForceFeedback", L"Enabled", &c.ffb.enabled),
        num("Overall strength", L"ForceFeedback", L"Strength", &c.ffb.strength, 1, 0, 100, 5, "%", 0),
        Item{ItemKind::Run, "Auto-tune force (drive 45 s)", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActTune},
        num("Wheel type", L"ForceFeedback", L"WheelType", &c.ffb.wheelType, 1, 0, 3, 1, "", 0),
        Item{ItemKind::Run, "Use settings for this wheel type", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActWheelType},
        sub("Pull back to center"),
        num("Centering style", L"ForceFeedback", L"CenteringStyle", &c.ffb.style, 1, 0, 2, 1, "", 0),
        num("Centering", L"ForceFeedback", L"Centering", &c.ffb.centering, 1, 0, 100, 5, "%", 0),
        num("Return when rolling", L"ForceFeedback", L"RollingReturn", &c.ffb.caster, 1, 0, 100, 5, "%", 0),
        num("Centering at standstill", L"ForceFeedback", L"CenteringAtStandstill", &c.ffb.standstill, 1, 0, 100, 5, "%", 0),
        num("Full centering at", L"ForceFeedback", L"FullCenteringSpeedKmh", &c.ffb.fullSpeedKmh, 1, 10, 200, 5, " km/h", 0),
        num("Full force at angle", L"ForceFeedback", L"FullForceAngle", &c.ffb.fullForceAngle, 1, 20, 300, 5, " deg", 0),
        num("Spring stiffness", L"ForceFeedback", L"Stiffness", &c.ffb.stiffness, 1, 5, 100, 5, "%", 0),
        num("Damper (anti-bounce)", L"ForceFeedback", L"Damper", &c.ffb.damper, 1, 0, 100, 5, "%", 0),
        sub("Limits"),
        num("Soft clipping from", L"ForceFeedback", L"SoftClip", &c.ffb.softClip, 1, 0, 95, 5, "%", 0),
        num("Steering lock endstop", L"ForceFeedback", L"Endstop", &c.ffb.endstop, 1, 0, 100, 5, "%", 0),
        num("Force level", L"ForceFeedback", L"ForceLevel", &c.ffb.forceLevel, 1, 40, 160, 5, "%", 0),
        num("Minimum force", L"ForceFeedback", L"MinimumForce", &c.ffb.minForce, 1, 0, 20, 1, "%", 0),
        sub("Road and grip"),
        num("Cornering weight", L"ForceFeedback", L"CorneringWeight", &c.ffb.cornering, 1, 0, 100, 5, "%", 0),
        num("Lighter when sliding", L"ForceFeedback", L"GripLoss", &c.ffb.gripLoss, 1, 0, 100, 5, "%", 0),
        num("Tyre load detail", L"ForceFeedback", L"ContactDetail", &c.ffb.contactDetail, 1, 0, 100, 5, "%", 0),
        num("Road texture", L"ForceFeedback", L"RoadTexture", &c.ffb.roadTexture, 1, 0, 100, 5, "%", 0),
        num("Front grip limit", L"ForceFeedback", L"GripLimitG", &c.ffb.gripLimit, 1, 0.5, 2.0, 0.05, " g", 2),
        num("Front grip drop-off", L"ForceFeedback", L"GripDropOff", &c.ffb.gripDrop, 1, 0, 100, 5, "%", 0),
        sub("Engine and bumps"),
        num("Engine vibration", L"ForceFeedback", L"EngineVibration", &c.ffb.engineVib, 1, 0, 100, 5, "%", 0),
        num("Engine cylinders", L"ForceFeedback", L"EngineCylinders", &c.ffb.cylinders, 1, 1, 12, 1, "", 0),
        num("Bumps & landings", L"ForceFeedback", L"BumpsAndLandings", &c.ffb.jolts, 1, 0, 100, 5, "%", 0),
        num("Gear shift kick", L"ForceFeedback", L"ShiftKick", &c.ffb.shiftKick, 1, 0, 100, 5, "%", 0),
        tog("Light when airborne", L"ForceFeedback", L"LightWhenAirborne", &c.ffb.airLight),
        num("ABS pulse", L"ForceFeedback", L"AbsPulse", &c.ffb.absPulse, 1, 0, 100, 5, "%", 0),
        num("Standstill weight", L"ForceFeedback", L"StandstillWeight", &c.ffb.standstillWeight, 1, 0, 100, 5, "%", 0),
        sub("Slides and crashes"),
        num("Counter-steer pull", L"ForceFeedback", L"CounterSteer", &c.ffb.selfSteer, 1, 0, 100, 5, "%", 0),
        num("Front wheel lock", L"ForceFeedback", L"FrontWheelLock", &c.ffb.frontLock, 1, 20, 70, 1, " deg", 0),
        num("Impact kick", L"ForceFeedback", L"ImpactKick", &c.ffb.impactKick, 1, 0, 100, 5, "%", 0),
        num("Crash jolt", L"ForceFeedback", L"CrashJolt", &c.ffb.crashJolt, 1, 0, 100, 5, "%", 0),
        sub("Tyres (the game's own tyre forces)"),
        tog("Tyre force feedback", L"ForceFeedback", L"TyreData", &c.ffb.tyreData),
        num("Light at the grip limit", L"ForceFeedback", L"TyreLimitLight", &c.ffb.tyreLimitLight, 1, 0, 100, 5, "%", 0),
        num("Wheelspin rumble", L"ForceFeedback", L"WheelspinRumble", &c.ffb.wheelspinRumble, 1, 0, 100, 5, "%", 0),
        sub("Rumble"),
        num("Game rumble", L"ForceFeedback", L"Rumble", &c.ffb.rumble, 1, 0, 100, 5, "%", 0),
        tog("Mute rumble when hurt", L"ForceFeedback", L"MuteRumbleWhenHurt", &c.ffb.muteHurt),
        num("Hurt below", L"ForceFeedback", L"HurtBelow", &c.ffb.hurtBelow, 1, 5, 100, 5, "% health", 0),
        tog("Invert force direction", L"ForceFeedback", L"Invert", &c.ffb.invert),
        head(g_carHeader),
        num("Preset", L"Feel", L"Preset", &c.feelPreset, 1, 0, kPresetCount - 1, 1, "", 0),
        sub("Wheel weight"),
        num("Force", g_carSection, L"Force", &c.car.force, 1, 0, 200, 5, "%", 0),
        num("Weight", g_carSection, L"Weight", &c.car.weight, 1, 0, 200, 5, "%", 0),
        num("Return to center", g_carSection, L"Caster", &c.car.caster, 1, 0, 200, 5, "%", 0),
        num("Damping", g_carSection, L"Damper", &c.car.damper, 1, 0, 200, 5, "%", 0),
        num("Stiffness", g_carSection, L"Stiffness", &c.car.stiffness, 1, 25, 200, 5, "%", 0),
        num("Texture", g_carSection, L"Texture", &c.car.texture, 1, 0, 200, 5, "%", 0),
        sub("Steering feel"),
        num("Steering ratio", g_carSection, L"SteeringSpeed", &c.car.steerSpeed, 1, 25, 200, 5, "%", 0),
        num("Speed boost", g_carSection, L"SpeedBoost", &c.car.speedBoost, 1, 0, 200, 5, "%", 0),
        tog("Real steering lock", g_carSection, L"RealSteeringLock", &c.car.realLock),
        num("Steering lock", g_carSection, L"SteeringLock", &c.car.lockDeg, 1, 180, 1800, 10, " deg", 0),
        num("Softer center", g_carSection, L"CenterSoftness", &c.car.centerSoft, 1, 0, 80, 5, "%", 0),
        sub("Grip and slides"),
        num("Grip limit", g_carSection, L"GripLimitG", &c.car.gripLimit, 1, 0.5, 2.0, 0.05, " g", 2),
        num("Grip drop-off", g_carSection, L"GripDropOff", &c.car.gripDrop, 1, 0, 100, 5, "%", 0),
        num("AWD pull", g_carSection, L"AwdPull", &c.car.awdPull, 1, 0, 100, 5, "%", 0),
        num("Counter-steer", g_carSection, L"CounterSteer", &c.car.selfSteer, 1, 0, 100, 5, "%", 0),
        num("Wheel lock", g_carSection, L"FrontWheelLock", &c.car.frontLock, 1, 20, 70, 1, " deg", 0),
        sub("Engine and shifts"),
        num("Engine hum", g_carSection, L"EngineVibration", &c.car.engineVib, 1, 0, 200, 5, "%", 0),
        num("Cylinders", g_carSection, L"EngineCylinders", &c.car.cylinders, 1, 1, 12, 1, "", 0),
        num("Bumps", g_carSection, L"BumpsAndLandings", &c.car.jolts, 1, 0, 200, 5, "%", 0),
        num("Shift kick", g_carSection, L"ShiftKick", &c.car.shiftKick, 1, 0, 200, 5, "%", 0),
        num("Shift light", g_carSection, L"ShiftLightAt", &c.car.shiftAt, 1, 50, 100, 1, "%", 0),
        head("Gearbox & clutch"),
        sub("Gearbox"),
        tog("Manual gearbox", L"Gearbox", L"Manual", &c.gear.manual),
        tog("Clutch to shift", L"Shifter", L"ClutchToShift", &c.shifterClutch),
        sub("Clutch and engine"),
        num("Clutch bite point", L"Gearbox", L"ClutchBite", &c.gear.bite, 1, 5, 95, 5, "%", 0),
        num("Clutch travel", L"Gearbox", L"ClutchTravel", &c.gear.engagement, 1, 0, 95, 5, "%", 0),
        num("Downshift rev limit", L"Gearbox", L"DownshiftRevLimit", &c.gear.overRev, 1, 100, 160, 5, "%", 0),
        tog("Brake reverses (stock)", L"Gearbox", L"BrakeReverses", &c.gear.brakeReverses),
        num("This car gearbox",L"",L"",&g_transmission,1,0,2,1,"",0),
        tog("Gear display", L"Gearbox", L"GearDisplay", &c.gear.display),
        Item{ItemKind::ClutchDetect, "Detect clutch pedal", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0},
        head("Stalls & hill starts"),
        sub("Stalling"),
        tog("Engine can stall", L"Gearbox", L"EngineStall", &c.gear.stall),
        num("Rough clutch shock", L"Gearbox", L"ClutchShock", &c.gear.clutchShock, 1, 0, 100, 10, "%", 0),
        sub("Hills"),
        num("Hill load",L"Gearbox",L"HillLoad",&c.gear.hillLoad,1,0,150,5,"%",0),
        tog("Roll back on hills", L"Gearbox", L"HillRoll", &c.gear.hillRoll),
        sub("Idle creep"),
        tog("Creep in 1st, 2nd and R", L"Assists", L"Creep", &c.gear.creep),
        num("Creep strength", L"Assists", L"CreepStrength", &c.gear.creepStrength, 1, 0, 40, 1, "%", 0),
        sub("Engine"),
        tog("Engine only with its button", L"CarFunctions", L"EngineButtonOnly", &c.engineKeyOnly),
        head("Handbrake"),
        Item{ItemKind::Run, "Detect handbrake", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActDetectHandbrake},
        num("Handbrake device", L"Shifter", L"HandbrakeDevice", &c.shifterHbDevice, 1, 0, 3, 1, "", 0),
        num("Handbrake axis", L"Shifter", L"HandbrakeAxis", &c.shifterHbAxis, 1, 0, 8, 1, "", 0),
        num("Handbrake at", L"Shifter", L"HandbrakeAt", &c.shifterHbAt, 1, 5, 90, 5, "%", 0),
        tog("Analog handbrake", L"Shifter", L"AnalogHandbrake", &c.shifterHbAnalog),
        head("Assists"),
        sub("Steering"),
        num("Steering assist", L"Drift2", L"Mode", &c.gear.driftMode, 1, 0, 3, 1, "", 0),
        num("Counter-steer assist", L"Assists", L"CounterSteerAssist", &c.gear.csAssist, 1, 0, 100, 5, "%", 0),
        num("Weight transfer", L"Drift2", L"WeightFeel", &c.gear.weightFeel, 1, 0, 100, 5, "%", 0),
        num("Clutch load", L"Drift2", L"ClutchLoad", &c.gear.clutchLoad, 1, 0, 100, 5, "%", 0),
        sub("Gearbox"),
        tog("Auto-blip on downshifts", L"Assists", L"AutoBlip", &c.gear.autoBlip),
        tog("Ignition cut on upshifts", L"Assists", L"IgnitionCut", &c.gear.ignitionCut),
        tog("Launch control", L"Assists", L"LaunchControl", &c.gear.launch),
        num("Launch revs", L"Assists", L"LaunchRevs", &c.gear.launchRevs, 1, 30, 95, 5, "%", 0),
        sub("Speed"),
        num("Speed limit", L"Assists", L"LimiterKmh", &c.gear.limiterKmh, 1, 20, 250, 5, " km/h", 0),
        sub("Drift"),
        tog("Tandem distance", L"Drift2", L"Tandem", &c.gear.tandem),
        head("Simulation"),
        sub("Steering"),
        num("Steering rack friction", L"Simulation", L"RackFriction", &c.ffb.rackFriction, 1, 0, 100, 5, "%", 0),
        num("Steering rack weight", L"Simulation", L"RackInertia", &c.ffb.rackInertia, 1, 0, 100, 5, "%", 0),
        num("Braking weight", L"Simulation", L"WeightTransfer", &c.ffb.weightTransfer, 1, 0, 100, 5, "%", 0),
        num("Tyre scrub", L"Simulation", L"TyreScrub", &c.ffb.tyreScrub, 1, 0, 100, 5, "%", 0),
        sub("Engine and clutch"),
        num("Engine braking", L"Simulation", L"EngineBraking", &c.gear.engineBraking, 1, 0, 100, 5, "%", 0),
        num("Clutch inertia", L"Simulation", L"ClutchInertia", &c.gear.clutchInertia, 1, 0, 100, 5, "%", 0),
        sub("Road"),
        num("Wet roads", L"Simulation", L"WetRoads", &c.ffb.wetRoads, 1, 0, 100, 5, "%", 0),
        num("Kerb kicks", L"Simulation", L"KerbKicks", &c.ffb.kerbKicks, 1, 0, 100, 5, "%", 0),
        num("Front thump", L"Simulation", L"FrontThump", &c.ffb.frontThump, 1, 0, 100, 5, "%", 0),
        num("Rear vibration", L"Simulation", L"RearVibration", &c.ffb.rearVibration, 1, 0, 100, 5, "%", 0),
        num("Light over crests", L"Simulation", L"ExtensionLight", &c.ffb.extensionLight, 1, 0, 100, 5, "%", 0),
        num("Suspension texture", L"Simulation", L"SuspensionTexture", &c.ffb.suspTexture, 1, 0, 100, 5, "%", 0),
        num("Surface feel", L"Simulation", L"SurfaceFeel", &c.ffb.surfaceFeel, 1, 0, 100, 5, "%", 0),
        head("Camera"),
        sub("Camera settings"),
        tog("Wheel Bridge cameras", L"Camera", L"Enabled", &c.cam.enabled),
        sub("Driver"),
        tog("Hide the driver's head", L"Camera", L"HideHead", &c.cam.hideHead),
        tog("Hide the driver", L"Camera", L"HideDriver", &c.cam.hideDriver),
        sub("First-person seat"),
        num("Field of view", L"Camera", L"Fov", &c.cam.fov, 1, 30, 110, 1, " deg", 0),
        num("Seat forward / back", L"Camera", L"SeatForward", &c.cam.seatForward, 1, -60, 60, 1, " cm", 0),
        num("Seat height", L"Camera", L"SeatHeight", &c.cam.seatHeight, 1, -40, 40, 1, " cm", 0),
        num("Seat left / right", L"Camera", L"SeatSide", &c.cam.seatSide, 1, -40, 40, 1, " cm", 0),
        num("Look down", L"Camera", L"LookDown", &c.cam.lookDown, 1, -20, 20, 0.5, " deg", 1),
        sub("Head swing (experimental)"),
        tog("Head swing (experimental)", L"Camera", L"HeadSwing", &c.cam.headSwing),
        num("Head swing glide", L"Camera", L"SwingGlide", &c.cam.swingGlide, 1, 0, 1000, 50, " ms", 0),
        num("Look into the slide", L"Camera", L"DriftLook", &c.cam.driftLook, 1, 0, 100, 5, "%", 0),
        num("Look into corners", L"Camera", L"LookAhead", &c.cam.lookAhead, 1, 0, 100, 5, "%", 0),
        num("G-force sway", L"Camera", L"GForce", &c.cam.gForce, 1, 0, 100, 5, "%", 0),
        num("Head swing", L"Camera", L"Swing", &c.cam.swing, 1, 0, 100, 5, "%", 0),
        num("Head return speed", L"Camera", L"ReturnSpeed", &c.cam.returnSpeed, 1, 50, 400, 25, "%", 0),
        num("Head turn limit", L"Camera", L"HeadTurnLimit", &c.cam.maxYaw, 1, 10, 80, 5, " deg", 0),
        sub("Head tracking (opentrack)"),
        tog("Head tracking", L"Camera", L"HeadTracking", &c.cam.headTracking),
        num("Head turn", L"Camera", L"TrackTurn", &c.cam.turn, 1, 0, 300, 5, "%", 0),
        num("Head lean", L"Camera", L"TrackMove", &c.cam.move, 1, 0, 300, 5, "%", 0),
        num("Tracking smoothing", L"Camera", L"TrackSmoothing", &c.cam.smooth, 1, 0, 300, 5, " ms", 0),
        tog("Invert head turn", L"Camera", L"TrackInvertTurn", &c.cam.invertYaw),
        tog("Invert head up / down", L"Camera", L"TrackInvertUpDown", &c.cam.invertPitch),
        num("opentrack UDP port", L"Camera", L"TrackPort", &c.cam.port, 1, 1024, 65535, 1, "", 0),
        head("Cabin"),
        tog("1:1 steering wheel", L"Cabin", L"SteeringWheel1to1", &c.cabinWheel),
        tog("Gear stick follows the gear", L"Cabin", L"GearStick", &c.cabinStick),
        num("Sound volume", L"Cabin", L"Volume", &c.cabinVolume, 1, 0, 100, 5, "%", 0),
        tog("Shift beep", L"Cabin", L"ShiftBeep", &c.soundShift),
        tog("Gear grind", L"Cabin", L"GearGrind", &c.soundGrind),
        tog("Indicator ticks", L"Cabin", L"Indicators", &c.soundTick),
        tog("Game notifications", L"Cabin", L"GameNotices", &c.gameNotices),
        tog("Driving tips", L"Cabin", L"DrivingTips", &c.drivingTips),
        head("Speedometer"),
        sub("Look"),
        tog("Speedometer on", L"HUD", L"Enabled", &c.hud.enabled),
        tog("Live preview", L"HUD", L"LivePreview", &c.hud.preview),
        tog("Auto brightness", L"HUD", L"AutoDim", &c.hud.autoDim),
        num("Dark level", L"HUD", L"DarkLevel", &c.hud.darkLevel, 1, 40, 100, 5, "%", 0),
        num("Skin", L"HUD", L"SkinIndex", &c.hud.skinIndex, 1, 0, std::max(0.0, static_cast<double>(g_skinNames.size()) - 1), 1, "", 0),
        tog("Show mph", L"HUD", L"Mph", &c.hud.mph),
        num("Opacity", L"HUD", L"Opacity", &c.hud.opacity, 1, 10, 100, 5, "%", 0),
        num("Shift light at", L"HUD", L"ShiftLightAt", &c.hud.shiftAt, 1, 50, 100, 1, "%", 0),
        tog("Hide in first person", L"HUD", L"HideInFirstPerson", &c.hud.hideFirstPerson),
        num("With the phone out", L"HUD", L"PhoneMode", &c.hud.phoneMode, 1, 0, 2, 1, "", 0),
        num("Dimmed opacity", L"HUD", L"PhoneDim", &c.hud.phoneDim, 1, 0, 90, 5, "%", 0),
        tog("Hide when paused", L"HUD", L"HideOnPause", &c.hud.hideOnPause),
        sub("Size and place"),
        num("Size", L"HUD", L"Size", &c.hud.size, 1, 10, 70, 2, "%", 0),
        num("Position left / right", L"HUD", L"X", &c.hud.x, 1, 0, 100, 1, "%", 0),
        num("Position up / down", L"HUD", L"Y", &c.hud.y, 1, 0, 100, 1, "%", 0),
        sub("Portrait"),
        num("Portrait opacity", L"HUD", L"PortraitOpacity", &c.hud.portraitOpacity, 1, 0, 100, 5, "%", 0),
        tog("Animate portrait", L"HUD", L"AnimatePortrait", &c.hud.animatePortrait),
        sub("Nitro bar"),
        tog("Nitro bar follows nitro", L"HUD", L"NitroLive", &c.hud.nitroLive),
        num("Nitro bar: full burn", L"HUD", L"NitroSeconds", &c.hud.nitroBurn, 1, 1, 30, 0.5, " s", 1),
        num("Nitro bar: refill", L"HUD", L"NitroRefillSeconds", &c.hud.nitroRefill, 1, 1, 120, 1, " s", 0),
        head("RPM LEDs"),
        tog("RPM LEDs on", L"RpmLeds", L"Enabled", &c.leds.enabled),
        num("LEDs start at", L"RpmLeds", L"StartAt", &c.leds.from, 1, 0, 99, 1, "%", 0),
        num("LEDs full at", L"RpmLeds", L"FullAt", &c.leds.full, 1, 1, 100, 1, "%", 0),
        tog("Flash at the shift point", L"RpmLeds", L"Flash", &c.leds.flash),
        num("LED message type", L"RpmLeds", L"Protocol", &c.leds.protocol, 1, 0, 2, 1, "", 0),
        tog("Logitech rev lights (test)", L"RpmLeds", L"Logitech", &c.leds.logitech),
        head("Telemetry"),
        sub("What to show"),
        tog("Telemetry on", L"Telemetry", L"Enabled", &c.tele.enabled),
        tog("Pedals and steering", L"Telemetry", L"Inputs", &c.tele.inputs),
        tog("G-meter", L"Telemetry", L"GMeter", &c.tele.gmeter),
        tog("Drift meter", L"Telemetry", L"Drift", &c.tele.drift),
        num("Drift meter style", L"Telemetry", L"DriftStyle", &c.tele.driftStyle, 1, 0, 1, 1, "", 0),
        tog("Graph", L"Telemetry", L"Graph", &c.tele.graph),
        tog("Tyres", L"Telemetry", L"Tyres", &c.tele.tyres),
        tog("Car radar", L"Telemetry", L"Radar", &c.tele.radar),
        sub("Size and place"),
        num("Telemetry size", L"Telemetry", L"Size", &c.tele.size, 1, 6, 40, 1, "%", 0),
        num("Telemetry left / right", L"Telemetry", L"X", &c.tele.x, 1, 0, 100, 0.5, "%", 1),
        num("Telemetry up / down", L"Telemetry", L"Y", &c.tele.y, 1, 0, 100, 0.5, "%", 1),
        num("Telemetry opacity", L"Telemetry", L"Opacity", &c.tele.opacity, 1, 10, 100, 5, "%", 0),
        head("Gear buttons"),
        sub("Sequential"),
        btn("Shift up", L"ShiftUpButton", &c.gear.upButton),
        btn("Shift down", L"ShiftDownButton", &c.gear.downButton),
        btn("Reverse button", L"ReverseButton", &c.gear.reverseButton),
        btn("Manual / auto gearbox", L"ToggleButton", &c.gear.toggleButton),
        sub("H-pattern shifter"),
        Item{ItemKind::Run, "Map gears with the shifter", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActShifterWizard},
        btn("Gear 1", L"Shifter1", &c.shifterGear[1], L"Buttons"),
        btn("Gear 2", L"Shifter2", &c.shifterGear[2], L"Buttons"),
        btn("Gear 3", L"Shifter3", &c.shifterGear[3], L"Buttons"),
        btn("Gear 4", L"Shifter4", &c.shifterGear[4], L"Buttons"),
        btn("Gear 5", L"Shifter5", &c.shifterGear[5], L"Buttons"),
        btn("Gear 6", L"Shifter6", &c.shifterGear[6], L"Buttons"),
        btn("Gear 7", L"Shifter7", &c.shifterGear[7], L"Buttons"),
        btn("Reverse", L"ShifterR", &c.shifterGear[0], L"Buttons"),
        head("Car buttons"),
        sub("Lights"),
        btn("Headlights", L"CarHeadlights", &c.carButton[kFnHeadlights], L"Buttons"),
        btn("High beam", L"CarHighBeam", &c.carButton[kFnHighBeam], L"Buttons"),
        btn("Flash headlights", L"CarFlash", &c.carButton[kFnFlash], L"Buttons"),
        btn("Left indicator", L"CarIndicatorLeft", &c.carButton[kFnIndicatorLeft], L"Buttons"),
        btn("Right indicator", L"CarIndicatorRight", &c.carButton[kFnIndicatorRight], L"Buttons"),
        btn("Hazard lights", L"CarHazards", &c.carButton[kFnHazards], L"Buttons"),
        btn("Interior light", L"CarInteriorLight", &c.carButton[kFnInteriorLight], L"Buttons"),
        sub("Doors and more"),
        btn("Driver door", L"CarDriverDoor", &c.carButton[kFnDriverDoor], L"Buttons"),
        btn("Passenger door", L"CarPassengerDoor", &c.carButton[kFnPassengerDoor], L"Buttons"),
        btn("Hood", L"CarHood", &c.carButton[kFnHood], L"Buttons"),
        btn("Trunk", L"CarTrunk", &c.carButton[kFnTrunk], L"Buttons"),
        btn("Windows", L"CarWindows", &c.carButton[kFnWindows], L"Buttons"),
        btn("Engine on / off", L"CarEngine", &c.carButton[kFnEngine], L"Buttons"),
        sub("Driving"),
        btn("Cruise control button", L"CarCruise", &c.carButton[kFnCruise], L"Buttons"),
        btn("Speed limiter button", L"CarLimiter", &c.carButton[kFnLimiter], L"Buttons"),
        tog("Swap indicators", L"CarFunctions", L"SwapIndicators", &c.swapIndicators),
        head("Camera buttons"),
        btn("First person on / off", L"CameraCycle", &c.cameraKeys.next, L"Buttons"),
        btn("Go to cockpit", L"CameraCockpit", &c.cameraKeys.cockpit, L"Buttons"),
        btn("Go to tracked cockpit", L"CameraTracked", &c.cameraKeys.tracked, L"Buttons"),
        btn("Return to game view", L"CameraGame", &c.cameraKeys.game, L"Buttons"),
        head("Controller buttons"),
        btn("A - handbrake", L"a", &c.buttonSource[0], L"Buttons"),
        btn("B - smash window / melee", L"b", &c.buttonSource[1], L"Buttons"),
        btn("X - duck / auto drive", L"x", &c.buttonSource[2], L"Buttons"),
        btn("Y - exit vehicle", L"y", &c.buttonSource[3], L"Buttons"),
        btn("LB - holster / trunk menu", L"leftshoulder", &c.buttonSource[9], L"Buttons"),
        btn("RB - handbrake alt / drive-by", L"rightshoulder", &c.buttonSource[10], L"Buttons"),
        btn("Left stick - horn / nitro", L"leftstick", &c.buttonSource[7], L"Buttons"),
        btn("Right stick - look behind", L"rightstick", &c.buttonSource[8], L"Buttons"),
        btn("Back / View - change camera", L"back", &c.buttonSource[4], L"Buttons"),
        btn("Start / Menu - pause", L"start", &c.buttonSource[6], L"Buttons"),
        btn("D-pad up - phone", L"dpup", &c.buttonSource[11], L"Buttons"),
        btn("D-pad down - radar", L"dpdown", &c.buttonSource[12], L"Buttons"),
        btn("D-pad left - radio (hold)", L"dpleft", &c.buttonSource[13], L"Buttons"),
        btn("D-pad right - switch character", L"dpright", &c.buttonSource[14], L"Buttons"),
        sub("Radio, while it is held open"),
        btn("Radio - next station", L"RadioNext", &c.radioKey[0], L"Buttons"),
        btn("Radio - previous station", L"RadioPrevious", &c.radioKey[1], L"Buttons"),
        btn("Radio - on / off", L"RadioPower", &c.radioKey[2], L"Buttons"),
        sub("Layout"),
        tog("Wheel D-pad as D-pad", L"Buttons", L"WheelDpad", &c.povDpad),
        num("Button profile (per wheel)", L"Buttons", L"ActiveProfile", &g_buttonSlot, 1, 1, 3, 1, "", 0),
        head("Button test"),
        Item{ItemKind::Info, "", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0},
        head("Menu"),
        num("Menu theme", L"Menu", L"Theme", &c.menuTheme, 1, 0, 1, 1, "", 0),
        Item{ItemKind::Action, "Save", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActSave},
        Item{ItemKind::Action, "Undo changes (since menu opened)", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActUndo},
        Item{ItemKind::Action, "Save & close", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActSaveClose},
        Item{ItemKind::Action, "Close without saving", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActDiscardClose},
        Item{ItemKind::Action, "Setup guide", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActGuide},
        Item{ItemKind::Action, "Calibrate pedals", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActPedals},
#if WB_RESEARCH
        Item{ItemKind::Action, "Record gearbox test", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActGearStudy},
        Item{ItemKind::Action, "Record suspension test", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActSuspension},
        Item{ItemKind::Action, "Record road test", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActRoad},
#endif
        Item{ItemKind::Action, g_advancedLabel, nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActAdvanced},
        Item{ItemKind::Action, "Copy setup code", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActCopySetup},
        Item{ItemKind::Action, "Read setup code", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActReadSetup},
        Item{ItemKind::Action, "Apply setup code", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActApplySetup},
        Item{ItemKind::Action, "Record drive", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActSession},
        Item{ItemKind::Action, "Create local report ZIP", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActReport},
        Item{ItemKind::Action, "Change menu key", nullptr, nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, "", 0, kActMenuKey},
    };
    // Folders on the first page; each holds a few pages (see kGroups).
    g_groupFirst = static_cast<int>(g_items.size());
    for (const auto& gr : kGroups) g_items.push_back(head(gr.name));
    for (Item& it : g_items)
        for (const auto& h : kHelp)
            if (std::strcmp(it.label, h.label) == 0 ||
                (it.label == g_advancedLabel && std::strcmp(h.label, "Show advanced settings") == 0)) { it.help = h.help; break; }
    for (int i = g_groupFirst; i < static_cast<int>(g_items.size()); ++i) g_items[i].help = kGroups[i - g_groupFirst].help;
}

std::string narrow(const wchar_t* w);
std::string inputName(const wchar_t* name) { return narrow(deviceName(name).c_str()); }

std::string connectedExtras() {
    std::string found;
    for (const auto& name : g_extraName) {
        const auto extra = inputName(name);
        if (!extra.empty()) found += (found.empty() ? "" : ", ") + extra;
    }
    return found;
}
std::string buttonRole(int b);
// The keyboard and setup screens run on the script thread. The worker
// keeps its old profile until the full calibration has been saved.
wb::PedalLearn g_learn;
bool g_clutchOnly = false;
std::string g_clutchResult;
uint64_t g_clutchResultAt = 0;

bool savePedals(const SetupSample& sample, const wb::PedalLearn& learn, bool clutchOnly) {
    const std::wstring ini = iniFile();
    const bool moza = std::wcscmp(sample.profile, L"MOZA") == 0;
    const std::wstring profile = std::wstring(L"Profile.") + sample.profile;
    struct Change { std::wstring section, key, value, before; };
    std::vector<Change> changes;
    auto add = [&](const std::wstring& section, const std::wstring& key, const std::wstring& value) {
        wchar_t before[512]{};
        GetPrivateProfileStringW(section.c_str(), key.c_str(), L"\x01", before, 512, ini.c_str());
        changes.push_back({section, key, value, before});
    };
    const wchar_t* names[] = {L"Throttle", L"Brake", L"Clutch"};
    for (int i = clutchOnly ? 2 : 0; i < 3; ++i) {
        const auto& binding = learn.binding[i];
        const std::wstring sec = moza ? (i == 2 ? L"Gearbox" : names[i]) : profile;
        const std::wstring prefix = moza && i != 2 ? L"" : names[i];
        if (i == 2) add(sec, L"ClutchEnabled", binding.axis >= 0 ? L"1" : L"0");
        if (binding.axis < 0) continue;
        add(sec, prefix + L"Axis", kAxisNames[binding.axis]);
        add(sec, prefix + L"Rest", std::to_wstring(binding.rest));
        add(sec, prefix + L"Full", std::to_wstring(binding.full));
    }
    // Touch only the relevant keys. Roll back earlier writes on error.
    if (setupSample().session != learn.session) return false;
    size_t done = 0;
    for (const auto& c : changes) {
        if (!iniWrite(c.section.c_str(), c.key.c_str(), c.value.c_str(), ini.c_str())) {
            log(fmt(L"Pedal setup: could not write [%ls] %ls.", c.section.c_str(), c.key.c_str()));
            while (done) {
                const auto& old = changes[--done];
                if (!iniWrite(old.section.c_str(), old.key.c_str(),
                        old.before == L"\x01" ? nullptr : old.before.c_str(), ini.c_str()))
                    log(L"Pedal setup: could not restore an INI key. Check the saved pedal settings.");
            }
            return false;
        }
        ++done;
    }
    g_reloadPedals.store(true);
    return true;
}

void finishPedals(const char* message) {
    if (g_clutchOnly) {
        g_clutchResult = message;
        g_clutchResultAt = GetTickCount64();
    } else if (*message) {
        toast(message);
    }
    g_clutchOnly = false;
    g_learn = {};
}

void beginPedals(bool clutchOnly) {
    const SetupSample s = setupSample();
    if (!s.at || (!clutchOnly && !s.neutral)) { toast("Waiting for fresh wheel input"); return; }
    g_learn = {};
    g_clutchOnly = clutchOnly;
    g_learn.phase = wb::PedalLearn::Press;
    g_learn.session = s.session;
    g_learn.steering = s.steering;
    g_learn.rest = s.raw;
    g_learn.started = s.at;
    if (clutchOnly) {
        g_learn.step = 2;
        g_learn.binding[0].axis = s.axes[0];
        g_learn.binding[1].axis = s.axes[1];
    }
}

void commitPedals() {
    const SetupSample s = setupSample();
    if (!s.at || s.session != g_learn.session) { finishPedals("Input lost. Start again."); return; }
    if (g_learn.phase != wb::PedalLearn::Review || !s.neutral) return;
    if (!g_learn.atRest(s.raw)) { toast("Release all pedals before saving"); return; }
    if (!savePedals(s, g_learn, g_clutchOnly)) { finishPedals("Save failed. Check WheelBridge.log"); return; }
    finishPedals(g_clutchOnly ? "Clutch saved" : "Pedals saved. Check the bars.");
}

void updatePedals() {
    if (g_learn.phase == wb::PedalLearn::Off) return;
    const SetupSample s = setupSample();
    if (!s.at || s.session != g_learn.session) { finishPedals("Input lost. Start again."); return; }
    if (!s.neutral) return;
    if (ageMs(s.at, g_learn.started) > 30000) { finishPedals("Timed out. No changes."); return; }
    g_learn.sample(s.raw, s.at);
    if (g_clutchOnly && g_learn.phase == wb::PedalLearn::Review) commitPedals();
}

// The wheel base's type: as set, or detected from the wheel's name.
wb::tune::Base detectedBase() {
    std::wstring w = deviceName(g_wheelName);
    std::string n(w.begin(), w.end());
    return wb::tune::detect(n, g_wheelVid.load());
}
wb::tune::Base currentBase() {
    const auto t = static_cast<wb::tune::Base>(std::lround(g_cfg.ffb.wheelType));
    return t == wb::tune::Base::Auto ? detectedBase() : t;
}

// Shifter wizard: Reverse, then 1st to 6th, each learned from the shifter.
const int kWizardGears[] = {0, 1, 2, 3, 4, 5, 6};
const char* const kWizardAsk[] = {"Shift into Reverse", "Now 1st gear", "Now 2nd gear", "Now 3rd gear",
                                  "Now 4th gear", "Now 5th gear", "Now 6th gear"};
void wizardLearn() {
    const int gear = kWizardGears[g_wizardStep];
    for (int i = 0; i < static_cast<int>(g_items.size()); ++i)
        if (g_items[i].kind == ItemKind::Button && g_items[i].button == &g_cfg.shifterGear[gear]) {
            g_learning = i;
            g_learnBaseline = g_buttonsDown.load();
            for (int k = 0; k < kButtonBanks; ++k) g_learnShBaseline[k] = g_extraDown[k].load();
            toast(kWizardAsk[g_wizardStep]);
            return;
        }
    g_wizardStep = -1;
}
// Detect handbrake: the next shifter / handbrake axis pulled past half sets
// the handbrake device and axis (the wheel thread reports axis moves).
uint64_t g_hbDetectAt = 0, g_hbDetectSeen = 0;
void handbrakeDetectTick() {
    if (!g_hbDetectAt) return;
    const uint64_t now = GetTickCount64(), at = g_shAxisAt.load();
    if (at != g_hbDetectSeen && g_shAxisPct.load() >= 50) {
        const int dev = std::clamp(g_shAxisDev.load(), 0, kExtraMax - 1), axis = std::clamp(g_shAxisMoved.load(), 0, 7);
        {
            std::lock_guard<std::mutex> lock(g_cfgLock);
            g_cfg.shifterHbDevice = dev + 1;
            g_cfg.shifterHbAxis = axis + 1;
            g_cfg.shifterHbAnalog = true;
        }
        g_menuDirty = true;
        g_hbDetectAt = 0;
        const std::string n = inputName(g_extraName[dev]);
        log(fmt(L"Handbrake detected: device %d (%hs), axis %ls.", dev + 1, n.c_str(), kAxisNames[axis]));
        char msg[96];
        std::snprintf(msg, sizeof(msg), "Handbrake: %s axis %ls - Save to keep", n.empty() ? "device" : n.c_str(), kAxisNames[axis]);
        toast(msg);
    } else if (now - g_hbDetectAt > 10000) {
        g_hbDetectAt = 0;
        toast("No handbrake axis moved - is it plugged in?");
    }
}
void startShifterWizard() {
    g_wizardStep = 0;
    log(L"Shifter wizard: started.");
    wizardLearn();
}

std::string itemValue(const Item& it, bool learning) {
    char buf[96];
    if (it.kind == ItemKind::Run) {
        if (it.action == kActTune && g_tuning.load()) {
            std::lock_guard<std::mutex> lock(g_tuneLock);
            std::snprintf(buf, sizeof(buf), "Drive... %d%%", static_cast<int>(g_tuner.progress() * 100));
            return buf;
        }
        if (it.action == kActShifterWizard && g_wizardStep >= 0) return "Shift as asked...";
        if (it.action == kActDetectHandbrake && g_hbDetectAt) return "Pull it all the way...";
        return "Enter to start";
    }
    if (it.value == &g_cfg.ffb.wheelType) {
        const auto t = static_cast<wb::tune::Base>(std::lround(g_cfg.ffb.wheelType));
        if (t != wb::tune::Base::Auto) return wb::tune::baseName(t);
        std::snprintf(buf, sizeof(buf), "Auto (%s)", wb::tune::baseName(detectedBase()));
        return buf;
    }
    if (it.kind == ItemKind::ClutchDetect) {
        if (g_clutchOnly) {
            if (g_learn.phase == wb::PedalLearn::Retry) return "Release all, then retry";
            return g_learn.phase == wb::PedalLearn::Press ? "Press clutch fully..." : "Now release it...";
        }
        if (!g_clutchResult.empty() && ageMs(GetTickCount64(), g_clutchResultAt) < 8000) return g_clutchResult;
        return "Enter to start";
    }
    if (it.kind == ItemKind::Info) {
        const int b = g_lastButton.load();
        if (b < 0 || GetTickCount64() - g_lastButtonAt.load() > 4000) return "Press any wheel button...";
        if (hatName(b)) return std::string(hatName(b)) + ": " + buttonRole(b);
        std::snprintf(buf, sizeof(buf), "Button %d: %s", b, buttonRole(b).c_str());
        return buf;
    }
    if (it.value == &g_cfg.shifterHbDevice) {
        const int i = std::clamp(static_cast<int>(g_cfg.shifterHbDevice), 0, kExtraMax);
        if (i == 0) return "Auto";
        const std::string n = inputName(g_extraName[i - 1]);
        std::snprintf(buf, sizeof(buf), "%d: %s", i, n.empty() ? "not connected" : n.c_str());
        return buf;
    }
    if (!g_cfg.gear.stall && (it.flag == &g_cfg.shifterClutch || it.value == &g_cfg.gear.clutchShock)) return "Needs Engine can stall";
    if (it.value == &g_cfg.tele.driftStyle) return g_cfg.tele.driftStyle > 0.5 ? "Analysis" : "Points";
    if (it.value == &g_cfg.shifterHbAxis) {
        const int i = std::clamp(static_cast<int>(g_cfg.shifterHbAxis), 0, 8);
        if (i == 0) return "Auto (handbrake devices)";
        std::snprintf(buf, sizeof(buf), "%d: %ls", i, kAxisNames[i - 1]);
        return buf;
    }
    if(it.value==&g_transmission) return !g_profileModel?"Unavailable":g_transmission==1?"Manual":g_transmission==2?"Automatic":"Default";
    if (it.value == &g_cfg.feelPreset) {
        const int i = std::clamp(static_cast<int>(g_cfg.feelPreset), 0, kPresetCount - 1);
        static const char* const names[] = {"Off (your settings)", "Elegy (grip, AWD)", "Futo (drift, RWD)", "City (light, easy, manual)",
                                            "Muscle (V8, RWD)", "Supercar (grip, mid-engine)", "Rally (AWD, loose)", "SUV (big, soft)"};
        return names[i];
    }
    if (it.value == &g_cfg.gear.driftMode) {
        static const char* modes[]={"Custom","Off","Street","Training"};
        return modes[std::clamp(int(g_cfg.gear.driftMode),0,3)];
    }
    if (it.value == &g_cfg.menuTheme) return g_cfg.menuTheme > 0.5 ? "Neon" : "Racing";
    if (it.value == &g_cfg.hud.phoneMode) {
        const int m = static_cast<int>(g_cfg.hud.phoneMode);
        return m == 0 ? "Stays" : m == 1 ? "Dimmed" : "Hidden";
    }
    if (it.value == &g_cfg.ffb.style) {
        const int st = static_cast<int>(g_cfg.ffb.style);
        return st == 1 ? "Classic spring" : st == 2 ? "Off" : "Realistic";
    }
    if (it.value == &g_cfg.leds.protocol) {
        const int p = static_cast<int>(g_cfg.leds.protocol);
        return p == 1 ? "Older firmware" : p == 2 ? "Newer firmware" : "Both (auto)";
    }
    if (it.value == &g_cfg.hud.skinIndex) {
        if (g_skinNames.empty()) return "No skins found";
        const int i = std::clamp(static_cast<int>(g_cfg.hud.skinIndex), 0, static_cast<int>(g_skinNames.size()) - 1);
        return narrow(g_skinNames[i].c_str());
    }
    if (it.value == &g_buttonSlot) {
        std::snprintf(buf, sizeof(buf), "%s %d", inputName(g_wheelBrand).c_str(), static_cast<int>(g_buttonSlot));
        return buf;
    }
    if (it.kind == ItemKind::Toggle) return *it.flag ? "On" : "Off";
    if (it.kind == ItemKind::Button) {
        const int fn = bindIdOf(it);
        if (learning) return fn >= 0 ? "Press a button, key or 2 pad buttons..." : "Press a button...";
        auto one = [&](int b) {
            if (hatName(b)) return std::string(hatName(b));
            const int xs = extraSlot(b);
            if (xs == 0) std::snprintf(buf, sizeof(buf), "Shifter %d", b - 64);
            else if (xs > 0) std::snprintf(buf, sizeof(buf), "%s%d %d", g_extraHandbrake[xs] ? "Handbrake" : "Device", xs + 1, (b - 64) % 64);
            else std::snprintf(buf, sizeof(buf), "Button %d", b);
            return std::string(buf);
        };
        std::string out;
        auto add = [&](const std::string& part) { out += (out.empty() ? "" : ", ") + part; };
        if (*it.button >= 0) add(one(*it.button));
        if (fn >= 0) {
            const BindSet& bs = g_cfg.binds;
            if (bs.alt[fn] >= 0) add(one(bs.alt[fn]));
            if (bs.key[fn] > 0) add("Key " + keyName(static_cast<UINT>(bs.key[fn])));
            if (bs.pad[fn] >= 0) add("Pad");
        }
        return out.empty() ? "Not set" : out;
    }
    std::snprintf(buf, sizeof(buf), "%.*f%s", it.decimals, *it.value * it.scale, it.unit);
    return buf;
}

// Items that belong to a button layout (saved per wheel brand and slot).
bool isLayoutItem(const Item& it) {
    return it.kind == ItemKind::Button || (it.kind == ItemKind::Toggle && it.key && std::wcscmp(it.key, L"WheelDpad") == 0);
}

void saveButtonLayout(const std::wstring& section) {
    const std::wstring ini = iniFile();
    for (const Item& it : g_items) {
        if (!isLayoutItem(it)) continue;
        wchar_t buf[16];
        if (it.kind == ItemKind::Button) swprintf_s(buf, L"%d", *it.button);
        else swprintf_s(buf, L"%d", *it.flag ? 1 : 0);
        iniWrite(section.c_str(), it.key, buf, ini.c_str());
    }
    for (int f = 0; f < wb::bind::kCount; ++f) {   // second buttons (none: key removed)
        wchar_t buf[16]; swprintf_s(buf, L"%d", g_cfg.binds.alt[f]);
        iniWrite(section.c_str(), (std::wstring(kBindKey[f]) + L"2").c_str(), g_cfg.binds.alt[f] >= 0 ? buf : nullptr, ini.c_str());
    }
}

// Loads a layout into the settings (caller holds g_cfgLock). A layout never
// saved yet: the MOZA slot 1 takes the original [Buttons]/[Gearbox] keys,
// any other starts empty.
void loadButtonLayout(const std::wstring& section) {
    const bool exists = iniString(section.c_str(), L"a", L"\x01") != L"\x01";
    const bool legacy = !exists && section == L"Buttons.MOZA.1";
    for (const Item& it : g_items) {
        if (!isLayoutItem(it)) continue;
        const wchar_t* from = exists ? section.c_str() : (legacy ? it.section : nullptr);
        if (it.kind == ItemKind::Button) {
            const long v = from ? iniLong(from, it.key, -1) : -1;
            *it.button = (v >= 0 && v < kButtonLimit) ? static_cast<int>(v) : -1;
        } else {
            *it.flag = from ? iniBool(from, it.key, false) : false;
        }
    }
    for (int f = 0; f < wb::bind::kCount; ++f) {
        const long v = exists ? iniLong(section.c_str(), (std::wstring(kBindKey[f]) + L"2").c_str(), -1) : -1;
        g_cfg.binds.alt[f] = (v >= 0 && v < kButtonLimit) ? static_cast<int>(v) : -1;
    }
    g_loadedButtonSection = section;
    log(L"Button layout " + section + (exists ? L" loaded." : legacy ? L" taken from the original settings." : L" is new (empty)."));
}

// Built-in car profiles. The Elegy ('90 Annis Elegy, every variant): the
// game's Skyline GT-R (R32) - 1,450 kg, AWD, 5 gears. Real car: RB26DETT
// twin-turbo inline-6 revving to 8,000 rpm (peak power at 6,800), ATTESA
// E-TS all-wheel drive (rear-biased, up to 50 % to the front when the rear
// slips), hydraulic power steering with 2.6 turns lock to lock (936 deg),
// firm multi-link suspension and a nose-heavy iron-block six.
CarProfile presetDefaults(int preset) {
    const uint64_t model = preset == 1 ? kModelElegy : (preset == 2 ? kModelFuto : 0);
    CarProfile p;
    p.gripLimit = g_cfg.ffb.gripLimit;
    p.gripDrop = g_cfg.ffb.gripDrop;
    p.cylinders = g_cfg.ffb.cylinders;
    p.shiftAt = g_cfg.hud.shiftAt;
    p.lockDeg = g_cfg.wheelRotation;
    p.selfSteer = g_cfg.ffb.selfSteer;
    p.frontLock = g_cfg.ffb.frontLock;
    if (model == kModelElegy) {
        p.builtIn = p.enabled = true;
        p.name = L"Elegy";
        p.force = 100;        // weighting "just right" (period road tests)
        p.weight = 112;       // hydraulic rack and a heavy six over the nose
        p.caster = 115;       // unwinds firmly out of corners
        p.damper = 90;        // crisp hydraulic response, not syrupy
        p.stiffness = 100;
        p.texture = 120;      // firm 90s multi-link: you feel the road
        p.steerSpeed = 100;
        p.speedBoost = 100;
        p.realLock = false;   // your own steering speed by default
        p.lockDeg = 936;      // 2.6 turns lock to lock
        p.gripLimit = 1.0;    // 90s 16-inch tyres
        p.gripDrop = 45;      // nose-heavy: goes light before it pushes wide
        p.awdPull = 60;       // ATTESA E-TS pulls the nose straight under power
        p.engineVib = 100;
        p.cylinders = 6;      // RB26: smooth straight-six
        p.jolts = 110;        // stiff chassis
        p.shiftKick = 125;    // notchy 5-speed, firm mounts
        p.shiftAt = 95;       // revs out: shift late
        p.selfSteer = 50;     // RWD-biased: it still self-steers when the tail steps out
    } else if (model == kModelFuto) {
        // The Futo ('85 Karin Futo): the game's AE86 Levin - 900 kg, RWD, 5
        // gears, "dangerously poor traction". Real car: 4A-GE 1.6 twin-cam
        // four with a 7,500 rpm redline, unassisted rack (about 3 turns lock
        // to lock, light and quick off centre with plenty of road feel), 53:47
        // weight, solid four-link rear axle on 185/60R14 tyres: the drift icon.
        p.builtIn = p.enabled = true;
        p.name = L"Futo";
        p.force = 95;         // light car
        p.weight = 92;        // no power steering, but light and quick off centre
        p.caster = 110;       // unwinds eagerly
        p.damper = 70;        // lets the wheel spin into opposite lock
        p.stiffness = 90;
        p.texture = 130;      // plenty of road feel; a solid rear axle
        p.steerSpeed = 100;
        p.speedBoost = 30;    // a predictable rack for drifting, not one that quickens with speed
        p.realLock = false;
        p.lockDeg = 1080;     // about 3 turns lock to lock
        p.gripLimit = 0.85;   // skinny 14-inch tyres
        p.gripDrop = 30;      // balanced 53:47, not nose-heavy
        p.awdPull = 0;        // rear-wheel drive
        p.selfSteer = 85;     // snaps toward opposite lock the moment the tail steps out
        p.frontLock = 40;
        p.engineVib = 115;    // buzzy high-revving four, firm mounts
        p.cylinders = 4;
        p.jolts = 115;        // stiff springs, solid axle
        p.shiftKick = 130;    // short, direct 5-speed
        p.shiftAt = 96;       // revs to the limiter
    } else if (preset == 3) {
        // City: a kei car for easy everyday driving, after the Daihatsu Mira
        // Tocot - about 700 kg, front-wheel drive, a 658 cc three-cylinder,
        // light electric power steering (a 4.4 m turning circle) and soft
        // suspension on 155/65R14 tyres. The real car is a CVT; this one is
        // a manual (choosing City turns the manual gearbox on).
        p.builtIn = p.enabled = true;
        p.name = L"City";
        p.force = 70;         // light car, light everything
        p.weight = 60;        // electric assist: parking-lot light
        p.caster = 85;        // returns to centre gently, never snaps
        p.damper = 85;
        p.stiffness = 80;     // soft and forgiving around the centre
        p.texture = 75;       // soft suspension filters the road
        p.steerSpeed = 115;   // quick for junctions and parking
        p.speedBoost = 60;    // calm at speed
        p.realLock = false;
        p.lockDeg = 1000;     // about 2.8 turns lock to lock
        p.centerSoft = 30;    // calm around center, like a variable-ratio road car
        p.gripLimit = 0.8;    // narrow eco tyres
        p.gripDrop = 40;      // front-drive: the wheel goes light as it pushes wide
        p.awdPull = 0;        // front-wheel drive
        p.selfSteer = 15;     // front-drive: little pull to opposite lock
        p.engineVib = 120;    // a three-cylinder you can feel at idle
        p.cylinders = 3;
        p.jolts = 80;         // soft springs
        p.shiftKick = 60;     // light, easy shifts
        p.shiftAt = 85;       // short-shift: city driving, not the redline
    } else if (preset == 4) {
        // Muscle: a late-60s American V8 coupe - about 1,600 kg, rear-wheel
        // drive, over-assisted recirculating-ball steering (3.5 turns lock to
        // lock, vague on centre), soft springs and a big lumpy V8 whose torque
        // breaks the rear tyres loose.
        p.builtIn = p.enabled = true;
        p.name = L"Muscle";
        p.force = 100;
        p.weight = 85;        // light, over-assisted power steering
        p.caster = 90;
        p.damper = 110;       // a heavy car: the wheel moves with weight
        p.stiffness = 75;     // vague around the centre
        p.texture = 90;
        p.steerSpeed = 90;    // slow box: more wheel for the same corner
        p.speedBoost = 80;
        p.realLock = false;
        p.lockDeg = 1260;     // 3.5 turns lock to lock
        p.gripLimit = 0.85;   // period tyres
        p.gripDrop = 35;
        p.awdPull = 0;        // rear-wheel drive
        p.selfSteer = 70;     // the tail steps out under power
        p.engineVib = 130;    // a lumpy big-block at idle
        p.cylinders = 8;
        p.jolts = 95;         // soft springs, heavy body
        p.shiftKick = 140;    // a heavy clunk into gear
        p.shiftAt = 88;       // all torque: shift early
    } else if (preset == 5) {
        // Supercar: a modern mid-engine car - about 1,550 kg, wide tyres,
        // a quick rack (2.2 turns lock to lock), stiff and stable at speed,
        // lots of grip with a sharp edge when it finally lets go.
        p.builtIn = p.enabled = true;
        p.name = L"Supercar";
        p.force = 110;
        p.weight = 105;
        p.caster = 105;
        p.damper = 95;
        p.stiffness = 115;    // precise on centre
        p.texture = 110;
        p.steerSpeed = 110;   // quick rack
        p.speedBoost = 70;    // calm and stable at high speed
        p.realLock = false;
        p.lockDeg = 800;      // 2.2 turns lock to lock
        p.gripLimit = 1.3;    // wide performance tyres
        p.gripDrop = 55;      // little warning: it lets go sharply
        p.awdPull = 40;       // all-wheel drive helps put the power down
        p.selfSteer = 45;
        p.engineVib = 90;     // a smooth V10 behind you
        p.cylinders = 10;
        p.jolts = 110;        // stiff chassis
        p.shiftKick = 140;    // a fast dual-clutch bang
        p.shiftAt = 97;       // revs out to the limiter
    } else if (preset == 6) {
        // Rally: an all-wheel-drive rally car - about 1,300 kg, a turbo four,
        // a quick rack (2.5 turns), long-travel suspension and gravel tyres:
        // lots of feel through the wheel and made to slide.
        p.builtIn = p.enabled = true;
        p.name = L"Rally";
        p.force = 105;
        p.weight = 95;
        p.caster = 110;       // unwinds quickly out of a slide
        p.damper = 75;        // lets the wheel flick into opposite lock
        p.stiffness = 95;
        p.texture = 150;      // you feel every stone
        p.steerSpeed = 110;
        p.speedBoost = 40;    // a predictable rack for sliding
        p.realLock = false;
        p.lockDeg = 900;      // 2.5 turns lock to lock
        p.gripLimit = 0.9;    // loose-surface tyres
        p.gripDrop = 35;
        p.awdPull = 70;       // all-wheel drive pulls it straight under power
        p.selfSteer = 75;     // slides want opposite lock
        p.engineVib = 115;
        p.cylinders = 4;
        p.jolts = 130;        // jumps, ruts and landings
        p.shiftKick = 135;    // a dog-box kick
        p.shiftAt = 94;
    } else if (preset == 7) {
        // SUV: a full-size SUV or pickup - about 2,400 kg, four-wheel drive,
        // slow steering (3.6 turns), soft long-travel suspension and tall
        // tyres: big, calm and comfortable.
        p.builtIn = p.enabled = true;
        p.name = L"SUV";
        p.force = 90;
        p.weight = 80;        // light assisted steering
        p.caster = 80;
        p.damper = 120;       // a lot of mass behind the wheel
        p.stiffness = 70;     // soft on centre
        p.texture = 70;       // tall tyres and soft springs filter the road
        p.steerSpeed = 85;    // slow steering
        p.speedBoost = 50;    // calm on the highway
        p.realLock = false;
        p.lockDeg = 1300;     // 3.6 turns lock to lock
        p.centerSoft = 30;    // calm around center, like a variable-ratio road car
        p.gripLimit = 0.75;   // high, heavy, all-season tyres
        p.gripDrop = 45;      // it pushes wide and the wheel goes light
        p.awdPull = 30;       // four-wheel drive
        p.selfSteer = 20;
        p.engineVib = 110;
        p.cylinders = 8;
        p.jolts = 80;         // long-travel suspension soaks up bumps
        p.shiftKick = 80;     // a smooth gearbox
        p.shiftAt = 85;       // a lazy, torquey V8
    }
    return p;
}

bool sameProfile(const CarProfile& a, const CarProfile& b) {
    return a.enabled == b.enabled && a.force == b.force && a.weight == b.weight && a.caster == b.caster &&
           a.damper == b.damper && a.stiffness == b.stiffness && a.texture == b.texture &&
           a.steerSpeed == b.steerSpeed && a.speedBoost == b.speedBoost && a.engineVib == b.engineVib &&
           a.jolts == b.jolts && a.shiftKick == b.shiftKick && a.gripLimit == b.gripLimit &&
           a.gripDrop == b.gripDrop && a.awdPull == b.awdPull && a.cylinders == b.cylinders &&
           a.shiftAt == b.shiftAt && a.realLock == b.realLock && a.lockDeg == b.lockDeg &&
           a.selfSteer == b.selfSteer && a.frontLock == b.frontLock && a.centerSoft == b.centerSoft;
}

// A car's section is written once it differs from what it would be without
// one (so an untouched built-in profile keeps getting Wheel Bridge's updates).
bool carProfileWorthSaving() {
    if (!g_carSection[0] || !g_cfg.car.known) return false;
    wchar_t probe[8] = L"";
    GetPrivateProfileStringW(g_carSection, L"Enabled", L"", probe, 8, (iniFile()).c_str());
    return probe[0] || !sameProfile(g_cfg.car, presetDefaults(static_cast<int>(g_cfg.feelPreset)));
}

// Writes the chosen preset's values (once they differ from its built-in ones).
void savePresetValues() {
    if (!carProfileWorthSaving()) return;
    const std::wstring ini = iniFile();
    for (const Item& it : g_items) {
        if (it.section != g_carSection || it.kind != ItemKind::Number || !it.value) continue;
        wchar_t buf[64];
        swprintf_s(buf, L"%.*f", it.decimals, *it.value * it.scale);
        iniWrite(it.section, it.key, buf, ini.c_str());
    }
    iniWrite(g_carSection, L"RealSteeringLock", g_cfg.car.realLock ? L"1" : L"0", ini.c_str());
}

void saveMenu() {
    const std::wstring ini = iniFile();
    const bool saveCar = carProfileWorthSaving();
    for (const Item& it : g_items) {
        if (it.kind == ItemKind::Header || it.kind == ItemKind::Action || isLayoutItem(it)) continue;
        if (!it.section || !it.section[0]) continue;
        if (it.section == g_carSection && !saveCar) continue;
        wchar_t buf[64];
        if (it.kind == ItemKind::Toggle) swprintf_s(buf, L"%d", *it.flag ? 1 : 0);
        else swprintf_s(buf, L"%.*f", it.decimals, *it.value * it.scale);
        iniWrite(it.section, it.key, buf, ini.c_str());
    }
    saveButtonLayout(g_loadedButtonSection.empty() ? buttonSection() : g_loadedButtonSection);
    iniWrite(L"HUD", L"Skin", g_cfg.hud.skin.c_str(), ini.c_str());
    for (int k = 0; k < wb::layout::kTeleParts; ++k) {   // telemetry blocks moved apart (none: keys removed)
        const auto& pt = g_cfg.tele.part[k];
        const std::wstring n = kTelePartKey[k];
        wchar_t bx[32], by[32], bs[32];
        swprintf_s(bx, L"%.1f", pt.x); swprintf_s(by, L"%.1f", pt.y); swprintf_s(bs, L"%.0f", pt.size);
        iniWrite(L"Telemetry", (n + L"X").c_str(), pt.x >= 0 ? bx : nullptr, ini.c_str());
        iniWrite(L"Telemetry", (n + L"Y").c_str(), pt.x >= 0 ? by : nullptr, ini.c_str());
        iniWrite(L"Telemetry", (n + L"Size").c_str(), pt.x >= 0 ? bs : nullptr, ini.c_str());
    }
    log(L"Settings saved from the in-game menu.");
}

// Undo: the settings as last saved (or as loaded).
Config g_savedCfg;
double g_savedSlot = 1;
void rememberSaved() {
    std::lock_guard<std::mutex> lock(g_cfgLock);
    g_savedCfg = g_cfg;
    g_savedSlot = g_buttonSlot;
    g_previousTransmission=g_transmission;
}
void undoToSaved() {
    std::lock_guard<std::mutex> lock(g_cfgLock);
    g_cfg = g_savedCfg;
    g_buttonSlot = g_savedSlot;
    if(g_profileModel&&g_previousTransmission!=g_transmission)storeTransmission(g_previousTransmission);
    g_loadedButtonSection = buttonSection();
    const int preset = static_cast<int>(g_cfg.feelPreset);
    if (preset > 0) swprintf_s(g_carSection, L"Preset.%ls", kPresetNames[preset]);
    else g_carSection[0] = L'\0';
    std::snprintf(g_carHeader, sizeof(g_carHeader), "Driving feel preset: %ls", kPresetNames[preset]);
}

// A driving feel preset for every car: its built-in values, with your
// customised ones from [Preset.<name>] on top.
void selectPreset(int preset) {
    preset = std::clamp(preset, 0, kPresetCount - 1);
    CarProfile p = presetDefaults(preset);
    p.known = p.enabled = preset > 0;
    wchar_t sec[40] = L"";
    if (preset) swprintf_s(sec, L"Preset.%ls", kPresetNames[preset]);
    if (preset) {
        auto rd = [&](const wchar_t* key, double& v, double lo, double hi) { v = std::clamp(iniDouble(sec, key, v), lo, hi); };
        p.name = kPresetNames[preset];
        rd(L"Force", p.force, 0, 200);   // values you customised
        rd(L"Weight", p.weight, 0, 200);
        rd(L"Caster", p.caster, 0, 200);
        rd(L"Damper", p.damper, 0, 200);
        rd(L"Stiffness", p.stiffness, 25, 200);
        rd(L"Texture", p.texture, 0, 200);
        rd(L"SteeringSpeed", p.steerSpeed, 25, 200);
        rd(L"SpeedBoost", p.speedBoost, 0, 200);
        p.realLock = iniBool(sec, L"RealSteeringLock", p.realLock);
        rd(L"SteeringLock", p.lockDeg, 180, 1800);
        rd(L"CenterSoftness", p.centerSoft, 0, 80);
        rd(L"GripLimitG", p.gripLimit, 0.5, 2.0);
        rd(L"GripDropOff", p.gripDrop, 0, 100);
        rd(L"AwdPull", p.awdPull, 0, 100);
        rd(L"EngineVibration", p.engineVib, 0, 200);
        rd(L"EngineCylinders", p.cylinders, 1, 12);
        rd(L"BumpsAndLandings", p.jolts, 0, 200);
        rd(L"ShiftKick", p.shiftKick, 0, 200);
        rd(L"ShiftLightAt", p.shiftAt, 50, 100);
        rd(L"CounterSteer", p.selfSteer, 0, 100);
        rd(L"FrontWheelLock", p.frontLock, 20, 70);
    }
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        wcsncpy_s(g_carSection, sec, _TRUNCATE);
        g_cfg.feelPreset = preset;
        g_cfg.car = p;
    }
    std::snprintf(g_carHeader, sizeof(g_carHeader), "Driving feel preset: %ls", kPresetNames[preset]);
    log(fmt(L"Driving feel preset: %ls.", kPresetNames[preset]));
}

// A short message shown at the top of the screen (ViceHook's own
// notifications do not show in this game).
std::string g_toast;
uint64_t g_toastAt = 0;
void toast(const char* text) {
    g_toast = text;
    g_toastAt = GetTickCount64();
}

// ---------------------------------------------------------------------------
// First-run setup guide: the settings that matter most, one step at a time,
// shown the first time the menu opens (again from the menu: Setup guide).
struct GuideStep {
    const char* title;
    const char* lines[3];
    const char* item;   // the menu setting this step adjusts (Left / Right), or none
    int live;           // 0 none, 1 wheel position, 2 pedals, 3 shifter
};
const GuideStep kGuide[] = {
    {"Welcome to Wheel Bridge", {"A one-minute setup for your wheel and pedals.",
        "Each step changes one setting; everything saves by itself.",
        "Skip with Esc. Run it again any time: menu > Setup guide."}, nullptr, 0},
    {"Wheel software", {"In your wheel's own software (MOZA Pit House, G HUB...):",
        "rotation 900 degrees, its own centering spring OFF.",
        "Set the same rotation here. Turn the wheel to check."}, "Wheel rotation (Pit House)", 1},
    {"Steering speed", {"How quickly the car steers for how far you turn.",
        "1.0x: full lock at the end of the wheel. Higher: quicker.",
        "Turn the wheel: the bar shows where the car's lock is."}, "Steering speed (gain)", 1},
    {"Force feedback", {"How hard the wheel pushes back. 70-100% suits most wheels.",
        "Too strong or rattly? Lower it here or later in",
        "Force feedback, where every effect has its own setting."}, "Overall strength", 0},
    {"Driving feel", {"A feel preset for every car (customise it later in the menu).",
        "Elegy grip AWD,  Futo drift,  City easy manual,  Muscle V8,",
        "Supercar,  Rally,  SUV.   Off: your settings as they are."}, "Preset", 0},
    {"Pedals", {"Check the bars. Driving inputs are muted on this page.",
        "To remap, release all pedals and press Right.",
        "Enter keeps the current settings."}, nullptr, 2},
    {"Gears", {"Manual: you shift (paddles, or a shifter mapped in menu > Shifter).",
        "Paddles: menu > Button mapping > Gear buttons > Shift up / Shift down.",
        "Automatic: leave this off."}, "Manual gearbox", 3},
    {"Speedometer", {"A racing speedometer with skins, shift light and warning lights.",
        "Skins, size and position: menu > Speedometer.",
        ""}, "Speedometer on", 0},
    {"All set!", {"\\ opens the menu any time. Settings save by themselves.",
        "Problems? Send WheelBridge.log from the mods folder.",
        "Enter: close."}, nullptr, 0},
};
constexpr int kGuideSteps = static_cast<int>(sizeof(kGuide) / sizeof(kGuide[0]));
int g_guideStep = -1;   // -1: not showing
bool g_pedalsOnly = false;

bool onPedalPage() {
    return g_guideStep >= 0 && g_guideStep < kGuideSteps && kGuide[g_guideStep].live == 2;
}

// Both menu themes use the same sample and the same provisional mappings.
struct GuidePreview {
    const char* lines[3];
    const char* keys = "Enter next     Backspace back     Left / Right change     Esc skip";
    float steer;
    float bars[3]{};
    char labels[3][24]{};
    char prompt[80]{};

    explicit GuidePreview(const GuideStep& page) {
        std::copy(std::begin(page.lines), std::end(page.lines), lines);
        const SetupSample s = setupSample();
        steer = s.wheel;
        if (page.live == 1 && !s.at) lines[2] = "Waiting for wheel input. Check the connection.";
        if (page.live != 2) return;
        if (g_pedalsOnly) {
            keys = "Right calibrates     Enter or Esc returns to the menu";
            lines[2] = "Enter returns to the menu.";
        }
        using Learn = wb::PedalLearn;
        const char* pedals[] = {"Throttle", "Brake", "Clutch"};
        const bool learning = g_learn.phase != Learn::Off;
        for (int i = 0; i < 3; ++i) {
            const auto& b = g_learn.binding[i];
            const int axis = !s.at ? -1 : learning ? b.axis : s.axes[i];
            if (axis >= 0) {
                if (!learning) bars[i] = s.pressure[i];
                else if (i == g_learn.step && g_learn.phase == Learn::Release)
                    bars[i] = std::min(1.0f, std::labs(s.raw[axis] - b.rest) / 65535.0f);
                else bars[i] = static_cast<float>(wb::pedalPressure(s.raw[axis], b.rest, b.full, 0.02));
                std::snprintf(labels[i], sizeof(labels[i]), "%s  %ls", pedals[i], kAxisNames[axis]);
            } else {
                std::snprintf(labels[i], sizeof(labels[i]), "%s  -", pedals[i]);
            }
        }
        if (!s.at) {
            lines[0] = "Waiting for wheel and pedal input.";
            lines[1] = "Check USB and the selected devices in WheelBridge.ini.";
            lines[2] = "";
        } else if (learning) {
            keys = "Backspace or Esc cancels calibration";
            if (g_learn.phase == Learn::Review) {
                lines[0] = g_learn.binding[2].axis < 0 ? "Two pedals selected. Clutch input will be off."
                                                       : "All three pedals detected.";
                lines[1] = "Check the bars, then release all pedals.";
                lines[2] = "Enter saves. Right starts over.";
            } else {
                const char* action = g_learn.phase == Learn::Press ? "Press fully" :
                                     g_learn.phase == Learn::Release ? "Full press, then release" : "Release all and retry";
                std::snprintf(prompt, sizeof(prompt), "%d / 3   %s   -   %s", g_learn.step + 1, pedals[g_learn.step], action);
                lines[0] = prompt;
                lines[1] = g_learn.phase == Learn::Retry ? "Use one pedal at a time, each on its own axis."
                                                         : "Pause briefly after releasing each pedal.";
                lines[2] = g_learn.step == 2 && g_learn.phase == Learn::Press ? "No clutch pedal? Press Enter to skip it." : "";
            }
        }
    }
};

int itemIndex(const char* label) {
    if (!label) return -1;
    for (int i = 0; i < static_cast<int>(g_items.size()); ++i)
        if (std::strcmp(g_items[i].label, label) == 0) return i;
    return -1;
}

void startGuide() {
    rememberSaved();
    g_pedalsOnly = false;
    g_guideStep = 0;
    g_menuOpen = true;
}

void endGuide(const char* message) {
    finishPedals("");
    g_calibrating.store(false);
    g_guideStep = -1;
    if (g_pedalsOnly) { g_pedalsOnly = false; return; }
    g_menuOpen = false;
    iniWrite(L"Menu", L"GuideDone", L"1", (iniFile()).c_str());
    toast(message);
}

void changeItem(int dir);
int g_keyRepeats = 0;        // auto-repeats of the held Left / Right key
// Keys while the guide shows: Enter next, Backspace back, Left / Right change, Esc skip.
void guideKey(DWORD key) {
    if (onPedalPage()) {
        using Learn = wb::PedalLearn;
        if (g_keyRepeats) return;
        if (g_learn.phase != Learn::Off) {
            if (key == VK_ESCAPE || key == VK_BACK) finishPedals("Calibration cancelled");
            else if (key == VK_RETURN && g_learn.phase == Learn::Review) commitPedals();
            else if (key == VK_RETURN && g_learn.phase == Learn::Press && g_learn.step == 2) {
                if (g_learn.atRest(setupSample().raw)) g_learn.phase = Learn::Review;
                else toast("Release all pedals first");
            } else if (key == VK_RIGHT && g_learn.phase == Learn::Review) {
                if (g_learn.atRest(setupSample().raw)) beginPedals(false);
                else toast("Release all pedals first");
            }
            return;
        }
        if (key == VK_RIGHT) { beginPedals(false); return; }
        if (g_pedalsOnly && (key == VK_RETURN || key == VK_BACK || key == VK_ESCAPE)) {
            endGuide("");
            return;
        }
    }
    if (key == VK_ESCAPE) { endGuide("Setup guide skipped (menu > Setup guide)"); return; }
    if (key == VK_RETURN) {
        if (++g_guideStep >= kGuideSteps) endGuide("All set");
        return;
    }
    if (key == VK_BACK) { if (g_guideStep > 0) --g_guideStep; return; }
    if (key == VK_LEFT || key == VK_RIGHT) {
        const int i = itemIndex(kGuide[g_guideStep].item);
        if (i < 0) return;
        const int keep = g_menuSel;
        g_menuSel = i;
        changeItem(key == VK_RIGHT ? 1 : -1);
        g_menuSel = keep;
    }
}

void cabinNotice(const char* message) {
    using Notice = int (*)(int,const char*,float);
    static auto notice = proc<Notice>(GetModuleHandleW(L"ViceHook.dll"), "hudNotice");
    if (!g_cfg.gameNotices || !notice || !notice(11,message,3.5f)) toast(message);
}

std::atomic<int> reportState{0}; // -1 running, -2 failed, positive file count
DWORD WINAPI reportThread(void* module) {
    int count=0;
    try {
        const auto dest=g_dir+fmt(L"WheelBridge-report-%llu.zip",GetTickCount64());
        count=wb::localReport(g_dir,dest);
    } catch (...) {}
    reportState.store(count ? count : -2);
    FreeLibraryAndExitThread(static_cast<HMODULE>(module),0);
}

void startReport() {
    int idle=0;
    if (!reportState.compare_exchange_strong(idle,-1)) return;
    HMODULE self{};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCWSTR>(&reportThread),&self)) {
        HANDLE worker=CreateThread(nullptr,0,reportThread,self,0,nullptr);
        if (worker) {
            CloseHandle(worker);
            toast("Preparing local report...");
            return;
        }
        FreeLibrary(self);
    }
    reportState.store(-2);
}

// One fixed buffer, owned first by the script then by the writer. No file I/O
// on the wheel thread. A capture contains sensor values only, no object IDs.
// Observed on the Elegy. The second angle is a sign mirror, NOT a second wheel.
// Diagnostic only. Never use it to change steering or feedback.
struct SteeringSample {
    bool valid=false;
    float input=0,angle=0;
    static SteeringSample decode(const float (&v)[4]){
        if(!std::isfinite(v[0])||!std::isfinite(v[1])||!std::isfinite(v[3])||
           std::abs(v[1])>1.001f||std::abs(v[0])>1.4f||std::abs(v[0]+v[3])>.001f)return {};
        return {true,-v[1],float(wb::headingDegrees(-v[0]))};
    }
};
SteeringSample observeSteering(uint64_t now,wb::stability::Frame& study){
    const auto obj=g_tyres.obj;
    auto* gb=g_playerGbPub.load();
    if(!g_tyres.live||!g_roadCar.load()||!gb||!obj||g_tyres.muModel!=g_carModel||
       ageMs(now,g_playerSeenAt.load())>150)return {};
    const auto slot=obj+static_cast<int64_t>(g_ownerOff.load());
    uint64_t held=0;float data[4]{};
    if(!g_link.mem.get(slot,&held,sizeof held)||held!=reinterpret_cast<uintptr_t>(gb)||
       !g_link.mem.get(obj+0x1B8,data,sizeof data)||g_playerGbPub.load()!=gb)return {};
    float channels[wb::stability::count]{};
    const bool read=g_link.mem.get(obj+wb::tyre::kRoadOff,channels,sizeof channels);
    if(!g_link.mem.get(slot,&held,sizeof held)||held!=reinterpret_cast<uintptr_t>(gb)||
       g_playerGbPub.load()!=gb)return {};
    if(read)study.decode(channels,g_tyres.latest);
    return SteeringSample::decode(data);
}
struct RoadRow {
    SteeringSample observed;
    wb::stability::Frame study;
    bool controller,padValid;
    float padX;
    double sec;
    float speed,vz,steer,gas,brake,loads[4],body,detail,texture,bump,vib;
    unsigned rumble,flags,seq;
    int segment,mode,gear,clip,links;
    float pull,angle,clutch,kg,contact,weight,clutchLoad,score,sprint,stop,stopTime;
    float rackFriction,rackInertia,transferPct,scrubPct,engineBrakePct,inertiaPct,wetPct;
    float rain,wet,wetScale,rackForce,scrubForce,transferScale,rt,lt,coupling;
    float rimDeg,stick,rimTarget,requestedForce,frontUse,yaw;
    float sideslip,rpm,forcePre; bool sideslipValid,stalled; int outcome;
    wb::susp::Frame suspension;
};
bool longRun=false, suspensionRun=false;
unsigned suspCount=0;
wb::susp::Frame lastSusp{};
wb::Session driveSession;
constexpr unsigned kRoadRows=72000;
RoadRow g_roadRows[kRoadRows];
unsigned roadCount=0, roadDropped=0;   // rows kept / rows past the buffer (counted, never silent)
double roadStart=0;
std::atomic<int> roadState{0}; // 0 idle, 1 armed, 2 writing, 3 saved, -1 failed
bool gearRun=false;
constexpr unsigned kStudyRows=37502;
wb::study::Row* studyRows=nullptr;   // 8 MB, allocated on the first gearbox recording (not in the DLL file)
wb::study::Timing studyTiming;
uint64_t studyModel=0,studySession=0,studyGradeAt=0;
int64_t studyStart=0,studyLast=0;
float studyPitch=0;
bool writeStudy(){
    const auto dest=g_dir+fmt(L"WheelBridge-gearbox-%016llX-%llu.csv",
        static_cast<unsigned long long>(studyModel),GetTickCount64());
    HANDLE file=CreateFileW(dest.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    bool ok=true;
    try {
        std::string csv=wb::study::header();
        for(unsigned i=0;i<roadCount;++i){
            wb::study::append(csv,studyRows[i]);
            if(csv.size()>=65536||i+1==roadCount){
                DWORD written=0;
                if(!WriteFile(file,csv.data(),DWORD(csv.size()),&written,nullptr)||written!=csv.size()){ok=false;break;}
                csv.clear();
            }
        }
    } catch(...){ok=false;}
    CloseHandle(file);
    if(!ok)DeleteFileW(dest.c_str());
    return ok;
}
bool writeRoadRows() {
    if(gearRun)return writeStudy();
    const auto dest=g_dir+fmt(suspensionRun ? L"WheelBridge-suspension-%llu.csv" : longRun ? L"WheelBridge-session-%llu.csv" : L"WheelBridge-road-%llu.csv",GetTickCount64());
    std::string csv="seconds,speed_ms,vz_ms,steer,gas,brake,load0_N,load1_N,load2_N,load3_N,body,detail,texture,bump_request,vibration,rumble_low,rumble_high,flags,jolt_seq,segment,mode,gear,limit,pull,drift_deg,links,clutch,mass_kg,contact_pct,weight_pct,clutch_pct,combo,sprint_s,stop_m,stop_s,rack_friction_pct,rack_inertia_pct,braking_weight_pct,scrub_pct,engine_braking_pct,clutch_inertia_pct,wet_roads_pct,rain,wet_estimate,wet_scale,rack_request,scrub_request,transfer_scale,rt_sent,lt_sent,coupling\r\n";
    if(longRun&&!suspensionRun){csv.resize(csv.size()-2);csv+=",rim_deg,stick_request,rim_target_deg,force_request,front_use,yaw_dps,wheel_paused,pad_valid,pad_x,steer_valid,game_input,front_est_deg";wb::stability::header(csv);
        // Schema 2 (appended, older readers ignore them): sideslip, rpm, stall,
        // the slide that ended on this row, force before limits, rows dropped.
        csv+=",schema,sideslip_deg,sideslip_valid,engine_rpm,stalled,slide_outcome,force_pre_limit,dropped_rows";
        csv+="\r\n";}
    if (suspensionRun) { csv.resize(csv.size()-2); wb::susp::header(csv); csv+="\r\n"; }
    csv.reserve(roadCount*(suspensionRun?500:longRun?800:300)+512);
    for (unsigned i=0;i<roadCount;++i) {
        const auto& r=g_roadRows[i];
        char line[1024];
        int len=std::snprintf(line,sizeof(line),
            "%.6f,%.3f,%.4f,%.4f,%.3f,%.3f,%.1f,%.1f,%.1f,%.1f,%.4f,%.4f,%.4f,%.4f,%.4f,%u,%u,%u,%u,%d,%d,%d,%d,%.4f,%.2f,%d,%.4f,%.1f,%.1f,%.1f,%.1f,%.1f,%.4f,%.3f,%.4f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.4f,%.4f,%.4f,%.5f,%.5f,%.4f,%.4f,%.4f,%.4f\r\n",
            r.sec,r.speed,r.vz,r.steer,r.gas,r.brake,r.loads[0],r.loads[1],r.loads[2],r.loads[3],
            r.body,r.detail,r.texture,r.bump,r.vib,r.rumble>>16,r.rumble&65535,r.flags,r.seq,
            r.segment,r.mode,r.gear,r.clip,r.pull,r.angle,r.links,r.clutch,r.kg,r.contact,r.weight,r.clutchLoad,
            r.score,r.sprint,r.stop,r.stopTime,
            r.rackFriction,r.rackInertia,r.transferPct,r.scrubPct,r.engineBrakePct,r.inertiaPct,r.wetPct,
            r.rain,r.wet,r.wetScale,r.rackForce,r.scrubForce,r.transferScale,r.rt,r.lt,r.coupling);
        if (len<0 || size_t(len)>=sizeof(line)) return false;
        if (suspensionRun) {
            csv.append(line,len-2);
            wb::susp::append(csv,r.suspension);
            csv+="\r\n";
        } else if(longRun) {
            csv.append(line,len-2);
            int n=std::snprintf(line,sizeof line,",%.3f,%.5f,%.3f,%.5f,%.4f,%.3f,%d,%d,%.5f,%d,%.5f,%.4f\r\n",
                r.rimDeg,r.stick,r.rimTarget,r.requestedForce,r.frontUse,r.yaw,
                int(r.controller),int(r.padValid),r.padX,int(r.observed.valid),r.observed.input,r.observed.angle);
            if(n<0||size_t(n)>=sizeof line)return false;
            csv.append(line,n-2);
            if(!wb::stability::append(csv,r.study))return false;
            n=std::snprintf(line,sizeof line,",2,%.3f,%d,%.0f,%d,%d,%.5f,%u",r.sideslip,int(r.sideslipValid),r.rpm,int(r.stalled),r.outcome,r.forcePre,i+1==roadCount?roadDropped:0u);
            if(n<0||size_t(n)>=sizeof line)return false;
            csv.append(line,n);
            csv+="\r\n";
        } else csv.append(line,len);
    }
    HANDLE file=CreateFileW(dest.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) return false;
    DWORD bytes=0;
    const bool ok=WriteFile(file,csv.data(),DWORD(csv.size()),&bytes,nullptr) && bytes==csv.size();
    CloseHandle(file);
    if (!ok) DeleteFileW(dest.c_str());
    return ok;
}
DWORD WINAPI roadWriter(void* module) {
    bool ok=false;
    try { ok=writeRoadRows(); } catch (...) {}
    roadState.store(ok ? 3 : -1);
    FreeLibraryAndExitThread(static_cast<HMODULE>(module),0);
}
void finishRoadCapture() {
    if (roadState.load()!=1) return;
    if(gearRun){
        gearSlot.enabled=false;
        if(!roadCount){roadState=0;toast("No gearbox readings captured");return;}
    }
    if(!roadCount)return;
    if(gearRun)log(fmt(L"Gearbox research: %u rows for model %016llX.",roadCount,static_cast<unsigned long long>(studyModel)));
    if (suspensionRun) log(fmt(L"Suspension research: %u of %u rows read. Wheel order and units unconfirmed.",suspCount,roadCount));
    roadState=2;
    HMODULE self{};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,reinterpret_cast<LPCWSTR>(&roadWriter),&self)) {
        HANDLE thread=CreateThread(nullptr,0,roadWriter,self,0,nullptr);
        if (thread) { CloseHandle(thread); return; }
        FreeLibrary(self);
    }
    roadState=-1;
}
void toggleRoadCapture(bool session=false,bool suspension=false,bool gearbox=false) {
    if (roadState.load()==1) {
        if(gearRun!=gearbox){toast("Stop the current recording first");return;}
        if(gearRun){finishRoadCapture();return;}
        if (!roadCount) { roadState=0; toast("Road test cancelled"); }
        else finishRoadCapture();
    } else if (!roadState.load()) {
        if(gearbox&&(!g_driving.load()||!g_roadCar.load()||!g_carModel||!g_driverSession.load())){
            toast("Enter a supported car and stop first");return;
        }
        gearRun=gearbox;
        roadCount=0; roadDropped=0; suspensionRun=suspension; suspCount=0; lastSusp={}; longRun=session; driveSession={}; roadState=1;
        if(gearRun){
            if(!studyRows) studyRows=new(std::nothrow) wb::study::Row[kStudyRows];
            if(!studyRows){roadState=0;gearRun=false;toast("Not enough memory for the gearbox test");return;}
            studySession=g_driverSession.load();studyModel=g_carModel;
            studyTiming={};studyLast=qpcNow();gearSlot.enabled=true;
            toast("Gearbox armed - close menu and drive");return;
        }
        toast(suspension ? "Suspension test armed - close menu and drive" : session ? "Session armed - close menu and drive" : "Road test armed - close menu and drive");
    }
}
void roadCaptureStatus() {
    const int state=roadState.load();
    if(state==1&&gearRun&&g_ui.ok&&!g_menuOpen&&!g_hudBlocked.load()&&!g_phoneUp.load()){
        char line[120]="GEARBOX   Waiting for data";
        if(roadCount){
            const auto& r=studyRows[roadCount-1];
            std::snprintf(line,sizeof line,"GEARBOX %03ds  %s  %s  G%d  %.0f RPM",
                int(r.ms/1000),r.s.manual?"MANUAL":"STOCK",
                qpcMs(qpcNow()-r.s.tick)>500?"WAIT":"REC",r.s.gear(r.s.engaged),r.s.engine*9.5493);
        }
        g_ui.text(line,.5f,.09f,.017f,0x65E4DAFF,1);
    }
    if (state==1 && longRun && roadCount && g_ui.ok && !g_menuOpen && !g_hudBlocked.load() && !g_phoneUp.load()) {
        char line[160],feedback[36]="FFB --";
        const auto& s=driveSession;
        if (s.ffbSeconds>0) std::snprintf(feedback,sizeof(feedback),"LIMIT %.1f%%",100*s.limited/s.ffbSeconds);
        if(!suspensionRun){
            const auto& r=g_roadRows[roadCount-1];
            std::snprintf(line,sizeof line,"REC %03ds  %.2f km  %s  %s  %s  RUN %d",int(r.sec),s.metres/1000.,
                r.controller?(r.padValid?"PAD":"PAD ?"):"WHEEL",r.observed.valid?(r.study.valid?"ANGLE OK / 4W OK":"ANGLE OK / 4W --"):"ANGLE --",feedback,s.segment);
        }
        if (suspensionRun) {
            const auto& w=lastSusp.wheels;
            if (lastSusp.status==wb::susp::sampled)
                std::snprintf(line,sizeof(line),"SUSP %02ds  mm %.0f %.0f %.0f %.0f  MAT %u %u %u %u",int(g_roadRows[roadCount-1].sec),
                    w[0].depth*1000.,w[1].depth*1000.,w[2].depth*1000.,w[3].depth*1000.,
                    w[0].material,w[1].material,w[2].material,w[3].material);
            else std::snprintf(line,sizeof(line),"SUSP %02ds  waiting (%d)  valid %u",int(g_roadRows[roadCount-1].sec),int(lastSusp.status),suspCount);
        }
        g_ui.text(line,.5f,.09f,.017f,0x65E4DAFF,1);
    }
    if (state==3 || state==-1) {
        toast(state==3 ? (gearRun ? "Gearbox CSV saved in mods" : suspensionRun ? "Suspension CSV saved in mods" : longRun ? "Session CSV saved in mods" : "Road CSV saved in mods") : "Could not save CSV");
        roadState=0;
    }
}
void captureRoad(double t,float speed,float vz,double yaw,const double* loads,bool air,const wb::road::Model& road,bool blocked,double side=NAN,double forward=NAN,int yawSign=-1) {
    if (roadState.load()!=1 || gearRun || !std::isfinite(t)) return;
    if (roadCount>=kRoadRows) { ++roadDropped; return; }
    if (!roadCount) { if (blocked && !(longRun&&!suspensionRun&&g_wheelPaused.load()&&!g_menuOpen&&!g_hudBlocked.load())) return; roadStart=t; }
    auto& r=g_roadRows[roadCount++];
    r.sec=t-roadStart; r.speed=speed; r.vz=vz;
    if (suspensionRun) {
        auto& frame=r.suspension;
        frame={};
        auto* const mine=g_playerGbPub.load();
        const uint64_t owner=g_tyres.obj;
        if (!blocked && g_cfg.ffb.tyreData) {
            frame.status=wb::susp::unverified;
            if (mine && owner && g_ownerOkGb.load()==mine && g_mineOwner.load()==owner) {
                frame=wb::susp::sample(g_link.mem,owner,reinterpret_cast<uint64_t>(mine),g_ownerOff.load());
                if (mine!=g_playerGbPub.load() || owner!=g_mineOwner.load() || mine!=g_ownerOkGb.load())
                    frame={wb::susp::changed,{}};
            }
        }
        if (frame.status==wb::susp::sampled) ++suspCount;
        lastSusp=frame;
    }
    r.steer=g_steerNorm.load(); r.gas=g_padThrottle.load(); r.brake=g_padBrake.load();
    for (int w=0;w<4;++w) r.loads[w]=loads ? float(loads[w]) : 0.f;
    r.body=float(wb::roadRoughness(road.body.bounce)); r.detail=float(road.detail);
    r.texture=float(road.texture); r.bump=float(road.bump); r.vib=g_vibOut.load();
    r.rumble=g_rumble.load(); r.flags=(loads?1u:0u)|(air?2u:0u)|(blocked?4u:0u);
    r.seq=g_joltSeq.load();
    const uint64_t now=GetTickCount64(), stamp=g_pullAt.load();
    r.controller=g_wheelPaused.load();
    if(longRun&&!suspensionRun){
        const auto at=g_studyPadAt.load();
        const int x=g_studyPadX.load();
        r.padValid=at&&ageMs(now,at)<100&&x>=0&&x<=65535;
        r.padX=r.padValid?float(x/32767.5-1.):0;
        auto& study=r.study;
        study={};
        if(r.controller&&r.padValid){
            auto axis=[](int x){return x>=0&&x<=65535?x/65535.f:-1.f;};
            study.rx=axis(g_studyPadRx.load());study.ry=axis(g_studyPadRy.load());
            study.buttons=g_studyFace.load();
        }
        study.hb=!r.controller&&g_studyHandbrake.load();
        if(!air&&!g_menuOpen&&!g_hudBlocked.load()){
            const RoadRow* prev=roadCount>1?&g_roadRows[roadCount-2]:nullptr;
            const bool same=prev&&prev->controller==r.controller;
            study.motion(side,forward,-yaw*yawSign,same?r.sec-prev->sec:0.,same?&prev->study:nullptr);
        }
        r.observed=observeSteering(now,study);
    }
    const bool ffb=!r.controller && g_cfg.ffb.enabled && g_wheelConnected.load() && stamp && ageMs(now,stamp)<=100;
    r.clip=ffb ? int(g_ffbClip.load()) : -1;
    const auto& f=g_cfg.ffb;
    r.rackFriction=float(f.rackFriction); r.rackInertia=float(f.rackInertia);
    r.transferPct=float(f.weightTransfer); r.scrubPct=float(f.tyreScrub);
    r.engineBrakePct=float(g_cfg.gear.engineBraking); r.inertiaPct=float(g_cfg.gear.clutchInertia);
    r.wetPct=float(f.wetRoads); r.rain=g_rain.load(); r.wet=ffb?g_simWet.load():-1;
    r.wetScale=ffb?g_simWetScale.load():1; r.transferScale=ffb?g_simTransfer.load():1;
    r.rackForce=ffb?g_simRack.load():0; r.scrubForce=ffb?g_simScrub.load():0;
    r.rt=g_simRT.load(); r.lt=g_simLT.load(); r.coupling=g_simCoupling.load();
    r.pull=ffb ? g_ffbPull.load() : 0;
    r.rimDeg=float(r.steer*g_cfg.wheelRotation*.5);r.stick=r.controller?0:g_studyStick.load();
    r.rimTarget=ffb?g_studyRimTarget.load():0;r.requestedForce=ffb?g_studyForce.load():0;
    r.frontUse=g_tyres.live?float(g_tyres.feel.frontUse):-1;r.yaw=float(yaw);
    r.sideslip=g_sideslip.load(); r.sideslipValid=g_sideslipValid.load() && !air;
    r.rpm=g_engineRadS.load()*9.5493f; r.stalled=g_stalled.load(); r.forcePre=ffb?g_studyForcePre.load():0;
    {   // the slide that ended since the last row, marked once
        static uint64_t marked=0;
        const uint64_t end=g_driftEndAt.load();
        if (roadCount==1) marked=end;   // not a slide from before the recording
        r.outcome=(end && end!=marked) ? int(g_lastSlide.outcome) : 0;
        if (end) marked=end;
    }
    r.mode=int(g_cfg.gear.driftMode); r.gear=g_gearShown.load();
    r.angle=g_driftAngle.load(); r.links=g_sessionDrift.run.links;
    r.clutch=g_clutchPct.load()/100.f; r.kg=g_carKg.load();
    r.contact=float(g_cfg.ffb.contactDetail); r.weight=float(g_cfg.gear.weightFeel);
    r.clutchLoad=float(g_cfg.gear.clutchLoad); r.score=g_driftCombo.load();
    const auto hit=g_impactAt.load();
    const int oldSprint=driveSession.accelerations,oldStop=driveSession.stops;
    driveSession.step(r.sec,speed,r.mode,!blocked && !air,loads!=nullptr,ffb,r.clip==1,
                      r.brake>.05f,r.gear==0,hit && ageMs(now,hit)<300);
    r.segment=blocked || air ? 0 : driveSession.segment;
    r.sprint=oldSprint!=driveSession.accelerations ? float(driveSession.sprint) : 0;
    r.stop=oldStop!=driveSession.stops ? float(driveSession.stopDistance) : 0;
    r.stopTime=r.stop ? float(driveSession.stopSeconds) : 0;
    if (longRun && r.sprint) {
        char msg[80]; std::snprintf(msg,sizeof(msg),"0-100 km/h   %.2f s",r.sprint); toast(msg);
    }
    if (longRun && r.stop) {
        char msg[80]; std::snprintf(msg,sizeof(msg),"100-0 km/h   %.1f m   %.2f s",r.stop,r.stopTime); toast(msg);
    }
    if (r.sec>=(suspensionRun?90.:longRun?300.:45.) || roadCount>=(longRun?kRoadRows:12000u)) finishRoadCapture();
}

#include "SetupCodes.inl"

void runAction(int action) {
    log(fmt(L"Menu action %d.", action));
    switch (action) {
        case kActSave:
            saveMenu(); rememberSaved(); g_menuDirty = false;
            toast("Wheel settings saved");
            break;
        case kActUndo:
            undoToSaved(); saveMenu(); g_menuDirty = false;
            toast("Changes undone");
            break;
        case kActSaveClose:
            saveMenu(); rememberSaved(); g_menuDirty = false; g_menuOpen = false;
            toast("Wheel settings saved");
            break;
        case kActDiscardClose:
            undoToSaved(); saveMenu(); g_menuDirty = false; g_menuOpen = false;
            toast("Changes undone, menu closed");
            break;
#if WB_RESEARCH
        case kActGearStudy: toggleRoadCapture(false,false,true); break;
        case kActSuspension: toggleRoadCapture(true,true); break;
        case kActRoad: toggleRoadCapture(); break;
#endif
        case kActSession: toggleRoadCapture(true); break;   // Record drive (every build)
        case kActCopySetup: case kActReadSetup: case kActApplySetup: setupAction(action); break;
        case kActReport: startReport(); break;
        case kActAdvanced:
            g_showAdvanced = !g_showAdvanced;
            std::snprintf(g_advancedLabel, sizeof(g_advancedLabel), "Show advanced settings: %s", g_showAdvanced ? "On" : "Off");
            iniWrite(L"Menu", L"Advanced", g_showAdvanced ? L"1" : L"0", iniFile().c_str());
            break;
        case kActMenuKey:
            g_keyLearning = true;
            break;
        case kActTune:
            if (g_tuning.exchange(false)) { toast("Force tuning stopped"); break; }
            { std::lock_guard<std::mutex> lock(g_tuneLock); g_tuner.start(); }
            g_tuning = true;
            g_tuneShown = -1;
            log(L"Force tuner: started (drive for about 45 s).");
            toast("Close the menu and drive for 45 s");
            break;
        case kActWheelType: {
            const wb::tune::Base b = currentBase();
            const auto r = wb::tune::recommended(b);
            {
                std::lock_guard<std::mutex> lock(g_cfgLock);
                g_cfg.ffb.minForce = r.minForce;
                g_cfg.ffb.damper = r.damper;
                g_cfg.ffb.stiffness = r.stiffness;
                g_cfg.ffb.softClip = r.softClip;
            }
            g_menuDirty = true;
            log(fmt(L"Wheel type %hs: minimum force %.0f%%, damper %.0f%%, stiffness %.0f%%, soft clipping %.0f%%.",
                    wb::tune::baseName(b), r.minForce, r.damper, r.stiffness, r.softClip));
            char msg[80];
            std::snprintf(msg, sizeof(msg), "%s settings applied - Save to keep", wb::tune::baseName(b));
            toast(msg);
            break;
        }
        case kActShifterWizard:
            startShifterWizard();
            break;
        case kActDetectHandbrake:
            g_hbDetectAt = GetTickCount64();
            g_hbDetectSeen = g_shAxisAt.load();
            toast("Pull the handbrake all the way");
            break;
        case kActGuide:
            startGuide();
            break;
        case kActPedals:
            for (int i = 0; i < kGuideSteps; ++i) if (kGuide[i].live == 2) {
                g_guideStep = i;
                g_pedalsOnly = true;
                break;
            }
            break;
        default: break;
    }
}

// Force tuner: progress toasts while you drive, then the result applied
// and saved (Force level and Overall strength only).
void tuneTick() {
    if (!g_tuning.load()) return;
    bool ready;
    double prog;
    wb::tune::Tuner::Result r{};
    {
        std::lock_guard<std::mutex> lock(g_tuneLock);
        prog = g_tuner.progress();
        ready = g_tuner.ready();
        if (ready) r = g_tuner.result(g_cfg.ffb.forceLevel, g_cfg.ffb.strength);
    }
    const int step = static_cast<int>(prog * 4);
    if (!ready && step != g_tuneShown && step > 0) {
        g_tuneShown = step;
        char msg[64];
        std::snprintf(msg, sizeof(msg), "Force tuning: %d%% - keep driving", step * 25);
        toast(msg);
    }
    if (!ready) return;
    g_tuning = false;
    const double oldLevel = g_cfg.ffb.forceLevel, oldStrength = g_cfg.ffb.strength;
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        g_cfg.ffb.forceLevel = r.level;
        g_cfg.ffb.strength = r.strength;
    }
    iniWrite(L"ForceFeedback", L"ForceLevel", fmt(L"%.0f", r.level).c_str(), iniFile().c_str());
    iniWrite(L"ForceFeedback", L"Strength", fmt(L"%.0f", r.strength).c_str(), iniFile().c_str());
    log(fmt(L"Force tuner: peaks (95%%) %.0f%% of the limit, clipping %.1f%% of the time. Force level %.0f%% -> %.0f%%, "
            L"Overall strength %.0f%% -> %.0f%%%ls (saved).", r.p95 * 100, r.clip * 100, oldLevel, r.level,
            oldStrength, r.strength, r.capped ? L" (at its maximum: a little lighter than before)" : L""));
    char msg[96];
    std::snprintf(msg, sizeof(msg), "Force tuned: level %.0f%%, strength %.0f%%%s", r.level, r.strength,
                  r.capped ? " (max)" : "");
    toast(msg);
}

// Built-in defaults, for "reset to default" and the changed-value colour.
Config g_defaultCfg;
void loadDefaults() {
    g_iniDefaults = true;
    loadConfig(g_defaultCfg);
    g_iniDefaults = false;
}

// The default of a setting as shown in the menu; false for settings with none
// (skin, preset, button profile, buttons). Driving feel values default to
// the chosen preset's built-in values.
bool itemDefault(const Item& it, double& shown) {
    const char* base = reinterpret_cast<const char*>(&g_cfg);
    const char* p = it.kind == ItemKind::Number ? reinterpret_cast<const char*>(it.value)
                  : it.kind == ItemKind::Toggle ? reinterpret_cast<const char*>(it.flag) : nullptr;
    if (!p || p < base || p >= base + sizeof(Config)) return false;
    if (it.value == &g_cfg.hud.skinIndex || it.value == &g_cfg.feelPreset) return false;
    const char* carBase = reinterpret_cast<const char*>(&g_cfg.car);
    const bool car = p >= carBase && p < carBase + sizeof(CarProfile);
    const CarProfile preset = car ? presetDefaults(static_cast<int>(g_cfg.feelPreset)) : CarProfile{};
    const char* from = car ? reinterpret_cast<const char*>(&preset) + (p - carBase)
                           : reinterpret_cast<const char*>(&g_defaultCfg) + (p - base);
    if (it.kind == ItemKind::Toggle) { bool b; std::memcpy(&b, from, sizeof(b)); shown = b ? 1 : 0; return true; }
    double v; std::memcpy(&v, from, sizeof(v));
    shown = v * it.scale;
    return true;
}

bool itemChanged(const Item& it) {
    double def;
    if (!itemDefault(it, def)) return false;
    const double now = it.kind == ItemKind::Toggle ? (*it.flag ? 1 : 0) : *it.value * it.scale;
    return std::fabs(now - def) > std::pow(10.0, -it.decimals) * 0.5;
}

// Delete: the selected setting back to its default (a button: cleared).
void resetItem() {
    Item& it = g_items[g_menuSel];
    if (it.kind == ItemKind::Button) { changeItem(-1); toast("Button cleared"); return; }
    double def;
    if (!itemDefault(it, def)) { toast("This one has no default"); return; }
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        if (it.kind == ItemKind::Toggle) *it.flag = def > 0.5;
        else *it.value = def / it.scale;
    }
    g_menuDirty = true;
    toast("Back to default");
}

void changeItem(int dir) {
    Item& it = g_items[g_menuSel];
    if (it.kind == ItemKind::Action) { runAction(it.action); return; }
    if (it.kind == ItemKind::Info || it.kind == ItemKind::Sub || it.kind == ItemKind::Header) return;
    if (it.kind == ItemKind::ClutchDetect) { if (dir > 0) beginPedals(true); return; }
    if (it.kind == ItemKind::Run) { if (dir > 0) runAction(it.action); return; }
    if (it.kind == ItemKind::Button && dir > 0) {
        g_learning = g_menuSel;
        g_learnBaseline = g_buttonsDown.load();
        for (int k = 0; k < kButtonBanks; ++k) g_learnShBaseline[k] = g_extraDown[k].load();
        return;
    }
    if(it.value==&g_transmission) {
        if(!g_profileModel || !g_driving.load()) {toast("Drive a supported car first");return;}
        if(!std::isfinite(g_speedMs.load()) || std::abs(g_speedMs.load())>.15f || g_stalled.load()){
            toast("Park with engine running before changing mode");return;
        }
        if(storeTransmission(std::clamp(g_transmission+dir,0.,2.)))toast("Gearbox choice saved for this model");
        else toast("Could not save gearbox choice");
        return;
    }
    if (it.value == &g_cfg.feelPreset) {
        // Another preset: keep your changes to this one, then load the other.
        const int next = std::clamp(static_cast<int>(g_cfg.feelPreset) + dir, 0, kPresetCount - 1);
        if (next == static_cast<int>(g_cfg.feelPreset)) return;
        savePresetValues();
        selectPreset(next);
        if (next == 3) {   // City is a manual car
            std::lock_guard<std::mutex> lock(g_cfgLock);
            g_cfg.gear.manual = true;
        }
        g_menuDirty = true;
        return;
    }
    if (it.value == &g_buttonSlot) {
        // Switching layouts keeps the current one: save it, then load the other.
        const double next = std::clamp(g_buttonSlot + dir, 1.0, 3.0);
        if (next == g_buttonSlot) return;
        saveButtonLayout(g_loadedButtonSection.empty() ? buttonSection() : g_loadedButtonSection);
        std::lock_guard<std::mutex> lock(g_cfgLock);
        g_buttonSlot = next;
        loadButtonLayout(buttonSection());
        g_menuDirty = true;
        return;
    }
    std::lock_guard<std::mutex> lock(g_cfgLock);
    if (it.kind == ItemKind::Toggle) {
        *it.flag = !*it.flag;
    } else if (it.kind == ItemKind::Button) {
        *it.button = -1;
        g_learning = -1;
        if (const int fn = bindIdOf(it); fn >= 0) {   // and its second button, key and combo
            g_cfg.binds.alt[fn] = -1; g_cfg.binds.key[fn] = 0; g_cfg.binds.pad[fn] = -1;
            iniWrite(L"Keyboard", kBindKey[fn], nullptr, iniFile().c_str());
            iniWrite(L"Controller", kBindKey[fn], nullptr, iniFile().c_str());
        }
        saveButtonLayout(g_loadedButtonSection.empty() ? buttonSection() : g_loadedButtonSection);
        log(fmt(L"%hs: buttons, key and combo cleared (saved).", it.label));
        toast("Cleared");
        return;
    } else if (it.kind == ItemKind::Number) {
        const bool fast = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        // Holding Left / Right speeds up: x5 after about half a second, x20 after two.
        const double held = g_keyRepeats > 40 ? 20 : g_keyRepeats > 10 ? 5 : 1;
        double shown = *it.value * it.scale + dir * it.step * (fast ? 5 : 1) * held;
        shown = std::clamp(std::round(shown / it.step) * it.step, it.lo, it.hi);
        *it.value = shown / it.scale;
    }
    g_menuDirty = true;
}

// A key for a function: refused for the menu's own keys and ones another
// function has; the game's usual keys are allowed with a warning (Wheel
// Bridge takes the key from the game while you drive).
void learnKey(int fn, unsigned vk) {
    const bool menuKey = g_menuKey ? vk == g_menuKey : (vk == VK_OEM_5 || vk == VK_OEM_102);
    if (wb::bind::menuOnlyKey(vk) || menuKey) { toast("That key runs the menu - pick another"); return; }
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        for (int f = 0; f < wb::bind::kCount; ++f) if (f != fn && g_cfg.binds.key[f] == static_cast<int>(vk)) {
            g_cfg.binds.key[f] = 0;
            iniWrite(L"Keyboard", kBindKey[f], nullptr, iniFile().c_str());
        }
        g_cfg.binds.key[fn] = static_cast<int>(vk);
    }
    iniWrite(L"Keyboard", kBindKey[fn], std::to_wstring(vk).c_str(), iniFile().c_str());
    const std::string name = keyName(vk);
    char msg[140];
    if (const char* use = wb::bind::gameKeyUse(vk))
        std::snprintf(msg, sizeof(msg), "Key %s saved - it is also %s; taken from the game while driving", name.c_str(), use);
    else std::snprintf(msg, sizeof(msg), "Key %s saved", name.c_str());
    toast(msg);
    log(fmt(L"Key %hs assigned to %hs (saved)%hs.", name.c_str(), g_items[g_learning].label,
            wb::bind::gameKeyUse(vk) ? " - also a game key" : ""));
    g_learning = -1;
}
// A controller combo: never the menu's own pair; one combo per function.
void learnCombo(int fn, int combo) {
    const auto lay = wb::padmenu::layoutFor(g_padVid.load());
    if (lay.toggleB >= 0 && combo == wb::bind::combo(lay.toggleA, lay.withRight ? wb::bind::kPovRight : lay.toggleB)) {
        toast("That combo opens this menu - pick another"); return;
    }
    if (!lay.withRight && lay.toggleB >= 0 && combo == wb::bind::combo(lay.toggleA, lay.toggleB)) {
        toast("That combo opens this menu - pick another"); return;
    }
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        for (int f = 0; f < wb::bind::kCount; ++f) if (f != fn && g_cfg.binds.pad[f] == combo) {
            g_cfg.binds.pad[f] = -1;
            iniWrite(L"Controller", kBindKey[f], nullptr, iniFile().c_str());
        }
        g_cfg.binds.pad[fn] = combo;
    }
    iniWrite(L"Controller", kBindKey[fn], std::to_wstring(combo).c_str(), iniFile().c_str());
    const std::string name = wb::bind::comboName(combo, padIsSony());
    toast((name + " saved").c_str());
    log(fmt(L"Controller %hs assigned to %hs (saved).", name.c_str(), g_items[g_learning].label));
    g_learning = -1;
}
void learnButton() {
    g_padLearnWanted.store(g_learning >= 0 && bindIdOf(g_items[g_learning]) >= 0);
    if (g_learning < 0) return;
    if (const int got = g_padLearnGot.exchange(-1); got != -1 && bindIdOf(g_items[g_learning]) >= 0) {
        if (got >= 0) { learnCombo(bindIdOf(g_items[g_learning]), got); return; }
        const int single = -2 - got;
        const auto lay = wb::padmenu::layoutFor(g_padVid.load());
        if (single == lay.back) { g_learning = -1; toast("Not changed"); return; }
        const char* n = wb::bind::padButtonName(single, padIsSony());
        char msg[120];
        std::snprintf(msg, sizeof(msg), "%s alone is a game button - hold two together (e.g. Touchpad + it)", n ? n : "That button");
        toast(msg);
        return;
    }
    const uint64_t down = g_buttonsDown.load();
    g_learnBaseline &= down;  // released buttons can count again
    const uint64_t fresh = down & ~g_learnBaseline;
    uint64_t shFresh[kButtonBanks]{};
    int shDev = -1;
    for (int k = 0; k < kButtonBanks; ++k) {
        const uint64_t shDown = g_extraDown[k].load();
        g_learnShBaseline[k] &= shDown;
        shFresh[k] = shDown & ~g_learnShBaseline[k];
        if (shFresh[k] && shDev < 0) shDev = k;
    }
    if (!fresh && shDev < 0) return;
    int b = 0;
    if (fresh) {
        while (!((fresh >> b) & 1)) ++b;
    } else {
        while (!((shFresh[shDev] >> b) & 1)) ++b;
        b += 64 + 64 * shDev;   // a shifter / handbrake button, or the D-pad
    }
    const int fn = bindIdOf(g_items[g_learning]);
    bool second = false;
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        // One job per button: clear it wherever else it was assigned. The radio's
        // may be a button with another job, which it leaves while the radio is open.
        // Except an H gear and a shift button may share one: a shifter with H
        // and sequential modes on the same buttons (ShiftOverlap.h).
        auto isGear = [](const int* p) { return p >= &g_cfg.shifterGear[0] && p <= &g_cfg.shifterGear[7]; };
        auto isShift = [](int f) { return f == wb::bind::kShiftUp || f == wb::bind::kShiftDown || f == wb::bind::kReverse; };
        const auto isRadio = [](const int* p) { return p >= std::begin(g_cfg.radioKey) && p < std::end(g_cfg.radioKey); };
        const bool learningRadio = isRadio(g_items[g_learning].button);
        const bool learningGear = isGear(g_items[g_learning].button), learningShift = isShift(fn);
        for (Item& other : g_items)
            if (other.kind == ItemKind::Button && other.button != g_items[g_learning].button && *other.button == b &&
                isRadio(other.button) == learningRadio &&
                !((learningShift && isGear(other.button)) || (learningGear && isShift(bindIdOf(other)))))
                *other.button = -1;
        for (int f = 0; f < wb::bind::kCount; ++f)
            if (!learningRadio && f != fn && g_cfg.binds.alt[f] == b && !(learningGear && isShift(f))) g_cfg.binds.alt[f] = -1;
        // A function with a button already gets this one as its second
        // (a wheel paddle and the shifter's sequential lever, say).
        int& main = *g_items[g_learning].button;
        if (fn >= 0 && main >= 0 && main != b) {
            if (g_cfg.binds.alt[fn] != b) { g_cfg.binds.alt[fn] = b; second = true; }
        } else if (fn < 0 || main != b) main = b;
    }
    if (b < 64) g_ignoreButtons.fetch_or(1ull << b);  // this press does nothing else
    else g_ignoreExtra[extraSlot(b)].fetch_or(1ull << ((b - 64) % 64));
    // Button layouts are saved straight away, so a mapping is never lost to
    // a reload or a menu closed without saving.
    saveButtonLayout(g_loadedButtonSection.empty() ? buttonSection() : g_loadedButtonSection);
    if (hatName(b)) {
        log(fmt(L"Wheel %hs assigned to %hs (saved as %d).", hatName(b), g_items[g_learning].label, b));
    } else if (b < 64) {
        log(fmt(L"Wheel button %d assigned to %hs (saved).", b, g_items[g_learning].label));
    } else {
        // Extra devices: which one (slot and name), its own button number,
        // and the code saved in the ini (64 per device).
        const int slot = extraSlot(b);
        const std::wstring name = slot >= 0 ? deviceName(g_extraName[slot]) : std::wstring();
        log(fmt(L"Extra device %d ('%ls') button %d assigned to %hs (saved as %d).", slot + 1,
                name.empty() ? L"not connected" : name.c_str(), (b - 64) % 64, g_items[g_learning].label, b));
    }
    toast(second ? "Second button saved (Left clears both)" : "Button saved");
    g_learning = -1;
    if (g_wizardStep >= 0) {
        if (++g_wizardStep < static_cast<int>(std::size(kWizardGears))) wizardLearn();
        else { g_wizardStep = -1; toast("Gears R and 1-6 mapped"); log(L"Shifter wizard: done."); }
    }
}

// The rows on screen: the category headers, or the open category's items.
// Advanced settings: off, each page shows only its main settings (these
// labels, and every setting of the pages below). The rest is one switch away.
bool basicItem(int page, const Item& it) {
    static const char* const kPages[] = {"Handbrake", "Stalls & hill starts", "Assists", "Simulation", "Gear buttons", "Car buttons",
                                         "Camera buttons", "Controller buttons", "Button test", "Menu", "Cabin"};
    const char* p = page >= 0 ? g_items[page].label : "";
    for (const char* k : kPages) if (std::strcmp(p, k) == 0) return true;
    static const char* const kBasic[] = {
        "Wheel rotation (Pit House)", "Steering speed (gain)", "Invert steering", "Softer around center", "Center dead zone", "Small-turn boost",
        "Controller pauses the wheel", "Only controller buttons",
        "Force feedback on", "Overall strength", "Centering", "Damper (anti-bounce)", "Road texture", "Tyre force feedback",
        "Tyre load detail", "Invert force direction", "Preset",
        "Manual gearbox", "This car gearbox", "Clutch bite point", "Gear display",
        "Steering assist", "Weight transfer",
        "First person on / off", "Go to cockpit", "Go to tracked cockpit", "Hide the driver", "Field of view", "Seat forward / back",
        "Seat height", "Seat left / right", "Head swing (experimental)", "Head tracking",
        "Speedometer on", "Live preview", "Auto brightness", "Dark level", "Skin", "Show mph", "Size",
        "Position left / right", "Position up / down", "Opacity", "Shift light at",
        "RPM LEDs on", "Logitech rev lights (test)",
        "Telemetry on", "Telemetry size",
        "Auto-tune force (drive 45 s)", "Wheel type", "Use settings for this wheel type"};
    for (const char* k : kBasic) if (std::strcmp(it.label, k) == 0) return true;
    return false;
}

// The folder (kGroups index) a page or tool belongs to, or -1.
int groupIndexOf(int i) {
    if (isGroup(i)) return -1;
    const char* l = g_items[i].label;
    for (int gi = 0; gi < static_cast<int>(std::size(kGroups)); ++gi)
        for (const char* m : kGroups[gi].members) {
            if (std::strcmp(m, "*preset") == 0 ? l == g_carHeader
                : std::strcmp(m, "*advanced") == 0 ? l == g_advancedLabel : std::strcmp(m, l) == 0) return gi;
        }
    return -1;
}

std::vector<int> visibleItems() {
    std::vector<int> rows;
    const int n = static_cast<int>(g_items.size());
    auto topLevel = [&](int i) { return g_items[i].kind == ItemKind::Header || g_items[i].kind == ItemKind::Action; };
    if (g_category < 0 && g_group < 0) {
        for (int i = g_groupFirst; i < n; ++i) rows.push_back(i);   // folders first
        for (int i = 0; i < std::min(n, g_groupFirst); ++i)
            if (topLevel(i) && groupIndexOf(i) < 0) rows.push_back(i);
    } else if (g_category < 0) {
        const MenuGroup& gr = kGroups[g_group - g_groupFirst];
        for (const char* m : gr.members)                             // in the folder's own order
            for (int i = 0; i < std::min(n, g_groupFirst); ++i)
                if (topLevel(i) && groupIndexOf(i) == g_group - g_groupFirst &&
                    (std::strcmp(m, "*preset") == 0 ? g_items[i].label == g_carHeader
                     : std::strcmp(m, "*advanced") == 0 ? g_items[i].label == g_advancedLabel
                     : std::strcmp(m, g_items[i].label) == 0)) {
                    const int act = g_items[i].action;   // recorders: only with Show advanced settings
                    if (!g_showAdvanced && g_items[i].kind == ItemKind::Action &&
                        (act == kActSession || act == kActGearStudy || act == kActSuspension || act == kActRoad)) break;
                    rows.push_back(i); break;
                }
    } else {
        for (int i = g_category + 1; i < n && g_items[i].kind != ItemKind::Header && g_items[i].kind != ItemKind::Action; ++i)
            if (g_showAdvanced || g_items[i].kind == ItemKind::Sub || basicItem(g_category, g_items[i])) rows.push_back(i);
        // A heading with nothing shown under it goes too.
        std::vector<int> kept;
        for (size_t k = 0; k < rows.size(); ++k) {
            if (g_items[rows[k]].kind == ItemKind::Sub && (k + 1 >= rows.size() || g_items[rows[k + 1]].kind == ItemKind::Sub)) continue;
            kept.push_back(rows[k]);
        }
        rows.swap(kept);
    }
    return rows;
}

void moveSelection(int dir) {
    g_learning = -1;
    g_wizardStep = -1;
    const std::vector<int> rows = visibleItems();
    if (rows.empty()) return;
    auto at = std::find(rows.begin(), rows.end(), g_menuSel);
    int pos = at == rows.end() ? 0 : static_cast<int>(at - rows.begin());
    const int n = static_cast<int>(rows.size());
    for (int tries = 0; tries < n; ++tries) {   // headings inside a page are not selectable
        pos = (pos + dir + n) % n;
        if (g_items[rows[pos]].kind != ItemKind::Sub) break;
    }
    g_menuSel = rows[pos];
}

void openCategory() {
    if (isGroup(g_menuSel)) {
        g_group = g_menuSel;
        const std::vector<int> rows = visibleItems();
        if (rows.empty()) { g_group = -1; return; }
        g_menuSel = rows.front();
        return;
    }
    g_category = g_menuSel;
    const std::vector<int> rows = visibleItems();
    if (rows.empty()) { g_category = -1; return; }
    g_menuSel = rows.front();
    for (int r : rows) if (g_items[r].kind != ItemKind::Sub) { g_menuSel = r; break; }
}

void closeCategory() {
    if (g_category >= 0) { g_menuSel = g_category; g_category = -1; return; }
    if (g_group >= 0) { g_menuSel = g_group; g_group = -1; }
}

wb::layout::Editor g_edit;
void finishLayout(bool save);
void startLayout();
void onKey(DWORD key, WORD, BYTE, BOOL, BOOL isWithAlt, BOOL wasDownBefore, BOOL isUpNow) {
    if (supersededByReload()) return;   // a reloaded copy has the keys
    {   // Keys bound to functions: held state for the wheel thread (driving, menu closed).
        uint32_t bits = 0;
        if (!wb::bind::notAKey(key))
            for (int f = 0; f < wb::bind::kCount; ++f) if (g_cfg.binds.key[f] == static_cast<int>(key)) bits |= 1u << f;
        if (bits) {
            if (isUpNow) g_vKeyHeld.fetch_and(~bits);
            else if (!g_menuOpen && g_guideStep < 0 && !g_edit.active && !isWithAlt) {
                g_vKeyHeld.fetch_or(bits);
                if (!wasDownBefore) g_vKeyLatch.fetch_or(bits);
                return;
            }
        }
    }
    if (isUpNow || isWithAlt) return;
    // Learning a function's key: the next key that isn't Esc / Backspace.
    if (g_menuOpen && g_learning >= 0 && !wasDownBefore && key != VK_ESCAPE && key != VK_BACK && !wb::bind::notAKey(key)) {
        if (const int fn = bindIdOf(g_items[g_learning]); fn >= 0) { learnKey(fn, key); return; }
    }
    g_keyRepeats = wasDownBefore ? g_keyRepeats + 1 : 0;
    // Menu key: backslash. VK_OEM_5 is \ on US / UK keyboards (and the yen key
    // on Japanese ones); VK_OEM_102 is the \ key beside right Shift on
    // Japanese and ISO keyboards. [Menu] Key= picks another (virtual-key code).
    if (g_keyLearning && wb::bind::notAKey(key)) return;   // a controller's VK_GAMEPAD code isn't a key
    if (g_keyLearning) {
        g_keyLearning = false;
        if (key == VK_ESCAPE) { toast("Menu key not changed"); return; }
        if (key == VK_UP || key == VK_DOWN || key == VK_LEFT || key == VK_RIGHT || key == VK_RETURN || key == VK_BACK) {
            toast("That key is used inside the menu; pick another");
            return;
        }
        g_menuKey = (key == VK_OEM_5 || key == VK_OEM_102) ? 0 : key;
        iniWrite(L"Menu", L"Key", std::to_wstring(g_menuKey).c_str(), (iniFile()).c_str());
        const auto name = keyName(g_menuKey);
        toast(("Menu key is now " + name).c_str());
        log(L"Menu key set to " + std::wstring(name.begin(), name.end()) + L".");
        return;
    }
    const bool menuKey = g_menuKey ? key == g_menuKey : (key == VK_OEM_5 || key == VK_OEM_102);
    if (g_edit.active) {
        if (!wasDownBefore && (key==VK_ESCAPE || key==VK_BACK || menuKey || key==VK_RETURN))
            finishLayout(key==VK_RETURN && !menuKey);
        return;
    }
    if (g_menuOpen && !menuKey && key=='H' && !wasDownBefore && g_guideStep<0 && g_learning<0 && !onPedalPage()) {
        startLayout(); return;
    }
    if (g_clutchOnly) {
        if (menuKey || key == VK_ESCAPE || key == VK_BACK) finishPedals("Clutch detection cancelled");
        if (!menuKey) return;
    }
    if (menuKey && g_guideStep >= 0) { endGuide("Setup guide closed (menu > Setup guide)"); return; }
    if (menuKey && !g_menuOpen && !iniBool(L"Menu", L"GuideDone", false)) { startGuide(); return; }   // first time
    if (g_guideStep >= 0) { guideKey(key); return; }
    if (menuKey) {
        g_menuOpen = !g_menuOpen;
        if (g_menuOpen) rememberSaved();   // Undo returns to how things were when the menu opened
        if (!g_menuOpen && g_menuDirty) {
            saveMenu();
            rememberSaved();
            g_menuDirty = false;
            toast("Wheel settings saved");
        }
        return;
    }
    if (!g_menuOpen) return;
    if (key == VK_ESCAPE || key == VK_BACK) {
        if (wasDownBefore) return;
        if (g_learning >= 0) { g_learning = -1; if (g_wizardStep >= 0) { g_wizardStep = -1; toast("Shifter wizard stopped"); } }
        else if (g_category >= 0 || g_group >= 0) closeCategory();
        else if (key == VK_ESCAPE) onKey(g_menuKey ? g_menuKey : VK_OEM_5, 0, 0, FALSE, FALSE, FALSE, FALSE);   // Esc on the first page: save & close
        return;
    }
    // A held key repeats only for values and moving; toggles, buttons and
    // actions happen once per press.
    if (wasDownBefore && (key == VK_RETURN || ((key == VK_LEFT || key == VK_RIGHT) &&
                                               (g_category < 0 || g_items[g_menuSel].kind != ItemKind::Number))))
        return;
    switch (key) {
        case VK_UP: moveSelection(-1); break;
        case VK_DOWN: moveSelection(1); break;
        case VK_DELETE: if (g_category >= 0) resetItem(); break;
        case VK_LEFT:
        case VK_RIGHT: case VK_RETURN: {
            if (key == VK_LEFT && g_category < 0) break;
            if (g_category < 0) {
                if (g_items[g_menuSel].kind == ItemKind::Action) runAction(g_items[g_menuSel].action);
                else openCategory();
                break;
            }
            // A held Left / Right on a value steps faster the longer it is held
            // (keyboard or gamepad), so a slider fills quickly.
            const bool value = g_items[g_menuSel].kind == ItemKind::Number && key != VK_RETURN;
            const int steps = value && wasDownBefore ? wb::padmenu::repeatSteps(g_keyRepeats) : 1;
            for (int i = 0; i < steps; ++i) changeItem(key == VK_LEFT ? -1 : 1);
            break;
        }
        default: break;
    }
}

// What a wheel button does, for the popup.
std::string buttonRole(int b) {
    if (b < 0) return "";
    const Config& c = g_cfg;
    if (b == c.gear.upButton) return "Shift up";
    if (b == c.gear.downButton) return "Shift down";
    if (b == c.gear.reverseButton) return "Reverse button";
    if (b == c.gear.toggleButton) return "Manual / auto";
    for (const Item& it : g_items) {
        const int fn = bindIdOf(it);
        if (fn >= 0 && c.binds.alt[fn] == b) return it.label;
    }
    for (const Item& it : g_items)
        if (it.kind == ItemKind::Button && it.section && std::wcscmp(it.section, L"Buttons") == 0 && *it.button == b)
            return it.label;
    if (hatName(b) && c.povDpad) return "the controller's D-pad";
    return "not assigned (menu > Button mapping)";
}

std::string narrow(const wchar_t* w) {
    char out[128];
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, sizeof(out), nullptr, nullptr);
    return out;
}

// Wheel status popup, top center: on every wheel button press, and when the
// wheel connects or disconnects.
// Themed versions (defined with the menu artwork further down); false when
// the artwork is missing, and the plain boxes are drawn instead.
bool drawStatusStyled(const std::string& line, bool bad);
bool drawGearStyled(const char* text, bool alert, bool clutch);
bool drawGuideStyled();
// The menu theme for every other panel (device panels, HUD editor, mouse
// buttons, telemetry): its panel artwork, fonts and colours, or plain ones.
void themePanel(float x, float y, float w, float h, float alpha = 0.95f);
void themeText(const std::string& s, float x, float y, float size, int align, int kind = 0, float alpha = 1.0f);
uint32_t themeAccent();
uint32_t themeTrack();
uint32_t themeDimFill();
bool themeImage(float x, float y, float w, float h, float alpha);   // the theme's panel only (false: none)

// Button test: a panel per device (like a sim's controller page): its eight
// axes with the travel reached so far, what each one drives, and a grid of
// its buttons - lit while pressed, tinted when they have a job.
bool g_devicePanelOpen = false;   // reset the travel seen when the page opens
void drawDevicePanels() {
    static int lo[kDevPanels][8], hi[kDevPanels][8], topButton[kDevPanels];
    if (!g_devicePanelOpen) {
        for (int d = 0; d < kDevPanels; ++d) { topButton[d] = 0; for (int a = 0; a < 8; ++a) { lo[d][a] = 1 << 30; hi[d][a] = -1; } }
        g_devicePanelOpen = true;
    }
    const uint32_t present = g_devPresent.load();
    const Config& c = g_cfg;
    const bool sepPedals = (present & 2) != 0;
    auto role = [&](int d, int a) -> const char* {
        if (d == 0 && a == c.steeringAxis) return "Steering";
        const int pd = sepPedals ? 1 : 0;
        if (d == pd && a == g_setup.throttleAxis) return "Throttle";
        if (d == pd && a == g_setup.brakeAxis) return "Brake";
        if (d == pd && g_setup.clutchEnabled && a == g_setup.clutchAxis) return "Clutch";
        if (d >= 2 && c.shifterHbAxis > 0 && a + 1 == static_cast<int>(c.shifterHbAxis) &&
            (c.shifterHbDevice <= 0 || static_cast<int>(c.shifterHbDevice) == d - 1)) return "Handbrake";
        return nullptr;
    };
    const float colW = 0.27f, x0 = 0.015f, top = 0.07f, bar = 0.0135f, cell = 0.031f;
    float colY[2] = {top, top};
    int shown = 0;
    for (int d = 0; d < kDevPanels; ++d) {
        if (!(present & (1u << d))) continue;
        const uint64_t bits = d == 0 ? g_buttonsDown.load() : d == 1 ? g_pedalButtons.load() : g_extraDown[d - 2].load();
        for (int b = 63; b >= 0; --b) if (bits >> b & 1) { topButton[d] = std::max(topButton[d], b + 1); break; }
        const int buttons = topButton[d] > 32 ? 64 : 32;
        const int col = colY[0] <= colY[1] ? 0 : 1;
        const float x = x0 + col * (colW + 0.012f), y0 = colY[col];
        const float h = 0.034f + 8 * bar + 0.012f + (buttons / 8) * cell + 0.01f;
        themePanel(x, y0, colW, h);
        const std::string name = d == 0 ? inputName(g_wheelName) : d == 1 ? inputName(g_pedalsName) : inputName(g_extraName[d - 2]);
        themeText(name.empty() ? std::string("Device") : name, x + 0.010f, y0 + 0.008f, 0.018f, 0);
        float y = y0 + 0.034f;
        for (int a = 0; a < 8; ++a) {
            const int v = std::clamp(g_devAxis[d][a].load(), 0, 65535);
            lo[d][a] = std::min(lo[d][a], v); hi[d][a] = std::max(hi[d][a], v);
            const char* r = role(d, a);
            char lab[32];
            std::snprintf(lab, sizeof(lab), "%ls", kAxisNames[a]);
            themeText(lab, x + 0.010f, y + 0.0005f, 0.011f, 0, 1);
            const float bx = x + 0.035f, bw = colW - 0.035f - (r ? 0.075f : 0.012f);
            g_ui.rect(bx, y + 0.002f, bw, bar - 0.004f, themeTrack());
            if (hi[d][a] > lo[d][a] + 600)   // the travel reached since the page opened
                g_ui.rect(bx + bw * lo[d][a] / 65535.0f, y + 0.002f, bw * (hi[d][a] - lo[d][a]) / 65535.0f, bar - 0.004f, themeDimFill());
            const uint32_t fill = r ? themeAccent() : 0xFFFFFFE0;
            g_ui.rect(bx + bw * v / 65535.0f - 0.002f, y + 0.001f, 0.004f, bar - 0.002f, fill);
            if (r) {
                char rl[40];
                std::snprintf(rl, sizeof(rl), "%s %d%%", r, static_cast<int>(std::lround(v / 655.35)));
                themeText(rl, x + colW - 0.008f, y + 0.0005f, 0.011f, 2, 3);
            }
            y += bar;
        }
        y += 0.012f;
        const float cw = (colW - 0.016f) / 8;
        for (int b = 0; b < buttons; ++b) {
            const int global = d == 0 ? b : d >= 2 ? 64 + 64 * (d - 2) + b : -1;
            const bool down = bits >> b & 1;
            const bool assigned = global >= 0 && buttonRole(global).rfind("not assigned", 0) != 0;
            const float bx = x + 0.008f + (b % 8) * cw, by = y + (b / 8) * cell;
            g_ui.rect(bx + 0.002f, by + 0.002f, cw - 0.004f, cell - 0.004f, down ? themeAccent() : assigned ? themeDimFill() : themeTrack());
            char num[8]; std::snprintf(num, sizeof(num), "%d", b);
            themeText(num, bx + cw / 2, by + 0.008f, 0.013f, 1, down ? 0 : 1);
        }
        colY[col] = y0 + h + 0.012f;
        ++shown;
    }
    if (!shown) themeText("No wheel or device found", x0 + 0.01f, top, 0.018f, 0);
}
void drawWheelStatus() {
    // Only while the menu's Button test page is open.
    if (!g_ui.ok || !g_menuOpen || g_category < 0 || std::strcmp(g_items[g_category].label, "Button test") != 0) { g_devicePanelOpen = false; return; }
    drawDevicePanels();
    const uint64_t now = GetTickCount64();
    std::string line;
    uint32_t accent = 0x2AA050FF;  // green
    const uint64_t pressedAt = g_lastButtonAt.load(), changedAt = g_connectionChangedAt.load();
    if (changedAt && now - changedAt < 3000 && changedAt >= pressedAt) {
        const bool on = g_wheelConnected.load();
        line = inputName(g_wheelName) + (on ? "  connected" : "  disconnected");
        if (!on) accent = 0xC03030FF;
    } else if (pressedAt && now - pressedAt < 1500) {
        const int b = g_lastButton.load();
        const int xs = extraSlot(b);
        line = hatName(b) ? inputName(g_wheelName) + "   " + hatName(b) + "  >  " + buttonRole(b)
             : xs >= 0 ? inputName(g_extraName[xs]) + "   " + (xs == 0 ? std::string("Shifter") : "Device " + std::to_string(xs + 1)) +
                             " button " + std::to_string((b - 64) % 64) + "  >  " + buttonRole(b)
                       : inputName(g_wheelName) + "   Button " + std::to_string(b) + "  >  " + buttonRole(b);
    } else if (g_shAxisAt.load() && now - g_shAxisAt.load() < 1500) {
        // Which shifter axis moves: set it as Shifter > Handbrake axis.
        const int a = g_shAxisMoved.load(), dv = std::clamp(g_shAxisDev.load(), 0, kExtraMax - 1);
        line = inputName(g_extraName[dv]) + "   Device " + std::to_string(dv + 1) + "  Axis " + narrow(kAxisNames[std::clamp(a, 0, kAxisIdCount - 1)]) + " (" +
               std::to_string(a + 1) + ") at " + std::to_string(g_shAxisPct.load()) + "%";
    } else {
        return;
    }
    if (drawStatusStyled(line, accent != 0x2AA050FF)) return;
    const float w = 0.34f, x = 0.5f - w / 2, y = 0.03f;
    g_ui.rect(x, y, w, 0.04f, 0x0E1116E0);
    g_ui.rect(x, y, 0.006f, 0.04f, accent);
    g_ui.text(line.c_str(), 0.5f, y + 0.009f, 0.019f, 0xFFFFFFFF, 1);
}

bool hudVisible();
void drawGear() {
    const int gear = g_gearShown.load();
    if (!g_ui.ok || gear == -2 || !g_driving.load() || !g_cfg.gear.display) return;
    if (hudVisible()) return;  // the speedometer shows the gear
    if (g_hudBlocked.load() || (g_phoneUp.load() && g_cfg.hud.phoneMode > 1.5)) return;
    const bool manual = g_manualActive.load();
    const bool refused = GetTickCount64() - g_refusedAt.load() < 600;
    char text[16];
    if (gear == 0) std::snprintf(text, sizeof(text), "%s R", manual ? "M" : "A");
    else if (gear < 0) std::snprintf(text, sizeof(text), "%s N", manual ? "M" : "A");
    else std::snprintf(text, sizeof(text), "%s %d", manual ? "M" : "A", gear);
    if (g_stalled.load()) std::snprintf(text, sizeof(text), "STALL");
    if (drawGearStyled(text, refused || g_stalled.load(), g_clutchIn.load())) return;
    g_ui.rect(0.905f, 0.86f, 0.075f, 0.055f, (refused || g_stalled.load()) ? 0xC02020D0 : 0x0E1116C0);
    g_ui.text(text, 0.9425f, 0.866f, 0.038f, g_clutchIn.load() ? 0xFFD040FF : 0xFFFFFFFF, 1);
}

// ---------------------------------------------------------------------------
// Speedometer HUD. A skin is a folder under WheelBridge\skins\ with a
// skin.ini and its images. The ini names a canvas size and layers, drawn in
// order:
//   [Skin]    Name=, Width=400, Height=400
//   [Layer1]  Image=dial.png                 a fixed image
//             Frames=needle_%03d.png         one image per step of a value,
//               Count=101 Value=rpm_frac Scale=100 Offset=0
//             Frames=gear_%s.png Names=R,N,1,2,3  one image per name (index = value)
//             Text=%.0f Value=speed          text (drawn by ViceHook)
//               or Names=KM/H,MPH            text by index
//             Size=48 Color=FFFFFFFF Align=center AltColor=FF4020FF AltWhen=shift
//             X= Y= W= H=                    in canvas pixels (text: X,Y is the anchor)
//             Visible=shift                  drawn only while that value is above 0.5
// Values: speed, rpm, rpm_frac (0..1 of redline), redline, gear (R 0, N 1,
// 1st 2 ...), shift (blinking), shift_on, nitro, mph, kmh, throttle, brake,
// clutch, manual, stalled.
using HudCreateTexture = VhCreateTexture;
struct HudApi { VhCreateTexture create{}; VhDrawImage image{}; bool ok = false; } g_hudApi;

std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), n, nullptr, nullptr);
    return out;
}

struct HudLayer {
    enum Kind { kImage, kFrames, kText } kind = kImage;
    std::string value, visible, altWhen, format;
    bool optional = false;                   // a missing image is fine (e.g. a portrait you add yourself)
    bool blend = true;                       // numbered frames: cross-fade the two nearest (smooth needles)
    bool portrait = false;                   // SeeThrough=1: drawn at the portrait opacity setting
    float bob = 0, hop = 0, shake = 0, pulse = 0;  // motion (canvas px / % size), see drawHud
    float opacity = 1.0f;                    // the layer's own opacity (Opacity= in skin.ini, 0..100)
    std::wstring font, altFont;              // glyph-image fonts for text (folders), empty = ViceHook's text
    std::vector<std::string> names;          // frame or text names by index
    std::vector<std::wstring> paths;         // image files (kImage: 1, kFrames: Count or names)
    std::vector<int> tex;                    // -2 not loaded yet, -1 missing
    double scale = 1.0, offset = 0.0;
    float x = 0, y = 0, w = 0, h = 0, size = 32;
    uint32_t color = 0xFFFFFFFF, altColor = 0xFF3020FF;
    int align = 1;
};
struct HudSkin {
    std::wstring name, dir;
    float width = 400, height = 400;
    std::vector<HudLayer> layers;
    size_t loadCursor = 0;                   // textures are loaded a few per tick
    bool loaded = false;
};
HudSkin g_skin;
std::vector<std::wstring> g_skinNames;       // folders found under WheelBridge\skins

std::wstring skinsDir() { return g_dir + L"WheelBridge\\skins\\"; }

void findSkins() {
    g_skinNames.clear();
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((skinsDir() + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
        const std::wstring ini = skinsDir() + fd.cFileName + L"\\skin.ini";
        // Hidden=1 in [Skin]: kept on disk (other skins may use its images) but not offered in the menu.
        if (GetFileAttributesW(ini.c_str()) != INVALID_FILE_ATTRIBUTES &&
            GetPrivateProfileIntW(L"Skin", L"Hidden", 0, ini.c_str()) == 0)
            g_skinNames.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(g_skinNames.begin(), g_skinNames.end());
}

std::wstring skinString(const std::wstring& ini, const std::wstring& sec, const wchar_t* key, const wchar_t* def = L"") {
    wchar_t buf[1024];
    GetPrivateProfileStringW(sec.c_str(), key, def, buf, 1024, ini.c_str());
    return buf;
}
double skinNumber(const std::wstring& ini, const std::wstring& sec, const wchar_t* key, double def) {
    const std::wstring v = skinString(ini, sec, key);
    if (v.empty()) return def;
    wchar_t* end = nullptr;
    const double d = wcstod(v.c_str(), &end);
    return end != v.c_str() ? d : def;
}
std::vector<std::string> splitNames(const std::wstring& v) {
    std::vector<std::string> out;
    std::string cur, all = utf8(v);
    for (char ch : all) {
        if (ch == ',') { out.push_back(cur); cur.clear(); }
        else if (ch != ' ' || !cur.empty()) cur += ch;
    }
    if (!all.empty()) out.push_back(cur);
    return out;
}

void loadSkin(const std::wstring& name) {
    g_skin = {};
    g_skin.name = name;
    g_skin.dir = skinsDir() + name + L"\\";
    const std::wstring ini = g_skin.dir + L"skin.ini";
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        log(L"Speedometer: skin '" + name + L"' not found (" + ini + L").");
        return;
    }
    g_skin.width = static_cast<float>(skinNumber(ini, L"Skin", L"Width", 400));
    g_skin.height = static_cast<float>(skinNumber(ini, L"Skin", L"Height", 400));
    for (int i = 1; i <= 64; ++i) {
        const std::wstring sec = L"Layer" + std::to_wstring(i);
        const std::wstring image = skinString(ini, sec, L"Image"), frames = skinString(ini, sec, L"Frames"),
                           text = skinString(ini, sec, L"Text"), names = skinString(ini, sec, L"Names");
        if (image.empty() && frames.empty() && text.empty() && names.empty()) continue;
        HudLayer L;
        L.value = utf8(skinString(ini, sec, L"Value"));
        L.visible = utf8(skinString(ini, sec, L"Visible"));
        L.altWhen = utf8(skinString(ini, sec, L"AltWhen"));
        L.optional = skinNumber(ini, sec, L"Optional", 0) != 0;
        L.blend = skinNumber(ini, sec, L"Blend", 1) != 0;
        L.opacity = static_cast<float>(std::clamp(skinNumber(ini, sec, L"Opacity", 100.0), 0.0, 100.0) / 100.0);
        L.portrait = skinNumber(ini, sec, L"SeeThrough", 0) != 0;
        L.bob = static_cast<float>(skinNumber(ini, sec, L"Bob", 0));
        L.hop = static_cast<float>(skinNumber(ini, sec, L"Hop", 0));
        L.shake = static_cast<float>(skinNumber(ini, sec, L"Shake", 0));
        L.pulse = static_cast<float>(skinNumber(ini, sec, L"Pulse", 0));
        if (const std::wstring f = skinString(ini, sec, L"Font"); !f.empty()) L.font = g_skin.dir + f + L"\\";
        if (const std::wstring f = skinString(ini, sec, L"AltFont"); !f.empty()) L.altFont = g_skin.dir + f + L"\\";
        L.names = splitNames(names);
        L.scale = skinNumber(ini, sec, L"Scale", 1.0);
        L.offset = skinNumber(ini, sec, L"Offset", 0.0);
        L.x = static_cast<float>(skinNumber(ini, sec, L"X", 0));
        L.y = static_cast<float>(skinNumber(ini, sec, L"Y", 0));
        L.w = static_cast<float>(skinNumber(ini, sec, L"W", g_skin.width));
        L.h = static_cast<float>(skinNumber(ini, sec, L"H", g_skin.height));
        L.size = static_cast<float>(skinNumber(ini, sec, L"Size", 32));
        L.color = static_cast<uint32_t>(std::wcstoul(skinString(ini, sec, L"Color", L"FFFFFFFF").c_str(), nullptr, 16));
        L.altColor = static_cast<uint32_t>(std::wcstoul(skinString(ini, sec, L"AltColor", L"FF3020FF").c_str(), nullptr, 16));
        const std::wstring align = skinString(ini, sec, L"Align", L"center");
        L.align = align == L"left" ? 0 : align == L"right" ? 2 : 1;
        if (!image.empty()) {
            L.kind = HudLayer::kImage;
            L.paths.push_back(g_skin.dir + image);
        } else if (!frames.empty()) {
            L.kind = HudLayer::kFrames;
            const std::string pattern = utf8(frames);
            const int count = static_cast<int>(skinNumber(ini, sec, L"Count", static_cast<double>(L.names.size())));
            for (int f = 0; f < std::clamp(count, 0, 2000); ++f) {
                char file[512];
                if (!L.names.empty() && f < static_cast<int>(L.names.size()))
                    std::snprintf(file, sizeof(file), pattern.c_str(), L.names[f].c_str());
                else
                    std::snprintf(file, sizeof(file), pattern.c_str(), f);
                wchar_t wfile[512];
                MultiByteToWideChar(CP_UTF8, 0, file, -1, wfile, 512);
                L.paths.push_back(g_skin.dir + wfile);
            }
        } else {
            L.kind = HudLayer::kText;
            L.format = utf8(text.empty() ? std::wstring(L"%.0f") : text);
        }
        L.tex.assign(L.paths.size(), -2);
        g_skin.layers.push_back(std::move(L));
    }
    size_t images = 0;
    for (const auto& L : g_skin.layers) images += L.paths.size();
    log(fmt(L"Speedometer: skin '%ls', %d layer(s), %d image(s).", name.c_str(), static_cast<int>(g_skin.layers.size()),
            static_cast<int>(images)));
}

// Loads up to n textures (a few per tick, so a big skin does not stall the game).
void loadSkinTextures(int n) {
    if (g_skin.loaded || !g_hudApi.ok) return;
    size_t k = 0;
    for (auto& L : g_skin.layers) {
        for (size_t f = 0; f < L.tex.size(); ++f, ++k) {
            if (k < g_skin.loadCursor) continue;
            if (n-- <= 0) return;
            L.tex[f] = g_hudApi.create(utf8(L.paths[f]).c_str());
            if (L.tex[f] < 0 && f == 0 && !L.optional) log(L"Speedometer: image missing: " + L.paths[f]);
            ++g_skin.loadCursor;
        }
    }
    g_skin.loaded = true;
}

// The game window's width / height (the overlay is 0..1 in both directions).
float windowAspect() {
    static float aspect = 16.0f / 9.0f;
    static uint64_t checkedAt = 0;
    const uint64_t now = GetTickCount64();
    if (now - checkedAt < 2000) return aspect;
    checkedAt = now;
    struct Find { DWORD pid; HWND best; LONG area; } f{GetCurrentProcessId(), nullptr, 0};
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        auto* f = reinterpret_cast<Find*>(p);
        DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
        RECT r{};
        if (pid == f->pid && IsWindowVisible(w) && !GetWindow(w, GW_OWNER) && GetClientRect(w, &r)) {
            const LONG area = (r.right - r.left) * (r.bottom - r.top);
            if (area > f->area) { f->area = area; f->best = w; }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&f));
    RECT r{};
    if (f.best && GetClientRect(f.best, &r) && r.bottom > r.top) aspect = float(r.right - r.left) / float(r.bottom - r.top);
    return aspect;
}

// A glyph-image font: a folder with font.ini ([Widths] hex code = width /
// height) and one PNG per character, named by its hex code (0041.png). The
// images are all one line high; text is drawn as a row of them, so a skin
// can use any font (ViceHook's drawText has only its own).
struct GlyphFont {
    std::map<uint32_t, float> width;         // advance / line height
    std::map<uint32_t, int> tex;             // -2 not loaded, -1 missing
    bool ok = false;
};
std::map<std::wstring, GlyphFont> g_fonts;

GlyphFont& glyphFont(const std::wstring& dir) {
    auto it = g_fonts.find(dir);
    if (it != g_fonts.end()) return it->second;
    GlyphFont& f = g_fonts[dir];
    const std::wstring ini = dir + L"font.ini";
    std::vector<wchar_t> keys(16384);
    const DWORD n = GetPrivateProfileStringW(L"Widths", nullptr, L"", keys.data(), static_cast<DWORD>(keys.size()), ini.c_str());
    for (const wchar_t* k = keys.data(); k < keys.data() + n && *k; k += wcslen(k) + 1) {
        const uint32_t code = static_cast<uint32_t>(std::wcstoul(k, nullptr, 16));
        f.width[code] = static_cast<float>(skinNumber(ini, L"Widths", k, 0.5));
        f.tex[code] = -2;
    }
    f.ok = !f.width.empty();
    if (!f.ok) log(L"Speedometer: font missing or empty: " + ini);
    return f;
}

// Draws text with a glyph font; size is the line height. align 0 left, 1 centre, 2 right.
void drawGlyphText(GlyphFont& f, const std::string& text, float x, float y, float size, float sizeX, int align, float alpha) {
    // UTF-8 to code points.
    std::vector<uint32_t> cps;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = text[i];
        uint32_t cp = c; int extra = 0;
        if (c >= 0xF0) { cp = c & 0x07; extra = 3; } else if (c >= 0xE0) { cp = c & 0x0F; extra = 2; } else if (c >= 0xC0) { cp = c & 0x1F; extra = 1; }
        ++i;
        for (int k = 0; k < extra && i < text.size(); ++k, ++i) cp = (cp << 6) | (text[i] & 0x3F);
        cps.push_back(cp);
    }
    float total = 0;
    for (uint32_t cp : cps) { auto w = f.width.find(cp); total += (w != f.width.end() ? w->second : 0.3f) * sizeX; }
    float pen = align == 0 ? x : align == 2 ? x - total : x - total / 2;
    for (uint32_t cp : cps) {
        auto w = f.width.find(cp);
        const float adv = (w != f.width.end() ? w->second : 0.3f) * sizeX;
        if (w != f.width.end()) {
            int& t = f.tex[cp];
            if (t == -2) {
                wchar_t name[16]; swprintf_s(name, L"%04X.png", cp);
                std::wstring dir;
                for (const auto& kv : g_fonts) if (&kv.second == &f) dir = kv.first;
                t = GetFileAttributesW((dir + name).c_str()) != INVALID_FILE_ATTRIBUTES ? g_hudApi.create(utf8(dir + name).c_str()) : -1;
            }
            if (t >= 0) g_hudApi.image(t, pen, y, adv, size, alpha);
        }
        pen += adv;
    }
}

// Seconds from the high-resolution clock (GetTickCount64 steps in ~15 ms,
// too coarse for smooth motion at high frame rates).
double hudSeconds() {
    static LARGE_INTEGER freq{};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) / static_cast<double>(freq.QuadPart);
}

struct HudState {
    double rpmFrac = 0, rpm = 0, redline = 0;
    double kmh = 0;              // smoothed speed for display
    int shownSpeed = 0;          // the number on screen (changes only by a clear step)
    double lastDraw = 0;         // seconds (high-resolution clock)
    double nitro = 1.0;          // nitro bar 0..1 as drawn (eased toward the physics estimate)
    double fade = 0;
    double nitroAt = 0;             // whole-HUD fade 0..1 (in and out of a car, on and off)
    uint64_t lastLog = 0;
    // Portrait animation.
    double bobPhase = 0, nitroGlow = 0, time = 0;
    double hopAt = -10, nextBlink = 0, blinkUntil = 0;
    int lastGear = -99;
    // Per-frame motion (canvas px, size factor).
    float dx = 0, dy = 0, hopDy = 0, grow = 1, shakeY = 0;
    bool demo=false;
    double dim=1;
} g_hudState;
int demoGear(double t) { return 1+static_cast<int>(t/4.054)%5; }

double carLightValue(const std::string& v);  // dashboard lights, from the car functions (below)
double hudValue(const std::string& v) {
    const Config& c = g_cfg;
    const HudState& h = g_hudState;
    const double kmh = h.demo ? h.kmh : g_speedMs.load() * 3.6;
    if (v == "speed") return h.shownSpeed;
    if (v == "speed_kmh") return kmh;
    if (v == "speed_mph") return kmh / 1.609344;
    if (v == "rpm") return h.rpm;
    if (v == "rpm_frac") return h.rpmFrac;
    if (v == "redline") return h.redline;
    if (v == "gear") {
        const int g = h.demo ? demoGear(h.time) : g_gearShown.load();
        return g == 0 ? 0 : g < 0 ? 1 : g + 1;
    }
    if (v == "shift_on") return h.rpmFrac >= shiftPoint(c) / 100.0 ? 1 : 0;
    if (v == "shift") return (h.rpmFrac >= shiftPoint(c) / 100.0 && (GetTickCount64() / 110) % 2 == 0) ? 1 : 0;
    // Nitro "on": firing, or held with some left (so an empty bottle does not glow).
    if (!g_cfg.hud.nitroLive && (v == "nitro" || v == "nitro_firing" || v == "nitro_empty")) return 0;
    if (!g_cfg.hud.nitroLive && v == "nitro_level") return 1;
    if (v == "nitro") return (g_nitroFiring.load() || (g_nitroHeld.load() && g_nitroLevel.load() > 0.01f)) ? 1 : 0;
    if (v == "nitro_firing") return g_nitroFiring.load() ? 1 : 0;
    if (v == "nitro_empty") return g_nitroLevel.load() <= 0.01f ? 1 : 0;
    if (v == "nitro_level") return h.nitro;
    if (v == "mph") return c.hud.mph ? 1 : 0;
    if (v == "kmh") return c.hud.mph ? 0 : 1;
    if (v == "throttle") return g_padThrottle.load();
    if (v == "brake") return g_padBrake.load();
    if (v == "clutch") return g_clutchPct.load() / 100.0;
    if (v == "manual") return g_manualActive.load() ? 1 : 0;
    if (v == "stalled") return g_stalled.load() ? 1 : 0;
    // Reaction slots for portrait pictures (e.g. portrait_blink.png).
    if (v == "blink") return h.time < h.blinkUntil ? 1 : 0;
    if (v == "hit") return GetTickCount64() - g_impactAt.load() < 900 ? 1 : 0;
    if (v == "excited") return (g_nitroHeld.load() || h.rpmFrac >= shiftPoint(c) / 100.0) ? 1 : 0;
    if (v == "idle") return (g_speedMs.load() < 1.0 && !g_nitroHeld.load()) ? 1 : 0;
    if (v == "calm") return (h.time >= h.blinkUntil && GetTickCount64() - g_impactAt.load() >= 900 &&
                             !g_nitroHeld.load() && h.rpmFrac < shiftPoint(c) / 100.0) ? 1 : 0;
    return carLightValue(v);
}

bool hudVisible() {
    return g_cfg.hud.enabled && g_driving.load() && !g_skin.layers.empty() && !g_hudBlocked.load() &&
           !(g_cfg.hud.hideFirstPerson && g_firstPerson.load()) &&
           !(g_phoneUp.load() && g_cfg.hud.phoneMode > 1.5);
}

// How far in the speedometer is faded: 1 shown, the dimmed level with the phone out.
double hudTarget() {
    if (!hudVisible()) return 0.0;
    if (g_phoneUp.load() && g_cfg.hud.phoneMode > 0.5) return g_cfg.hud.phoneDim / 100.0;
    return 1.0;
}

void drawHud() {
    if (!g_ui.ok || !g_hudApi.ok) return;
    const Config::Hud& c = g_cfg.hud;
    if (!g_skinNames.empty()) {
        const int i = std::clamp(static_cast<int>(g_cfg.hud.skinIndex), 0, static_cast<int>(g_skinNames.size()) - 1);
        if (g_cfg.hud.skin != g_skinNames[i]) { std::lock_guard<std::mutex> lock(g_cfgLock); g_cfg.hud.skin = g_skinNames[i]; }
    }
    if (g_skin.name != c.skin) loadSkin(c.skin);
    HudState& hs = g_hudState;
    const bool page=g_menuOpen && g_category>=0 && g_category<int(g_items.size()) &&
        std::strcmp(g_items[g_category].label,"Speedometer")==0;
    const bool demo=wb::dash::preview(page || g_edit.active,c.preview || g_edit.active,g_hudBlocked.load(),g_phoneUp.load(),g_speedMs.load());
    const double lightT=hudSeconds();
    if(hs.demo!=demo) {
        hs=HudState{};
        hs.demo=demo;
        // Never ease from simulated data back into real instrumentation.
        if(!demo) {
            hs.kmh=std::abs(g_speedMs.load())*3.6;
            hs.shownSpeed=int(std::lround(hs.kmh/(c.mph?1.609344:1.)));
        }
    }
    // Reading the game window's pixels can stutter the frame, so never while
    // the menu or the HUD editor is open (where the mouse is in use).
    g_sampleLight.store(c.autoDim && hudVisible() && !g_menuOpen && !g_edit.active && !g_phoneUp.load());
    const int ambient=g_sceneLight.load();
    const double targetDim=c.autoDim && ambient>=0 ? wb::dash::dim(ambient*.01,c.darkLevel) : 1.;
    const double delta=std::clamp(lightT-hs.lastDraw,0.,.1);
    hs.dim+=(targetDim-hs.dim)*(1-std::exp(-delta/.24));
    if(demo && !g_edit.active) {
        char line[90];
        std::snprintf(line,sizeof(line),"HUD PREVIEW   |   %s   |   %d%% opacity",
            !c.autoDim?"Manual":ambient<0?"Measuring / unavailable":"Auto",int(std::lround(c.opacity*hs.dim)));
        g_ui.text(line,.68f,.10f,.019f,0x65E4DAFF,1);
    }
    // Fade in and out (~0.2 s) instead of popping on and off.
    {
        const double t = hudSeconds();
        const double dt = hs.lastDraw > 0 && t > hs.lastDraw ? std::min(t - hs.lastDraw, 0.1) : 0.0;
        const double target = demo ? 1.0 : hudTarget();
        const double step = dt / 0.2;
        hs.fade = hs.fade < target ? std::min(target, hs.fade + step) : std::max(target, hs.fade - step);
        if (target <= 0.0 && hs.fade <= 0.0) { hs.lastDraw = t; return; }
        if (g_skin.layers.empty()) { hs.lastDraw = t; return; }
    }
    loadSkinTextures(24);
    // Revs, smoothed (~60 ms); stale after 0.5 s (no gearbox data: speed only).
    const uint64_t now = GetTickCount64();
    const bool fresh = now - g_revsAt.load() < 500;
    const double top = g_topRadS.load(), eng = g_engineRadS.load();
    const double frac = demo ? wb::dash::rev(lightT) : fresh && top > 1.0 ? std::clamp(eng / top, 0.0, 1.1) : 0.0;
    // Time-based smoothing, so it looks the same at any frame rate: the
    // needle follows the engine within ~70 ms; the speed number within
    // ~150 ms and only changes once it is clearly on the next value.
    {
        const double t = hudSeconds();
        const double dt = hs.lastDraw > 0 && t > hs.lastDraw ? std::min(t - hs.lastDraw, 0.1) : 0.0;
        hs.lastDraw = t;
        const double kNeedle = dt > 0 ? 1.0 - std::exp(-dt / 0.07) : 1.0;
        hs.rpmFrac += (frac - hs.rpmFrac) * kNeedle;
        const double kmhNow = demo ? 25.*demoGear(t)+45.*frac : g_speedMs.load() * 3.6;
        hs.kmh += (kmhNow - hs.kmh) * (dt > 0 ? 1.0 - std::exp(-dt / 0.15) : 1.0);
        const double shown = c.mph ? hs.kmh / 1.609344 : hs.kmh;
        if (std::fabs(shown - hs.shownSpeed) >= 0.75 || shown < 0.5) hs.shownSpeed = static_cast<int>(std::lround(std::max(0.0, shown)));
        // Portrait animation: a slow breath when idle that turns into a
        // bounce with the revs; a hop on each gear change; a shake after a
        // hit; a pulse while nitro is held; a blink every few seconds.
        hs.time = t;
        hs.bobPhase += dt * 2.0 * 3.14159265 * (0.45 + 2.6 * hs.rpmFrac * hs.rpmFrac);
        const float bobAmp = static_cast<float>(0.35 + 0.65 * std::min(1.0, hs.rpmFrac));
        hs.dy = static_cast<float>(std::sin(hs.bobPhase)) * bobAmp;
        const int gear = demo ? demoGear(t) : g_gearShown.load();
        if (hs.lastGear != -99 && gear != hs.lastGear) hs.hopAt = t;
        hs.lastGear = gear;
        const double k = (t - hs.hopAt) / 0.32;
        hs.hopDy = k >= 0 && k < 1 ? static_cast<float>(-std::sin(3.14159265 * k)) : 0.0f;
        const double sinceHit = (GetTickCount64() - g_impactAt.load()) / 1000.0;
        const double bump = sinceHit < 0.7 ? std::exp(-sinceHit / 0.18) : 0.0;
        hs.dx = static_cast<float>(bump * std::sin(t * 61.0));
        const double shakeY = bump * std::cos(t * 47.0);
        hs.nitroGlow += (hudValue("nitro") - hs.nitroGlow) * (dt > 0 ? 1.0 - std::exp(-dt / 0.12) : 1.0);
        hs.grow = static_cast<float>(1.0 + hs.nitroGlow * (0.7 + 0.3 * std::sin(t * 14.0)));
        if (hs.nextBlink <= 0) hs.nextBlink = t + 2.0;
        if (t >= hs.nextBlink) {
            hs.blinkUntil = t + 0.13;
            const double r = (std::rand() % 1000) / 1000.0;
            hs.nextBlink = t + (r < 0.15 ? 0.25 : 2.4 + 3.2 * r);   // now and then a double blink
        }
        hs.shakeY = static_cast<float>(shakeY);
    }
    // Nitro bar: from the car's physics (script thread, wb::NitroModel),
    // eased so a sudden "empty" slides down instead of jumping.
    {
        const double target = std::clamp(static_cast<double>(g_nitroLevel.load()), 0.0, 1.0);
        const double step = (hs.time - hs.nitroAt) > 0 ? std::min(hs.time - hs.nitroAt, 0.1) : 0.0;
        hs.nitroAt = hs.time;
        hs.nitro += (target - hs.nitro) * (step > 0 ? 1.0 - std::exp(-step / 0.12) : 1.0);
    }
    hs.rpm = demo ? 8000*hs.rpmFrac : fresh ? eng * 60.0 / (2.0 * 3.14159265358979) : 0.0;
    hs.redline = demo ? 8000. : fresh ? top * 60.0 / (2.0 * 3.14159265358979) : 0.0;
    if (!demo && g_cfg.hud.logRevs && now - hs.lastLog >= 1000) {
        hs.lastLog = now;
        log(fmt(L"HUD: %.0f km/h, engine %.1f rad/s (%.0f rpm), redline %.1f rad/s (%.0f rpm), %.0f%%, gear %d",
                g_speedMs.load() * 3.6, eng, hs.rpm, top, hs.redline, frac * 100.0, g_gearShown.load()));
    }
    // Canvas -> screen: Size is the canvas height in % of the screen; X/Y its centre.
    const auto dial = g_edit.active ? g_edit.p[0] : wb::layout::Place{c.x,c.y,c.size};
    const auto bounds=wb::layout::box(0,dial,(g_skin.width/g_skin.height)/windowAspect());
    const float sh=bounds.h,sw=bounds.w,ox=bounds.x,oy=bounds.y;
    const float kx = sw / g_skin.width, ky = sh / g_skin.height;
    const float alpha = static_cast<float>(hs.dim * c.opacity / 100.0 * hs.fade * hs.fade * (3.0 - 2.0 * hs.fade));
    for (const HudLayer& L : g_skin.layers) {
        if (!L.visible.empty() && hudValue(L.visible) <= 0.5) continue;
        if (L.kind == HudLayer::kText) {
            std::string text;
            const double v = L.value.empty() ? 0.0 : hudValue(L.value);
            if (!L.names.empty()) {
                const int i = std::clamp(static_cast<int>(std::lround(v)), 0, static_cast<int>(L.names.size()) - 1);
                text = L.names[i];
            } else {
                char buf[64]; std::snprintf(buf, sizeof(buf), L.format.c_str(), v * L.scale + L.offset); text = buf;
            }
            const bool alt = !L.altWhen.empty() && hudValue(L.altWhen) > 0.5;
            const std::wstring& fontDir = (alt && !L.altFont.empty()) ? L.altFont : L.font;
            if (!fontDir.empty()) {
                GlyphFont& gf = glyphFont(fontDir);
                if (gf.ok) {
                    // Size is the line height in canvas pixels; widths scale with the canvas x scale.
                    drawGlyphText(gf, text, ox + L.x * kx, oy + L.y * ky, L.size * ky, L.size * kx, L.align, alpha);
                    continue;
                }
            }
            uint32_t color = alt ? L.altColor : L.color;
            const uint32_t a = static_cast<uint32_t>((color & 0xFF) * alpha);
            color = (color & 0xFFFFFF00) | std::max<uint32_t>(a, 1);
            g_ui.text(text.c_str(), ox + L.x * kx, oy + L.y * ky, L.size * ky, color, L.align);
            continue;
        }
        int f = 0;
        if (L.kind == HudLayer::kFrames) {
            const double v = L.value.empty() ? 0.0 : hudValue(L.value);
            const int last = static_cast<int>(L.tex.size()) - 1;
            const double pos = std::clamp(v * L.scale + L.offset, 0.0, static_cast<double>(last));
            if (L.blend && L.names.empty() && last > 0) {
                // Between two frames: draw both, faded by how close each is,
                // so a needle glides instead of stepping.
                const int f0 = static_cast<int>(std::floor(pos)), f1 = std::min(f0 + 1, last);
                const float t = static_cast<float>(pos - f0);
                const float x = ox + L.x * kx, y = oy + L.y * ky, w = L.w * kx, h = L.h * ky;
                if (t < 0.02f || f1 == f0) { if (L.tex[f0] >= 0) g_hudApi.image(L.tex[f0], x, y, w, h, alpha); }
                else if (t > 0.98f) { if (L.tex[f1] >= 0) g_hudApi.image(L.tex[f1], x, y, w, h, alpha); }
                else {
                    if (L.tex[f0] >= 0) g_hudApi.image(L.tex[f0], x, y, w, h, alpha * (1.0f - t));
                    if (L.tex[f1] >= 0) g_hudApi.image(L.tex[f1], x, y, w, h, alpha * t);
                }
                continue;
            }
            f = static_cast<int>(std::lround(pos));
        }
        if (f < 0 || f >= static_cast<int>(L.tex.size()) || L.tex[f] < 0) continue;
        float a = alpha * L.opacity;
        if (L.portrait) a *= static_cast<float>(c.portraitOpacity / 100.0);
        if (a <= 0.01f) continue;
        float lx = L.x, ly = L.y, lw = L.w, lh = L.h;
        if (c.animatePortrait && (L.bob || L.hop || L.shake || L.pulse)) {
            const float g = 1.0f + (hs.grow - 1.0f) * L.pulse / 100.0f;
            lx -= lw * (g - 1) / 2; ly -= lh * (g - 1) / 2; lw *= g; lh *= g;
            lx += hs.dx * L.shake;
            ly += hs.dy * L.bob + hs.hopDy * L.hop + hs.shakeY * L.shake;
        }
        g_hudApi.image(L.tex[f], ox + lx * kx, oy + ly * ky, lw * kx, lh * ky, a);
    }
}

// ---------------------------------------------------------------------------
// Telemetry panel (rectangles only): pedal and force feedback bars with a
// steering bar, a g-meter, and a 5-second graph of throttle, brake, steering
// and speed. Sections can be turned off; the rest close up.
struct RadarCar { float x, y, turn; uint64_t id; float px, py; bool hadPrev; };
// Without the game's list of cars the radar would always show an empty road.
bool carListOffered() {
    static const bool has = GetProcAddress(GetModuleHandleW(L"ViceHook.dll"), "worldGetAll") != nullptr;
    return has;
}
std::mutex g_radarLock;
std::vector<RadarCar> g_radarCars;
double g_radarAt = 0, g_radarPeriod = 50;   // when the last sample came, and how often (ms, fine clock)
double hudSeconds();
struct TeleSample { float thr, brk, steer, speed; };
struct TeleState {
    TeleSample hist[150] = {};
    int head = 0, count = 0;
    uint64_t lastSample = 0;
} g_tele;

void drawTelemetry() {
    auto c = g_cfg.tele;
    if (g_cfg.gear.driftMode==3) {
        if (!c.enabled) c.graph=c.inputs=c.gmeter=c.tyres=false;
        c.enabled=c.drift=true;
    }
    if(g_edit.active) {
        c.enabled=true;
        for(int k=0;k<wb::layout::kTeleParts;k++) c.part[k]=g_edit.p[wb::layout::Inputs+k];   // every block where the editor has it
    }
    if (!g_ui.ok || !c.enabled || (!g_driving.load() && !g_edit.active)) return;
    if (!g_edit.active && g_cfg.hud.hideFirstPerson && g_firstPerson.load()) return;
    if (g_hudBlocked.load() || (g_phoneUp.load() && g_cfg.hud.phoneMode > 0.5)) return;
    const uint64_t now = GetTickCount64();
    const float thr = std::clamp(g_padThrottle.load(), 0.0f, 1.0f), brk = std::clamp(g_padBrake.load(), 0.0f, 1.0f);
    const float clu = std::clamp(g_clutchPct.load() / 100.0f, 0.0f, 1.0f), steer = g_steerNorm.load();
    const float ffb = std::clamp(g_ffbPull.load(), 0.0f, 1.0f);
    const float kmh = g_speedMs.load() * 3.6f;
    if (now - g_tele.lastSample >= 33) {     // 30 samples a second, 5 seconds
        g_tele.lastSample = now;
        g_tele.hist[g_tele.head] = {thr, brk, steer, kmh};
        g_tele.head = (g_tele.head + 1) % 150;
        g_tele.count = std::min(g_tele.count + 1, 150);
    }
    // Units: a block is 100 units high; u / ux convert to screen fractions.
    // Each block has its own place: moved apart in the HUD editor, or in the
    // strip (side by side from X / Y).
    const bool shownPart[wb::layout::kTeleParts] = {c.inputs, c.gmeter, c.drift, c.tyres, c.graph, c.radar && carListOffered()};
    float u = 0, ux = 0, x0 = 0, y0 = 0;
    auto place = [&](int k) {
        const wb::layout::Place pl = c.part[k].x >= 0 ? c.part[k]
            : wb::layout::stripPlace({c.x, c.y, c.size}, k, shownPart, std::max(0.5f, windowAspect()));
        u = static_cast<float>(pl.size / 100.0) / 100.0f; ux = u / windowAspect();
        x0 = static_cast<float>(pl.x / 100.0); y0 = static_cast<float>(pl.y / 100.0);
    };
    const float a = static_cast<float>(c.opacity / 100.0);
    auto col = [a](uint32_t rgba) { return (rgba & 0xFFFFFF00) | static_cast<uint32_t>((rgba & 0xFF) * a); };
    auto R = [&](float x, float y, float w, float h, uint32_t rgba) { g_ui.rect(x0 + x * ux, y0 + y * u, w * ux, h * u, col(rgba)); };
    auto T = [&](const char* t, float x, float y, float size) {   // centred text, in the menu theme's font
        themeText(t, x0 + x * ux, y0 + y * u, size * u, 1, 0, a);
    };
    const uint32_t track = 0x2A2E36FF;
    // Each block's background: the menu theme's panel, else a dark box.
    auto panel = [&](float w) {
        if (!themeImage(x0, y0, w * ux, 100 * u, a)) g_ui.rect(x0, y0, w * ux, 100 * u, col(0x0E1116C8));
    };
    if (c.inputs) {
        place(0);
        panel(100);
        struct Bar { const char* label; float v; uint32_t rgba; } bars[] = {
            {"C", clu, 0x3D8BFFFF}, {"B", brk, 0xFF3A4AFF}, {"T", thr, 0x2EE66BFF},
            {"F", ffb, g_ffbClip.load() ? 0xFF2E6BFF : 0xE8ECF2FF}};
        for (int i = 0; i < 4; ++i) {
            const float bx = 10 + i * 22.0f;
            R(bx, 10, 14, 60, track);
            const float h = 60 * bars[i].v;
            R(bx, 70 - h, 14, h, bars[i].rgba);
            T(bars[i].label, bx + 7, 71, 13);
        }
        // Steering: track, centre tick, position marker.
        R(8, 88, 84, 5, track);
        R(49.5f, 86, 1, 9, 0x8A90A0FF);
        const float sx = 50 + 41 * std::clamp(steer, -1.0f, 1.0f);
        R(std::min(50.0f, sx), 88, std::fabs(sx - 50), 5, themeAccent());
        R(sx - 1.2f, 85, 2.4f, 11, 0xFFFFFFFF);
    }
    if (c.gmeter) {
        place(1);
        panel(100);
        // Rings at 1 g and 2 g as dots, crosshair, then the dot.
        for (int ring = 1; ring <= 2; ++ring)
            for (int k = 0; k < 40; ++k) {
                const float t = k / 40.0f * 6.2831853f, r = 20.0f * ring;
                R(50 + r * std::cos(t) - 0.6f, 50 + r * std::sin(t) - 0.6f, 1.2f, 1.2f, 0x5A6070FF);
            }
        R(8, 49.6f, 84, 0.8f, 0x3A4050FF);
        R(49.6f, 8, 0.8f, 84, 0x3A4050FF);
        static float sgx = 0, sgy = 0;   // eased per frame so the dot glides
        static double gAt = 0;
        const double tNow = hudSeconds();
        const float gk = 1.0f - std::exp(-static_cast<float>(std::clamp(tNow - gAt, 0.0, 0.1)) / 0.06f);
        gAt = tNow;
        sgx += (std::clamp(g_gLat.load(), -2.2f, 2.2f) - sgx) * gk;
        sgy += (std::clamp(g_gLong.load(), -2.2f, 2.2f) - sgy) * gk;
        const float gx = sgx, gy = sgy;
        const float dx = 50 + gx * 20, dy = 50 - gy * 20;   // braking pushes the dot forward (up)
        R(dx - 4, dy - 4, 8, 8, themeAccent());
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.1fg", std::sqrt(gx * gx + gy * gy));
        T(buf, 50, 82, 14);
    }
    if (c.drift && c.driftStyle > 0.5) {
        // Drift analysis: readable at a glance. During a slide: the signed
        // angle, speed, time held and a short steering trace; after it, how
        // it went. Same slides as the points view.
        place(2);
        panel(100);
        char buf[64];
        const auto& run = g_sessionDrift.run;
        const auto& last = g_lastSlide;
        if (run.sliding || run.points > 0) {
            const float slip = g_sideslip.load();
            std::snprintf(buf, sizeof(buf), "%s %.0f", slip < 0 ? "L" : "R", std::fabs(slip));
            T(buf, 50, 6, 30);
            std::snprintf(buf, sizeof(buf), "%.0f KM/H   %.1f S", kmh, run.held);
            T(buf, 50, 40, 11);
            if (run.links) { std::snprintf(buf, sizeof(buf), "%d TRANSITION%s", run.links, run.links == 1 ? "" : "S"); T(buf, 50, 52, 9); }
            // Steering, the last 2 seconds (centre line, left to right = older to now).
            R(8, 80, 84, 0.6f, 0x3A4050FF);
            const int n = std::min(g_tele.count, 60);
            for (int i = 0; i < n; ++i) {
                const TeleSample& sm = g_tele.hist[(g_tele.head - n + i + 300) % 150];
                R(8 + 84.0f * i / 60.0f, 80 - 14 * std::clamp(sm.steer, -1.0f, 1.0f) - 0.9f, 84.0f / 60.0f + 0.3f, 1.8f, 0xE8ECF2FF);
            }
        } else if (last.at && now - last.at < 8000) {
            T(wb::drift::outcomeName(last.outcome), 50, 6, 12);
            std::snprintf(buf, sizeof(buf), "%.0f > %.0f KM/H", last.entry, last.exit); T(buf, 50, 24, 12);
            std::snprintf(buf, sizeof(buf), "HELD %.0f-%.0f  PEAK %.0f", last.lo, last.hi, last.peak); T(buf, 50, 42, 10);
            std::snprintf(buf, sizeof(buf), "%.1f S  %d TRANS", last.held, last.links); T(buf, 50, 58, 10);
            if (last.record) T("NEW RECORD", 50, 76, 11);
        } else {
            T("SLIDE", 50, 30, 14);
            T("-", 50, 52, 20);
        }
    } else if (c.drift) {
        // Drift meter: angle, the combo being built (or how the last one ended), best.
        place(2);
        panel(100);
        auto score = [](double v) {
            const long long n = std::llround(v);
            std::string digits = std::to_string(n), out;
            for (size_t i = 0; i < digits.size(); ++i) {
                if (i && (digits.size() - i) % 3 == 0) out += ',';
                out += digits[i];
            }
            return out;
        };
        char buf[48];
        const bool advanced=g_roadCar.load();
        const auto& stats=g_sessionDrift;
        const auto& run=stats.run.points>0 ? stats.run : stats.last;
        const bool coach=g_cfg.gear.driftMode==3;
        const char* title= !advanced ? "DRIFT" :
            coach && g_motion.risk>.45 ? "SPIN RISK" :
            coach && g_motion.recovery ? "UNWIND" :
            stats.run.points>0 && run.held<1 && run.onset ? (run.onset==1 ? "HANDBRAKE" : "CLUTCH KICK") :
            stats.run.points>0 && run.links>0 ? "LINKED" :
            coach ? "TRAINING" : g_cfg.gear.driftMode==2 ? "STREET" : g_cfg.gear.driftMode==0 ? "CUSTOM" : "ASSIST OFF";
        T(title, 50, 6, 12);
        const float angle = g_driftAngle.load(), combo = g_driftCombo.load();
        if (angle > 0.0f) std::snprintf(buf, sizeof(buf), "%.0f", angle);
        else std::snprintf(buf, sizeof(buf), "-");
        T(buf, 50, 20, 30);
        if (advanced && run.held>0 && (stats.run.points>0 || stats.endAge<3)) {
            if (g_tandemDistance>0) std::snprintf(buf,sizeof(buf),"PAIR %.1fm",g_tandemDistance);
            else std::snprintf(buf,sizeof(buf),"%.1fs  %d LINK%s",run.held,run.links,run.links==1 ? "" : "S");
            T(buf,50,50,10);
        } else if (advanced && g_carKg.load()>0 && !angle) {
            std::snprintf(buf,sizeof(buf),"%.0f KG",double(g_carKg.load()));
            T(buf,50,50,10);
        } else T("DEG", 50, 50, 10);
        // Angle bar: 0 to 60 degrees.
        R(10, 60, 80, 4, track);
        R(10, 60, 80 * std::clamp(angle / 60.0f, 0.0f, 1.0f), 4, angle >= 30.0f ? 0xFF4FA3FF : themeAccent());
        const uint64_t endAt = g_driftEndAt.load();
        if (combo > 0.0f) {
            std::snprintf(buf, sizeof(buf), "x%d %s", g_driftMult.load(), score(combo).c_str());
            T(buf, 50, 69, 14);
        } else if (endAt && now - endAt < 3000) {
            if (g_driftEnd.load() == 2) std::snprintf(buf, sizeof(buf), "LOST -%s", score(g_driftLast.load()).c_str());
            else std::snprintf(buf, sizeof(buf), "+%s", score(g_driftLast.load()).c_str());
            T(buf, 50, 69, 14);
        }
        if (advanced && stats.run.points>0) std::snprintf(buf,sizeof(buf),"PEAK %.0f DEG",run.peak);
        else std::snprintf(buf, sizeof(buf), "BEST %s", score(g_driftBest.load()).c_str());
        T(buf, 50, 86, 10);
    }
    if (c.tyres) {
        // Tyres (tyre data): each tyre filled by how much of its grip it uses,
        // green, then yellow from 70%, red at the limit; blue while it
        // locks, orange while it spins.
        place(3);
        panel(100);
        T("TYRES", 50, 4, 11);
        R(34, 18, 32, 66, 0x1C2028FF);                          // the car
        const bool live = g_tyreLive.load();
        const float tx[4] = {16, 70, 16, 70}, ty[4] = {18, 18, 54, 54};
        for (int w = 0; w < 4; ++w) {
            R(tx[w], ty[w], 14, 30, track);
            if (!live) continue;
            const float use = std::clamp(g_tyreUse[w].load(), 0.0f, 1.0f), slip = g_tyreSlip[w].load();
            uint32_t colour = use < 0.7f ? 0x2EE66BFF : (use < 0.95f ? 0xFFD23AFF : 0xFF3A4AFF);
            if (slip < -0.15f) colour = 0x3D8BFFFF;
            else if (slip > 0.15f) colour = 0xFF8A1AFF;
            const float h = std::max(2.0f, 30.0f * use);
            R(tx[w], ty[w] + 30 - h, 14, h, colour);
        }
        char buf[24];
        // Parked or between readings: the tyres just stay empty (no message).
        if (live) { std::snprintf(buf, sizeof(buf), "GRIP %.2f", g_tyreMu.load()); T(buf, 50, 88, 10); }
    }
    if (shownPart[5]) {
        // Car radar: rings at 5 and 10 m, your car in the middle, the others
        // as boxes (turned ones wider), orange on a side with a car alongside.
        place(5);
        panel(100);
        const float scale = 50.0f / 20.0f;   // 20 m to the edge
        std::vector<RadarCar> cars;
        float mix = 1.0f;
        {
            std::lock_guard<std::mutex> lock(g_radarLock);
            cars = g_radarCars;
            // Drawn every frame, between the last two samples, so cars glide.
            mix = static_cast<float>(std::clamp((hudSeconds() * 1000.0 - g_radarAt) / std::max(1.0, g_radarPeriod), 0.0, 1.0));
        }
        for (auto& rc : cars) if (rc.hadPrev) { rc.x = rc.px + (rc.x - rc.px) * mix; rc.y = rc.py + (rc.y - rc.py) * mix; }
        bool left = false, right = false;
        for (const auto& rc : cars)
            if (std::fabs(rc.y) < 5.0f && std::fabs(rc.x) < 4.5f && std::fabs(rc.x) > 0.8f) (rc.x < 0 ? left : right) = true;
        for (int k = 0; k < 8; ++k) {   // the warning glow, fading outward
            const uint32_t glow = 0xFF6A1A00 | static_cast<uint32_t>(150 - k * 18);
            if (left) R(50 - 6 - k * 5.5f, 50 - 22 + k * 1.5f, 5.5f, 44 - k * 3.0f, glow);
            if (right) R(50 + 6 + k * 5.5f, 50 - 22 + k * 1.5f, 5.5f, 44 - k * 3.0f, glow);
        }
        for (int ring = 1; ring <= 2; ++ring)
            for (int k = 0; k < 48; ++k) {
                const float t = k / 48.0f * 6.2831853f, r = 5.0f * ring * scale;
                R(50 + r * std::cos(t) - 0.5f, 50 + r * std::sin(t) - 0.5f, 1.0f, 1.0f, 0x5A6070FF);
            }
        R(4, 49.7f, 92, 0.6f, 0x3A4050FF);
        R(49.7f, 4, 0.6f, 92, 0x3A4050FF);
        for (const auto& rc : cars) {
            const float cx = 50 + rc.x * scale, cy = 50 - rc.y * scale;
            if (cx < 3 || cx > 97 || cy < 3 || cy > 97) continue;
            const bool side = std::fabs(std::fabs(rc.turn) - 90.0f) < 45.0f;
            const float w = (side ? 4.5f : 1.9f) * scale, h = (side ? 1.9f : 4.5f) * scale;
            R(cx - w / 2, cy - h / 2, w, h, 0xE8ECF2E0);
        }
        R(50 - 1.9f * scale / 2, 50 - 4.5f * scale / 2, 1.9f * scale, 4.5f * scale, themeAccent());   // you
    }
    if (c.graph && g_tele.count > 1) {
        const float W = 180;
        place(4);
        panel(W);
        R(6, 50, W - 12, 0.6f, 0x3A4050FF);
        const int n = g_tele.count;
        const float step = (W - 12) / 150.0f;
        for (int i = 0; i < n; ++i) {
            const TeleSample& sm = g_tele.hist[(g_tele.head - n + i + 300) % 150];
            const float x = 6 + (150 - n + i) * step;
            R(x, 92 - 84 * sm.thr, step + 0.3f, 1.8f, 0x2EE66BFF);
            R(x, 92 - 84 * sm.brk, step + 0.3f, 1.8f, 0xFF3A4AFF);
            R(x, 50 - 42 * std::clamp(sm.steer, -1.0f, 1.0f), step + 0.3f, 1.8f, 0xFFFFFFFF);
            R(x, 92 - 84 * std::clamp(sm.speed / 300.0f, 0.0f, 1.0f), step + 0.3f, 1.8f, themeAccent());
        }
    }
}

std::string itemValue(const Item& it, bool learning);
void drawGuide() {
    if (drawGuideStyled()) return;
    const int step = std::clamp(g_guideStep, 0, kGuideSteps - 1);
    const GuideStep& gs = kGuide[step];
    const GuidePreview preview(gs);
    const float w = 0.48f, x = 0.5f - w / 2, top = 0.22f, h = 0.40f;
    g_ui.rect(x, top, w, h, 0x0E1116F0);
    g_ui.rect(x, top, w, 0.045f, 0xD9502AFF);
    g_ui.text(gs.title, x + 0.014f, top + 0.010f, 0.024f, 0xFFFFFFFF, 0);
    char buf[64];
    if (g_pedalsOnly) std::snprintf(buf, sizeof(buf), "Calibration");
    else std::snprintf(buf, sizeof(buf), "Setup  %d / %d", step + 1, kGuideSteps);
    g_ui.text(buf, x + w - 0.014f, top + 0.013f, 0.017f, 0xFFE2D0FF, 2);
    float y = top + 0.065f;
    for (const char* line : preview.lines) {
        if (line && *line) g_ui.text(line, x + 0.018f, y, 0.019f, 0xE8ECF2FF, 0);
        y += 0.032f;
    }
    y += 0.008f;
    // The setting this step changes.
    const int idx = itemIndex(gs.item);
    if (idx >= 0) {
        g_ui.rect(x + 0.018f, y, w - 0.036f, 0.045f, 0x1F242DFF);
        g_ui.text(g_items[idx].label, x + 0.03f, y + 0.012f, 0.019f, 0xFFFFFFFF, 0);
        const std::string v = "<  " + itemValue(g_items[idx], false) + "  >";
        g_ui.text(v.c_str(), x + w - 0.03f, y + 0.011f, 0.021f, 0x1AEBE6FF, 2);
        y += 0.06f;
    }
    // Live readouts.
    if (gs.live == 1) {
        const float steer = preview.steer;
        const float bx = x + 0.03f, bw = w - 0.06f;
        g_ui.rect(bx, y + 0.012f, bw, 0.012f, 0x2A2E36FF);
        g_ui.rect(bx + bw / 2 - 0.001f, y + 0.006f, 0.002f, 0.024f, 0x8A90A0FF);
        const float mx = bx + bw / 2 + bw / 2 * steer;
        g_ui.rect(mx - 0.003f, y + 0.003f, 0.006f, 0.03f, 0x1AEBE6FF);
        std::snprintf(buf, sizeof(buf), "%+.0f deg", steer * g_cfg.wheelRotation / 2.0);
        g_ui.text(buf, x + w / 2, y + 0.038f, 0.017f, 0xC8CCD4FF, 1);
    } else if (gs.live == 2) {
        const uint32_t colors[3] = {0x2EE66BFF, 0xFF3A4AFF, 0x3D8BFFFF};
        for (int i = 0; i < 3; ++i) {
            const float by = y + i * 0.03f;
            g_ui.text(preview.labels[i], x + 0.03f, by, 0.017f, 0xE8ECF2FF, 0);
            g_ui.rect(x + 0.12f, by + 0.004f, w - 0.16f, 0.014f, 0x2A2E36FF);
            g_ui.rect(x + 0.12f, by + 0.004f, (w - 0.16f) * preview.bars[i], 0.014f, colors[i]);
        }
    } else if (gs.live == 3) {
        const std::string found = connectedExtras();
        const bool shifter = !found.empty();
        const std::string line = shifter ? "Found: " + found + "  (map it: menu > Shifter)"
                                         : std::string("No shifter connected (plug it in any time).");
        g_ui.text(line.c_str(), x + 0.03f, y, 0.017f, shifter ? 0x2EE66BFF : 0xC8CCD4FF, 0);
    }
    g_ui.text(preview.keys,
              x + w / 2, top + h - 0.035f, 0.016f, 0x9AA0AAFF, 1);
}

// What the selected item does, and its default.
std::string categorySummary(int header);
std::string menuHelpText() {
    std::string aboutText = g_items[g_menuSel].help ? g_items[g_menuSel].help : "";
    if (g_category < 0 && g_items[g_menuSel].kind == ItemKind::Header) {   // a page or folder: its state goes here
        const std::string sum = categorySummary(g_menuSel);
        if (!sum.empty()) aboutText += (aboutText.empty() ? "Now: " : "  Now: ") + sum + ".";
    }
    if (aboutText.empty() && g_items[g_menuSel].kind == ItemKind::Button)
        aboutText = "Enter, then press the wheel or shifter button or D-pad direction for this. Left or Del clears it. Each button has one job.";
    if (const int fn = bindIdOf(g_items[g_menuSel]); fn >= 0) {
        const BindSet& bs = g_cfg.binds;
        aboutText += "  Enter, then press a wheel or shifter button (a second one adds to the first), a key, or two controller buttons together. Left clears all.";
        if (bs.pad[fn] >= 0) aboutText += "  Controller: " + wb::bind::comboName(bs.pad[fn], padIsSony()) + ".";
        if (bs.key[fn] > 0 && wb::bind::gameKeyUse(static_cast<unsigned>(bs.key[fn])))
            aboutText += std::string("  Its key is also the game's ") + wb::bind::gameKeyUse(static_cast<unsigned>(bs.key[fn])) + ".";
    }
    if (g_category >= 0) {
        const Item& it = g_items[g_menuSel];
        double def;
        const bool named = it.value == &g_cfg.ffb.style || it.value == &g_cfg.leds.protocol || it.value == &g_cfg.shifterHbAxis ||
                           it.value == &g_cfg.shifterHbDevice || it.value == &g_cfg.hud.phoneMode ||
                           it.value == &g_cfg.gear.driftMode || it.value == &g_cfg.menuTheme || it.value == &g_cfg.tele.driftStyle;
        if (!named && (it.kind == ItemKind::Number || it.kind == ItemKind::Toggle) && itemDefault(it, def)) {
            char d[64];
            if (it.kind == ItemKind::Toggle) std::snprintf(d, sizeof(d), "Default: %s.", def > 0.5 ? "On" : "Off");
            else std::snprintf(d, sizeof(d), "Default: %.*f%s.", it.decimals, def, it.unit);
            aboutText += (aboutText.empty() ? "" : "  ") + std::string(d);
        }
    }
    return aboutText;
}

// A page's current state, shown beside it on the first menu page.
std::string categorySummary(int header) {
    if (isGroup(header)) return "";
    const Config& c = g_cfg;
    const std::string name = g_items[header].label;
    auto countSet = [&](int from) {
        int set = 0, all = 0;
        for (int i = from + 1; i < static_cast<int>(g_items.size()) && g_items[i].kind != ItemKind::Header &&
                               g_items[i].kind != ItemKind::Action; ++i)
            if (g_items[i].kind == ItemKind::Button) { ++all; set += *g_items[i].button >= 0; }
        char b[32]; std::snprintf(b, sizeof(b), "%d of %d set", set, all);
        return std::string(b);
    };
    char b[64];
    if (name == "Steering") { std::snprintf(b, sizeof(b), "%.2fx, %.0f deg", c.steering.gain, c.wheelRotation); return b; }
    if (name == "Force feedback") {
        if (!c.ffb.enabled) return "Off";
        std::snprintf(b, sizeof(b), "%.0f%%", c.ffb.strength); return b;
    }
    if (header == itemIndex(g_carHeader)) return "";

    if (name == "Gearbox & clutch") return manualForModel(c.gear.manual) ? "Manual" : "Automatic";
    if (name == "Stalls & hill starts") {
        if (!manualForModel(c.gear.manual)) return "Manual only";
        if (!c.gear.stall && !c.gear.hillRoll) return "Off";
        return c.gear.stall ? (c.gear.hillRoll ? "Stall + roll back" : "Stall") : "Roll back";
    }
    if (name == "Speedometer") {
        if (!c.hud.enabled) return "Off";
        return g_skinNames.empty() ? "On" : narrow(g_skinNames[std::clamp(static_cast<int>(c.hud.skinIndex), 0,
                                                    static_cast<int>(g_skinNames.size()) - 1)].c_str());
    }
    if (name == "RPM LEDs") return c.leds.enabled ? "On" : "Off";
    if (name == "Assists") {
        static const char* modes[]={"Custom","Off","Street","Training"};
        return std::string("Steering assist: ") + modes[std::clamp(int(c.gear.driftMode),0,3)];
    }
    if (name == "Telemetry") return c.tele.enabled ? "On" : (c.gear.driftMode==3 ? "Coach" : "Off");
    if (name == "Camera") return !c.cam.enabled ? "Game only" : (c.cam.headTracking ? "+ cockpit, head tracking" : "+ cockpit");
    if (name == "Gear buttons" || name == "Car buttons" || name == "Camera buttons" || name == "Controller buttons") return countSet(header);
    if (name == "Handbrake") return c.shifterHbAnalog ? "Analog" : "On / off";
    return "";
}


// ---------------------------------------------------------------------------
// The styled menu: artwork from mods\WheelBridge\menu (tools/make-menu.py)
// and the Fredoka glyph fonts. Without the artwork the plain menu is drawn.
struct MenuArt {
    bool tried = false, ok = false;
    int theme = -1;                    // the theme these textures are for
    bool title = true, pageUpper = false;
    uint32_t track = 0xFFFFFF26, fill = 0xFF3D8BFF, fillDim = 0xC2408AE0;
    GlyphFont* text = nullptr; GlyphFont* value = nullptr; GlyphFont* accent = nullptr;
    GlyphFont* dim = nullptr; GlyphFont* heading = nullptr;
    int header = -1, body = -1, bottom = -1, helptop = -1, select = -1, divider = -1;
    int swOn = -1, swOff = -1, knob = -1, changed = -1, chevron = -1, toast = -1;
    std::map<std::string, int> icons;
};
MenuArt g_art;
double g_menuOpenedAt = 0;   // when the menu opened (0: closed), for the open animation
std::wstring menuArtDir() { return g_dir + L"WheelBridge\\menu\\"; }

MenuArt& menuArt() {
    const int theme = static_cast<int>(g_cfg.menuTheme);
    if (g_art.theme != theme) { g_art = MenuArt{}; g_art.theme = theme; }   // theme changed: load its set
    if (g_art.tried || !g_hudApi.ok) return g_art;
    g_art.tried = true;
    const std::wstring d = menuArtDir() + (theme == 1 ? L"neon\\" : L"racing\\");
    const std::wstring ini = d + L"theme.ini";
    auto font = [&](const wchar_t* key, const wchar_t* def) {
        return &glyphFont(skinsDir() + L"fonts\\" + skinString(ini, L"Theme", key, def) + L"\\");
    };
    auto color = [&](const wchar_t* key, uint32_t def) {
        const std::wstring v = skinString(ini, L"Theme", key, L"");
        return v.empty() ? def : static_cast<uint32_t>(std::wcstoul(v.c_str(), nullptr, 16));
    };
    g_art.text = font(L"Text", L"fredoka-white");
    g_art.value = font(L"Value", L"fredoka-cyan");
    g_art.accent = font(L"Accent", L"fredoka-pink");
    g_art.dim = font(L"Dim", L"fredoka-cyan");
    g_art.heading = font(L"Heading", L"fredoka-pink");
    g_art.title = skinNumber(ini, L"Theme", L"Title", 1) > 0.5;
    g_art.pageUpper = skinNumber(ini, L"Theme", L"PageUpper", 0) > 0.5;
    g_art.track = color(L"Track", g_art.track);
    g_art.fill = color(L"Fill", g_art.fill);
    g_art.fillDim = color(L"FillDim", g_art.fillDim);
    auto tex = [&](const wchar_t* name) {
        const std::wstring p = d + name;
        return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES ? g_hudApi.create(utf8(p).c_str()) : -1;
    };
    g_art.header = tex(L"header.png"); g_art.body = tex(L"body.png"); g_art.bottom = tex(L"bottom.png");
    g_art.helptop = tex(L"helptop.png"); g_art.select = tex(L"select.png"); g_art.divider = tex(L"divider.png");
    g_art.swOn = tex(L"switch_on.png"); g_art.swOff = tex(L"switch_off.png"); g_art.knob = tex(L"knob.png");
    g_art.changed = tex(L"changed.png"); g_art.chevron = tex(L"chevron.png"); g_art.toast = tex(L"toast.png");
    for (const char* n : {"steering", "force", "preset", "shifter", "gearbox", "speedo", "leds", "tele", "buttons", "carfn", "test", "save",
                          "drift", "assist", "cabin", "camera", "menu", "sim", "hill"}) {
        const std::wstring w = L"icon_" + std::wstring(n, n + std::strlen(n)) + L".png";
        g_art.icons[n] = tex(w.c_str());
    }
    g_art.ok = g_art.header >= 0 && g_art.body >= 0 && g_art.bottom >= 0 && g_art.select >= 0 &&
               g_art.text->ok && g_art.value->ok && g_art.accent->ok && g_art.dim->ok && g_art.heading->ok;
    log(g_art.ok ? L"Menu: theme loaded from " + d + L"."
                 : L"Menu: artwork or fonts missing in " + d + L"; plain menu.");
    return g_art;
}

void themePanel(float x, float y, float w, float h, float alpha) {
    MenuArt& art = menuArt();
    if (art.ok && art.body >= 0) { g_hudApi.image(art.body, x, y, w, h, alpha); g_ui.rect(x, y, 0.003f, h, art.fill); }
    else g_ui.rect(x, y, w, h, 0x0E1116E6);
}
void themeText(const std::string& s, float x, float y, float size, int align, int kind, float alpha) {
    MenuArt& art = menuArt();
    if (art.ok) {
        GlyphFont* f = kind == 1 ? art.dim : kind == 2 ? art.accent : kind == 3 ? art.value : art.text;
        drawGlyphText(*f, s, x, y, size, size / windowAspect(), align, alpha);
    } else {
        const uint32_t col = kind == 1 ? 0xB8C0D0FF : kind == 2 ? 0xFF9060FF : kind == 3 ? 0x1AEBE6FF : 0xFFFFFFFF;
        g_ui.text(s.c_str(), x, y, size, (col & 0xFFFFFF00) | static_cast<uint32_t>(255 * alpha), align);
    }
}
bool themeImage(float x, float y, float w, float h, float alpha) {
    MenuArt& art = menuArt();
    if (!art.ok || art.body < 0) return false;
    g_hudApi.image(art.body, x, y, w, h, alpha);
    return true;
}
uint32_t themeAccent() { MenuArt& art = menuArt(); return art.ok ? art.fill : 0x1AEBE6FF; }
uint32_t themeTrack() { MenuArt& art = menuArt(); return art.ok ? art.track : 0x2A2E36FF; }
uint32_t themeDimFill() { MenuArt& art = menuArt(); return art.ok ? art.fillDim : 0x1C5C5CFF; }

float glyphWidth(GlyphFont& f, const std::string& text, float sizeX) {
    float total = 0;
    for (unsigned char ch : text) { auto w = f.width.find(ch); total += (w != f.width.end() ? w->second : 0.3f) * sizeX; }
    return total;
}

const char* pageIcon(const char* label) {
    const std::string l = label;
    for (const auto& gr : kGroups) if (l == gr.name) return gr.icon;
    if (l == "Steering") return "steering";
    if (l == "Force feedback") return "force";
    if (label == g_carHeader) return "preset";
    if (l == "Handbrake" || l == "Gear buttons") return "shifter";
    if (l == "Car buttons") return "carfn";
    if (l == "Camera buttons") return "camera";
    if (l == "Controller buttons") return "buttons";
    if (l == "Assists") return "assist";
    if (l == "Gearbox & clutch") return "gearbox";
    if (l == "Stalls & hill starts") return "hill";
    if (l == "Speedometer") return "speedo";
    if (l == "RPM LEDs") return "leds";
    if (l == "Telemetry") return "tele";
    if (l == "Button mapping") return "buttons";
    if (l == "Car functions") return "carfn";
    if (l == "Button test") return "test";
    if (l == "Steering and assists") return "drift";
    if (l == "Driving assists") return "assist";
    if (l == "Cabin") return "cabin";
    if (l == "Camera") return "camera";
    if (l == "Menu") return "menu";
    if (l == "Simulation") return "sim";
    return nullptr;
}

// Numbers with a name for each value (no slider for those).
bool namedNumber(const Item& it) {
    return it.value == &g_cfg.tele.driftStyle || it.value == &g_transmission || it.value == &g_cfg.ffb.style || it.value == &g_cfg.leds.protocol || it.value == &g_cfg.shifterHbAxis ||
           it.value == &g_cfg.shifterHbDevice || it.value == &g_cfg.hud.phoneMode ||
           it.value == &g_cfg.hud.skinIndex || it.value == &g_cfg.feelPreset || it.value == &g_buttonSlot ||
           it.value == &g_cfg.gear.driftMode || it.value == &g_cfg.menuTheme || it.value == &g_cfg.tele.driftStyle;
}

void drawToastStyled(MenuArt& art, float a) {
    if (g_toast.empty() || GetTickCount64() - g_toastAt >= 2500) return;
    const double age = (GetTickCount64() - g_toastAt) / 1000.0;
    const float fade = static_cast<float>(std::min(1.0, std::min(age / 0.15, (2.5 - age) / 0.3)));
    const float w = 0.30f, h = w * a * 80.0f / 900.0f, y = 0.035f - (1.0f - fade) * 0.02f;
    g_hudApi.image(art.toast, 0.5f - w / 2, y, w, h, 0.97f * fade);
    const float size = h * 0.5f;
    drawGlyphText(*art.text, g_toast, 0.5f, y + (h - size) / 2, size, size / a, 1, fade);
}


// ---- Themed small pieces: the status line, the gear badge and the guide ----

bool drawStatusStyled(const std::string& line, bool bad) {
    MenuArt& art = menuArt();
    if (!art.ok || art.toast < 0) return false;
    const float a = windowAspect();
    const float w = 0.34f, h = w * a * 80.0f / 900.0f, y = 0.03f;
    g_hudApi.image(art.toast, 0.5f - w / 2, y, w, h, 0.97f);
    const float size = h * 0.42f;
    drawGlyphText(bad ? *art.accent : *art.text, line, 0.5f, y + (h - size) / 2, size, size / a, 1, 1.0f);
    return true;
}

bool drawGearStyled(const char* text, bool alert, bool clutch) {
    MenuArt& art = menuArt();
    if (!art.ok) return false;
    const float a = windowAspect();
    const float w = 0.082f, h = 0.06f, x = 0.975f - w, y = 0.855f;
    g_hudApi.image(art.body, x, y, w, h, 0.95f);
    g_ui.rect(x, y, 0.004f, h, art.fill);                     // accent edge
    if (alert) g_ui.rect(x + 0.004f, y, w - 0.004f, h, (art.fill & 0xFFFFFF00) | 0x55);
    const float size = h * 0.62f;
    drawGlyphText((clutch && !alert) ? *art.accent : *art.text, text, x + w / 2 + 0.002f, y + (h - size) / 2, size, size / a, 1, 1.0f);
    return true;
}

bool drawGuideStyled() {
    MenuArt& art = menuArt();
    if (!art.ok) return false;
    const float a = windowAspect();
    const int step = std::clamp(g_guideStep, 0, kGuideSteps - 1);
    const GuideStep& gs = kGuide[step];
    const GuidePreview preview(gs);
    auto text = [&](GlyphFont* f, const std::string& t, float tx, float ty, float size, int align, float op = 1.0f) {
        drawGlyphText(*f, t, tx, ty, size, size / a, align, op);
    };
    const float w = 0.48f, x = 0.5f - w / 2, top = 0.20f;
    const float hh = w * a * 104.0f / 800.0f;
    const float bodyH = 0.36f, botH = w * a * 40.0f / 800.0f;
    g_hudApi.image(art.body, x, top + hh - 0.002f, w, bodyH + 0.004f, 1.0f);
    g_hudApi.image(art.bottom, x, top + hh + bodyH, w, botH, 1.0f);
    g_hudApi.image(art.header, x, top, w, hh, 1.0f);
    char buf[64];
    if (g_pedalsOnly) std::snprintf(buf, sizeof(buf), "Calibration");
    else std::snprintf(buf, sizeof(buf), "Setup  %d / %d", step + 1, kGuideSteps);
    if (art.title) {
        text(art.text, gs.title, x + 0.022f, top + 0.018f, 0.030f, 0);
        text(art.text, buf, x + w - 0.022f, top + 0.022f, 0.018f, 2, 0.85f);
    } else {
        std::string t = gs.title;
        if (art.pageUpper) for (auto& ch : t) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        text(art.heading, t, x + 0.024f, top + hh * 0.56f, hh * 0.21f, 0);
        text(art.dim, buf, x + w - 0.022f, top + hh * 0.58f, 0.018f, 2, 0.85f);
    }
    float y = top + hh + 0.018f;
    for (const char* line : preview.lines) {
        if (line && *line) text(art.text, line, x + 0.026f, y, 0.0205f, 0, 0.9f);
        y += 0.033f;
    }
    y += 0.008f;
    const float row = 0.044f;
    const int idx = itemIndex(gs.item);
    if (idx >= 0) {
        g_hudApi.image(art.select, x + 0.010f, y, w - 0.020f, row, 1.0f);
        const float ty = y + (row - 0.022f) / 2;
        text(art.text, g_items[idx].label, x + 0.032f, ty, 0.022f, 0);
        text(art.value, "<  " + itemValue(g_items[idx], false) + "  >", x + w - 0.032f, ty, 0.022f, 2);
        y += row + 0.016f;
    }
    if (gs.live == 1) {
        const float steer = preview.steer;
        const float bx = x + 0.03f, bw = w - 0.06f;
        g_ui.rect(bx, y + 0.012f, bw, 0.008f, art.track);
        g_ui.rect(bx + bw / 2 - 0.001f, y + 0.006f, 0.002f, 0.020f, 0x8A90A0FF);
        const float mx = bx + bw / 2 + bw / 2 * steer;
        if (art.knob >= 0) { const float ks = 0.03f; g_hudApi.image(art.knob, mx - ks / a / 2, y + 0.016f - ks / 2, ks / a, ks, 1.0f); }
        std::snprintf(buf, sizeof(buf), "%+.0f deg", steer * g_cfg.wheelRotation / 2.0);
        text(art.dim, buf, x + w / 2, y + 0.034f, 0.018f, 1);
    } else if (gs.live == 2) {
        for (int i = 0; i < 3; ++i) {
            const float by = y + i * 0.032f;
            text(art.text, preview.labels[i], x + 0.03f, by, 0.019f, 0, 0.9f);
            g_ui.rect(x + 0.13f, by + 0.007f, w - 0.17f, 0.010f, art.track);
            g_ui.rect(x + 0.13f, by + 0.007f, (w - 0.17f) * preview.bars[i], 0.010f, art.fill);
        }
    } else if (gs.live == 3) {
        const std::string found = connectedExtras();
        const bool shifter = !found.empty();
        const std::string line = shifter ? "Found: " + found + "  (map it: menu > Shifter)"
                                         : std::string("No shifter connected (plug it in any time).");
        text(shifter ? art.value : art.dim, line, x + 0.03f, y, 0.019f, 0);
    }
    text(art.dim, preview.keys,
         x + w / 2, top + hh + bodyH - 0.030f, 0.0165f, 1, 0.9f);
    return true;
}

struct MouseRow {int index;wb::layout::Rect box;bool styled;};
std::vector<MouseRow> g_mouseRows;
void drawMenuStyled(MenuArt& art) {
    const float a = windowAspect();
    const double t = hudSeconds();
    // Opening: a short fade and slide in from the right.
    if (g_menuOpenedAt <= 0) g_menuOpenedAt = t;
    const float open = static_cast<float>(std::min(1.0, (t - g_menuOpenedAt) / 0.16));
    const float ease = 1.0f - (1.0f - open) * (1.0f - open);
    const float alpha = ease;

    const float w = 0.40f, x = 0.58f + (1.0f - ease) * 0.03f, top = 0.07f;
    const float row = 0.036f, label = 0.022f, small = 0.0175f;
    auto px = [&](float size) { return size / a; };   // glyph advance scale for a line height
    auto text = [&](GlyphFont* f, const std::string& s, float tx, float ty, float size, int align, float op = 1.0f) {
        drawGlyphText(*f, s, tx, ty, size, px(size), align, op * alpha);
    };

    const std::vector<int> rows = visibleItems();
    constexpr int kMaxRows = 14;
    static int scroll = 0, scrollPage = -2;
    if (scrollPage != g_category * 64 + g_group) { scrollPage = g_category * 64 + g_group; scroll = 0; }
    const int n = static_cast<int>(rows.size());
    int selPos = 0;
    for (int k = 0; k < n; ++k) if (rows[k] == g_menuSel) selPos = k;
    if (n <= kMaxRows) scroll = 0;
    else {
        if (selPos - 1 < scroll) scroll = std::max(0, selPos - 1);
        if (selPos + 1 >= scroll + kMaxRows) scroll = std::min(n - kMaxRows, selPos + 2 - kMaxRows);
        scroll = std::clamp(scroll, 0, n - kMaxRows);
    }
    const int shown = std::min(n, kMaxRows);
    int firstAction = -1;
    if (g_category < 0)
        for (int k = 0; k < n; ++k) if (g_items[rows[k]].kind == ItemKind::Action) { firstAction = k; break; }
    const float gap = firstAction > 0 ? row * 0.45f : 0.0f;

    // Panel: header band, body, rounded bottom.
    const float hh = w * a * 104.0f / 800.0f;
    const float listTop = top + hh + 0.012f;
    const float listH = row * shown + gap;
    const float footH = 0.060f;
    const float bodyH = listH + 0.012f + footH;
    const float botH = w * a * 40.0f / 800.0f;
    g_hudApi.image(art.body, x, top + hh - 0.002f, w, bodyH + 0.004f, alpha);
    g_hudApi.image(art.bottom, x, top + hh + bodyH, w, botH, alpha);
    g_hudApi.image(art.header, x, top, w, hh, alpha);

    // Header: title, page name, position.
    auto upper = [](std::string v) { for (auto& ch : v) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch))); return v; };
    std::string page = g_category >= 0 ? g_items[g_category].label : g_group >= 0 ? g_items[g_group].label : "Settings";
    if (art.title) {
        text(art.text, "WHEEL BRIDGE", x + 0.022f, top + 0.014f, 0.030f, 0);
        text(art.text, page, x + 0.023f, top + 0.050f, 0.024f, 0, 0.88f);
    } else {
        // The header image carries the logo: the page name goes under it.
        if (art.pageUpper) page = upper(page);
        text(art.heading, page, x + 0.024f, top + hh * 0.56f, hh * 0.21f, 0);
    }
    {
        int selectable = 0, at = 0;
        for (int k = 0; k < n; ++k)
            if (g_items[rows[k]].kind != ItemKind::Sub) { ++selectable; if (rows[k] == g_menuSel) at = selectable; }
        char pos[24];
        if (g_category >= 0 && selectable > 1) std::snprintf(pos, sizeof(pos), "%d / %d", at, selectable);
        else std::snprintf(pos, sizeof(pos), "v0.9.2");
        text(art.title ? art.text : art.dim, pos, x + w - 0.022f, art.title ? top + 0.020f : top + hh * 0.58f, 0.018f, 2, 0.85f);
    }

    // Selection: slides to the selected row.
    static float selY = -1.0f;
    static double lastT = 0;
    float targetY = listTop;
    {
        float yy = listTop;
        for (int k = scroll; k < scroll + shown; ++k) {
            if (k == firstAction) yy += gap;
            if (rows[k] == g_menuSel) targetY = yy;
            yy += row;
        }
    }
    const double dt = lastT > 0 ? std::min(0.1, t - lastT) : 1.0;
    lastT = t;
    // Straight to the row: the menu is drawn at the script's rate (20-30 a
    // second), too slow for a slide to look smooth; a slide also lagged
    // behind a list that had already scrolled.
    (void)dt; (void)open;
    selY = targetY;
    g_hudApi.image(art.select, x + 0.006f, selY, w - 0.012f, row, alpha);

    const float right = x + w - 0.024f;
    float y = listTop;
    for (int k = scroll; k < scroll + shown; ++k) {
        const int i = rows[k];
        const Item& it = g_items[i];
        if (k == firstAction) {
            if (art.divider >= 0) g_hudApi.image(art.divider, x + 0.022f, y + gap * 0.35f, w - 0.044f, 0.004f, 0.6f * alpha);
            y += gap;
        }
        g_mouseRows.push_back({i,{x,y,w,row},true});
        const bool sel = i == g_menuSel;
        const float ty = y + (row - label) / 2 + 0.001f;
        if (it.kind == ItemKind::Sub) {
            text(art.heading, art.pageUpper ? upper(it.label) : std::string(it.label), x + 0.024f, y + row - small - 0.008f,
                 art.pageUpper ? small * 0.85f : small, 0);
            if (art.divider >= 0) g_hudApi.image(art.divider, x + 0.024f, y + row - 0.006f, w - 0.048f, 0.004f, 0.8f * alpha);
            y += row;
            continue;
        }
        if (it.kind == ItemKind::Header) {
            const char* ic = pageIcon(it.label);
            const float is = row * 0.62f;
            if (ic && art.icons[ic] >= 0) g_hudApi.image(art.icons[ic], x + 0.024f, y + (row - is) / 2, is / a, is, (sel ? 1.0f : 0.8f) * alpha);
            text(art.text, it.label, x + 0.024f + is / a + 0.012f, ty, label, 0);
            const std::string sum = std::string();
            if (!sum.empty()) text(art.dim, sum, right - 0.018f, y + (row - small) / 2 + 0.001f, small, 2, sel ? 1.0f : 0.75f);
            if (art.chevron >= 0) { const float cs = row * 0.5f; g_hudApi.image(art.chevron, right - cs / a + 0.004f, y + (row - cs) / 2, cs / a, cs, alpha); }
            y += row;
            continue;
        }
        if (it.kind == ItemKind::Action) {
            const bool save = it.action == kActSave || it.action == kActSaveClose;
            const float is = row * 0.5f;
            if (save && art.icons["save"] >= 0) g_hudApi.image(art.icons["save"], x + 0.026f, y + (row - is) / 2, is / a, is, 0.9f * alpha);
            text(art.text, it.label, x + 0.024f + row * 0.62f / a + 0.012f, y + (row - small * 1.1f) / 2, small * 1.1f, 0, sel ? 1.0f : 0.7f);
            y += row;
            continue;
        }
        if (it.kind == ItemKind::Info) {
            text(art.value, itemValue(it, false), x + w / 2, ty, label, 1);
            y += row;
            continue;
        }
        text(art.text, it.label, x + 0.026f, ty, label, 0, sel ? 1.0f : 0.92f);
        const bool changed = itemChanged(it);
        float valueLeft = right;
        if (it.kind == ItemKind::Toggle && art.swOn >= 0) {
            const float sh = row * 0.62f, sw = sh * 2.0f / a;
            g_hudApi.image(*it.flag ? art.swOn : art.swOff, right - sw, y + (row - sh) / 2, sw, sh, alpha);
            valueLeft = right - sw;
        } else if (it.kind == ItemKind::Number && !namedNumber(it) && it.hi > it.lo) {
            // Value on the right, a slider to its left.
            const std::string v = itemValue(it, false);
            text(sel ? art.text : art.value, v, right, ty, label * 0.95f, 2);
            const float trackR = right - 0.075f, trackL = trackR - 0.10f, th = 0.005f, cy = y + row / 2;
            const float frac = static_cast<float>(std::clamp((*it.value * it.scale - it.lo) / (it.hi - it.lo), 0.0, 1.0));
            g_ui.rect(trackL, cy - th / 2, trackR - trackL, th, art.track);
            g_ui.rect(trackL, cy - th / 2, (trackR - trackL) * frac, th, sel ? art.fill : art.fillDim);
            if (art.knob >= 0) { const float ks = row * 0.62f; g_hudApi.image(art.knob, trackL + (trackR - trackL) * frac - ks / a / 2, cy - ks / 2, ks / a, ks, alpha); }
            valueLeft = trackL - 0.004f;
        } else {
            // Named values and buttons: text; Left / Right arrows when selected.
            const bool learning = i == g_learning;
            std::string v = itemValue(it, learning);
            if (learning) {
                const bool blink = std::fmod(t, 0.8) < 0.5;
                text(art.accent, v, right, ty, label * 0.95f, 2, blink ? 1.0f : 0.45f);
            } else {
                if (sel && it.kind == ItemKind::Number) v = "<  " + v + "  >";
                text(sel ? art.text : art.value, v, right, ty, label * 0.95f, 2);
            }
            valueLeft = right - glyphWidth(*art.value, v, px(label * 0.95f));
        }
        if (changed && art.changed >= 0) {
            const float ds = row * 0.42f;
            g_hudApi.image(art.changed, valueLeft - ds / a - 0.006f, y + (row - ds) / 2, ds / a, ds, alpha);
        }
        y += row;
    }
    if (scroll > 0) text(art.dim, "more above", x + w / 2, listTop - 0.012f, 0.013f, 1, 0.7f);
    if (scroll + shown < n) text(art.dim, "more below", x + w / 2, y - 0.002f, 0.013f, 1, 0.7f);

    // Footer: live readout and keys.
    const float fy = top + hh + bodyH - footH + 0.004f;
    if (art.divider >= 0) g_hudApi.image(art.divider, x + 0.022f, fy - 0.006f, w - 0.044f, 0.004f, 0.5f * alpha);
    std::string keys;
    if (g_keyLearning) keys = "Press the new menu key now   (Esc cancels)";
    else if (g_learning >= 0) keys = bindIdOf(g_items[g_learning]) >= 0 ? "Press a button, a key, or 2 pad buttons together   (Esc cancels)" : "Press a wheel or shifter button   (Esc cancels)";
    else if (g_category < 0) keys = "Up/Down move    Enter open    " + keyName(g_menuKey) + " or Esc save & close";
    else keys = "Left/Right change    Enter set    Del default    Bksp back";
    text((g_keyLearning || g_learning >= 0) ? art.accent : art.text, keys, x + 0.024f, fy + 0.028f, 0.016f, 0,
         (g_keyLearning || g_learning >= 0) ? 1.0f : 0.6f);

    // Help: what the selected item does, in a box under the panel.
    const std::string about = menuHelpText();
    if (!about.empty() && art.helptop >= 0) {
        const float hs = 0.0175f, lineH = 0.025f, maxW = w - 0.05f;
        std::vector<std::string> lines;
        std::string line, word;
        for (char ch : about + " ") {
            if (ch != ' ') { word += ch; continue; }
            const std::string tryLine = line.empty() ? word : line + " " + word;
            if (!line.empty() && glyphWidth(*art.text, tryLine, px(hs)) > maxW) { lines.push_back(line); line = word; }
            else line = tryLine;
            word.clear();
        }
        if (!line.empty()) lines.push_back(line);
        const float by = top + hh + bodyH + botH + 0.008f;
        const float capH = w * a * 40.0f / 800.0f;
        const float inner = lineH * lines.size();
        g_hudApi.image(art.helptop, x, by, w, capH, alpha);
        if (inner + 0.012f > capH) g_hudApi.image(art.body, x, by + capH - 0.002f, w, inner + 0.012f - capH + 0.004f, alpha);
        g_hudApi.image(art.bottom, x, by + std::max(capH, inner + 0.012f), w, capH, alpha);
        for (size_t k = 0; k < lines.size(); ++k)
            text(art.text, lines[k], x + 0.025f, by + 0.016f + lineH * k, hs, 0, 0.85f);
    }
}

// Script thread: the gamepad's menu keys, as if typed. Circle / B on the
// menu's first page closes it (like Esc); deeper, it goes back a page.
void processPadKeys() {
    std::vector<std::pair<int, bool>> keys;
    {
        std::lock_guard<std::mutex> lock(g_padKeyLock);
        keys.swap(g_padKeys);
    }
    using namespace wb::padmenu;
    for (const auto& [k, repeat] : keys) {
        DWORD vk = 0;
        switch (k) {
            case kUp: vk = VK_UP; break;
            case kDown: vk = VK_DOWN; break;
            case kLeft: vk = VK_LEFT; break;
            case kRight: vk = VK_RIGHT; break;
            case kConfirm: vk = VK_RETURN; break;
            case kBack: vk = (g_menuOpen && g_category < 0 && g_group < 0 && g_learning < 0 && g_guideStep < 0) ? VK_ESCAPE : VK_BACK; break;
            case kToggle: vk = g_menuKey ? g_menuKey : VK_OEM_5; break;
            default: break;
        }
        if (vk) onKey(vk, 0, 0, FALSE, FALSE, repeat ? TRUE : FALSE, FALSE);
    }
}

void drawMenu() {
    processPadKeys();
    handbrakeDetectTick();
    g_menuOpenNow.store(g_menuOpen);
    g_menuUiNow.store(g_menuOpen || g_guideStep >= 0);
    if (const int pn = g_pauseNotice.exchange(0); pn && g_cfg.switchMessages)
        toast(pn == 1 ? "Controller in use - wheel paused" : "Wheel back in use");
    roadCaptureStatus();
    const int files=reportState.load();
    if (files && files!=-1) {
        reportState.store(0);
        toast(files<0 ? "Could not create report ZIP" :
              files==3 ? "ZIP saved in mods - review before sharing" :
                         "Partial ZIP in mods - review before sharing");
    }
    if (g_noSdlNotice.exchange(false))
        cabinNotice(sdlToast(g_runtime));
    if (const int ip = g_inputProblem.exchange(0))
        toast(ip == 1 ? "No throttle response detected - see WheelBridge.log" : "No braking response detected - see WheelBridge.log");
    tuneTick();
    g_calibrating.store(g_menuOpen && (onPedalPage() || g_clutchOnly));
    if (!g_menuOpen) g_padLearnWanted.store(false);
    if (g_menuOpen) { learnButton(); updatePedals(); }
    else if (g_learn.phase != wb::PedalLearn::Off) finishPedals("");
    MenuArt& art = menuArt();
    if (art.ok && art.toast >= 0) drawToastStyled(art, windowAspect());
    else if (g_ui.ok && !g_toast.empty() && GetTickCount64() - g_toastAt < 2500) {
        const float tw = 0.006f * static_cast<float>(g_toast.size()) + 0.03f;
        g_ui.rect(0.5f - tw / 2, 0.04f, tw, 0.04f, 0x1E8C4EF0);
        g_ui.text(g_toast.c_str(), 0.5f, 0.048f, 0.022f, 0xFFFFFFFF, 1);
    }
    if (!g_menuOpen || g_guideStep >= 0) g_menuOpenedAt = 0;
    if (!g_menuOpen || !g_ui.ok) return;
    // The keyboard, and a gamepad's D-pad, A and B: menu moves stay in the menu
    // (newer ViceHooks; an older one ignores the pad bit). Sticks and triggers
    // still reach the game: park first.
    if (g_ui.block) g_ui.block(kBlockKeyboard | kBlockPadNav);
    if (g_blockKey) {
        // Our own keys, one by one (works under the compatibility layers on newer ViceHooks).
        for (int vk : {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_RETURN, VK_BACK, VK_ESCAPE, VK_DELETE, VK_OEM_5, VK_OEM_102})
            g_blockKey(vk);
        if (g_menuKey) g_blockKey(static_cast<int>(g_menuKey));
    }
    if (g_guideStep >= 0) { drawGuide(); return; }
    if(g_edit.active) return;
    if (art.ok) {
        // Timing: how long drawing the menu takes, and how often it is drawn.
        static LARGE_INTEGER freq{};
        static double sum = 0, worst = 0;
        static int frames = 0;
        static uint64_t since = 0;
        if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        drawMenuStyled(art);
        QueryPerformanceCounter(&t1);
        const double ms = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(freq.QuadPart);
        sum += ms; worst = std::max(worst, ms); ++frames;
        const uint64_t nowT = GetTickCount64();
        if (!since) since = nowT;
        if (nowT - since >= 3000) {
            log(fmt(L"Menu timing: drawn %.1f times/s, %.2f ms each on average, %.2f ms at most.", frames * 1000.0 / double(nowT - since), sum / frames, worst));
            sum = worst = 0; frames = 0; since = nowT;
        }
        return;
    }
    const float x = 0.62f, w = 0.35f, row = 0.03f, size = 0.019f;
    const float top = 0.10f;
    const std::vector<int> rows = visibleItems();
    // Long pages scroll: at most kMaxRows rows, the selection kept in view
    // with a row of context above and below.
    constexpr int kMaxRows = 16;
    static int scroll = 0;
    static int scrollPage = -2;
    if (scrollPage != g_category * 64 + g_group) { scrollPage = g_category * 64 + g_group; scroll = 0; }
    const int n = static_cast<int>(rows.size());
    int selPos = 0;
    for (int k = 0; k < n; ++k) if (rows[k] == g_menuSel) selPos = k;
    if (n <= kMaxRows) scroll = 0;
    else {
        if (selPos - 1 < scroll) scroll = std::max(0, selPos - 1);
        if (selPos + 1 >= scroll + kMaxRows) scroll = std::min(n - kMaxRows, selPos + 2 - kMaxRows);
        scroll = std::clamp(scroll, 0, n - kMaxRows);
    }
    const int shown = std::min(n, kMaxRows);
    // Root: a gap before the actions (Save, Undo...).
    int firstAction = -1;
    if (g_category < 0)
        for (int k = 0; k < n; ++k) if (g_items[rows[k]].kind == ItemKind::Action) { firstAction = k; break; }
    const float gap = firstAction > 0 ? row * 0.5f : 0.0f;
    const float h = row * (static_cast<float>(shown) + 3.4f) + gap;
    g_ui.rect(x, top, w, h, 0x0E1116EE);
    g_ui.rect(x, top, w, row * 1.25f, 0xD9502AFF);
    g_ui.rect(x, top + row * 1.25f, w, 0.002f, 0xFF9060FF);
    std::string title = "WHEEL BRIDGE";
    if (g_group >= 0) title += std::string("  >  ") + g_items[g_group].label;
    if (g_category >= 0) title += std::string("  >  ") + g_items[g_category].label;
    g_ui.text(title.c_str(), x + 0.01f, top + 0.007f, 0.02f, 0xFFFFFFFF, 0);
    {
        // Where you are in a long page: "7 / 27".
        int selectable = 0, at = 0;
        for (int k = 0; k < n; ++k)
            if (g_items[rows[k]].kind != ItemKind::Sub) { ++selectable; if (rows[k] == g_menuSel) at = selectable; }
        if (g_category >= 0 && selectable > 1) {
            char pos[24]; std::snprintf(pos, sizeof(pos), "%d / %d", at, selectable);
            g_ui.text(pos, x + w - 0.01f, top + 0.009f, 0.016f, 0xFFE0D0FF, 2);
        }
    }
    float y = top + row * 1.5f;
    if (scroll > 0) g_ui.text("^  more above", x + w / 2, y - row * 0.32f, 0.012f, 0x8890A0FF, 1);
    for (int k = scroll; k < scroll + shown; ++k) {
        const int i = rows[k];
        const Item& it = g_items[i];
        if (k == firstAction) {
            g_ui.rect(x + 0.012f, y + gap * 0.45f, w - 0.024f, 0.0015f, 0x3A4250FF);
            y += gap;
        }
        g_mouseRows.push_back({i,{x,y,w,row},false});
        const bool sel = i == g_menuSel;
        if (sel) {
            g_ui.rect(x + 0.004f, y, w - 0.008f, row - 0.002f, 0xFFFFFF2A);
            g_ui.rect(x + 0.004f, y, 0.003f, row - 0.002f, 0xFF7A45FF);   // accent bar
        }
        if (it.kind == ItemKind::Sub) {
            g_ui.text(it.label, x + 0.012f, y + 0.009f, 0.0145f, 0xFF9A6AFF, 0);
            g_ui.rect(x + 0.012f, y + row - 0.004f, w - 0.024f, 0.0012f, 0x3A4250FF);
            y += row;
            continue;
        }
        if (it.kind == ItemKind::Header || it.kind == ItemKind::Action) {
            const uint32_t color = it.kind == ItemKind::Action ? 0xB8D0E8FF : 0xFFFFFFFF;
            g_ui.text(it.label, x + 0.014f, y + 0.005f, size, color, 0);
            if (it.kind == ItemKind::Header) {
                const std::string sum = std::string();
                if (!sum.empty()) g_ui.text(sum.c_str(), x + w - 0.026f, y + 0.007f, 0.0155f, 0x9AA4B4FF, 2);
                g_ui.text(">", x + w - 0.012f, y + 0.005f, size, 0xD9A070FF, 2);
            }
            y += row;
            continue;
        }
        if (it.kind == ItemKind::Info) {
            g_ui.text(itemValue(it, false).c_str(), x + w / 2, y + 0.004f, size, 0xFFFFFFFF, 1);
            y += row;
            continue;
        }
        g_ui.text(it.label, x + 0.014f, y + 0.004f, size, 0xFFFFFFFF, 0);
        // Values you changed from the default are amber.
        const uint32_t valueColor = i == g_learning ? 0xFFD060FF : itemChanged(it) ? 0xFFC070FF : 0xFFFFFFFF;
        const std::string v = (sel ? "< " : "") + itemValue(it, i == g_learning) + (sel ? " >" : "");
        g_ui.text(v.c_str(), x + w - 0.012f, y + 0.004f, size, valueColor, 2);
        y += row;
    }
    if (scroll + shown < n) g_ui.text("v  more below", x + w / 2, y - row * 0.05f, 0.012f, 0x8890A0FF, 1);
    std::string keys;
    if (g_keyLearning) keys = "Press the new menu key now (Esc cancels)";
    else if (g_learning >= 0) keys = bindIdOf(g_items[g_learning]) >= 0 ? "Press a button, a key, or 2 pad buttons   Esc cancel" : "Press a wheel or shifter button   Esc cancel";
    else if (g_category < 0) keys = "Up/Down move   Enter open   " + keyName(g_menuKey) + " or Esc save & close";
    else keys = "Left/Right change   Enter set   Del default   Bksp back";
    g_ui.text(keys.c_str(), x + 0.01f, y + row * 1.35f, 0.0145f,
              (g_keyLearning || g_learning >= 0) ? 0xFFD060FF : 0x8890A0FF, 0);
    // What the selected item does, wrapped under the panel.
    const std::string aboutText = menuHelpText();
    const char* about = aboutText.empty() ? nullptr : aboutText.c_str();
    if (about) {
        std::vector<std::string> lines;
        std::string line, word;
        std::string text = about;
        text += ' ';
        for (char ch : text) {
            if (ch != ' ') { word += ch; continue; }
            if (line.size() + word.size() + 1 > 62) { lines.push_back(line); line.clear(); }
            line += (line.empty() ? "" : " ") + word;
            word.clear();
        }
        if (!line.empty()) lines.push_back(line);
        const float by = top + h + 0.006f, lineH = 0.022f;
        g_ui.rect(x, by, w, lineH * lines.size() + 0.012f, 0x0E1116E8);
        for (size_t i = 0; i < lines.size(); ++i)
            g_ui.text(lines[i].c_str(), x + 0.01f, by + 0.006f + lineH * i, 0.016f, 0xD0D8E0FF, 0);
    }
}

// The ViceHook that Wheel Bridge follows (README asks everyone to update).
constexpr unsigned kViceHookWanted = 2701;   // 0.27.1 fixes #87

void loadUi() {
    HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
    if (!hook) return;
    g_ui.rect = proc<VhDrawRect>(hook, "drawRect");
    g_ui.text = proc<VhDrawText>(hook, "drawText");
    g_ui.block = proc<BlockGameInput>(hook, "blockGameInput");
    // Newer ViceHooks (0.7+): keep single keys from the game. Absent on 0.3.2; nothing changes there.
    g_blockKey = proc<BlockGameKey>(hook, "blockGameKey");
    {
        // Name the ViceHook in the log (getHookBuild is 0.9.1+, getHookVersion older).
        char build[96] = "";
        auto hookBuild = proc<GetHookBuild>(hook, "getHookBuild");
        auto hookVersion = proc<GetHookVersion>(hook, "getHookVersion");
        unsigned major = 0, minor = 0, patch = 0;
        bool known = false;
        {
            char layer[128]{};
            auto layerName = proc<int (*)(char*, int)>(hook, "getLayerName");
            if (layerName) layerName(layer, sizeof(layer));
            g_runtime = detectRuntime(layer);
            wchar_t exe[MAX_PATH]{};
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            const wchar_t* slash = wcsrchr(exe, L'\\');
            log(fmt(L"Runtime: %ls (layer \"%hs\", %ls).", runtimeName(g_runtime), layer, slash ? slash + 1 : exe));
        }
        {
            // Older ViceHooks (such as the one VI:MP brings) lack some calls: say
            // which features that turns off, so a report shows it at once.
            static const struct { const char* fn; const wchar_t* what; } kOptional[] = {
                {"getMouseState", L"mouse in the menu and HUD editor"},
                {"gameFn", L"1:1 steering wheel in the car"},
                {"unloadHandlerRegister", L"steering kept through the pause menu"},
                {"audioPlay", L"cabin sounds"},
                {"vehicleHandlingGet", L"car weight (stalls and hills use an average car)"},
                {"worldGetAll", L"tandem distance and car radar"},
                {"blockGameKey", L"menu keys kept from the game"},
                {"hudNotice", L"game-style notices"},
            };
            std::wstring off;
            for (const auto& o : kOptional)
                if (!GetProcAddress(hook, o.fn)) off += (off.empty() ? L"" : L"; ") + std::wstring(o.what);
            if (!off.empty()) log(L"ViceHook features missing here, so these are off: " + off + L".");
        }
        if (GetModuleHandleW(L"vimp.asi"))
            log(L"Multiplayer: VI:MP found. Wheel Bridge drives only your own car and sends nothing over the network.");
        if (hookBuild && hookBuild(build, sizeof(build)) > 0) {
            log(fmt(L"ViceHook %hs.", build));
            known = std::sscanf(build, "%u.%u.%u", &major, &minor, &patch) == 3;
        } else if (hookVersion) {
            const uint32_t v = hookVersion();
            major = (v >> 16) & 0xFF; minor = (v >> 8) & 0xFF; patch = v & 0xFF;
            known = true;
            log(fmt(L"ViceHook %u.%u.%u.", major, minor, patch));
        }
        if (known && major==0 && minor>=25 && minor*100+patch<kViceHookWanted) {
            log(L"ViceHook: if startup fails, 0.27.1 addresses issue #87. See the official release notes.");
        }
        if (g_blockKey) log(L"ViceHook can keep the menu's keys from the game.");
    }
    g_ui.notify = proc<ShowNotification>(hook, "showNotification");
    g_uiNotify = g_ui.notify;
    g_ui.reg = proc<KeyboardHandlerRegister>(hook, "keyboardHandlerRegister");
    g_ui.unreg = proc<KeyboardHandlerRegister>(hook, "keyboardHandlerUnregister");
    g_ui.ok = g_ui.rect && g_ui.text && g_ui.reg;
    g_hudApi.create = proc<VhCreateTexture>(hook, "createTexture");
    g_hudApi.image = proc<VhDrawImage>(hook, "drawImage");
    g_hudApi.ok = g_hudApi.create && g_hudApi.image;
    if (!g_hudApi.ok) log(L"Speedometer unavailable: this ViceHook cannot draw images.");
    findSkins();
    for (size_t i = 0; i < g_skinNames.size(); ++i)
        if (_wcsicmp(g_skinNames[i].c_str(), g_cfg.hud.skin.c_str()) == 0) g_cfg.hud.skinIndex = static_cast<double>(i);
    log(fmt(L"Speedometer: %d skin(s) found in %ls.", static_cast<int>(g_skinNames.size()), skinsDir().c_str()));
    if (!g_ui.ok) { log(L"In-game menu unavailable in this ViceHook version."); return; }
    loadDefaults();
    buildMenu();
    g_buttonSlot = std::clamp(static_cast<double>(iniLong(L"Buttons", L"ActiveProfile", 1)), 1.0, 3.0);
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        loadButtonLayout(buttonSection());
    }
    rememberSaved();
    g_ui.reg(onKey);
    g_menuKey = GetPrivateProfileIntW(L"Menu", L"Key", 0, (iniFile()).c_str());
    g_showAdvanced = GetPrivateProfileIntW(L"Menu", L"Advanced", 0, iniFile().c_str()) != 0;
    std::snprintf(g_advancedLabel, sizeof(g_advancedLabel), "Show advanced settings: %s", g_showAdvanced ? "On" : "Off");
    {
        const std::string k = keyName(g_menuKey);
        log(L"In-game settings menu: " + std::wstring(k.begin(), k.end()) + L" key.");
    }
}

// ---------------------------------------------------------------------------
// Script fiber: game state through natives, heartbeat, wheel thread upkeep.
struct Natives;
Natives* g_natives{};      // the script thread's natives (for the reload handler)
Entity g_reloadVeh{};      // the player's car, for the reload handler
uint64_t g_kickPendingAt = 0;      // a yaw jump waiting for a speed loss to count as a hit
double g_kickPendingEv = 0, g_kickPendingAcc = 0;
bool g_kickPendingRight = false;
struct Natives {
    NativeInit init{}; NativePush push{}; NativeCall call{}; NativeExists exists{};
    bool ok = false;

    uint64_t* run(uint64_t id, std::initializer_list<uint64_t> cells) {
        init(id);
        for (uint64_t c : cells) push(c);
        return call();
    }
    Entity playerPed() { uint64_t* r = run(kPlayerPedId, {}); return r ? Entity{r[0], r[1]} : Entity{}; }
    int intOf(uint64_t id, const Entity& e) {
        if (!(exists && exists(id))) return -1;
        uint64_t* r = run(id, {e.a, e.b});
        return r ? static_cast<int>(static_cast<int32_t>(r[0] & 0xFFFFFFFF)) : -1;
    }
    bool flag(uint64_t id, const Entity& e) { uint64_t* r = run(id, {e.a, e.b}); return r && (r[0] & 0xFF) != 0; }
    Entity vehicleUsing(const Entity& ped) {
        uint64_t* r = run(kGetVehiclePedIsUsing, {ped.a, ped.b, 0});
        return r ? Entity{r[0], r[1]} : Entity{};
    }
    Entity vehicleEntering(const Entity& ped) {
        uint64_t* r = run(kGetVehiclePedIsEntering, {ped.a, ped.b, 0});
        return r ? Entity{r[0], r[1]} : Entity{};
    }
    Entity driverOf(const Entity& veh) {
        const int seat = -1;  // the driver seat
        uint64_t cell = 0; std::memcpy(&cell, &seat, sizeof(seat));
        uint64_t* r = run(kGetPedInVehicleSeat, {veh.a, veh.b, cell});
        return r ? Entity{r[0], r[1]} : Entity{};
    }
    bool coords(const Entity& e, float out[3]) {
        uint64_t* r = run(kGetEntityCoords, {e.a, e.b, 0});
        if (!r) return false;
        std::memcpy(out, r, 3 * sizeof(float));
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    }
    float heading(const Entity& e) {
        uint64_t* r = run(kGetEntityHeading, {e.a, e.b});
        if (!r) return NAN;
        float f;
        std::memcpy(&f, r, sizeof(f));
        return static_cast<float>(wb::headingDegrees(f));
    }
    // Velocity in the entity's own axes: x sideways, y forward, z up (m/s).
    bool localVelocity(const Entity& e, float& vx, float& vy, float& vz) {
        uint64_t* r = run(kGetEntitySpeedVector, {e.a, e.b, 1});
        if (!r) return false;
        float xy[2]; std::memcpy(xy, r, sizeof(xy));
        std::memcpy(&vz, r + 1, sizeof(vz));
        vx = xy[0]; vy = xy[1];
        return std::isfinite(vx) && std::isfinite(vy) && std::isfinite(vz);
    }
    bool dynamics = false;
    bool engineControl = false;
    void engineOn(const Entity& veh, bool on, bool instantly, bool noAutoStart) {
        run(kSetVehicleEngineOn, {veh.a, veh.b, on ? 1u : 0u, instantly ? 1u : 0u, noAutoStart ? 1u : 0u});
    }
    float speed(const Entity& e) {
        uint64_t* r = run(kGetEntitySpeed, {e.a, e.b});
        float f = 0; if (r) std::memcpy(&f, r, sizeof(f));
        return f;
    }
    // Car functions: each needs its game function; a missing one is skipped.
    bool has(uint64_t id) { return exists && exists(id); }
    void vehicle(uint64_t id, const Entity& v, std::initializer_list<uint64_t> args) {
        if (!has(id)) return;
        init(id); push(v.a); push(v.b);
        for (uint64_t c : args) push(c);
        call();
    }
    bool doorOpen(const Entity& v, int door) {
        if (!has(kIsVehicleDoorFullyOpen)) return false;
        uint64_t* r = run(kIsVehicleDoorFullyOpen, {v.a, v.b, static_cast<uint64_t>(door)});
        return r && (r[0] & 0xFF) != 0;
    }
};

// ---------------------------------------------------------------------------
// Cockpit camera (script fiber). A scripted camera fixed to the car at the
// driver's eyes, turned each frame by the driver's head (Camera.h): it looks
// into slides and corners, sways with the g-forces and keeps the horizon a
// little steadier than the car; in the head-tracked mode opentrack adds your
// own head. The game's scripted-camera calls are the ones ViceHook's own
// menu uses for its pictures (DEFAULT_SCRIPTED_CAMERA, RENDER_SCRIPT_CAMS).
constexpr uint64_t kCreateCamWithParams = 0xD81D29F467466460ull;  // (hash, pos, rot, fov, active, order) -> cam
constexpr uint64_t kAttachCamToEntity = 0x904F5A6D023F2080ull;    // (cam, entity, offset, relative)
constexpr uint64_t kSetCamRotation = 0xF52878E69C20597Eull;      // (cam, rot, order, ?)
constexpr uint64_t kGetEntityRot = 0x3CD34B701F635079ull;        // (entity, order) -> pitch, roll, heading
constexpr uint64_t kAttachCamToPedBone = 0xB3FCDB35203E1B5Bull;  // (cam, ped, bone index, offset, ?)
constexpr uint64_t kGetPedBoneIndex = 0x41A551CEC0BD72F7ull;     // (ped, bone tag) -> index
constexpr uint64_t kGetPedBoneCoords = 0xBF1794B1E83F8039ull;    // (ped, bone index, offset) -> world
constexpr uint64_t kPointCamAtPedBone = 0x631C84D85C0A271Full;   // (cam, ped, bone tag, offset, ?)
constexpr uint64_t kPointCamAtEntity = 0xF8B2C59E03D79819ull;  // (cam, entity, local target, relative)
constexpr uint64_t kSetCamFov = 0x77262BD6D89991A6ull;            // (cam, fov)
constexpr uint64_t kSetCamNearClip = 0x8D59EC9B56DBFD7Dull;       // (cam, metres)
constexpr uint64_t kSetCamActive = 0x9EC7FF3778D6A435ull;         // (cam, on)
constexpr uint64_t kRenderScriptCams = 0x1B6BD1B0CCD7EE98ull;     // (on, ease, ms, ?, ?, ?)
constexpr uint64_t kDestroyCam = 0x2802AEBAB1981F49ull;           // (cam, ?)
constexpr uint64_t kSetCamActiveWithInterp = 0x783E537074EA51D6ull; // (to, from, ms, ease position, ease rotation)
constexpr uint64_t kDoesCamExist = 0x89B028FBEAC52BA8ull;         // (cam)
constexpr uint64_t kIsCamRendering = 0x3AC92C60BBEA0759ull;       // (cam)
constexpr uint64_t kIsGameplayCamRendering = 0xB7CB1BED799F158Eull;
constexpr uint64_t kIsAimCamActive = 0x46F61F889670BA90ull;
constexpr uint64_t kGetOffsetInWorld = 0x4F1ED7B7E7660CD7ull;     // (entity, local) -> world
constexpr uint64_t kGetOffsetGivenWorld = 0xD3651963B68394E5ull;  // (entity, world) -> local
constexpr uint64_t kSetEntityVelocity = 0x91692E90E3664484ull;    // (entity, world velocity)
constexpr uint64_t kGetCamRotation = 0xDAB18776640694A8ull;  // (camera, order)
constexpr uint64_t kGetFinalCamCoord = 0x13D4BE90ACAD1FDAull;     // the camera on screen
constexpr uint64_t kGetFinalCamFov = 0xE1AF7095FB508868ull;
constexpr uint64_t kGetGameplayCamCoord = 0xF467A691A6ACDFDFull;  // the game's own camera (also under ours?)
constexpr uint64_t kIsEntityVisible = 0x805BFB3500369134ull;
constexpr uint64_t kSetEntityVisible = 0x37B27ED0E86B4B03ull;
constexpr uint64_t kIsFirstPersonActive = 0xE391F2AC5DB3E2CBull;  // (1, 1, 1), as ViceHook's self-test reads it
constexpr uint64_t kIsCinematicCamRendering = 0xCE552407408387F8ull;

uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; ++s) {
        h += static_cast<uint8_t>(tolower(static_cast<uint8_t>(*s)));
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}
uint64_t fcell(double v) { const float f = static_cast<float>(v); uint64_t c = 0; std::memcpy(&c, &f, sizeof(f)); return c; }
uint64_t icell(int v) { uint64_t c = 0; std::memcpy(&c, &v, sizeof(v)); return c; }
// A game vector is two cells: x and y, then z and a spare lane.
void vcells(const wb::cam::Vec& v, uint64_t& a, uint64_t& b) {
    const float xy[2] = {static_cast<float>(v.x), static_cast<float>(v.y)}, zw[2] = {static_cast<float>(v.z), 0.0f};
    std::memcpy(&a, xy, sizeof(xy));
    std::memcpy(&b, zw, sizeof(zw));
}
bool vecOf(const uint64_t* r, wb::cam::Vec& out) {
    if (!r) return false;
    float f[4];
    std::memcpy(f, r, sizeof(f));
    if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2])) return false;
    out = {f[0], f[1], f[2]};
    return true;
}

// opentrack's UDP output, read without blocking each frame. Winsock is
// loaded when head tracking is first used. Listens on this computer only.
struct TrackSocket {
    using Startup = int (__stdcall*)(WORD, void*);
    using Socket = uintptr_t (__stdcall*)(int, int, int);
    using Bind = int (__stdcall*)(uintptr_t, const void*, int);
    using Ioctl = int (__stdcall*)(uintptr_t, long, unsigned long*);
    using RecvFrom = int (__stdcall*)(uintptr_t, char*, int, int, void*, int*);
    using Close = int (__stdcall*)(uintptr_t);
    HMODULE ws{};
    Startup startup{}; Socket socket{}; Bind bind{}; Ioctl ioctl{}; RecvFrom recvfrom{}; Close close{};
    bool started = false;
    uintptr_t s = ~static_cast<uintptr_t>(0);
    int port = 0;
    uint64_t lastTry = 0, lastPacket = 0;
    bool loggedBind = false, loggedFirst = false, loggedQuiet = false;
    bool open() const { return s != ~static_cast<uintptr_t>(0); }
} g_track;

void trackClose() {
    if (g_track.open() && g_track.close) g_track.close(g_track.s);
    g_track.s = ~static_cast<uintptr_t>(0);
    g_track.port = 0;
    g_track.lastTry = g_track.lastPacket = 0;
    g_track.loggedFirst = g_track.loggedQuiet = false;
}

// The old script may stay loaded after Insert. Release its loopback port
// and balance only this copy's startup and library references.
void trackShutdown() {
    trackClose();
    if (g_track.ws) {
        using Cleanup = int (__stdcall*)();
        if (g_track.started)
            if (auto cleanup = proc<Cleanup>(g_track.ws, "WSACleanup")) cleanup();
        FreeLibrary(g_track.ws);
    }
    g_track = {};
}

// The newest pose that arrived since the last call; false if none did.
bool trackPoll(int port, wb::cam::TrackPose& out) {
    TrackSocket& t = g_track;
    if (t.open() && t.port != port) trackClose();
    const uint64_t now = GetTickCount64();
    if (!t.open()) {
        if (t.lastTry && now - t.lastTry < 3000) return false;
        t.lastTry = now;
        if (!t.ws) {
            t.ws = LoadLibraryW(L"ws2_32.dll");
            if (!t.ws) return false;
            t.startup = proc<TrackSocket::Startup>(t.ws, "WSAStartup");
            t.socket = proc<TrackSocket::Socket>(t.ws, "socket");
            t.bind = proc<TrackSocket::Bind>(t.ws, "bind");
            t.ioctl = proc<TrackSocket::Ioctl>(t.ws, "ioctlsocket");
            t.recvfrom = proc<TrackSocket::RecvFrom>(t.ws, "recvfrom");
            t.close = proc<TrackSocket::Close>(t.ws, "closesocket");
        }
        if (!t.startup || !t.socket || !t.bind || !t.ioctl || !t.recvfrom || !t.close) return false;
        if (!t.started) {
            uint8_t data[1024];   // WSADATA
            if (t.startup(0x0202, data) != 0) return false;
            t.started = true;
        }
        const uintptr_t s = t.socket(2 /*AF_INET*/, 2 /*SOCK_DGRAM*/, 17 /*UDP*/);
        if (s == ~static_cast<uintptr_t>(0)) return false;
        struct { uint16_t family, port; uint32_t addr; uint8_t zero[8]; } at{};
        at.family = 2;
        at.port = static_cast<uint16_t>(((port & 0xFF) << 8) | ((port >> 8) & 0xFF));
        at.addr = 0x0100007F;   // 127.0.0.1
        unsigned long nonBlocking = 1;
        if (t.bind(s, &at, sizeof(at)) != 0 || t.ioctl(s, static_cast<long>(0x8004667E) /*FIONBIO*/, &nonBlocking) != 0) {
            t.close(s);
            if (!t.loggedBind) {
                t.loggedBind = true;
                log(fmt(L"Head tracking: can't listen on 127.0.0.1:%d (another program has it?).", port));
            }
            return false;
        }
        t.s = s; t.port = port; t.loggedBind = false;
        log(fmt(L"Head tracking: listening for opentrack on 127.0.0.1:%d (output: UDP over network).", port));
    }
    bool got = false;
    uint8_t buf[256];
    for (int i = 0; i < 64; ++i) {
        const int n = t.recvfrom(t.s, reinterpret_cast<char*>(buf), sizeof(buf), 0, nullptr, nullptr);
        if (n <= 0) break;
        wb::cam::TrackPose p;
        if (wb::cam::parseOpentrack(buf, static_cast<size_t>(n), p)) { out = p; got = true; }
    }
    if (got) {
        if (!t.loggedFirst) { t.loggedFirst = true; log(L"Head tracking: opentrack is sending."); }
        t.lastPacket = now; t.loggedQuiet = false;
    } else if (t.lastPacket && now - t.lastPacket > 5000 && !t.loggedQuiet) {
        t.loggedQuiet = true;
        log(L"Head tracking: nothing from opentrack for 5 s (is it started?).");
    }
    return got;
}

// Motion the physics reading publishes for the camera (script fiber only).
struct CamMotion { double yawLeft = 0, vRight = 0, vForward = 0, at = 0; } g_camMotion;

struct Cockpit {
    int cam = -1;
    // Head swing by gliding: the second camera is set up off screen, then the
    // game glides to it; ours on screen is never moved by the script.
    int spare = -1;
    uint64_t glideAt = 0;
    bool glideLogged = false;
    // How fast the eyes and the aim point move (per second, smoothed), to aim
    // each glide at where the head will be when it ends; and the script's tick.
    wb::cam::Vec lastEye, lastTarget, eyeVel, targetVel;
    bool haveLast = false;
    double tickMs = 28;
    bool rendering = false, yielded = false, rotMode = false, boneMode = false;
    // Riding the head bone: which of the bone's axes are the car's up, forward
    // and side, and which way a turn about each looks (learned).
    Entity bonePed;
    bool onBone = false;
    int upAxis = 2, fwdAxis = 1, sideAxis = 0, fwdSign = 1, yawSign = 1, pitchSign = 1;
    double yawEv = 0, pitchEv = 0, pitchTrim = 0, trimStuck = 0, yawFix = 0, pitchFix = 0, yawPinned = 0, pitchPinned = 0;
    int pointMode = 0;   // POINT_CAM_AT_PED_BONE last argument tried
    uint64_t boneLog = 0;
    uint64_t renderSince = 0, seatSince = 0, phoneAt = 0;
    Entity veh;
    wb::cam::Vec seatEye;                 // eyes estimated from where the driver sits
    wb::cam::Vec headEye;                 // eyes from the driver's head bone (any car, no F7 needed)
    int headSamples = 0;
    bool headEyeSet = false, headLogged = false;
    wb::cam::Vec learnedEye;              // this car's eyes, from the game's own first person
    double learnedFov = 0;
    bool eyeSet = false, learned = false, seatLogged = false;
    wb::cam::HeadMotion head;

    double appliedFov = 0, appliedClip = 0;
    wb::cam::Vec attachedEye, aimedTarget;
    wb::cam::TrackSmooth track;
    wb::cam::EyeLearner learner;
    wb::cam::FpTakeover takeover;
    wb::cam::Vec camWorld;                // where ours was put last frame (world)
    wb::cam::ForwardAccel accel;
    double lastT = 0, behind = 0, sameAsOurs = 0, fpFor = 0;
    int pressesSeen = 0;
    bool f7Was = false, underBlind = false, fpLogged = false;
    Entity hidPed;                        // the driver we hid (Hide the driver)
    bool loggedMissing = false, loggedCreate = false;
} g_cockpit;

// The driver back in view, if we hid them.
void cockpitShowDriver(Natives& n) {
    Cockpit& c = g_cockpit;
    if (c.hidPed.valid() && n.has(kSetEntityVisible)) n.run(kSetEntityVisible, {c.hidPed.a, c.hidPed.b, 1});
    c.hidPed = {};
}

// Ours off the screen (the game's camera back); the car's state is kept.
void headBoneClear() {
    Cockpit& c = g_cockpit;
    using Clear = void (*)(Entity, int);
    static auto clear = proc<Clear>(GetModuleHandleW(L"ViceHook.dll"), "pedBoneRotationClear");
    if (c.bonePed.valid() && clear) clear(c.bonePed, 21030);
    c.bonePed = {};
    c.onBone = false;
}

void cockpitHide(Natives& n) {
    Cockpit& c = g_cockpit;
    headBoneClear();
    cockpitShowDriver(n);
    if (c.cam >= 0) {
        if (c.rendering && n.has(kRenderScriptCams)) n.run(kRenderScriptCams, {0, 0, 0, 1, 0, 0});
        if (n.has(kDestroyCam)) n.run(kDestroyCam, {icell(c.cam), 0});
    }
    if (c.spare >= 0 && n.has(kDestroyCam)) n.run(kDestroyCam, {icell(c.spare), 0});
    c.spare = -1;
    c.glideAt = 0;
    c.haveLast = false;
    c.eyeVel = c.targetVel = {};
    c.cam = -1;
    c.rendering = c.yielded = false;
    c.head.reset();
    c.track = {};
    c.accel = {};
    c.underBlind = false;
    c.behind = c.sameAsOurs = c.fpFor = 0;
}

// All of it: leaving the car, a reload.
void cockpitOff(Natives& n) {
    cockpitHide(n);
    Cockpit& c = g_cockpit;
    c.veh = {};
    c.eyeSet = c.learned = c.seatLogged = c.fpLogged = false;
    c.headEyeSet = c.headLogged = false;
    c.headSamples = 0;
    c.learner.reset();
    c.takeover.reset();
    c.lastT = 0;
}

bool cockpitNatives(Natives& n) {
    for (uint64_t id : {kCreateCamWithParams, kAttachCamToEntity, kPointCamAtEntity, kSetCamFov, kRenderScriptCams, kDestroyCam,
                        kGetOffsetInWorld, kGetOffsetGivenWorld, kGetEntityCoords})
        if (!n.has(id)) return false;
    return true;
}

// Saved per car model. "CockpitEyeFP." since the phone fix: the first test
// build also learned from the phone's camera (old "CockpitEye." keys are ignored).
std::wstring cockpitEyeKey(uint64_t model) { return fmt(L"CockpitEyeFP.%016llX", static_cast<unsigned long long>(model)); }

void nativeSwingTick(Natives& n, const Entity& veh, double t) {
    // VODKA's F7 is the game's own first-person camera (the one the phone
    // uses in a car): it draws the cabin and hides the head itself, but it
    // looks down and drifts. Hold it on our head's aim through the right
    // stick, reading back where it points.
    constexpr uint64_t kRelHeading = 0xFB7667553B540AC9ull, kRelPitch = 0x57FC07D866552144ull;
    static wb::cam::AxisHold holdX, holdY;
    static wb::cam::HeadMotion head;
    static wb::cam::ForwardAccel accel;
    static double prev = 0, okFor = 0, badFor = 0;
    static Entity last;
    static bool active = false;
    static uint64_t report = 0;
    const auto& cfg = g_cfg.cam;
    const auto& m = g_camMotion;
    const double dt = t - prev;
    prev = t;
    const uint64_t now = GetTickCount64();
    auto flag = [&](uint64_t id, std::initializer_list<uint64_t> args) {
        auto r = n.has(id) ? n.run(id,args) : nullptr;
        return r && (r[0]&255);
    };
    auto fl = [&](uint64_t id, float& out) {
        uint64_t* r = n.has(id) ? n.run(id, {}) : nullptr;
        if (!r) return false;
        std::memcpy(&out, r, sizeof(out));
        return std::isfinite(out);
    };
    bool ok = cfg.enabled && cfg.holdFirstPerson && veh.valid() && veh == last &&
        g_camMode.load() == wb::cam::kGame && !g_cockpit.rendering && !g_hudBlocked.load() &&
        !g_phoneUp.load() && !g_menuUiNow.load() && !g_wheelPaused.load() && !g_camLookBehind.load() &&
        !g_calibrating.load() && dt > 0 && dt <= 0.15 && !flag(kIsAimCamActive, {});
    last = veh;
    float h = 0, p = 0;
    if (ok) {
        // The game's first person, by where its camera sits: at the driver's eyes.
        wb::cam::Vec world, local;
        const auto& c = g_cockpit;
        ok = n.has(kGetFinalCamCoord) && n.has(kGetOffsetGivenWorld) && vecOf(n.run(kGetFinalCamCoord, {}), world);
        if (ok) {
            uint64_t a, b;
            vcells(world, a, b);
            ok = vecOf(n.run(kGetOffsetGivenWorld, {veh.a, veh.b, a, b}), local) && (c.learned || c.eyeSet) &&
                 wb::cam::cabinEye(local) && wb::cam::length(local - (c.learned ? c.learnedEye : c.seatEye)) < 0.8;
        }
        ok = ok && fl(kRelHeading, h) && fl(kRelPitch, p);
    }
    okFor = ok ? okFor + dt : 0;
    badFor = ok ? 0 : badFor + std::max(dt, 0.0);
    const bool live = active ? badFor < 0.5 : okFor >= 0.3;
    int sx = 0, sy = 0;
    double aimH = 0, aimP = 0;
    if (live && ok) {
        const bool fresh = m.at > 0 && t - m.at < 0.3;
        wb::cam::MotionInput in;
        in.dt = dt;
        in.vRight = fresh ? m.vRight : 0.0;
        in.vForward = fresh ? m.vForward : 0.0;
        in.speed = std::hypot(in.vRight, in.vForward);
        in.yawRate = fresh ? m.yawLeft : 0.0;
        in.accelForward = std::clamp(accel.step(m.at, in.vForward, t), -15.0, 15.0);
        const wb::cam::MotionConfig mc{cfg.driftLook / 100.0, cfg.lookAhead / 100.0, cfg.gForce / 100.0, 0.0, cfg.swing / 100.0};
        const wb::cam::HeadPose hp = head.step(in, mc);
        aimH = std::clamp(hp.yaw, -40.0, 40.0);                  // left positive, as the game's heading
        aimP = std::clamp(hp.pitch - cfg.lookDown, -20.0, 10.0);
        const double ex = wb::cam::wrap180(aimH - h), ey = aimP - p;
        // Stick X turns the view about the vertical, stick Y up and down.
        sx = int(std::lround(holdX.step(-ex, dt, 1.0, 0.22, 25.0) * 32767));
        sy = int(std::lround(holdY.step(-ey, dt, 1.0, 0.22, 20.0) * 32767));
    } else {
        holdX.reset(); holdY.reset(); head.reset(); accel = {};
    }
    g_nativeLookX.store(sx);
    g_nativeLookY.store(sy);
    g_nativeLookUntil.store(live ? now + 150 : 0);
    if (live != active) {
        active = live;
        log(live ? L"First person hold: on (VODKA's first person found)." : L"First person hold: off.");
    }
    if (live && now >= report) {
        report = now + 2000;
        log(fmt(L"First person hold: view %.1f/%.1f, aim %.1f/%.1f, stick %d/%d, signs %d/%d (flips %d/%d), kick %.2f/%.2f.",
                h, p, aimH, aimP, sx, sy, holdX.sign, holdY.sign, holdX.flips, holdY.flips, holdX.kick, holdY.kick));
    }
}

// The cabin's steering wheel, 1:1 with the real wheel (CabinWheel.h): the
// game's per-frame pose function (the one ViceHook's pedBoneRotationSet
// uses) is pointed at ours once, and stays so until unload. For the car's
// steering-wheel bone the game's pose is replaced by its pose at rest turned
// by the real wheel's angle; every other bone passes through untouched. The
// bone's record is shared by every car of that model (its skeleton data), so
// another car of the same model nearby turns its wheel with yours.
namespace cabin_state {
uint8_t* call = nullptr;   // the pass's call of the fetch, once pointed at ours
void* before = nullptr;    // what it called before
bool tried = false;
Entity veh;
uint64_t vehAt = 0, report = 0;
}
void cabinWheelStop() {
    using namespace cabin_state;
    wb::probe::g_wheelRec = 0;
    if (call && wb::probe::restore(call, before)) call = nullptr;
}
bool cabinWheelHook() {
    using namespace cabin_state;
    if (call) return true;
    if (tried) return false;
    tried = true;
    HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
    auto gameFn = proc<void* (*)(const char*)>(hook, "gameFn");
    auto* ref = gameFn ? static_cast<uint8_t*>(gameFn("entity.ref")) : nullptr;
    if (!ref) { log(L"Cabin wheel: this ViceHook can't find the game's code; off."); return false; }
    int n1 = 0, n2 = 0;
    auto* body = wb::probe::findOnce(ref,
        "C5 78 29 9C 24 10 01 00 00 C5 78 29 94 24 00 01 00 00 C5 78 29 8C 24 F0 00 00 00 "
        "C5 78 29 84 24 E0 00 00 00 C5 F8 29 BC 24 D0 00 00 00 C5 F8 29 B4 24 C0 00 00 00 8B 41 14 4C 89 44 24 68 48 89 94 24 80 00 00 00 "
        "48 89 44 24 60 48 85 C0 0F 84 ? ? ? ? 8B 81 D8 01 00 00", &n1);
    auto* fetch = wb::probe::findOnce(ref,
        "41 0F B7 40 02 C5 E1 76 DB 25 FF 7F 00 00 C5 F9 6F 04 82 41 0F B7 00 25 FF 7F 00 00 C5 F9 6F 0C 82 41 0F B7 40 04 C5 F9 76 E3 25 FF 7F 00 00", &n2);
    if (!body || !fetch) { log(fmt(L"Cabin wheel: the pose code isn't in this game build (%d and %d matches); off.", n1, n2)); return false; }
    uint8_t* c = body - 19 + 0x251;
    void* now0 = wb::probe::target(c);
    if (!now0) { log(L"Cabin wheel: the pose call isn't where it was in 1.0.2.1; off."); return false; }
    wb::probe::g_local = reinterpret_cast<wb::probe::LocalFn>(now0);
    if (!wb::probe::redirect(c, now0, reinterpret_cast<void*>(&wb::probe::hkLocal))) { log(L"Cabin wheel: couldn't hook the pose call; off."); return false; }
    call = c; before = now0;
    log(fmt(L"Cabin wheel: hooked the game's pose code%ls.", now0 == fetch ? L"" : L" (after ViceHook's own bone poses)"));
    return true;
}
// The steering-wheel bone of this car: by its name, else the bone just
// ahead of and below the driver's eyes. Its record in the skeleton data.
uintptr_t cabinWheelRecord(Natives& n, const Entity& veh, const wb::cam::Vec& eye) {
    constexpr uint64_t kBoneByName = 0x3893EDB145357016ull, kBonePos = 0xCB97E35A7D305AF1ull;
    HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
    auto gameFn = proc<void* (*)(const char*)>(hook, "gameFn");
    auto* ref = gameFn ? static_cast<uint8_t*>(gameFn("entity.ref")) : nullptr;
    if (!ref || ref[5] != 0xE8) return 0;
    using RefFn = void*(__fastcall*)(const Entity*);
    const void* ent = reinterpret_cast<RefFn>(ref + 10 + *reinterpret_cast<int32_t*>(ref + 6))(&veh);
    wb::probe::Parts parts;
    uintptr_t lo, hi;
    int bones = 0;
    if (!wb::probe::recordRange(ent, lo, hi, bones, &parts)) { log(L"Cabin wheel: no skeleton for this car."); return 0; }
    int index = -1;
    const wchar_t* how = L"";
    for (const char* name : {"steeringwheel", "steering_wheel", "steer_wheel"}) {
        if (!n.has(kBoneByName)) break;
        uint64_t* r = n.run(kBoneByName, {veh.a, veh.b, joaat(name)});
        const int i = r ? static_cast<int>(static_cast<int32_t>(r[0] & 0xFFFFFFFF)) : -1;
        if (i >= 0) { index = i; how = L"by name"; break; }
    }
    auto local = [&](int i, wb::cam::Vec& l) {
        wb::cam::Vec w;
        if (!n.has(kBonePos) || !vecOf(n.run(kBonePos, {veh.a, veh.b, static_cast<uint64_t>(i)}), w)) return false;
        uint64_t a, b;
        vcells(w, a, b);
        return vecOf(n.run(kGetOffsetGivenWorld, {veh.a, veh.b, a, b}), l);
    };
    wb::cam::Vec at;
    if (index < 0) {
        // Where a steering wheel sits: about 0.45 m ahead of the eyes and 0.2 m down.
        const wb::cam::Vec guess = eye + wb::cam::Vec{0.0, 0.45, -0.2};
        double best = 0.18;
        for (int i = 0; i < bones && i < 1000; ++i) {
            wb::cam::Vec l;
            if (!local(i, l)) continue;
            const double d = wb::cam::length(l - guess);
            if (d < best) { best = d; index = i; }
        }
        how = L"by its place (no name found)";
    }
    if (index < 0) { log(L"Cabin wheel: no steering-wheel bone found in this car."); return 0; }
    const bool placed = local(index, at);
    int i = index;
    for (int p = 0; p < parts.count; ++p) {
        if (i < static_cast<int>(parts.n[p])) {
            log(fmt(L"Cabin wheel: steering wheel is bone %d (%ls), at %.2f %.2f %.2f in the car.", index, how,
                    placed ? at.x : 0.0, placed ? at.y : 0.0, placed ? at.z : 0.0));
            return parts.at[p] + static_cast<uintptr_t>(i) * 0x50;
        }
        i -= static_cast<int>(parts.n[p]);
    }
    return 0;
}
// The gear stick's bone: by name, else the bone where a stick sits (beside
// and below the driver, toward the middle of the car). Its record.
int cabinStickRecords(Natives& n, const Entity& veh, const wb::cam::Vec& eye, uintptr_t wheelRec, uintptr_t* out) {
    constexpr uint64_t kBoneByName = 0x3893EDB145357016ull, kBonePos = 0xCB97E35A7D305AF1ull;
    HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
    auto gameFn = proc<void* (*)(const char*)>(hook, "gameFn");
    auto* ref = gameFn ? static_cast<uint8_t*>(gameFn("entity.ref")) : nullptr;
    if (!ref || ref[5] != 0xE8) return 0;
    int found = 0;
    using RefFn = void*(__fastcall*)(const Entity*);
    const void* ent = reinterpret_cast<RefFn>(ref + 10 + *reinterpret_cast<int32_t*>(ref + 6))(&veh);
    wb::probe::Parts parts;
    uintptr_t lo, hi;
    int bones = 0;
    if (!wb::probe::recordRange(ent, lo, hi, bones, &parts)) return 0;
    wb::cam::Vec at{};
    int index = -1;
    const wchar_t* how = L"";
    for (const char* name : {"gearstick", "gear_stick", "gearlever", "gear_lever", "gearshift", "gear_shift", "shifter", "gear", "stick"}) {
        if (!n.has(kBoneByName)) break;
        uint64_t* r = n.run(kBoneByName, {veh.a, veh.b, joaat(name)});
        const int i = r ? static_cast<int>(static_cast<int32_t>(r[0] & 0xFFFFFFFF)) : -1;
        if (i >= 0) { index = i; how = L"by name"; break; }
    }
    auto local = [&](int i, wb::cam::Vec& l) {
        wb::cam::Vec w;
        if (!n.has(kBonePos) || !vecOf(n.run(kBonePos, {veh.a, veh.b, static_cast<uint64_t>(i)}), w)) return false;
        uint64_t a, b;
        vcells(w, a, b);
        return vecOf(n.run(kGetOffsetGivenWorld, {veh.a, veh.b, a, b}), l);
    };
    auto recordOf = [&](int i) -> uintptr_t {
        for (int p = 0; p < parts.count; ++p) {
            if (i < static_cast<int>(parts.n[p])) return parts.at[p] + static_cast<uintptr_t>(i) * 0x50;
            i -= static_cast<int>(parts.n[p]);
        }
        return 0;
    };
    if (index < 0) {
        // Where a stick sits: the car's middle (x 0), about 0.3 m ahead of the eyes, 0.45 m down.
        const wb::cam::Vec guess{0.0, eye.y + 0.30, eye.z - 0.45};
        double best = 0.20;
        std::wstring closeBy;   // for the log: every bone around the console, to find the stick in new cars
        for (int i = 0; i < bones && i < 1000; ++i) {
            wb::cam::Vec l;
            if (!local(i, l) || recordOf(i) == wheelRec) continue;
            const double d = wb::cam::length(l - guess);
            if (d < 0.45 && closeBy.size() < 900) closeBy += fmt(L" %d@(%.2f %.2f %.2f)", i, l.x, l.y, l.z);
            if (d < best) { best = d; index = i; }
        }
        log(fmt(L"Cabin gear stick: looking closeBy %.2f %.2f %.2f; bones close by:%ls", guess.x, guess.y, guess.z, closeBy.empty() ? L" none" : closeBy.c_str()));
        how = L"by its place (no name found)";
    }
    if (index < 0) { log(L"Cabin gear stick: no gear stick bone found in this car."); return 0; }
    const bool placed = local(index, at);
    // Every bone at the same spot (copies of the part) moves with it.
    std::wstring list;
    for (int i = 0; i < bones && i < 1000 && found < wb::probe::kStickRecs; ++i) {
        wb::cam::Vec l;
        if (i != index && (!placed || !local(i, l) || wb::cam::length(l - at) > 0.01)) continue;
        const uintptr_t rec = recordOf(i);
        if (!rec || rec == wheelRec) continue;
        out[found++] = rec;
        list += fmt(L" %d", i);
    }
    log(fmt(L"Cabin gear stick: bone%ls (%ls), at %.2f %.2f %.2f in the car.", list.c_str(), how,
            placed ? at.x : 0.0, placed ? at.y : 0.0, placed ? at.z : 0.0));
    return found;
}
// Each tick: ease the stick toward the gear held.
void cabinStickTick() {
    using namespace wb::probe;
    static double fwd = 0, right = 0;
    static uint64_t last = 0;
    const uint64_t now = GetTickCount64();
    const double dt = std::clamp((now - last) / 1000.0, 0.0, 0.1);
    last = now;
    int gear = g_heldGearNo.load();
    if (gear == -2) gear = g_gearShown.load() == -2 ? -1 : g_gearShown.load();
    const auto spot = wb::cabin::stickSpot(gear, g_forwardGears.load());
    const double tgtF = spot.row * 13.0, tgtR = spot.col * 9.0;
    // Through neutral: across only while near the middle row, as in a gate.
    const double k = 1.0 - std::exp(-dt / 0.05);
    const bool across = std::fabs(tgtR - right) > 0.5;
    if (across && std::fabs(fwd) > 2.0) fwd += (0.0 - fwd) * k;
    else { right += (tgtR - right) * k; if (!across || std::fabs(fwd) <= 2.0) fwd += (tgtF - fwd) * k; }
    g_stickForward.store(static_cast<float>(fwd));
    g_stickRight.store(static_cast<float>(right));
}

void cabinWheelTick(Natives& n, const Entity& veh) {
    using namespace cabin_state;
    {   // the rain, for wet roads (SimFeel.h)
        static uint64_t rainAt = 0;
        static int rainLogged = -1;
        const uint64_t t = GetTickCount64();
        constexpr uint64_t kRainLevel = 0x3ECFDDB46CE4A0B3ull;
        if (t - rainAt >= 1000 && n.has(kRainLevel)) {
            rainAt = t;
            float rain = 0;
            if (uint64_t* r = n.run(kRainLevel, {})) std::memcpy(&rain, r, sizeof(rain));
            if (std::isfinite(rain)) {
                g_rain.store(std::clamp(rain, 0.0f, 1.0f));
                const int tenth = static_cast<int>(std::lround(std::clamp(rain, 0.0f, 1.0f) * 10));
                if (tenth != rainLogged) { rainLogged = tenth; log(fmt(L"Weather: rain %d%%.", tenth * 10)); }
            }
        }
    }
    wb::probe::g_wheelApply.store(g_cfg.cabinWheel, std::memory_order_relaxed);
    if (!g_cfg.cabinStick) wb::probe::stickClear();
    else cabinStickTick();
    if ((!g_cfg.cabinWheel && !g_cfg.cabinStick) || !veh.valid()) {
        wb::probe::g_wheelRec = 0;
        wb::probe::stickClear();
        cabin_state::veh = {};
        return;
    }
    const uint64_t now = GetTickCount64();
    if (!(veh == cabin_state::veh)) { cabin_state::veh = veh; vehAt = now; wb::probe::g_wheelRec = 0; wb::probe::stickClear(); return; }
    if (wb::probe::g_wheelRec.load() || now - vehAt < 1500 || vehAt == 0) {
        if (wb::probe::g_wheelRec.load() && now >= report) {
            report = now + 10000;
            const auto& l = wb::probe::g_wheelLearn;
            log(fmt(L"Cabin wheel: %llu poses seen, %llu set to the real wheel (%.0f deg now); %ls. Most turned: real wheel %.0f%% of its lock, the game's own wheel %.1f deg from rest.",
                    static_cast<unsigned long long>(wb::probe::g_wheelSeen.load()), static_cast<unsigned long long>(wb::probe::g_wheelSet.load()),
                    wb::probe::g_wheelDeg.load(), l.ready() ? L"learned" : l.haveRest ? L"turn the wheel to teach its axis" : L"hold the wheel straight to learn its rest",
                    l.maxSteer * 100.0, l.maxGameTurnDeg));
            if (wb::probe::g_stickRecs[0].load())
                log(fmt(L"Cabin gear stick: poses set %llu / %llu / %llu / %llu (0 = the game never poses that bone), tilt %.0f fwd %.0f right.",
                        static_cast<unsigned long long>(wb::probe::g_stickSet[0].load()), static_cast<unsigned long long>(wb::probe::g_stickSet[1].load()),
                        static_cast<unsigned long long>(wb::probe::g_stickSet[2].load()), static_cast<unsigned long long>(wb::probe::g_stickSet[3].load()),
                        wb::probe::g_stickForward.load(), wb::probe::g_stickRight.load()));
        }
        return;
    }
    vehAt = 0;   // one look per car
    if (!cabinWheelHook()) return;
    const auto& c = g_cockpit;
    const wb::cam::Vec eye = c.learned ? c.learnedEye : wb::cam::Vec{-0.35, -0.15, 0.75};
    const uintptr_t rec = cabinWheelRecord(n, veh, eye);
    while (wb::probe::g_wheelLock.test_and_set(std::memory_order_acquire)) {}
    wb::probe::g_wheelLearn = {};
    wb::probe::g_wheelReady.store(false);
    wb::probe::g_wheelLock.clear(std::memory_order_release);
    wb::probe::g_wheelSeen = 0; wb::probe::g_wheelSet = 0;
    wb::probe::g_wheelRec = g_cfg.cabinWheel ? rec : 0;
    if (g_cfg.cabinStick) {
        uintptr_t recs[wb::probe::kStickRecs]{};
        cabinStickRecords(n, veh, eye, rec, recs);
        for (int k = 0; k < wb::probe::kStickRecs; ++k) {
            wb::probe::g_stickRestOk[k].store(false);
            wb::probe::g_stickSet[k].store(0);
            wb::probe::g_stickRecs[k].store(recs[k]);
        }
    }
    report = now + 3000;
}

void cockpitTick(Natives& n, const Entity& veh, const Entity& ped) {
    Cockpit& c = g_cockpit;
    const Config::Camera& cfg = g_cfg.cam;
    const int mode = g_camMode.load();
    const uint64_t now = GetTickCount64();
    const double t = hudSeconds();
    const double dt = std::clamp(c.lastT > 0 ? t - c.lastT : 1.0 / 60.0, 0.0, 0.1);
    c.lastT = t;
    // Hand-back signals: the change camera button, the first-person key (F7).
    const int presses = g_camPresses.load();
    const bool pressed = presses != c.pressesSeen;
    c.pressesSeen = presses;
    const bool f7 = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
    const bool f7Edge = f7 && !c.f7Was;
    c.f7Was = f7;
    bool usable = cfg.enabled && veh.valid() && ped.valid() && !g_hudBlocked.load();
    if (usable && !c.veh.valid() && !cockpitNatives(n)) {
        if (!c.loggedMissing) { c.loggedMissing = true; log(L"Cockpit camera: this ViceHook lacks the game's camera calls; the game's cameras only."); }
        usable = false;
    }
    if (!usable) {
        if (c.cam >= 0 || c.veh.valid()) cockpitOff(n);
        if (g_track.open()) trackClose();
        return;
    }
    if (!(veh == c.veh)) {
        cockpitOff(n);
        c.veh = veh;
        c.seatSince = now;
        // This car model's eyes, learned before from the game's own first person.
        const std::wstring v = g_carModel ? iniString(L"Learned", cockpitEyeKey(g_carModel).c_str(), L"") : std::wstring();
        double x = 0, y = 0, z = 0, f = 0;
        if (!v.empty() && swscanf(v.c_str(), L"%lf %lf %lf %lf", &x, &y, &z, &f) == 4 && wb::cam::cabinEye({x,y,z}) && f > 10 && f < 130) {
            c.learnedEye = {x, y, z}; c.learnedFov = f; c.learned = true;
        } else if (g_carModel == kModelElegy) {
            // Recover only the verified pre-phone-fix Elegy sample on this test rig.
            const auto old = iniString(L"Learned", L"CockpitEye.D3A19CECE719C563", L"");
            if (old == std::wstring(L"-0.374 -0.186 0.754 43.4")) {
                c.learnedEye = {-0.374,-0.186,0.754}; c.learnedFov = 43.4; c.learned = true;
                log(L"Cockpit camera: recovered original Elegy first-person calibration.");
            }
        }
    }
    auto flag = [&](uint64_t id, std::initializer_list<uint64_t> args) {
        if (!n.has(id)) return false;
        uint64_t* r = n.run(id, args);
        return r && (r[0] & 0xFF) != 0;
    };
    // With a saved calibration, native mode requires no camera calls.
    if (mode == wb::cam::kGame && !cfg.takeOverGameFp && c.learned) {
        if (c.cam >= 0) cockpitHide(n);
        if (g_track.open()) trackClose();
        c.takeover.reset();
        return;
    }
    const bool needWorld = cfg.takeOverGameFp;
    float p[3]{};
    if ((needWorld || c.cam < 0) && !n.coords(veh, p)) { cockpitHide(n); return; }
    const wb::cam::Vec pos{p[0], p[1], p[2]};
    auto offset = [&](double x, double y, double z, wb::cam::Vec& out) {
        uint64_t a, b;
        vcells({x, y, z}, a, b);
        wb::cam::Vec w;
        if (!vecOf(n.run(kGetOffsetInWorld, {veh.a, veh.b, a, b}), w)) return false;
        out = w - pos;
        return true;
    };
    auto toCar = [&](const wb::cam::Vec& world, wb::cam::Vec& out) {
        uint64_t a, b;
        vcells(world, a, b);
        return vecOf(n.run(kGetOffsetGivenWorld, {veh.a, veh.b, a, b}), out);
    };
    wb::cam::Vec ax, fw, up;
    wb::cam::Basis car;
    if (needWorld && (!offset(1, 0, 0, ax) || !offset(0, 1, 0, fw) || !offset(0, 0, 1, up) || !wb::cam::squareUp(ax, fw, up, car))) {
        cockpitHide(n);
        return;
    }
    // The driver's eyes estimated from where they sit, over the first second
    // in the car (the sitting-down animation settles).
    if (!c.learned && (!c.eyeSet || !c.seatLogged)) {
        float q[3];
        wb::cam::Vec local;
        if (n.coords(ped, q) && toCar({q[0], q[1], q[2]}, local)) {
            bool plausible = false;
            c.seatEye = wb::cam::eyeFromSeat(local, plausible);
            c.eyeSet = true;
            if (now - c.seatSince >= 1000 && !c.seatLogged) {
                c.seatLogged = true;
                log(fmt(L"Cockpit camera: driver seat at %.2f, %.2f, %.2f m in the car%ls%ls.", local.x, local.y, local.z,
                        plausible ? L"" : L" (not a seat: using the usual place)",
                        c.learned ? L"; eyes learned from the game's first person" : L""));
            }
        }
        if (!c.eyeSet) return;
    }
    // The driver's eyes from their head bone, averaged over the second after
    // they sit down (the animation settles), then kept. The bone sits behind
    // and below the eyes: that offset is measured once in a car whose eyes
    // were learned from the game's own first person, and saved.
    {
        constexpr uint64_t kHeadBone = 21030;   // SKEL_HEAD in this game
        static wb::cam::Vec headToEye{0.0, 0.10, 0.07};
        static bool offsetRead = false;
        if (!offsetRead) {
            offsetRead = true;
            double x = 0, y = 0, z = 0;
            const std::wstring v = iniString(L"Learned", L"CockpitHeadToEye", L"");
            if (!v.empty() && swscanf(v.c_str(), L"%lf %lf %lf", &x, &y, &z) == 3 && std::fabs(x) < 0.3 && std::fabs(y) < 0.3 && std::fabs(z) < 0.3)
                headToEye = {x, y, z};
        }
        const uint64_t since = now - c.seatSince;
        if (!c.headLogged && since >= 500 && n.has(kGetPedBoneCoords)) {
            uint64_t oa, ob;
            vcells({0, 0, 0}, oa, ob);
            wb::cam::Vec w, local;
            if (vecOf(n.run(kGetPedBoneCoords, {ped.a, ped.b, kHeadBone, oa, ob}), w) && toCar(w, local) && wb::cam::cabinEye(local)) {
                const wb::cam::Vec e = local + headToEye;
                c.headEye = c.headSamples ? c.headEye + (e - c.headEye) * (1.0 / (c.headSamples + 1)) : e;
                ++c.headSamples;
                if (since >= 1500 && c.headSamples >= 3) {
                    c.headEyeSet = c.headLogged = true;
                    const wb::cam::Vec head = c.headEye - headToEye;
                    if (c.learned) {
                        // Measure the head-to-eyes offset here, for cars not learned.
                        const wb::cam::Vec d = c.learnedEye - head;
                        if (std::fabs(d.x) < 0.3 && std::fabs(d.y) < 0.3 && std::fabs(d.z) < 0.3) {
                            headToEye = d;
                            iniWrite(L"Learned", L"CockpitHeadToEye", fmt(L"%.3f %.3f %.3f", d.x, d.y, d.z).c_str(), iniFile().c_str());
                        }
                        log(fmt(L"Cockpit camera: head bone at %.3f %.3f %.3f; learned eyes %.3f from it (%.3f %.3f %.3f), saved for other cars.",
                                head.x, head.y, head.z, wb::cam::length(d), d.x, d.y, d.z));
                    } else {
                        log(fmt(L"Cockpit camera: eyes from the driver's head at %.3f %.3f %.3f (no first-person calibration needed).",
                                c.headEye.x, c.headEye.y, c.headEye.z));
                    }
                }
            }
        }
    }
    wb::cam::Vec eyeBase = c.learned ? c.learnedEye : c.headEyeSet ? c.headEye : c.seatEye;
    // The game's own first person, seen by where its camera is (only while
    // ours is off the screen, and only the game's own driving camera: not
    // the aiming camera or a cutscene's): learn this car's eyes and view from it.
    const bool aiming = flag(kIsAimCamActive, {});
    // The phone: with it out the game moves its camera to the driver's eyes
    // too (a test drive: two take-overs, each right after "Phone out."), so
    // it never counts as first person, and ours steps aside while it is out
    // and for a second after.
    if (g_phoneUp.load()) c.phoneAt = now;
    const bool phone = c.phoneAt && now - c.phoneAt < 1000;
    const bool gameView = (!n.has(kIsGameplayCamRendering) && !n.has(kIsCinematicCamRendering)) ||
                          flag(kIsGameplayCamRendering, {}) || flag(kIsCinematicCamRendering, {});
    bool gameFp = false;
    if (!c.rendering && !c.yielded && !aiming && !phone && gameView) {
        wb::cam::Vec camW, camL;
        if (n.has(kGetFinalCamCoord) && vecOf(n.run(kGetFinalCamCoord, {}), camW) && toCar(camW, camL)) {
            gameFp = wb::cam::driverView(camL, eyeBase, flag(kIsFirstPersonVehicleCam, {}));
            if (gameFp) {
                float fov = 0;
                if (n.has(kGetFinalCamFov)) { uint64_t* r = n.run(kGetFinalCamFov, {}); if (r) std::memcpy(&fov, r, sizeof(fov)); }
                if (std::isfinite(fov) && fov > 10 && fov < 130 && c.learner.add(camL, fov, dt)) {
                    const bool changed = !c.learned || wb::cam::length(c.learner.eye - c.learnedEye) > 0.01 || std::fabs(c.learner.fov - c.learnedFov) > 0.5;
                    eyeBase = c.learnedEye = c.learner.eye; c.learnedFov = c.learner.fov; c.learned = true;
                    if (changed && g_carModel) {
                        iniWrite(L"Learned", cockpitEyeKey(g_carModel).c_str(),
                                 fmt(L"%.3f %.3f %.3f %.1f", c.learnedEye.x, c.learnedEye.y, c.learnedEye.z, c.learnedFov).c_str(), iniFile().c_str());
                        log(fmt(L"Cockpit camera: this car's eyes from the game's first person: %.2f, %.2f, %.2f m, field of view %.1f (saved).",
                                c.learnedEye.x, c.learnedEye.y, c.learnedEye.z, c.learnedFov));
                    }
                }
            } else if (c.learner.done || c.learner.n) {
                c.learner.reset();   // learns again next time it shows (a new FOV in VODKA)
            }
        }
    }
    // Never combine partial eye samples across a phone call or a cut.
    if (!gameFp && !c.learner.done && c.learner.n) c.learner.reset();
    // Under ours: the game's own camera, if it can be read there. It tells
    // when the game's first person was switched off.
    bool underKnown = false, underAway = false;
    if (c.rendering && c.takeover.on && !c.underBlind && n.has(kGetGameplayCamCoord)) {
        wb::cam::Vec g, gl;
        if (vecOf(n.run(kGetGameplayCamCoord, {}), g)) {
            c.sameAsOurs = wb::cam::length(g - c.camWorld) < 0.002 ? c.sameAsOurs + dt : 0.0;
            if (c.sameAsOurs > 1.0) {
                c.underBlind = true;
                log(L"Cockpit camera: the game's camera can't be read under ours; F7 or the change camera button gives it back.");
            } else if (toCar(g, gl)) {
                underKnown = true;
                underAway = wb::cam::length(gl - eyeBase) > 0.8;
            }
        }
    }
    // Stay on the native camera until its position and FOV are stable.

    c.fpFor = gameFp ? c.fpFor + dt : 0.0;
    const bool fpReady = gameFp && c.learned && c.learner.done;
    const bool wasTakeover = c.takeover.on;
    if (pressed && mode==wb::cam::kGame) {
        c.takeover.on=false; c.takeover.seen=0; c.takeover.armed=false; c.takeover.away=0;
    }
    const bool takeover = c.takeover.step(cfg.takeOverGameFp, fpReady, mode != wb::cam::kGame, pressed || f7Edge, underKnown, underAway, dt);
    if (takeover != wasTakeover)
        log(takeover ? L"Cockpit camera: taking over the game's first person." : L"Cockpit camera: the game's first person back.");
    const int show = mode != wb::cam::kGame ? mode : (takeover ? (cfg.headTracking ? wb::cam::kTracked : wb::cam::kCockpit) : wb::cam::kGame);
    if (show != wb::cam::kTracked && g_track.open()) trackClose();
    if (show == wb::cam::kGame) { if (c.cam >= 0) cockpitHide(n); return; }
    // Aiming (a drive-by) or the phone: the game's own camera, then back.
    if (aiming || phone) {
        c.accel = {};
        c.track = {};
        if (g_track.open()) trackClose();
        if (c.rendering) {
            n.run(kRenderScriptCams, {0, 0, 0, 1, 0, 0});
            c.rendering = false;
            cockpitShowDriver(n);
        }
        return;
    }
    if (!c.learned && !c.headEyeSet) {
        // Finding the driver's eyes takes a second and a half after sitting down.
        if (pressed) log(L"Cockpit camera: finding the driver's eyes (a moment after sitting down).");
        if (c.cam >= 0) cockpitHide(n);
        return;
    }
    // The camera itself.
    if (c.cam >= 0 && (c.rotMode != cfg.rotTest || c.boneMode != cfg.headBoneTest)) cockpitHide(n);
    c.boneMode = cfg.headBoneTest;   // a pointed camera keeps pointing: make it again
    c.rotMode = cfg.rotTest;
    // Your Field of view, always; only taking over the game's own first person
    // keeps the view it learned from it (so the switch doesn't jump).
    const double fovNow = (c.takeover.on && c.learned) ? c.learnedFov : cfg.fov;
    if (c.cam < 0) {
        uint64_t a, b;
        vcells(pos, a, b);
        static const uint32_t kScripted = joaat("DEFAULT_SCRIPTED_CAMERA");
        uint64_t* r = n.run(kCreateCamWithParams, {kScripted, a, b, 0, 0, fcell(fovNow), 1, 2});
        const int cam = r ? static_cast<int>(static_cast<int32_t>(r[0] & 0xFFFFFFFF)) : -1;
        if (cam < 0 || (n.has(kDoesCamExist) && !flag(kDoesCamExist, {icell(cam)}))) {
            if (!c.loggedCreate) { c.loggedCreate = true; log(L"Cockpit camera: the game made no camera; the game's cameras only."); }
            return;
        }
        log(fmt(L"Cockpit camera: base %.3f %.3f %.3f, FOV %.1f, native calibration %d, head clip %d",
                eyeBase.x, eyeBase.y, eyeBase.z, fovNow, int(c.learned), int(cfg.hideHead)));
        c.cam = cam;
        c.rendering = c.yielded = false;
        log(fmt(L"Cockpit camera: camera %d made with vehicle-relative aim.", cam));
    }
    // The driver's head.
    const CamMotion& m = g_camMotion;
    const bool fresh = m.at > 0 && t - m.at < 0.3;
    const double vF = fresh ? m.vForward : 0.0;
    wb::cam::MotionInput in;
    in.dt = dt;
    in.speed = std::hypot(fresh ? m.vRight : 0.0, vF);
    in.vRight = fresh ? m.vRight : 0.0;
    in.vForward = vF;
    in.yawRate = fresh ? m.yawLeft : 0.0;
    in.accelForward = std::clamp(c.accel.step(m.at, vF, t), -15.0, 15.0);
    in.carRoll = wb::cam::toEuler(car).roll;
    const wb::cam::MotionConfig mc{cfg.driftLook / 100.0, cfg.lookAhead / 100.0, cfg.gForce / 100.0, cfg.horizon / 100.0, cfg.swing / 100.0,
                                   cfg.returnSpeed / 100.0, cfg.maxYaw};
    wb::cam::HeadPose hp = !cfg.headSwing ? wb::cam::HeadPose{} : c.head.step(in, mc);
    if (cfg.turnOnlyTest) hp.x = hp.y = hp.z = 0;
    c.behind += ((g_camLookBehind.load() ? 1.0 : 0.0) - c.behind) * (1.0 - std::exp(-dt / 0.06));
    wb::cam::HeadPose tp;
    if (show == wb::cam::kTracked && cfg.headTracking) {
        wb::cam::TrackPose got;
        const bool fresh2 = trackPoll(static_cast<int>(std::lround(cfg.port)), got);
        c.track.step(fresh2 ? &got : nullptr, dt, cfg.smooth);
        const wb::cam::TrackConfig tc{cfg.turn / 100.0, cfg.move / 100.0, cfg.smooth, cfg.invertYaw, cfg.invertPitch};
        tp = wb::cam::fromTrack(c.track.v, tc);
    } else {
        c.track = {};
    }
    const double yaw = hp.yaw + tp.yaw + 180.0 * c.behind;
    const wb::cam::Euler headAngles{hp.pitch + tp.pitch - cfg.lookDown, hp.roll + tp.roll, yaw};
    const wb::cam::Vec eye = eyeBase + wb::cam::Vec{cfg.seatSide / 100.0, cfg.seatForward / 100.0, cfg.seatHeight / 100.0} +
                             wb::cam::Vec{hp.x + tp.x, hp.y + tp.y, hp.z + tp.z};
    if (needWorld) c.camWorld = pos + wb::cam::apply(car, eye);
    uint64_t a, b;
    // Both points follow the vehicle automatically. Only update local changes.
    const auto target = cfg.swayOnlyTest ? wb::cam::aimTarget(eyeBase, wb::cam::Euler{-cfg.lookDown, 0, 0})
                                         : wb::cam::aimTarget(eye, headAngles);
    if (cfg.headBoneTest) {
        // The camera rides the driver's head: placed once, then only the head
        // is turned (ViceHook's bone turn, applied by the game every frame).
        // Every camera change from a script makes the roadside flicker.
        constexpr uint64_t kHead = 21030;   // SKEL_HEAD in this game
        auto boneWorld = [&](uint64_t tag, const wb::cam::Vec& off, wb::cam::Vec& w) {
            uint64_t oa, ob;
            vcells(off, oa, ob);
            return n.has(kGetPedBoneCoords) && vecOf(n.run(kGetPedBoneCoords, {ped.a, ped.b, tag, oa, ob}), w);
        };
        auto toCarL = [&](const wb::cam::Vec& w, wb::cam::Vec& l) {
            uint64_t wa, wb2;
            vcells(w, wa, wb2);
            return vecOf(n.run(kGetOffsetGivenWorld, {veh.a, veh.b, wa, wb2}), l);
        };
        auto boneAt = [&](const wb::cam::Vec& off, wb::cam::Vec& local) {
            wb::cam::Vec w;
            return boneWorld(kHead, off, w) && toCarL(w, local);
        };
        // Until the head faces forward: still in the car at the eyes.
        if (!c.rendering) {
            vcells(eye, a, b);
            n.run(kAttachCamToEntity, {icell(c.cam), veh.a, veh.b, a, b, 1});
            vcells(target, a, b);
            n.run(kPointCamAtEntity, {icell(c.cam), veh.a, veh.b, a, b, 1});
            c.attachedEye = eye;
            c.aimedTarget = target;
            c.onBone = false;
        }
        // Find the face's bones once: any bone tag whose place is just in
        // front of the head's centre (the tag names of this game aren't known).
        static std::vector<uint64_t> headBones;
        static uint64_t scanTag = 1;
        static bool scanDone = false, scanLogged = false;
        wb::cam::Vec headW, rootW;
        if (!scanDone && boneWorld(kHead, {}, headW) && boneWorld(0, {}, rootW)) {
            for (int i = 0; i < 1500 && scanTag <= 0xFFFF; ++i, ++scanTag) {
                wb::cam::Vec w;
                if (scanTag == kHead || !boneWorld(scanTag, {}, w)) continue;
                if (wb::cam::length(w - rootW) < 0.005) continue;               // not a bone of this ped
                if (wb::cam::length(w - headW) < 0.22) headBones.push_back(scanTag);
            }
            if (scanTag > 0xFFFF) scanDone = true;
        }
        if (scanDone && !scanLogged) {
            scanLogged = true;
            log(fmt(L"Cockpit camera: %d bones on the head found.", static_cast<int>(headBones.size())));
        }
        // Place on the head once it faces forward (within 25 degrees).
        wb::cam::Vec p0, px, py, pz;
        if (c.rendering && !c.onBone && scanDone && boneAt({0, 0, 0}, p0) && boneAt({1, 0, 0}, px) && boneAt({0, 1, 0}, py) && boneAt({0, 0, 1}, pz) &&
            wb::cam::cabinEye(p0) && wb::cam::length(p0 - eyeBase) < 0.35) {
            const wb::cam::Vec ax[3] = {px - p0, py - p0, pz - p0};
            int fk = 0, uk = 0;
            for (int i = 1; i < 3; ++i) {
                if (std::fabs(ax[i].y) > std::fabs(ax[fk].y)) fk = i;
                if (std::fabs(ax[i].z) > std::fabs(ax[uk].z)) uk = i;
            }
            const double fy = std::fabs(ax[fk].y) / std::max(1e-6, wb::cam::length(ax[fk]));
            if (fk != uk && fy > 0.9) {
                c.fwdAxis = fk; c.upAxis = uk; c.sideAxis = 3 - fk - uk;
                c.fwdSign = ax[fk].y > 0 ? 1 : -1;
                const int us = ax[uk].z > 0 ? 1 : -1;
                const wb::cam::Vec fwdL = ax[fk] * (1.0 / wb::cam::length(ax[fk])) * c.fwdSign;
                // The face: the head's bone furthest ahead along the head's forward.
                uint64_t face = 0; double best = 0.05;
                for (uint64_t tag : headBones) {
                    wb::cam::Vec w, l;
                    if (!boneWorld(tag, {}, w) || !toCarL(w, l)) continue;
                    const wb::cam::Vec d = l - p0;
                    const double ahead = wb::cam::dot(d, fwdL);
                    // Near the middle of the face (not an ear): mostly ahead.
                    if (ahead > best && wb::cam::length(d - fwdL * ahead) < 0.06) { best = ahead; face = tag; }
                }
                if (face) {
                    // From the head's centre through the face: turns with the head.
                    vcells({0, 0, 0}, a, b);
                    n.run(kAttachCamToPedBone, {icell(c.cam), ped.a, ped.b, kHead, a, b, 1});
                    vcells({0, 0, -best * std::tan(cfg.lookDown * wb::cam::kDeg)}, a, b);
                    n.run(kPointCamAtPedBone, {icell(c.cam), ped.a, ped.b, face, a, b, 1});
                    log(fmt(L"Cockpit camera: riding the head, looking through face bone %llu (%.2f m ahead).", static_cast<unsigned long long>(face), best));
                } else {
                    const wb::cam::Vec d = eye + wb::cam::Vec{0, 0, 0.04} - p0;
                    double o[3] = {wb::cam::dot(d, ax[0]), wb::cam::dot(d, ax[1]), wb::cam::dot(d, ax[2])};
                    for (double& v : o) v = std::clamp(v, -0.2, 0.2);
                    vcells({o[0], o[1], o[2]}, a, b);
                    n.run(kAttachCamToPedBone, {icell(c.cam), ped.a, ped.b, kHead, a, b, 1});
                    double t[3] = {0, 0, 0};
                    t[c.fwdAxis] = 20.0 * c.fwdSign;
                    t[c.upAxis] = -20.0 * std::tan(cfg.lookDown * wb::cam::kDeg) * us;
                    vcells({t[0], t[1], t[2]}, a, b);
                    n.run(kPointCamAtPedBone, {icell(c.cam), ped.a, ped.b, kHead, a, b, 1});
                    log(L"Cockpit camera: riding the head (no face bone: sways, but the view won't turn).");
                }
                c.bonePed = ped;
                c.onBone = true;
                c.yawEv = c.pitchEv = 0;
                c.yawFix = c.pitchFix = c.yawPinned = c.pitchPinned = 0;
            }
        }
        if (c.onBone) {
            // The gaze is ours: the driver's own animation turns the head too
            // (idle looks of 70 degrees and more), so measure where the head
            // points and correct the bone turn until it points at our aim.
            // Only the bone is turned; the camera is never touched.
            using Turn = BOOL (*)(Entity, int, float, float, float);
            static auto turn = proc<Turn>(GetModuleHandleW(L"ViceHook.dll"), "pedBoneRotationSet");
            const double yawAim = std::clamp(hp.yaw + tp.yaw, -75.0, 75.0);
            const double pitchAim = std::clamp(hp.pitch + tp.pitch, -20.0, 20.0);
            wb::cam::Vec h0, hf;
            double f[3] = {0, 0, 0};
            f[c.fwdAxis] = c.fwdSign;
            double lookYaw = 0, lookPitch = 0;
            const bool seen = boneAt({0, 0, 0}, h0) && boneAt({f[0], f[1], f[2]}, hf);
            if (seen) {
                const wb::cam::Vec v = hf - h0;
                lookYaw = std::atan2(-v.x, v.y) / wb::cam::kDeg;
                lookPitch = std::asin(std::clamp(v.z / std::max(1e-6, wb::cam::length(v)), -1.0, 1.0)) / wb::cam::kDeg;
                // Steer by the view itself (the rendered camera against the car;
                // this build gives those in radians), so the face bone being a
                // little off the head's middle doesn't tilt the view.
                constexpr uint64_t kFinalRotV = 0x7A22D9359FD97A42ull;
                wb::cam::Vec cr, vr;
                if (n.has(kFinalRotV) && n.has(kGetEntityRot) && vecOf(n.run(kFinalRotV, {2}), cr) && vecOf(n.run(kGetEntityRot, {veh.a, veh.b, 2}), vr)) {
                    static bool degrees = false;   // once any angle is past pi, these are degrees
                    if (std::fabs(cr.z) > 3.2 || std::fabs(vr.z) > 3.2) degrees = true;
                    const bool rad = !degrees;
                    const double u = rad ? 1.0 / wb::cam::kDeg : 1.0;
                    lookYaw = wb::cam::wrap180((cr.z - vr.z) * u);
                    lookPitch = (cr.x - vr.x) * u;
                }
                const double ey = wb::cam::wrap180(yawAim - lookYaw), ep = pitchAim - lookPitch;
                // A third of a second: steady, no chasing the animation's twitches.
                const double k = 1.0 - std::exp(-dt / 0.3);
                c.yawFix = std::clamp(c.yawFix + ey * k, -150.0, 150.0);
                c.pitchFix = std::clamp(c.pitchFix + ep * k, -60.0, 60.0);
                // Pinned at the limit and still far off: that turn goes the other way.
                c.yawPinned = (std::fabs(c.yawFix) > 149 && std::fabs(ey) > 20) ? c.yawPinned + dt : 0.0;
                c.pitchPinned = (std::fabs(c.pitchFix) > 59 && std::fabs(ep) > 10) ? c.pitchPinned + dt : 0.0;
                if (c.yawPinned > 0.5) { c.yawSign = -c.yawSign; c.yawFix = 0; c.yawPinned = 0; log(L"Cockpit camera: head turn left/right flipped."); }
                if (c.pitchPinned > 0.5) { c.pitchSign = -c.pitchSign; c.pitchFix = 0; c.pitchPinned = 0; log(L"Cockpit camera: head turn up/down flipped."); }
            }
            double r[3] = {0, 0, 0};
            r[c.upAxis] = c.yawFix * c.yawSign;
            r[c.sideAxis] = c.pitchFix * c.pitchSign;
            if (turn) turn(ped, int(kHead), float(r[0]), float(r[1]), float(r[2]));
            if (seen && now >= c.boneLog) {
                c.boneLog = now + 2000;
                constexpr uint64_t kFinalRot = 0x7A22D9359FD97A42ull;
                wb::cam::Vec cr, vr;
                const bool rots = n.has(kFinalRot) && n.has(kGetEntityRot) && vecOf(n.run(kFinalRot, {2}), cr) && vecOf(n.run(kGetEntityRot, {veh.a, veh.b, 2}), vr);
                log(fmt(L"Cockpit camera: gaze aim %.1f/%.1f, head looks %.1f/%.1f, correction %.1f/%.1f; camera rot z %.3f, car rot z %.3f (raw).",
                        yawAim, pitchAim, lookYaw, lookPitch, c.yawFix, c.pitchFix, rots ? cr.z : 0.0, rots ? vr.z : 0.0));
            }
        }
    } else if (cfg.rotTest) {
        // Placed once (or when the sway moves it); turned by its angle, from
        // the game's own angles for the car, so no convention of ours.
        if (!c.rendering || wb::cam::length(eye - c.attachedEye) > 0.0001) {
            vcells(eye, a, b);
            n.run(kAttachCamToEntity, {icell(c.cam), veh.a, veh.b, a, b, 1});
            c.attachedEye = eye;
        }
        wb::cam::Vec g;
        if (n.has(kGetEntityRot) && vecOf(n.run(kGetEntityRot, {veh.a, veh.b, 2}), g)) {
            vcells({g.x + headAngles.pitch, g.y + headAngles.roll, g.z + headAngles.yaw}, a, b);
            n.run(kSetCamRotation, {icell(c.cam), a, b, 2, 1});
        }
    } else if ((cfg.headSwing || (show == wb::cam::kTracked && cfg.headTracking)) && cfg.swingGlide >= 50 && c.rendering &&
               n.has(kSetCamActiveWithInterp)) {
        // Glide: set the spare camera up where the head is now (off screen, so
        // nothing on screen moves), then let the game glide to it. One glide
        // at a time; small changes wait for the next.
        // Head tracking follows your real head: glides of at most 100 ms keep it quick.
        const bool tracking = show == wb::cam::kTracked && cfg.headTracking;
        // Turning back to the road: shorter glides, so the camera adds little delay.
        // One glide length throughout: changing it as the head turns back made a
        // hitch at the switch (the aim-ahead already keeps the return quick).
        const double glide = tracking ? std::min(cfg.swingGlide, 100.0) : cfg.swingGlide;
        const uint64_t ms = static_cast<uint64_t>(std::lround(glide));
        // The head's speed, smoothed over about a tenth of a second.
        if (c.haveLast && dt > 0.001) {
            const double k = 1.0 - std::exp(-dt / 0.1);
            c.eyeVel = c.eyeVel + ((eye - c.lastEye) * (1.0 / dt) - c.eyeVel) * k;
            c.targetVel = c.targetVel + ((target - c.lastTarget) * (1.0 / dt) - c.targetVel) * k;
            c.tickMs += (dt * 1000.0 - c.tickMs) * 0.1;
        }
        c.lastEye = eye; c.lastTarget = target; c.haveLast = true;
        // Aim at where the head will be when this glide ends (at most a little
        // ahead), so the view keeps up instead of trailing by a glide.
        const double lead = static_cast<double>(ms) / 1000.0;
        auto capped = [](wb::cam::Vec v, double most) {
            const double l = wb::cam::length(v);
            return l > most ? v * (most / l) : v;
        };
        const wb::cam::Vec aimEye = eye + capped(c.eyeVel * lead, 0.04);
        const wb::cam::Vec aimTarget = target + capped(c.targetVel * lead, 1.2);
        const bool moved = wb::cam::length(aimEye - c.attachedEye) > 0.001 || wb::cam::length(aimTarget - c.aimedTarget) > 0.003;
        // The next glide starts just before this one ends (half a script tick
        // early), so there is no pause between them; the jump that leaves is
        // a few hundredths of a degree.
        const double early = std::clamp(c.tickMs * 0.6, 5.0, 40.0);
        if (moved && (!c.glideAt || static_cast<double>(now - c.glideAt) + early >= static_cast<double>(ms))) {
            if (c.spare < 0) {
                vcells(pos, a, b);
                static const uint32_t kScriptedCam = joaat("DEFAULT_SCRIPTED_CAMERA");
                uint64_t* r = n.run(kCreateCamWithParams, {kScriptedCam, a, b, 0, 0, fcell(fovNow), 0, 2});
                c.spare = r ? static_cast<int>(static_cast<int32_t>(r[0] & 0xFFFFFFFF)) : -1;
                if (c.spare >= 0 && n.has(kDoesCamExist) && !flag(kDoesCamExist, {icell(c.spare)})) c.spare = -1;
            }
            if (c.spare >= 0) {
                vcells(aimEye, a, b);
                n.run(kAttachCamToEntity, {icell(c.spare), veh.a, veh.b, a, b, 1});
                vcells(aimTarget, a, b);
                n.run(kPointCamAtEntity, {icell(c.spare), veh.a, veh.b, a, b, 1});
                n.run(kSetCamFov, {icell(c.spare), fcell(fovNow)});
                if (n.has(kSetCamNearClip))
                    n.run(kSetCamNearClip, {icell(c.spare), fcell(cfg.hideDriver ? 0.10 : wb::cam::nearClip(cfg.hideHead, yaw))});
                // No easing: back-to-back glides then join into one steady movement.
                n.run(kSetCamActiveWithInterp, {icell(c.spare), icell(c.cam), ms, 0, 0});
                std::swap(c.cam, c.spare);
                c.attachedEye = aimEye;
                c.aimedTarget = aimTarget;
                c.glideAt = now;
                if (!c.glideLogged) { c.glideLogged = true; log(fmt(L"Cockpit camera: %ls glides between two cameras (%llu ms).", tracking ? L"head tracking" : L"head swing", static_cast<unsigned long long>(ms))); }
            }
        }
    } else if (!c.rendering || wb::cam::length(eye - c.attachedEye) > 0.0001) {
        vcells(eye, a, b);
        n.run(kAttachCamToEntity, {icell(c.cam), veh.a, veh.b, a, b, 1});
        c.attachedEye = eye;
        if (!c.rendering || wb::cam::length(target - c.aimedTarget) > 0.0001) {
            vcells(target, a, b);
            n.run(kPointCamAtEntity, {icell(c.cam), veh.a, veh.b, a, b, 1});
            c.aimedTarget = target;
        }
    } else if (wb::cam::length(target - c.aimedTarget) > 0.0001) {
        vcells(target, a, b);
        n.run(kPointCamAtEntity, {icell(c.cam), veh.a, veh.b, a, b, 1});
        c.aimedTarget = target;
    }
    if (!c.rendering || c.appliedFov != fovNow) {
        n.run(kSetCamFov, {icell(c.cam), fcell(fovNow)});
        c.appliedFov = fovNow;
    }
    const double clip = cfg.hideDriver ? 0.10 : wb::cam::nearClip(cfg.hideHead, yaw);   // 5 cm cost depth precision (z-fighting)
    if ((!c.rendering || c.appliedClip != clip) && n.has(kSetCamNearClip)) {
        n.run(kSetCamNearClip, {icell(c.cam), fcell(clip)});
        c.appliedClip = clip;
        log(fmt(L"Cockpit camera: fixed near clip %.2f m, hide driver %d.", clip, int(cfg.hideDriver)));
    }
    // On screen: ours unless another camera (a cutscene, a mission shot)
    // takes it; then wait until the game's own camera is back.
    if (!c.rendering) {
        if (c.yielded && !gameView) return;   // the cutscene's camera still has the screen
        if (n.has(kSetCamActive)) n.run(kSetCamActive, {icell(c.cam), 1});
        n.run(kRenderScriptCams, {1, 0, 0, 1, 0, 0});
        if (c.yielded) log(L"Cockpit camera: back.");
        c.rendering = true;
        c.yielded = false;
        c.renderSince = now;
    } else if (n.has(kIsCamRendering) && now - c.renderSince > 1500 && !flag(kIsCamRendering, {icell(c.cam)}) &&
               (c.spare < 0 || !flag(kIsCamRendering, {icell(c.spare)}))) {
        c.rendering = false;
        c.yielded = true;
        cockpitShowDriver(n);
        log(L"Cockpit camera: another camera took the screen (a cutscene?); it waits for the game's camera.");
        return;
    }
    // Hide the driver: only while ours shows, and only a driver who was visible.
    if (c.hidPed.valid() && !(c.hidPed == ped)) cockpitShowDriver(n);
    if (cfg.hideDriver && !c.hidPed.valid() && n.has(kSetEntityVisible) && n.has(kIsEntityVisible)) {
        if (flag(kIsEntityVisible, {ped.a, ped.b})) {
            n.run(kSetEntityVisible, {ped.a, ped.b, 0});
            c.hidPed = ped;
            log(L"Cockpit camera: requested driver hide until return to game camera.");
        }
    } else if (!cfg.hideDriver && c.hidPed.valid()) {
        cockpitShowDriver(n);
    }
    // Research: does the game still count first person under ours (its own
    // head hiding follows that)? Logged once per take-over.
    if (c.takeover.on && !c.fpLogged && now - c.renderSince > 2000 && n.has(kIsFirstPersonActive)) {
        c.fpLogged = true;
        log(flag(kIsFirstPersonActive, {1, 1, 1}) ? L"Cockpit camera: the game still counts first person under ours."
                                                    : L"Cockpit camera: the game doesn't count first person under ours.");
    }
}

// Car functions from wheel buttons (script fiber). Toggles remember their
// state per car; getting into another car starts again from the game's state.
struct CarState {
    Entity veh;
    int lights = 0;               // 0 the game decides, 2 always on, 1 always off
    bool highBeam = false, flashing = false, beamSent = false;
    uint64_t beamAt = 0;
    bool left = false, right = false, hazards = false;
    float signalPeak = 0;         // furthest the wheel turned toward the signalled side
    bool interior = false, windowsDown = false;
    wb::Ignition ignition;
    bool loggedRpmDrop = false;
    bool doorOpen[6] = {};        // when the game cannot report a door
};
CarState g_car;
extern Entity g_stalledVeh;

const char* const kCarFnNames[kCarFnCount] = {
    "Headlights", "High beam", "Flash headlights", "Left indicator", "Right indicator", "Hazard lights",
    "Interior light", "Driver door", "Passenger door", "Hood", "Trunk", "Windows", "Engine on / off",
    "Cruise control", "Speed limiter",
};

// Dashboard lights: what the wheel buttons switched (the game does not
// report its own light state). Indicators blink at about 1.5 Hz.
double carLightValue(const std::string& v) {
    const CarState& c = g_car;
    const bool blink = (GetTickCount64() / 330) % 2 == 0;
    if (v == "indicator_left") return ((c.left || c.hazards) && blink) ? 1 : 0;
    if (v == "indicator_right") return ((c.right || c.hazards) && blink) ? 1 : 0;
    if (v == "headlights") return (c.lights == 2 || c.highBeam || c.flashing) ? 1 : 0;
    if (v == "high_beam") return (c.highBeam || c.flashing) ? 1 : 0;
    if (v == "engine_off") return (c.ignition.off || g_stalled.load()) ? 1 : 0;
    if (v == "cruise") return g_cruiseOn.load() ? 1 : 0;
    if (v == "limiter") return g_limiterOn.load() ? 1 : 0;
    if (v == "launch") return g_launchState.load() != 0 ? 1 : 0;
    if (v == "hazards") return c.hazards ? 1 : 0;
    return 0;
}

// Prior state is a hint for the pedal gate only. It cannot stop the car.
// Engine memory: per car, whether you left its engine off (true) or running
// (false), for the last 16 cars. -1 = not known.
struct EngineMemory { Entity veh; bool off; };
EngineMemory g_engineMem[16];
int g_engineMemNext = 0;
void rememberEngine(const Entity& veh, bool off) {
    if (!veh.valid()) return;
    for (auto& m : g_engineMem) if (m.veh == veh) { m.off = off; return; }
    g_engineMem[g_engineMemNext] = {veh, off};
    g_engineMemNext = (g_engineMemNext + 1) % 16;
}
int recallEngine(const Entity& veh) {
    for (const auto& m : g_engineMem) if (m.veh == veh) return m.off ? 1 : 0;
    return -1;
}

bool engineButtonOnly() {
    const int key = g_cfg.carButton[kFnEngine];
    if (!g_cfg.engineKeyOnly || key < 0 || !g_wheelConnected.load()) return false;
    const int slot = extraSlot(key);
    return key < 64 || hatName(key) || (slot >= 0 && !deviceName(g_extraName[slot]).empty());
}

// While you are getting into a car (before you sit, before the game turns
// the key by itself): a parked car (empty, standing, not one you left
// running) gets its engine set off with no auto start, so it waits for your
// Engine button instead of cranking for a moment and being stopped.
// The engine speed (rad/s) of the gearbox updating at `veh`'s position
// right now, from the getting-in watch; false if none is seen.
bool watchedEngine(Natives& n, const Entity& veh, float& engine) {
    float pos[3];
    if (!n.coords(veh, pos)) return false;
    WatchedGb copy[32];
    int count = 0;
    while (g_watchLock.test_and_set(std::memory_order_acquire)) {}
    count = g_watchCount;
    std::memcpy(copy, g_watch, sizeof(WatchedGb) * static_cast<size_t>(count));
    g_watchLock.clear(std::memory_order_release);
    const uint64_t now = GetTickCount64();
    bool seen = false;
    for (int i = 0; i < count; ++i) {
        if (ageMs(now, copy[i].seenAt) > 300) continue;
        float q[3];
        if (!wb::link::evalPath(g_link.mem, copy[i].regs, g_link.path, q) || wb::link::dist3(q, pos) > 1.5f) continue;
        engine = seen ? std::max(engine, copy[i].engine) : copy[i].engine;
        seen = true;
    }
    return seen;
}

void engineWhileEntering(Natives& n, const Entity& ped) {
    // While you get in, the car's gearbox (found through the car link)
    // already reports its engine: about 100 rad/s idling, 0 when off (measured
    // 2026-12-19). Running: left on. Off: held off before you sit, so the game
    // does not turn the key; it waits for your Engine button. No reading in
    // 0.8 s, or a moving car: left as the game has it.
    static Entity handled, watching;
    static uint64_t watchSince = 0, zeroSince = 0;
    const bool can = engineButtonOnly() && n.engineControl && !g_wheelPaused.load() &&
                     n.has(kGetVehiclePedIsEntering) && g_link.path.valid() && g_thunkRegs.load();
    const Entity veh = can ? n.vehicleEntering(ped) : Entity{};
    if (!veh.valid() || veh == handled) {
        if (!veh.valid()) handled = {};
        if (watching.valid()) { watching = {}; g_engineWatch.fetch_sub(1); }
        return;
    }
    const uint64_t now = GetTickCount64();
    if (!(veh == watching)) {
        if (watching.valid()) g_engineWatch.fetch_sub(1);
        watching = veh;
        watchSince = now;
        zeroSince = 0;
        while (g_watchLock.test_and_set(std::memory_order_acquire)) {}
        g_watchCount = 0;   // start clean for this car
        g_watchLock.clear(std::memory_order_release);
        g_engineWatch.fetch_add(1);
        return;
    }
    auto done = [&] { handled = veh; watching = {}; g_engineWatch.fetch_sub(1); };
    if (std::fabs(n.speed(veh)) > 0.5f) { done(); return; }           // moving: a carjack, left alone
    float engine = -1.0f;
    if (!watchedEngine(n, veh, engine)) {
        if (now - watchSince > 800) done();                            // no reading: left as it is
        return;
    }
    if (engine > 30.0f) {
        done();
        rememberEngine(veh, false);
        log(fmt(L"Getting in: engine running (%.0f rad/s), left on.", engine));
        return;
    }
    if (!zeroSince) zeroSince = now;
    if (now - zeroSince >= 200) {                                      // off for a few readings
        done();
        n.engineOn(veh, false, true, true);
        rememberEngine(veh, true);
        log(L"Getting in: engine off; it stays off until the Engine button.");
    }
}

// Engine probe (research, changes nothing): from the moment you start
// getting into a car until 2 s after you sit, logs the engine speed its
// gearbox reports (found through the car link), about every 100 ms. Tells
// how a running and a parked car look before and after you sit.
void engineProbe(Natives& n, const Entity& ped, const Entity& seatedIn) {
    static Entity car;
    static uint64_t startAt = 0, seatedAt = 0, lastLog = 0;
    static std::wstring line;
    const uint64_t now = GetTickCount64();
    auto finish = [&](const wchar_t* why) {
        if (car.valid() && !line.empty()) log(L"Engine probe: " + line + L" (" + why + L").");
        car = {};
        line.clear();
        seatedAt = 0;
        g_watchOn.store(false);
        while (g_watchLock.test_and_set(std::memory_order_acquire)) {}
        g_watchCount = 0;
        g_watchLock.clear(std::memory_order_release);
    };
    if (!g_link.path.valid() || !g_thunkRegs.load() || !n.has(kGetVehiclePedIsEntering)) return;
    if (!car.valid()) {
        const Entity e = seatedIn.valid() ? Entity{} : n.vehicleEntering(ped);
        if (!e.valid()) return;
        car = e;
        startAt = now;
        lastLog = 0;
        {
            uint64_t model = 0;
            if (n.has(kGetEntityModel)) { uint64_t* r = n.run(kGetEntityModel, {e.a, e.b}); if (r) model = r[0]; }
            line = fmt(L"car %016llX entering", static_cast<unsigned long long>(model));
        }
        g_watchOn.store(true);
        return;
    }
    if (seatedIn.valid() && !seatedAt) { seatedAt = now; line += fmt(L" | SAT at +%.1fs", (now - startAt) / 1000.0); }
    // Between the last frame of getting in and the first of sitting, neither
    // may show: only a second without either ends it.
    static uint64_t lostAt = 0;
    if (!seatedIn.valid() && !n.vehicleEntering(ped).valid()) {
        if (!lostAt) lostAt = now;
        else if (now - lostAt > 1000) { lostAt = 0; finish(L"stopped getting in"); return; }
    } else {
        lostAt = 0;
    }
    if (seatedAt && now - seatedAt > 2000) { finish(L"2 s after sitting"); return; }
    if (now - startAt > 8000) { finish(L"8 s"); return; }
    if (now - lastLog < 100) return;
    lastLog = now;
    float pos[3];
    if (!n.coords(car, pos)) return;
    WatchedGb copy[32];
    int count = 0;
    while (g_watchLock.test_and_set(std::memory_order_acquire)) {}
    count = g_watchCount;
    std::memcpy(copy, g_watch, sizeof(WatchedGb) * static_cast<size_t>(count));
    g_watchLock.clear(std::memory_order_release);
    std::wstring at;
    for (int i = 0; i < count; ++i) {
        if (ageMs(now, copy[i].seenAt) > 300) continue;
        float q[3];
        if (!wb::link::evalPath(g_link.mem, copy[i].regs, g_link.path, q) || wb::link::dist3(q, pos) > 1.5f) continue;
        at += fmt(L"%ls%.0f", at.empty() ? L"" : L"/", copy[i].engine);
    }
    line += fmt(L" +%.1fs:%ls", (now - startAt) / 1000.0, at.empty() ? L"-" : at.c_str());
}

void carFunctions(Natives& n, const Entity& veh, float speed) {
    CarState& c = g_car;
    const uint64_t tNow = GetTickCount64();
    const bool newSeat = !g_driving.load() || !(c.veh == veh);
    if (newSeat) {
        static uint64_t nextSession = 0;
        if (!(c.veh == veh)) {
            if (g_driving.load()) rememberEngine(c.veh, c.ignition.off);
            c = {};
            c.veh = veh;
        }
        // Includes same-car re-entry and a reload while already seated.
        c.ignition.enter(tNow, recallEngine(veh) == 1);
        c.loggedRpmDrop = false;
        g_driverSession.store(++nextSession);
        log(fmt(L"Ignition: driver seated, observing only. Engine key %d, remembered off %d.",
                g_cfg.carButton[kFnEngine], static_cast<int>(c.ignition.rememberedOff)));
    }
    const uint32_t pressed = g_carFnPressed.exchange(0);
    const uint32_t held = g_carFnHeld.load();
    auto on = [](bool b) -> uint64_t { return b ? 1u : 0u; };
    auto press = [pressed](CarFn f) { return ((pressed >> f) & 1) != 0; };

    if (press(kFnHeadlights)) {
        c.lights = c.lights == 0 ? 2 : c.lights == 2 ? 1 : 0;
        if (c.lights == 1) c.highBeam = false;  // headlights off takes the high beam too
        n.vehicle(kSetVehicleLights, veh, {static_cast<uint64_t>(c.lights)});
    }
    if (press(kFnHighBeam)) {
        c.highBeam = !c.highBeam;
    }
    // Flash: high beam while the button is held.
    c.flashing = ((held >> kFnFlash) & 1) != 0;
    // The game's own light handling for the player's car switches the high
    // beam back off within a second (and in auto mode by day it keeps the
    // headlights off, which takes the high beam with them). So while it's
    // wanted, the headlights are forced on and the high beam is re-applied a
    // few times a second; when it ends, the headlights go back to the chosen mode.
    const bool beam = c.highBeam || c.flashing;
    const uint64_t now = GetTickCount64();
    if (beam != c.beamSent || (beam && now - c.beamAt >= 250)) {
        if (beam) n.vehicle(kSetVehicleLights, veh, {2});
        else if (c.beamSent) n.vehicle(kSetVehicleLights, veh, {static_cast<uint64_t>(c.lights)});
        n.vehicle(kSetVehicleFullbeam, veh, {on(beam)});
        c.beamSent = beam;
        c.beamAt = now;
    }
    // Indicators: one side cancels the other; hazards light both.
    const uint64_t leftId = g_cfg.swapIndicators ? 0 : 1, rightId = g_cfg.swapIndicators ? 1 : 0;
    bool signals = false;
    if (press(kFnIndicatorLeft)) { c.left = !c.left; if (c.left) c.right = false; c.hazards = false; signals = true; }
    if (press(kFnIndicatorRight)) { c.right = !c.right; if (c.right) c.left = false; c.hazards = false; signals = true; }
    if (press(kFnHazards)) { c.hazards = !c.hazards; c.left = c.right = false; signals = true; }
    // Self-cancelling, as the game does it: once the wheel has turned toward
    // the signalled side (about 70 degrees on a 900-degree wheel) and comes
    // back near the middle, the signal goes off - on the car and on the
    // speedometer, which used to stay lit.
    if (signals) c.signalPeak = 0;
    if ((c.left || c.right) && !c.hazards) {
        const float toward = (c.left ? -1.0f : 1.0f) * g_steerNorm.load();
        c.signalPeak = std::max(c.signalPeak, toward);
        if (c.signalPeak >= 0.15f && std::fabs(g_steerNorm.load()) < 0.04f) {
            c.left = c.right = false;
            c.signalPeak = 0;
            signals = true;
        }
    }
    if (signals) {
        n.vehicle(kSetVehicleIndicatorLights, veh, {leftId, on(c.left || c.hazards)});
        n.vehicle(kSetVehicleIndicatorLights, veh, {rightId, on(c.right || c.hazards)});
    }
    if (press(kFnInteriorLight)) { c.interior = !c.interior; n.vehicle(kSetVehicleInteriorlight, veh, {on(c.interior)}); }
    // Doors: 0 driver, 1 passenger, 4 hood, 5 trunk.
    const struct { CarFn fn; int door; } doors[] = {
        {kFnDriverDoor, 0}, {kFnPassengerDoor, 1}, {kFnHood, 4}, {kFnTrunk, 5}};
    for (const auto& d : doors) {
        if (!press(d.fn)) continue;
        const bool open = n.has(kIsVehicleDoorFullyOpen) ? n.doorOpen(veh, d.door) : c.doorOpen[d.door];
        if (open) n.vehicle(kSetVehicleDoorShut, veh, {static_cast<uint64_t>(d.door), 0});
        else n.vehicle(kSetVehicleDoorOpen, veh, {static_cast<uint64_t>(d.door), 0, 0});
        c.doorOpen[d.door] = !open;
    }
    if (press(kFnWindows)) {
        c.windowsDown = !c.windowsDown;
        if (c.windowsDown) n.vehicle(kRollDownWindows, veh, {});
        else for (uint64_t w = 0; w < 4; ++w) n.vehicle(kRollUpWindow, veh, {w});
    }
    const uint64_t session = g_driverSession.load();
    const bool keyDown = g_engineHeld.load() == session && g_wheelConnected.load() &&
                         !g_menuOpenNow.load() && !g_wheelPaused.load();
    bool keyPress = g_enginePress.exchange(0) == session && n.engineControl &&
                    !g_menuOpenNow.load() && g_wheelConnected.load();
    // Clutch interlock: a manual car in gear only cranks with the clutch
    // down. Starting in gear with the clutch up let the car crawl off a
    // hill during the start grace, which no real car does.
    {
        static uint64_t toldAt = 0;
        const bool notRunning = g_stalled.load() || c.ignition.off || g_engineRadS.load() < 30.f;
        if (keyPress && notRunning && g_manualActive.load() && g_hasClutch.load() && !g_neutral.load() &&
            g_clutchPct.load() < 90) {
            keyPress = false;
            if (tNow - toldAt > 1500) {
                toldAt = tNow;
                if (g_cfg.drivingTips) toast("CLUTCH IN TO START  /  Or shift to neutral");
                log(L"Engine button: in gear with the clutch up; clutch in or neutral to start.");
            }
        }
    }
    const bool stationary = std::fabs(speed) < 0.4f;
    const bool keyOnly = engineButtonOnly() && n.engineControl && !g_wheelPaused.load();
    const uint64_t stamp = g_playerGbPub.load() && !g_wheelPaused.load() ? g_revsAt.load() : 0;
    const float revs = g_engineRadS.load();
    auto& ignition = c.ignition;
    const bool wasRunning = ignition.runningSeen;
    const bool wasOff = ignition.off;
    const auto action = ignition.tick(tNow, stamp, revs, stationary, g_stalled.load(), keyPress, keyDown,
                                      keyPress && g_engineWake.load());
    if (action == wb::EngineAction::Start) {
        n.engineOn(veh, true, false, false);
        g_stalled.store(false);
        g_stalledVeh = {};
        log(L"Engine button: start requested.");
    } else if (action == wb::EngineAction::Stop) {
        n.engineOn(veh, false, false, true);
        log(fmt(L"Engine button: stop requested, %.0f rad/s, %llu ms after seating.",
            revs, static_cast<unsigned long long>(tNow - ignition.entered)));
    } else if (action == wb::EngineAction::HoldToStop) {
        log(L"Ignition: protected press, hold Engine for half a second to stop.");
        toast("Hold Engine for half a second to stop");
    } else if (keyPress) {
        log(L"Engine button: no change while starting or waiting for RPM.");
    }
    if (!wasRunning && ignition.runningSeen)
        log(fmt(L"Ignition: running at %.0f rad/s, no automatic shutdown.", revs));
    if (!wasOff && ignition.off && action == wb::EngineAction::None)
        log(L"Ignition: parked, zero RPM confirmed. No engine command sent.");
    if (!c.loggedRpmDrop && ignition.runningSeen && !ignition.stopped && !ignition.started &&
        !g_stalled.load() && tNow - ignition.entered < 5000 && ignition.zeroAt &&
        ignition.lastZero >= ignition.zeroAt + 150) {
        c.loggedRpmDrop = true;
        log(L"Ignition: RPM fell to zero after entry. No stop command from Wheel Bridge.");
    }
    g_ignitionBlock.store(ignition.blockPedal(tNow, keyOnly, stationary, g_stalled.load()));
    // An engine that is off (confirmed at zero revs, or stopped with the
    // button) is kept off with no auto start, so the game does not turn the
    // key by itself (issue #6 log: "parked, zero RPM confirmed", then running
    // 3 s later with no press). Only while it is really off: once it runs,
    // whatever started it, it is left running.
    {
        static uint64_t lastForce = 0;
        const bool off = ignition.off || g_stalled.load();
        if (keyOnly && off && action == wb::EngineAction::None && !ignition.started && tNow - lastForce > 300) {
            lastForce = tNow;
            n.engineOn(veh, false, true, true);
        }
    }
    // Assist messages (the wheel thread switches them; shown from here).
    {
        static bool cruiseWas = false, limiterWas = false;
        static int launchWas = 0;
        const bool mph = g_cfg.hud.mph;
        char text[64];
        const bool cruise = g_cruiseOn.load();
        if (cruise != cruiseWas) {
            cruiseWas = cruise;
            const double v = g_cruiseKmh.load() / (mph ? 1.609344 : 1.0);
            if (cruise) std::snprintf(text, sizeof(text), "Cruise control %.0f %s", v, mph ? "mph" : "km/h");
            else std::snprintf(text, sizeof(text), "Cruise control off");
            cabinNotice(text);
        }
        const bool limiter = g_limiterOn.load();
        if (limiter != limiterWas) {
            limiterWas = limiter;
            const double v = g_cfg.gear.limiterKmh / (mph ? 1.609344 : 1.0);
            if (limiter) std::snprintf(text, sizeof(text), "Speed limiter %.0f %s", v, mph ? "mph" : "km/h");
            else std::snprintf(text, sizeof(text), "Speed limiter off");
            cabinNotice(text);
        }
        const int launch = g_launchState.load();
        if (launch != launchWas) {
            if (launch == 1) cabinNotice("Launch control armed");
            launchWas = launch;
        }
    }
    static bool tipShown = false;
    if (!tipShown && g_cfg.engineKeyOnly && g_cfg.carButton[kFnEngine] < 0 && tNow - ignition.entered > 1500) {
        tipShown = true;
        if (g_cfg.drivingTips) toast("Tip: set an Engine on / off button (Button mapping > Car buttons) to start cars with it");
    }
}

// The model reads the chassis forward vector, never writes car position or
// velocity. Reversing changes the direction of gravity relative to the gear.
double launchGrade(Natives& n,const Entity& veh,double unavailable=0) {
    if(!n.has(kGetOffsetInWorld)) return unavailable;
    uint64_t a,b;
    wb::cam::Vec front,back;
    vcells({0,.5,0},a,b);
    if(!vecOf(n.run(kGetOffsetInWorld,{veh.a,veh.b,a,b}),front))return unavailable;
    vcells({0,-.5,0},a,b);
    if(!vecOf(n.run(kGetOffsetInWorld,{veh.a,veh.b,a,b}),back))return unavailable;
    return wb::city::grade(front.x-back.x,front.y-back.y,front.z-back.z);
}
Entity g_stalledVeh;
// Hill roll (HillPhysics.h): with the clutch in on a slope the car rolls
// back down. Only the forward part of the car's velocity is written; the
// game keeps the rest. Never on the brake, handbrake, in the air or a menu.
void rollTick(Natives& n,const Entity& veh,float speed,uint64_t now=GetTickCount64()) {
    static wb::hill::Roll roll;
    static uint64_t last=0,gradeAt=0,loggedAt=0;
    static double slope=0;
    const double dt=last&&now>last?(now-last)*.001:0;
    last=now;
    const bool known=g_driving.load() && g_car.veh==veh && g_roadCar.load() && n.has(kGetOffsetInWorld) &&
        !g_airborne.load() && std::isfinite(speed) && std::abs(speed)<9;
    if(known && (!gradeAt || now-gradeAt>=100)) {
        const double sample=launchGrade(n,veh,NAN);
        if(std::isfinite(sample)) {slope=gradeAt?.7*slope+.3*sample:sample;gradeAt=now;}
    }
    if(!known) {gradeAt=0;slope=0;}
    g_rollGrade.store(float(slope));
    const bool want=known && g_cfg.gear.hillRoll && g_manualActive.load() && n.has(kSetEntityVelocity) &&
        n.dynamics && !g_wheelPaused.load() && !g_menuOpen && !g_hudBlocked.load() && !g_calibrating.load() &&
        (g_clutchIn.load() || g_neutral.load()) && g_padBrake.load()<.05f && ageMs(now,g_handbrakeAt.load())>=150;
    float lx=0,ly=0,lz=0;
    const bool haveVel=g_driving.load() && g_car.veh==veh && n.dynamics && n.localVelocity(veh,lx,ly,lz);
    if(haveVel){g_forwardMs.store(ly);g_forwardAt.store(now);}
    if(want && !haveVel) {roll.step(false,0,0,dt);return;}
    const double target=roll.step(want,slope,ly,dt);
    if(!std::isfinite(target)) return;
    // The car's forward axis in the world, from two points one metre apart.
    uint64_t a,b;
    wb::cam::Vec front,back,vel;
    vcells({0,.5,0},a,b);
    if(!vecOf(n.run(kGetOffsetInWorld,{veh.a,veh.b,a,b}),front)) return;
    vcells({0,-.5,0},a,b);
    if(!vecOf(n.run(kGetOffsetInWorld,{veh.a,veh.b,a,b}),back)) return;
    if(!vecOf(n.run(kGetEntitySpeedVector,{veh.a,veh.b,0}),vel)) return;
    const wb::cam::Vec fwd{front.x-back.x,front.y-back.y,front.z-back.z};
    const double len=std::sqrt(fwd.x*fwd.x+fwd.y*fwd.y+fwd.z*fwd.z);
    if(!(len>.9&&len<1.1)) return;
    const double add=target-ly;
    vcells({vel.x+fwd.x/len*add,vel.y+fwd.y/len*add,vel.z+fwd.z/len*add},a,b);
    n.run(kSetEntityVelocity,{veh.a,veh.b,a,b});
    if(now-loggedAt>5000){loggedAt=now;log(fmt(L"Hill roll: slope %+.1f%%, rolling %.1f m/s.",slope*100,target));}
}

// Clutch shock, the car's side: a short fore-and-aft lurch that dies away,
// added to the car's speed as the change since last tick.
void clutchShockTick(Natives& n,const Entity& veh,uint64_t now=GetTickCount64()) {
    static uint64_t seen=0;
    static double prev=0;
    const uint64_t at=g_shockAt.load();
    if(!at || now-at>650 || !g_driving.load() || !(g_car.veh==veh) || !n.has(kSetEntityVelocity) || !n.has(kGetOffsetInWorld)) {prev=0;return;}
    if(at!=seen){seen=at;prev=0;}
    const double o=wb::shock::lurch(g_shockMag.load(),(now-at)/1000.0);
    const double add=o-prev;
    prev=o;
    if(std::fabs(add)<1e-4) return;
    uint64_t a,b;
    wb::cam::Vec front,back,vel;
    vcells({0,.5,0},a,b);
    if(!vecOf(n.run(kGetOffsetInWorld,{veh.a,veh.b,a,b}),front)) return;
    vcells({0,-.5,0},a,b);
    if(!vecOf(n.run(kGetOffsetInWorld,{veh.a,veh.b,a,b}),back)) return;
    if(!vecOf(n.run(kGetEntitySpeedVector,{veh.a,veh.b,0}),vel)) return;
    const wb::cam::Vec fwd{front.x-back.x,front.y-back.y,front.z-back.z};
    const double len=std::sqrt(fwd.x*fwd.x+fwd.y*fwd.y+fwd.z*fwd.z);
    if(!(len>.9&&len<1.1)) return;
    vcells({vel.x+fwd.x/len*add,vel.y+fwd.y/len*add,vel.z+fwd.z/len*add},a,b);
    n.run(kSetEntityVelocity,{veh.a,veh.b,a,b});
}

void stallLogic(Natives& n,const Entity& veh,float speed,uint64_t now=GetTickCount64()) {
    static wb::city::Load load;
    static uint8_t* gearbox=nullptr;
    static uint64_t foundAt=0,gradeAt=0,lastWarning=0,session=0,restartAt=0;
    static double slope=0;
    static bool pedalArmed=false,seenRunning=false,attempt=false;
    auto clear=[](){load.reset();g_lugWarning=0;};
    auto gb=g_playerGbPub.load();
    auto driver=g_driverSession.load();
    if(!g_driving.load() || !(g_car.veh==veh) || gearbox!=gb || session!=driver) {
        gearbox=gb;session=driver;foundAt=now;gradeAt=0;slope=0;g_hillGrade=0;
        attempt=false;seenRunning=false;restartAt=0;pedalArmed=false;clear();return;
    }
    const auto pedals=g_pedalsAt.load();
    const bool safe=n.engineControl && g_wheelConnected.load() && !g_wheelPaused.load() &&
        !g_calibrating.load() && !g_menuUiNow.load() && !g_menuOpen && !g_hudBlocked.load() &&
        pedals && ageMs(now,pedals)<=250 && std::isfinite(speed);
    if(!safe) {clear();g_hillGrade=0;gradeAt=0;pedalArmed=false;return;}
    const double clutch=g_clutchPct.load()/100.,gas=g_padThrottle.load();
    if(g_stalled.load()) {
        // A fresh press is needed. Disabling stall simulation after a stall
        // must not trap the car in the stalled state. Never start on a toggle.
        clear();attempt=false;restartAt=now;
        if(engineButtonOnly()){pedalArmed=false;return;}
        if(gas<.08)pedalArmed=true;
        // Armed once the throttle has been released after the stall. Gas
        // with the clutch up keeps it armed and says why it won't start, so
        // pressing the clutch with the gas still down then starts it.
        if(pedalArmed && gas>.30) {
            if(clutch>=.90 || g_neutral.load() || !g_manualActive.load()) {
                pedalArmed=false;
                n.engineOn(veh,true,false,false);g_stalled=false;g_stalledVeh={};
                log(L"Engine restarted with pedal.");
            } else if(now-lastWarning>2500) {
                lastWarning=now;
                if (g_cfg.drivingTips) toast("CLUTCH IN TO START  /  Or shift to neutral");
            }
        }
        return;
    }
    const int gear=g_heldGearNo.load();
    const auto& ig=g_car.ignition;
    const double rad=g_engineRadS.load();
    // Letting the clutch out in gear while the engine is still cranking
    // drags the starter down: the engine doesn't catch.
    if(g_cfg.gear.stall && g_roadCar.load() && gb && g_manualActive.load() && g_hasClutch.load() &&
       !g_neutral.load() && gear>=0 && ig.started && ageMs(now,ig.started)<4000 && std::isfinite(rad) && rad<30 &&
       clutch<.60 && !g_clutchIn.load()) {
        n.engineOn(veh,false,true,true);
        g_stalled=true;g_stalledVeh=veh;pedalArmed=false;restartAt=now;
        log(fmt(L"Engine didn't catch: clutch let out in gear %d while cranking (clutch %.0f%%).",gear,clutch*100));
        if (g_cfg.drivingTips) toast("DIDN'T START  /  Keep the clutch in until it runs");
        clear();
        return;
    }
    if(!g_roadCar.load() || !gb || !g_manualActive.load() || !g_hasClutch.load() || ig.off || ig.stopped ||
       g_airborne.load() || !std::isfinite(rad) || ageMs(now,g_revsAt.load())>=300 ||
       // The start grace only holds while the clutch is down or in neutral:
       // letting the clutch out during it is a launch like any other.
       (((ig.started && ageMs(now,ig.started)<1500) || (restartAt && ageMs(now,restartAt)<1500)) &&
        (clutch>=.75 || g_neutral.load()))) {
        clear();g_hillGrade=0;gradeAt=0;seenRunning=false;return;
    }
    if(rad>30)seenRunning=true;
    if((g_cfg.gear.stall || g_cfg.gear.creep) && std::abs(speed)<6) {
        if(!gradeAt || now-gradeAt>=120) {
            const double sample=launchGrade(n,veh);
            slope=gradeAt ? .72*slope+.28*sample : sample;
            gradeAt=now;g_hillGrade=float(slope);
        }
    } else {gradeAt=0;g_hillGrade=0;slope=0;}
    if(clutch>.75 || gas>.08 || std::abs(speed)>1.5)attempt=true;
    if(!attempt || !g_cfg.gear.stall || !seenRunning || now-foundAt<3000 || gear<0 || g_neutral.load() ||
       std::abs(speed)>16 || g_launchState.load()!=0) {clear();return;}
    double forward=speed*wb::city::direction(gear);
    float x,y,z;
    if(n.dynamics && n.localVelocity(veh,x,y,z) && std::abs(y)<=std::abs(speed)+.6)forward=y;
    const bool handbrake=ageMs(now,g_handbrakeAt.load())<90;
    const double coupling=g_clutchIn.load()?0.:g_simCoupling.load();
    const wb::city::Input in{gear,speed,forward,gas,handbrake?1.:double(g_padBrake.load()),
        coupling,slope,g_carKg.load(),rad,g_cfg.gear.hillLoad/100.,g_creeping.load()};
    const bool stall=load.step(now,in);
    g_lugWarning=coupling>.30?float(std::clamp((.65-load.reserve)/.55,0.,1.)):0.f;
    if(stall) {
        n.engineOn(veh,false,true,true);
        g_stalled=true;g_stalledVeh=veh;pedalArmed=false;restartAt=now;
        log(fmt(L"Engine stalled: gear %d, grade %+.1f%%, gas %.0f%%, coupling %.0f%%, rpm %.0f, mass %.0f kg.",
            gear,slope*100,gas*100,coupling*100,rad*9.5493,in.kg));
        if (g_cfg.drivingTips) toast(engineButtonOnly()?"STALL  /  Use the engine button":"STALL  /  Clutch in or N, then tap throttle");
        clear();
    } else if(g_lugWarning>.35f && now-lastWarning>3500) {
        lastWarning=now;
        if (g_cfg.drivingTips) toast("Engine struggling  /  Dip clutch or add throttle");
    }
}

// ---------------------------------------------------------------------------
// Nitro research ([Debug] NitroScan=1). GTA VI has no native for the nitro
// amount, so this watches the memory around the player's gearbox (most
// likely inside the vehicle object) for a float that falls while nitro is
// held and does not fall otherwise. Each nitro use logs the best candidates
// by offset from the gearbox; the same offset across uses, cars and restarts
// is the nitro amount. Read-only: it never writes game memory.
struct NitroScan {
    static constexpr int kSpan = 0x10000;                // bytes each side of the gearbox (128 KiB)
    static constexpr int kCount = 2 * kSpan / 4;         // floats in the window
    uint8_t* gb = nullptr;
    std::vector<uint8_t> readable;                       // per 4 KiB page of the window
    std::vector<float> prev, atPress, atRelease;
    // Per float: fell while nitro pushed / rose in the refill time after a use /
    // fell or rose with no nitro anywhere near (an ordinary physics value).
    std::vector<uint16_t> hits, refills, idleMoves;
    std::vector<uint8_t> roseThisRefill;
    bool held = false, havePrev = false;
    uint64_t pressedAt = 0, releasedAt = 0;
    int uses = 0;

    uint8_t* base() const { return gb - kSpan; }
    bool pageOk(uint8_t* page) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(page, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
        const DWORD p = mbi.Protect & 0xFF;
        return !(mbi.Protect & PAGE_GUARD) && (p == PAGE_READONLY || p == PAGE_READWRITE || p == PAGE_WRITECOPY ||
                                               p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE);
    }
    void reset(uint8_t* g) {
        gb = g; havePrev = held = false; uses = 0;
        hits.assign(kCount, 0); refills.assign(kCount, 0); idleMoves.assign(kCount, 0); roseThisRefill.assign(kCount, 0);
        readable.assign(2 * kSpan / 4096 + 2, 0);
        log(fmt(L"Nitro scan: watching %d KiB around the gearbox at %p.", 2 * kSpan / 1024, static_cast<void*>(g)));
    }
    void snap(std::vector<float>& out) {
        out.assign(kCount, NAN);
        const uintptr_t first = reinterpret_cast<uintptr_t>(base()) & ~uintptr_t(4095);
        // Pages are checked on every read: memory of a car that is gone is never touched.
        for (size_t i = 0; i < readable.size(); ++i) readable[i] = pageOk(reinterpret_cast<uint8_t*>(first + i * 4096)) ? 1 : 0;
        for (int i = 0; i < kCount; ++i) {
            uint8_t* a = base() + i * 4;
            if (!readable[(reinterpret_cast<uintptr_t>(a) - first) / 4096]) continue;
            float f; std::memcpy(&f, a, 4);
            if (std::isfinite(f) && std::fabs(f) < 1e6f) out[i] = f;
        }
    }
    int score(int i) const { return hits[i] * 4 + refills[i] * 3 - idleMoves[i] * 2; }
    void report(const std::vector<float>& cur) {
        std::vector<int> c;
        for (int i = 0; i < kCount; ++i) if (hits[i] && score(i) > 0) c.push_back(i);
        std::sort(c.begin(), c.end(), [this](int a, int b) { return score(a) > score(b); });
        log(fmt(L"Nitro scan: use %d (%.1f s of nitro), %d candidate(s) (score = fell while firing x4 + refilled x3 - moved with no nitro x2):",
                uses, (releasedAt - pressedAt) / 1000.0, static_cast<int>(c.size())));
        for (size_t k = 0; k < c.size() && k < 12; ++k) {
            const int i = c[k];
            const long off = static_cast<long>(i * 4) - kSpan;
            log(fmt(L"  gearbox%+#07lx: %.3f -> %.3f (now %.3f), fell %d/%d, refilled %d, moved without nitro %d, score %d",
                    off, atPress[i], atRelease[i], cur[i], hits[i], uses, refills[i], idleMoves[i], score(i)));
        }
    }
    // nitro: nitro is pushing the car right now (or, if that is unknown, held).
    void tick(uint8_t* g, bool nitro, uint64_t now) {
        if (!g) { gb = nullptr; return; }
        if (g != gb) reset(g);
        std::vector<float> cur; snap(cur);
        if (nitro && !held) { held = true; pressedAt = now; atPress = cur; }
        else if (!nitro && held) {
            held = false; releasedAt = now; atRelease = cur;
            if (now - pressedAt >= 400) {
                ++uses;
                for (int i = 0; i < kCount; ++i) {
                    const float a = atPress[i], b = cur[i];
                    // A real fall from a non-zero value (0 -> 0 is no evidence).
                    if (std::isfinite(a) && std::isfinite(b) && std::fabs(a) > 1e-3f && b < a - std::fabs(a) * 0.03f && hits[i] < 60000) ++hits[i];
                    roseThisRefill[i] = 0;
                }
                report(cur);
            }
        }
        if (!held && havePrev) {
            const uint64_t since = now - releasedAt;
            for (int i = 0; i < kCount; ++i) {
                const float a = prev[i], b = cur[i];
                if (!std::isfinite(a) || !std::isfinite(b) || a == b) continue;
                if (uses && since < 40000) {
                    // Refill time after a use: rising counts once per use.
                    if (b > a && !roseThisRefill[i] && atRelease.size() == size_t(kCount) && std::isfinite(atRelease[i]) &&
                        b > atRelease[i] + std::fabs(atRelease[i]) * 0.02f + 1e-4f) {
                        roseThisRefill[i] = 1;
                        if (refills[i] < 60000) ++refills[i];
                    }
                    if (b < a * 0.97f && idleMoves[i] < 60000) ++idleMoves[i];   // falling while refilling: not nitro
                } else if (idleMoves[i] < 60000) {
                    ++idleMoves[i];                                            // moves with no nitro anywhere near
                }
            }
        }
        prev.swap(cur); havePrev = true;
    }
};
NitroScan g_nitroScan;

Natives loadNatives() {
    Natives n;
    HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
    if (!hook) return n;
    n.init = proc<NativeInit>(hook, "nativeInit");
    n.push = proc<NativePush>(hook, "nativePush64");
    n.call = proc<NativeCall>(hook, "nativeCall");
    n.exists = proc<NativeExists>(hook, "nativeExists");
    if (!n.init || !n.push || !n.call || !n.exists) return n;
    for (uint64_t id : {kPlayerPedId, kIsPedSittingInAnyVehicle, kIsPedOnFoot, kGetVehiclePedIsUsing,
                        kGetPedInVehicleSeat, kGetEntitySpeed})
        if (!n.exists(id)) { log(fmt(L"Game function 0x%016llX not found.", static_cast<unsigned long long>(id))); return n; }
    n.ok = true;
    n.dynamics = n.exists(kGetEntityHeading) && n.exists(kGetEntitySpeedVector);
    n.engineControl = n.exists(kSetVehicleEngineOn);
    if (!n.dynamics) log(L"Cornering and slip unavailable; force feedback uses speed only.");
    return n;
}

void waitMs(DWORD ms) { if (g_wait) g_wait(ms); else Sleep(ms); }

// This copy's menu-key claims. A copy superseded by Insert stays loaded, so it
// gives its claims back itself (ViceHook drops them only on unload).
int g_keyClaims[2]{};
int g_bindClaims[wb::bind::kCount]{};
void releaseKeyClaims() {
    static auto release=proc<void(*)(int)>(GetModuleHandleW(L"ViceHook.dll"),"inputRelease");
    for (int& id:g_keyClaims) { if (id>0 && release) release(id); id=0; }
    for (int& id:g_bindClaims) { if (id>0 && release) release(id); id=0; }
}

// Keys bound to functions are taken from the game while you drive (and
// given back on foot, in the menu or after a change), so a key that is also
// a game key does only Wheel Bridge's job in the car.
void bindingClaimsTick() {
    static HMODULE hook=GetModuleHandleW(L"ViceHook.dll");
    static auto claim=proc<int(*)(HMODULE,const char*,const int*,int,const char*)>(hook,"inputClaim");
    static auto release=proc<void(*)(int)>(hook,"inputRelease");
    static int claimed[wb::bind::kCount]{};
    static bool logged=false;
    if (!claim || !release) return;
    const bool want=g_driving.load() && !g_menuOpen && g_guideStep<0;
    for (int f=0;f<wb::bind::kCount;++f) {
        const int k=want ? g_cfg.binds.key[f] : 0;
        if (claimed[f]==k) continue;
        if (g_bindClaims[f]>0) release(g_bindClaims[f]);
        g_bindClaims[f]=0; claimed[f]=k;
        if (k>0) {
            g_bindClaims[f]=claim(g_module,"Wheel Bridge",&k,1,"Wheel Bridge function");
            if (g_bindClaims[f]<=0 && !logged) { logged=true; log(fmt(L"Keyboard: key %hs is held by another mod; it still works, but the game may see it too.", keyName(static_cast<UINT>(k)).c_str())); }
        }
    }
}

void cabinTick() {
    bindingClaimsTick();
    static HMODULE hook=GetModuleHandleW(L"ViceHook.dll");
    static auto claim=proc<int(*)(HMODULE,const char*,const int*,int,const char*)>(hook,"inputClaim");
    static auto release=proc<void(*)(int)>(hook,"inputRelease");
    static UINT previous=~0u;
    int (&ids)[2]=g_keyClaims;
    if (claim && release && previous!=g_menuKey) {
        previous=g_menuKey;
        releaseKeyClaims();
        const int keys[]={previous ? int(previous) : VK_OEM_5,VK_OEM_102};
        for (int i=0;i<(previous?1:2);++i)
            ids[i]=claim(g_module,"Wheel Bridge",keys+i,1,"Open settings");
    }

    static wb::Cabin sounds;
    if (!(g_cfg.cabinVolume>0) || !g_driving.load() || g_hudBlocked.load() ||
        g_menuOpen || g_wheelPaused.load()) { sounds={}; return; }
    const auto now=GetTickCount64();
    const double top=g_topRadS.load();
    const bool fresh=g_playerGbPub.load() && ageMs(now,g_revsAt.load())<300 &&
                     g_gearShown.load()>0 && top>1 && !g_stalled.load();
    const auto events=sounds.step(now,g_driverSession.load(),g_car.left || g_car.right || g_car.hazards,
        g_cfg.soundGrind ? g_grindAt.load() : 0, fresh ? g_engineRadS.load()/top : 0,shiftPoint(g_cfg)/100.);
    if (!events) return;
    static auto play=proc<int(*)(const wchar_t*,float,BOOL)>(hook,"audioPlay");
    auto cue=[&](const wchar_t* file) {
        const auto path=g_dir+L"WheelBridge\\sounds\\"+file;
        if (!play || !play(path.c_str(),float(g_cfg.cabinVolume/100.),FALSE)) {
            static bool warned=false;
            if (!warned) log(L"Cabin audio unavailable. Check ViceHook and " + path);
            warned=true;
        }
    };
    if (g_cfg.soundTick && (events & wb::Cabin::Tick)) cue(L"tick.wav");
    if (g_cfg.soundTick && (events & wb::Cabin::Tock)) cue(L"tock.wav");
    if (g_cfg.soundShift && (events & wb::Cabin::Shift)) cue(L"shift.wav");
    if (events & wb::Cabin::Grind) cue(L"grind.wav");
}

// Just before a reload unloads Wheel Bridge (newer ViceHooks only): give back
// an engine the manual gearbox stalled, since the reloaded plugin would not
// know it switched it off. Runs on the script thread; must not wait.
void onPluginUnload() {
    g_stopWorker.store(true);   // the wheel thread lets the wheel and pad go and ends
    cabinWheelStop();
    finishRoadCapture();
    trackShutdown();
    if (g_natives && g_cockpit.cam >= 0) cockpitOff(*g_natives);   // the game's camera back
    if (g_stalled.load() && g_natives && g_reloadVeh.valid() && g_reloadVeh==g_stalledVeh) {
        g_natives->engineOn(g_reloadVeh, false, true, false);
        g_stalled.store(false);
    }
}

// Car radar (telemetry): the cars around yours in its own frame (x right,
// y ahead, metres) and how they're turned to yours, ten times a second.
void radarTick(Natives& n, const Entity& car) {
    using List=int(*)(int,Entity*,int);
    static auto list=proc<List>(GetModuleHandleW(L"ViceHook.dll"),"worldGetAll");
    static uint64_t due=0;
    const uint64_t now=GetTickCount64();
    if (!(g_cfg.tele.enabled && g_cfg.tele.radar) || !list || !car.valid() || !n.has(kGetOffsetGivenWorld) || !n.has(kGetEntityCoords)) {
        std::lock_guard<std::mutex> lock(g_radarLock); g_radarCars.clear(); return;
    }
    if (now<due) return;
    due=now+50;
    float p[3];
    if (!n.coords(car,p)) return;
    const double myHeading=n.heading(car);
    std::vector<RadarCar> before;
    { std::lock_guard<std::mutex> lock(g_radarLock); before=g_radarCars; }
    Entity cars[64]{};
    const int count=std::min(64,list(1,cars,64));
    std::vector<RadarCar> found;
    for (int i=0;i<count;++i) {
        float q[3];
        const auto other=cars[i];
        if (!other.valid() || other==car || !n.coords(other,q)) continue;
        if (std::hypot(q[0]-p[0],q[1]-p[1])>22 || std::fabs(q[2]-p[2])>4) continue;
        uint64_t a,b; wb::cam::Vec l;
        vcells({q[0],q[1],q[2]},a,b);
        if (!vecOf(n.run(kGetOffsetGivenWorld,{car.a,car.b,a,b}),l)) continue;
        RadarCar rc{float(l.x),float(l.y),float(wb::headingDelta(myHeading,n.heading(other))),other.a,float(l.x),float(l.y),false};
        for (const auto& b : before) if (b.id==rc.id) { rc.px=b.x; rc.py=b.y; rc.hadPrev=true; break; }
        found.push_back(rc);
    }
    std::lock_guard<std::mutex> lock(g_radarLock);
    g_radarCars.swap(found);
    const double fine=hudSeconds()*1000.0;
    g_radarPeriod=g_radarAt>0 ? std::clamp(fine-g_radarAt,20.0,200.0) : 50.0;
    g_radarAt=fine;
}

void updateTandem(Natives& n,Entity car,double heading,uint64_t now) {
    using List=int(*)(int,Entity*,int);
    static auto list=proc<List>(GetModuleHandleW(L"ViceHook.dll"),"worldGetAll");
    static uint64_t due=0;
    if (!g_cfg.gear.tandem || !g_sessionDrift.run.sliding || !list) {
        g_tandemDistance=0;
        return;
    }
    if (now<due) return;
    due=now+250;
    g_tandemDistance=0;
    float p[3];
    if (!n.has(kGetEntityCoords) || !n.coords(car,p)) return;
    Entity cars[64]{};
    const int count=std::min(64,list(1,cars,64));
    for (int i=0;i<count;++i) {
        float q[3],x,y,z;
        const auto other=cars[i];
        if (!other.valid() || other==car || !n.coords(other,q)) continue;
        const double d=std::hypot(q[0]-p[0],q[1]-p[1],q[2]-p[2]);
        if (d>25 || (g_tandemDistance && d>=g_tandemDistance) || !n.localVelocity(other,x,y,z)) continue;
        if (wb::drift::tandem(d,q[2]-p[2],wb::headingDelta(heading,n.heading(other)),x,y))
            g_tandemDistance=d;
    }
}

// A gap, pause or bad sample: a run in progress ends as Interrupted (shown,
// never a best) instead of vanishing.
void publishSlideEnd(uint64_t now);
void interruptSlide(uint64_t now) {
    const bool had=g_sessionDrift.run.points>0;
    g_sessionDrift.interrupt();
    if (had) publishSlideEnd(now);
    g_tandemDistance=0; g_motion={};
    g_driftAngle=0; g_driftCombo=0; g_driftMult=1; g_sideslipValid=false;
}
void publishSlideEnd(uint64_t now) {
    const auto& m=g_sessionDrift;
    g_driftLast=float(m.last.points);
    g_driftEnd=m.last.outcome==wb::drift::Outcome::Interrupted ? 3 : m.crashed ? 2 : 1;
    g_driftEndAt=now;
    SlideSummary s;
    s.entry=m.last.entryKmh; s.exit=m.last.exitKmh; s.peak=m.last.peak; s.held=m.last.held;
    s.points=m.last.points; s.links=m.last.links; s.outcome=m.last.outcome; s.at=now;
    m.last.sustained(s.lo,s.hi);
    // Personal records: per car model, input, assist and scoring version, so a
    // change in physics or scoring never silently replaces an older record.
    s.record=false;
    if ((s.outcome==wb::drift::Outcome::Controlled || s.outcome==wb::drift::Outcome::Recovered || s.outcome==wb::drift::Outcome::Stopped) &&
        g_carModel && s.points>0) {
        wchar_t key[96];
        swprintf_s(key, L"v%d.%016llX.%ls.assist%d", wb::drift::kScoringVersion, static_cast<unsigned long long>(g_carModel),
                   g_wheelPaused.load() ? L"pad" : L"wheel", static_cast<int>(g_cfg.gear.driftMode));
        const double was=iniDouble(L"DriftRecords", key, 0.0);
        if (s.points>was) {
            s.record=was>0;
            iniWrite(L"DriftRecords", key, std::to_wstring(std::llround(s.points)).c_str(), iniFile().c_str());
        }
    }
    g_lastSlide=s;
    {
        log(fmt(L"Slide: %hs, %.1f s, entry %.0f km/h, exit %.0f km/h, held %.0f-%.0f deg, peak %.0f deg, %d link%ls, %.0f points.",
                wb::drift::outcomeName(s.outcome), s.held, s.entry, s.exit, s.lo, s.hi, s.peak, s.links, s.links==1?L"":L"s", s.points));
    }
}
void clearSlide(bool resetBest) {
    g_tandemDistance=0;
    const double best=resetBest ? 0. : g_sessionDrift.best;
    g_sessionDrift.clear();
    g_sessionDrift.best=best;
    g_motion={};
    g_driftAngle=0; g_driftCombo=0; g_driftMult=1; g_driftEndAt=0;
    g_driftBest=float(best); g_slideRisk=0; g_csAmount=0;
}
void sampleCarMass(Entity veh,uint64_t now,bool reset) {
    static_assert(sizeof(Entity)==16,"ViceHook vehicle ABI");
    using ReadHandling=BOOL(*)(Entity,uint32_t,float*);
    static auto read=proc<ReadHandling>(GetModuleHandleW(L"ViceHook.dll"),"vehicleHandlingGet");
    static uint64_t next=0;
    if (reset) { next=0; g_carKg=0; }
    if (!read || now<next) return;
    next=now+2000;
    float kg=0;
    if (!read(veh,0x4BC594CBu,&kg) || !std::isfinite(kg) || kg<300 || kg>12000) kg=0;
    if (g_carKg.exchange(kg)!=kg || reset)
        log(kg>0 ? fmt(L"Drift 2: vehicle mass %.0f kg (read only).",double(kg)) :
                   std::wstring(L"Drift 2: mass unavailable, using neutral weight."));
}

void gearboxTick(Natives& n,Entity veh,float speed,int64_t t=qpcNow()) {
    if(roadState.load()!=1||!gearRun)return;
    if(!g_roadCar.load()||!g_carModel||g_driverSession.load()!=studySession||studyModel!=g_carModel){
        finishRoadCapture();return;
    }
    if(roadCount&&qpcMs(t-studyStart)>=300000){finishRoadCapture();return;}
    if(g_menuOpen||g_hudBlocked.load()||g_wheelPaused.load()||!std::isfinite(speed)){
        studyTiming={};studyLast=t;return;
    }
    wb::study::Sample s;
    const auto gb=reinterpret_cast<uintptr_t>(g_playerGbPub.load());
    if(!gearSlot.copy(s)||s.tick<=studyLast||s.tick>t||qpcMs(t-s.tick)>100||!s.valid()||
       !gb||s.owner!=gb||s.session!=studySession||s.manual!=g_manualActive.load())return;
    if(roadCount&&qpcMs(s.tick-studyLast)<8. && s.engaged==studyRows[roadCount-1].s.engaged &&
       s.wanted==studyRows[roadCount-1].s.wanted && s.manual==studyRows[roadCount-1].s.manual)return;
    const auto now=GetTickCount64();
    if(!roadCount)studyStart=s.tick;
    if(!roadCount||now-studyGradeAt>=125){
        studyGradeAt=now;
        studyPitch=float(100*launchGrade(n,veh,NAN));
    }
    auto& r=studyRows[roadCount];
    r={};r.model=studyModel;r.s=s;r.speed=speed;r.ms=qpcMs(s.tick-studyStart);
    r.kg=g_carKg.load();r.pitch=studyPitch;r.air=g_airborne.load();r.stall=g_stalled.load();
    const auto stamp=g_pedalsAt.load();
    r.pedals=g_wheelConnected.load()&&stamp&&ageMs(now,stamp)<250&&!g_calibrating.load();
    r.hasClutch=g_hasClutch.load();r.gas=g_padThrottle.load();r.brake=g_padBrake.load();
    r.clutch=g_clutchPct.load();r.coupling=g_simCoupling.load();
    r.tyre=g_tyreLive.load();
    if(r.tyre)for(int i=0;i<4;i++){r.road[i]=studyRoad[i];r.spin[i]=studySpin[i];}
    uintptr_t ptr=0;
    r.ratios=readGame(gb+kGbRatios,&ptr,sizeof ptr,nullptr)&&ptr&&
        readGame(ptr,r.ratio,sizeof(float)*s.count,nullptr);
    if(gb!=reinterpret_cast<uintptr_t>(g_playerGbPub.load()))return;
    studyLast=s.tick;r.delay=studyTiming.step(s,r.ms);
    r.s.owner=0;
    if(++roadCount>=kStudyRows)finishRoadCapture();
}
#include "HudMouse.inl"
void scriptMain() {
    takeGeneration();
    log(fmt(L"Wheel Bridge 0.9.2-beta starting%ls.", g_myGeneration > 1 ? L" (reloaded)" : L""));
    if (g_migratedIni) log(L"Settings moved from MozaWheelBridge.ini to WheelBridge.ini.");
    loadConfig();
    selectPreset(static_cast<int>(g_cfg.feelPreset));
    rememberSaved();
    loadUi();
    Natives natives = loadNatives();
    g_natives = &natives;
    if (HMODULE hook = GetModuleHandleW(L"ViceHook.dll")) {
        if (auto reg = proc<UnloadHandlerRegister>(hook, "unloadHandlerRegister")) {
            reg(g_module, onPluginUnload);
            g_unloadAware.store(true);
            log(L"ViceHook will let Wheel Bridge tidy up before a reload.");
        }
    }
    if (!natives.ok && g_cfg.onlyWhenDriving) {
        log(L"Cannot ask the game whether you are driving; the wheel will stay active everywhere.");
        g_cfg.onlyWhenDriving = false;
    }
    bool loggedSeat = false;
    g_dynamics.store(natives.ok && natives.dynamics);
    // Yaw rate from heading changes between ticks, smoothed (150 ms).
    float lastHeading = 0.0f;
    double yawRate = 0.0, slip = 0.0;
    wb::road::Model road;
    bool wasAir=false;
    uint64_t airSince=0;
    float fall=0;
    double lastHeadingT = 0.0;   // high-resolution time of the last physics reading
    // Counter-steer directions, learned from your own driving and saved:
    // yawSign +1 = the game's yaw rate is positive turning right; sideSign
    // +1 = its sideways speed is positive to the right. 0 = not known yet.
    // (GetPrivateProfileInt cannot read negative numbers.)
    // Old signs could be learned almost entirely from false wrap spikes.
    int yawSign = static_cast<int>(std::lround(iniDouble(L"Learned", L"YawSignRad", 0.0)));
    int sideSign = static_cast<int>(std::lround(iniDouble(L"Learned", L"SideSignRad", 0.0)));
    if (yawSign != 1 && yawSign != -1) yawSign = 0;
    if (sideSign != 1 && sideSign != -1) sideSign = 0;
    double yawEvidence = yawSign * 4.0, sideEvidence = sideSign * 5.0;
    wb::DriftFeedback driftFeedback;
    uint64_t physicsSession=0;
    int lastMode=-1;
    double lastSpeed=0, gLong=0;
    double lastVelocityT = 0;
    // Until your driving has shown them, the usual RAGE directions apply: the
    // heading counts up turning left (yaw positive = left), and the sideways
    // speed is positive to the right. Driving that shows otherwise flips them.
    const int kYawPrior = -1, kSidePrior = 1;

    for (;;) {
        // A reloaded copy runs now: this one does nothing more.
        if (supersededByReload()) {
            cabinWheelStop();
            if (g_track.ws) trackShutdown();
            releaseKeyClaims();
            finishRoadCapture();
            if (g_cockpit.cam >= 0 && natives.ok) cockpitOff(natives);   // the new copy shows its own
            waitMs(500);
            continue;
        }
        if (natives.ok) {
            const Entity ped = natives.playerPed();
            // Loading screens, fades to black and character switches hide the
            // speedometer; so does the phone (a call, a message).
            {
                auto on = [&](uint64_t id) {
                    if (!natives.has(id)) return false;
                    uint64_t* r = natives.run(id, {});
                    return r && (r[0] & 0xFF) != 0;
                };
                bool blocked = on(kIsLoadingScreenActive) || on(kIsScreenFadedOut) || on(kIsPlayerSwitching);
                // Guard: "loading" while the car is clearly being driven for 3 s
                // means the check is wrong on this build: it is ignored from then on.
                static uint64_t movingBlockedSince = 0;
                static bool ignoreBlocked = false;
                const uint64_t tnow = GetTickCount64();
                if (blocked && g_driving.load() && g_speedMs.load() > 3.0f) {
                    if (!movingBlockedSince) movingBlockedSince = tnow;
                    else if (!ignoreBlocked && tnow - movingBlockedSince > 3000) {
                        ignoreBlocked = true;
                        log(L"The loading-screen check says loading while driving: it is ignored from now on.");
                    }
                } else {
                    movingBlockedSince = 0;
                }
                if (ignoreBlocked) blocked = false;
                if (blocked != g_hudBlocked.exchange(blocked))
                    log(blocked ? L"Loading or fade: speedometer hidden." : L"Loading over: speedometer back.");
                bool phone = false;
                if (ped.valid() && natives.has(kIsPedUsingPhone)) {
                    uint64_t* r = natives.run(kIsPedUsingPhone, {ped.a, ped.b, 0});
                    phone = r && (r[0] & 0xFF) != 0;
                }
                if (phone != g_phoneUp.exchange(phone)) log(phone ? L"Phone out." : L"Phone away.");
            }
            bool driving = false;
            float speed = 0.0f;
            Entity camVeh{};
            const bool sat = ped.valid() && natives.flag(kIsPedSittingInAnyVehicle, ped);
            if (ped.valid() && !sat) engineWhileEntering(natives, ped);   // a parked car's engine, read before you sit
            if (ped.valid() && g_cfg.gearboxLog) {
                loadCarLink(); // include first entry in the read-only diagnostic trace
                engineProbe(natives, ped, sat ? natives.vehicleUsing(ped) : Entity{});
            }
            if (sat && !natives.flag(kIsPedOnFoot, ped)) {
                const Entity veh = natives.vehicleUsing(ped);
                if (veh.valid()) {
                    const Entity driver = natives.driverOf(veh);
                    // A seat index the game does not know returns no ped: count
                    // that as driving rather than locking the wheel out.
                    driving = !driver.valid() || driver == ped;
                    if (!driver.valid() && !loggedSeat) {
                        log(L"Driver seat check unavailable; any seat counts as driving.");
                        loggedSeat = true;
                    }
                    speed = natives.speed(veh);
                    static Entity lastVeh;
                    g_reloadVeh = veh;
                    if (!(veh == lastVeh) || (driving && !g_driving.load())) {
                        // Another car: find its gearbox again.
                        if (lastVeh.valid()) forgetPlayerGearbox();   // also drops the remembered one
                        lastVeh = veh;
                        uint64_t model = 0;
                        if (natives.has(kGetEntityModel)) {
                            uint64_t* r = natives.run(kGetEntityModel, {veh.a, veh.b});
                            if (r) model = r[0];
                        }
                        g_carModel = model;
                        constexpr uint64_t bike=0x94C74948338D2A83ull;
                        static const wb::cars::Catalog catalog(g_dir+L"Kerosene\\vehicles.txt");
                        const auto kind=catalog.lookup(model);
                        g_excludedVehicle=kind==wb::cars::Kind::excluded || (natives.has(bike)&&natives.flag(bike,ped));
                        g_roadCar=driving&&!g_excludedVehicle&&(kind==wb::cars::Kind::road||model==kModelElegy||model==kModelFuto);
                        setTransmissionModel(g_roadCar.load()?model:0);
                        log(fmt(L"Car: model %016llX%ls.", static_cast<unsigned long long>(model),
                                model == kModelElegy ? L" (Elegy)" : (model == kModelFuto ? L" (Futo)" : L"")));
                    }
                    if (driving) {
                        float pos[3];
                        const bool havePos = natives.has(kGetEntityCoords) && natives.coords(veh, pos);
                        carLinkTick(havePos ? pos : nullptr, speed);
                    }
                    tyreTick(driving, speed);
                    // Positive evidence from the four-wheel tyre reader. No
                    // guessing from shift timing or number of forward gears.
                    // A late tyre reading must never change mode in motion.
                    if(driving&&!g_excludedVehicle&&!g_roadCar.load()&&g_tyreLive.load()&&g_carModel&&std::abs(speed)<.15f){
                        g_roadCar=true;
                        setTransmissionModel(g_carModel);
                    }
                    if (driving && g_stalled.load() && !(g_stalledVeh == veh)) {
                        // A direct switch can skip the on-foot cleanup tick.
                        g_stalled.store(false);
                        g_stalledVeh = {};
                    }
                    if (driving && !(g_car.veh==veh)) g_carKg=0;
                    static wb::cars::Observation observed;
                    const auto sampleTime=GetTickCount64();
                    if(observed.step(sampleTime,g_profileModel,g_gearShown.load(),
                        driving && !g_manualActive.load() && g_playerGbPub.load() && speed>2 &&
                        ageMs(sampleTime,g_revsAt.load())<200 && !g_menuUiNow.load()))
                        log(fmt(L"Gearbox study %016llX: two stock upshifts observed. Factory type unknown.",
                            static_cast<unsigned long long>(g_profileModel)));
                    if (driving) { stallLogic(natives, veh, speed); rollTick(natives, veh, speed); clutchShockTick(natives, veh); }
                    if (driving) carFunctions(natives, veh, speed);
                    if (driving) camVeh = veh;
                    // Hurt: the game rumbles a heartbeat on the gamepad, which
                    // the wheel should not feel. Checked twice a second.
                    {
                        static uint64_t lastHealth = 0;
                        static bool loggedHealth = false;
                        const uint64_t t = GetTickCount64();
                        if (driving && t - lastHealth >= 500) {
                            lastHealth = t;
                            const int hp = natives.intOf(kGetEntityHealth, ped), maxHp = natives.intOf(kGetPedMaxHealth, ped);
                            if (!loggedHealth && hp >= 0 && maxHp > 0) { loggedHealth = true; log(fmt(L"Health: %d of %d.", hp, maxHp)); }
                            const bool hurt = hp >= 0 && maxHp > 0 && hp < maxHp * g_cfg.ffb.hurtBelow / 100.0;
                            if (hurt != g_hurt.exchange(hurt))
                                log(hurt ? fmt(L"Hurt (health %d of %d): game rumble muted on the wheel except impacts.", hp, maxHp)
                                         : std::wstring(L"Health back up: game rumble on the wheel again."));
                        }
                    }
                    if (driving && natives.has(kIsFirstPersonVehicleCam)) {
                        uint64_t* r = natives.run(kIsFirstPersonVehicleCam, {});
                        const bool fp = (r && (r[0] & 0xFF) != 0) || g_cockpit.rendering;
                        if (fp != g_firstPerson.exchange(fp)) log(fp ? L"Camera: first person." : L"Camera: third person.");
                    }
                    if (driving && g_cfg.nitroScan) {
                        static uint64_t lastScan = 0;
                        const uint64_t t = GetTickCount64();
                        if (t - lastScan >= 100) {
                            lastScan = t;
                            // Judged by nitro really pushing the car, not just the button.
                            g_nitroScan.tick(g_playerGbPub.load(), g_nitroFiring.load(), t);
                        }
                    }
                    if (driving && natives.dynamics) {
                        const uint64_t now = GetTickCount64();
                        const float h = natives.heading(veh);
                        const int mode=int(g_cfg.gear.driftMode);
                        const auto session=g_driverSession.load();
                        const bool changed=physicsSession!=session || lastMode!=mode;
                        if (changed) {
                            if (physicsSession && physicsSession!=session) finishRoadCapture();
                            clearSlide(lastMode!=mode);
                            lastSpeed=speed; gLong=0; g_impactAt=0;
                            lastHeadingT=lastVelocityT=0; yawRate=slip=0; road.reset(); wasAir=false; airSince=0; fall=0;
                            driftFeedback={}; g_handbrakeAt=0; g_carKg=0;
                            physicsSession=session; lastMode=mode;
                        }
                        if ((g_roadCar.load() || gearSlot.enabled.load()) && !g_hudBlocked.load()) sampleCarMass(veh,now,changed);
                        const bool paused=g_menuOpen || g_hudBlocked.load() || g_wheelPaused.load();
                        // Recent top speed (0.4 s), and a pending yaw jump confirmed by
                        // a speed loss of 1.2 m/s (4 km/h) or more, or dropped.
                        {
                            static float spd[24] = {};
                            static uint64_t spdAt[24] = {};
                            static int spdI = 0;
                            spd[spdI] = speed; spdAt[spdI] = now; spdI = (spdI + 1) % 24;
                            float top = speed;
                            for (int k = 0; k < 24; ++k) if (now - spdAt[k] < 400 && spd[k] > top) top = spd[k];
                            // Hardest stop over the last 40-150 ms (m/s^2). Brakes manage about
                            // 1 g; a hit stops the car much harder than that.
                            double hardest = 0.0;
                            for (int k = 0; k < 24; ++k) {
                                const uint64_t age = now - spdAt[k];
                                if (age >= 40 && age <= 150) hardest = std::max(hardest, (spd[k] - speed) / (age / 1000.0));
                            }
                            if (g_kickPendingAt) {
                                if (top - speed >= 1.2f && hardest >= 2.0 * 9.81) {
                                    const double ev = g_kickPendingEv;
                                    g_kickEvent.store(static_cast<float>(g_kickPendingRight ? ev : -ev));
                                    g_kickAt.store(GetTickCount64());
                                    if (g_cfg.feelLog)
                                        log(fmt(L"Feel: impact kick %.2f %ls (yaw jump %.0f deg/s2, lost %.0f km/h, stop %.1f g).", ev,
                                                g_kickPendingRight ? L"right" : L"left", g_kickPendingAcc, (top - speed) * 3.6, hardest / 9.81));
                                    g_kickPendingAt = 0;
                                } else if (now - g_kickPendingAt > 300) {
                                    if (g_cfg.feelLog)
                                        log(fmt(L"Feel: yaw jump %.0f deg/s2 ignored (no hit: lost %.0f km/h, hardest stop %.1f g).",
                                                g_kickPendingAcc, (top - speed) * 3.6, hardest / 9.81));
                                    g_kickPendingAt = 0;   // no hard stop: braking, a slide or a twitch, not a hit
                                }
                            }
                            // Crash jolt: any hit, from any side. Brakes stop at about 1 g;
                            // 3 g with 9 km/h gone in 0.15 s is something solid.
                            {
                                static uint64_t lastCrash = 0;
                                const float lost = top - speed;
                                if (hardest >= 3.0 * 9.81 && lost >= 2.5f && now - lastCrash > 500 && !g_airborne.load()) {
                                    lastCrash = now;
                                    const double j = std::clamp((lost * 3.6 - 9.0) / 45.0 + 0.25, 0.25, 1.0);
                                    g_crashJolt.store(static_cast<float>(j));
                                    g_crashAt.store(GetTickCount64());
                                    if (g_cfg.feelLog)
                                        log(fmt(L"Feel: crash jolt %.2f (lost %.0f km/h, stop %.1f g).", j, lost * 3.6, hardest / 9.81));
                                }
                            }
                        }
                        // Impact kick: a hit shoves the nose sideways and the yaw rate
                        // jumps. Timed with the high-resolution clock (the tick count
                        // moves in 16 ms steps, far too coarse for this).
                        {
                            static double kickHeading = 0.0, kickTime = 0.0, kickRate = 0.0;
                            static bool kickHave = false;
                            const double tq = hudSeconds();
                            // Only when the physics has moved: frames in between read
                            // "not turning" and would fake a jump at the next step.
                            const bool sample = std::isfinite(h) && (!kickHave || h != kickHeading || tq - kickTime > 0.05);
                            if (sample && kickHave && tq - kickTime > 0.002 && tq - kickTime < 0.2) {
                                const double dtq = tq - kickTime;
                                const double r = wb::headingDelta(kickHeading, h) / dtq;
                                const double acc = (r - kickRate) / dtq;
                                kickRate += (r - kickRate) * 0.5;   // light smoothing against frame jitter
                                const double ev = wb::impactKick(acc);
                                static uint64_t lastKick = 0;
                                // A yaw jump alone is not a hit (frame jitter, revving at the
                                // limit, wheelspin): it waits up to 0.3 s for the speed to
                                // fall too, as it does when you really hit something.
                                if (ev > 0.0 && speed > 3.0f && !g_airborne.load() && now - lastKick > 350 && !g_kickPendingAt) {
                                    lastKick = now;
                                    g_kickPendingAt = now;
                                    g_kickPendingEv = ev;
                                    g_kickPendingRight = acc * (yawSign ? yawSign : kYawPrior) > 0.0;   // the nose shoved right
                                    g_kickPendingAcc = std::fabs(acc);
                                }
                            } else if (sample) {
                                kickRate = 0.0;
                            }
                            if (sample) {
                                kickHeading = h;
                                kickTime = tq;
                                kickHave = true;
                            }
                        }
                        // A reading only when the game's physics has moved (the heading
                        // changed), or every 50 ms, timed with the high-resolution clock.
                        // (The tick count moves in 16 ms steps; frames between physics
                        // steps lost the turn in between and read the car as barely
                        // rotating.)
                        const double tq = hudSeconds();
                        float vx=0, vy=0, vz=0;
                        const bool haveVel=natives.localVelocity(veh,vx,vy,vz) && std::isfinite(vx) &&
                            std::isfinite(vy) && std::isfinite(vz) && std::isfinite(speed);
                        const bool fresh = std::isfinite(h) && (h != lastHeading || tq - lastHeadingT > 0.05);
                        if (fresh && tq>lastHeadingT && lastHeadingT > 0.0 && tq - lastHeadingT < 0.5) {
                            const double dt = tq - lastHeadingT;
                            const double rate = wb::headingDelta(lastHeading, h) / dt;
                            const double a = 1.0 - std::exp(-dt / 0.15);
                            yawRate += (rate - yawRate) * a;
                            if (haveVel) {
                                slip += (wb::slipAngleDeg(vx, vy) - slip) * a;
                                // Learn the game's directions from ordinary driving before
                                // the wheel is ever pulled by them: in a clean corner the car
                                // rotates the way you steer; in a slide it travels to the
                                // outside of its rotation.
                                {
                                    const double steerNow = g_steerNorm.load(std::memory_order_relaxed);
                                    if (speed > 4.0 && slip < 5.0 && std::fabs(steerNow) > 0.02 && std::fabs(yawRate) > 2.0)
                                        yawEvidence = std::clamp(yawEvidence + (((steerNow > 0) == (yawRate > 0)) ? dt : -dt), -6.0, 6.0);
                                    const int yawNow = yawEvidence >= 2.0 ? 1 : (yawEvidence <= -2.0 ? -1 : 0);
                                    if (g_cfg.feelLog && !yawSign && std::fabs(yawRate) > 2.0) {
                                        static uint64_t learnLogAt = 0;
                                        if (now - learnLogAt > 5000) {
                                            learnLogAt = now;
                                            log(fmt(L"Feel: confirming turn direction (%.1f of 2.0 s; yaw %.0f deg/s, wheel %.2f, slip %.0f deg).",
                                                    yawEvidence, yawRate, steerNow, slip));
                                        }
                                    }
                                    if (yawNow && yawNow != yawSign) {
                                        yawSign = yawNow;
                                        iniWrite(L"Learned", L"YawSignRad", yawSign > 0 ? L"1" : L"-1", (iniFile()).c_str());
                                        log(fmt(L"Counter-steer: learned that the game's yaw rate is positive turning %ls.", yawSign > 0 ? L"right" : L"left"));
                                    }
                                    if (vy > 3.0 && slip > 12.0 && slip < 60.0 && std::fabs(yawRate) > 15.0) {   // a slide, not a spin
                                        const double turnRight = yawRate * (yawSign ? yawSign : kYawPrior);
                                        // Rotating right, the car travels to its left.
                                        sideEvidence = std::clamp(sideEvidence + ((vx * turnRight < 0.0) ? dt : -dt), -6.0, 6.0);
                                    }
                                    const int sideNow = sideEvidence >= 3.0 ? 1 : (sideEvidence <= -3.0 ? -1 : 0);
                                    if (sideNow && sideNow != sideSign) {
                                        sideSign = sideNow;
                                        iniWrite(L"Learned", L"SideSignRad", sideSign > 0 ? L"1" : L"-1", (iniFile()).c_str());
                                        log(fmt(L"Counter-steer: learned that the game's sideways speed is positive to the %ls; the wheel now self-steers in slides.",
                                                sideSign > 0 ? L"right" : L"left"));
                                    }
                                    const int ys = yawSign ? yawSign : kYawPrior, ss2 = sideSign ? sideSign : kSidePrior;
                                    if (dt>.15 || (lastVelocityT>0 && tq-lastVelocityT>.15)) {
                                        driftFeedback={}; interruptSlide(now);
                                    } else driftFeedback.step(vx * ss2, vy, yawRate * ys * 3.14159265358979 / 180.0, dt,g_roadCar.load());
                                    g_camMotion = {-yawRate * ys, vx * ss2, vy, tq};   // for the cockpit camera
                                    lastVelocityT = tq;
                                }
                                if (!paused && !g_airborne.load() && dt<=.15) {
                                    const double angle=std::atan2(double(vx)*(sideSign?sideSign:kSidePrior),
                                        std::max(.01,double(vy)))*57.295779513;
                                    if (g_roadCar.load()) {
                                        const auto& t=g_tyres.feel;
                                        const double axle=g_tyres.live ? wb::drift::axleBalance(t.frontUse,t.use[2],t.use[3],t.lock) : 1.;
                                        g_motion.step(dt,vy,angle,yawRate,g_carKg.load(),g_cfg.gear.weightFeel/100.,axle);
                                    }
                                    auto& meter=g_sessionDrift;
                                    const uint64_t hb=g_handbrakeAt.load(), hit=g_impactAt.load();
                                    const bool hadPoints=meter.run.points>0;
                                    // The meter sees the full sideslip (backwards is past 90), so spins show.
                                    const double moving=std::hypot(double(vx),double(vy));
                                    const double slip=moving>1. ? std::atan2(double(vx)*(sideSign?sideSign:kSidePrior),double(vy))*57.295779513 : angle;
                                    g_sideslip=float(slip); g_sideslipValid=moving>2.;
                                    meter.step(dt,slip,vy,speed*3.6,hit && ageMs(now,hit)<300,
                                        hb && ageMs(now,hb)<100,g_clutchPct.load()/100.,g_padThrottle.load(),g_roadCar.load());
                                    if (meter.endAge==0 && hadPoints) publishSlideEnd(now);
                                    g_driftAngle=meter.run.sliding ? float(std::abs(angle)) : 0.f;
                                    g_driftCombo=float(meter.run.points);
                                    g_driftMult=meter.run.mult;
                                    g_driftBest=float(meter.best);
                                    if (g_roadCar.load()) updateTandem(natives,veh,h,now);
                                } else if (paused || dt>.15 || !g_airborne.load()) interruptSlide(now);
                                // (airborne briefly: the run waits for the landing)

                            }
                        }
                        // Felt g for telemetry: sideways from yaw rate x speed (a left
                        // turn pushes you right), lengthways from the change in speed.
                        if (fresh && lastHeadingT > 0.0) {
                            // Speed history is local to the current driver session.
                            const double dt = tq - lastHeadingT;
                            if (dt > 0 && dt < 0.5) {
                                const double accel = (speed - lastSpeed) / dt;
                                // A hit: speed lost faster than any brakes manage (about 2.5 g).
                                // (over 20 ms or more, so a hitch's stale speed isn't a crash)
                                if (accel < -25.0 && dt >= 0.02) g_impactAt.store(now);
                                gLong += (-accel / 9.81 - gLong) * (1.0 - std::exp(-dt / 0.2));
                                g_gLong.store(static_cast<float>(std::clamp(gLong, -3.0, 3.0)));
                                // Nitro bar: drains while nitro really pushes, empty when the
                                // push ends (learning the bottle) or a press gives none.
                                {
                                    static wb::NitroModel nitro;
                                    static uint64_t nitroCar = 0, gearAt = 0;
                                    static int lastGear = -3;
                                    if (g_carModel != nitroCar) { nitroCar = g_carModel; nitro.level = 1.0; nitro.firing = false; }
                                    const int gearNow = g_gearShown.load();
                                    if (gearNow != lastGear) { lastGear = gearNow; gearAt = now; }
                                    nitro.burnS = g_cfg.hud.nitroBurn;
                                    nitro.refillS = g_cfg.hud.nitroRefill;
                                    const double before = nitro.baseline;
                                    wb::nitroStep(nitro, dt, g_nitroHeld.load(), g_padThrottle.load(std::memory_order_relaxed),
                                                    accel, speed, now - gearAt < 600);
                                    if (nitro.event == 1)
                                        log(fmt(L"Nitro: fired (%.1f m/s2 more push than before).", nitro.acc - before));
                                    else if (nitro.event == 3)
                                        log(L"Nitro: pressed at full throttle with no extra push - the bar now reads empty.");
                                    else if (nitro.event == 2) {
                                        if (nitro.learnedBurn > 0.0) {
                                            // Moves a quarter of the way each time, so one odd use cannot wreck it.
                                            const double burn = std::round((g_cfg.hud.nitroBurn * 0.75 + nitro.learnedBurn * 0.25) * 10.0) / 10.0;
                                            {
                                                std::lock_guard<std::mutex> lock(g_cfgLock);
                                                g_cfg.hud.nitroBurn = std::clamp(burn, 2.0, 30.0);
                                            }
                                            wchar_t buf[16];
                                            swprintf_s(buf, L"%.1f", g_cfg.hud.nitroBurn);
                                            iniWrite(L"HUD", L"NitroSeconds", buf, (iniFile()).c_str());
                                            log(fmt(L"Nitro: ran out after %.1f s; a full bottle lasts about %.1f s (bar now %.1f s).",
                                                    nitro.fireTime, nitro.learnedBurn, g_cfg.hud.nitroBurn));
                                        } else {
                                            log(fmt(L"Nitro: ran out after %.1f s.", nitro.fireTime));
                                        }
                                    }
                                    // The engine's own sign: nitro lets it rev past the limiter
                                    // (seen at 109-110% of redline, standing or moving). Held and
                                    // over the limit counts as firing, even with no push to see.
                                    {
                                        const double top = g_topRadS.load();
                                        const bool revsFresh = GetTickCount64() - g_revsAt.load() < 300;
                                        const bool overRev = revsFresh && top > 1.0 && g_engineRadS.load() > top * 1.04;
                                        static bool overLogged = false;
                                        static double overFor = 0.0, overGone = 0.0, overStartLevel = 1.0;
                                        if (g_nitroHeld.load() && overRev && !nitro.firing) {
                                            if (overFor == 0.0) overStartLevel = std::max(nitro.level, 0.15);
                                            overFor += dt; overGone = 0.0;
                                            nitro.level = std::max(0.02, nitro.level - dt / std::max(1.0, nitro.burnS));
                                            if (!overLogged) { overLogged = true; log(L"Nitro: firing (engine past its limiter while held)."); }
                                            g_nitroFiring.store(true);
                                        } else {
                                            // Still held, but the engine fell back under its limit for
                                            // 0.6 s: the bottle ran out. A long use teaches its size.
                                            if (g_nitroHeld.load() && overFor > 0.0 && !nitro.firing) {
                                                overGone += dt;
                                                if (overGone >= 0.6) {
                                                    nitro.level = 0.0;
                                                    if (overFor >= 2.0 && overStartLevel >= 0.7) {
                                                        const double learned = std::clamp(overFor / overStartLevel, 2.0, 30.0);
                                                        const double burn = std::round((g_cfg.hud.nitroBurn * 0.75 + learned * 0.25) * 10.0) / 10.0;
                                                        {
                                                            std::lock_guard<std::mutex> lock(g_cfgLock);
                                                            g_cfg.hud.nitroBurn = std::clamp(burn, 2.0, 30.0);
                                                        }
                                                        wchar_t buf[16];
                                                        swprintf_s(buf, L"%.1f", g_cfg.hud.nitroBurn);
                                                        iniWrite(L"HUD", L"NitroSeconds", buf, (iniFile()).c_str());
                                                        log(fmt(L"Nitro: ran out after %.1f s past the limiter; a full bottle lasts about %.1f s (bar now %.1f s).",
                                                                overFor, learned, g_cfg.hud.nitroBurn));
                                                    } else {
                                                        log(fmt(L"Nitro: ran out after %.1f s past the limiter.", overFor));
                                                    }
                                                    overFor = 0.0; overGone = 0.0;
                                                }
                                            }
                                            if (!g_nitroHeld.load()) { overLogged = false; overFor = 0.0; overGone = 0.0; }
                                            g_nitroFiring.store(nitro.firing);
                                        }
                                    }
                                    g_nitroLevel.store(static_cast<float>(nitro.level));
                                }
                            }
                            lastSpeed = speed;
                            g_gLat.store(static_cast<float>(std::clamp(yawRate * 3.14159265358979 / 180.0 * speed / 9.81, -3.0, 3.0)));
                        }
                        if (fresh) {
                            lastHeading = h;
                            lastHeadingT = tq;
                        }
                        // In the air, and the landing that follows.
                        {
                            const bool roadBlocked=!haveVel || g_hudBlocked.load() || g_menuOpen || g_wheelPaused.load();
                            const bool wasInAir=wasAir;
                            const bool air = natives.has(kIsEntityInAir) && natives.flag(kIsEntityInAir, veh);
                            if (air) {
                                if (!wasAir) { airSince = now; fall = 0.0f; }
                                if (haveVel) fall=std::min(fall,vz);
                            } else if (wasAir) {
                                const double j = wb::landingJolt(fall, (now - airSince) / 1000.0);
                                if (!roadBlocked && j>0 && now-airSince<=5000) {
                                    requestJolt(float(j),1,true); g_bumpAt=now;
                                }
                            }
                            wasAir = air;
                            // Over 5 s "in the air" is not a jump: ignore it rather than leave the wheel light.
                            const bool longAir = air && now - airSince > 5000;
                            static bool loggedLongAir = false;
                            if (longAir && !loggedLongAir) {
                                loggedLongAir = true;
                                log(L"Feel: the car reads as in the air for over 5 s; airborne lightness ignored until it lands.");
                            }
                            g_airborne.store(air && !longAir && now - airSince > 120);
                            const double* loads=g_tyres.live ? g_tyres.roadLoads : nullptr;
                            const bool grounded=(!air && !wasInAir) || longAir;
                            road.step(tq,vz,speed,loads,g_cfg.ffb.contactDetail/100.,!roadBlocked && grounded);
                            if (road.bump>.12) {
                                const auto seq=g_joltSeq.load();
                                requestJolt(float(road.bump),0);
                                if (seq!=g_joltSeq.load()) g_bumpAt=now;
                            }
                            g_rough=float(road.texture);
                            g_roadAt=now;
                            {   // the suspension (SuspFeel.h), with the same checks as its research capture
                                static wb::suspfeel::Feel suspFeel;
                                static uint64_t suspCar = 0;
                                static bool suspAir = false;
                                bool ok=false;
                                double depth[4]{};
                                unsigned mat[4]{}, off[4]{};
                                auto* const mine=g_playerGbPub.load();
                                const uint64_t owner=g_tyres.obj;
                                if (owner && owner!=suspCar) { suspCar=owner; suspFeel.newCar(); }
                                if (g_cfg.ffb.tyreData && !roadBlocked &&
                                    mine && owner && g_ownerOkGb.load()==mine && g_mineOwner.load()==owner) {
                                    const auto fr=wb::susp::sample(g_link.mem,owner,reinterpret_cast<uint64_t>(mine),g_ownerOff.load());
                                    if (fr.status==wb::susp::sampled && mine==g_playerGbPub.load() && owner==g_mineOwner.load()) {
                                        ok=true;
                                        for (int w=0;w<4;++w) { depth[w]=fr.wheels[w].depth; mat[w]=fr.wheels[w].material; off[w]=fr.wheels[w].offroad; }
                                    }
                                }
                                const bool landedNow=suspAir && !air;
                                suspAir=air;
                                suspFeel.step(depth,mat,off,speed,tq,ok && !air,landedNow);
                                if (suspFeel.learned)
                                    log(fmt(L"Surface %u learned: %ls.",suspFeel.learnedMaterial,
                                        wb::suspfeel::surfaceName(suspFeel.surfaces.of(suspFeel.learnedMaterial,false))));
                                if (std::fabs(suspFeel.kick)>0.02) { g_suspKick=float(suspFeel.kick); g_suspKickAt=GetTickCount64(); }
                                if (suspFeel.thump>0.02) { g_suspThump=float(suspFeel.thump); g_suspThumpAt=GetTickCount64(); }
                                g_suspRear=float(suspFeel.rear);
                                g_suspLight=float(suspFeel.light);
                                g_suspTexture=float(suspFeel.texture);
                                using S=wb::suspfeel::Surface;
                                g_surfRough=float(suspFeel.surf[int(S::RoughRoad)]);
                                g_surfSoft=float(suspFeel.surf[int(S::Soft)]);
                                g_surfLoose=float(suspFeel.surf[int(S::Loose)]);
                            }
                            captureRoad(tq,speed,vz,yawRate,loads,air,road,roadBlocked,
                                haveVel?vx*(sideSign?sideSign:kSidePrior):NAN,haveVel?vy:NAN,
                                yawSign?yawSign:kYawPrior);
                        }
                        // The feel now: your settings with the driving feel preset on top.
                        FfbConfig fx;
                        {
                            std::lock_guard<std::mutex> lock(g_cfgLock);
                            fx = g_cfg.ffb;
                            wb::SteeringConfig unused;
                            applyCar(g_cfg, fx, unused, g_cfg.wheelRotation);
                        }
                        const double latG = yawRate * 3.14159265358979 / 180.0 * speed / 9.81;
                        g_load.store(static_cast<float>(wb::alignLoad(latG, fx.gripLimit, fx.gripDrop / 100.0)));
                        // In a slide the front tyres still grip: the wheel keeps its weight
                        // and pulls toward opposite lock instead of going light.
                        if (tq - lastVelocityT > 0.15 || g_airborne.load() || paused || !std::isfinite(speed)) {
                            driftFeedback={}; clearSlide(false);
                        }
                        g_slideRisk=float(g_motion.risk);
                        const double csTarget = driftFeedback.target;
                        const double cs = driftFeedback.amount * fx.selfSteer / 100.0 * g_motion.pull * g_motion.balance;
                        const double grip = wb::awdGripFactor(slip, fx.gripLoss / 100.0, fx.awdPull / 100.0,
                                                                g_padThrottle.load(std::memory_order_relaxed));
                        g_grip.store(static_cast<float>(grip + (1.0 - grip) * cs));
                        // Tyre force feedback: the weight and grip from the car's own
                        // tyres instead of the estimates from its turning and sliding
                        // (the fronts say themselves when they are at their limit).
                        {
                            // Crossing over between the estimates and the tyres in
                            // about 0.15 s, both ways (TyreFeel.h Blend).
                            static wb::tyre::Blend blend;
                            static uint64_t blendAt = 0;
                            const double bdt = blendAt ? (now - blendAt) / 1000.0 : 2.0;
                            blendAt = now;
                            const double mix = blend.step(g_tyres.live, bdt);
                            if (mix > 0.0) {
                                g_load.store(static_cast<float>(wb::tyre::Blend::mixValue(g_load.load(), g_tyres.feel.load, mix)));
                                g_grip.store(static_cast<float>(wb::tyre::Blend::mixValue(g_grip.load(), g_tyres.feel.grip, mix)));
                            }
                        }
                        // The synthetic slide load floor is only a fallback when tyres are unavailable.
                        if (cs > 0.0 && !g_tyres.live) g_load.store(std::max(g_load.load(), static_cast<float>(0.7 * cs)));
                        if (g_roadCar.load()) g_load.store(float(std::clamp(g_load.load()*g_motion.massGain,0.,1.)));
                        g_csTarget.store(static_cast<float>(csTarget));
                        g_csAmount.store(static_cast<float>(cs));
                        if(haveVel && tq-lastVelocityT<=.15 && !paused)g_alignAt.store(now);
                        if (g_cfg.feelLog && cs > 0.3) {
                            static uint64_t csLogAt = 0;
                            if (now - csLogAt > 1000) {
                                csLogAt = now;
                                log(fmt(L"Feel: slide %.0f deg, counter-steer target %.0f deg %ls, pull %.0f%%.", slip,
                                        std::fabs(csTarget), csTarget >= 0 ? L"right" : L"left", cs * 100.0));
                            }
                        }
                        if (g_cfg.feelLog) {
                            static double peak = 0.0;
                            static uint64_t peakAt = 0;
                            peak = std::max(peak, std::fabs(latG));
                            if (now - peakAt > 10000) {
                                if (peak > 0.05) log(fmt(L"Feel: peak sideways %.2f g in the last 10 s (grip limit %.2f g).", peak, fx.gripLimit));
                                peak = 0.0;
                                peakAt = now;
                            }
                        }

                    }
                }
            }
            if(driving&&gearSlot.enabled.load())gearboxTick(natives,camVeh,speed);
            if (!driving && g_driving.load()) {
                finishRoadCapture();
                g_driverSession.store(0);
                clearSlide(false); g_carKg=0; physicsSession=0;
                if (g_cruiseOn.exchange(false)) log(L"Cruise control off (left the driver seat).");
                tyreTick(false, 0.0);
                g_launchState.store(0);
                g_roadCar=false;g_excludedVehicle=false;setTransmissionModel(0);
                g_hillGrade=0;g_lugWarning=0;
                g_creeping.store(false);
                rememberEngine(g_car.veh, g_car.ignition.off || g_stalled.load());
            }
            if (!driving && g_stalled.load()) {
                // Release the auto-start lock without restarting a stalled engine.
                if (g_stalledVeh.valid() && natives.engineControl) natives.engineOn(g_stalledVeh, false, true, false);
                g_stalled.store(false);
                g_stalledVeh = {};
            }
            if (!driving) {
                lastHeadingT = 0.0; yawRate=slip=0; road.reset(); wasAir=false; airSince=0; fall=0;
                g_airborne.store(false);
                driftFeedback = {};
                g_ignitionBlock.store(false);
                g_csAmount.store(0.0f);
                g_load.store(0.0f); g_grip.store(1.0f); g_rough.store(0.0f);
            }
            const double camStart = hudSeconds();
            cockpitTick(natives, camVeh, ped);
            cabinWheelTick(natives, camVeh);
            radarTick(natives, camVeh);
            nativeSwingTick(natives, camVeh, camStart);
            const double camEnd = hudSeconds();
            // Script cadence includes render waits. Time in cockpitTick is CPU-side only.
            static double windowStart = 0, tickCost = 0;
            static int samples = 0;
            static bool wasCockpit = false;
            const bool showing = g_cockpit.rendering;
            if (!driving || g_hudBlocked.load() || showing != wasCockpit || !windowStart) {
                windowStart = driving && !g_hudBlocked.load() ? camEnd : 0;
                samples = 0;
                tickCost = 0;
                wasCockpit = showing;
            } else {
                ++samples;
                tickCost += camEnd - camStart;
                if (camEnd - windowStart >= 5.0) {
                    log(fmt(L"Camera timing: %ls, %.1f script ticks/s, camera calls %.3f ms/tick.",
                            showing ? L"cockpit" : L"game", samples / (camEnd - windowStart), 1000 * tickCost / samples));
                    windowStart = camEnd;
                    samples = 0;
                    tickCost = 0;
                }
            }
            g_driving.store(driving);
            g_speedMs.store(std::isfinite(speed) ? speed : 0.0f);
        }
        g_heartbeat.store(GetTickCount64());
        ensureWheelThread();
        ensurePauseWatch();
        static int brandSeen = 0;
        if (g_ui.ok && g_wheelBrandVersion.load() != brandSeen) {
            // A wheel (maybe another brand) connected: its own button layout.
            brandSeen = g_wheelBrandVersion.load();
            if (buttonSection() != g_loadedButtonSection) {
                std::lock_guard<std::mutex> lock(g_cfgLock);
                loadButtonLayout(buttonSection());
            }
            rememberSaved();
        }
        updateGearMode(g_driving.load());
        if(g_edit.active && !mousehud::canEdit()) finishLayout(false);
        mousehud::early();
        drawHud();
        drawTelemetry();
        drawGear();
        drawWheelStatus();
        // Changes save themselves a moment after they are made, so a reload
        // (Insert, or an update) never loses them.
        {
            static uint64_t dirtySince = 0;
            const uint64_t t = GetTickCount64();
            if (!g_menuDirty) dirtySince = 0;
            else if (!dirtySince) dirtySince = t;
            else if (t - dirtySince > 800) {
                saveMenu();
                g_menuDirty = false;
                dirtySince = 0;   // saved quietly
            }
        }
        cabinTick();
        g_mouseRows.clear();
        drawMenu();
        mousehud::frame();
        waitMs(0);
    }
}

}  // namespace

// Marks this build, so a copy can tell its own kind from the older,
// MOZA-named plugin files.
extern "C" __declspec(dllexport) const char* WheelBridgeBuild() { return "0.9.2-beta"; }

// File names went brand-neutral (WheelBridge.asi / .ini / .log). Old files:
// - this build under an old name (MozaWheelBridge*.asi): renamed to
//   WheelBridge.asi, or switched off (.disabled) when WheelBridge.asi is there;
// - an older build still loaded beside this one: its file is switched off and
//   this copy waits for the next start (two copies would fight over the wheel).
// False: stay idle this session. ViceHook reports each plugin by its file in
// the mods folder (it runs a copy), so renaming the file is safe.
bool takeOverOldFiles(HMODULE self) {
    auto lowerName = [](const std::wstring& path) {
        std::wstring n = path.substr(path.find_last_of(L"\\/") + 1);
        for (auto& ch : n) ch = static_cast<wchar_t>(towlower(ch));
        return n;
    };
    wchar_t buf[MAX_PATH * 4] = {};
    const DWORD len = GetModuleFileNameW(self, buf, static_cast<DWORD>(std::size(buf)));
    const std::wstring mine(buf, len);
    if (lowerName(mine).rfind(L"mozawheelbridge", 0) == 0) {
        const std::wstring target = g_dir + L"WheelBridge.asi";
        if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) {
            MoveFileExW(mine.c_str(), (mine + L".disabled").c_str(), MOVEFILE_REPLACE_EXISTING);
            log(L"Old file name " + lowerName(mine) + L": WheelBridge.asi is there, so this copy is switched off (.disabled).");
            return false;
        }
        if (MoveFileW(mine.c_str(), target.c_str())) log(L"Renamed " + lowerName(mine) + L" to WheelBridge.asi.");
        return true;
    }
    HMODULE mods[1024];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes)) return true;
    bool older = false;
    for (DWORD k = 0; k < bytes / sizeof(HMODULE); ++k) {
        if (mods[k] == self) continue;
        const DWORD l = GetModuleFileNameW(mods[k], buf, static_cast<DWORD>(std::size(buf)));
        const std::wstring path(buf, l);
        if (lowerName(path).find(L"mozawheelbridge") == std::wstring::npos) continue;
        if (GetProcAddress(mods[k], "WheelBridgeBuild")) continue;   // this build under an old name: it stands aside
        older = true;
        if (MoveFileExW(path.c_str(), (path + L".disabled").c_str(), MOVEFILE_REPLACE_EXISTING))
            log(L"Older plugin file " + lowerName(path) + L" switched off (.disabled).");
    }
    if (older) log(L"An older Wheel Bridge is running this session: restart the game once to use WheelBridge.asi.");
    return !older;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
        HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
        auto registerScript = hook ? proc<RegisterScript>(hook, "scriptRegister") : nullptr;
        g_wait = hook ? proc<ScriptWait>(hook, "scriptWait") : nullptr;
        if (!registerScript || !g_wait) return FALSE;  // not loaded by ViceHook
        initPaths();
        if (!takeOverOldFiles(module)) return TRUE;   // stays loaded but idle this session
        registerScript(module, scriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        // Process exit: touch nothing (forces expire on their own).
        if (reserved) return TRUE;
        // Unload: the wheel thread holds a module reference, so it has already
        // ended and cleaned up by now.
        HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
        auto unregisterScript = hook ? proc<UnregisterScript>(hook, "scriptUnregister") : nullptr;
        if (unregisterScript) unregisterScript(module);
        if (g_ui.unreg) g_ui.unreg(onKey);
        if (g_workerThread) { CloseHandle(g_workerThread); g_workerThread = nullptr; }
    }
    return TRUE;
}
