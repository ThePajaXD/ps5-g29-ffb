/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Logitech G29 native Force Feedback (046d:c24f) protocol encoder, 24-class GTA VI
 * physics/steering/pedal profiles, and 6-DOF FFB synthesizer. Host unit-testable. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gta6_vehicles.h"
#include "wheelpad_map.h"

#define FFB_VERSION "0.4.2"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int spring;       /* Real-car caster self-centering spring master scale: 0..100 (default 55) */
    int damper;       /* Inverse hydraulic damper master scale: 0..100 (default 24) */
    int gain;         /* Dynamic 6-DOF FFB gain (SAT, understeer, crashes): 0..100 (default 72) */
    int effects;      /* 1 = enable dynamic constant-force & damper slots, 0 = spring+range only */
    int auto_vehicle; /* 1 = auto-switch vehicle profile from GTA VI read-only telemetry */
    int range;        /* 0 = follow active vehicle/preset, or 40..900 manual lock-to-lock */
    int leds;         /* 1 = RPM/speed shift LEDs enabled */
    int invert_ffb;   /* 0 = normal lateral torque direction, 1 = inverted */
    int foot_yield;   /* 1 = yield to DualSense & mute FFB when on foot in GTA VI */
    int road;             /* Road surface / pothole / kerb suspension feel: 0..100 (default 50) */
    int safe_mode;        /* 1 = motor/gear protection caps & thermal guard (recommended for 24V 3A / repaired G29) */
    int clutch_handbrake; /* 1 = map G29 clutch pedal to handbrake (R1) in ground/water vehicles */
} ffb_conf_t;

#define FFB_CONF_DEFAULT ((ffb_conf_t){42, 20, 52, 1, 1, 0, 1, 0, 1, 50, 1, 1})

typedef struct {
    const char *name;
    int range_deg;        /* hardware physical lock-to-lock (deg) */
    int steer_curve;      /* steering linearity % (82..108) */
    int min_stick;        /* minimum stick jump % to clear GTA deadzone */
    int gas_curve;        /* throttle curve % (>100 smooth tip-in, <100 punchy low-end) */
    int brake_curve;      /* brake curve % (<100 sharp bite for G29 rubber block, >100 gradual air-brakes) */
    int spring_lo;        /* caster spring % when parked (0 km/h) */
    int spring_hi;        /* caster spring % at cruising/highway speed */
    int damper_park;      /* static tire-scrub damper % at 0 km/h */
    int damper_roll;      /* rolling hydraulic damper % above ~35 km/h */
    float torque_mul;     /* cornering SAT & crash multiplier */
    float understeer_k;   /* 0..0.60 front-grip washout drop-off strength */
    float road_mul;       /* suspension road/pothole/wave sensitivity */
    float rpm_top_mps;    /* realistic top speed (m/s) for 6-speed tachometer LEDs */
    int pad_override;     /* 0 = car default, 1 = bike/water lean on paddles, 2 = aircraft pitch+rudder */
} veh_profile_t;

typedef struct {
    int valid;            /* 1 when live GTA VI telemetry is active */
    int in_vehicle;       /* 1 when local ped is currently inside a vehicle */
    veh_class_t vclass;   /* exact GTA VI class 0..23, or VEH_CLASS_FOOT (24) */
    uint8_t gta_class;    /* raw 0..23 GTA VI class, 255 if unknown */
    uint32_t model_hash;
    float speed_mps;      /* signed forward speed (m/s) */
    float lat_vel;        /* lateral slip velocity (m/s) */
    float a_fwd;          /* longitudinal acceleration (m/s^2) */
    float a_lat;          /* lateral acceleration (m/s^2) */
    float a_up;           /* vertical acceleration (m/s^2) */
    float yaw_rate;       /* yaw angular velocity (rad/s) */
    float roll_rate;      /* suspension roll rate d(right.z)/dt (left vs right wheel bump!) */
    float pitch_rate;     /* suspension pitch rate d(fwd.z)/dt (bumps, crests, brake dive, waves) */
} gta6_sample_t;

typedef struct {
    float impact_amp;     /* smooth half-sine crash thud amplitude (-1..+1) */
    float impact_t;       /* elapsed time in current crash thud (s) */
    float impact_cd;      /* cooldown before next crash thud (s) */
    float bump_amp;       /* decaying road/wave/landing suspension roll (0..1) */
    float bump_phase;     /* oscillation phase (rad) */
    float abs_phase;      /* subtle ABS hard-braking pulse phase (rad) */
    float filt_lat;       /* low-pass filtered lateral self-aligning torque (-1..+1) */
    float slow_roll;      /* slow body-roll baseline (subtracted to isolate sharp road bumps) */
    float slow_pitch;     /* slow pitch baseline (hills/braking subtracted to isolate potholes) */
    float pothole_amp;    /* brief single-pulse pothole/kerb thump (-1..+1) */
    float pothole_t;      /* elapsed time in current pothole pulse (s) */
    float slew_force;     /* slew-rate-limited output force (-1..+1) to prevent G29 gear rattle */
    float thermal_load;   /* 60s exponential RMS motor duty estimator (0..1) for thermal protection */
    float filt_rpm;       /* smoothed 0..1 tachometer level for flicker-free shift LEDs */
    int led_lit;          /* hysteresis-stabilized 0..5 LED count */
} ffb_synth_t;

typedef struct {
    int range_deg;
    int spring_pct;
    int damper_pct;
    uint8_t const_force;  /* 0x00..0xff, 0x80 = neutral */
    int const_active;     /* 1 = play Slot 0, 0 = stop Slot 0 */
    uint8_t led_mask;     /* 5-bit LED bitmask 0x00..0x1f */
    int thermal_pct;      /* 0..100 motor thermal RMS load estimator */
} ffb_output_t;

extern const char DEFAULT_FFB_CONF_TEXT[];

void ffb_conf_parse(const char *text, ffb_conf_t *out);
size_t ffb_conf_format(const ffb_conf_t *c, char *out, size_t cap);
const veh_profile_t *veh_profile_get(veh_class_t vclass);

/* Applies per-class steering lock, curve, pedal curves, and paddle overrides onto a copy of base. */
void veh_apply_preset_overrides(const wheel_preset *base, veh_class_t vclass, int use_vehicle_profile,
                                wheel_preset *out);
/* Maps G29 clutch pedal to handbrake (R1) in ground/water vehicles when enabled and unmapped in preset. */
void veh_apply_clutch_handbrake(const wheel_preset *base, veh_class_t vclass, int enable, wheel_preset *out);

/* Advances the 6-DOF FFB synthesizer by dt_s (typically 0.016..0.020 s). */
void ffb_synth_reset(ffb_synth_t *s);
void ffb_synth_step(ffb_synth_t *s, const ffb_conf_t *conf, veh_class_t vclass, int preset_range,
                    const gta6_sample_t *tel, uint16_t gas_u16, uint16_t brake_u16, uint16_t steer_u16,
                    float dt_s, ffb_output_t *out);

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
