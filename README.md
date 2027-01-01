# ps5-g29-ffb

> **Official Driving & Force Feedback Module of [Vice Machine](https://github.com/ThePajaXD/vice-machine)** — the main standalone PS5 launcher & profile kit for GTA VI (`VMCH00001`).
> Integrated out of the box as **Vice Machine Profile `05` (`Conducción / G29 FFB`)** with automatic zero-PC download.

**Native Logitech G29 Force Feedback (100 Hz), 6-DOF Read-Only Physics Telemetry, Live Web Cockpit (`:26452`), and Automatic 24-Class Vehicle Profiles for PlayStation 5.**

### Vice Machine Ecosystem

| Project | Role |
| --- | --- |
| **[ThePajaXD/vice-machine](https://github.com/ThePajaXD/vice-machine)** | **Main Project (Hub)** — Standalone PS5 WebKit launcher (`VMCH00001`), FSR4 Lite + VRR + Driving Profile `05` (`05_fsr4_g29_wheel.txt`) |
| **[ThePajaXD/ps5-g29-ffb](https://github.com/ThePajaXD/ps5-g29-ffb)** *(this repo)* | **Driving & Force Feedback Module** — Logitech G29 native FFB, 24-class GTA VI telemetry, Clutch Handbrake (`R1`), live Web Cockpit (`:26452`) |
| **[ThePajaXD/ps5-freesync-vrr-unlock](https://github.com/ThePajaXD/ps5-freesync-vrr-unlock)** | **VRR / FreeSync LFC Module** — HDMI 2.0(b) FreeSync unlock (`vrr-on.elf`) used by Vice Machine profiles |

Built on top of [Shadow1363/WheelSupport](https://github.com/Shadow1363/WheelSupport) (`WheelPad 3.0.1`), `ps5-g29-ffb` switches a Logitech G29 from PS4 mode (`046d:c260`) into Logitech's native Force Feedback mode (`046d:c24f`), drives real G29 motor effects over USB Interrupt OUT (`EP 0x01`), and adds **100% read-only** 6-DOF vehicle telemetry & automatic per-vehicle switching for **GTA VI (`PPSA38500 01.002.001`)** — with **zero code injection, zero game memory writes, and zero `ps5debug` dependency**.

---

## Key Features

- **Native G29 Force Feedback on PS5 (Universal, `v0.4.2`):**
  - Automatically switches Logitech G29 from PS4 (`0xc260`) or PS3 compat (`0xc294`) to native FFB mode (`0xc24f`).
  - Dual-endpoint FreeBSD USB (`EP 0x81` IN + queued non-blocking `EP 0x01` OUT) with **250 Hz event-driven input** (`0.0 ms` avg / `1.0 ms` max wheel-to-pad lag, `0` send errors) and **100 Hz silky FFB interpolation** with sim-racing `tanh()` soft-knee compression.
  - **Hardware & Motor Protection (`safe_mode = 1`):** strict torque/spring/damper caps and a 45 s RMS thermal guard designed for 24V 3A PSUs and repaired G29 gearboxes.
  - **Live Web Cockpit (`http://<PS5-IP>:26452`):** mobile & desktop dark dashboard showing live speed, G-forces, pedals, RPM LEDs, motor thermal load %, 4 one-tap safe presets, and instant auto-saved FFB sliders/toggles.
  - **Clutch-as-Handbrake (`clutch_handbrake = 1`):** pressing the left clutch pedal (`>=30%`) triggers handbrake (`R1`) for effortless drifting in cars, bikes, and boats.
  - **Multi-Game Presets:** built-in `gta6`, `gt7`, `f1`, `racing` (The Crew Motorfest / NFS Unbound), and `mariokart` presets.
- **Full 24-Class Automatic Vehicle Physics & Pedal Tuning (GTA VI `PPSA38500 01.002.001`):**
  - Purely read-only (`mdbg_copyout`) via the game's ped-to-vehicle ECS lookup and `327`-model table.
  - Individually tunes lock-to-lock angle, steering linearity, throttle & brake progression (`gas_curve`, `brake_curve`, `3%` resting deadzone), caster return, parked vs. rolling hydraulic damper, SAT weight, understeer drop-off, suspension road feel, and top-speed-scaled tachometer LEDs for all 24 classes:

| GTA VI Class | Lock (`°`) | Gas / Brake Curve | Damper (Park -> Roll) | Personality & Controls |
|---|---:|---:|---:|---|
| **Super** | `220°` | `128 / 84` | `32% -> 12%` | Track-stiff suspension, sharp ceramic brake bite, fine throttle |
| **Sports / Emergency** | `240°` | `122 / 86` | `30% -> 12%` | Crisp pursuit/sport rack, lively SAT & understeer |
| **Muscle / Coupes** | `250°` | `135 / 92` | `36% -> 14%` | Heavy V8 front weight, progressive RWD throttle to tame wheelspin |
| **Sports Classics / Sedans** | `270°` | `105–125 / 92` | `26–36% -> 12–15%` | Plush comfort vs vintage mechanical rack |
| **Compacts** | `220°` | `100 / 88` | `20% -> 10%` | Feather-light agile city car |
| **SUVs / Pickups / Off-Road** | `260°–300°` | `104–112 / 94–98` | `32–36% -> 15–16%` | Amplified off-road rut/rock suspension detail |
| **Vans / Utility / Military** | `300°–340°` | `92–96 / 100–104` | `36–46% -> 17–22%` | Low-end torque & heavier steering rack |
| **Trucks / Buses / Industrial** | `360°–400°` | `88–90 / 105–110` | `48% -> 22–24%` | Heavy rig scrub, gradual air-brakes |
| **Motorcycles / Bicycles** | `90° / 80°` | `122 / 88` (`85` bike) | `12–20% -> 8–10%` | Real `±45°` handlebars (zero double-turn) + Paddles = Lean/Wheelie |
| **Boats / Jet Skis** | `115°` | `95 / 95` | `24% -> 14%` | Direct jet thrust + amplified wave chop + Paddles = Trim |
| **Helicopters / Planes** | `140° / 160°` | `95 / 92–95` | `22–24% -> 16–18%` | Centered cyclic/yoke + Paddles = Pitch, Wheel `L2/R2` = Rudder |

- **On-the-Fly Manual Override (Works in Any PS5 Game):**
  - Press **`Plus + Minus`** together on the G29 to cycle `Auto (GTA VI)` -> `Car` -> `Heavy/SUV` -> `Motorcycle` -> `Boat/JetSki` -> `Aircraft` -> `Auto` with an on-screen PS5 notification.
- **Automatic DualSense Priority On Foot (`foot_yield = 1`):**
  - Enable PS5's built-in **Settings -> Accessibility -> Controllers -> Use Second Controller for Assistance** once (DualSense primary + G29 as Assist Controller).
  - While on foot in GTA VI, the G29 sends pure neutral (`PAD_NEUTRAL`) and shuts off all FFB motors & LEDs so your DualSense never fights the wheel or pedals; the instant you enter any vehicle, the G29 & 6-DOF FFB take over automatically.
- **Vice Machine Integration (Main Project):**
  - Included natively in **[ThePajaXD/vice-machine](https://github.com/ThePajaXD/vice-machine)** (`v0.5.7+`) as **Profile `05` (`Conducción / G29 FFB`)** (`profiles/05_fsr4_g29_wheel.txt`), automatically launching FSR4 Lite + VRR + `wheelpad.elf` + GTA VI in one click.

---

## Live Configuration (`/data/wheelprobe/ffb.conf` or `http://<PS5-IP>:26452`)

Created automatically on first run. Adjust live from the **Web Cockpit (`:26452`)** or edit over FTP — changes apply immediately:

```ini
spring = 42           # Real-car caster self-centering strength (light parked -> brisk rolling): 0..100
damper = 20           # Inverse hydraulic damper (heavy tire scrub parked -> light at speed): 0..100
gain = 52             # Dynamic 6-DOF FFB gain (SAT, understeer, Minimum Force, crashes): 0..100
road = 50             # High-pass suspension pothole, kerb & road-surface cues: 0..100
safe_mode = 1         # 1 = motor/gear protection caps + 45s RMS thermal guard (recommended for 24V 3A / repaired G29)
effects = 1           # 1 = enable dynamic motor slots (constant-force + damper), 0 = spring+range only
auto_vehicle = 1      # 1 = GTA VI read-only auto vehicle detection & 6-DOF telemetry
range = 0             # 0 = auto per vehicle/preset, or 40..900 manual lock-to-lock degrees
leds = 1              # 1 = flicker-free 6-speed tachometer shift LEDs
invert_ffb = 0        # 1 = invert directional FFB torque if cornering pulls the opposite way
foot_yield = 1        # 1 = yield to DualSense & mute FFB while on foot in GTA VI
clutch_handbrake = 1  # 1 = map G29 clutch pedal (>=30%) to handbrake (R1) in ground/water vehicles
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
