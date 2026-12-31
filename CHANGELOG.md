# Changelog

All notable changes to **ps5-g29-ffb** will be documented in this file.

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
