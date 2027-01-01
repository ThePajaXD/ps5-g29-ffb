# Changelog

All notable changes to **ps5-g29-ffb** will be documented in this file.

## [0.4.2] - 2027-01-01

### Compiler, Sanitizer & Buffer Safety Hardening
- **ASan + UBSan Host CI (`tests/test_ffb.c`, `.github/workflows/test.yml`):** Added comprehensive host unit tests for the control protocol (`wheelpad_ctl.c`) and malformed HTTP / CSRF / `safe_mode` guard edge cases, executed under `-fsanitize=address,undefined` alongside `-O2 -Wall -Wextra -Werror`.
- **Buffer-Safety Fixes (`probe_common.c`, `wheelpad_ctl.c`, `wheelpad_ffb.h`):** Fixed potential `stamp[16]` over-read on multi-day uptimes in `probe_common.c`, bounded `preset_file()` formatting for GCC `-Werror=format-truncation`, and unified `FFB_VERSION` into a single definition in `wheelpad_ffb.h`.

## [0.4.1] - 2026-12-31

### Stability, Real-Time Isolation & 24V 3A Hardware Protection
- **100% Zero-FS / Zero-`fsync` Real-Time Loop (`wheelpad.c`, `probe_common.c`):** Moved all config/preset/stop-file watching (`stat`/`opendir`/`fopen`) and async log/notification draining onto the background `title_thread` via atomic generation counters and lock-protected ring buffers, plus automatic `512 KiB` log rotation (`wheelpad.txt.old`).
- **Priority + Latest-Wins USB Interrupt OUT Queue:** Separated critical motor/range commands (`range`, `spring`, `damper`, `stop`) from latest-wins `const_force` and `leds` slots so 100 Hz FFB updates never starve or drop critical packets.
- **1:1 Steering Range & Telemetry Dropout Debounce:** Fixed double-scaling when manual `range` overrides preset `steer_range`, added `1000 ms` debounce on transient `tel.valid` dips (loading screens), and added 3×3 orthonormal-basis validation in `gta6_telemetry.c` to reject mismatched game builds cleanly.
- **Cockpit `:26452` Safety & Hardening (`wheelpad_web.c`):** Added same-origin CSRF check on `POST /api/config`, removed wildcard CORS on config mutations, required explicit `confirm_unsafe=1` (with browser warning modal) to turn `safe_mode` OFF, escaped JSON strings, shortened socket timeout to `500 ms`, made `ffb.conf` migration atomic, and added loopback `STOP` in `replace_running_copy()`.

## [0.4.0] - 2026-12-31

### Live Web Cockpit, Clutch Handbrake & Multi-Game Racing Presets
- **Live Web Tuning & Telemetry Dashboard (`http://<PS5-IP>:26452`):**
  - Dedicated background HTTP thread (`web_thread`, zero jitter added to the 250 Hz steering / 100 Hz FFB real-time loop).
  - Mobile & Mac dark cockpit UI displaying real-time GTA VI vehicle class, speed, G-forces, steering angle, gas/brake/clutch bars, RPM LEDs, latency, and **24V 3A motor thermal load %**.
  - 4 one-tap safe driving presets (`Seguro Diario`, `Sim Realista`, `Drift / Calle`, `Ultra Suave`) plus live sliders and toggles that apply immediately and auto-save to `/data/wheelprobe/ffb.conf`.
- **Clutch-as-Handbrake (`clutch_handbrake = 1`):**
  - Pressing the G29 left clutch pedal (>=30% travel) smoothly engages GTA VI's handbrake (`R1`) in cars, bikes, and boats for effortless drifting and J-turns without reaching for a button on the spinning wheel.
- **Built-in PS5 Racing Presets:**
  - Added ready-to-play `gt7` (Gran Turismo 7), `f1` (F1 23/24/25), and `racing` (The Crew Motorfest / NFS Unbound) presets alongside `gta6`.

## [0.3.3] - 2026-12-31

### Fluidity & Real-Time Polish
- **100 Hz Silky FFB Interpolation (`10 ms` Slot 0 updates) + Soft-Knee `tanh()` Compression:**
  - Doubles motor smoothing cadence (`50 Hz -> 100 Hz`) while keeping read-only GTA VI telemetry at 50 Hz.
  - Replaces hard peak clamping with sim-racing `tanh()` soft clipping so kerbs, potholes, and understeer detail remain felt even at peak safe torque (`safe_mode = 1`).
- **Butter-Smooth Motorcycle & Bicycle Cornering:**
  - Excludes rider body-lean `roll_rate` from pothole detection on 2-wheel classes so rapid S-curve leans never trigger false bump tugs.
- **Zero-Stall Async Stats Logging & Spring Hysteresis (`>= 5%`):**
  - Offloaded periodic `wheelpad.txt` disk writes to `title_thread` to eliminate the remaining `11–19 ms` 10-second UFS stall on the real-time steering thread, and widened hardware spring hysteresis (`3% -> 5%`) to remove subtle acceleration steps.

## [0.3.2] - 2026-12-31

### Hardware Protection (Recommended for 24V 3A PSUs & Repaired G29 Units)
- **Motor & Helical-Gear Safe Mode (`safe_mode = 1` default ON in `ffb.conf`):**
  - Stock G29 PSUs current-limit at `24V 1.75A`; with higher-current `24V 3A` adapters or freshly repaired H-bridges/motors, software ceilings are essential to keep RS-555 motors cool and gears shock-free.
  - Enforces conservative ceilings (`spring <= 48%`, `damper <= 32%` parked / `<= 12%` rolling, `Slot 0 <= 46%`, crash thud `<= 34%`, road cues `<= 14%`), gentler slew rate (`0.045/tick`), and a 45 s RMS **thermal load guard** that trims sustained heavy torque by up to 30% automatically.
  - Tuned conservative defaults: `spring = 42`, `damper = 20`, `gain = 52`, `road = 50`, `safe_mode = 1`.

## [0.3.1] - 2026-12-31

### Performance & Ultra-Low Input Latency
- **Event-Driven Immediate `vpad_send()` + `2 ms` USB Poll Cap + `250 Hz` Cadence:**
  - Flushes fresh G29 USB reports to `/dev/hid` immediately (up to 500 Hz burst) instead of waiting for the next 8 ms timer slot, and caps timer wake sleep to `2 ms`.
  - Reordered main loop so `wheel_read()` -> `vpad_send()` ALWAYS runs BEFORE `gta6_tel_poll()` / FFB synthesis (zero telemetry syscall delay on steering/pedal input).
  - Reduced `/data` filesystem housekeeping polling (`500 ms -> 1000 ms`) to cut UFS stat jitter.
- **Anti-Smoothing Quick-Turn Assist (`steer_speed = 10` cars / `16` bikes & jet skis):**
  - Counteracts GTA VI's built-in DualSense stick steering filter during fast counter-steering and lane changes.

## [0.3.0] - 2026-12-31

### Added & Improved (Full 24-Class GTA VI Vehicle Physics & Progressive Pedal Engine)
- **Individual Tuning for ALL 24 GTA VI Vehicle Classes (`327` models + surgical per-model overrides):**
  - Every single class (`Super`, `Sports`, `Sports Classics`, `Muscle`, `Coupes`, `Sedans`, `Compacts`, `SUVs`, `Pickups`, `Off-Road`, `Vans`, `Motorcycles`, `Bicycles`, `Boats/JetSki`, `Helicopters`, `Planes`, `Emergency`, `Military`, `Trucks`, `Buses`, `Industrial`, `Utility`, `Trailers`, `Trains`) now has its own dedicated physical lock (`80°–400°`), steering curve, parked & rolling damper, caster return curve, SAT weight, understeer sensitivity, suspension road feel, and top-speed-scaled tachometer LED curve.
  - Per-model overrides for edge cases (`Mobility Scooter` -> `80°` Bicycle feel, `Ambulance 2` -> `320°` Van rack).
- **Per-Class Progressive Throttle & Brake Curves (`gas_curve`, `brake_curve`, `pedal_dead`):**
  - Added `3%` resting-foot deadzone so lightly resting on gas/brake never drags or creeps.
  - High-power RWD classes (`Muscle 135`, `Super 128`, `Sports/Motorcycles 122`) get smoother throttle tip-in to prevent unintended wheelspin, while heavy rigs (`Trucks/Buses 90`) get punchy diesel torque off the line.
  - Brake curves compensate for Logitech G29's stiff rubber brake bumper (`Super/Sports/Emergency 84–86` crisp bite, `Trucks/Buses 108–110` gradual air-brakes), hitting true `255/255` at `gas_full = 78` / `brake_full = 80`.
- **Front-End Braking Weight Transfer & Subtle Panic-Braking ABS Cue:**
  - Heavy braking loads front tires (`+15%` SAT feel) and adds an ultra-gentle `4.5%` `15 Hz` ABS lockup pulse only under >70% panic braking above `25 km/h`.

## [0.2.5] - 2026-12-31

### Added & Improved (All 24 GTA VI Classes Audited & Tuned)
- **Realistic Lock-to-Lock Angles & Curves Across All 327 Models (6 Driving Modes):**
  - **Motorcycle / Bicycle (`90°`, `±45°`, `curve=85`):** true handlebar travel — zero arm-crossing or double-turning!
  - **Boat / Jet Ski (`120°`, `±60°`, `curve=90`):** crisp agile jet-ski handlebars & speedboat helm.
  - **Aircraft (`150°`, `±75°`, `curve=95`):** realistic flight yoke range with pitch paddles & rudder buttons.
  - **Sport / Super / Muscle / Coupes / Emergency (`240°`, `±120°`, `curve=95`):** dedicated agile sports-car rack.
  - **Car / SUV / Pickup / Off-Road / Vans (`270°`, `±135°`, `curve=100`):** moved SUVs, Pickups, Off-Road, and Vans out of `360°` Heavy Truck so everyday vehicles feel agile and natural.
  - **Heavy / Truck / Bus / Military / Industrial (`360°`, `±180°`, `curve=105`):** authentic heavy-rig lock.

## [0.2.4] - 2026-12-31

### Added & Improved (Sim-Racing G29 Sweet Spot)
- **Assetto Corsa-style Minimum Force (`7.5%` smooth ramp):** lifts subtle off-center cornering loads cleanly past the G29's helical-gear static friction floor without introducing a dead-center notch.
- **Responsive Medium + Hard Collision Thuds (`-11.5 m/s²` / `15 m/s²` lateral):** fender-benders, traffic bumps, and wall scrapes now deliver a crisp proportional `170 ms` half-sine thump (`14%..52%`), safely capped to protect G29 gears while smooth braking remains untouched.

## [0.2.3] - 2026-12-31

### Added & Improved
- **Real-Car Caster Self-Centering & Smooth Corner Unwind (`spring = 55`, `damper = 24`):**
  - Parked (`0 km/h`): light spring (`~10%`) + heavy static tire-scrub damper (`~35%`) so the wheel doesn't artificially snap back while stationary.
  - Forward rolling (`5–100+ km/h`): progressive `sqrt(speed)` caster return (`45–72%`) + gentle active caster assist in Slot 0 + low rolling damper (`12–16%`) so releasing the wheel after turning out of a corner unwinds briskly and cleanly right back to `0°`, just like a real car.
  - Reverse (`< -1 m/s`): caster relaxes automatically (`~18%`) like real front-wheel geometry.

## [0.2.2] - 2026-12-31

### Added & Improved
- **High-Pass Pothole, Kerb & Road-Surface Feel (`road = 65` in `ffb.conf`):**
  - Isolates genuine road bumps from slow cornering body lean using a high-pass filter on GTA VI's real-time suspension `roll_rate` and `pitch_rate` (calibrated to the live `0.02–0.35 rad/s` telemetry range).
  - Delivers brief, single-pulse `95 ms` directional tugs (capped at `<= 20%`) when hitting potholes, kerbs, or uneven pavement — crisp road feedback tailored for G29 helical gears with zero prolonged rattling.

## [0.2.1] - 2026-12-31

### Added & Improved (Community Physics FFB — inspired by ikt/GTAVManualTransmission)
- **Direct Suspension Road-Surface & Kerb Feel (`roll_rate`, `pitch_rate`):**
  - Reads left/right suspension roll (`d(right.z)/dt`) and pitch (`d(fwd.z)/dt`) directly from GTA VI's 3×3 vehicle orientation matrix (zero position-differentiation aliasing) so kerbs, potholes, uneven pavement, dirt, and Jet Ski waves tug left/right organically.
- **Inverse Speed-Dependent Hydraulic Damper (`calculateDamper` principle):**
  - Heavy static tire scrub when parked (`0 km/h`) dropping smoothly to light, agile damping above `43 km/h` so road detail and SAT are crisp instead of muddy.
- **Understeer SAT Drop-Off & Profiled Response Curve (`GetProfiledFFBValue`):**
  - Lightens steering torque up to 45% when front tires wash out at speed; applies `ikt`'s non-linear curve to overcome G29 gear friction on subtle forces while soft-clipping peaks.
- **Subtle Centering Spring (`spring = 35`, `damper = 28`, `gain = 72`):**
  - Lowers static hardware spring so real physics SAT, understeer, and suspension textures dominate the feel; adds `r2max` telemetry readout and `gas_full = 90` in built-in GTA6 preset.

## [0.2.0] - 2026-12-31

### Fixed & Improved (Silky Realistic FFB Overhaul)
- **Eliminated G29 knocking ("golpeteos") caused by 45 FPS vs 50 Hz position aliasing:**
  - Replaced single-tick finite differences in `gta6_telemetry.c` with a 16-sample sliding-window estimator (100–260 ms velocity baseline, 120–300 ms acceleration baseline) over genuine changed game frames — completely eliminating false `±200 m/s²` crash spikes during smooth driving.
- **Fixed Self-Aligning Torque (SAT) direction:**
  - Corrected lateral torque sign for Logitech G29 (`hid-lg4ff` convention) so turning right produces smooth leftward opposing resistance and natural counter-steer into drifts instead of pulling into the turn.
- **Helical-gear-safe slew-rate limiter & smooth half-sine crash thud:**
  - Added per-tick slew-rate limiting on Slot 0 (`const_force`) plus stronger default hydraulic damper (`32%`) so the G29 helical gears stay silky and quiet, with real collisions felt as a clean 180 ms half-sine thump and bumps/waves as a soft 13 Hz roll.
- **Flicker-free simulated 6-speed tachometer LEDs:**
  - Removed erratic impact LED flashing; added low-pass smoothing + Schmitt-trigger hysteresis across realistic 6-gear shift bands (cars/SUVs/bikes) and continuous drive curve (boats/aircraft).
- **Fixed `foot_yield` HID silence:**
  - Stops calling `vpad_send()` while on foot in GTA VI (after one neutral frame) so DualSense sticks are never overwritten under PS5 Assist Controller.

## [0.1.1] - 2026-12-31

### Added
- **Automatic DualSense Priority On Foot (`foot_yield = 1`):**
  - When playing GTA VI with PS5's **Use Second Controller for Assistance** enabled (DualSense primary + G29 Assist), exiting a vehicle automatically mutes all G29 axes, pedals, buttons, FFB motors (`spring=0%`, `damper=0%`, `constant=OFF`), and LEDs so the DualSense has 100% interference-free control on foot.
  - Entering any vehicle (`Car`, `Heavy`, `Bike`, `Boat/JetSki`, `Aircraft`) wakes the G29 and FFB back up in `< 0.4 s`.
  - Includes a 10-second login grace window on connect or `PS` button press so user profile selection with `X`/D-pad always works.

## [0.1.0] - 2026-12-31

### Added
- **Logitech G29 Native FFB USB Driver (`046d:c260` / `046d:c294` -> `046d:c24f`):**
  - Automatic software mode switch from PS4 mode (`0xc260`) or PS3 compat mode (`0xc294`) to native Logitech Force Feedback mode (`0xc24f`), with clean opt-out via `/data/wheelprobe/ffb_off`.
  - Simultaneous Interrupt IN (`EP 0x81`) and non-blocking queued Interrupt OUT (`EP 0x01`) inside a single FreeBSD `USB_FS_INIT` context (`0` loop stalls, `125 Hz` virtual DualSense output).
  - Exact 1:1 hardware lock-to-lock steering range (`f8 81 lo hi`) with raw angle rescaling back to `900°`-equivalent counts so `wheelpad_map.c` never double-scales.
- **6-DOF Physics Force Feedback Synthesizer (`wheelpad_ffb.c`):**
  - Hardware Autocenter Spring (`fe 0d` + `14`) scaled dynamically with vehicle speed.
  - Hardware Hydraulic Damper (`Slot 1`, `21/2c 0c`) for tire weight and anti-oscillation.
  - Real-time Directional Constant Force (`Slot 0`, `11/1c 00`) for cornering G-force, drift self-aligning torque, collision/crash impact jolts, and vertical bump/kerb/Jet Ski wave ripples — strictly safety-capped at `82%` peak torque with teleport/pause guards.
  - Shift / Speed / Impact-flash 5-LED bar (`f8 12`).
- **100% Read-Only GTA VI Telemetry & Automatic Vehicle Profiles (`gta6_telemetry.c`, `gta6_vehicles.h`):**
  - Zero code injection, zero game memory writes, and no `ps5debug` daemon required — uses `mdbg_copyout()` read-only on `PPSA38500 01.002.001`.
  - Classifies all 327 GTA VI vehicle model hashes across 24 classes into 6 tailored profiles: **On Foot** (`180°`), **Car** (`240°`), **Heavy/SUV** (`360°`), **Motorcycle** (`140°`, paddles = lean/wheelie), **Boat/Jet Ski** (`160°`, amplified wave FFB + trim paddles), and **Aircraft** (`180°`, pitch paddles + rudder buttons).
  - Live manual override from the wheel via **`Plus + Minus`** (`Auto` -> `Car` -> `Heavy` -> `Bike` -> `Water` -> `Air` -> `Auto`) with PS5 on-screen notifications.
- **Vice Machine Integration (`vice-machine/05_fsr4_g29_wheel.txt`):**
  - Dedicated Profile `05` launching the verified FSR4 Lite (`1080p -> 1440p`, `120Hz`, `fg=0`) stack + `wheelpad.elf` + GTA VI in one step.
- **Host Unit Tests (`tests/test_ffb.c`) & One-Command Deploy Tool (`tools/deploy_ps5.py`).**
