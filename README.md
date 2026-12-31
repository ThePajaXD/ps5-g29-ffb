# ps5-g29-ffb

**Native Logitech G29 Force Feedback, 6-DOF Read-Only Physics Telemetry, and Automatic Per-Vehicle Profiles for PlayStation 5.**

Built on top of [Shadow1363/WheelSupport](https://github.com/Shadow1363/WheelSupport) (`WheelPad 3.0.1`), `ps5-g29-ffb` switches a Logitech G29 from PS4 mode (`046d:c260`) into Logitech's native Force Feedback mode (`046d:c24f`), drives real G29 motor effects over USB Interrupt OUT (`EP 0x01`), and adds **100% read-only** 6-DOF vehicle telemetry & automatic per-vehicle switching for **GTA VI (`PPSA38500 01.002.001`)** — with **zero code injection, zero game memory writes, and zero `ps5debug` dependency**.

---

## Key Features

- **Native G29 Force Feedback on PS5 (Universal):**
  - Automatically switches Logitech G29 from PS4 (`0xc260`) or PS3 compat (`0xc294`) to native FFB mode (`0xc24f`).
  - Dual-endpoint FreeBSD USB (`EP 0x81` IN + queued non-blocking `EP 0x01` OUT) keeping `125 Hz` virtual DualSense latency at `~0.1 ms` with `0` send errors.
  - Real hardware lock-to-lock end-stops (`40°–900°`), autocenter spring, hydraulic damper (`Slot 1`), directional constant-force motor (`Slot 0`), and 5-LED RPM/speed shift bar.
- **Automatic Per-Vehicle Modes & 6-DOF Telemetry (GTA VI `PPSA38500 01.002.001`):**
  - Purely read-only (`mdbg_copyout`) via the game's ped-to-vehicle ECS lookup and `327`-model vehicle class table.
  - Automatically adapts physical steering lock, FFB weight, wave/bump response, and paddle bindings whenever you change vehicles:

| Mode | GTA VI Classes | Physical Lock | Steering Curve | Special Controls |
|---|---|---:|---:|---|
| **On Foot** | Walking / Swimming | `180°` | `100%` | `foot_yield=1` -> DualSense 100% |
| **Sport / Super** | Super, Sports, Classics, Muscle, Coupes, Emergency | `240°` (`±120°`) | `95%` | Paddles = `L1 / R1` |
| **Car / SUV** | Sedans, Compacts, SUVs, Pickups, Off-Road, Vans | `270°` (`±135°`) | `100%` | Paddles = `L1 / R1` |
| **Heavy / Truck** | Trucks, Buses, Military, Industrial, Utility, Trailers, Trains | `360°` (`±180°`) | `105%` | Paddles = `L1 / R1` |
| **Motorcycle** | Motorcycles, Bicycles | `90°` (`±45°`) | `85%` | Paddles = Lean / Wheelie (`LS Up/Down`), Wheel `L2/R2` = `L1/R1` |
| **Boat / Jet Ski** | Boats (incl. Jet Skis) | `120°` (`±60°`) | `90%` | Amplified wave FFB + Paddles = Trim (`LS Up/Down`) |
| **Aircraft** | Helicopters, Planes | `150°` (`±75°`) | `95%` | Paddles = Pitch (`LS Up/Down`), Wheel `L2/R2` = Rudder (`L1/R1`) |

- **On-the-Fly Manual Override (Works in Any PS5 Game):**
  - Press **`Plus + Minus`** together on the G29 to cycle `Auto (GTA VI)` -> `Car` -> `Heavy/SUV` -> `Motorcycle` -> `Boat/JetSki` -> `Aircraft` -> `Auto` with an on-screen PS5 notification.
- **Automatic DualSense Priority On Foot (`foot_yield = 1`):**
  - Enable PS5's built-in **Settings -> Accessibility -> Controllers -> Use Second Controller for Assistance** once (DualSense primary + G29 as Assist Controller).
  - While on foot in GTA VI, the G29 sends pure neutral (`PAD_NEUTRAL`) and shuts off all FFB motors & LEDs so your DualSense never fights the wheel or pedals; the instant you enter any vehicle, the G29 & 6-DOF FFB take over automatically.
- **Vice Machine Integration:**
  - Includes `vice-machine/05_fsr4_g29_wheel.txt` to boot ViceFX FSR4 Lite + `wheelpad.elf` + GTA VI in one click from Vice Machine.

---

## Live Configuration (`/data/wheelprobe/ffb.conf`)

Created automatically on first run. Edit over FTP and save — changes apply within 1 second:

```ini
spring = 55       # Real-car caster self-centering strength (light parked -> brisk rolling): 0..100
damper = 24       # Inverse hydraulic damper (heavy tire scrub parked -> light at speed): 0..100
gain = 72         # Dynamic 6-DOF FFB gain (SAT, understeer, Minimum Force, crashes): 0..100
road = 65         # High-pass suspension pothole, kerb & road-surface cues: 0..100
effects = 1       # 1 = enable dynamic motor slots (constant-force + damper), 0 = spring+range only
auto_vehicle = 1  # 1 = GTA VI read-only auto vehicle detection & 6-DOF telemetry
range = 0         # 0 = auto per vehicle/preset, or 40..900 manual lock-to-lock degrees
leds = 1          # 1 = flicker-free 6-speed tachometer shift LEDs
invert_ffb = 0    # 1 = invert directional FFB torque if cornering pulls the opposite way
foot_yield = 1    # 1 = yield to DualSense & mute FFB while on foot in GTA VI
```

- **Disable FFB mode (rollback to stock PS4 mode `0xc260`):** create an empty file `/data/wheelprobe/ffb_off`.
- **Stop daemon cleanly (releases motors & hands wheel back):** create `/data/wheelprobe/stop`.
- **Live log & diagnostics:** `/data/wheelprobe/wheelpad.txt`.

---

## Building from Source

Requires [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk) and LLVM 18+:

```bash
# 1. Run host unit tests (327-vehicle table, config parser, 6-DOF FFB synth, G29 encoders)
clang -Wall -Wextra -Werror -O2 -Ipayload -o tests/test_ffb \
  tests/test_ffb.c payload/wheelpad_ffb.c payload/wheelpad_map.c -lm && ./tests/test_ffb

# 2. Build PS5 payload
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
make -C payload STRIP=llvm-strip

# 3. Deploy to PS5 (Payload Manager + WheelPad app + Vice Machine Profile 05) and launch live
python3 tools/deploy_ps5.py --ip <PS5_IP> --launch
```

---

## Credits & License

Licensed under **GPL-3.0-or-later** (see [LICENSE](LICENSE)).

- [Shadow1363/WheelSupport](https://github.com/Shadow1363/WheelSupport) — WheelPad virtual DualSense & preset architecture (GPL-3.0).
- [berarma/new-lg4ff](https://github.com/berarma/new-lg4ff) — Logitech G29 native mode switch & Force Feedback command protocol.
- [bizkut/OpenLeonidaLoader](https://github.com/bizkut/OpenLeonidaLoader) — Open-source GTA VI `PPSA38500 01.002.001` entity/vehicle tables.
- [FGG-XSense](https://github.com/FGG-XSense) / AnyController — PS5 `/dev/hid` virtual DualSense interface.
