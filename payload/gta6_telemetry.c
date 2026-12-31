/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "gta6_telemetry.h"

#include <math.h>
#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include <string.h>

/* GTA VI PPSA38500 01.002.001 static runtime addresses (eboot base 0x400000, no ASLR). */
#define GTA6_LOCAL_PED_PTR   0x0e0dbcb0ull
#define GTA6_ECS_MULT_ADDR   0x0e0ece4cull
#define GTA6_ECS_IDXTBL_ADDR 0x0e0ece58ull
#define GTA6_ECS_HDR_ADDR    0x0e0ece68ull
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
    ctx->pos_n = 0;
    ctx->pos_head = 0;
    ctx->vel_n = 0;
    ctx->vel_head = 0;
    ctx->have_pos = 0;
    ctx->sm_vx = ctx->sm_vy = ctx->sm_vz = 0.0f;
    ctx->sm_afwd = ctx->sm_alat = ctx->sm_aup = 0.0f;
    ctx->sm_yaw_rate = 0.0f;
    ctx->have_rot = 0;
    ctx->sm_roll_rate = 0.0f;
    ctx->sm_pitch_rate = 0.0f;
    ctx->stall_ticks = 0;
}

/* Find the oldest sample in a ring buffer whose age is closest to target_us (at least min_us old). */
static const gta6_pos_pt_t *find_pos_ref(const gta6_tel_ctx_t *ctx, uint64_t now_us, uint64_t min_us, uint64_t max_us)
{
    const gta6_pos_pt_t *best = NULL;
    for (int i = 1; i < ctx->pos_n; i++) {
        int idx = (ctx->pos_head - 1 - i + GTA6_HIST_N) % GTA6_HIST_N;
        const gta6_pos_pt_t *pt = &ctx->pos_h[idx];
        if (now_us <= pt->t_us)
            continue;
        const uint64_t age = now_us - pt->t_us;
        if (age > max_us)
            break;
        if (age >= min_us) {
            best = pt;
            break;
        }
    }
    return best;
}

static const gta6_vel_pt_t *find_vel_ref(const gta6_tel_ctx_t *ctx, uint64_t now_us, uint64_t min_us, uint64_t max_us)
{
    const gta6_vel_pt_t *best = NULL;
    for (int i = 1; i < ctx->vel_n; i++) {
        int idx = (ctx->vel_head - 1 - i + GTA6_HIST_N) % GTA6_HIST_N;
        const gta6_vel_pt_t *pt = &ctx->vel_h[idx];
        if (now_us <= pt->t_us)
            continue;
        const uint64_t age = now_us - pt->t_us;
        if (age > max_us)
            break;
        if (age >= min_us) {
            best = pt;
            break;
        }
    }
    return best;
}

int gta6_tel_poll(gta6_tel_ctx_t *ctx, pid_t game_pid, uint64_t now_us, gta6_sample_t *out)
{
    memset(out, 0, sizeof(*out));
    out->vclass = VEH_CLASS_FOOT;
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
    out->vclass = gta6_classify_model(out->model_hash, &out->gta_class);

    /* Right-handed world basis: right=+0x40, forward=+0x50, up=+0x60, pos=+0x70, sector=+0x7c */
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

    /* Build-mismatch / corrupt-memory guard: ensure coordinates are finite and the 3x3
     * orientation basis has unit-length axes before emitting any FFB kinematics. */
    const float rn2 = rx * rx + ry * ry + rz * rz;
    const float fn2 = fx * fx + fy * fy + fz * fz;
    const float un2 = ux * ux + uy * uy + uz * uz;
    if (!(fabsf(px) < 1e6f) || !(fabsf(py) < 1e6f) || !(fabsf(pz) < 1e5f) ||
        !(rn2 >= 0.80f && rn2 <= 1.20f) || !(fn2 >= 0.80f && fn2 <= 1.20f) ||
        !(un2 >= 0.80f && un2 <= 1.20f)) {
        out->in_vehicle = 0;
        out->vclass = VEH_CLASS_FOOT;
        ctx->last_veh = 0;
        gta6_tel_reset_kinematics(ctx);
        return 1;
    }
    const float yaw = atan2f(fy, fx);

    if (veh != ctx->last_veh) {
        ctx->last_veh = veh;
        gta6_tel_reset_kinematics(ctx);
    }

    if (ctx->have_pos) {
        const float dx = px - ctx->last_px;
        const float dy = py - ctx->last_py;
        const float dz = pz - ctx->last_pz;
        const float d2 = dx * dx + dy * dy + dz * dz;

        if (d2 > 225.0f) {
            /* Teleport / cutscene (>15 m in a single tick) */
            gta6_tel_reset_kinematics(ctx);
        } else if (d2 < 1e-8f) {
            /* Game frame hasn't stepped yet (45 FPS vs 50 Hz) or vehicle is paused/stopped */
            if (++ctx->stall_ticks >= 5) {
                ctx->sm_vx *= 0.65f;
                ctx->sm_vy *= 0.65f;
                ctx->sm_vz *= 0.65f;
                ctx->sm_afwd *= 0.60f;
                ctx->sm_alat *= 0.60f;
                ctx->sm_aup *= 0.60f;
                ctx->sm_yaw_rate *= 0.60f;
                ctx->sm_roll_rate *= 0.60f;
                ctx->sm_pitch_rate *= 0.60f;
            }
            out->speed_mps = ctx->sm_vx * fx + ctx->sm_vy * fy + ctx->sm_vz * fz;
            out->lat_vel = ctx->sm_vx * rx + ctx->sm_vy * ry + ctx->sm_vz * rz;
            out->a_fwd = ctx->sm_afwd;
            out->a_lat = ctx->sm_alat;
            out->a_up = ctx->sm_aup;
            out->yaw_rate = ctx->sm_yaw_rate;
            out->roll_rate = ctx->sm_roll_rate;
            out->pitch_rate = ctx->sm_pitch_rate;
            return 1;
        }
    }

    /* Direct suspension roll & pitch rate from 3x3 orientation matrix (zero position-aliasing!) */
    if (ctx->have_rot && now_us > ctx->last_rot_us) {
        const float rdt = (float)(now_us - ctx->last_rot_us) * 1e-6f;
        if (rdt >= 0.008f && rdt <= 0.15f) {
            const float rr = (rz - ctx->last_rz) / rdt;
            const float pr = (fz - ctx->last_fz) / rdt;
            ctx->sm_roll_rate += (rr - ctx->sm_roll_rate) * 0.45f;
            ctx->sm_pitch_rate += (pr - ctx->sm_pitch_rate) * 0.45f;
        }
    }
    ctx->last_rz = rz;
    ctx->last_fz = fz;
    ctx->last_rot_us = now_us;
    ctx->have_rot = 1;

    /* Record genuine updated game-frame position into sliding ring buffer */
    ctx->stall_ticks = 0;
    ctx->last_px = px;
    ctx->last_py = py;
    ctx->last_pz = pz;
    ctx->have_pos = 1;

    ctx->pos_h[ctx->pos_head] = (gta6_pos_pt_t){now_us, px, py, pz, yaw};
    ctx->pos_head = (ctx->pos_head + 1) % GTA6_HIST_N;
    if (ctx->pos_n < GTA6_HIST_N)
        ctx->pos_n++;

    /* Estimate velocity over a 100..260 ms baseline (eliminates 45 FPS vs 50 Hz phase aliasing!) */
    const gta6_pos_pt_t *pref = find_pos_ref(ctx, now_us, 100000u, 300000u);
    if (pref) {
        const float dt = (float)(now_us - pref->t_us) * 1e-6f;
        const float vx = (px - pref->x) / dt;
        const float vy = (py - pref->y) / dt;
        const float vz = (pz - pref->z) / dt;
        ctx->sm_vx += (vx - ctx->sm_vx) * 0.35f;
        ctx->sm_vy += (vy - ctx->sm_vy) * 0.35f;
        ctx->sm_vz += (vz - ctx->sm_vz) * 0.35f;

        float dyaw = yaw - pref->yaw;
        while (dyaw > 3.14159265f) dyaw -= 6.2831853f;
        while (dyaw < -3.14159265f) dyaw += 6.2831853f;
        ctx->sm_yaw_rate += ((dyaw / dt) - ctx->sm_yaw_rate) * 0.30f;

        ctx->vel_h[ctx->vel_head] = (gta6_vel_pt_t){now_us, ctx->sm_vx, ctx->sm_vy, ctx->sm_vz};
        ctx->vel_head = (ctx->vel_head + 1) % GTA6_HIST_N;
        if (ctx->vel_n < GTA6_HIST_N)
            ctx->vel_n++;

        /* Estimate true physical acceleration over a 120..300 ms baseline */
        const gta6_vel_pt_t *vref = find_vel_ref(ctx, now_us, 120000u, 350000u);
        if (vref) {
            const float adt = (float)(now_us - vref->t_us) * 1e-6f;
            const float ax = (ctx->sm_vx - vref->vx) / adt;
            const float ay = (ctx->sm_vy - vref->vy) / adt;
            const float az = (ctx->sm_vz - vref->vz) / adt;
            const float af = ax * fx + ay * fy + az * fz;
            const float al = ax * rx + ay * ry + az * rz;
            const float au = ax * ux + ay * uy + az * uz;
            ctx->sm_afwd += (af - ctx->sm_afwd) * 0.35f;
            ctx->sm_alat += (al - ctx->sm_alat) * 0.35f;
            ctx->sm_aup += (au - ctx->sm_aup) * 0.35f;
        }
    }

    out->speed_mps = ctx->sm_vx * fx + ctx->sm_vy * fy + ctx->sm_vz * fz;
    out->lat_vel = ctx->sm_vx * rx + ctx->sm_vy * ry + ctx->sm_vz * rz;
    out->a_fwd = ctx->sm_afwd;
    out->a_lat = ctx->sm_alat;
    out->a_up = ctx->sm_aup;
    out->yaw_rate = ctx->sm_yaw_rate;
    out->roll_rate = ctx->sm_roll_rate;
    out->pitch_rate = ctx->sm_pitch_rate;
    return 1;
}
