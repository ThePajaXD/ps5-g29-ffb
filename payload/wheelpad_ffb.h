/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Logitech G29 native Force Feedback (046d:c24f) protocol encoder, per-vehicle profiles,
 * and 6-DOF physics FFB synthesizer. Pure C with no PS5 syscalls so it can be unit-tested on host. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gta6_vehicles.h"
#include "wheelpad_map.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int spring;       /* Autocenter spring master scale: 0..100 (default 45) */
    int damper;       /* Hydraulic damper strength: 0..100 (default 25) */
    int gain;         /* Dynamic 6-DOF torque & impact gain: 0..100 (default 65) */
    int effects;      /* 1 = enable dynamic constant-force & damper slots, 0 = spring+range only */
    int auto_vehicle; /* 1 = auto-switch vehicle profile from GTA VI read-only telemetry */
    int range;        /* 0 = follow active vehicle/preset, or 40..900 manual lock-to-lock */
    int leds;         /* 1 = RPM/speed shift LEDs enabled */
    int invert_ffb;   /* 0 = normal lateral torque direction, 1 = inverted */
    int foot_yield;   /* 1 = yield to DualSense & mute FFB when on foot in GTA VI */
    int road;         /* Road surface / pothole / kerb suspension feel: 0..100 (default 65) */
} ffb_conf_t;

#define FFB_CONF_DEFAULT ((ffb_conf_t){55, 24, 72, 1, 1, 0, 1, 0, 1, 65})

typedef struct {
    const char *name;
    int range_deg;
    int steer_curve;  /* % linearity (85 = quicker near center for bikes, 100 = linear) */
    int min_stick;    /* % stick jump to beat GTA deadzone */
    int spring_lo;    /* % at 0 km/h (scaled by conf.spring / 55) */
    int spring_hi;    /* % at >=100 km/h */
    int damper_pct;   /* baseline damper % (scaled by conf.damper / 24) */
    float torque_mul; /* lateral/impact FFB multiplier */
    float wave_mul;   /* vertical bump/wave rumble multiplier */
    int pad_override; /* 0 = preset default, 1 = bike/water lean on paddles, 2 = aircraft pitch+rudder */
} veh_profile_t;

typedef struct {
    int valid;          /* 1 when live GTA VI telemetry is active */
    int in_vehicle;     /* 1 when local ped is currently inside a vehicle */
    veh_mode_t mode;    /* classified vehicle mode (VEH_MODE_FOOT when !in_vehicle) */
    uint8_t gta_class;  /* raw 0..23 GTA VI class, 255 if unknown */
    uint32_t model_hash;
    float speed_mps;    /* signed forward speed (m/s) */
    float lat_vel;      /* lateral slip velocity (m/s) */
    float a_fwd;        /* longitudinal acceleration (m/s^2) */
    float a_lat;        /* lateral acceleration (m/s^2) */
    float a_up;         /* vertical acceleration (m/s^2) */
    float yaw_rate;     /* yaw angular velocity (rad/s) */
    float roll_rate;    /* suspension roll rate d(right.z)/dt (left vs right wheel bump!) */
    float pitch_rate;   /* suspension pitch rate d(fwd.z)/dt (bumps, crests, brake dive, waves) */
} gta6_sample_t;

typedef struct {
    float impact_amp;    /* smooth half-sine crash thud amplitude (-1..+1) */
    float impact_t;      /* elapsed time in current crash thud (s) */
    float impact_cd;     /* cooldown before next crash thud (s) */
    float bump_amp;      /* decaying road/wave/landing suspension roll (0..1) */
    float bump_phase;    /* oscillation phase (rad) */
    float filt_lat;      /* low-pass filtered lateral self-aligning torque (-1..+1) */
    float slow_roll;     /* slow body-roll baseline (subtracted to isolate sharp road bumps) */
    float slow_pitch;    /* slow pitch baseline (hills/braking subtracted to isolate potholes) */
    float pothole_amp;   /* brief single-pulse pothole/kerb thump (-1..+1) */
    float pothole_t;     /* elapsed time in current pothole pulse (s) */
    float slew_force;    /* slew-rate-limited output force (-1..+1) to prevent G29 gear rattle */
    float filt_rpm;      /* smoothed 0..1 tachometer level for flicker-free shift LEDs */
    int led_lit;         /* hysteresis-stabilized 0..5 LED count */
} ffb_synth_t;

typedef struct {
    int range_deg;
    int spring_pct;
    int damper_pct;
    uint8_t const_force; /* 0x00..0xff, 0x80 = neutral */
    int const_active;    /* 1 = play Slot 0, 0 = stop Slot 0 */
    uint8_t led_mask;    /* 5-bit LED bitmask 0x00..0x1f */
} ffb_output_t;

extern const char DEFAULT_FFB_CONF_TEXT[];

void ffb_conf_parse(const char *text, ffb_conf_t *out);
const veh_profile_t *veh_profile_get(veh_mode_t mode);

/* Applies per-vehicle paddle/button overrides onto a copy of the base preset. */
void veh_apply_preset_overrides(const wheel_preset *base, veh_mode_t mode, int use_vehicle_range, wheel_preset *out);

/* Advances the 6-DOF FFB synthesizer by dt_s (typically 0.016..0.020 s). */
void ffb_synth_reset(ffb_synth_t *s);
void ffb_synth_step(ffb_synth_t *s, const ffb_conf_t *conf, veh_mode_t mode, int preset_range,
                    const gta6_sample_t *tel, uint16_t gas_u16, uint16_t steer_u16, float dt_s,
                    ffb_output_t *out);

/* Pure G29 native mode (046d:c24f) 7-byte Interrupt OUT command encoders. */
void g29_encode_range(uint8_t cmd[7], int deg);
void g29_encode_autocenter(uint8_t set_cmd[7], uint8_t on_cmd[7], int pct);
void g29_encode_autocenter_off(uint8_t cmd[7]);
void g29_encode_constant(uint8_t cmd[7], uint8_t force, int running);
void g29_encode_constant_stop(uint8_t cmd[7]);
void g29_encode_damper(uint8_t cmd[7], int pct, int running);
void g29_encode_damper_stop(uint8_t cmd[7]);
void g29_encode_leds(uint8_t cmd[7], uint8_t mask);

#ifdef __cplusplus
}
#endif
