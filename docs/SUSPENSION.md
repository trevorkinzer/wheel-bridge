# Wheel Bridge 0.9 • Suspension research 1

> Developer builds only: the recorders are left out of release builds. Build with `-DWB_RESEARCH=1` to use them.

Use the root menu's **Record suspension test** action with **Tyre force feedback** enabled. The probe runs only during this capture. It uses the established player gearbox link and reads candidate wheel data. It never supplies steering forces or modifies vehicle physics. The previous road and session recording formats remain unchanged.

## First drive

Use a four-wheel car on a clear in-game road. Close the menu and give it a few seconds. The HUD should show SUSP, four candidate millimetre values and four surface IDs. If it only shows waiting, save the file anyway. The status code is useful.

| Approximate time | Action |
|---|---|
| 0–10 s | Stop on level pavement. Then drive straight. |
| 10–25 s | Take a low kerb with the left wheels only. |
| 25–40 s | Repeat with the right wheels at similar speed. |
| 40–55 s | Cross a speed bump squarely with all four wheels. |
| 55–70 s | Accelerate in a straight line and brake to a stop. |
| 70–90 s | Transition from pavement to grass or dirt, then return. |

Select the same action to save early. It saves automatically after 90 recorded seconds or at the row limit. Wait for the save message before reloading. The file is WheelBridge-suspension-*.csv in the mods folder. In WheelBridge/Session-review.html select the CSV and choose Suspension 0 through 3 from the plot selector. Raw CSV includes interrupted and airborne samples which the viewer excludes from its driving summaries.

## Evidence needed

Indices 0–3 remain unlabelled. Check repeated left and right kerb crossings against load peaks to determine side. Check whether the front pair reaches the same speed bump before the rear. Compare brake dive with the existing tyre load readings. Record each vehicle model separately. Check that readings vary, and distinguish zeros from unavailable samples. Do not use these fields to drive force feedback until polarity, wheel order, contact, timing and consistency across cars have been established.

## CSV and provenance

The research format appends 17 columns to the 51-column session format. For each wheel, depth is a candidate displacement in metres, material is a numeric ID, offroad is a raw byte and hit is a raw 32-bit value. Zero depth alone does not prove loss of contact. This build does not classify surface names. No raw memory addresses are exported.

| susp_status | Meaning |
|---|---|
| 0 | Capture blocked or tyre data disabled |
| 1 | Player, gearbox or expected layout unverified |
| 2 | Unreadable wheel list or block |
| 3 | Duplicate or invalid wheel address, non-finite depth or candidate outside 0–1 m |
| 4 | Vehicle or wheel list changed during capture |
| 5 | Four plausible readable samples. Physical meaning still requires validation. |

Unavailable research fields are -1. Samples use script cadence. A brief kerb impact can fall between frames. Readability checks cannot guarantee an atomic snapshot of game physics.

The shared gearbox location suggests that Wheel Bridge's existing tyre owner is at simulation base + 0x2e30. The older wheel recordings begin at owner - 0x1000 and cannot verify the candidate list at owner - 0x2b38.
