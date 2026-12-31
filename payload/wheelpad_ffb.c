/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Logitech G29 Force Feedback synthesizer incorporating community-proven sim-racing &
 * GTAVManualTransmission (ikt) physics principles:
 *   - Subtle centering spring so real Self-Aligning Torque (SAT) & understeer shine through
 *   - Inverse speed-dependent hydraulic damper (heavy static tire scrub at 0 km/h -> crisp at speed)
 *   - Understeer SAT drop-off when front grip washes out, oversteer counter-steer torque
 *   - Profiled response curve overcoming G29 helical-gear static friction without peak clipping
 *   - Direct suspension roll/pitch road-surface & kerb detail (left/right wheel asymmetry)
 *   - Slew-rate limiter + smooth half-sine collision thud (zero gear rattle) */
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
    "# Real-car caster self-centering spring strength: 0..100 (default 55)\n"
    "spring = 55\n"
    "\n"
    "# Hydraulic steering damper (heavy parked tire scrub -> light at speed for smooth unwind): 0..100\n"
    "damper = 24\n"
    "\n"
    "# Dynamic 6-DOF Force Feedback gain (SAT, understeer, suspension road feel, crashes): 0..100\n"
    "gain = 72\n"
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
    "foot_yield = 1\n"
    "\n"
    "# Road surface, pothole & kerb feel (brief gear-safe suspension cues): 0..100\n"
    "road = 65\n";

/* Real-car & handlebar profiles tailored per GTA VI class (327 models):
 *   Bike = 90 deg (±45 deg, real handlebars!), Boat/JetSki = 120 deg (±60 deg),
 *   Aircraft = 150 deg (±75 deg yoke), Sport/Super = 240 deg (±120 deg),
 *   Car/SUV/Pickup = 270 deg (±135 deg), Heavy Truck/Bus = 360 deg (±180 deg). */
static const veh_profile_t VEH_PROFILES[VEH_MODE_COUNT] = {
    /* VEH_MODE_FOOT  */ {"On Foot",        180, 100, 12,  8, 14, 10, 0.00f, 0.00f, 0},
    /* VEH_MODE_SPORT */ {"Sport / Super",  240,  95, 12, 10, 72, 22, 1.08f, 1.00f, 0},
    /* VEH_MODE_CAR   */ {"Car / SUV",      270, 100, 12, 11, 70, 26, 1.00f, 1.05f, 0},
    /* VEH_MODE_HEAVY */ {"Heavy / Truck",  360, 105, 12, 14, 78, 34, 1.10f, 1.10f, 0},
    /* VEH_MODE_BIKE  */ {"Motorcycle",      90,  85, 14, 10, 56, 16, 0.80f, 1.00f, 1},
    /* VEH_MODE_WATER */ {"Boat / JetSki",  120,  90, 14, 14, 56, 20, 0.95f, 1.40f, 1},
    /* VEH_MODE_AIR   */ {"Aircraft",       150,  95, 12, 38, 48, 22, 0.75f, 0.70f, 2},
};

static int clamp_i(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float clamp_f(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* ikt's GetProfiledFFBValue: boosts subtle forces past G29 gear friction & soft-clips peaks. */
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
                else if (!strcmp(key, "road"))
                    out->road = clamp_i(val, 0, 100);
            }
        }
        p = nl ? nl + 1 : p + len;
    }
}

void veh_apply_preset_overrides(const wheel_preset *base, veh_mode_t mode, int use_vehicle_range, wheel_preset *out)
{
    *out = *base;
    const veh_profile_t *vp = veh_profile_get(mode);
    if (use_vehicle_range) {
        out->steer_range = vp->range_deg;
        out->steer_curve = vp->steer_curve;
        if (vp->min_stick > out->min_stick)
            out->min_stick = vp->min_stick;
    }
    if (vp->pad_override == 1 || vp->pad_override == 2) {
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

static float synth_rpm_level(veh_mode_t mode, float abs_spd, float gas_t)
{
    if (mode == VEH_MODE_WATER || mode == VEH_MODE_AIR) {
        const float spd_n = clamp_f(abs_spd / 32.0f, 0.0f, 1.0f);
        return clamp_f(0.55f * spd_n + 0.45f * gas_t, 0.0f, 1.0f);
    }
    static const float gear_top[6] = {10.5f, 18.0f, 26.0f, 35.0f, 45.0f, 62.0f};
    static const float gear_lo[6]  = {0.0f,   7.5f, 14.0f, 21.0f, 29.0f, 38.0f};
    int g = 0;
    while (g < 5 && abs_spd > gear_top[g])
        g++;
    float band = clamp_f((abs_spd - gear_lo[g]) / (gear_top[g] - gear_lo[g]), 0.0f, 1.0f);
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

    /* 2. On-foot DualSense yield */
    if (conf->foot_yield && mode == VEH_MODE_FOOT && tel && tel->valid && !tel->in_vehicle) {
        ffb_synth_reset(s);
        out->spring_pct = 0;
        out->damper_pct = 0;
        out->const_force = 0x80u;
        out->const_active = 0;
        out->led_mask = 0;
        return;
    }

    /* 3. Speed & normalized steering (-1 full left .. +1 full right) */
    const int have_tel = tel && tel->valid && tel->in_vehicle && mode != VEH_MODE_FOOT;
    const float abs_spd = have_tel ? fabsf(tel->speed_mps) : 0.0f;
    const float spd_t = clamp_f(abs_spd / 36.0f, 0.0f, 1.0f);
    const float gas_t = (float)gas_u16 / 65535.0f;
    const float steer_norm = clamp_f(((float)steer_u16 - 32768.0f) / (out->range_deg * 0.5f * (65536.0f / 900.0f)),
                                     -1.0f, 1.0f);

    /* 4. Real-car caster self-centering spring:
     * - Stopped (0 km/h): very light (8-12%) — real cars don't snap back when parked!
     * - Forward rolling (5 -> 90+ km/h): sqrt curve builds brisk caster return quickly (45-72%)
     *   so releasing the wheel after turning out of an intersection unwinds smoothly right back to 0 deg!
     * - Reversing (< -1 m/s): real caster relaxes in reverse (~18%). */
    const float caster_t = (have_tel && tel->speed_mps > 0.5f) ? sqrtf(clamp_f(tel->speed_mps / 28.0f, 0.0f, 1.0f)) : 0.0f;
    if (conf->spring == 0) {
        out->spring_pct = 0;
    } else if (have_tel) {
        float base_sp;
        if (tel->speed_mps < -1.0f) {
            base_sp = (float)vp->spring_lo + 8.0f; /* light in reverse like a real car */
        } else {
            base_sp = (float)vp->spring_lo + ((float)(vp->spring_hi - vp->spring_lo)) * caster_t;
        }
        out->spring_pct = clamp_i((int)lroundf(base_sp * ((float)conf->spring / 55.0f)), 5, 100);
    } else if (mode == VEH_MODE_FOOT && tel && tel->valid) {
        out->spring_pct = clamp_i((int)lroundf((float)vp->spring_lo * ((float)conf->spring / 55.0f)), 5, 35);
    } else {
        const float mid = 0.65f * (float)vp->spring_hi;
        out->spring_pct = clamp_i((int)lroundf(mid * ((float)conf->spring / 55.0f)), 5, 100);
    }

    /* 5. Inverse speed-dependent hydraulic damper (ikt formula: heavy tire scrub parked at 0 km/h,
     * drops cleanly to low 12-16% once rolling so caster self-centering glides freely back to 0 deg!) */
    if (!conf->effects || conf->damper == 0) {
        out->damper_pct = 0;
    } else {
        const float roll_off = clamp_f(abs_spd / 9.0f, 0.0f, 1.0f); /* 0 -> 32 km/h */
        const float d_mult = 1.45f - 0.95f * roll_off;              /* 1.45x parked -> 0.50x rolling */
        const float d_base = (float)vp->damper_pct * d_mult;
        out->damper_pct = clamp_i((int)lroundf(d_base * ((float)conf->damper / 24.0f)), 8, 100);
    }

    /* 6. Dynamic 6-DOF constant-force torque (SAT + Understeer + Suspension Detail + Crashes) */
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

        /* 6a. Self-Aligning Torque (SAT) + Understeer Drop-Off:
         * - Ground vehicles: lateral G + lateral slip oppose the turn & counter-steer into drifts.
         * - Understeer: if steering hard (>55%) at speed (>10 m/s) while actual lateral G stays low,
         *   lighten SAT by up to 45% so you feel front tires washing out!
         * - Boats / Jet Skis (ikt PlayFFBWater): blend yaw_rate resistance with lateral G. */
        float sat_raw = 0.0f;
        if (mode == VEH_MODE_WATER) {
            const float yaw_term = clamp_f(tel->yaw_rate / 1.8f, -0.60f, 0.60f);
            const float g_term = clamp_f(tel->a_lat / 12.0f, -0.50f, 0.50f);
            sat_raw = -(0.55f * g_term + 0.45f * yaw_term) * (0.25f + 0.75f * spd_t);
        } else {
            const float g_term = clamp_f(tel->a_lat / 11.5f, -0.65f, 0.65f);
            const float slip_term = clamp_f(tel->lat_vel / 8.5f, -0.45f, 0.45f);
            float understeer_mul = 1.0f;
            if (abs_spd > 10.0f && fabsf(steer_norm) > 0.55f) {
                /* Expected lateral G at speed; if real |a_lat| lags behind, front grip is washing out */
                const float grip_ratio = clamp_f(fabsf(tel->a_lat) / 5.5f, 0.0f, 1.0f);
                understeer_mul = 0.55f + 0.45f * grip_ratio;
            }
            sat_raw = -(0.68f * g_term + 0.32f * slip_term) * (0.22f + 0.78f * spd_t) * understeer_mul;
        }
        sat_raw = clamp_f(sat_raw, -0.60f, 0.60f);
        s->filt_lat += (sat_raw - s->filt_lat) * 0.25f;

        /* 6b. High-pass Suspension Road-Surface, Pothole & Kerb Feel (calibrated to live GTA VI
         * 0.02..0.35 rad/s suspension rates; brief, subtle, G29 helical-gear safe — no harsh buzzing):
         * - Subtract slow body lean (cornering/hills) to isolate genuine road irregularities.
         * - Left/right roll transient gives directional wheel-drop tug (right wheel hits pothole -> gentle left tug).
         * - Sharp pitch/roll transient triggers a single short 90 ms damped thump (not sustained vibration). */
        s->slow_roll += (tel->roll_rate - s->slow_roll) * 0.14f;
        s->slow_pitch += (tel->pitch_rate - s->slow_pitch) * 0.14f;
        const float roll_hp = tel->roll_rate - s->slow_roll;
        const float pitch_hp = tel->pitch_rate - s->slow_pitch;
        const float road_gain = ((float)conf->road / 65.0f) * vp->wave_mul;
        const float speed_road = clamp_f(abs_spd / 8.0f, 0.25f, 1.0f); /* gentle even at slow parking bumps */

        float roll_tug = 0.0f;
        if (fabsf(roll_hp) > 0.018f) {
            const float sign_r = roll_hp > 0.0f ? -1.0f : 1.0f;
            const float mag_r = clamp_f((fabsf(roll_hp) - 0.018f) * 1.15f, 0.0f, 0.16f);
            roll_tug = sign_r * mag_r * road_gain * speed_road;
        }

        /* Single brief damped pothole / kerb / wave thump (90 ms half-sine, zero prolonged rattle!) */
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
            if (s->pothole_t < 0.095f) {
                pothole_now = s->pothole_amp * sinf((s->pothole_t / 0.095f) * 3.14159265f);
            } else {
                s->pothole_amp = 0.0f;
            }
        } else {
            s->pothole_t = 0.10f;
        }

        /* Keep subtle wave/landing vertical roll only for large vertical events (waves/jumps) */
        if (fabsf(tel->a_up) > 4.5f) {
            const float am = clamp_f(((fabsf(tel->a_up) - 4.5f) / 18.0f) * 0.14f * road_gain, 0.03f, 0.14f);
            if (am > s->bump_amp)
                s->bump_amp = am;
        }
        s->bump_amp *= expf(-dt_s / 0.12f);
        if (s->bump_amp < 0.006f)
            s->bump_amp = 0.0f;
        s->bump_phase += dt_s * 72.0f; /* ~11.5 Hz soft suspension roll */
        if (s->bump_phase > 628.3185f)
            s->bump_phase -= 628.3185f;
        const float road_detail = clamp_f(roll_tug + pothole_now + s->bump_amp * sinf(s->bump_phase), -0.20f, 0.20f);

        /* 6c. Verified collision thud (tuned for 140ms sliding window: normal braking stays > -9.5 m/s^2,
         * medium taps/fender-benders start at -11.5 m/s^2, full head-on hits saturate cleanly at 52%) */
        if (s->impact_cd <= 0.0f && (tel->a_fwd < -11.5f || fabsf(tel->a_lat) > 15.0f)) {
            float mag = 0.0f;
            if (tel->a_fwd < -11.5f)
                mag = clamp_f((-tel->a_fwd - 11.5f) / 26.0f, 0.14f, 0.52f);
            if (fabsf(tel->a_lat) > 15.0f) {
                float lm = clamp_f((fabsf(tel->a_lat) - 15.0f) / 22.0f, 0.14f, 0.48f);
                if (lm > mag) mag = lm;
            }
            float dir = (fabsf(tel->a_lat) > 1.5f) ? (tel->a_lat > 0.0f ? -1.0f : 1.0f)
                                                   : (steer_u16 >= 32768u ? -1.0f : 1.0f);
            s->impact_amp = dir * mag;
            s->impact_t = 0.0f;
            s->impact_cd = 0.38f;
        }
        float impact_now = 0.0f;
        if (fabsf(s->impact_amp) > 0.01f) {
            s->impact_t += dt_s;
            if (s->impact_t < 0.17f)
                impact_now = s->impact_amp * sinf((s->impact_t / 0.17f) * 3.14159265f);
            else
                s->impact_amp = 0.0f;
        }

        /* Active caster return assist: overcomes G29 gear friction near center so wheel finishes
         * gliding cleanly to 0 deg after exiting a corner (2.5% deadband at center prevents hunting). */
        float caster_assist = 0.0f;
        if (tel->speed_mps > 1.5f && fabsf(steer_norm) > 0.025f && mode != VEH_MODE_AIR) {
            const float sn = steer_norm > 0.0f ? (steer_norm - 0.025f) : (steer_norm + 0.025f);
            caster_assist = clamp_f(-sn * 0.28f * caster_t, -0.24f, 0.24f);
        }

        /* Assetto Corsa Minimum Force (~8% smooth ramp) lifts subtle cornering SAT past G29 gear friction
         * without creating a center notch. */
        float sat_prof = ffb_profile_curve(s->filt_lat) * 0.58f;
        const float sat_abs = fabsf(sat_prof);
        if (sat_abs > 0.012f) {
            const float ramp = clamp_f((sat_abs - 0.012f) / 0.05f, 0.0f, 1.0f);
            const float boost = 0.075f * ramp;
            sat_prof = (sat_prof > 0.0f ? 1.0f : -1.0f) * (boost + (1.0f - boost) * sat_abs);
        }
        float raw_total = (sat_prof + caster_assist + road_detail + impact_now) * gain;
        if (conf->invert_ffb)
            raw_total = -raw_total;
        raw_total = clamp_f(raw_total, -0.72f, 0.72f);

        /* Helical-gear-safe slew limiter */
        const float max_step = (fabsf(impact_now) > 0.05f) ? 0.16f : 0.065f;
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

    /* 7. Flicker-free 6-speed tachometer Shift LEDs */
    if (!conf->leds) {
        s->led_lit = 0;
        out->led_mask = 0;
    } else {
        const float target_rpm = have_tel ? synth_rpm_level(mode, abs_spd, gas_t) : gas_t;
        s->filt_rpm += (target_rpm - s->filt_rpm) * 0.18f;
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
