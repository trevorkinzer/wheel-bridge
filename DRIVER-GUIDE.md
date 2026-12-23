<a id="top"></a>

# Wheel Bridge driver guide · 0.9.1 beta

[Home](README.md) · [My R5 settings](README.md#my-r5-settings) · [Share a drive](README.md#share-a-drive) · [Install](#install) · [Hardware](#supported-hardware) · [Features](#features-in-detail) · [Settings](#settings-reference) · [Help](#troubleshooting) · [Build](#building)

Windows 10/11 x64 · GTA VI 1.0.2.1 · VODKA 0.7.0+ · SDL3 · ViceHook 0.27.1 or newer

## What's new in 0.9.1 beta

**0.9.1 is about hill starts and an easier setup.** Stop on a slope with the clutch in and the car rolls back. Pull away in 2nd and the engine labours. Restart after a stall and it wants the clutch down first.

| Try this | What happens |
|---|---|
| **Stop on a hill, clutch in, foot off the brake** | The car rolls back. Bring the clutch to the bite with some throttle and it holds. [Stalls and hill starts](#stalls-and-hill-starts) |
| **Pull away uphill in 2nd** | The engine labours and needs revs and a slipping clutch. In 3rd it stalls. |
| **Press Engine in gear with the clutch up** | **CLUTCH IN TO START**. Press the clutch or shift to neutral. |
| **Auto-tune force (drive 45 s)** | Drive normally and it sets Force level and Overall strength for your wheel. |
| **Map gears with the shifter** | The menu asks for each gear in turn. Put the stick there. |
| **Copy setup code** | Your tuning as a WB1 code to share, without bindings or calibration. |
| **Press H with the menu open (parked)** | Move the speedometer and telemetry with the mouse. |

The stall and hill settings have their own **Stalls & hill starts** page. [Full 0.9.1 changelog](CHANGELOG.md)

## What's new in 0.9 beta

**0.9 brings the road into the rim.** Wheel Bridge now reads every wheel's suspension, the surface under each tyre and the rain, and gives each one its own feel. Clip a kerb with the left front and the wheel jerks left. Land a jump nose-first and both fronts thump. Leave the tarmac and the gravel crunches.

| Try this | What to feel |
|---|---|
| **Clip a kerb with one front wheel** | The rim jerks toward that side. Both fronts over a speed bump give a thump with no pull. The rear wheels only shake. [Road and suspension](#road-and-suspension-feel) |
| **Drive off the road** | Each surface is learned in about 2 s on it: chatter on cobbles, a soft wobble on grass and sand, crunch on gravel and dirt. |
| **Drive in the rain** | The steering goes lighter as the road gets wet. Fast in heavy rain, the front floats now and then. |
| **Look at your hands** | The steering wheel in the car turns exactly as far as yours. [1:1 wheel and first person](#11-steering-wheel-and-first-person) |
| **Hit a wall (gently)** | Any crash jolts the rim, harder the more speed it takes off. |

The road effects are on the **Simulation** page, and each one turns down to 0. A pad with a drifting stick can no longer take the car away from the wheel, and **auto-blip and launch control are now off by default**. If you kept your INI from 0.8, they stay on until you switch them off under **Driving assists**. [Full 0.9 changelog](CHANGELOG.md#090-beta-2026-12-21)

<details>
<summary><strong>Earlier: what was new in 0.8 and 0.7.3</strong></summary>

### What's new in 0.8 beta

**0.8 is our biggest update yet.** You can feel the front tyres start to give up. Turn into a long bend and the rim gets heavier. Push a little too far and it lightens as the car starts to run wide. In 0.8, Wheel Bridge uses the game’s forces, load and wheel speed at each tyre to calculate that change.

| Try this | What to look for |
|---|---|
| **Take the same corner twice** | Switch on **Telemetry → Tyres**. Watch the fronts approach their limit as you feel the steering unload. [How tyre feedback works](#tyre-feedback) |
| **Pull away in first** | Try launch control, then feel the brief throttle cut on an upshift. Auto-blip helps match revs on the way back down. [Driving assists](#driving-assists) |
| **Cruise across town** | Bind cruise control and the speed limiter to wheel buttons. The limiter starts at 50 km/h. |
| **Park and tune** | Open the menu with a DualSense or Xbox pad. Hold a direction to move through long lists or adjust sliders faster. [Controls](#first-drive) |

Tyre feedback is **on by default**. To compare it with the previous feel, turn off **Force feedback → Tyre force feedback**. The game still decides how much grip the car has.

0.8 moves RPM light updates to a separate thread, skips MOZA port searches on other brands and detects a USB device swap even when the device count stays the same.

### What's new in 0.7.3 beta

Some Logitech drivers felt the wheel freeze mid-turn. The giveaway was the three-second rhythm. That's how often Wheel Bridge asked Windows for a list of controllers. With G HUB, each check could take a full second.

**Wheel Bridge now refreshes the controller list when the connected devices change.** Thanks to [@ThamaKlara](https://github.com/maruyamajin/wheel-bridge/issues/6) for reporting the pattern and [@GPTSol6-1](https://github.com/maruyamajin/wheel-bridge/issues/5) for measuring the G920 feedback skips and tracking down the missing neutral.

| Behind the wheel | What changed |
|---|---|
| **Logitech shifters** | The Driving Force Shifter now finds neutral when connected directly to a G29, G920 or G923 wheelbase. Paddles still take over when you use them. |
| **G920 force feedback** | Experimental timing spaces out spring updates and restarts effects less often. [Compare both settings](#force-feedback). |
| **Pausing with a pedal down** | Calibration lasts the whole session. A held pedal no longer becomes the new resting position when you resume. |
| **Getting into a car** | With button-only ignition, a running car stays running and an engine that's off waits for you. The bridge remembers how you left each car. [Engine controls](#car-functions-on-wheel-buttons) |
| **Clutch and downshifts** | Quick releases follow your bite point and travel. Hold an early downshift and the bridge keeps checking it through neutral, even as the engine drops to idle. |
| **Changing settings** | The menu saves only the settings you changed, removing the hitch from rewriting the whole INI. |
| **Recovering from a freeze** | Wheel Bridge waits for normal updates before identifying your car again, so a nearby car's gearbox doesn't take over. |
| **USB handbrake and diagnostics** | A reconnected lever keeps its rest position. The latency meter counts normal throttle presses in forward gears. |

[0.7.3 release notes](https://github.com/maruyamajin/wheel-bridge/releases/tag/0.7.3-beta-logitech) · [All releases](https://github.com/maruyamajin/wheel-bridge/releases)

</details>

## Install

You’ll need **Windows 10/11 x64**, the versions listed above and your wheel’s drivers. You can skip external remapping tools.

> [!IMPORTANT]
> **Install SDL3 before testing your pedals.** Open **System → Runtimes** in the VODKA launcher, install **SDL3**, then restart the game. Wheel Bridge uses SDL3 to send steering, throttle and brake input to the game. The calibration screen can still read the pedals without it.

**ViceHook** — Use version 0.27.1 or newer from the [official ViceHook releases](https://github.com/0x000NULL/vicehook/releases). Compare the ZIP’s `Get-FileHash` result in PowerShell with the accompanying `.sha256` file. Close the game and run `install.bat`. Choose **none** if you only need Wheel Bridge. [ViceHook installation and antivirus notes](https://github.com/0x000NULL/vicehook/blob/main/docs/INSTALL.md#why-does-my-antivirus-complain)

> [!WARNING]
> **VODKA stopped launching after you installed ViceHook 0.25.0?** Update to [ViceHook 0.27.1](https://github.com/0x000NULL/vicehook/releases/tag/v0.27.1) or newer. Close the game first. Its release notes fix this startup crash ([ViceHook #87](https://github.com/0x000NULL/vicehook/issues/87)). Check `bin/ViceHook.dll` against the SHA-256 on the release page.

1. Close the game. Download **[WheelBridge-0.9.1-beta.zip](https://github.com/maruyamajin/wheel-bridge/releases/download/0.9.1-beta/WheelBridge-0.9.1-beta.zip)** from the release assets. For the matching source, see [Building](#building).
2. Extract the ZIP and open the **WheelBridge-0.9.1-beta** folder. In the VODKA launcher choose **Mods → Open folder**.
3. Copy `WheelBridge.asi`, `WheelBridge.manifest.ini`, `WheelBridge.ini` and the `WheelBridge` folder directly beside `ViceHook.dll`. Enable `WheelBridge.asi` in **Mods**.

```text
mods/
├── ViceHook.dll
├── WheelBridge.asi
├── WheelBridge.ini
├── WheelBridge.manifest.ini
└── WheelBridge/
    ├── menu/
    ├── skins/
    └── sounds/
```

**Another runtime?** larp-more-better, Project ReVIve, Kelvaroq and VIctory forks need ViceHook and SDL3.dll too. See [Other runtimes](README.md#other-runtimes) for their mods folders. Playing in a [multiplayer mod](README.md#multiplayer-mods)? Many bring an older ViceHook, so some features are off there.

**Already installed?** Close the game and back up all Wheel Bridge items outside `mods`. Replace the ASI and manifest, merge the `WheelBridge` folder and **keep your INI** to preserve bindings and calibration. Missing settings use the plugin defaults, so the 0.9 road feel and 0.9.1's **Roll back on hills** are on. An INI from 0.8 keeps auto-blip and launch control on until you switch them off.

**To remove or roll back**, close the game and move the same Wheel Bridge items out of `mods`. Restore the backup items together to roll back. Leave ViceHook and your other mods in place.

<details>
<summary>Upgrading from MozaWheelBridge 0.5 or earlier</summary>

Copy the new ASI and folder, leaving out the new INI. Start the game twice. The first start disables `MozaWheelBridge.asi` and migrates the old settings. The second loads Wheel Bridge on its own.

</details>

<a id="using-it"></a>

## First drive

Start with **low strength** in your wheel software, set rotation to **900°** and turn off the driver’s centring spring. Connect with the pedals and handbrake released. Launch the game and park before opening the menu. The game can also respond to the pad.

| Control | Open menu | Move / adjust | Select / back |
|---|---|---|---|
| Keyboard | <kbd>&#92;</kbd> | ↑ ↓ / ← → | Enter / Backspace |
| DualSense | R1 + D-pad right | D-pad | Cross / Circle |
| Xbox | Hold View + Menu | D-pad | A / B |

### Setup guide

**For your first drive, leave the gearbox in automatic.** Match **Wheel rotation** to your driver settings, then calibrate the pedals.

1. Park or stand on foot. Open **Calibrate pedals** from the main menu or **Setup guide → Pedals**. Driving input is muted on this page.
2. Release everything and press **Right**. Fully press and release the throttle, brake and clutch one at a time. Pause briefly after each release. With two pedals, press **Enter** at the clutch prompt to disable clutch input for this profile.
3. Check the live bars. Each pedal needs a separate axis. Release the pedals and press **Enter** to save, **Right** to retry or **Esc** to cancel.
4. Get in and drive slowly. Check that the wheel returns towards centre. If it pulls away, stop, get out and check **Force feedback → Invert force direction**.

**Ready to shift?** Save your game first. Map **Shift up** and **Shift down** under **Button mapping** for paddles, or map each gear under **Shifter**. Turn on **Gearbox & clutch → Manual gearbox** and choose **Save & close**. [Clutch and reverse](#manual-gearbox-optional) · [Engine button](#car-functions-on-wheel-buttons)

## Supported hardware

The videos use a **MOZA R5** and a **VelocityOne Multi-Shift**. The Multi-Shift is a separate shifter. The VelocityOne Race wheelbase has its own test status below. Some reports come from earlier builds, so [0.9.1 test results are welcome](#reporting-issues).

| Wheel or accessory | Test status |
|---|---|
| **MOZA R5** | My driving setup. Physical RPM lights are supported on MOZA. |
| **Turtle Beach VelocityOne Multi-Shift** | Tested as a separate USB shifter. |
| **Thrustmaster T300 RS GT, T3PA GT and TH8A** | [Trevor tested steering, feedback, pedals, clutch and shifts](https://github.com/maruyamajin/wheel-bridge/issues/2), and [confirmed everything works](https://github.com/maruyamajin/wheel-bridge/issues/4) after the gearbox-lookup fix. |
| **Logitech G923 (PlayStation / PC) and shifter** | Working inputs and feedback. The [periodic G HUB cutouts are fixed](https://github.com/maruyamajin/wheel-bridge/issues/6), confirmed by ThamaKlara. FairySkies [confirmed that installing SDL3 restored throttle and brake input](https://github.com/maruyamajin/wheel-bridge/issues/7#issuecomment-7879846114). |
| **Logitech G920 and Driving Force Shifter** | [Both reported problems are fixed](https://github.com/maruyamajin/wheel-bridge/issues/5): neutral on a wheel-base shifter, and smoother feedback timing (on by default). [Compare the feedback timing](#force-feedback) on your setup. |
| **Turtle Beach VelocityOne Race** | Detection added. [Wheelbase confirmation still needed](https://github.com/maruyamajin/wheel-bridge/issues/3). |
| **ODDOR-GEAR shifter and SIMAKER handbrake** | Found as extra USB devices since 0.9, and an ODDOR 7R shifter was [confirmed working](https://github.com/maruyamajin/wheel-bridge/issues/8). Map the gears under **Shifter → Map gears with the shifter**. |
| **G29, G27, G25 and Driving Force GT** | Detection included. Driving reports welcome. |
| **Other MOZA, Thrustmaster and Fanatec bases** | Vendor detection included. Individual models still need testing. |

You can select another DirectInput wheel by setting `NameContains` under `[Wheel]` in `WheelBridge.ini`. For separate USB pedals, set `SeparateDevice=1` and a matching `NameContains` under `[Pedals]`, then reload before calibration.

[Back to top](#top) · [Troubleshooting](#troubleshooting) · [Report a wheel test](#reporting-issues)

## See it in action

**[Night drift at the truck yard](https://youtu.be/kjk8xyQRXvA)**

Watch the white stripe on the rim as the rear steps out. You can see me catch the slide on the R5 while the gameplay and telemetry run alongside it. This was a freestyle run. [Try the drift challenge](#drift-challenge) on your next run.

### First to fifth with an H-shifter

[![Shifting from first to fifth on a MOZA R5 and H-shifter, with the wheel camera and gameplay in sync](docs/demo.gif)](https://youtu.be/OppZ_-Zfwko)

**[Watch the uncut drive on YouTube · 6:37](https://youtu.be/OppZ_-Zfwko)** · [Watch the short clip on GitHub](https://github.com/user-attachments/assets/1da4ce9a-03c9-48a1-a9f5-b9b06e02ed29)

## Drift challenge

**Eight seconds to ×5.** Press `\` to open the menu. Pick **Futo** under **Driving feel preset**, then open **Telemetry** and enable **Telemetry on** and **Drift meter**.

Carry a slide through one corner, catch the wheel and send it back the other way. The meter scores angle and speed while you're moving forward at **20 km/h or more** with **10° to 90°** of slip. Every two seconds of scored sliding adds a multiplier step.

| Scored slide time | Start | 2 seconds | 4 seconds | 6 seconds | 8 seconds |
|---|:---:|:---:|:---:|:---:|:---:|
| Multiplier | ×1 | ×2 | ×3 | ×4 | **×5** |

Now try to keep those points. Link the next corner within **1.5 seconds** to keep the combo alive. Straighten up for longer to bank it. Crash before you bank it and you lose the combo.

## Find your driving feel

The **City** preset is based on my daily driver, a little Daihatsu Mira Tocot. Mine's an automatic. In GTA VI, I finally gave it a clutch.

Choose any of the seven presets in any car. They tune your steering, wheel feedback and shift cues. The game still decides how much grip the tyres have.

| Preset | What you'll feel |
|---|---|
| **City** | Light parking, gentle return and early shifts. Choosing City turns on the manual gearbox. |
| **Futo** | A quick, light wheel with very little damping so you can catch a slide and change direction. |
| **Elegy** | A heavier sports car rack, a firm return to centre and an optional straight-six hum. |
| **Muscle** | Slow steering, an optional V8 pulse and a thump when the next gear goes in. |
| **Supercar** | Short steering travel, a sharp drop in weight near the grip limit and late shift cues. |
| **Rally** | Fast changes of direction, strong road vibration and a kick when you land. |
| **SUV** | A long steering rack and a softer ride over rough roads. |

[Back to top](#top) · [Get help](#troubleshooting)

## Documentation

[Steering](#steering-and-pedals) · [Force feedback](#force-feedback) · [Tyre feedback](#tyre-feedback) · [Assists](#driving-assists) · [Clutch](#manual-gearbox-optional) · [Shifters](#shifter-h-pattern-and-sequential) · [Ignition](#car-functions-on-wheel-buttons) · [HUD](#speedometer-hud) · [Settings](#settings-reference) · [Known issues](#troubleshooting) · [LEDs](#rpm-leds-moza) · [Building](#building)

## Features in detail

**Racing menu and speedometer** · [Switch to Neon](#in-game-settings-menu) · [Customise the HUD](#speedometer-hud)

<p align="center">
  <img src="docs/menu-preview.png" alt="Wheel Bridge settings in the Racing theme" width="49%">
  <img src="docs/speedometer-preview.png" alt="Racing speedometer with gear display and shift light" width="49%">
</p>

### Road and suspension feel

**Clip the same kerb with each front wheel.** Wheel Bridge reads how far each wheel's suspension is compressed and keeps the effects apart, because they are different physics:

| Under the car | Through the rim | Simulation setting |
|---|---|---|
| One front wheel hits a kerb or pothole | A kick toward that side | Kerb kicks 50% |
| Both fronts hit together | A thump with no pull either way | Front thump 50% |
| The rear wheels hit | A softer shake, never a pull | Rear vibration 40% |
| The fronts extend fast over a crest | The steering goes light for a moment | Light over crests 50% |
| Lots of small bumps | Fine road texture | Suspension texture 40% |
| A wheel reaches the end of its travel | A hard thump, from that side for a front wheel | (with Front thump) |
| The first wheels down after a jump | A harder hit from their side for 0.4 s | (with Kerb kicks) |
| The surface under the front tyres | Cobble chatter, grass and sand wobble, gravel and dirt crunch | Surface feel 50% |

Normal body roll and pitch are filtered out, so ordinary driving sets nothing off. The thresholds come from recorded drives. Each surface the game reports is learned in about 2 s of driving on it, and the log names it, for example `Surface 21 learned: loose off-road (gravel, dirt): crunch`. Sand and grass feel the same for now. These effects need **Tyre force feedback**, which is on by default.

**Wet roads (50%)** · In rain the road wets over about 20 s and dries over about 2 minutes. Wet steering is lighter. Between 70 and 130 km/h in heavy rain, the front floats now and then.

**Crash jolt (60%)** · Any hard hit, head-on or from behind, shakes the rim for a moment. A side hit also gets the **Impact kick** pull toward where the nose was shoved. Both are under **Force feedback → Slides and crashes**.

**Steering and drivetrain** · Off by default: **steering rack friction** and **weight**, **braking weight**, **tyre scrub** at full lock, **engine braking** and **clutch inertia**. Try rack friction 30% and rack weight 20%. [Suspension research notes](https://github.com/maruyamajin/wheel-bridge/blob/2c3b4c040317587fba299a2aed52e16774cf11d0/docs/SUSPENSION.md)

### 1:1 steering wheel and first person

**1:1 steering wheel** (Cabin, on) · The steering wheel in the car turns exactly as far as yours. Hold your wheel straight for a moment, then turn past a quarter lock once so it learns the wheel's axis. Set **Wheel rotation** to match your wheel software.

**First person** (Camera) · Map **First person on / off** to a wheel button. You get a still cockpit camera at the driver's eyes with seat, height, side, field of view and look-down sliders. It's the one camera view that doesn't make the roadside flicker. **Head swing (experimental)** looks into slides and corners and sways with the g-forces, but the roadside flickers while the camera moves. **Head tracking** works with opentrack: choose the output "UDP over network" to `127.0.0.1` port `4242`. You can hide the driver's head or the whole driver.

### Tyre feedback

**Try one long bend in the same car at two speeds.** Steering weight builds as the front tyres work, reaching full cornering weight around 80% of estimated grip. Near the limit, **Light at the grip limit** controls how much the rim eases off. Its default is 50%.

Under braking, more load on the fronts adds weight. Lock a front tyre and the rim lightens and judders. A burst of wheelspin gives a brief rumble that fades during a sustained slide.

Wheel Bridge learns a grip estimate for each car model in steady corners below 60 km/h, from 60 to 110 km/h and above 110 km/h. It remembers those readings. A new car can feel light a little early. When readings drop out, steering weight blends back to the estimate based on vehicle motion.

<details>
<summary><strong>Inside the Cheetah and Elegy tests</strong></summary>

#### What the recordings show

We compared a rear-wheel-drive **Cheetah** with an all-wheel-drive **Elegy**. The recordings helped us identify sideways force, driving and braking force, vertical load and wheel speed at each corner.

| In the test runs | What we want you to feel |
|---|---|
| In steady turns, load shifted to the outside tyres. | Steering weight that builds as the front tyres load up and eases as they lose grip. |
| Under hard braking, the Cheetah's front wheels briefly turned at about half the speed expected from road speed. | A clearer warning through the rim as the fronts approach lock-up. |
| Under acceleration, the Cheetah's rear wheels spun about 3% faster than expected from road speed. | A cue when the rear tyres start to spin under power. |

These are results from two cars. Tell me how other cars feel, especially after a jump, in a long slide and when switching cars. [Read the tyre research notes](docs/research/TYRES.md)

</details>

### Driving assists

Set cruise control for a highway run, switch on a speed limiter in town or try launch control from a standstill. With the manual gearbox, a brief throttle cut on full-throttle upshifts lets the next gear go in cleanly. Turn on auto-blip if you want a blip on downshifts to match the revs.

- **Launch control** · Stopped in first, hold the clutch (or the brake) and floor the throttle until **Launch control armed**, then let go. The default target is 65% of redline. Shifting to second, travelling above 60 km/h, lifting off or braking ends the launch.
- **Cruise control and speed limiter** · Map a button for each under **Driving assists**. Cruise works from 20 km/h. The brake or the clutch cancels it and the throttle can always ask for more. The limiter caps you at 50 km/h by default.
- **Ignition cut** is on with the manual gearbox. **Auto-blip and launch control are off** since 0.9. Turn them on under **Driving assists**.

**Counter-steer assist is off by default.** Idle creep is now on the [Stalls & hill starts](#stalls-and-hill-starts) page. Counter-steer assist adds steering input during a slide. Leave it off if you want to catch the drift yourself and just feel the rim guide you.

### Steering and pedals

<details>
<summary>Wheel rotation, controller handoff and steering filters</summary>

Wheel Bridge reads DirectInput devices and creates a virtual gamepad inside VODKA. By default it only sends driving input while you're in the driver's seat. Press a button or the D-pad on a controller to hand driving back to the game. A controller's sticks and triggers don't count, so a drifting stick can't take over. **Steering → Only controller buttons** switches the sticks back on. Turn the wheel, press a pedal deliberately, shift or press a wheel button to take over again.

Match **Wheel rotation** to your wheel software. Adjust gain, inversion and inner deadzone to suit the wheel. **Deadzone compensation** helps small movements get past the game's stick deadzone. **High-speed steering boost** adds steering as speed rises, leaving parking manoeuvres alone. The game still applies its own steering filters.

</details>

### Force feedback

**Realistic** steering starts light when parked. As you roll, cornering builds weight in the rim. Approach the estimated front grip limit and the weight drops away. When the rear starts to slide, counter-steer uses estimated rear slip and front axle motion to guide the wheel towards opposite lock. That pull fades at low forward speed and in a spin.

Choose **Classic** for a steady pull to centre. You can also turn centring off. Adjust damping, road texture, rumble, bumps and landings, shift kicks and impact feedback separately. Optional engine vibration follows revs and throttle.

<details>
<summary><strong>Logitech G920 timing test and feedback behaviour</strong></summary>

**G920 timing test** · Since 0.7.3, a gentler timing is on by default for the Logitech G920 (`046D:C262`) only. It spaces spring changes at least 16 ms apart and renews effects less often. Steering input sampling and the strength setting stay the same.

1. Start at low strength. Make a slow turn with the default setting and note any skipping.
2. In `WheelBridge.ini`, set `G920SmoothFFB=0` under `[ForceFeedback]`. Reload and repeat the same turn in the same car.
3. [Tell me which felt better](https://github.com/maruyamajin/wheel-bridge/issues/5) with your G HUB version. Set it back to `1` and reload to restore the gentler timing.

Spring and damper effects last 300 ms **after their last renewal**. The plugin can keep renewing them during a short game stall for up to 1.5 seconds.

</details>

**ABS pulse** · Brake hard at speed and the rim pulses. With tyre feedback it follows the real lock-up of the front tyres. **Standstill weight** · Stopped, the wheel is heavier to turn, as the tyres scrub on the road. It lightens as you roll away.

### Manual gearbox (optional)

Start in neutral. Use the paddles to go through **R → N → 1 → 2 → 3** and up, or select a gear with the stick. In manual mode the brake normally just brakes. Select **R** and use the throttle to reverse. **Brake reverses (stock)** restores the game's original behaviour.

With the default clutch settings, releasing the pedal through **50%** starts the bite. At **35%** half the throttle gets through. By **20%** you have full drive. Set **Clutch travel** to zero for a simple switch. Wheel Bridge approximates slip by scaling throttle through the bite zone. Flywheel inertia is outside this model. **This car gearbox** remembers Manual or Automatic for each car model. The gear display shows the selected gear and **M** or **A**.

### Stalls and hill starts

Everything on the **Stalls & hill starts** page works with the manual gearbox.

- **Engine can stall (off)** · Dumping the clutch, stopping in gear or lugging the engine stalls it. The slope, the car's weight and the gear set how much the engine has to pull. With the clutch fully up the engine turns with the wheels, so revving can't save a stopped car in gear. "Engine struggling" warns you first.
- **Restarting** · Press **Engine** with the clutch down or in neutral. In gear with the clutch up you get **CLUTCH IN TO START**, and letting the clutch out before the engine catches stops the start. With **Engine only with its button** off, pressing the clutch (or selecting N) and the throttle restarts it too.
- **Hill load (100%)** · Uphill, the engine labours more in taller gears. On a 10% slope 1st pulls away, 2nd needs revs and a slipping clutch and 3rd stalls. 0 gives flat-road behaviour.
- **Roll back on hills (on)** · With the clutch in or in neutral and off the brake and handbrake, the car rolls back down a slope. Gentle slopes stay put. Stalled in gear with the clutch up, the car holds. Braking while rolling backward brakes; it no longer revs the engine.
- **Creep in 1st, 2nd and R (off)** · A little throttle stands in for idle when you let the clutch out, so the car rolls off at walking pace. **Creep strength** sets how much.

**A proper hill start:** hold the brake, bring the clutch up to the bite with some throttle, release the brake, then let the clutch out.

### Driving feel presets

[Compare all seven presets](#find-your-driving-feel). Tune a preset's steering ratio, damping, return, road texture, counter-steer, shift point and other settings, and it remembers those changes. Choose **Off** to use your base settings.

### Shifter (H-pattern and sequential)

<details>
<summary>Gear mapping, clutch requirements and handbrakes</summary>

- **H-pattern** maps first through seventh and reverse. A rejected downshift waits in neutral while the stick stays in gear. The estimate uses road speed and the last coupled gear reading when available, with an RPM fallback. Wheelspin can affect it.
- **Paddles and sequential shifters** use **Shift up** and **Shift down**. A paddle takes over until you select a gear on the stick again.
- **Clutch to shift** adds a clutch requirement. A missed shift gives a buzz through the wheel.
- **Separate accessories** can occupy up to three slots, with button ranges starting at 64, 128 and 192. Reconnecting one during a session leaves the others in their slots.
- **Handbrakes** can use automatic detection or **Shifter → Handbrake device** and **Handbrake axis**. Check **Button test** while pulling the lever. A digital lever can map to **A - handbrake**.

</details>

### Car functions on wheel buttons

Map indicators, hazards, headlights, high beam, flash to pass, cabin light, windows, doors, hood and trunk. Horn, camera, look behind and exit are under **Button mapping**.

**Engine on / off** · If you held the button while getting in, release it first. Tap to start a stopped engine. During the first two seconds after entry, on controller takeover or when RPM data is stale, hold for **half a second** to stop a running engine.

**Engine only with its button** checks engine speed as you get in. It leaves a running engine alone and keeps a stopped engine off until you press **Engine**. Wheel Bridge remembers whether you left each car running or switched off.

### Speedometer HUD

<details>
<summary>Dial styles, custom portraits and nitro</summary>

Turn on **Speedometer** and pick Racing, Racing dash, Dash center, Dash round or Classic. Choose km/h or mph, size, opacity, position and shift point. The dial includes revs, gear, shift light and warning lights. You can hide it in first person, dim it when using the phone or enable hiding on pause.

**Custom portraits, skins and the nitro bar**

Put `portrait.png` in a compatible racing skin's folder. **Animate portrait** responds to revs, shifts and impacts. Optional files are `portrait_dial.png`, `portrait_blink.png`, `portrait_hit.png` and `portrait_excited.png`. Bring your own artwork.

A skin lives under `mods\WheelBridge\skins`. Start with `skins/default/skin.ini` for the layer format and `tools/make-skins.py` for examples. The game doesn't report nitro, so the bar stays full by default. **Nitro bar follows nitro** estimates three seconds of boost and a 30-second refill.

</details>

### RPM LEDs (MOZA)

The wheel LEDs follow engine RPM and flash at your shift point. Close MOZA Pit House while playing so Wheel Bridge can use the base's serial port. If the lights stay dark, try the other **RPM LEDs → LED message type** for your firmware. On a Logitech G27, G29 or G923 for PlayStation/PC, try **RPM LEDs → Logitech rev lights (test)**. Other wheels use the speedometer's shift light.

### Telemetry

Turn on **Telemetry** for pedal and steering inputs, a force feedback bar that turns red when clipping, a G-meter, the [drift meter](#drift-challenge), **Tyres** and a five-second graph of throttle, brake, steering and speed. Tyres shows each tyre filled by the grip it's using. Green changes to yellow at 70% and red at the limit. Blue signals lock-up and orange signals wheelspin. Choose the panels, size, position and opacity you want.

### In-game settings menu

The menu shows the everyday settings first. **Show advanced settings** at the bottom of the main menu brings back the rest. Pick **Racing** or **Neon** under **Menu → Menu theme**. Use **Button test** to identify inputs, then save layouts by wheel brand. **Del** resets one setting. **Undo** restores the settings from when you opened the menu. Holding a direction speeds up, and a held **← / →** takes bigger steps on a slider. You can also [use a DualSense or Xbox pad](#first-drive). The menu saves to `WheelBridge.ini` beside the ASI.

<details>
<summary>Preview the Neon theme</summary>

![Wheel Bridge menu in the Neon theme](docs/menu-preview-neon.png)

</details>

### Reliability

<details>
<summary>Reconnecting devices, reloading and measuring latency</summary>

You can reconnect the wheel while the game runs. The plugin releases input after a prolonged pause and resumes when the game starts ticking again. Use **Insert** for a ViceHook reload after editing the INI.

The latency log measures the interval from sending throttle to the game's gearbox receiving it. It collects quick presses after 300 ms at rest, excludes braking and reverse, and reports ten samples at a time. Display latency and pedal hardware delay are outside that measurement.

</details>

## Settings reference

<details>
<summary>Show common defaults for 0.9 beta</summary>

These are base values. Presets and saved profiles can change how the wheel feels.

| Setting | Default | What it does |
|---|---|---|
| Steering gain | 1.3 | How much the car steers for a given wheel angle |
| High-speed steering boost | 150% | Extra steering at speed, where the game cuts steering |
| Boost complete at | 80 km/h | Speed where the boost reaches full strength |
| Deadzone compensation | 24% | Skips the game's stick deadzone so small turns steer |
| Force feedback strength | 100% | Overall force level |
| Centering | 80% | Self-centering at full speed |
| Centering at standstill | 30% | Pull when stopped in Classic mode |
| Full force at | 60 km/h | Speed where centering reaches full strength |
| Full force angle | 90° | Wheel angle where centering force reaches its maximum |
| Stiffness | 55% | How quickly force builds off center |
| Damper | 60% | Resistance to fast wheel movement |
| Cornering weight | 50% | Share of centering that comes from cornering load |
| Grip loss | 70% | How much lighter the wheel gets when sliding |
| Road texture | 45% | Bump and surface vibration |
| Rumble | 70% | Game rumble strength |
| Manual gearbox | Off | Enable paddles or a mapped stick |
| Brake reverses (stock) | Off | Original brake-to-reverse behaviour in manual |
| Engine can stall | Off | Engine can stall in manual (Stalls & hill starts) |
| Hill load | 100% | How hard the engine labours uphill, more in taller gears |
| Roll back on hills | On | Clutch in or neutral on a slope: the car rolls back |
| Gear display | On | Gear indicator at the bottom right |
| Centering style | Realistic | The wheel starts unwinding as the car rolls |
| Engine only with its button | On | Block wheel pedal starts when parked and confirmed off |
| Controller pauses the wheel | On | Picking up a gamepad lets the wheel go |
| Menu theme | Racing | How the menu looks (Racing or Neon) |
| Gearbox log | Off | Logs the gearbox state once a second (for bug reports) |
| Clutch bite point | 50% | First contact as you release the clutch |
| Clutch travel | 30% | Travel from first contact to full drive |
| G920SmoothFFB | 1 | Experimental Logitech G920 timing in `[ForceFeedback]` |
| Tyre force feedback | On | Steering weight from the game's own tyre forces |
| Light at the grip limit | 50% | How much the wheel lets go as the front tyres reach their grip |
| ABS pulse | 30% | Rim pulse under hard braking and lock-up |
| Standstill weight | 30% | Extra weight when stopped |
| Wheelspin rumble | 10% | Short rumble as the tyres break loose |
| Launch control | Off | Revs held for a standing start (manual gearbox) |
| Ignition cut / auto-blip | On / Off | Clean upshifts / rev-matched downshifts (manual gearbox) |
| Creep / counter-steer assist | Off / Off | Idle creep / steering help in a slide |
| Steering assist | Custom | Custom, Off, Street or Training (was Drift mode) |
| Force level | 100% | The forces' level before clipping (Auto-tune force sets it) |
| Minimum force | 0% | Lifts small forces past a gear-driven base's dead band |
| Wheel type | Auto | Gear, belt or direct drive, for **Use settings for this wheel type** |
| Live preview / Auto brightness | On / Off | Sample HUD while parked / HUD dims in dark scenes |
| Speed limit | 50 km/h | The speed limiter's cap |
| Hide when paused | Off | Hide the speedometer during a pause |
| Kerb kicks / front thump | 50% / 50% | One front wheel hitting / both fronts at once |
| Rear vibration / suspension texture | 40% / 40% | Rear wheels' bumps / small quick bumps |
| Light over crests / surface feel | 50% / 50% | Fronts extending fast / each surface's own feel |
| Wet roads / crash jolt | 50% / 60% | Lighter steering in rain / any hard hit |
| Rack friction, rack weight, braking weight, tyre scrub, engine braking, clutch inertia | Off | Extra steering and drivetrain feel (Simulation) |
| Tyre load detail | 50% | How much each tyre's load changes the road feel |
| 1:1 steering wheel | On | The in-car wheel follows yours |
| Only controller buttons | On | A pad's sticks and triggers don't pause the wheel |
| Head swing (experimental) | Off | Camera sways and looks into slides (the roadside flickers) |

</details>

<a id="known-issues"></a>

## Troubleshooting

| What you notice | What to check |
|---|---|
| Wheel or pedals missing | Check the selected device and separate USB pedal settings under [Supported hardware](#supported-hardware). Use **Button test** to check inputs. |
| Pedals move in **Calibrate pedals** but do nothing while driving | Check `WheelBridge.log` for repeated `SDL3.dll is not loaded yet` messages. If you see them, install **SDL3** under **System → Runtimes** in VODKA, restart the game and check the log for `SDL3.dll version 3.x`. If SDL3 already loads, [report the issue](https://github.com/maruyamajin/wheel-bridge/issues/new/choose) with `LogRawAxes=1` under `[Debug]`. |
| VODKA crashes at startup with ViceHook 0.25.0 or 0.26.0 | A `0xC0000005` in `ViceHook.dll` before the game appears is [ViceHook #87](https://github.com/0x000NULL/vicehook/issues/87), fixed in ViceHook 0.27.1. Close the game and update ViceHook. If it still crashes there, add `[natives] file_bytes=0` to `ViceHook.ini` and report it with your crash file and `ViceHook.log`, after checking them for personal details. |
| Steering pulls away from centre | Stop and get out. Check **Force feedback → Invert force direction** before another low-strength test. |
| Wheel skips during turns | [Compare G920 timing](#force-feedback). If a Logitech wheel still cuts out every few seconds, [report it](https://github.com/maruyamajin/wheel-bridge/issues/new/choose) with your G HUB version and log. |
| **CLUTCH IN TO START** or **DIDN'T START** | The car is in gear. Keep the clutch down (or select N) until the engine runs. |
| The car rolls back on a hill | That's **Roll back on hills**. Hold the brake until the clutch bites, or turn it off under **Stalls & hill starts**. |
| Stalls too easily uphill | Use 1st and slip the clutch with some revs, or lower **Hill load**. |
| Kerbs and surfaces feel too busy or too quiet | Adjust Kerb kicks, Front thump, Suspension texture and Surface feel under **Simulation**. They need **Tyre force feedback** on. |
| The in-car steering wheel doesn't follow yours | Hold your wheel straight a moment, then turn past a quarter lock once. The log line `Cabin wheel:` shows how many poses it set. |
| The roadside flickers in first person | Turn **Head swing (experimental)** off. The still cockpit camera doesn't flicker. |
| A pad keeps taking the car | Check **Steering → Only controller buttons** is on, then look in the log for the takeover cause. |
| Manual mode or RPM features unavailable | The gearbox hook checks game build 1.0.2.1. Another build can disable manual shifting, the rev needle, engine vibration and RPM LEDs. |
| Inputs feel filtered | The game applies stick smoothing and speed-sensitive steering. Tune gain and speed boost in small steps. |
| The wheel lightens early in a new car | Tyre feedback learns each car's grip in its first hard corners, then keeps it. |
| Menu on a gamepad also moves the game | The game sees the pad too. Park before using it. |
| Only one indicator flashes with Hazard lights | Wheel Bridge switches both on. If only one flashes, [report it](https://github.com/maruyamajin/wheel-bridge/issues/new/choose) with your car. |
| No force feedback | Another application may be holding exclusive access to the wheel. Check your wheel software and close other driving applications. |
| Menu keys also move the game | ViceHook older than 0.7 passes arrow keys and Enter through. See the [ViceHook install notes](#install) before updating. |
| Car recognition takes a few seconds | If the saved gearbox link fails validation, the plugin can fall back to matching your throttle while it learns again. |
| Indicators are reversed | Try **Car functions → Swap indicators**. |
| RPM lights stay dark | MOZA: close Pit House and check the LED message type. Logitech G27, G29 and G923 for PlayStation/PC: turn on **Logitech rev lights (test)**. |

[Back to top](#top) · [Calibration](#setup-guide) · [Report an issue](#reporting-issues)

## Roadmap

### Next

- **Telemetry out to SimHub**, so bass shakers, motion seats and dashboards can use Wheel Bridge's data, including each wheel's suspension.
- **Auto-tune for each car**: the force tuner (0.9.1) per car, so each keeps its own level.
- **Sand that drags the wheel**, told apart from grass.
- **A flicker-free moving first-person camera.** Any camera movement from a script currently makes the roadside flicker.
- More wheel tests, especially the VelocityOne Race ([#3](https://github.com/maruyamajin/wheel-bridge/issues/3)).

### Longer-term plans

More wheel tests are welcome, especially on the G920 and VelocityOne Race. I'd like to get better starting settings for each wheel and make the setup guide catch problems like reversed feedback and a busy MOZA serial port.

Longer-term ideas include a wheel-button lap timer with splits, rev lights for more wheel brands, more car controls and support for additional runtimes and game builds. I'd love to cruise with friends on wheels one day. Wheel Bridge has no multiplayer of its own, but it is meant to work inside multiplayer mods such as VI:MP ([details](README.md#multiplayer-mods)).

## Reporting issues

**[Share a wheel test or report a bug](https://github.com/maruyamajin/wheel-bridge/issues/new/choose)**. Include your wheelbase, pedals, shifter, how they're connected, and the versions of Wheel Bridge, VODKA and ViceHook. Tell me what you did, what you expected and what happened.

The quickest way: save your settings, then choose **Create local report ZIP** on the main menu. It collects the logs and INI into `mods\WheelBridge-report-*.zip`. Nothing is uploaded; check it for personal details before attaching it. For a driving problem, **Record driving session** writes a CSV of what the wheel and car did.

For gearbox problems, set `GearboxLog=1` under `[Debug]` in the INI. For pedal issues, use `LogRawAxes=1`. Reload, reproduce the problem and attach `WheelBridge.log` and `ViceHook.log` from `mods`. Check for personal details such as folder names before sharing. Turn the extra logging back off afterwards.

Review any logs before sharing them. With `FeelLog=1`, the log also notes the tyre readings every two seconds, which helps with feedback reports.

### Community credits

- Thanks to [@ThamaKlara](https://github.com/ThamaKlara) for reporting the regular wheel cutouts in [#6](https://github.com/maruyamajin/wheel-bridge/issues/6).
- Thanks to [@GPTSol6-1](https://github.com/GPTSol6-1) for tracking down the G920's missing neutral and measuring feedback updates in [#5](https://github.com/maruyamajin/wheel-bridge/issues/5).
- Thanks to Trevor [@trevorkinzer](https://github.com/trevorkinzer) for the [T300 and TH8A test](https://github.com/maruyamajin/wheel-bridge/issues/2) and [six sessions investigating gearbox delays and freezes](https://github.com/maruyamajin/wheel-bridge/issues/4).
- Thanks to [@TheKidiKehT](https://github.com/TheKidiKehT) for flagging the [VelocityOne Race detection problem](https://github.com/maruyamajin/wheel-bridge/issues/3).
- Thanks to the reporter of [#8](https://github.com/maruyamajin/wheel-bridge/issues/8) for the ODDOR-GEAR and SIMAKER device details, and to the Discord drivers who found the stick-drift takeovers.
- Thanks to Codex (OpenAI) for code reviews and audits of 0.7.3, 0.8 and 0.9, including the downshift blip fix, the simulation clock and the suspension reader.

## Why Wheel Bridge exists

I love Racing Miku, racing games and driving my little kei car.

Of all things, it was the traffic that made me want a wheel in GTA VI. Someone signals, a pedestrian steps off the kerb, the light changes, and suddenly I want to be doing all those little things myself. Check the road, find first, ease off the clutch. That's where this started.

## Building

<details>
<summary>Build the Windows x64 plugin and run the tests</summary>

To build **0.9.1 beta**, check out the `0.9.1-beta` release tag (`git switch --detach 0.9.1-beta`). To play, download the [packaged ZIP](https://github.com/maruyamajin/wheel-bridge/releases/download/0.9.1-beta/WheelBridge-0.9.1-beta.zip).

With CMake and Visual Studio's x64 C++ tools, run the following from the project root.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

To cross-compile from Linux with MinGW-w64, use the following command.

```sh
x86_64-w64-mingw32-g++ -std=c++17 -O2 -shared -DUNICODE -D_UNICODE -static -static-libgcc -static-libstdc++ -s \
  src/WheelBridge.cpp -o WheelBridge.asi -ldinput8 -ldxguid -luser32 -lsetupapi -ladvapi32 -lpsapi -lws2_32
```

For individual tests on Linux x86-64, run the following commands.

```sh
g++ -std=c++17 -Isrc tests/test_mapping.cpp -o test_mapping && ./test_mapping
g++ -std=c++17 -O2 -Isrc tests/test_hook.cpp tests/fake_update.S -o test_hook && ./test_hook
g++ -std=c++17 -O2 -Isrc tests/test_link.cpp -o test_link && ./test_link
for t in ignition driver_input downshift handbrake latency assists tyres padmenu sim cabin_wheel susp_feel camera road contact; do
  g++ -std=c++17 -O2 -Isrc tests/test_$t.cpp -o test_$t && ./test_$t
done
g++ -std=c++17 -O2 -Isrc tools/tyre_replay.cpp -o tyre_replay   # replays a research recording
```

| Path | Contents |
|---|---|
| `src/WheelBridge.cpp` | Game script, input worker, feedback, menu and gearbox integration |
| `src/WheelMapping.h` | Steering, pedals, feedback and gearbox calculations |
| `src/WheelHook.h` and `src/WheelLink.h` | Gearbox hook and vehicle identification |
| `src/TyreFeel.h` | Tyre feedback from each tyre's forces, load and wheel speed |
| `src/Assists.h` | Launch control, ignition cut, auto-blip, cruise, limiter and creep |
| `src/PadMenu.h` | The menu on a gamepad |
| `src/SuspFeel.h` | Suspension and surface feel from each wheel's travel |
| `src/SuspensionResearch.h` | Reads each wheel's travel, surface and off-road flag |
| `src/SimFeel.h` | Rack, scrub, braking weight, engine braking, clutch lag and wet roads |
| `src/CabinWheel.h` and `src/PoseProbe.h` | The 1:1 steering wheel in the car |
| `src/Camera.h` | First-person camera, head swing and head tracking |
| `docs/research/` | Where the game keeps tyre forces, loads and wheel speeds |
| `tools/tyre_replay.cpp` | Replays a research recording through the tyre model |
| `config/WheelBridge.ini` | Default settings |
| `tests/` | Tests for input, mapping and vehicle behaviour |
| `tools/input-probe/` | Standalone viewer for wheel axes and buttons |

</details>

## License

GPL-3.0-or-later. See [LICENSE](LICENSE) for the terms and [NOTICE.md](NOTICE.md) for third-party credits and trademark notices.

[Back to top](#top) · [Download Wheel Bridge](https://github.com/maruyamajin/wheel-bridge/releases/download/0.9.1-beta/WheelBridge-0.9.1-beta.zip)
