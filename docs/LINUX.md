# Wheel Bridge on Linux, for PengVIn

An unofficial port of [Wheel Bridge](https://github.com/maruyamajin/wheel-bridge) 0.9.0-beta to Linux, as a native mod (`WheelBridge.so`) for PengVIn. No VODKA, ViceHook, Wine or SDL3 needed. Problems with this port belong in this repository, not with the original author.

## What works

Tried in the game on CachyOS with PengVIn 0.3.1 (mod API 1.4), GTA VI build **1.0.2.1**:

| Device | USB id | State |
|---|---|---|
| **Thrustmaster T300RS GT** | `044f:b66e` | Steering, pedals and force feedback, with the [hid-tmff2](https://github.com/Kimplul/hid-tmff2) driver |
| **Thrustmaster TH8A** shifter | `044f:b660` | H-pattern gears, neutral and reverse. 1st to 4th driven so far |
| **ODDOR HANDBRAKE** | `1021:1888` | Analog handbrake, with the [udev rule below](#oddor-handbrake) |

Other wheels that Linux shows with their axes and force feedback should work too, but nobody has tried them. Reports are welcome.

**Not available:** RPM lights on the wheel, and the 1:1 steering wheel in the car.

On any other game build the mod switches itself off. If only the gearbox code differs, or another mod already changed it, you still drive, without the manual gearbox.

## Install

1. For a Thrustmaster wheel, install `hid-tmff2` (on Arch and CachyOS: `hid-tmff2-dkms-git` from the AUR), then unplug the wheel and plug it back in.
2. Build and install. You need CMake, a C++17 compiler and PengVIn's source for its `pengvin_mod.h`:

   ```sh
   cmake -B build-linux -DPENGVIN_SDK=<PengVIn source>/crates/pengvin-mod/include
   cmake --build build-linux -j
   cmake --install build-linux --prefix ~/.local/share/PengVIn/mods/wheel-bridge
   ```

   Without `PENGVIN_SDK`, the source is expected in `~/PengVIn`. Installing again keeps your `WheelBridge.ini`.
3. In PengVIn's launcher open **Mods**, choose `~/.local/share/PengVIn/mods` and switch on **Wheel Bridge**. Restart the game if it was running.
4. In a car, press `\` for the menu. Map the gears under **Shifter**, and switch on **Gearbox & clutch > Manual gearbox**.

Start with **Force feedback > Overall strength** low, around 40, and raise it from there.

### ODDOR HANDBRAKE

It declares a vendor-specific USB class, so the kernel's HID driver skips it, and desktops give the user no access to it. This rule fixes both:

```sh
sudo cp packaging/linux/70-oddor-handbrake.rules /etc/udev/rules.d/
sudo udevadm control --reload
```

Then unplug the handbrake and plug it back in. Wheel Bridge finds it by itself.

## Settings to start from on a T300RS

Chosen in the game with the driver's default limits:

| Section | Values |
|---|---|
| `[ForceFeedback]` | `Strength=90` `Centering=80` `RollingReturn=80` `FullForceAngle=30` `Stiffness=30` `Damper=100` |
| `[Steering]` | `Gain=1.30` `SpeedBoost=150` `CenterSoftness=50` |

`hid-tmff2` also scales every force: by default the total to 61 %, spring and damper to 30 %. Its `gain`, `spring_level` and `damper_level` are in `/sys/bus/hid/drivers/tmff2/*/`. They are your limits, so the mod only writes them to its log.

## Added in this port

**Steering > Softer around center** (`CenterSoftness`, 0 to 80 %, 0 by default): less steering per degree around center, without a dead zone and with the same full lock.

## Checking your devices

```sh
build-linux/linux-probe          # lists the controllers and prints what moves
build-linux/linux-probe force    # MOVES THE WHEEL, gently: are the directions right?
build-linux/linux-probe still    # does something pull the wheel to center at a standstill?
```

`still` exists because of a fault in `hid-tmff2` (seen in r328 on a T300RS): a damper that is changed while loaded comes out as a spring, and the wheel returns to center by itself. The mod loads a changed damper as a new effect instead, so it is not affected.

## When something is wrong

- `WheelBridge.log`, in the mod's folder: devices, gearbox and force feedback.
- `~/.local/share/PengVIn/mods/.pengvin/logs/wheel-bridge.log`: why the mod did not start.
- A shifter or handbrake also acting as a gamepad: the mod hides the known ones from PengVIn. Report others with their USB id.

## How it is built

`src/WheelBridge.cpp` is compiled for Linux with small stand-ins for the Windows and ViceHook calls it makes, all in `src/platform/linux/`:

| File | Stands in for |
|---|---|
| `devices.cpp`, `Effects.h` | DirectInput, on evdev and its force feedback |
| `VirtualPad.cpp` | SDL3's virtual gamepad, on uinput |
| `GearHook.cpp` | the gearbox hook, through PengVIn's own hooks |
| `host.cpp` | ViceHook, on PengVIn's mod API |
| `win32.cpp`, `IniFile.*`, `include/` | the rest of Windows |

`ctest --test-dir build-linux -j` runs the Linux tests. They load the mod in a stand-in PengVIn and drive it with a made-up wheel on `/dev/uinput`, with no game needed. No force effect outlives a second, so the wheel lets go even if the game crashes.
