/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "wheelpad_ffb.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char DEFAULT_FFB_CONF_TEXT[] =
    "# ps5-g29-ffb configuration (Logitech G29 native mode 0xc24f)\n"
    "# Save this file and changes apply within a second.\n"
    "# Create /data/wheelprobe/ffb_off to stay in PS4 mode (0xc260).\n"
    "\n"
    "# Autocenter spring strength: 0 (off) .. 100 (max)\n"
    "spring = 45\n"
    "\n"
    "# Hydraulic steering damper (tire weight & anti-rattle): 0 .. 100\n"
    "damper = 32\n"
    "\n"
    "# Dynamic 6-DOF Force Feedback gain (self-aligning torque, drift, crashes, waves): 0 .. 100\n"
    "gain = 60\n"
    "\n"
    "# Enable dynamic FFB motor slots (constant-force + damper): 0 = off, 1 = on\n"
    "effects = 1\n"
    "\n"
    "# Automatic GTA VI vehicle detection & 6-DOF read-only telemetry: 0 = off, 1 = on\n"
    "auto_vehicle = 1\n"
    "\n"
    "# Hardware lock-to-lock range in degrees: 0 = auto per vehicle/preset, or 40..900\n"
    "range = 0\n"
    "\n"
    "# RPM / speed shift LEDs: 0 = off, 1 = on\n"
    "leds = 1\n"
    "\n"
    "# Invert directional FFB torque if cornering pulls the wrong way: 0 or 1\n"
    "invert_ffb = 0\n"
    "\n"
    "# Yield control to DualSense & turn off FFB while on foot in GTA VI (use PS5 Assist Controller): 0 or 1\n"
    "foot_yield = 1\n";

static const veh_profile_t VEH_PROFILES[VEH_MODE_COUNT] = {
    /* VEH_MODE_FOOT  */ {"On Foot",        180, 14, 18, 10, 0.00f, 0.00f, 0},
    /* VEH_MODE_CAR   */ {"Car",            240, 26, 60, 28, 1.00f, 0.65f, 0},
    /* VEH_MODE_HEAVY */ {"Heavy / SUV",    360, 34, 68, 40, 1.05f, 0.75f, 0},
    /* VEH_MODE_BIKE  */ {"Motorcycle",     140, 20, 46, 20, 0.80f, 0.75f, 1},
    /* VEH_MODE_WATER */ {"Boat / JetSki",  160, 22, 48, 30, 0.95f, 1.35f, 1},
    /* VEH_MODE_AIR   */ {"Aircraft",       180, 36, 46, 28, 0.70f, 0.55f, 2},
};

static int clamp_i(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float clamp_f(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

const veh_profile_t *veh_profile_get(veh_mode_t mode)
{
    if ((unsigned)mode >= VEH_MODE_COUNT)
        mode = VEH_MODE_CAR;
    return &VEH_PROFILES[mode];
}

void ffb_conf_parse(const char *text, ffb_conf_t *out)
{
    *out = FFB_CONF_DEFAULT;
    if (!text)
        return;
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[160];
        if (len >= sizeof(line))
            len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        char *s = line;
        while (*s == ' ' || *s == '\t')
            s++;
        if (*s && *s != '#') {
            char key[32];
            int val = 0;
            if (sscanf(s, "%31[^= \t] = %d", key, &val) == 2) {
                if (!strcmp(key, "spring"))
                    out->spring = clamp_i(val, 0, 100);
                else if (!strcmp(key, "damper"))
                    out->damper = clamp_i(val, 0, 100);
                else if (!strcmp(key, "gain"))
                    out->gain = clamp_i(val, 0, 100);
                else if (!strcmp(key, "effects"))
                    out->effects = val ? 1 : 0;
                else if (!strcmp(key, "auto_vehicle"))
                    out->auto_vehicle = val ? 1 : 0;
                else if (!strcmp(key, "range"))
                    out->range = val <= 0 ? 0 : clamp_i(val, 40, 900);
                else if (!strcmp(key, "leds"))
                    out->leds = val ? 1 : 0;
                else if (!strcmp(key, "invert_ffb"))
                    out->invert_ffb = val ? 1 : 0;
                else if (!strcmp(key, "foot_yield"))
                    out->foot_yield = val ? 1 : 0;
            }
        }
        p = nl ? nl + 1 : p + len;
    }
}

void veh_apply_preset_overrides(const wheel_preset *base, veh_mode_t mode, int use_vehicle_range, wheel_preset *out)
{
    *out = *base;
    const veh_profile_t *vp = veh_profile_get(mode);
    if (use_vehicle_range)
        out->steer_range = vp->range_deg;
    if (vp->pad_override == 1) {
        out->map[SRC_LEFT_PADDLE] = OUT_LS_UP;
        out->map[SRC_RIGHT_PADDLE] = OUT_LS_DOWN;
        out->map[SRC_L2_BUTTON] = PAD_L1;
        out->map[SRC_R2_BUTTON] = PAD_R1;
    } else if (vp->pad_override == 2) {
        out->map[SRC_LEFT_PADDLE] = OUT_LS_UP;
        out->map[SRC_RIGHT_PADDLE] = OUT_LS_DOWN;
        out->map[SRC_L2_BUTTON] = PAD_L1;
        out->map[SRC_R2_BUTTON] = PAD_R1;
    }
}

void ffb_synth_reset(ffb_synth_t *s)
{
    memset(s, 0, sizeof(*s));
}

/* Realistic simulated 6-speed tachometer level (0..1) from vehicle speed (m/s) + throttle. */
static float synth_rpm_level(veh_mode_t mode, float abs_spd, float gas_t)
{
    if (mode == VEH_MODE_WATER || mode == VEH_MODE_AIR) {
        /* Boats / Jet Skis / Aircraft have single-drive continuous RPM */
        const float spd_n = clamp_f(abs_spd / 32.0f, 0.0f, 1.0f);
        return clamp_f(0.55f * spd_n + 0.45f * gas_t, 0.0f, 1.0f);
    }
    /* Cars, Heavy/SUV, Bikes: realistic progressive shift bands (km/h) */
    static const float gear_top[6] = {10.5f, 18.0f, 26.0f, 35.0f, 45.0f, 62.0f};
    static const float gear_lo[6]  = {0.0f,   7.5f, 14.0f, 21.0f, 29.0f, 38.0f};
    int g = 0;
    while (g < 5 && abs_spd > gear_top[g])
        g++;
    float band = (abs_spd - gear_lo[g]) / (gear_top[g] - gear_lo[g]);
    band = clamp_f(band, 0.0f, 1.0f);
    /* Blend softly with throttle when standing still or shifting */
    if (abs_spd < 2.0f)
        return gas_t * 0.65f;
    return clamp_f(0.75f * band + 0.25f * gas_t, 0.0f, 1.0f);
}

void ffb_synth_step(ffb_synth_t *s, const ffb_conf_t *conf, veh_mode_t mode, int preset_range,
                    const gta6_sample_t *tel, uint16_t gas_u16, uint16_t steer_u16, float dt_s,
                    ffb_output_t *out)
{
    const veh_profile_t *vp = veh_profile_get(mode);
    if (dt_s <= 0.0f || dt_s > 0.25f)
        dt_s = 0.020f;

    /* 1. Hardware lock-to-lock range */
    int want_range = conf->range > 0 ? conf->range : preset_range;
    out->range_deg = clamp_i(want_range, 40, 900);

    /* 2. On-foot DualSense yield: silence motors & LEDs completely while walking */
    if (conf->foot_yield && mode == VEH_MODE_FOOT && tel && tel->valid && !tel->in_vehicle) {
        ffb_synth_reset(s);
        out->spring_pct = 0;
        out->damper_pct = 0;
        out->const_force = 0x80u;
        out->const_active = 0;
        out->led_mask = 0;
        return;
    }

    /* 3. Speed ratio 0..1 (0 -> 36 m/s ~= 130 km/h) */
    const int have_tel = tel && tel->valid && tel->in_vehicle && mode != VEH_MODE_FOOT;
    const float abs_spd = have_tel ? fabsf(tel->speed_mps) : 0.0f;
    const float spd_t = clamp_f(abs_spd / 36.0f, 0.0f, 1.0f);
    const float gas_t = (float)gas_u16 / 65535.0f;

    /* 4. Speed-sensitive autocenter spring (smooth, zero-rattle primary steering weight) */
    if (conf->spring == 0) {
        out->spring_pct = 0;
    } else if (have_tel) {
        const float base_sp = (float)vp->spring_lo + ((float)(vp->spring_hi - vp->spring_lo)) * spd_t;
        out->spring_pct = clamp_i((int)lroundf(base_sp * ((float)conf->spring / 45.0f)), 5, 100);
    } else if (mode == VEH_MODE_FOOT && tel && tel->valid) {
        out->spring_pct = clamp_i((int)lroundf((float)vp->spring_lo * ((float)conf->spring / 45.0f)), 5, 40);
    } else {
        const float mid = 0.5f * (float)(vp->spring_lo + vp->spring_hi);
        out->spring_pct = clamp_i((int)lroundf(mid * ((float)conf->spring / 45.0f)), 5, 100);
    }

    /* 5. Hydraulic damper (progressive rubber-on-road resistance, eliminates helical gear chatter) */
    if (!conf->effects || conf->damper == 0) {
        out->damper_pct = 0;
    } else {
        const float d_base = (float)vp->damper_pct * (0.80f + 0.45f * spd_t);
        out->damper_pct = clamp_i((int)lroundf(d_base * ((float)conf->damper / 25.0f)), 0, 100);
    }

    /* 6. Dynamic 6-DOF constant-force torque (helical-gear-safe & slew-rate-limited) */
    if (s->impact_cd > 0.0f)
        s->impact_cd = fmaxf(0.0f, s->impact_cd - dt_s);

    if (!conf->effects || conf->gain == 0 || !have_tel || abs_spd < 1.2f) {
        /* Smoothly decay force to neutral 0x80 when stopped so gears never snap */
        s->filt_lat *= 0.78f;
        s->bump_amp *= 0.70f;
        s->impact_amp *= 0.65f;
        s->slew_force *= 0.75f;
        if (fabsf(s->slew_force) < 0.015f) {
            s->slew_force = 0.0f;
            out->const_force = 0x80u;
            out->const_active = 0;
        } else {
            out->const_force = (uint8_t)clamp_i(128 + (int)lroundf(s->slew_force * 127.0f), 0, 255);
            out->const_active = 1;
        }
    } else {
        const float gain = ((float)conf->gain / 100.0f) * vp->torque_mul;

        /* 6a. Self-Aligning Torque (SAT):
         * In GTA VI right-handed coords, turning RIGHT produces a_lat > 0 (+right).
         * In Logitech G29 (hid-lg4ff), force > 0x80 pushes RIGHT and < 0x80 pushes LEFT.
         * Therefore NEGATIVE sign resists the turn naturally and counter-steers into a drift! */
        const float g_term = clamp_f(tel->a_lat / 13.0f, -0.55f, 0.55f);
        const float slip_term = clamp_f(tel->lat_vel / 9.5f, -0.45f, 0.45f);
        const float target_lat = clamp_f(-(0.68f * g_term + 0.32f * slip_term) * (0.25f + 0.75f * spd_t),
                                         -0.50f, 0.50f);
        s->filt_lat += (target_lat - s->filt_lat) * 0.22f;

        /* 6b. Real crash / collision thud (requires sustained >18 m/s^2 decel over 140ms window + 0.45s cooldown) */
        if (s->impact_cd <= 0.0f && (tel->a_fwd < -18.0f || fabsf(tel->a_lat) > 22.0f)) {
            float mag = 0.0f;
            if (tel->a_fwd < -18.0f)
                mag = clamp_f((-tel->a_fwd - 18.0f) / 30.0f, 0.16f, 0.48f);
            if (fabsf(tel->a_lat) > 22.0f) {
                float lm = clamp_f((fabsf(tel->a_lat) - 22.0f) / 26.0f, 0.16f, 0.45f);
                if (lm > mag) mag = lm;
            }
            float dir = (fabsf(tel->a_lat) > 2.0f) ? (tel->a_lat > 0.0f ? -1.0f : 1.0f)
                                                   : (steer_u16 >= 32768u ? -1.0f : 1.0f);
            s->impact_amp = dir * mag;
            s->impact_t = 0.0f;
            s->impact_cd = 0.45f;
        }
        float impact_now = 0.0f;
        if (fabsf(s->impact_amp) > 0.01f) {
            /* Smooth 180ms half-sine thump (zero sharp gear knock!) */
            s->impact_t += dt_s;
            if (s->impact_t < 0.18f) {
                impact_now = s->impact_amp * sinf((s->impact_t / 0.18f) * 3.14159265f);
            } else {
                s->impact_amp = 0.0f;
            }
        }

        /* 6c. Gentle suspension / kerb / Jet Ski wave roll (soft 13 Hz wave, capped <= 16% so gears stay silky) */
        const float v_jolt = fabsf(tel->a_up);
        if (v_jolt > 6.0f) {
            const float bmag = clamp_f(((v_jolt - 6.0f) / 22.0f) * 0.16f * vp->wave_mul, 0.03f, 0.18f);
            if (bmag > s->bump_amp)
                s->bump_amp = bmag;
        }
        s->bump_amp *= expf(-dt_s / 0.15f);
        if (s->bump_amp < 0.008f)
            s->bump_amp = 0.0f;
        s->bump_phase += dt_s * 82.0f; /* ~13 Hz smooth suspension/wave roll */
        if (s->bump_phase > 628.3185f)
            s->bump_phase -= 628.3185f;
        const float ripple = s->bump_amp * sinf(s->bump_phase);

        float raw_total = (s->filt_lat + impact_now + ripple) * gain;
        if (conf->invert_ffb)
            raw_total = -raw_total;
        raw_total = clamp_f(raw_total, -0.68f, 0.68f);

        /* 6d. Slew-rate limiter: prevents sudden steps that make G29 helical gears knock!
         * Faster slew allowed only during a real impact thump; silky 0.05/tick during normal driving. */
        const float max_step = (fabsf(impact_now) > 0.05f) ? 0.16f : 0.055f;
        const float delta = raw_total - s->slew_force;
        if (delta > max_step)
            s->slew_force += max_step;
        else if (delta < -max_step)
            s->slew_force -= max_step;
        else
            s->slew_force = raw_total;

        int fval = 128 + (int)lroundf(s->slew_force * 127.0f);
        out->const_force = (uint8_t)clamp_i(fval, 0, 255);
        out->const_active = 1;
    }

    /* 7. Flicker-free RPM / Shift LEDs (smoothed + hysteresis, zero random flashing) */
    if (!conf->leds) {
        s->led_lit = 0;
        out->led_mask = 0;
    } else {
        const float target_rpm = have_tel ? synth_rpm_level(mode, abs_spd, gas_t) : gas_t;
        s->filt_rpm += (target_rpm - s->filt_rpm) * 0.18f;
        /* Schmitt-trigger hysteresis (±0.04) around each of the 5 LED thresholds */
        static const float thresh[5] = {0.16f, 0.34f, 0.52f, 0.70f, 0.86f};
        while (s->led_lit < 5 && s->filt_rpm > thresh[s->led_lit] + 0.04f)
            s->led_lit++;
        while (s->led_lit > 0 && s->filt_rpm < thresh[s->led_lit - 1] - 0.04f)
            s->led_lit--;
        out->led_mask = (uint8_t)(s->led_lit > 0 ? ((1u << s->led_lit) - 1u) : 0u);
    }
}

/* ---------------------------------------------------------------- G29 native 7-byte encoders */

void g29_encode_range(uint8_t cmd[7], int deg)
{
    deg = clamp_i(deg, 40, 900);
    cmd[0] = 0xf8;
    cmd[1] = 0x81;
    cmd[2] = (uint8_t)(deg & 0xff);
    cmd[3] = (uint8_t)((deg >> 8) & 0xff);
    cmd[4] = 0;
    cmd[5] = 0;
    cmd[6] = 0;
}

void g29_encode_autocenter(uint8_t set_cmd[7], uint8_t on_cmd[7], int pct)
{
    pct = clamp_i(pct, 1, 100);
    const uint32_t mag = (uint32_t)(pct * 65535 / 100);
    uint32_t expand_a, expand_b;
    if (mag <= 0xaaaaU) {
        expand_a = 0x0cU * mag;
        expand_b = 0x80U * mag;
    } else {
        expand_a = (0x0cU * 0xaaaaU) + 0x06U * (mag - 0xaaaaU);
        expand_b = (0x80U * 0xaaaaU) + 0xffU * (mag - 0xaaaaU);
    }
    expand_a >>= 1;
    const uint8_t k = (uint8_t)(expand_a / 0xaaaaU);
    const uint8_t clip = (uint8_t)(expand_b / 0xaaaaU);
    set_cmd[0] = 0xfe;
    set_cmd[1] = 0x0d;
    set_cmd[2] = k;
    set_cmd[3] = k;
    set_cmd[4] = clip;
    set_cmd[5] = 0;
    set_cmd[6] = 0;
    memset(on_cmd, 0, 7);
    on_cmd[0] = 0x14;
}

void g29_encode_autocenter_off(uint8_t cmd[7])
{
    memset(cmd, 0, 7);
    cmd[0] = 0xf5;
}

void g29_encode_constant(uint8_t cmd[7], uint8_t force, int running)
{
    cmd[0] = running ? 0x1cu : 0x11u;
    cmd[1] = 0x00;
    cmd[2] = force;
    cmd[3] = 0;
    cmd[4] = 0;
    cmd[5] = 0;
    cmd[6] = 0;
}

void g29_encode_constant_stop(uint8_t cmd[7])
{
    memset(cmd, 0, 7);
    cmd[0] = 0x13;
}

void g29_encode_damper(uint8_t cmd[7], int pct, int running)
{
    pct = clamp_i(pct, 1, 100);
    const uint8_t k = (uint8_t)clamp_i((pct * 15 + 50) / 100, 1, 15);
    const uint8_t clip = (uint8_t)clamp_i((pct * 220 + 50) / 100, 16, 220);
    cmd[0] = running ? 0x2cu : 0x21u;
    cmd[1] = 0x0c;
    cmd[2] = k;
    cmd[3] = 0;
    cmd[4] = k;
    cmd[5] = 0;
    cmd[6] = clip;
}

void g29_encode_damper_stop(uint8_t cmd[7])
{
    memset(cmd, 0, 7);
    cmd[0] = 0x23;
}

void g29_encode_leds(uint8_t cmd[7], uint8_t mask)
{
    cmd[0] = 0xf8;
    cmd[1] = 0x12;
    cmd[2] = mask & 0x1fu;
    cmd[3] = 0;
    cmd[4] = 0;
    cmd[5] = 0;
    cmd[6] = 0x01;
}
