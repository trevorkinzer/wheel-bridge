# Linux port: details

Install steps and tested hardware are in the [README](../README.md).

## T300RS settings

Chosen in the game, with the driver's default limits:

| Section in `WheelBridge.ini` | Values |
|---|---|
| `[ForceFeedback]` | `Strength=90` `Centering=80` `RollingReturn=80` `FullForceAngle=30` `Stiffness=30` `Damper=100` |
| `[Steering]` | `Gain=1.30` `SpeedBoost=150` `CenterSoftness=50` |

The `hid-tmff2` driver scales every force too: by default the total to 61 %, spring and damper to 30 %. Its `gain`, `spring_level` and `damper_level` are in `/sys/bus/hid/drivers/tmff2/*/`. The mod leaves them alone and writes them to its log.

## Troubleshooting

Check your devices with the game closed:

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
| The mod does not start | `~/.local/share/PengVIn/mods/.pengvin/logs/wheel-bridge.log` |

`WheelBridge.log` is in the mod's folder. Attach it when you [report a problem](https://github.com/trevorkinzer/wheel-bridge/issues/new/choose), after checking it for anything private.

**A fault in hid-tmff2** (seen in r328 on a T300RS): a damper changed while loaded comes out as a spring, and the wheel returns to center by itself. The mod avoids it by loading a changed damper as a new effect.

## How it is built

`src/WheelBridge.cpp` is compiled for Linux with small stand-ins for the platform calls it makes, all in `src/platform/linux/`:

| File | Job |
|---|---|
| `devices.cpp`, `Effects.h` | Wheel, pedals, shifter and force feedback, on evdev |
| `VirtualPad.cpp` | The gamepad the game sees, on uinput |
| `GearHook.cpp` | The gearbox, through PengVIn's hooks |
| `host.cpp` | PengVIn's mod API |
| `win32.cpp`, `IniFile.*`, `include/` | Files, settings, threads and timers |

`ctest --test-dir build-linux -j` runs the Linux tests with a made-up wheel on `/dev/uinput`; no game needed. No force effect outlives a second, so the wheel lets go even if the game crashes.
