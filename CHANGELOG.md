# Changelog

## 0.9.2-beta (2026-12-23)

0.9.2 is about the cockpit and the controls: a first-person camera that no
longer flickers, a simpler menu, every button mappable from a wheel, a key or
a controller, and a drive recorder that explains what the car did.

### First person
- **No more roadside flicker:** head swing glides between two cameras, so the camera on screen is never moved by script. **Head swing glide** (ms) sets the glide; 0 is the old direct way. Head tracking (opentrack) glides too.
- **Works in any car:** the eyes come from the driver's head bone when a car has no first-person calibration (no F7 needed).
- **Head swing:** a little by default; **Head turn limit** (20°), **Head return speed** (200%: back to the road faster than it turns away, eased with no hitch). **Field of view** always applies.

### Menu
- **Six folders** on the first page (Wheel & force feedback, Driving, View, HUD, Button mapping, Setup & tools) plus Save / Undo / close; Esc goes back one level.
- **All button mapping in one folder:** Gear buttons (sequential, Reverse, H-pattern with the wizard), Car buttons, Camera buttons, Controller buttons, Button test.
- **A description for every setting.** A page's state now shows in the description ("Now: ...") instead of on the right.
- **Button test** shows every device like a sim's controller page: eight axes with the travel reached, what each drives, and a numbered button grid that lights on press and tints buttons that have a job.
- Device panels, the HUD editor, mouse buttons and telemetry follow the menu theme. DualSense opens the menu with **R1 + D-pad right**.

### Controls
- **Keyboard and controller bindings** for every gear, car, camera, cruise and limiter function, apart from the wheel button. A key is taken from the game only while driving (with a warning if the game uses it); a controller binding is two buttons held together, so each button alone keeps its game job.
- **A second device button** per function: wheel paddles and a shifter's sequential lever can both shift.
- **One shifter, H and sequential:** when a shifter reports the same buttons in both modes (VelocityOne Multi-Shift), a tap shifts sequentially and a hold is the H gear.
- **Gate to gate without neutral:** the last H gear is kept 350 ms after its button lets go.
- **Reverse button** for sequential shifting (R when stopped, again for N).
- **Keys are only real keys:** a controller's Windows gamepad codes can no longer be bound as a key (one made the handbrake shift up).
- **Analog handbrake:** the lever's pull pulses the game's handbrake. **Detect handbrake** finds its device and axis.

### Clutch and gearbox (with Engine can stall on)
- **Clutch to shift** covers every shift (H, paddles, sequential): without the clutch it grinds and stays in gear.
- **Rough clutch shock:** a fast release after a shift or from N into 1st lurches the car, judders the engine and kicks the wheel.

### Cabin
- **1:1 steering wheel:** the rest is learned once and kept, so the game's idle nudge no longer turns it; the pose is set every frame.
- **Gear stick follows the gear:** found by its name or by its place beside the seat (the log lists what it found).
- The tyres block no longer says "no tyre data" when parked.
- **Driving tips** pop-ups (clutch in to start, stalled ...) are off by default.

### HUD and telemetry
- **Every telemetry block moves on its own** in the HUD editor; JOIN puts them back in one strip.
- **Car radar:** cars within 20 m from above, orange on the side where one is alongside.
- Telemetry is on by default with the drift meter and the radar. The radar and G-meter glide between readings instead of stepping.


### Drive analysis (first build)
- **Record drive** is in every build now (menu > Setup & tools, shown with Show advanced settings on). One drive, one clock, versioned CSV (schema 2 adds sideslip, rpm, stall, slide outcome, force before limits, dropped-row count). Written off the force loop; recording changes nothing about driving.
- **tools/drive-report.html**: four analyses from one recording (differential behaviour, tyre recovery, steering response, self-alignment) plus every slide with its lead-up, labelled observed / estimated / modeled. See docs/drive-analysis.md.
- **Slide meter (scoring 2)**: outcomes (controlled, recovered, stopped, spin, impact, interrupted); a bad sample or pause no longer erases the best; spins and low-speed spins never bank; a short airborne moment no longer kills the run; impacts need 20 ms or more of data; entry/exit speed, held angle range. Personal records per car, input, assist and scoring version.
- **Drift meter style: Analysis** shows signed angle, speed, time held and steering during a slide, and how it ended afterwards.

From trevorkinzer's Linux port (github.com/trevorkinzer/wheel-bridge), the
parts that help on Windows too:

- **Softer around center (Steering, off):** less steering per degree near the
  middle, without a dead zone; full lock stays where it is. The counter-steer
  pull follows the same curve. Each driving preset has its own **Softer
  center** too: City and SUV start at 30%, like modern road cars with
  variable-ratio steering. The higher of the preset's and yours is used.
- **More hardware recognised:** Simucube 1 and 2 bases (pedals looked for on
  USB by themselves, a gentle 20% first start, starting settings from a
  Simucube 2 Pro owner), Asetek, Cammus, VRS, Simagic, PXN, AccuForce,
  FFBeast, OpenFFBoard and MMOS bases; VNM, Simagic, Heusinkveld, Fanatec,
  Asetek, Cammus, Leo Bodnar and other USB pedals, shifters and handbrakes by
  their USB ids; and Conspit rims on their own USB cable ([Shifter] AlsoNames).
- **Wheel type** knows the new direct-drive bases.
- **Multiplayer mods:** Wheel Bridge notes VI:MP in the log, and lists the
  features an older ViceHook turns off. Many multiplayer mods bring their own,
  often older ViceHook (VI:MP does), so some features are off there. The
  README says how VI:MP server owners let Wheel Bridge in (vimp_allowed_files).

## 0.9.1-beta (2026-12-23)

0.9.1 is about hill starts, stalls and an easier setup. Codex (OpenAI)
built the stall and creep model, per-model gearbox, HUD editor and setup
codes; Claude built the hill physics, force tuner, wheel types and shifter
wizard, and merged both.

### Stalls & hill starts (new menu page, manual gearbox)
- **New page:** Engine can stall, Hill load, Roll back on hills, and idle
  creep (moved from Gearbox & clutch and Driving assists). The ini keys are
  unchanged, so your settings carry over.
- **Roll back on hills (on):** with the clutch in or in neutral and off the
  brake and handbrake, the car rolls back down a slope. Gentle slopes stay
  put, and a car stalled in gear with the clutch up holds.
- **Hill load (100%):** uphill, the engine labours more in taller gears.
  On a 10% slope 1st pulls away, 2nd needs revs and a slipping clutch,
  3rd stalls.
- **Stalling follows the car:** the slope, the car's weight and the gear
  ratio set how much the engine has to pull. With the clutch fully up the
  engine turns with the wheels, so revving can't save a stopped or crawling
  car in gear.
- **Clutch interlock:** in gear, the Engine button only starts the car with
  the clutch down ("CLUTCH IN TO START / Or shift to neutral"). Letting the
  clutch out before the engine catches stops the start. The short start
  grace no longer covers a clutch release.
- **Pedal restart:** after a stall, pressing the gas before the clutch now
  shows why it won't start and starts once the clutch goes down, instead of
  needing the gas lifted first.
- **Fixed:** braking while rolling backward revved the engine. The brake is
  now sent against the car's real direction of travel.

### Force feedback setup (Force feedback)
- **Auto-tune force (drive 45 s):** drive normally and it sets Force level
  so the strongest forces stay below clipping, then adjusts Overall strength
  so the wheel feels as strong as before.
- **Wheel type:** Auto detects gear, belt or direct drive from the wheel's
  name and maker. **Use settings for this wheel type** sets Minimum force,
  Damper, Spring stiffness and Soft clipping to suit it. Undo changes brings
  your own back.
- **Force level (100%)** and **Minimum force (0%)**: the level before
  clipping, and a lift for small forces past the dead band of gear-driven
  bases.

### Shifter, gearbox and steering
- **Map gears with the shifter (Shifter):** a wizard asks for Reverse, then
  1st, 2nd and so on. Esc stops.
- **This car gearbox (Gearbox & clutch):** remembers Manual or Automatic
  for each car model. Park first.
- **Drift catch on road cars:** when the rim spins back fast in a slide, the
  pull eases just before the wheels line up so the rim doesn't overshoot.
  Rear slip on road cars builds in smoothly, with no snap as grip returns.
- **Drift mode is now Steering assist:** Custom, Off, Street or Training.
  The retired Light Drift setting becomes Off.
- The car's heading is now read in the right unit (VODKA gives radians).

### Other runtimes
- **Runtime detection:** the log names the runtime (VODKA, larp and its forks
  such as larp-more-better, Project ReVIve, Kelvaroq or a VIctory fork), and
  the "no SDL3" message says where that runtime expects SDL3.dll. Each one
  loads SDL3.dll and lists pads with SDL_GetGamepads, as VODKA does, so the
  virtual controller should reach the game. Untested outside VODKA so far.

### HUD and menu
- **Research recorders left out of the release:** the Record gearbox,
  driving session, suspension and road test actions, and the [Debug]
  WheelResearch and NitroScan switches, are only in developer builds
  (-DWB_RESEARCH=1). Create local report ZIP stays for bug reports.
- **Smoother HUD editor:** the dragged panel is moved before the HUD is
  drawn, so the speedometer and its outline move together. Auto brightness
  no longer reads the game's picture while the menu or editor is open,
  which could make the mouse stutter.
- **Edit HUD:** park, open the menu and press H (or click EDIT HUD) to move
  the speedometer and telemetry with the mouse. Enter saves, Esc cancels.
  Needs ViceHook's mouse support.
- **Live preview (Speedometer):** sample speed, gear and revs while parked
  on the page.
- **Auto brightness (Speedometer, off):** dims the HUD from the light in the
  game window, down to Dark level.
- **Setup codes (main menu):** Copy setup code puts your steering, feedback,
  simulation and HUD tuning on the clipboard as a WB1 code, with no
  bindings, strength or calibration. Read setup code and Apply setup code
  use someone else's; Undo changes restores yours.

## 0.9.0-beta (2026-12-21)

0.9 brings the road into the rim. Wheel Bridge now reads each wheel's
suspension, the surface under it and the rain, and turns what each one does
into its own feel. 0.8.1 was never released on its own; its changes are here.

### The road through the wheel (menu > Simulation, ini [Simulation])
- **Suspension feel, per wheel.** Wheel Bridge reads how far each of the four
  wheels' suspension is compressed and keeps the physical effects apart:
  - **Kerb kicks (50%):** a kerb or pothole under one front wheel turns the
    rim toward that side for a moment. Front-left goes left, front-right goes right.
  - **Front thump (50%):** both fronts hitting at once (a dip, a speed bump)
    is a short thump with no pull either way.
  - **Rear vibration (40%):** bumps under the rear wheels come through as a
    softer shake, never a pull on the rim.
  - **Light over crests (50%):** the fronts extending fast makes the steering
    go light for a moment.
  - **Suspension texture (40%):** many small movements as fine road texture.
  - **Bottoming out:** a wheel slamming into the end of its travel gives a
    hard thump, toward that side for a front wheel.
  - **Landings per wheel:** for 0.4 s after a jump, the first wheels down hit
    harder and from their side.
  - Normal body roll and pitch are filtered out. The thresholds come from
    recorded drives, so ordinary driving sets nothing off.
- **Surface feel (50%):** each surface the game reports is learned in about
  2 s of driving on it and gets its own feel: chatter on cobbles and broken
  tarmac, a soft wobble and slightly lighter steering on grass and sand,
  crunch on gravel and dirt. The log names each one as it is learned.
- **Wet roads (50%):** in rain the road wets over about 20 s and dries over
  about 2 minutes. Wet steering is lighter, and at 70-130 km/h in heavy rain
  the front can float now and then (aquaplaning).
- **Crash jolt (60%, Force feedback > Slides and crashes):** any hard hit,
  head-on and from behind too, shakes the rim hard for a moment, stronger the
  more speed it took off. A side hit still adds the impact kick's pull.
- **Steering and drivetrain, off by default:** steering rack friction and
  weight, braking weight (weight transfer), tyre scrub at full lock, engine
  braking and clutch inertia. Try rack friction 30% and rack weight 20%.
- **Tyre load detail (ContactDetail) is now 50%.**
- **Soft clipping and a steering-lock endstop (Force feedback > Limits):**
  strong forces bend toward the limit instead of hitting a flat wall, leaving
  room for the shakes on top; past full steering lock the rim pushes back
  like a rack at its end.

### In the car
- **1:1 steering wheel (Cabin, on):** the steering wheel in the car turns
  exactly as far as yours. Hold it straight a moment, then turn past a
  quarter lock once so it learns the wheel's axis.
- **First person (Camera):** a still cockpit camera at the driver's eyes,
  the one view with no roadside flicker. Seat, height, side, field of view and
  look-down sliders. **Head swing (experimental, off)** looks into slides and
  corners and sways with the g-forces; the roadside flickers while it moves.
  **Head tracking with opentrack** (UDP to 127.0.0.1:4242). Hide the driver's
  head or the whole driver. Wheel Bridge no longer takes over VODKA's F7
  first person.
- **Cabin sounds** (volume starts muted): indicator ticks and gear grind.
  The shift beep is now off by default.

### Controls and devices
- **Stick drift can't take the car:** by default only a
  controller's buttons and D-pad pause the wheel. Steering > Only controller
  buttons switches sticks back on.
- **Smooth centre:** deadzone compensation ramps through zero, so small turns
  no longer step past the game's stick dead zone.
- **Pauses and the map (#6):** the wheel and virtual pad stay connected
  through pauses and the map, so steering comes back at once.
- **ODDOR-GEAR shifter (478A:7353) and SIMAKER handbrake (102A:1888)** are
  found as extra devices (#8).
- **Missing SDL3 (#7):** without VODKA's SDL3 runtime the wheel can't reach
  the game. Wheel Bridge now says so on screen and in the log.
- **Input check:** if throttle or brake is sent but nothing responds, it says
  so once and names the usual causes (another controller has the triggers).
- **Logitech rev lights (test, off):** G27, G29 and G923 for PlayStation/PC.

### Assists
- **Auto-blip and launch control are now off by default.** Both rev the
  engine for you; turn them on under Driving assists. Auto-blip no longer
  fires when stopped.

### Menu
- **Simpler menu:** the everyday settings show first; **Show advanced
  settings** at the bottom brings back the rest. New Simulation and Menu
  pages, new page icons and instant selection.
- **Recorders:** Record driving session, Record suspension test and Record
  road test write CSV files to mods for tuning and bug reports.
  `tools/Session-review.html` opens a session in the browser.
- **Create local report ZIP** collects the logs and INI for an issue. Nothing
  is uploaded. Review it before sharing.

### ViceHook
- **ViceHook 0.27.1 or newer**, which fixes the 0.25.0/0.26.0 startup crash
  (ViceHook #87). With a newer ViceHook the pad's D-pad, A and B stay out of
  the game while the menu is open.
- `WheelBridge.manifest.ini` lets ViceHook's opt-in update check tell you when
  a newer Wheel Bridge is out. Nothing is downloaded.

### For developers
- New: `src/SuspFeel.h` (suspension and surface feel), `src/SuspensionResearch.h`
  (per-wheel reader), `src/SimFeel.h` (rack, scrub, transfer, engine braking,
  clutch lag, wet roads), `src/CabinWheel.h` and `src/PoseProbe.h` (1:1 cabin
  wheel), with tests. Research notes in `docs/SUSPENSION.md`.
- Thanks to Codex (OpenAI) for the 0.9 audit (a high-resolution clock for the
  simulation, the wet-road onset fix) and the suspension research reader.

## 0.8.0-beta (2026-12-20)

Our biggest update yet: tyre force feedback from the game's own tyre data,
driving assists, and the menu on a gamepad.

### Driving assists (menu > Driving assists, ini [Assists])
- **Launch control:** stopped in 1st, hold the clutch (or the brake) and
  floor the throttle: it arms. Let go: the revs are held at a launch target
  (65% of the redline, adjustable) so the tyres bite instead of spinning up,
  until 2nd gear, 60 km/h, a lift or a brake.
- **Ignition cut on upshifts:** upshifting with the throttle held cuts it
  for 80 ms, so the next gear goes in cleanly (flat shifting).
- **Auto-blip on downshifts:** off the brake, a downshift gets a short blip
  of throttle (only as far as the clutch is out, so it never pushes the car
  with the clutch in), and no shift kick in the rim. It is cancelled by any
  gear change, braking or leaving forward gears, and never sent while the
  engine button keeps a parked car's pedals blocked.
- **Cruise control** (needs a button): holds the speed you set it at, from
  20 km/h. The brake or the clutch switches it off; the throttle can always
  ask for more.
- **Speed limiter** (needs a button): caps your speed at the set limit
  (50 km/h by default).
- **Counter-steer assist** (off by default): in a slide, part of the way to
  opposite lock is added to your steering. It only ever adds counter-steer.
- **Creep** (off by default): with the manual gearbox, the engine running
  and the clutch out, the car rolls off at walking pace in 1st, 2nd and
  reverse. The game has no idle torque, so the stand-in throttle also revs
  the engine a little.
- Speedometer skins can show `cruise`, `limiter` and `launch` lights.

### Force feedback
- **ABS pulse:** braking hard at speed pulses the rim (30%, adjustable).
- **Standstill weight:** the wheel is heavier to turn when stopped (the
  tyres scrubbing) and lightens as you roll, gone by 12 km/h (30%).

### Tyre force feedback: the game's own tyre data (new, on by default)
Wheel Bridge now reads each tyre's forces straight from the car: how hard it
pushes sideways and forward or back, how much weight it carries, and how fast
its wheel turns against the road (found and checked on a rear-wheel-drive
Cheetah and an all-wheel-drive Elegy; `docs/research/TYRES.md`). The wheel's
weight now comes from what the tyres are really doing. Prefer the older
feel? Force feedback > Tyre force feedback off (or `TyreData=0`). Tell us how
it feels: it is still being tuned.
- The weight comes from the front tyres: it builds as they work and goes
  light as they reach their limit (understeer) or lock; braking loads them
  and the wheel gets heavier.
- Lock-up judder and a short wheelspin rumble from the real wheel speeds
  (wheels off the ground ignored).
- Each car model's grip is learned in settled cornering, in three speed
  bands (grip grows with speed), and kept (`[Learned] TyreSideGrip.*`).
- Losing the tyre values (a jump, a glitch) stops the cues at once and eases
  back to the usual feel; any car whose tyres cannot be read, or a bike,
  uses the usual feel.
- **Tyres panel** in the telemetry: each tyre filled by the grip it uses,
  green to yellow to red, blue while it locks, orange while it spins.

### Menu with a gamepad
- **DualSense / DualShock / Xbox pads drive the menu**: hold the touchpad
  button (Xbox: View + Menu) for half a second to open or close it; D-pad to
  move and change values, Cross / A to select, Circle / B to go back.
  Using the pad in the menu does not pause the wheel. (The game sees the pad
  too: park first.)
- **Hold to go faster**: a held direction repeats, quicker the longer it is
  held, and a held Left / Right on a value takes bigger steps, so a slider
  fills fast (keyboard arrows too).

### Wheels other than MOZA
- **No more MOZA port scans on other wheels.** With RPM LEDs on (the
  default), Wheel Bridge looked for a MOZA serial port every 5 s on the
  input thread whatever the wheel was (seen on the G923 in #6). It now looks
  only when the wheel is a MOZA; other wheels get one log line and the
  on-screen shift light.
- **The RPM LEDs have their own thread**: a slow or stuck port can no
  longer delay steering, only the latest state is ever sent, and a failed
  write no longer counts as sent.
- **A device swap is noticed** even when the number of devices stays the
  same (one unplugged, another plugged in).
- Button assignments on extra devices name the device and its own button
  number ("Extra device 2 ('VirtualMeter-Shift') button 0 ... saved as 128").

### For developers
- `tools/tyre_replay.cpp` replays a wheel research recording through the
  tyre model; `tests/test_assists.cpp` and `tests/test_tyres.cpp` added.
- Reviewed by Codex (OpenAI) before release: the blip fix and tests are
  Codex's patch; the tyre, LED and device findings were fixed from its audits.

## 0.7.3-beta (2026-12-20)

### Logitech wheels (#5, #6)
- **Fixed force feedback and control cutting out every few seconds** with
  Logitech wheels on G HUB. Wheel Bridge listed all controllers every 3 s to
  notice newly plugged-in devices; with G HUB that takes up to a second, and
  the wheel froze meanwhile. It now lists them only when a device is plugged
  in or out.
- **Smoother force feedback on the G920** (experimental): fewer spring
  updates and effect restarts. `G920SmoothFFB=0` in `[ForceFeedback]` goes
  back to the old timing. Thanks to @GPTSol6-1 for the report and
  measurements in #5.
- **H-shifters plugged into the wheel base** (Logitech Driving Force Shifter
  on a G29/G920/G923) now report neutral. Paddle shifts still switch to
  sequential shifting.
- **Pedal calibration is kept for the whole session.** The devices reopen
  after every pause, and a pedal held down at that moment could be taken as
  its resting end, so a released throttle read as full throttle.

### Menu and car recognition
- **The in-game menu no longer freezes the game while it saves.** It rewrote
  every setting (about 150 rewrites of WheelBridge.ini) after each change;
  it now writes only what changed.
- **No more taking a nearby car's gearbox after a game freeze.** After a
  hitch, a nearby car could update before yours and be taken as yours. Wheel
  Bridge now waits until the game is running normally again.

### Engine (with "Engine only with its button")
- **A car whose engine is off stays off until your Engine button.** While
  you get in, the car already reports its engine speed: a running car is
  left running, a car that is off is told not to start by itself. Once
  seated, an engine confirmed off (or stopped with the button) is kept off,
  but only while it is really off: a running engine is never cut.
- **A held Engine button does nothing when you sit down**: release it first.
  In the first 2 seconds, hold it for half a second to stop the engine, so a
  tap while getting in never switches a running car off.
- Cars are remembered on or off when you get out.

### Gearbox and pedals
- A refused H-pattern downshift is tried again while the stick stays in
  gear, also when the engine drops to idle with the clutch pressed.
- Quick clutch releases use your bite point and travel instead of a fixed
  15%.
- A USB handbrake keeps its rest position after a reconnect.
- The latency meter only times normal throttle presses in forward gears.

### For testers
- `[Debug] WheelResearch=1` records car data for the tyre force-feedback
  research (changes nothing in the game).

## 0.7.2-beta

- Entering a vehicle no longer issues an engine stop before seating or on a timer. Fresh RPM overrides remembered state even on same-car re-entry.
- Release a held Engine button after taking the seat. Hold for half a second to stop during the first two seconds, on controller takeover or with stale RPM. A tap still starts a stopped engine.
- Button-only mode limits pedal input when parked and confirmed off. It no longer fights the game or other controllers by repeatedly shutting down an engine.
- The log distinguishes key requests, pedal suppression and a loss of RPM after entry.

## 0.7.0-beta (2026-12-19)

### Your car, found at once
- **The car keeps its manual gearbox when the game swaps the gearbox.** The
  game gives a car a new gearbox now and then while you drive (measured by
  trevorkinzer in #4), and Wheel Bridge lost the car for 2 to 20 s each time
  (stock automatic, dead clutch). Now, on your first drive, it learns which
  part of the car holds its gearbox, from the game code that updates it,
  checks that on other cars and saves it (`[Learned] GearboxLink`). After
  that, the car's new gearbox is taken over in about 0.15 s.
- **Cars recognised as soon as their gearbox starts.** It also learns where a
  car keeps its position (found at one stop, checked at another and on other
  cars; `[Learned] CarPositionLink`). A car you get into is then recognised
  at its first gearbox update, with no need to press the throttle.
- **No learning drive needed:** the link learned on build 1.0.2.1
  (`r14+0x2A8`, `r14+0x290`) ships as the default, so cars are recognised
  at once from the first drive. It is still checked on every car, and
  learned again if it ever stops holding.
- Getting back into the car you left, after its gearbox was swapped while
  parked, takes it at once too.
- Fixed a rare false "the car's gearbox stopped updating" (two threads'
  clocks). The old position-near-the-gearbox probe is removed: it never
  found anything.

### Driving
- Manual clutch travel scales throttle through the bite zone. Lug stalls require at least 85% engagement. Clutch dumps can still stall the engine.
- Counter-steer feedback uses estimated rear slip and front axle travel. Pull fades at low forward speed and extreme angles, with quicker release during transitions.
- **Drift pull guides instead of holding.** In a slide the wheel still pulls
  toward opposite lock, but on a softer spring, so it no longer parks the rim
  at 10 or 2 o'clock in a drift or a U-turn; it fades out at low speed.

- **The engine remembers:** getting in no longer switches the engine off. A
  car you switched off with the Engine button stays off when you come back
  to it; others keep the engine as the game left it.
- **Engine button starts reliably:** it starts an engine that is not running
  and stops one that is (read from the revs), and a second press while the
  engine cranks no longer switches it straight back off.

### Setup and devices
- **Calibrate pedals** from the main menu or the guide. Press each pedal
  once, review the axes and save. Works with inverted travel and an optional
  clutch. Steering and pedal previews also work on foot.
- Separate pedals, shifters, handbrakes and controllers can wake the input
  worker directly. The fallback interval for active devices that require
  polling is 4 ms. Optional controllers share a discovery scan.
- Reconnecting an accessory leaves the other open devices in their current
  button slots. Added recognition for E-Brake and EBrake device names.
- Gearbox position matches require two distinct updates. A timeout rechecks
  the current car and its last update before restarting the search.
- **Picking up a controller keeps the wheel paused** until you use the wheel
  on purpose: turn the rim 10 degrees, press a pedal a quarter of the way,
  press a button or change gear. Pedal noise and a settling rim no longer take
  it back (the log names what did).

- **Latency meter:** the log shows how long a sharp throttle press takes to
  reach the game ("Latency: ..."), measured where the game's gearbox
  receives it, with a summary every 10 presses.

### Fixes
- **Fixed freezes of up to 6 s while driving with "Hide when paused" on**
  (#4). Hiding and showing the overlay no longer waits for the game's window,
  and it only reacts after 1.5 s without the game running (it was 0.4 s, which
  a normal hitch could reach). The setting is now off by default while it is
  tested.
- **Turtle Beach VelocityOne Race wheel is recognised as the wheel** (#3). Every
  Turtle Beach device used to count as a shifter; now only the Multi-Shift does.
- A shifter or handbrake of a wheel brand (such as a Thrustmaster TH8A) is
  never picked as the wheel, and a device named "Wheel & Pedals" is not skipped
  as pedals.

## 0.6.1-beta (2026-12-18, pre-release)

- **Wheel, pedals, shifter and handbrake together:** up to three shifters and
  handbrakes are read at once (it was one), for example a TH8A next to a
  separate USB handbrake. Their buttons are numbered 64+, 128+ and 192+ in a
  fixed order, so existing mappings for a single shifter stay the same.
- **Separate handbrakes work without setup:** a device named like a handbrake
  applies the game's handbrake when you pull it. New setting Shifter >
  Handbrake device picks the device by hand; the Button test page shows which
  device and axis moves.
- Shifters and handbrakes are found when plugged in later, and found again
  together after one is unplugged.
- **The speedometer gets out of the way:** it fades out on loading screens,
  fades to black and character switches, and when the phone comes up for a
  call or a message (or dims instead: Speedometer > With the phone out). In the
  pause menu it no longer stays frozen on screen (Hide when paused).

## 0.6.0-beta (2026-12-17)

- **New look for the menu, in two themes** (Speedometer > Menu look > Menu
  theme):
  - **Racing** (main): black, white and red, the Wheel Bridge logo, Montserrat
    text and spaced capitals for headings.
  - **Neon**: pink, purple and cyan with the Fredoka font.
  - Both: icons for every page, switches for On / Off settings, sliders for
    numbers, a selection that slides between rows, a fade-in when the menu
    opens, a dot on values you changed, a help box and styled
    messages. Drawn from `WheelBridge\menu\<theme>` (tools/make-menu.py);
    without it the plain menu shows.
- The pink and cyan Fredoka fonts now have every character (skins can use
  them for any text).
- **New default speedometer skin, "Racing":** the racing dash in black, white
  and red with the // Wheel Bridge logo and Montserrat numbers, matching the
  menu. The other skins stay in the list; your chosen skin is kept.
- **Reloads (Insert) are clean:** an old copy lets the wheel, the gamepad and
  the LED port go the moment a reloaded copy starts, and stops reacting to
  keys, instead of holding them for seconds.
- **Turn signals cancel themselves** once the wheel has turned toward that
  side and comes back, like the game does, so the speedometer's indicator
  light goes off with them.
- No more on-screen messages for car buttons (engine, headlights, high beam)
  or the gearbox toggle: the car and the speedometer show it.
- No more ViceHook pop-ups at the bottom left (such as "Saved"): settings save
  quietly, and the few remaining messages show only in Wheel Bridge's own style.
- New driving feel presets: **City**, a light, easy kei car (after the Daihatsu
  Mira Tocot) with a manual gearbox (choosing it turns the manual gearbox on);
  **Muscle** (heavy V8, RWD), **Supercar** (mid-engine grip), **Rally** (AWD,
  made to slide) and **SUV** (big, soft, calm).
- High beam stays on: the game used to switch it off after a second (it now
  also turns the headlights on with it, even by day in auto mode).
- The setup guide, the gear badge (bottom right) and the Button test line use
  the menu theme too.
- **Brand-neutral file names:** `WheelBridge.asi`, `WheelBridge.ini`,
  `WheelBridge.log`. Coming from 0.5 or older, the first start moves your
  settings from `MozaWheelBridge.ini` and switches the old
  `MozaWheelBridge.asi` off (`.disabled`); start the game once more after that.

## 0.5.0-beta

Getting in and driving off feels like a real car, the wheel and a controller
share nicely, and the menu is easier to find your way around.

### Getting in and starting
- **Cars are recognised faster.** Getting back into the same car is instant.
  A new car is found by where it stands (learned once from the first car,
  [Learned] CarPositionOffset), or in about a second when it is the only car
  nearby; with traffic it still matches your throttle as before. The log notes
  how each car was found and how long it took.
- **Engine only with its button** (Car functions, on once an Engine on / off
  button is set): an engine that is off - switched off, stalled, or off when
  you get in - stays off until that button. The pedal no longer starts it.
  Loading the plugin (or Insert) while sitting in a running car leaves it on.
- **Manual cars start in neutral.** A connected H-shifter decides the gear from
  the moment you sit down, so the stick in the middle is neutral.

### Wheel and controller
- **Controller pauses the wheel** (Steering page, on by default): pick up a
  DualSense / Xbox pad and the wheel lets go (no steering, pedals or forces;
  the game's own gearbox). Touch the wheel, a pedal, a wheel button or the
  shifter to take over again. "Show wheel / controller switch" puts a short
  message on screen (off by default).
- **Game stutters no longer drop the wheel:** it rides out hitches of up to
  1.5 s instead of going to neutral and back.
- **Impact kick only on a real hit:** the car has to stop at 2 g or harder
  (brakes manage about 1 g), so braking, slides, wheelspin or revving at the
  limit no longer jerk the wheel. Ignored twitches are logged with FeelLog.

### Menu (\\ key)
- Long pages scroll, with "more above / below" hints and a "7 / 27" position.
- Pages are split into small headings (Basics, Pull back to center, Road and
  grip, Slides and crashes...).
- The first page shows each page's state: steering 1.35x, force feedback
  100%, Manual, the skin, buttons set.
- Values you changed from the default are amber; the help line shows the
  default. Del puts a setting back to its default (or clears a button).
- Holding Left / Right speeds up (x5, then x20). Holding a key no longer flips
  toggles back and forth. Esc on the first page saves and closes.

### Speedometer
- Fades in and out instead of popping on and off.
- The gear no longer flicks between 1 and 2 at the rev limit.
- The NOS bar stays full and lit (the game does not report nitro).
  Speedometer > Nitro bar > "Nitro bar follows nitro" turns on an estimate
  measured in game: 3 s of nitro, 30 s to refill.
- New skin values: `nitro_firing`, `nitro_empty`.

### Removed
- The first-person view button (it never worked; use your first-person mod's
  own key). Speedometer > Hide in first person stays.

## 0.4.0-beta (2026-12-16, pre-release)

- First-run setup guide: the first time the menu opens, a few steps set the wheel rotation, steering speed, force feedback, driving feel preset, pedals (live bars), gears and speedometer. Skip with Esc; run it again from the menu (Setup guide).
- Clutch to shift (Shifter menu, optional): H-pattern gears go in only with the clutch pressed; without it the gear grinds (a buzz through the wheel) and stays out.
- A downshift that would over-rev buzzes the wheel while it waits in neutral for the revs to drop.
- Drift meter on the telemetry panel: slide angle, a drift score with a multiplier for holding the slide (up to x5), banked when the slide ends, lost in a crash; best score of the session.

- Shifter support: a separate shifter / handbrake (e.g. Turtle Beach VelocityOne Multi-Shift) is found next to the wheel; its buttons work in every mapping (numbers 64 and up).
- H-pattern gearbox: map gears 1-7 and reverse (menu: Shifter) and the gear follows the stick, neutral when nothing is engaged; over-revving downshifts wait in neutral, reverse only near a stop. Sequential mode hands back to Shift up / Shift down.
- Settings save themselves a moment after each change in the menu, so a reload (Insert, or an update) never loses them. Undo and Close without saving go back to how things were when the menu was opened.
- A shifter plugged in after the game started is found within a few seconds.
- Counter-steer and the impact kick work from the start, using GTA's usual directions; driving confirms them (corners from about 2 degrees/s of yaw count) and would correct them if a game build differs.
- The shifter's analog handbrake works the game's handbrake (Shifter > Handbrake axis); the Button test page shows shifter buttons and which axis moves.

## 0.3.1-beta (2026-12-16, pre-release)

- Fix: the car's turning was under-read (often to a fraction of the real rate at high frame rates), so the cornering weight was too light and counter-steer and the impact kick never learned the game's directions. The turn rate is now measured on the game's physics steps with a high-resolution clock.
- Counter-steer learns from ordinary steering (from about 13 degrees of wheel turn), not only big turns. With [Debug] FeelLog=1 the log shows its progress.
- Engine vibration is off by default (it buzzed all the time); turn it on in Force feedback if you want it.
- Note: corners now carry the weight they were meant to. If the wheel feels heavier than before, lower Cornering weight or Centering a little.

## 0.3.0-beta (2026-12-16, pre-release)

Driving feel for every car, and driving feel presets: Elegy and Futo.

- Not yet tested in game: please report how the new driving feel feels.
- Driving feel presets for any car (menu: Driving feel preset): Off, Elegy or Futo, each customisable and saved with your changes; strength-like values are % of your own settings.
- Elegy preset: a grippy AWD feel tuned after the R32 Skyline GT-R: heavier hydraulic steering and nose, firm unwinding, more road feel, smooth straight-six hum, AWD pull under power in a slide, 1.0 g grip limit with drop-off, notchy shift kicks, shift point at 95%, optional real 936 degree steering lock.
- Futo preset: a drift feel tuned after the AE86: light quick rack with road feel, low damping, strong counter-steer pull, little speed boost, 0.85 g grip, buzzy four, stiff solid-axle chassis, short shift kicks, shift point at 96%.
- Impact kick: a hit that shoves the nose sideways yanks the wheel that way for a moment (Impact kick in Force feedback).
- Counter-steer: in a slide the wheel pulls toward opposite lock (where the front wheels line up with the travel) instead of only going light. The game's directions are learned from your driving first and saved under [Learned].
- Tyre limit: steering weight peaks just before the front grip limit and drops off past it (Front grip limit, Front grip drop-off).
- Engine vibration through the rim, following revs and throttle, with a rev-limiter bounce; character by cylinder count.
- Bumps and landings: a thump over kerbs, potholes and crests, and a hit sized to the landing after a jump.
- Gear shift kick when a gear engages.
- Light when airborne: the wheel goes light while the car is in the air.
- Surface feel: road texture buzzes fast on fine grain and thuds slower on rough ground.
- Fix: the RPM LEDs now get engine revs with the speedometer off (they needed the speedometer or the manual gearbox on).
- Newer ViceHooks used when present (nothing changes on 0.3.2): on 0.7+ the menu's keys are kept from the game while it is open; on builds with the reload handler (newer than 0.9.1) a car stalled by the manual gearbox gets its engine back before Insert reloads Wheel Bridge; the log names the ViceHook build.
- [Debug] FeelLog=1 logs bumps, landings, shift kicks and peak sideways g, for tuning.

## 0.2.0 (2026-12-15)

Speedometer, telemetry, RPM LEDs, car functions and realistic steering feel. Tested on a MOZA R5 with game build 1.0.2.1, VODKA 0.7.0 and ViceHook 0.3.2; some features are new (see Known issues).

- Car functions on wheel buttons: headlights, high beam, flash to pass, indicators, hazard lights, interior light, doors, hood, trunk, windows, engine on/off.
- High-speed steering boost: steering gets quicker with speed (adjustable up to 300%).
- Speedometer HUD with skins (Racing dash, Dash center, Dash round, Classic): rev needle, speed, gear, shift light, estimated NOS bar, warning lights, animated portrait slot (bobs with the revs, hops on gear changes, shakes on crashes, pulses with nitro; optional blink, hit and excited pictures), a see-through picture inside the dial (Portrait opacity), Fredoka font; size, position, units and first-person hiding in the menu.
- Telemetry panel: clutch, brake, throttle and force feedback bars (force feedback turns red when clipping), steering bar, g-meter, and a 5-second graph of throttle, brake, steering and speed. Size, position, opacity and each part in the menu.
- RPM LEDs on MOZA wheels follow the engine revs (start, full and flash points in the menu; needs MOZA Pit House closed).
- Realistic centering style (now the default): no auto-centering at a standstill, the wheel unwinds to center once rolling (caster, full by about 20 km/h), weight from cornering, light when sliding; classic spring and off still available.
- Smoother speedometer: the needle glides between positions, smoothing is frame-rate independent, and the speed number no longer flickers.
- Settings menu opens with the backslash key (was Page Up), changeable in the menu (Change menu key). Saving shows a green confirmation.
- Speedometer and telemetry are off by default.
- Fix: the game's low-health heartbeat rumble no longer shakes the wheel (crashes still do); adjustable in Force feedback.
- Wheel buttons are saved as soon as you assign them in the menu.
- Skins can be hidden from the menu (`Hidden=1` in a skin's `[Skin]` section).
- Known issue: the first-person view button is not working at the moment and is turned off.
- Nitro research scanner ([Debug] NitroScan=1, read-only) for finding the game's nitro value.

## 0.1.0-alpha (2026-12-14)

First public pre-release. Tested on one wheel and pedal setup with game build 1.0.2.1, VODKA 0.7.0 and ViceHook 0.3.2.

- Steering and pedals as a virtual SDL3 gamepad inside VODKA; active only in a driver seat.
- Automatic wheel detection (MOZA, Logitech, Thrustmaster, Fanatec) with per-brand pedal profiles and hot-plugging.
- Force feedback: speed-sensitive self-centering through the wheel's own spring, cornering weight, lighter when sliding, road texture, game rumble; fade-in on entry, self-expiring forces, runaway guard.
- Manual gearbox: sequential R - N - 1 - 2 ..., clutch, neutral, brake-only braking with pedal translation for reverse, refused over-revving downshifts, optional stall, optional stock brake-reverse, gear display.
- In-game menu on Page Up with live settings, descriptions, button mapping and test pages, clutch detection, button profiles per wheel, save and undo.
