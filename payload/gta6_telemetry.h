/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 100% read-only GTA VI (PPSA38500 01.002.001) telemetry reader using mdbg_copyout().
 * Uses a sliding-window velocity & acceleration estimator over true changed game frames
 * so 45 FPS game pacing vs 50 Hz polling never produces aliasing spikes. */
#pragma once

#include <stdint.h>
#include <sys/types.h>

#include "wheelpad_ffb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GTA6_HIST_N 16

typedef struct {
    uint64_t t_us;
    float x, y, z;
    float yaw;
} gta6_pos_pt_t;

typedef struct {
    uint64_t t_us;
    float vx, vy, vz;
} gta6_vel_pt_t;

typedef struct {
    pid_t pid;
    uint64_t last_veh;
    gta6_pos_pt_t pos_h[GTA6_HIST_N];
    int pos_n;
    int pos_head;
    gta6_vel_pt_t vel_h[GTA6_HIST_N];
    int vel_n;
    int vel_head;
    float last_px, last_py, last_pz;
    int have_pos;
    float sm_vx, sm_vy, sm_vz;
    float sm_afwd, sm_alat, sm_aup;
    float sm_yaw_rate;
    float last_rz, last_fz;
    uint64_t last_rot_us;
    int have_rot;
    float sm_roll_rate, sm_pitch_rate;
    int stall_ticks;
} gta6_tel_ctx_t;

void gta6_tel_init(gta6_tel_ctx_t *ctx);
void gta6_tel_reset_kinematics(gta6_tel_ctx_t *ctx);

/* Polls GTA VI vehicle & 6-DOF kinematics purely read-only. Returns 1 if out->valid == 1. */
int gta6_tel_poll(gta6_tel_ctx_t *ctx, pid_t game_pid, uint64_t now_us, gta6_sample_t *out);

#ifdef __cplusplus
}
#endif
