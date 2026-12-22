# Linux port: details

Install steps and tested hardware are in the [README](../README.md).

## Where the files are

`wheel-bridge.so` holds everything. At the first start it unpacks its artwork, sounds and settings into `~/.local/share/PengVIn/mods/.pengvin/data/wheel-bridge`, or the same place under your own mods folder. `WheelBridge.ini` and `WheelBridge.log` are there too. An update replaces the artwork and sounds, never `WheelBridge.ini` or skins you added.

If you built the mod as a folder, all of this is in `mods/wheel-bridge` instead. PengVIn runs neither while both are there: to change over, copy your `WheelBridge.ini` across and move the folder out of `mods`.

## Build from source

You need CMake, a C++17 compiler and PengVIn's source, by default in `~/PengVIn`.

```sh
git clone https://github.com/trevorkinzer/wheel-bridge.git
cd wheel-bridge
cmake -B build-linux
cmake --build build-linux -j
```

This makes `build-linux/wheel-bridge.so`, the file of the releases. To install the mod as a folder instead:

```sh
cmake --install build-linux --prefix ~/.local/share/PengVIn/mods/wheel-bridge
```

If PengVIn's source is elsewhere, add `-DPENGVIN_SDK=<PengVIn source>/crates/pengvin-mod/include` to the first `cmake`.

## T300RS settings

Chosen in the game, with the driver's default limits:

| Section in `WheelBridge.ini` | Values |
|---|---|
| `[ForceFeedback]` | `Strength=90` `Centering=80` `RollingReturn=80` `FullForceAngle=30` `Stiffness=30` `Damper=100` |
| `[Steering]` | `Gain=1.30` `SpeedBoost=150` `CenterSoftness=50` |

The `hid-tmff2` driver scales every force too: by default the total to 61 %, spring and damper to 30 %. Its `gain`, `spring_level` and `damper_level` are in `/sys/bus/hid/drivers/tmff2/*/`. The mod leaves them alone and writes them to its log.

## Troubleshooting

Check your devices with the game closed. `linux-probe` comes with the [build](#build-from-source):

```sh
build-linux/linux-probe          # lists the controllers and prints what moves
build-linux/linux-probe force    # MOVES THE WHEEL, gently: are the directions right?
build-linux/linux-probe still    # does something pull the wheel to center at a standstill?
```

| Problem | Check |
|---|---|
| No force feedback | `hid-tmff2` is installed, and the wheel was plugged in again afterwards |
| Handbrake not found | The udev rule and the command below it in the README |
| No manual gearbox | `WheelBridge.log`: the game's code differs or another mod changed it. The rest still works |
| The shifter also presses buttons | The mod hides the devices it knows from PengVIn. Report yours with its USB id |
| The mod does not start | `~/.local/share/PengVIn/mods/.pengvin/logs/wheel-bridge.log`. The download needs glibc 2.38 and GCC 13's libstdc++ or newer (Ubuntu 24.04, Fedora 39, Debian 13) |
| "Duplicate mod id" | The mod is there twice, as a file and as a folder: [keep one](#where-the-files-are) |
| "Already enabled" or "already installed" when adding | Delete the old `wheel-bridge.so` first |

Attach [`WheelBridge.log`](#where-the-files-are) when you [report a problem](https://github.com/trevorkinzer/wheel-bridge/issues/new/choose), after checking it for anything private.

**A fault in hid-tmff2** (seen in r328 on a T300RS): a damper changed while loaded comes out as a spring, and the wheel returns to center by itself. The mod avoids it by loading a changed damper as a new effect.

## How it is built

`src/WheelBridge.cpp` is compiled for Linux with small stand-ins for the platform calls it makes, all in `src/platform/linux/`:

| File | Job |
|---|---|
| `devices.cpp`, `Effects.h` | Wheel, pedals, shifter and force feedback, on evdev |
| `VirtualPad.cpp` | The gamepad the game sees, on uinput |
| `GearHook.cpp` | The gearbox, through PengVIn's hooks |
| `host.cpp` | PengVIn's mod API |
| `InOneFile.cpp`, `InFolder.cpp`, `AssetPack.h` | The two ways the mod is packaged |
| `win32.cpp`, `IniFile.*`, `include/` | Files, settings, threads and timers |

`ctest --test-dir build-linux -j` runs the Linux tests with a made-up wheel on `/dev/uinput`; no game needed. No force effect outlives a second, so the wheel lets go even if the game crashes.
