# Wheel Bridge for PengVIn

Racing wheel, pedals, H-shifter and handbrake for GTA VI on Linux, with force feedback.

This is an unofficial port of [Wheel Bridge](https://github.com/maruyamajin/wheel-bridge) 0.9.2-beta by maruyamajin, as a native PengVIn mod. Please report problems with it [here](https://github.com/trevorkinzer/wheel-bridge/issues), not to the original author.

**Beta** · Single-player only · GTA VI build **1.0.2.1** only · PengVIn **0.3.1** (mod API 1.4)

## Tested hardware

These are the only devices driven so far, all in the game:

| Device | What works |
|---|---|
| **Thrustmaster T300RS GT** | Steering, throttle, brake, clutch, force feedback |
| **Thrustmaster TH8A** | Gears, neutral and reverse (5th to 7th not driven yet) |
| **ODDOR HANDBRAKE** | Analog handbrake |
| **Simucube 2 Pro** | Steering, force feedback (driven by [Sartic](#thanks)) |
| **VNM Pedal V2** and **VNM Shifter V2** | Throttle and brake; shifting up and down (Sartic) |
| **Simagic TB-1** | Handbrake (Sartic) |

**Prepared, not driven yet:**

- **Wheels:** Simucube 1 and the other Simucube 2 models, Asetek, Cammus, VRS DirectForce Pro, Simagic, PXN, Lite Star GT987, AccuForce Pro, FFBeast, OpenFFBoard, MMOS, and more Logitech models (G Pro, G923 in PlayStation mode, Driving Force Pro, MOMO). MOZA, Fanatec, Turtle Beach and the other Logitech wheels come from the original mod.
- **USB pedals and handbrakes:** the other VNM models, Simagic TB-RS, Heusinkveld, Asetek, Cammus, Fanatec, Simsonn and [others](packaging/linux/70-sim-racing.rules).
- **Steering wheels with their own USB cable:** Conspit.

They are recognized by their USB ids or name; made-up devices stood in for some of them in the tests. [Details](docs/LINUX.md#direct-drive-bases-and-separate-pedals).

Other devices may work, but nobody has tried them on this port. [Tell me how yours goes](https://github.com/trevorkinzer/wheel-bridge/issues/new/choose).

## Install

### 1. Prepare your hardware

Do only the rows for devices you have, then unplug those devices and plug them in again.

| Device | What to do |
|---|---|
| Thrustmaster T300RS | Install [hid-tmff2](https://github.com/Kimplul/hid-tmff2) for force feedback. On Arch and CachyOS: `hid-tmff2-dkms-git` from the AUR |
| Thrustmaster TH8A | Nothing |
| ODDOR HANDBRAKE | [Rule A](#rule-a-oddor-handbrake) |
| Simucube base | No driver to install. Base firmware 1.0.49 or newer; Linux 6.15 or newer is better. [More](docs/LINUX.md#direct-drive-bases-and-separate-pedals) |
| Cammus, VRS or MMOS base; separate USB pedals or handbrake | [Rule B](#rule-b-separate-pedals-and-handbrakes) |
| VNM shifter, Conspit wheel on its own USB cable | Nothing |
| Another wheel | Install the [driver it needs](docs/LINUX.md#force-feedback-drivers), if any |

#### Rule A: ODDOR handbrake

Linux ignores this handbrake without it.

```sh
sudo curl -fLo /etc/udev/rules.d/70-oddor-handbrake.rules https://raw.githubusercontent.com/trevorkinzer/wheel-bridge/linux-port/packaging/linux/70-oddor-handbrake.rules
sudo udevadm control --reload
```

#### Rule B: separate pedals and handbrakes

Linux may give you no access to devices with few or no buttons unless a rule says so. This one covers [these devices](packaging/linux/70-sim-racing.rules); if you installed it before, install it again for the new ones.

```sh
sudo curl -fLo /etc/udev/rules.d/70-sim-racing.rules https://raw.githubusercontent.com/trevorkinzer/wheel-bridge/linux-port/packaging/linux/70-sim-racing.rules
sudo udevadm control --reload
```

### 2. Add the mod

1. In PengVIn's launcher open **Mods**. If no mods folder is set yet, set one with **Choose folder**.
2. Under **Browse**, find **Wheel Bridge** and install it.
3. Under **Installed**, switch it on. Restart the game if it was running.

**By hand instead:** download [`wheel-bridge.so`](https://github.com/trevorkinzer/wheel-bridge/releases/latest/download/wheel-bridge.so), then press **Add mod** and choose it. You can also [build it yourself](docs/LINUX.md#build-from-source).

### 3. Set it up in the game

Get in a car, park, and press <kbd>&#92;</kbd> to open the menu. Arrows move and change, Enter selects, Backspace goes back.

1. **Force feedback > Overall strength:** start around 40 and raise it in small steps. Most direct-drive bases start at 20 by themselves, but not MOZA, Fanatec or Turtle Beach: lower those before you drive. Keep your hands clear of the spokes the first time.
2. **Calibrate pedals:** needed for separate USB pedals. With a MOZA, Logitech, Thrustmaster, Fanatec or Turtle Beach wheel, first set `SeparateDevice=1` in `[Pedals]` of [`WheelBridge.ini`](docs/LINUX.md#where-the-files-are). Until then a pedal may do nothing or the wrong thing. On a T300RS it is automatic.
3. **Shifter:** assign each gear, then turn on **Gearbox & clutch > Manual gearbox**.
4. **Button mapping:** any button or D-pad direction can have any job. **Wheel D-pad as D-pad** makes the whole D-pad work as a controller's. [Radio on the shift paddles](docs/LINUX.md#d-pad-and-radio).
5. **Steering > Softer around center:** optional. Less twitchy near the middle, without a dead zone.
6. **First person:** give **First person on / off** a button, under **Button mapping**. The mod's field of view, seat position and **Hide the driver** apply to this camera, not to the game's own first person.

More settings appear with **Show advanced settings**, near the end of the main menu. The [T300RS settings I use](docs/LINUX.md#t300rs-settings) are a good place to start.

## Update

Close the game first. Your settings are kept.

- **Installed from Browse:** open **Mods** and press **Update** on Wheel Bridge. A new release shows up there once PengVIn's catalog lists it.
- **Added by hand:** press **Open folder** in **Mods** and delete `wheel-bridge.so`. Then install Wheel Bridge from **Browse**, or add the [new file](https://github.com/trevorkinzer/wheel-bridge/releases/latest/download/wheel-bridge.so) with **Add mod**.

## Limits

- **Not available:** RPM lights on the wheel, the 1:1 steering wheel and moving gear stick in the car, the car radar, head tracking, mouse editing of the HUD, setup codes and automatic HUD brightness.
- Stalls and hills use an average car's weight.
- A keyboard key you bind also reaches the game: choose one it doesn't use.
- **Not tried on Linux yet:** steering assists, telemetry, and keyboard and controller bindings.
- On any other game build the mod turns itself off.

Something wrong? See [troubleshooting](docs/LINUX.md#troubleshooting).

## Thanks

- **Sartic** tested the mod on their own gear (Simucube 2 Pro, VNM pedals and shifter, Simagic handbrake), sent logs and settings, and helped define the default settings for Simucube bases.
- **[JacKeTUs](https://github.com/JacKeTUs)** collects the USB ids of sim racing hardware for Linux. Most of the devices this mod recognizes come from those lists.
- **IamN4m3l3ss** sent logs and settings from a MOZA R3.
- **willab64** pointed me to JacKeTUs's repositories.

## Credits and license

Wheel Bridge is made by [maruyamajin](https://github.com/maruyamajin/wheel-bridge). Linux port by [trevorkinzer](https://github.com/trevorkinzer). Other credits are in [NOTICE.md](NOTICE.md).

[GPL-3.0-or-later](LICENSE). Not affiliated with Rockstar Games, Take-Two or any hardware maker.
