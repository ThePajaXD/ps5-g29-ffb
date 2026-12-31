/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Logitech G29 Force Feedback synthesizer — v0.3.0 Full 24-Class GTA VI Physics & Pedal Matrix.
 * Incorporates community-proven sim-racing & GTAVManualTransmission (ikt) principles:
 *   - Dedicated steering lock, curve, throttle/brake progression, caster, damper, SAT, understeer,
 *     suspension road-feel, and RPM shift scale for every one of the 24 GTA VI vehicle classes.
 *   - Helical-gear-safe slew-rate limiter, Assetto Corsa Minimum Force ramp, brief 95 ms pothole
 *     cues, smooth 170 ms crash thuds, and subtle hard-braking ABS / front-load weight transfer. */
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
    "# Real-car caster self-centering spring strength: 0..100 (default 42, cool & smooth)\n"
    "spring = 42\n"
    "\n"
    "# Hydraulic steering damper (parked tire scrub -> light at speed): 0..100 (default 20)\n"
    "damper = 20\n"
    "\n"
    "# Dynamic 6-DOF Force Feedback gain (SAT, understeer, Minimum Force, crashes): 0..100 (default 52)\n"
    "gain = 52\n"
    "\n"
    "# Road surface, pothole & kerb feel (brief gear-safe suspension cues): 0..100 (default 50)\n"
    "road = 50\n"
    "\n"
    "# Motor/gear protection caps + thermal guard (recommended for 24V 3A PSU or repaired G29): 0 or 1\n"
    "safe_mode = 1\n"
    "\n"
    "# Enable dynamic FFB motor slots (constant-force + damper): 0 = off, 1 = on\n"
    "effects = 1\n"
    "\n"
    "# Automatic GTA VI 24-class vehicle detection & 6-DOF read-only telemetry: 0 = off, 1 = on\n"
    "auto_vehicle = 1\n"
    "\n"
    "# Hardware lock-to-lock range in degrees: 0 = auto per vehicle class, or 40..900\n"
    "range = 0\n"
    "\n"
    "# RPM / speed shift LEDs: 0 = off, 1 = on\n"
    "leds = 1\n"
    "\n"
    "# Invert directional FFB torque if cornering pulls the wrong way: 0 or 1\n"
    "invert_ffb = 0\n"
    "\n"
    "# Yield control to DualSense & turn off FFB while on foot in GTA VI (use PS5 Assist Controller): 0 or 1\n"
    "foot_yield = 1\n"
    "\n"
    "# Map G29 clutch pedal to handbrake (R1) for effortless drifting in cars/bikes: 0 or 1\n"
    "clutch_handbrake = 1\n";

/* Individual tuning for all 24 GTA VI vehicle classes + On Foot (index 24).
 * Fields: name, lock, steer_curve, min_stick, gas_curve, brake_curve,
 *         spring_lo, spring_hi, damper_park, damper_roll,
 *         torque_mul, understeer_k, road_mul, rpm_top_mps, pad_override */
static const veh_profile_t VEH_PROFILES[VEH_CLASS_COUNT] = {
    /*  0 Super           */ {"Super",           220,  94, 12, 128,  84, 12, 78, 32, 12, 1.18f, 0.42f, 1.20f, 66.0f, 0},
    /*  1 Sports          */ {"Sports",          240,  95, 12, 122,  86, 11, 74, 30, 12, 1.12f, 0.45f, 1.12f, 60.0f, 0},
    /*  2 Sports Classics */ {"Sports Classic",  270,  98, 12, 125,  94, 12, 68, 36, 15, 1.08f, 0.40f, 1.05f, 54.0f, 0},
    /*  3 Muscle          */ {"Muscle",          250,  96, 12, 135,  92, 12, 70, 36, 14, 1.14f, 0.38f, 1.08f, 57.0f, 0},
    /*  4 Coupes          */ {"Coupe",           250,  98, 12, 112,  88, 10, 70, 28, 12, 1.04f, 0.48f, 0.98f, 54.0f, 0},
    /*  5 Sedans          */ {"Sedan",           270, 100, 12, 105,  92,  9, 64, 26, 12, 0.94f, 0.52f, 0.85f, 50.0f, 0},
    /*  6 Compacts        */ {"Compact",         220,  92, 13, 100,  88,  8, 58, 20, 10, 0.86f, 0.55f, 0.95f, 43.0f, 0},
    /*  7 SUVs            */ {"SUV",             290, 102, 12, 104,  96, 11, 68, 34, 15, 1.00f, 0.50f, 0.90f, 48.0f, 0},
    /*  8 Pickups         */ {"Pickup",          300, 102, 12, 108,  98, 12, 68, 36, 16, 1.04f, 0.46f, 1.08f, 47.0f, 0},
    /*  9 Off-Road        */ {"Off-Road",        260,  95, 13, 112,  94, 11, 64, 32, 15, 1.02f, 0.42f, 1.35f, 43.0f, 0},
    /* 10 Vans            */ {"Van",             320, 104, 12,  96, 102, 12, 66, 38, 17, 0.98f, 0.52f, 0.92f, 42.0f, 0},
    /* 11 Motorcycles     */ {"Motorcycle",       90,  85, 14, 122,  88, 10, 58, 20, 10, 0.84f, 0.25f, 1.08f, 60.0f, 1},
    /* 12 Bicycles        */ {"Bicycle",          80,  82, 14,  85,  85,  6, 42, 12,  8, 0.55f, 0.15f, 1.15f, 14.5f, 1},
    /* 13 Boats / JetSki  */ {"Boat / JetSki",   115,  88, 14,  95,  95, 14, 56, 24, 14, 0.95f, 0.00f, 1.45f, 32.0f, 1},
    /* 14 Helicopters     */ {"Helicopter",      140,  94, 12,  95,  95, 36, 44, 22, 18, 0.65f, 0.00f, 0.65f, 52.0f, 2},
    /* 15 Planes          */ {"Plane",           160,  96, 12,  95,  92, 38, 52, 24, 16, 0.78f, 0.00f, 0.75f, 72.0f, 2},
    /* 16 Emergency       */ {"Emergency",       240,  95, 12, 115,  86, 11, 74, 30, 13, 1.08f, 0.45f, 1.05f, 57.0f, 0},
    /* 17 Military        */ {"Military",        340, 104, 12,  92, 104, 16, 78, 46, 22, 1.15f, 0.35f, 1.20f, 34.0f, 0},
    /* 18 Trucks          */ {"Truck",           380, 106, 12,  90, 108, 16, 80, 48, 22, 1.12f, 0.45f, 1.05f, 35.0f, 0},
    /* 19 Buses           */ {"Bus",             400, 108, 12,  90, 110, 16, 78, 48, 22, 1.05f, 0.48f, 0.80f, 32.0f, 0},
    /* 20 Industrial      */ {"Industrial",      360, 106, 12,  88, 105, 16, 76, 48, 24, 1.08f, 0.35f, 1.15f, 26.0f, 0},
    /* 21 Utility         */ {"Utility",         300, 102, 12,  92, 100, 12, 68, 36, 18, 0.98f, 0.45f, 1.05f, 31.0f, 0},
    /* 22 Trailers        */ {"Trailer",         360, 105, 12,  90, 105, 14, 76, 44, 20, 1.05f, 0.45f, 1.00f, 34.0f, 0},
    /* 23 Trains          */ {"Train",           240, 100, 12,  90, 110, 18, 50, 30, 20, 0.40f, 0.00f, 0.70f, 38.0f, 0},
    /* 24 On Foot         */ {"On Foot",         180, 100, 12, 100, 100,  8, 14, 10,  8, 0.00f, 0.00f, 0.00f, 10.0f, 0},
};

static int clamp_i(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float clamp_f(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float ffb_profile_curve(float x)
{
    const float s = x < 0.0f ? -1.0f : 1.0f;
    float a = clamp_f(fabsf(x), 0.0f, 1.0f);
    if (a < 0.005f)
        return 0.0f;
    const float gamma = 0.75f;
    float y = a + (1.0f - a) * (powf(a, gamma) * ((gamma + 1.0f) - gamma * a));
    return s * clamp_f(y, 0.0f, 1.0f);
}

const veh_profile_t *veh_profile_get(veh_class_t vclass)
{
    if ((unsigned)vclass >= VEH_CLASS_COUNT)
        vclass = VEH_CLASS_SEDANS;
    return &VEH_PROFILES[vclass];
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
                else if (!strcmp(key, "road"))
                    out->road = clamp_i(val, 0, 100);
                else if (!strcmp(key, "safe_mode"))
                    out->safe_mode = val ? 1 : 0;
                else if (!strcmp(key, "clutch_handbrake"))
                    out->clutch_handbrake = val ? 1 : 0;
            }
        }
        p = nl ? nl + 1 : p + len;
    }
}

size_t ffb_conf_format(const ffb_conf_t *c, char *out, size_t cap)
{
    const int n = snprintf(
        out, cap,
        "# ps5-g29-ffb configuration (Logitech G29 native mode 0xc24f)\n"
        "# Saved automatically (or edit directly; applies within 1 second).\n\n"
        "spring = %d\n"
        "damper = %d\n"
        "gain = %d\n"
        "road = %d\n"
        "safe_mode = %d\n"
        "effects = %d\n"
        "auto_vehicle = %d\n"
        "range = %d\n"
        "leds = %d\n"
        "invert_ffb = %d\n"
        "foot_yield = %d\n"
        "clutch_handbrake = %d\n",
        c->spring, c->damper, c->gain, c->road, c->safe_mode, c->effects,
        c->auto_vehicle, c->range, c->leds, c->invert_ffb, c->foot_yield, c->clutch_handbrake);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : (cap ? cap - 1 : 0);
}

void veh_apply_preset_overrides(const wheel_preset *base, veh_class_t vclass, int use_vehicle_profile,
                                wheel_preset *out)
{
    *out = *base;
    const veh_profile_t *vp = veh_profile_get(vclass);
    if (use_vehicle_profile) {
        out->steer_range = vp->range_deg;
        out->steer_curve = vp->steer_curve;
        if (vp->min_stick > out->min_stick)
            out->min_stick = vp->min_stick;
        /* Apply per-class throttle & brake curves unless user explicitly customized them in preset */
        if (base->gas_curve == 100)
            out->gas_curve = vp->gas_curve;
        if (base->brake_curve == 100)
            out->brake_curve = vp->brake_curve;
        /* Subtle quick-turn velocity assist cancels GTA VI's controller-stick steering smoothing lag */
        if (base->steer_speed == 0)
            out->steer_speed = (vp->pad_override == 1) ? 16 : 10;
    }
    if (vp->pad_override == 1 || vp->pad_override == 2) {
        out->map[SRC_LEFT_PADDLE] = OUT_LS_UP;
        out->map[SRC_RIGHT_PADDLE] = OUT_LS_DOWN;
        out->map[SRC_L2_BUTTON] = PAD_L1;
        out->map[SRC_R2_BUTTON] = PAD_R1;
    }
}

void veh_apply_clutch_handbrake(const wheel_preset *base, veh_class_t vclass, int enable, wheel_preset *out)
{
    if (!enable || !base || !out || base->map[SRC_CLUTCH] != 0)
        return;
    if (vclass == VEH_CLASS_HELICOPTERS || vclass == VEH_CLASS_PLANES || vclass == VEH_CLASS_FOOT)
        return;
    out->map[SRC_CLUTCH] = PAD_R1;
}

void ffb_synth_reset(ffb_synth_t *s)
{
    memset(s, 0, sizeof(*s));
}

/* Per-class realistic tachometer level (0..1) scaled to each vehicle's true top speed. */
static float synth_rpm_level(veh_class_t vclass, const veh_profile_t *vp, float abs_spd, float gas_t)
{
    const float top = vp->rpm_top_mps > 5.0f ? vp->rpm_top_mps : 45.0f;
    if (vclass == VEH_CLASS_BOATS || vclass == VEH_CLASS_HELICOPTERS ||
        vclass == VEH_CLASS_PLANES || vclass == VEH_CLASS_BICYCLES || vclass == VEH_CLASS_TRAINS) {
        const float spd_n = clamp_f(abs_spd / top, 0.0f, 1.0f);
        return clamp_f(0.55f * spd_n + 0.45f * gas_t, 0.0f, 1.0f);
    }
    /* 6-speed progressive shift bands normalized to vehicle's top speed */
    static const float band_hi[6] = {0.18f, 0.31f, 0.45f, 0.61f, 0.79f, 1.00f};
    static const float band_lo[6] = {0.00f, 0.13f, 0.24f, 0.37f, 0.51f, 0.67f};
    const float norm = clamp_f(abs_spd / top, 0.0f, 1.05f);
    int g = 0;
    while (g < 5 && norm > band_hi[g])
        g++;
    float band = clamp_f((norm - band_lo[g]) / (band_hi[g] - band_lo[g]), 0.0f, 1.0f);
    if (abs_spd < 1.8f)
        return gas_t * 0.65f;
    return clamp_f(0.75f * band + 0.25f * gas_t, 0.0f, 1.0f);
}

void ffb_synth_step(ffb_synth_t *s, const ffb_conf_t *conf, veh_class_t vclass, int preset_range,
                    const gta6_sample_t *tel, uint16_t gas_u16, uint16_t brake_u16, uint16_t steer_u16,
                    float dt_s, ffb_output_t *out)
{
    const veh_profile_t *vp = veh_profile_get(vclass);
    if (dt_s <= 0.0f || dt_s > 0.25f)
        dt_s = 0.020f;

    /* 1. Hardware lock-to-lock range */
    int want_range = conf->range > 0 ? conf->range : preset_range;
    out->range_deg = clamp_i(want_range, 40, 900);

    /* 2. On-foot DualSense yield */
    if (conf->foot_yield && vclass == VEH_CLASS_FOOT && tel && tel->valid && !tel->in_vehicle) {
        ffb_synth_reset(s);
        out->spring_pct = 0;
        out->damper_pct = 0;
        out->const_force = 0x80u;
        out->const_active = 0;
        out->led_mask = 0;
        out->thermal_pct = 0;
        return;
    }

    /* 3. Speed, pedals & normalized steering (-1 full left .. +1 full right) */
    const int have_tel = tel && tel->valid && tel->in_vehicle && vclass != VEH_CLASS_FOOT;
    const float abs_spd = have_tel ? fabsf(tel->speed_mps) : 0.0f;
    const float spd_ref = fmaxf(vp->rpm_top_mps * 0.68f, 12.0f);
    const float spd_t = clamp_f(abs_spd / spd_ref, 0.0f, 1.0f);
    const float gas_t = (float)gas_u16 / 65535.0f;
    const float brake_t = (float)brake_u16 / 65535.0f;
    const float steer_norm = clamp_f(((float)steer_u16 - 32768.0f) / (out->range_deg * 0.5f * (65536.0f / 900.0f)),
                                     -1.0f, 1.0f);

    const int spring_cap = conf->safe_mode ? 48 : 100;
    const int damper_cap = conf->safe_mode ? 32 : 100;
    const float force_cap = conf->safe_mode ? 0.46f : 0.72f;
    const float crash_cap = conf->safe_mode ? 0.34f : 0.52f;
    const float road_cap = conf->safe_mode ? 0.14f : 0.21f;

    /* 4. Real-car caster self-centering spring (per-class lo->hi curve, relaxed in reverse) */
    const int is_air = (vclass == VEH_CLASS_HELICOPTERS || vclass == VEH_CLASS_PLANES);
    const float caster_ref = fmaxf(vp->rpm_top_mps * 0.52f, 10.0f);
    const float caster_t = (have_tel && tel->speed_mps > 0.5f)
                               ? sqrtf(clamp_f(tel->speed_mps / caster_ref, 0.0f, 1.0f))
                               : 0.0f;
    if (conf->spring == 0) {
        out->spring_pct = 0;
    } else if (have_tel) {
        float base_sp;
        if (is_air) {
            base_sp = (float)vp->spring_lo + ((float)(vp->spring_hi - vp->spring_lo)) * spd_t;
        } else if (tel->speed_mps < -1.0f) {
            base_sp = (float)vp->spring_lo + 8.0f; /* relaxed caster in reverse */
        } else {
            base_sp = (float)vp->spring_lo + ((float)(vp->spring_hi - vp->spring_lo)) * caster_t;
        }
        out->spring_pct = clamp_i((int)lroundf(base_sp * ((float)conf->spring / 55.0f)), 5, spring_cap);
    } else if (vclass == VEH_CLASS_FOOT && tel && tel->valid) {
        out->spring_pct = clamp_i((int)lroundf((float)vp->spring_lo * ((float)conf->spring / 55.0f)), 5, 30);
    } else {
        const float mid = 0.65f * (float)vp->spring_hi;
        out->spring_pct = clamp_i((int)lroundf(mid * ((float)conf->spring / 55.0f)), 5, spring_cap);
    }

    /* 5. Per-class inverse speed-dependent hydraulic damper (damper_park -> damper_roll) */
    if (!conf->effects || conf->damper == 0) {
        out->damper_pct = 0;
    } else {
        const float roll_off = clamp_f(abs_spd / 9.5f, 0.0f, 1.0f); /* 0 -> 34 km/h */
        const float d_base = (float)vp->damper_park + ((float)(vp->damper_roll - vp->damper_park)) * roll_off;
        out->damper_pct = clamp_i((int)lroundf(d_base * ((float)conf->damper / 24.0f)), 6, damper_cap);
    }

    /* 6. Dynamic 6-DOF constant-force torque */
    if (s->impact_cd > 0.0f)
        s->impact_cd = fmaxf(0.0f, s->impact_cd - dt_s);

    if (!conf->effects || conf->gain == 0 || !have_tel || abs_spd < 0.8f) {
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

        /* 6a. Self-Aligning Torque (SAT) + Per-Class Understeer + Braking Front Weight Transfer */
        float sat_raw = 0.0f;
        if (vclass == VEH_CLASS_BOATS) {
            const float yaw_term = clamp_f(tel->yaw_rate / 1.8f, -0.60f, 0.60f);
            const float g_term = clamp_f(tel->a_lat / 12.0f, -0.50f, 0.50f);
            sat_raw = -(0.55f * g_term + 0.45f * yaw_term) * (0.25f + 0.75f * spd_t);
        } else {
            const float g_term = clamp_f(tel->a_lat / 11.5f, -0.65f, 0.65f);
            const float slip_term = clamp_f(tel->lat_vel / 8.5f, -0.45f, 0.45f);
            float understeer_mul = 1.0f;
            if (vp->understeer_k > 0.01f && abs_spd > 9.0f && fabsf(steer_norm) > 0.55f) {
                const float grip_ratio = clamp_f(fabsf(tel->a_lat) / 5.5f, 0.0f, 1.0f);
                understeer_mul = (1.0f - vp->understeer_k) + vp->understeer_k * grip_ratio;
            }
            /* Front weight transfer under braking loads front tires slightly (+15% SAT) */
            float brake_load = 1.0f;
            if (!is_air && brake_t > 0.35f && tel->a_fwd < -3.0f)
                brake_load = 1.0f + 0.15f * clamp_f(brake_t, 0.0f, 1.0f);
            sat_raw = -(0.68f * g_term + 0.32f * slip_term) * (0.22f + 0.78f * spd_t) * understeer_mul * brake_load;
        }
        sat_raw = clamp_f(sat_raw, -0.62f, 0.62f);
        s->filt_lat += (sat_raw - s->filt_lat) * 0.25f;

        /* 6b. High-pass Suspension Road-Surface, Pothole & Kerb Feel (per-class road_mul).
         * On Motorcycles & Bicycles, roll_rate is the rider leaning into corners — use pitch_hp + a_up
         * only so fast S-curve lean transitions stay 100% butter-smooth without fake pothole tugs! */
        const int is_two_wheel = (vclass == VEH_CLASS_MOTORCYCLES || vclass == VEH_CLASS_BICYCLES);
        s->slow_roll += (tel->roll_rate - s->slow_roll) * 0.14f;
        s->slow_pitch += (tel->pitch_rate - s->slow_pitch) * 0.14f;
        const float roll_hp = is_two_wheel ? 0.0f : (tel->roll_rate - s->slow_roll);
        const float pitch_hp = tel->pitch_rate - s->slow_pitch;
        const float road_gain = ((float)conf->road / 65.0f) * vp->road_mul;
        const float speed_road = clamp_f(abs_spd / 8.0f, 0.25f, 1.0f);

        float roll_tug = 0.0f;
        if (fabsf(roll_hp) > 0.018f) {
            const float sign_r = roll_hp > 0.0f ? -1.0f : 1.0f;
            const float mag_r = clamp_f((fabsf(roll_hp) - 0.018f) * 1.15f, 0.0f, 0.16f);
            roll_tug = sign_r * mag_r * road_gain * speed_road;
        }

        const float bump_energy = fabsf(pitch_hp) * 1.35f + fabsf(roll_hp) * 0.70f;
        if (bump_energy > 0.045f && s->pothole_t >= 0.07f) {
            const float pmag = clamp_f((bump_energy - 0.045f) * 0.95f, 0.03f, 0.15f) * road_gain * speed_road;
            const float pdir = (fabsf(roll_hp) > 0.015f) ? (roll_hp > 0.0f ? -1.0f : 1.0f)
                                                         : (pitch_hp > 0.0f ? 1.0f : -1.0f);
            if (pmag > fabsf(s->pothole_amp) * 0.5f) {
                s->pothole_amp = pdir * pmag;
                s->pothole_t = 0.0f;
            }
        }
        float pothole_now = 0.0f;
        if (fabsf(s->pothole_amp) > 0.005f) {
            s->pothole_t += dt_s;
            if (s->pothole_t < 0.095f)
                pothole_now = s->pothole_amp * sinf((s->pothole_t / 0.095f) * 3.14159265f);
            else
                s->pothole_amp = 0.0f;
        } else {
            s->pothole_t = 0.10f;
        }

        if (fabsf(tel->a_up) > 4.5f) {
            const float am = clamp_f(((fabsf(tel->a_up) - 4.5f) / 18.0f) * 0.14f * road_gain, 0.03f, 0.14f);
            if (am > s->bump_amp)
                s->bump_amp = am;
        }
        s->bump_amp *= expf(-dt_s / 0.12f);
        if (s->bump_amp < 0.006f)
            s->bump_amp = 0.0f;
        s->bump_phase += dt_s * 72.0f;
        if (s->bump_phase > 628.3185f)
            s->bump_phase -= 628.3185f;

        /* Subtle ABS lock-up pulse only on panic braking (>70% brake + >25 km/h + strong decel) */
        float abs_cue = 0.0f;
        if (!is_air && vclass != VEH_CLASS_BOATS && vclass != VEH_CLASS_BICYCLES &&
            brake_t > 0.70f && tel->speed_mps > 7.0f && tel->a_fwd < -6.5f) {
            s->abs_phase += dt_s * 95.0f; /* ~15 Hz ultra-gentle ABS pulse (4% amplitude) */
            if (s->abs_phase > 628.3185f)
                s->abs_phase -= 628.3185f;
            abs_cue = 0.045f * sinf(s->abs_phase);
        }

        const float road_detail = clamp_f(roll_tug + pothole_now + s->bump_amp * sinf(s->bump_phase) + abs_cue,
                                          -road_cap, road_cap);

        /* 6c. Responsive medium & hard collision thud (capped cleanly in safe_mode to protect gear teeth) */
        if (s->impact_cd <= 0.0f && (tel->a_fwd < -11.5f || fabsf(tel->a_lat) > 15.0f)) {
            float mag = 0.0f;
            if (tel->a_fwd < -11.5f)
                mag = clamp_f((-tel->a_fwd - 11.5f) / 26.0f, 0.12f, crash_cap);
            if (fabsf(tel->a_lat) > 15.0f) {
                float lm = clamp_f((fabsf(tel->a_lat) - 15.0f) / 22.0f, 0.12f, crash_cap * 0.92f);
                if (lm > mag) mag = lm;
            }
            float dir = (fabsf(tel->a_lat) > 1.5f) ? (tel->a_lat > 0.0f ? -1.0f : 1.0f)
                                                   : (steer_u16 >= 32768u ? -1.0f : 1.0f);
            s->impact_amp = dir * mag;
            s->impact_t = 0.0f;
            s->impact_cd = 0.42f;
        }
        float impact_now = 0.0f;
        if (fabsf(s->impact_amp) > 0.01f) {
            s->impact_t += dt_s;
            if (s->impact_t < 0.19f)
                impact_now = s->impact_amp * sinf((s->impact_t / 0.19f) * 3.14159265f);
            else
                s->impact_amp = 0.0f;
        }

        /* 6d. Active caster return assist (clean glide to 0 deg after corners) */
        float caster_assist = 0.0f;
        if (tel->speed_mps > 1.5f && fabsf(steer_norm) > 0.025f && !is_air) {
            const float sn = steer_norm > 0.0f ? (steer_norm - 0.025f) : (steer_norm + 0.025f);
            caster_assist = clamp_f(-sn * 0.24f * caster_t, -0.20f, 0.20f);
        }

        /* 6e. Assetto Corsa Minimum Force (~7% smooth ramp) */
        float sat_prof = ffb_profile_curve(s->filt_lat) * 0.56f;
        const float sat_abs = fabsf(sat_prof);
        if (sat_abs > 0.012f) {
            const float ramp = clamp_f((sat_abs - 0.012f) / 0.05f, 0.0f, 1.0f);
            const float boost = 0.070f * ramp;
            sat_prof = (sat_prof > 0.0f ? 1.0f : -1.0f) * (boost + (1.0f - boost) * sat_abs);
        }

        /* 6f. Thermal / continuous-current guard (60s RMS duty tracker protects RS-555 motors & 24V 3A H-bridge) */
        const float inst_duty = clamp_f(fabsf(s->slew_force) + (float)out->spring_pct * 0.0045f, 0.0f, 1.0f);
        s->thermal_load += (inst_duty * inst_duty - s->thermal_load) * clamp_f(dt_s / 45.0f, 0.0001f, 0.05f);
        float thermal_scale = 1.0f;
        if (conf->safe_mode && s->thermal_load > 0.28f) {
            /* Smoothly trim up to 30% if sustained heavy load builds heat */
            thermal_scale = 1.0f - clamp_f((s->thermal_load - 0.28f) / 0.40f, 0.0f, 0.30f);
        }

        /* Soft-knee tanh() compression (sim-racing standard: preserves kerb & understeer detail
         * even near the safe_mode torque ceiling instead of hitting a flat hard-clipped wall!) */
        float raw_total = (sat_prof + caster_assist + road_detail + impact_now) * gain * thermal_scale;
        if (conf->invert_ffb)
            raw_total = -raw_total;
        raw_total = force_cap * tanhf(raw_total / force_cap);

        /* Scale slew-rate limit smoothly with dt_s (supports 100 Hz silky interpolation!) */
        const float dt_scale = clamp_f(dt_s / 0.020f, 0.35f, 1.5f);
        const float base_step = conf->safe_mode
                                    ? ((fabsf(impact_now) > 0.04f) ? 0.11f : 0.045f)
                                    : ((fabsf(impact_now) > 0.05f) ? 0.16f : 0.065f);
        const float max_step = base_step * dt_scale;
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

    /* 7. Flicker-free per-class Shift LEDs */
    if (!conf->leds) {
        s->led_lit = 0;
        out->led_mask = 0;
    } else {
        const float target_rpm = have_tel ? synth_rpm_level(vclass, vp, abs_spd, gas_t) : gas_t;
        s->filt_rpm += (target_rpm - s->filt_rpm) * 0.18f;
        static const float thresh[5] = {0.16f, 0.34f, 0.52f, 0.70f, 0.86f};
        while (s->led_lit < 5 && s->filt_rpm > thresh[s->led_lit] + 0.04f)
            s->led_lit++;
        while (s->led_lit > 0 && s->filt_rpm < thresh[s->led_lit - 1] - 0.04f)
            s->led_lit--;
        out->led_mask = (uint8_t)(s->led_lit > 0 ? ((1u << s->led_lit) - 1u) : 0u);
    }
    out->thermal_pct = clamp_i((int)lroundf(sqrtf(fmaxf(0.0f, s->thermal_load)) * 100.0f), 0, 100);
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
