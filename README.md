# Wheel Bridge for PengVIn

Racing wheel, pedals, H-shifter and handbrake for GTA VI on Linux, with force feedback.

This is an unofficial port of [Wheel Bridge](https://github.com/maruyamajin/wheel-bridge) 0.9.0-beta by maruyamajin, as a native PengVIn mod. Please report problems with it [here](https://github.com/trevorkinzer/wheel-bridge/issues), not to the original author.

**Beta** · Single-player only · GTA VI build **1.0.2.1** only · PengVIn **0.3.1** (mod API 1.4)

## Tested hardware

These are the only devices tried so far, all in the game on CachyOS:

| Device | What works |
|---|---|
| **Thrustmaster T300RS GT** | Steering, throttle, brake, clutch, force feedback |
| **Thrustmaster TH8A** | Gears, neutral and reverse (5th to 7th not driven yet) |
| **ODDOR HANDBRAKE** | Analog handbrake |

Other devices may work, but nobody has tried them on this port. [Tell me how yours goes](https://github.com/trevorkinzer/wheel-bridge/issues/new/choose).

## Install

1. **Wheel driver.** The T300RS needs [hid-tmff2](https://github.com/Kimplul/hid-tmff2) for force feedback. On Arch and CachyOS, install `hid-tmff2-dkms-git` from the AUR, then plug the wheel in again. For another wheel, check which Linux driver it needs.

2. **Add the mod.** Download [`wheel-bridge.so`](https://github.com/trevorkinzer/wheel-bridge/releases/latest/download/wheel-bridge.so). In PengVIn's launcher open **Mods**, press **Add mod** and choose the file. If no mods folder is set yet, set one first with **Choose folder**.

3. **ODDOR HANDBRAKE only.** Linux ignores it without this rule. Install it, then plug the handbrake in again.

   ```sh
   sudo curl -fLo /etc/udev/rules.d/70-oddor-handbrake.rules https://raw.githubusercontent.com/trevorkinzer/wheel-bridge/linux-port/packaging/linux/70-oddor-handbrake.rules
   sudo udevadm control --reload
   ```

   Attaching by itself after a reboot is not confirmed yet. If the handbrake is missing, run this once:

   ```sh
   echo 1021 1888 | sudo tee /sys/bus/usb/drivers/usbhid/new_id
   ```

4. **Switch it on.** In **Mods**, enable **Wheel Bridge**. Restart the game if it was running.

**To update:** press **Open folder** in **Mods**, delete `wheel-bridge.so`, then add the new one and switch it on. Your settings are kept.

You can also [build it yourself](docs/LINUX.md#build-from-source).

## First drive

Park, then press <kbd>&#92;</kbd> to open the menu. Arrows move and change, Enter selects, Backspace goes back.

- **Force feedback > Overall strength:** start around 40 and raise it from there.
- **Shifter:** assign each gear, then turn on **Gearbox & clutch > Manual gearbox**.
- **Steering > Softer around center:** less twitchy near the middle, without a dead zone. New in this port.

More settings appear with **Show advanced settings**, near the end of the main menu. The [T300RS settings I use](docs/LINUX.md#t300rs-settings) are a good place to start.

## Limits

- **Not available:** RPM lights on the wheel, and the in-car steering wheel following yours 1:1.
- **Not tried on Linux yet:** driving assists, drift mode, telemetry and head tracking.
- On any other game build the mod turns itself off.

Something wrong? See [troubleshooting](docs/LINUX.md#troubleshooting).

## Credits and license

Wheel Bridge is made by [maruyamajin](https://github.com/maruyamajin/wheel-bridge). Linux port by [trevorkinzer](https://github.com/trevorkinzer). Other credits are in [NOTICE.md](NOTICE.md).

[GPL-3.0-or-later](LICENSE). Not affiliated with Rockstar Games, Take-Two or any hardware maker.
