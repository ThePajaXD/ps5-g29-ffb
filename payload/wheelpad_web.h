/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Live HTTP Web Tuning & Telemetry Dashboard for ps5-g29-ffb (port 26452).
 * Pure logic with zero socket calls so it can be unit-tested on the host. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "wheelpad_ffb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WHEELPAD_WEB_PORT 26452
#define WHEELPAD_WEB_MAX_REQ 4096
#define WHEELPAD_WEB_MAX_RESP 24576

typedef struct {
    char version[16];
    int wheel_connected;
    int ffb_native;
    char title[16];
    char preset[PRESET_NAME_LEN];
    char veh_name[24];
    int manual_mode;
    int foot_yielding;
    int tel_valid;
    int in_vehicle;
    uint32_t model_hash;
    float speed_kmh;
    float a_fwd;
    float a_lat;
    float a_up;
    float steer_deg;
    int gas_pct;
    int brake_pct;
    int clutch_pct;
    int r2;
    int l2;
    int handbrake_on;
    int range_deg;
    int spring_pct;
    int damper_pct;
    int const_pct;
    int thermal_pct;
    uint8_t led_mask;
    int reports_per_s;
    float lag_avg_ms;
    float lag_max_ms;
    unsigned tx_ok;
    ffb_conf_t conf;
} ffb_web_snap_t;

typedef int (*web_apply_conf_fn)(void *ctx, const ffb_conf_t *new_conf);

/* Handles one HTTP request and writes a complete HTTP/1.1 response into out.
 * Returns total response bytes written. */
size_t wheelpad_web_handle(const char *req, size_t req_len, const ffb_web_snap_t *snap,
                           web_apply_conf_fn apply_conf, void *ctx, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif
