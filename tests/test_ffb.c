/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host unit tests for ps5-g29-ffb: vehicle classifier, config parser, preset overrides,
 * 6-DOF FFB synthesizer, and Logitech G29 native 7-byte packet encoders. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../payload/wheelpad_ffb.h"

static void test_vehicle_table(void)
{
    uint8_t cls = 255;
    /* Known trailer hash verified live on PS5 */
    assert(gta6_classify_model(0x1644d1b5u, &cls) == VEH_MODE_HEAVY);
    assert(cls == 22);
    /* Known Super car (first entry in kVeh) -> Sport / Super (240 deg) */
    assert(gta6_classify_model(0x4ee74355u, &cls) == VEH_MODE_SPORT);
    assert(cls == 0);
    /* Unknown hash falls back safely to VEH_MODE_CAR */
    assert(gta6_classify_model(0xdeadbeefu, &cls) == VEH_MODE_CAR);
    assert(cls == 255);
    /* Verify sorted order & all 6 driving modes represented */
    int counts[VEH_MODE_COUNT] = {0};
    for (size_t i = 0; i < sizeof(GTA6_VEHICLES) / sizeof(GTA6_VEHICLES[0]); i++) {
        if (i > 0)
            assert(GTA6_VEHICLES[i - 1].hash < GTA6_VEHICLES[i].hash);
        assert(GTA6_VEHICLES[i].mode >= VEH_MODE_SPORT && GTA6_VEHICLES[i].mode < VEH_MODE_COUNT);
        counts[GTA6_VEHICLES[i].mode]++;
    }
    assert(counts[VEH_MODE_SPORT] >= 50);
    assert(counts[VEH_MODE_CAR] >= 80);
    assert(counts[VEH_MODE_HEAVY] >= 60);
    assert(counts[VEH_MODE_BIKE] >= 20);
    assert(counts[VEH_MODE_WATER] >= 20);
    assert(counts[VEH_MODE_AIR] >= 20);
    printf("PASS test_vehicle_table (327 hashes: sport=%d car=%d heavy=%d bike=%d water=%d air=%d)\n",
           counts[VEH_MODE_SPORT], counts[VEH_MODE_CAR], counts[VEH_MODE_HEAVY],
           counts[VEH_MODE_BIKE], counts[VEH_MODE_WATER], counts[VEH_MODE_AIR]);
}

static void test_conf_parser(void)
{
    ffb_conf_t c;
    ffb_conf_parse("# comment\nspring = 80\ndamper = 150\ngain = -5\neffects = 0\n"
                   "auto_vehicle = 1\nrange = 20\nleds = 0\ninvert_ffb = 1\n", &c);
    assert(c.spring == 80);
    assert(c.damper == 100); /* clamped */
    assert(c.gain == 0);     /* clamped */
    assert(c.effects == 0);
    assert(c.auto_vehicle == 1);
    assert(c.range == 40);   /* clamped min non-zero */
    assert(c.leds == 0);
    assert(c.invert_ffb == 1);

    ffb_conf_parse(DEFAULT_FFB_CONF_TEXT, &c);
    assert(c.spring == 55 && c.damper == 24 && c.gain == 72 && c.road == 65 && c.effects == 1 && c.auto_vehicle == 1 && c.range == 0);
    printf("PASS test_conf_parser\n");
}

static void test_preset_overrides(void)
{
    wheel_preset base, eff;
    preset_defaults(&base, "gta6");
    base.steer_range = 240;

    veh_apply_preset_overrides(&base, VEH_MODE_WATER, 1, &eff);
    assert(eff.steer_range == 120);
    assert(eff.steer_curve == 90);
    assert(eff.map[SRC_LEFT_PADDLE] == OUT_LS_UP);
    assert(eff.map[SRC_RIGHT_PADDLE] == OUT_LS_DOWN);
    assert(eff.map[SRC_L2_BUTTON] == PAD_L1);
    assert(eff.map[SRC_R2_BUTTON] == PAD_R1);
    /* Base preset untouched */
    assert(base.steer_range == 240);
    assert(base.map[SRC_LEFT_PADDLE] == PAD_L1);

    veh_apply_preset_overrides(&base, VEH_MODE_BIKE, 1, &eff);
    assert(eff.steer_range == 90);
    assert(eff.steer_curve == 85);

    veh_apply_preset_overrides(&base, VEH_MODE_HEAVY, 1, &eff);
    assert(eff.steer_range == 360);
    assert(eff.map[SRC_LEFT_PADDLE] == PAD_L1);
    printf("PASS test_preset_overrides\n");
}

static void test_ffb_synth(void)
{
    ffb_synth_t s;
    ffb_synth_reset(&s);
    ffb_conf_t c = FFB_CONF_DEFAULT;
    gta6_sample_t tel;
    ffb_output_t o;

    /* Stationary / on-foot with foot_yield=1 -> motors & LEDs completely silent */
    memset(&tel, 0, sizeof(tel));
    tel.valid = 1;
    tel.in_vehicle = 0;
    tel.mode = VEH_MODE_FOOT;
    ffb_synth_step(&s, &c, VEH_MODE_FOOT, 180, &tel, 50000, 32768, 0.02f, &o);
    assert(o.range_deg == 180);
    assert(o.spring_pct == 0 && o.damper_pct == 0 && o.led_mask == 0);
    assert(o.const_active == 0 && o.const_force == 0x80);

    /* With foot_yield=0 -> soft on-foot spring active */
    c.foot_yield = 0;
    ffb_synth_step(&s, &c, VEH_MODE_FOOT, 180, &tel, 0, 32768, 0.02f, &o);
    assert(o.spring_pct > 0 && o.spring_pct <= 20);
    c.foot_yield = 1;

    /* High-speed right cornering -> brisk caster spring + low inverse damper + LEFTWARD SAT (< 0x80) */
    tel.in_vehicle = 1;
    tel.mode = VEH_MODE_CAR;
    tel.speed_mps = 32.0f;
    tel.a_lat = 10.0f;
    tel.lat_vel = 4.0f;
    for (int i = 0; i < 15; i++)
        ffb_synth_step(&s, &c, VEH_MODE_CAR, 240, &tel, 50000, 40000, 0.02f, &o);
    assert(o.spring_pct >= 65 && o.spring_pct <= 80);
    assert(o.damper_pct <= 16); /* low rolling damper lets caster unwind freely! */
    assert(o.const_active == 1);
    assert(o.const_force < 0x70); /* strong profiled leftward SAT opposing right turn! */
    assert(o.led_mask > 0);
    uint8_t normal_force = o.const_force;

    /* Parked (0 km/h) -> light spring (real cars don't snap back parked) + heavy rubber tire scrub damper */
    tel.speed_mps = 0.0f;
    tel.a_lat = 0.0f;
    tel.lat_vel = 0.0f;
    ffb_synth_step(&s, &c, VEH_MODE_CAR, 240, &tel, 0, 40000, 0.02f, &o);
    assert(o.spring_pct <= 15);
    assert(o.damper_pct >= 30);

    /* Pothole / kerb right-wheel hit (0.12 rad/s roll transient -> crisp brief leftward tug, capped <= 20%) */
    ffb_synth_reset(&s);
    memset(&tel, 0, sizeof(tel));
    tel.valid = 1;
    tel.in_vehicle = 1;
    tel.mode = VEH_MODE_CAR;
    tel.speed_mps = 15.0f;
    tel.roll_rate = 0.12f;
    tel.pitch_rate = 0.05f;
    ffb_synth_step(&s, &c, VEH_MODE_CAR, 240, &tel, 30000, 32768, 0.02f, &o);
    assert(o.const_active == 1 && o.const_force < 0x80 && o.const_force >= 0x60);

    /* Restore high-speed cornering to test invert_ffb */
    ffb_synth_reset(&s);
    tel.speed_mps = 32.0f;
    tel.a_lat = 10.0f;
    tel.lat_vel = 4.0f;
    tel.roll_rate = 0.0f;
    c.invert_ffb = 1;
    for (int i = 0; i < 15; i++)
        ffb_synth_step(&s, &c, VEH_MODE_CAR, 240, &tel, 50000, 40000, 0.02f, &o);
    assert(o.const_force > 0x90);
    assert(abs((o.const_force - 128) + (normal_force - 128)) <= 6);
    c.invert_ffb = 0;

    /* Medium fender-bender (-14 m/s^2) triggers crisp gear-safe thump; hard crash capped <=72% */
    ffb_synth_reset(&s);
    memset(&tel, 0, sizeof(tel));
    tel.valid = 1;
    tel.in_vehicle = 1;
    tel.mode = VEH_MODE_CAR;
    tel.speed_mps = 14.0f;
    tel.a_fwd = -14.0f;
    tel.a_lat = 3.0f;
    for (int i = 0; i < 4; i++)
        ffb_synth_step(&s, &c, VEH_MODE_CAR, 240, &tel, 0, 32768, 0.02f, &o);
    assert(o.const_active == 1 && o.const_force < 0x76);

    tel.a_fwd = -40.0f;
    tel.a_lat = 20.0f;
    for (int i = 0; i < 5; i++)
        ffb_synth_step(&s, &c, VEH_MODE_CAR, 240, &tel, 0, 32768, 0.02f, &o);
    assert(o.const_active == 1);
    assert(o.const_force <= 222 && o.const_force >= 34);

    /* Jet Ski wave roll -> smooth low-amplitude suspension/wave feel (120 deg lock) */
    ffb_synth_reset(&s);
    memset(&tel, 0, sizeof(tel));
    tel.valid = 1;
    tel.in_vehicle = 1;
    tel.mode = VEH_MODE_WATER;
    tel.speed_mps = 18.0f;
    tel.a_up = 14.0f;
    for (int i = 0; i < 3; i++)
        ffb_synth_step(&s, &c, VEH_MODE_WATER, 120, &tel, 40000, 32768, 0.02f, &o);
    assert(o.range_deg == 120);
    assert(o.const_active == 1 && o.const_force != 0x80);
    printf("PASS test_ffb_synth\n");
}

static void test_g29_encoders(void)
{
    uint8_t cmd[7], on[7];
    g29_encode_range(cmd, 240);
    assert(cmd[0] == 0xf8 && cmd[1] == 0x81 && cmd[2] == 240 && cmd[3] == 0);
    g29_encode_range(cmd, 360);
    assert(cmd[2] == (360 & 0xff) && cmd[3] == (360 >> 8));

    g29_encode_autocenter(cmd, on, 45);
    assert(cmd[0] == 0xfe && cmd[1] == 0x0d && cmd[2] == 4 && cmd[4] == 86);
    assert(on[0] == 0x14);

    g29_encode_constant(cmd, 0x9a, 0);
    assert(cmd[0] == 0x11 && cmd[1] == 0x00 && cmd[2] == 0x9a);
    g29_encode_constant(cmd, 0x60, 1);
    assert(cmd[0] == 0x1c && cmd[1] == 0x00 && cmd[2] == 0x60);
    g29_encode_constant_stop(cmd);
    assert(cmd[0] == 0x13);

    g29_encode_damper(cmd, 25, 0);
    assert(cmd[0] == 0x21 && cmd[1] == 0x0c && cmd[2] >= 1 && cmd[6] >= 16);
    g29_encode_damper(cmd, 50, 1);
    assert(cmd[0] == 0x2c && cmd[1] == 0x0c);
    g29_encode_damper_stop(cmd);
    assert(cmd[0] == 0x23);

    g29_encode_leds(cmd, 0x1f);
    assert(cmd[0] == 0xf8 && cmd[1] == 0x12 && cmd[2] == 0x1f && cmd[6] == 0x01);
    printf("PASS test_g29_encoders\n");
}

int main(void)
{
    test_vehicle_table();
    test_conf_parser();
    test_preset_overrides();
    test_ffb_synth();
    test_g29_encoders();
    printf("ALL TESTS PASSED\n");
    return 0;
}
