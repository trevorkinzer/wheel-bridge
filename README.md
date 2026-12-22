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

2. **Build and install the mod.** You need CMake, a C++17 compiler and PengVIn's source, by default in `~/PengVIn`.

   ```sh
   git clone https://github.com/trevorkinzer/wheel-bridge.git
   cd wheel-bridge
   cmake -B build-linux
   cmake --build build-linux -j
   cmake --install build-linux --prefix ~/.local/share/PengVIn/mods/wheel-bridge
   ```

   If the source is elsewhere, add `-DPENGVIN_SDK=<PengVIn source>/crates/pengvin-mod/include` to the first `cmake`.

3. **ODDOR HANDBRAKE only.** Linux ignores it without this rule. Install it, then plug the handbrake in again.

   ```sh
   sudo cp packaging/linux/70-oddor-handbrake.rules /etc/udev/rules.d/
   sudo udevadm control --reload
   ```

   Attaching by itself after a reboot is not confirmed yet. If the handbrake is missing, run this once:

   ```sh
   echo 1021 1888 | sudo tee /sys/bus/usb/drivers/usbhid/new_id
   ```

4. **Switch it on.** In PengVIn's launcher open **Mods**, choose `~/.local/share/PengVIn/mods` and enable **Wheel Bridge**. Restart the game if it was running.

To update, pull and repeat step 2. Your settings are kept.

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
