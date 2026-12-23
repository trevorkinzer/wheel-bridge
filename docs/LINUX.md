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
| `[ForceFeedback]` | `Strength=85` `Centering=100` `RollingReturn=55` `FullForceAngle=20` `Stiffness=80` `Damper=100` |
| `[Steering]` | `Gain=1.30` `SpeedBoost=150` `CenterSoftness=0` `GameDeadzoneCompensation=20` |

The `hid-tmff2` driver scales every force too: by default the total to 61 %, spring and damper to 30 %. Its `gain`, `spring_level` and `damper_level` are in `/sys/bus/hid/drivers/tmff2/*/`. The mod leaves them alone and writes them to its log.

## D-pad and radio

The wheel's D-pad is off until you give it something to do, in the menu under **Button mapping**:

- **Wheel D-pad as D-pad** makes it the controller's D-pad.
- Or select any item, press Enter and then a D-pad direction. That direction then does only this, also with the switch above on.

In a car the game's radio is on D-pad left: hold it and the radio stays open. To change station with the shift paddles meanwhile:

1. Turn on **Wheel D-pad as D-pad**, or give **D-pad left - radio (hold)** a button.
2. Set **Radio - next station** and **Radio - previous station** to the paddles, and **Radio - on / off** to any button if you like.

These three may share a button with another job. While the radio is held open they do only the radio's; otherwise the paddles shift as always.

## Force feedback drivers

From the community's [list of wheels on Linux](https://github.com/JacKeTUs/linux-steering-wheels), which also says how well each one works. Only the T300RS was tried with this mod.

| Wheel | Driver |
|---|---|
| MOZA, Asetek, Cammus, VRS, PXN, FFBeast, Turtle Beach VelocityOne Race | In the kernel from Linux 6.15. A model newer than your kernel, such as the PXN VD6: [universal-pidff](https://github.com/JacKeTUs/universal-pidff) |
| Simucube, OpenFFBoard, AccuForce Pro, Simagic with old firmware (M10) | In the kernel; Linux 6.15 or newer is better |
| Simagic Alpha and EVO | [simagic-ff](https://github.com/JacKeTUs/simagic-ff) |
| Fanatec | [hid-fanatecff](https://github.com/gotzl/hid-fanatecff) |
| Logitech G25, G27, G29, Driving Force, G923 (PlayStation) | [new-lg4ff](https://github.com/berarma/new-lg4ff): the kernel's own driver lacks most effects |
| Logitech G920, G923 (Xbox) | In the kernel |
| Logitech G Pro | [hid-logitech-hidpp](https://github.com/JacKeTUs/hid-logitech-hidpp), patched |
| Thrustmaster T300RS, T248, TX, TS-XW | [hid-tmff2](https://github.com/Kimplul/hid-tmff2) |
| Thrustmaster TMX | [hid-tminit](https://github.com/NKkrisz/Thrustmaster_TMX_Linux_Driver) |

An Asetek base needs its "high torque mode" switched on after every start: [asetek_wheelbase_cli](https://github.com/moonrail/asetek_wheelbase_cli).

## Direct-drive bases and separate pedals

One person has driven a Simucube 2 Pro with VNM pedals and shifter and a Simagic TB-1 handbrake on this port; nobody has tried the other bases yet. Go slowly and [say how it went](https://github.com/trevorkinzer/wheel-bridge/issues/new/choose).

1. **Simucube base.** The kernel's own driver runs it. Use base firmware 1.0.49 or newer and, better, Linux 6.15 or newer. [Granite Devices' guide](https://granitedevices.com/wiki/Using_Simucube_wheel_base_in_Linux) covers the rest. Set the steering range in Simucube's own software, and the same number in the mod's menu.
2. **VNM pedals and Simagic handbrake** need [rule B](../README.md#rule-b-separate-pedals-and-handbrakes), and so may other separate pedals and handbrakes.
3. **Keep your hands clear of the wheel's spokes for the first start.** The mod lowers its overall strength to 20 % the first time it sees a Simucube, Asetek, Cammus, VRS, Simagic, PXN (not the V10), AccuForce, FFBeast, OpenFFBoard, MMOS or Logitech G Pro. Raise it in small steps. It does not do this for MOZA, Fanatec and Turtle Beach: lower **Overall strength** yourself. If the base gave no force feedback, the mod starts at 20 % again the next time: do not raise the strength to look for it.
4. Park and open the menu: **Calibrate pedals** first (until then a pedal may do nothing or the wrong thing), then **Shifter** to assign the gears, then the buttons.

A Simucube also starts with force feedback settings of its own, set by a Simucube 2 Pro owner while driving; those you changed yourself are kept:

| Menu | Start |
|---|---|
| Overall strength | 20 |
| Centering, Return when rolling | 95 |
| Full force at angle | 40 |
| Full centering at | 75 |
| Spring stiffness | 30 |
| Damper (anti-bounce) | 50 |
| Lighter when sliding | 90 |
| Counter-steer pull | 70 |
| Road texture, Game rumble | 60, 20 |
| Kerb kicks, Front thump, Rear vibration | 25, 30, 20 |
| Light over crests, Suspension texture | 35, 20 |
| Surface feel, Wet roads | 30, 30 |

That owner also has the left stick dead zone and **Small-turn boost** at 0. The mod does not set these two: set **Small-turn boost** to 0 only together with that dead zone, otherwise small turns do nothing.

With these bases USB pedals are used by themselves once they are found. Until then a Simucube gives the car no throttle or brake, and the others use the pedals wired to the base. To always use those, set `PedalsOnBase=1` in the base's section, such as `[Profile.Simucube]`.

With a MOZA, Logitech, Thrustmaster, Fanatec or Turtle Beach wheel, separate USB pedals need `SeparateDevice=1` in `[Pedals]`.

A steering wheel with its own USB cable is found by its name. If its buttons do nothing, look for it under "attached game controller(s)" in `WheelBridge.log` and add part of its name to `AlsoNames` in `[Shifter]`.

| Problem | Check |
|---|---|
| No force feedback, "Block Load Full" in `dmesg` | A known fault after switching the base on: [simucube2_rebind](https://github.com/T-Fork/simucube2_rebind) reconnects its driver |
| "has motors, but this user may not write" in the launcher's log | Your user has no access to the base: see Granite Devices' guide above |
| Strong pulls are capped | On Linux 7.1 and newer, and with universal-pidff on any kernel, the driver reads the limit of leftward forces wrongly. The mod stays within two thirds of the base's force there, so both sides are equal |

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
| Handbrake or pedals not found | The [rule for your device](../README.md#1-prepare-your-hardware), and that it was plugged in again afterwards |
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
