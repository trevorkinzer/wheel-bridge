# Gearbox research drive

> Developer builds only: the recorders are left out of release builds. Build with `-DWB_RESEARCH=1` to use them.

Start with the Futo and Elegy. Use the same flat stretch of road for both. Leave the clutch and brake calibration unchanged.

1. Park in the driver's seat. Open the backslash menu, go to **Gearbox & clutch**, and note the current **This car gearbox** choice. Select **Automatic** and return to the main menu.
2. Select **Record gearbox test** and close the menu. Wait for **STOCK REC**. If it stays on **Waiting for data**, try a gentle start. The game needs to identify the player's gearbox. Avoid switching to the controller during a recording.
3. Idle for five seconds. Accelerate gently through three shifts, hold a steady speed for five seconds, then brake to a stop. Repeat with stronger throttle. Keep the wheels straight and avoid wheelspin.
4. Select **Record gearbox test** again to save. Leaving the car, changing driver sessions or reaching five minutes also ends the recording. Check for the saved message before reloading.
5. Restore the original model choice. For the R5 manual baseline, Default follows the global manual setting. Record a second run in **MANUAL** with a slow clutch release, an upshift, a stop, and a hill start. Use the engine button after a stall if engine-button-only is enabled.
6. Repeat with the second model. Files stay in the local mods directory as `WheelBridge-gearbox-<model>-<tick>.csv`. No upload is required.

## Reading the data

- `stock` means Wheel Bridge manual gear control was inactive. Other driving assists may still affect the run. A stock upshift alone cannot identify the factory gearbox.
- `ms` measures elapsed time from the first captured gearbox update. The script samples the latest update each frame. Short transitions can be missed. Pauses and menus can leave gaps.
- `request_to_engage_ms` runs from the first observed mismatch until the requested forward or reverse gear is engaged and stable in that sample. Blank means no measured completion. It is a sampled estimate, not the entire mechanical shift time.
- `engaged` and `wanted` use 0 for reverse, -1 for neutral or another pre-first slot, and -2 for an invalid index. Ratio columns are raw game slots. First gear starts at `first_slot`. Validate ratios against steady-speed RPM before using them in a model.
- Speed is in metres per second. The engine and top speed signals are converted from radians per second to RPM. Wheel road and spin channels retain raw game units. Validate units before calculating slip.
- Pedal gas and brake are normalized. Clutch pedal travel is a percentage. Bridge coupling is a manual-mode estimate. The game's internal clutch pressure is unknown.
- Chassis grade is estimated from body pitch and can move under braking. Treat it as a slope estimate when stationary. Unavailable readings may be blank. Exclude airborne, slipping and stalled samples when comparing ratios.
