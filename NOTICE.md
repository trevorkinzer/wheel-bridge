# Notices

Wheel Bridge is licensed under the GNU General Public License, version 3 or later (see LICENSE).

## Credits

- **Manual 6** by jackonick ([github.com/jackonick/Manual-6](https://github.com/jackonick/Manual-6), GPL-3.0-or-later): the facts about GTA VI build 1.0.2.1's gearbox used by the manual gearbox (function address, arguments, gearbox fields, drive states, native ids) come from its SPEC.md, and the entry-hook and return-stub approach follows its design. No game code is included; only addresses and offsets.
- **ViceHook** ([github.com/0x000NULL/vicehook](https://github.com/0x000NULL/vicehook), MIT): the plugin API (scripts, natives, overlay drawing, keyboard) and native ids from its SDK headers.
- **VODKA** ([github.com/skuza-oss/vodka](https://github.com/skuza-oss/vodka)): the layer this plugin runs in; its SDL3 gamepad input made the virtual gamepad approach possible.
- **SDL** ([libsdl.org](https://libsdl.org), zlib license): the virtual joystick ABI declared in the source follows SDL 3.2's public headers. SDL itself is not included.

- **Monocoque** by Spacefreak18 ([github.com/Spacefreak18/monocoque](https://github.com/Spacefreak18/monocoque), GPL-3.0) and **Boxflat** by Lawstorant ([github.com/Lawstorant/boxflat](https://github.com/Lawstorant/boxflat), GPL-3.0): the MOZA serial protocol facts used for the RPM LEDs (message layout, checksum, LED bits).
- **Fredoka** font (The Fredoka Project Authors, SIL Open Font License 1.1, `tools/fonts/Fredoka-OFL.txt`): used for the speedometer skins' text and numbers. The skins contain images rendered from it; the font file is in `tools/fonts`.
- **Montserrat** font (The Montserrat Project Authors, SIL Open Font License 1.1, `tools/fonts/Montserrat-OFL.txt`): used for the Racing menu theme. The menu contains images rendered from it; the font file is in `tools/fonts`.

## Linux port

This is a modified version of Wheel Bridge. From 22 December 2026, the Linux port for PengVIn (`src/platform/linux`, `cmake`, `packaging/linux`, `tests/linux`, `tools/linux-probe`, `docs/LINUX.md`) and the `CenterSoftness` setting were added by trevorkinzer, under the same license.

- **PengVIn** (GPL-3.0-or-later): the runtime the port is a mod for. It is built against PengVIn's `pengvin_mod.h`, which is not included here.
- **hid-tmff2** by Kimplul ([github.com/Kimplul/hid-tmff2](https://github.com/Kimplul/hid-tmff2)): its source explained how the T300RS handles force effects on Linux. No code is included.
- **JacKeTUs**: most USB ids of the wheelbases, pedals, handbrakes and shifters come from [simracing-hwdb](https://github.com/JacKeTUs/simracing-hwdb) (GPL-2.0), [linux-steering-wheels](https://github.com/JacKeTUs/linux-steering-wheels) and [universal-pidff](https://github.com/JacKeTUs/universal-pidff) (GPL-2.0). The source of universal-pidff also explained how the kernel's generic driver handles force limits. Only the ids and those facts are used; no code is included.

## Trademarks

GTA, Grand Theft Auto and Rockstar Games are trademarks of Take-Two Interactive Software. MOZA, Logitech, Thrustmaster, Fanatec and the product names mentioned are trademarks of their owners. This project is not affiliated with or endorsed by any of them.
- **Linux port by trevorkinzer** ([github.com/trevorkinzer/wheel-bridge](https://github.com/trevorkinzer/wheel-bridge), GPL-3.0-or-later): Softer around center and the extra hardware recognition come from it. Its device ids come from JacKeTUs's [simracing-hwdb](https://github.com/JacKeTUs/simracing-hwdb) and [linux-steering-wheels](https://github.com/JacKeTUs/linux-steering-wheels), and the Simucube starting settings from a Simucube 2 Pro owner (Sartic).
