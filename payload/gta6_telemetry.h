/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 100% read-only GTA VI (PPSA38500 01.002.001) telemetry reader using mdbg_copyout().
 * Never writes a single byte into game memory and requires no ps5debug daemon. */
#pragma once

#include <stdint.h>
#include <sys/types.h>

#include "wheelpad_ffb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    pid_t pid;
    uint64_t last_veh;
    int have_prev;
    uint64_t prev_us;
    float px, py, pz;
    float vx, vy, vz;
    float prev_yaw;
    int have_vel;
    int stall_ticks;
} gta6_tel_ctx_t;

void gta6_tel_init(gta6_tel_ctx_t *ctx);
void gta6_tel_reset_kinematics(gta6_tel_ctx_t *ctx);

/* Polls GTA VI vehicle & 6-DOF kinematics purely read-only. Returns 1 if out->valid == 1. */
int gta6_tel_poll(gta6_tel_ctx_t *ctx, pid_t game_pid, uint64_t now_us, gta6_sample_t *out);

#ifdef __cplusplus
}
#endif
