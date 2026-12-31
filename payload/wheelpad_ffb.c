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
    "# Hydraulic steering damper (weight & anti-oscillation): 0 .. 100\n"
    "damper = 25\n"
    "\n"
    "# Dynamic 6-DOF Force Feedback gain (cornering, drift, crashes, waves): 0 .. 100\n"
    "gain = 65\n"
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
    /* VEH_MODE_CAR   */ {"Car",            240, 26, 62, 24, 1.00f, 0.70f, 0},
    /* VEH_MODE_HEAVY */ {"Heavy / SUV",    360, 36, 74, 38, 1.10f, 0.85f, 0},
    /* VEH_MODE_BIKE  */ {"Motorcycle",     140, 20, 48, 16, 0.85f, 0.85f, 1},
    /* VEH_MODE_WATER */ {"Boat / JetSki",  160, 22, 50, 26, 1.10f, 1.45f, 1},
    /* VEH_MODE_AIR   */ {"Aircraft",       180, 36, 46, 26, 0.75f, 0.60f, 2},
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
        /* Bike / Jet Ski: paddles lean forward / pull back (wheelie / wave trim),
         * wheel L2/R2 buttons keep aim/handbrake (L1/R1) accessible. */
        out->map[SRC_LEFT_PADDLE] = OUT_LS_UP;
        out->map[SRC_RIGHT_PADDLE] = OUT_LS_DOWN;
        out->map[SRC_L2_BUTTON] = PAD_L1;
        out->map[SRC_R2_BUTTON] = PAD_R1;
    } else if (vp->pad_override == 2) {
        /* Aircraft: paddles control pitch (nose down / nose up),
         * wheel L2/R2 buttons control yaw rudder (L1/R1). */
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

void ffb_synth_step(ffb_synth_t *s, const ffb_conf_t *conf, veh_mode_t mode, int preset_range,
                    const gta6_sample_t *tel, uint16_t gas_u16, uint16_t steer_u16, float dt_s,
                    ffb_output_t *out)
{
    const veh_profile_t *vp = veh_profile_get(mode);
    if (dt_s <= 0.0f || dt_s > 0.25f)
        dt_s = 0.016f;

    /* 1. Hardware lock-to-lock range */
    int want_range = conf->range > 0 ? conf->range : preset_range;
    out->range_deg = clamp_i(want_range, 40, 900);

    /* 2. On-foot DualSense yield: completely silence motors & LEDs while walking */
    if (conf->foot_yield && mode == VEH_MODE_FOOT && tel && tel->valid && !tel->in_vehicle) {
        s->impact_amp = 0.0f;
        s->bump_amp = 0.0f;
        s->filt_lat = 0.0f;
        s->flash_ticks = 0;
        out->spring_pct = 0;
        out->damper_pct = 0;
        out->const_force = 0x80u;
        out->const_active = 0;
        out->led_mask = 0;
        return;
    }

    /* 3. Speed ratio 0..1 (0 -> 35 m/s ~= 126 km/h) */
    const int have_tel = tel && tel->valid && tel->in_vehicle && mode != VEH_MODE_FOOT;
    const float abs_spd = have_tel ? fabsf(tel->speed_mps) : 0.0f;
    const float spd_t = clamp_f(abs_spd / 35.0f, 0.0f, 1.0f);

    /* 3. Speed-sensitive autocenter spring (scaled by user's conf->spring, 45% = 1.0x reference) */
    if (conf->spring == 0) {
        out->spring_pct = 0;
    } else if (have_tel) {
        const float base_sp = (float)vp->spring_lo + ((float)(vp->spring_hi - vp->spring_lo)) * spd_t;
        out->spring_pct = clamp_i((int)lroundf(base_sp * ((float)conf->spring / 45.0f)), 5, 100);
    } else if (mode == VEH_MODE_FOOT && tel && tel->valid) {
        out->spring_pct = clamp_i((int)lroundf((float)vp->spring_lo * ((float)conf->spring / 45.0f)), 5, 40);
    } else {
        /* Non-GTA6 or manual mode: gently scale spring by vehicle profile ratio */
        const float mid = 0.5f * (float)(vp->spring_lo + vp->spring_hi);
        out->spring_pct = clamp_i((int)lroundf(mid * ((float)conf->spring / 45.0f)), 5, 100);
    }

    /* 4. Hydraulic damper (heavier at speed & on heavy vehicles, prevents oscillation) */
    if (!conf->effects || conf->damper == 0) {
        out->damper_pct = 0;
    } else {
        const float d_base = (float)vp->damper_pct * (0.75f + 0.50f * spd_t);
        out->damper_pct = clamp_i((int)lroundf(d_base * ((float)conf->damper / 25.0f)), 0, 100);
    }

    /* 5. Dynamic 6-DOF constant-force torque (cornering + drift + crashes + bumps/waves) */
    if (!conf->effects || conf->gain == 0 || !have_tel || abs_spd < 0.8f) {
        s->impact_amp *= 0.70f;
        s->bump_amp *= 0.70f;
        s->filt_lat *= 0.75f;
        if (fabsf(s->impact_amp) < 0.02f) s->impact_amp = 0.0f;
        if (s->bump_amp < 0.02f) s->bump_amp = 0.0f;
        if (fabsf(s->filt_lat) < 0.01f) s->filt_lat = 0.0f;
        out->const_force = 0x80u;
        out->const_active = 0;
    } else {
        const float gain = ((float)conf->gain / 100.0f) * vp->torque_mul;

        /* 5a. Cornering + drift self-aligning torque from lateral G & slip velocity.
         * Smoothly low-pass filtered so game-frame jitter never causes harsh chatter. */
        const float slip_term = clamp_f(tel->lat_vel / 10.0f, -0.55f, 0.55f);
        const float g_term = clamp_f(tel->a_lat / 14.0f, -0.55f, 0.55f);
        const float target_lat = clamp_f((0.60f * g_term + 0.40f * slip_term) * (0.35f + 0.65f * spd_t), -0.45f, 0.45f);
        s->filt_lat += (target_lat - s->filt_lat) * 0.28f;

        /* 5b. Crash / collision jolt: sudden longitudinal deceleration or huge lateral impact */
        if (tel->a_fwd < -14.0f) {
            const float mag = clamp_f((-tel->a_fwd - 14.0f) / 28.0f, 0.15f, 0.75f);
            float dir = (tel->a_lat >= 0.0f) ? 1.0f : -1.0f;
            if (fabsf(tel->a_lat) < 1.5f)
                dir = (steer_u16 >= 32768u) ? -1.0f : 1.0f;
            if (mag > fabsf(s->impact_amp)) {
                s->impact_amp = dir * mag;
                s->flash_ticks = 6;
            }
        }
        if (fabsf(tel->a_lat) > 17.0f) {
            const float mag = clamp_f((fabsf(tel->a_lat) - 17.0f) / 24.0f, 0.15f, 0.65f);
            const float dir = tel->a_lat > 0.0f ? 1.0f : -1.0f;
            if (mag > fabsf(s->impact_amp)) {
                s->impact_amp = dir * mag;
                s->flash_ticks = 5;
            }
        }

        /* 5c. Vertical jolt / road bumps / Jet Ski waves / jump landings */
        const float v_jolt = fabsf(tel->a_up);
        if (v_jolt > 4.2f) {
            const float bmag = clamp_f(((v_jolt - 4.2f) / 18.0f) * vp->wave_mul, 0.08f, 0.42f);
            if (bmag > s->bump_amp)
                s->bump_amp = bmag;
        }

        /* Exponential decay (~160ms for impacts, ~140ms for waves/bumps) */
        s->impact_amp *= expf(-dt_s / 0.14f);
        s->bump_amp *= expf(-dt_s / 0.13f);
        s->bump_phase += dt_s * 145.0f; /* ~23 Hz crisp mechanical ripple */
        if (s->bump_phase > 628.3185f)
            s->bump_phase -= 628.3185f;

        const float ripple = s->bump_amp * sinf(s->bump_phase);
        float total = (s->filt_lat + s->impact_amp + ripple) * gain;
        if (conf->invert_ffb)
            total = -total;
        total = clamp_f(total, -0.82f, 0.82f); /* hard safety ceiling at 82% peak torque */

        int fval = 128 + (int)lroundf(total * 127.0f);
        out->const_force = (uint8_t)clamp_i(fval, 0, 255);
        out->const_active = 1;
    }

    /* 6. Shift / Speed LEDs */
    if (!conf->leds) {
        out->led_mask = 0;
    } else if (s->flash_ticks > 0) {
        s->flash_ticks--;
        out->led_mask = (s->flash_ticks & 1) ? 0x1fu : 0x00u;
    } else {
        float lvl = (float)gas_u16 / 65535.0f;
        if (have_tel) {
            /* Blend real vehicle speed with throttle so coasting at high speed keeps LEDs lit */
            const float s_lvl = clamp_f(abs_spd / 42.0f, 0.0f, 1.0f);
            lvl = 0.55f * s_lvl + 0.45f * lvl;
        }
        int lit = clamp_i((int)(lvl * 6.0f), 0, 5);
        out->led_mask = (uint8_t)(lit > 0 ? ((1u << lit) - 1u) : 0u);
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
    expand_a >>= 1; /* Logitech G29 scaling (from hid-lg4ff.c) */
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
    /* Slot 0: 0x11 = download & play, 0x1c = refresh force value */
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
    /* Slot 1: 0x21 = download & play, 0x2c = refresh; type 0x0c = damper */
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
