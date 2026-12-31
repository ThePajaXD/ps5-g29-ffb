/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "gta6_telemetry.h"

#include <math.h>
#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include <string.h>

/* GTA VI PPSA38500 01.002.001 static runtime addresses (eboot base 0x400000, no ASLR).
 * Verified live on FW 13.60 via read-only mdbg_copyout(). */
#define GTA6_LOCAL_PED_PTR   0x0e0dbcb0ull
#define GTA6_ECS_MULT_ADDR   0x0e0ece4cull /* u32 stride multiplier for ped->vehicle ECS component */
#define GTA6_ECS_IDXTBL_ADDR 0x0e0ece58ull /* u16* index lookup table */
#define GTA6_ECS_HDR_ADDR    0x0e0ece68ull /* component storage header (+0x470 base, +0x478 stride) */
#define GTA6_ECS_COMP_ID     71u
#define GTA6_PED_TYPE_MASK   0x003e0000u
#define GTA6_PED_TYPE_VAL    0x00060000u
#define GTA6_PED_IDX_MASK    0x0001ffffu

static int valid_ptr(uint64_t p)
{
    return p >= 0x100000ull && p < 0x7fffffffffff0000ull;
}

static int rd_mem(pid_t pid, uint64_t addr, void *buf, size_t len)
{
    if (!valid_ptr(addr))
        return -1;
    return mdbg_copyout(pid, (intptr_t)addr, buf, len) == 0 ? 0 : -1;
}

void gta6_tel_init(gta6_tel_ctx_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->pid = -1;
}

void gta6_tel_reset_kinematics(gta6_tel_ctx_t *ctx)
{
    ctx->have_prev = 0;
    ctx->have_vel = 0;
    ctx->vx = ctx->vy = ctx->vz = 0.0f;
    ctx->stall_ticks = 0;
}

int gta6_tel_poll(gta6_tel_ctx_t *ctx, pid_t game_pid, uint64_t now_us, gta6_sample_t *out)
{
    memset(out, 0, sizeof(*out));
    out->mode = VEH_MODE_FOOT;
    out->gta_class = 255u;

    if (game_pid <= 1) {
        ctx->pid = -1;
        ctx->last_veh = 0;
        gta6_tel_reset_kinematics(ctx);
        return 0;
    }
    if (game_pid != ctx->pid) {
        ctx->pid = game_pid;
        ctx->last_veh = 0;
        gta6_tel_reset_kinematics(ctx);
    }

    uint64_t local_ped = 0;
    if (rd_mem(game_pid, GTA6_LOCAL_PED_PTR, &local_ped, 8) != 0 || !valid_ptr(local_ped))
        return 0;

    uint32_t ped_id = 0;
    if (rd_mem(game_pid, local_ped + 0x9c, &ped_id, 4) != 0)
        return 0;
    if ((ped_id & GTA6_PED_TYPE_MASK) != GTA6_PED_TYPE_VAL)
        return 0;

    uint32_t mult = 0;
    uint64_t idx_tbl = 0, hdr = 0;
    if (rd_mem(game_pid, GTA6_ECS_MULT_ADDR, &mult, 4) != 0 || !mult || mult > 512)
        return 0;
    if (rd_mem(game_pid, GTA6_ECS_IDXTBL_ADDR, &idx_tbl, 8) != 0 || !valid_ptr(idx_tbl))
        return 0;
    if (rd_mem(game_pid, GTA6_ECS_HDR_ADDR, &hdr, 8) != 0 || !valid_ptr(hdr))
        return 0;

    uint16_t slot = 0xffffu;
    const uint64_t idx = (uint64_t)(ped_id & GTA6_PED_IDX_MASK) * (uint64_t)mult + GTA6_ECS_COMP_ID;
    if (rd_mem(game_pid, idx_tbl + idx * 2ull, &slot, 2) != 0)
        return 0;

    out->valid = 1;
    if (slot == 0xffffu) {
        ctx->last_veh = 0;
        gta6_tel_reset_kinematics(ctx);
        return 1;
    }

    uint64_t comp_base = 0, comp_stride = 0;
    if (rd_mem(game_pid, hdr + 1136ull, &comp_base, 8) != 0 ||
        rd_mem(game_pid, hdr + 1144ull, &comp_stride, 8) != 0 ||
        !valid_ptr(comp_base) || comp_stride < 0x900 || comp_stride > 0x10000) {
        return 1;
    }

    const uint64_t comp = comp_base + (uint64_t)slot * comp_stride;
    uint32_t flags = 0;
    if (rd_mem(game_pid, comp + 0x10, &flags, 4) != 0)
        return 1;

    uint64_t veh = 0;
    if (flags & 0x20u)
        (void)rd_mem(game_pid, comp + 0x8a8, &veh, 8);
    else if (flags & 0x800u)
        (void)rd_mem(game_pid, comp + 0x8f8, &veh, 8);

    if (!valid_ptr(veh)) {
        ctx->last_veh = 0;
        gta6_tel_reset_kinematics(ctx);
        return 1;
    }

    uint8_t ve[0x80];
    if (rd_mem(game_pid, veh, ve, sizeof(ve)) != 0 || (ve[0x30] & 0xfeu) != 2u) {
        ctx->last_veh = 0;
        gta6_tel_reset_kinematics(ctx);
        return 1;
    }

    out->in_vehicle = 1;
    uint64_t mh = 0;
    memcpy(&mh, ve + 0x20, 8);
    if (valid_ptr(mh))
        (void)rd_mem(game_pid, mh + 0x68, &out->model_hash, 4);
    out->mode = gta6_classify_model(out->model_hash, &out->gta_class);

    /* World position & orthonormal basis (right=+0x40, forward=+0x50, up=+0x60, pos=+0x70, sector=+0x7c) */
    float m[16];
    memcpy(m, ve + 0x40, sizeof(m));
    int16_t sx = 0, sy = 0;
    memcpy(&sx, ve + 0x7c, 2);
    memcpy(&sy, ve + 0x7e, 2);
    const float px = (float)sx * 32.0f + m[12];
    const float py = (float)sy * 32.0f + m[13];
    const float pz = m[14];
    const float rx = m[0], ry = m[1], rz = m[2];
    const float fx = m[4], fy = m[5], fz = m[6];
    const float ux = m[8], uy = m[9], uz = m[10];
    const float yaw = atan2f(fy, fx);

    if (veh != ctx->last_veh) {
        ctx->last_veh = veh;
        gta6_tel_reset_kinematics(ctx);
    }

    if (ctx->have_prev) {
        const float dt = (float)(now_us - ctx->prev_us) * 1e-6f;
        const float dx = px - ctx->px;
        const float dy = py - ctx->py;
        const float dz = pz - ctx->pz;
        const float d2 = dx * dx + dy * dy + dz * dz;

        if (dt <= 0.002f || dt > 0.25f || d2 > 225.0f) {
            /* Teleport, cutscene, or stale sample: reset cleanly to avoid FFB spike */
            gta6_tel_reset_kinematics(ctx);
        } else if (d2 < 1e-10f) {
            /* Same frame (e.g. game at 45 FPS polled at 60 Hz) or paused */
            if (++ctx->stall_ticks >= 5) {
                ctx->vx *= 0.5f;
                ctx->vy *= 0.5f;
                ctx->vz *= 0.5f;
            }
            out->speed_mps = ctx->vx * fx + ctx->vy * fy + ctx->vz * fz;
            out->lat_vel = ctx->vx * rx + ctx->vy * ry + ctx->vz * rz;
            return 1;
        } else {
            ctx->stall_ticks = 0;
            const float ivx = dx / dt;
            const float ivy = dy / dt;
            const float ivz = dz / dt;

            if (ctx->have_vel) {
                const float ax = (ivx - ctx->vx) / dt;
                const float ay = (ivy - ctx->vy) / dt;
                const float az = (ivz - ctx->vz) / dt;
                out->a_fwd = ax * fx + ay * fy + az * fz;
                out->a_lat = ax * rx + ay * ry + az * rz;
                out->a_up = ax * ux + ay * uy + az * uz;
                /* Exponential velocity smoothing to damp frame-pacing variance */
                ctx->vx += (ivx - ctx->vx) * 0.45f;
                ctx->vy += (ivy - ctx->vy) * 0.45f;
                ctx->vz += (ivz - ctx->vz) * 0.45f;
            } else {
                ctx->vx = ivx;
                ctx->vy = ivy;
                ctx->vz = ivz;
                ctx->have_vel = 1;
            }

            float dyaw = yaw - ctx->prev_yaw;
            while (dyaw > 3.14159265f) dyaw -= 6.2831853f;
            while (dyaw < -3.14159265f) dyaw += 6.2831853f;
            out->yaw_rate = dyaw / dt;
            out->speed_mps = ctx->vx * fx + ctx->vy * fy + ctx->vz * fz;
            out->lat_vel = ctx->vx * rx + ctx->vy * ry + ctx->vz * rz;
        }
    }

    ctx->px = px;
    ctx->py = py;
    ctx->pz = pz;
    ctx->prev_yaw = yaw;
    ctx->prev_us = now_us;
    ctx->have_prev = 1;
    return 1;
}
