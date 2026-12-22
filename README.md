# Wheel Bridge for PengVIn

Racing wheel, pedals, H-shifter and handbrake for GTA VI on Linux, with force feedback.

This is an unofficial port of [Wheel Bridge](https://github.com/maruyamajin/wheel-bridge) 0.9.0-beta by maruyamajin, as a native PengVIn mod. Please report problems with it [here](https://github.com/trevorkinzer/wheel-bridge/issues), not to the original author.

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

Attaching by itself after a reboot is not confirmed yet. If the handbrake is missing, run this once:

```sh
echo 1021 1888 | sudo tee /sys/bus/usb/drivers/usbhid/new_id
```

#### Rule B: separate pedals and handbrakes

Linux may give you no access to devices with few or no buttons unless a rule says so. This one covers [these devices](packaging/linux/70-sim-racing.rules); if you installed it before, install it again for the new ones.

```sh
sudo curl -fLo /etc/udev/rules.d/70-sim-racing.rules https://raw.githubusercontent.com/trevorkinzer/wheel-bridge/linux-port/packaging/linux/70-sim-racing.rules
sudo udevadm control --reload
```

### 2. Add the mod

1. Download [`wheel-bridge.so`](https://github.com/trevorkinzer/wheel-bridge/releases/latest/download/wheel-bridge.so).
2. In PengVIn's launcher open **Mods**. If no mods folder is set yet, set one with **Choose folder**.
3. Press **Add mod** and choose the file.
4. Switch on **Wheel Bridge**. Restart the game if it was running.

You can also [build it yourself](docs/LINUX.md#build-from-source).

### 3. Set it up in the game

Get in a car, park, and press <kbd>&#92;</kbd> to open the menu. Arrows move and change, Enter selects, Backspace goes back.

1. **Force feedback > Overall strength:** start around 40 and raise it in small steps. Most direct-drive bases start at 20 by themselves, but not MOZA, Fanatec or Turtle Beach: lower those before you drive. Keep your hands clear of the spokes the first time.
2. **Calibrate pedals:** needed for separate USB pedals. With a MOZA, Logitech, Thrustmaster, Fanatec or Turtle Beach wheel, first set `SeparateDevice=1` in `[Pedals]` of [`WheelBridge.ini`](docs/LINUX.md#where-the-files-are). Until then a pedal may do nothing or the wrong thing. On a T300RS it is automatic.
3. **Shifter:** assign each gear, then turn on **Gearbox & clutch > Manual gearbox**.
4. **Button mapping:** any button or D-pad direction can have any job. **Wheel D-pad as D-pad** makes the whole D-pad work as a controller's. [Radio on the shift paddles](docs/LINUX.md#d-pad-and-radio).
5. **Steering > Softer around center:** optional. Less twitchy near the middle, without a dead zone. New in this port.

More settings appear with **Show advanced settings**, near the end of the main menu. The [T300RS settings I use](docs/LINUX.md#t300rs-settings) are a good place to start.

## Update

Adding the new file over the old one is refused, so remove the old one first:

1. Close the game. In **Mods**, press **Open folder** and delete `wheel-bridge.so`.
2. Download the [new one](https://github.com/trevorkinzer/wheel-bridge/releases/latest/download/wheel-bridge.so), then **Add mod** and switch it on.

Your settings are kept.

## Limits

- **Not available:** RPM lights on the wheel, and the in-car steering wheel following yours 1:1.
- **Not tried on Linux yet:** driving assists, drift mode, telemetry and head tracking.
- On any other game build the mod turns itself off.

Something wrong? See [troubleshooting](docs/LINUX.md#troubleshooting).

## Thanks

- **Sartic** tested the mod on their own gear (Simucube 2 Pro, VNM pedals and shifter, Simagic handbrake), sent logs and settings, and helped define the default settings for Simucube bases.
- **[JacKeTUs](https://github.com/JacKeTUs)** collects the USB ids of sim racing hardware for Linux. Most of the devices this mod recognizes come from those lists.
- **willab64** pointed me to JacKeTUs's repositories.

## Credits and license

Wheel Bridge is made by [maruyamajin](https://github.com/maruyamajin/wheel-bridge). Linux port by [trevorkinzer](https://github.com/trevorkinzer). Other credits are in [NOTICE.md](NOTICE.md).

[GPL-3.0-or-later](LICENSE). Not affiliated with Rockstar Games, Take-Two or any hardware maker.
