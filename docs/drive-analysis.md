# Drive recording and analysis

**Record drive** (menu > Setup & tools, with Show advanced settings on) records one drive to
`WheelBridge-session-<n>.csv` in the mods folder, roughly 30 rows a second
on the script clock. Press it again to stop and save. Recording only reads
values, so driving, steering and force feedback are the same with it on or
off. The file is written on its own thread after you stop, never inside the
force-feedback loop. Up to 72,000 rows (about 40 minutes) are kept. Rows past
that are counted in `dropped_rows` and never dropped silently. Files stay on
your PC.

To read a recording, open `tools/drive-report.html` in a browser and pick one
or more CSV files. You can also run
`node tools/drive-analysis.js report.html Name=file.csv`.

## Labels

Every figure in the report is labelled with one of these:

| Label | Meaning |
|---|---|
| observed | read from the game (velocity, yaw rate, wheel speeds, the game's steering input) |
| estimated | derived by Wheel Bridge from observed values (sideslip, spin ratio, front angle, delays) |
| modeled | Wheel Bridge's own output (stick request, alignment target, requested force, coupling) |
| unavailable | not in this recording |

## Main channels

| Column | Unit | Sign / meaning | Label |
|---|---|---|---|
| `seconds` | s | from the first row; one clock for every channel | — |
| `speed_ms` | m/s | ground speed | observed |
| `forward_ms`, `right_ms` | m/s | car frame, + forward / + right | observed (valid when `motion_valid`=1) |
| `yaw_left_dps` | deg/s | + turning left | observed |
| `sideslip_deg` (schema 2) | deg | atan2(right, forward), + right, ±180 (past 90 means backwards) | estimated |
| `steer` / `rim_deg` | −1..1 / deg | the wheel's position (+ right) | observed |
| `stick_request` | −1..1 | what Wheel Bridge sends the game | modeled |
| `game_input` | −1..1 | the game's own steering input | observed (valid when `steer_valid`=1) |
| `front_est_deg` | deg | rack estimate; **not** both front wheel angles | estimated |
| `rim_target_deg` | deg | where the force feedback pulls the rim | modeled |
| `force_request` | −1..1 | force sent, after limits | modeled (not motor torque) |
| `force_pre_limit` (schema 2) | −1..1 | force before soft clipping and the endstop | modeled |
| `limit` | 0/1, −1 | clipping this row (−1: force feedback inactive) | modeled |
| `pad_x`, `pad_ry` | −1..1 / 0..1 | controller steering / throttle while the controller drives | observed |
| `fl_…`–`rr_…` | raw | drive, transfer, reaction, brake, aux: game units, **unverified as torque** | observed (raw) |
| `*_lat_n`, `*_lon_n` | N | tyre forces | observed |
| `*_road_rad_s`, `*_spin_rad_s` | rad/s | wheel road speed and spin speed | observed |
| `load0_N`–`load3_N` | N | wheel loads, FL FR RL RR | observed |
| `engine_rpm`, `stalled` (schema 2) | rpm, 0/1 | | observed / modeled |
| `slide_outcome` (schema 2) | code | set on the row where a slide ended: 1 controlled, 2 recovered, 3 stopped, 4 spin, 5 impact, 6 interrupted | estimated |
| `schema` | — | 2 for this version; older files have none (schema 1) | — |

A blank cell means the value is missing. It is never a zero. A row marked
invalid (`motion_valid`, `wheel_data_valid` or `steer_valid` 0) is skipped
and counted. Airborne rows are flagged (`flags` bit 2).

## The four analyses

1. **Differential behaviour.** The left/right differences on each axle for
   the drive channel (raw units), compared with wheel-speed differences,
   steering, load and throttle as correlations. The front drive share is shown
   only on throttle with a total above noise. No differential type or torque
   vectoring is claimed from a difference.
2. **Tyre recovery.** Each event at 15° of sideslip or more, by throttle use
   (sustained, lift, braking, handbrake, mixed). Wheelspin settling and the
   body straightening are reported as separate times. Ratios are blocked
   below 4 m/s or with little rear load. Events are flagged for airborne,
   reversal, impact and missing data.
3. **Steering response.** Sustained changes in the request (0.15 or more
   within 0.2 s). Changes that reverse within 0.4 s are rejected. The report
   gives request→game delay and game→front-estimate delay separately, by
   device, speed band and turn-in vs return, with the sample count. The
   uncertainty is about one sample interval.
4. **Self-alignment.** Force-feedback time, time clipping, how often the
   requested force was over the limit before clipping, and unwind episodes:
   time to half the error, overshoot, oscillation, slow unwinds and ones at
   the front grip limit. This is a baseline only, because this build does not
   change the force curve.

## Slides

The in-game meter (`src/Drift2.h`, scoring version 2) and the report use the
same rules:

- **Entry and hold.** A slide starts at 10° and 20 km/h while moving forward.
  It holds down to 7°.
- **Transitions.** A transition needs 0.16 s at 12° or more the other way.
  Brief centre crossings don't count.
- **End.** A slide ends 1.5 s after the angle drops back.
- **Outcomes:**
  - controlled exit;
  - recovered (the peak went past 60°);
  - stopped;
  - spin: past 100°, or travelling backwards;
  - impact: speed lost at over 2.5 g, measured over 20 ms or more;
  - interrupted: a missing or invalid sample, or a pause.
- **Personal bests.** Only controlled, recovered and stopped slides can set
  one. A spin or impact loses the points. An interrupted slide is shown but
  never sets a best. A bad sample no longer erases the best.
- **Held angle.** The middle 80% of the slide's time, so a spin's brief spike
  barely moves it.
- **Personal records.** Kept in `[DriftRecords]` per car model, input (wheel
  or controller), assist mode and scoring version. A scoring or physics
  change never replaces an older record silently.
- **Fairness.** There is no line, proximity, wall bonus, speed target or
  "ideal angle". The score never feeds back into physics, steering or force
  feedback.
