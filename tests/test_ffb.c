/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host unit tests for ps5-g29-ffb v0.3.0:
 *   - All 24 GTA VI classes + 327 vehicle model hashes + special model overrides
 *   - Config parser & clamping
 *   - Per-class steering, pedal curves (gas_curve, brake_curve, pedal_dead) & paddle overrides
 *   - 6-DOF FFB synthesizer (caster, inverse damper, SAT, understeer, potholes, ABS, collisions, foot_yield)
 *   - Logitech G29 native 7-byte packet encoders */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../payload/wheelpad_ctl.h"
#include "../payload/wheelpad_ffb.h"
#include "../payload/wheelpad_web.h"

static void test_all_24_classes_and_327_models(void)
{
    uint8_t cls = 255;
    /* Verified live hashes & surgical overrides */
    assert(gta6_classify_model(0x4ee74355u, &cls) == VEH_CLASS_SUPER && cls == 0);
    assert(gta6_classify_model(0xc2974024u, &cls) == VEH_CLASS_BOATS && cls == 13);
    assert(gta6_classify_model(0x1644d1b5u, &cls) == VEH_CLASS_TRAILERS && cls == 22);
    assert(gta6_classify_model(0xa9cd7aa5u, &cls) == VEH_CLASS_BICYCLES && cls == 12); /* Mobility Scooter override */
    assert(gta6_classify_model(0xd09e6bcdu, &cls) == VEH_CLASS_VANS && cls == 10);     /* Ambulance 2 override */
    /* Unknown hash falls back safely to VEH_CLASS_SEDANS */
    assert(gta6_classify_model(0xdeadbeefu, &cls) == VEH_CLASS_SEDANS && cls == 255);

    /* Verify all 327 entries are strictly sorted and cover all 24 classes (0..23) */
    int counts[VEH_CLASS_COUNT] = {0};
    const size_t n = sizeof(GTA6_VEHICLES) / sizeof(GTA6_VEHICLES[0]);
    assert(n == 327);
    for (size_t i = 0; i < n; i++) {
        if (i > 0)
            assert(GTA6_VEHICLES[i - 1].hash < GTA6_VEHICLES[i].hash);
        assert(GTA6_VEHICLES[i].gta_class < VEH_CLASS_FOOT);
        counts[GTA6_VEHICLES[i].gta_class]++;
    }
    for (int c = 0; c < VEH_CLASS_FOOT; c++) {
        assert(counts[c] > 0);
        const veh_profile_t *vp = veh_profile_get((veh_class_t)c);
        assert(vp->name != NULL && vp->name[0] != 0);
        assert(vp->range_deg >= 80 && vp->range_deg <= 400);
        assert(vp->gas_curve >= 80 && vp->gas_curve <= 140);
        assert(vp->brake_curve >= 80 && vp->brake_curve <= 115);
        assert(vp->damper_park >= vp->damper_roll);
        assert(vp->rpm_top_mps >= 12.0f);
    }
    printf("PASS test_all_24_classes_and_327_models (24/24 classes, 327/327 hashes verified)\n");
}

static void test_conf_parser(void)
{
    ffb_conf_t c;
    ffb_conf_parse("# comment\nspring = 80\ndamper = 150\ngain = -5\nroad = 999\neffects = 0\n"
                   "auto_vehicle = 1\nrange = 20\nleds = 0\ninvert_ffb = 1\nfoot_yield = 0\n", &c);
    assert(c.spring == 80 && c.damper == 100 && c.gain == 0 && c.road == 100);
    assert(c.effects == 0 && c.auto_vehicle == 1 && c.range == 40 && c.leds == 0 && c.invert_ffb == 1 && c.foot_yield == 0);

    ffb_conf_parse(DEFAULT_FFB_CONF_TEXT, &c);
    assert(c.spring == 42 && c.damper == 20 && c.gain == 52 && c.road == 50 &&
           c.safe_mode == 1 && c.foot_yield == 1 && c.clutch_handbrake == 1);

    /* Round-trip ffb_conf_format -> ffb_conf_parse */
    char fmt[1024];
    c.spring = 34;
    c.clutch_handbrake = 0;
    c.range = 270;
    assert(ffb_conf_format(&c, fmt, sizeof(fmt)) > 80);
    ffb_conf_t c2;
    ffb_conf_parse(fmt, &c2);
    assert(c2.spring == 34 && c2.clutch_handbrake == 0 && c2.range == 270 && c2.safe_mode == 1);
    printf("PASS test_conf_parser\n");
}

static void test_pedal_curves_and_overrides(void)
{
    wheel_preset base, eff;
    preset_defaults(&base, "gta6");
    base.gas_full = 78;
    base.brake_full = 80;
    base.pedal_dead = 3;

    /* Resting foot (2% pedal) must output 0 due to 3% pedal_dead */
    wheel_input in;
    memset(&in, 0, sizeof(in));
    in.steer = 32768;
    in.pedal[0] = 1000; /* ~1.5% */
    in.pedal[1] = 1000;
    pad_state s;
    veh_apply_preset_overrides(&base, VEH_CLASS_MUSCLE, 1, &eff);
    assert(eff.steer_range == 250 && eff.gas_curve == 135 && eff.brake_curve == 92);
    wheel_map(&in, &eff, &s);
    assert(s.r2 == 0 && s.l2 == 0);

    /* Half throttle on Muscle (gas_curve=135) must be smoother (<128) than Truck (gas_curve=90, >128) */
    in.pedal[0] = (uint16_t)(0.40 * 65535); /* ~51% of gas_full=78 */
    wheel_map(&in, &eff, &s);
    uint8_t muscle_r2 = s.r2;

    veh_apply_preset_overrides(&base, VEH_CLASS_TRUCKS, 1, &eff);
    assert(eff.steer_range == 380 && eff.gas_curve == 90 && eff.brake_curve == 108);
    wheel_map(&in, &eff, &s);
    uint8_t truck_r2 = s.r2;
    assert(muscle_r2 < truck_r2);

    /* Half brake on Super (brake_curve=84) bites sharper than Bus (brake_curve=110) */
    in.pedal[1] = (uint16_t)(0.42 * 65535);
    veh_apply_preset_overrides(&base, VEH_CLASS_SUPER, 1, &eff);
    assert(eff.steer_range == 220 && eff.brake_curve == 84);
    wheel_map(&in, &eff, &s);
    uint8_t super_l2 = s.l2;

    veh_apply_preset_overrides(&base, VEH_CLASS_BUSES, 1, &eff);
    assert(eff.steer_range == 400 && eff.brake_curve == 110);
    wheel_map(&in, &eff, &s);
    uint8_t bus_l2 = s.l2;
    assert(super_l2 > bus_l2);

    /* Full pedal at 78% gas / 80% brake MUST hit exact 255/255 */
    in.pedal[0] = (uint16_t)(0.78 * 65535 + 100);
    in.pedal[1] = (uint16_t)(0.80 * 65535 + 100);
    wheel_map(&in, &eff, &s);
    assert(s.r2 == 255 && s.l2 == 255);

    /* Motorcycle = 90 deg + paddles lean, Boat = 115 deg, Helicopter = 140 deg, Plane = 160 deg */
    veh_apply_preset_overrides(&base, VEH_CLASS_MOTORCYCLES, 1, &eff);
    assert(eff.steer_range == 90 && eff.map[SRC_LEFT_PADDLE] == OUT_LS_UP);
    veh_apply_preset_overrides(&base, VEH_CLASS_BOATS, 1, &eff);
    assert(eff.steer_range == 115 && eff.map[SRC_RIGHT_PADDLE] == OUT_LS_DOWN);
    veh_apply_preset_overrides(&base, VEH_CLASS_HELICOPTERS, 1, &eff);
    assert(eff.steer_range == 140 && eff.map[SRC_L2_BUTTON] == PAD_L1);
    veh_apply_preset_overrides(&base, VEH_CLASS_PLANES, 1, &eff);
    assert(eff.steer_range == 160 && eff.map[SRC_R2_BUTTON] == PAD_R1);

    /* Clutch-as-handbrake (R1): active in cars/bikes at >=30%, off in planes & on foot */
    veh_apply_preset_overrides(&base, VEH_CLASS_MUSCLE, 1, &eff);
    veh_apply_clutch_handbrake(&base, VEH_CLASS_MUSCLE, 1, &eff);
    assert(eff.map[SRC_CLUTCH] == PAD_R1);
    in.pedal[0] = 0;
    in.pedal[1] = 0;
    in.pedal[2] = (uint16_t)(0.45 * 65535);
    wheel_map(&in, &eff, &s);
    assert((s.buttons & PAD_R1) != 0);
    veh_apply_preset_overrides(&base, VEH_CLASS_PLANES, 1, &eff);
    veh_apply_clutch_handbrake(&base, VEH_CLASS_PLANES, 1, &eff);
    assert(eff.map[SRC_CLUTCH] == 0);
    printf("PASS test_pedal_curves_and_overrides (muscle_r2=%u < truck_r2=%u, super_l2=%u > bus_l2=%u, full=255)\n",
           muscle_r2, truck_r2, super_l2, bus_l2);
}

static void test_ffb_synth(void)
{
    ffb_synth_t s;
    ffb_synth_reset(&s);
    ffb_conf_t c = FFB_CONF_DEFAULT;
    gta6_sample_t tel;
    ffb_output_t o;

    /* On-foot with foot_yield=1 -> completely silent */
    memset(&tel, 0, sizeof(tel));
    tel.valid = 1;
    tel.in_vehicle = 0;
    tel.vclass = VEH_CLASS_FOOT;
    ffb_synth_step(&s, &c, VEH_CLASS_FOOT, 180, &tel, 50000, 0, 32768, 0.02f, &o);
    assert(o.spring_pct == 0 && o.damper_pct == 0 && o.led_mask == 0 && o.const_active == 0);

    /* Super car high-speed right cornering -> safe_mode caps spring <=48%, rolling damper <=14%, force <=46% */
    tel.in_vehicle = 1;
    tel.vclass = VEH_CLASS_SUPER;
    tel.speed_mps = 35.0f;
    tel.a_lat = 10.0f;
    tel.lat_vel = 4.0f;
    for (int i = 0; i < 15; i++)
        ffb_synth_step(&s, &c, VEH_CLASS_SUPER, 220, &tel, 50000, 0, 40000, 0.02f, &o);
    assert(o.range_deg == 220 && o.spring_pct >= 40 && o.spring_pct <= 48 && o.damper_pct <= 14);
    assert(o.const_active == 1 && o.const_force < 0x74 && o.const_force >= 69); /* <=46% safe_mode cap! */
    uint8_t normal_force = o.const_force;

    /* Parked (0 km/h) on Truck -> safe_mode caps damper <=32%, low parked spring <=18% */
    tel.vclass = VEH_CLASS_TRUCKS;
    tel.speed_mps = 0.0f;
    tel.a_lat = 0.0f;
    tel.lat_vel = 0.0f;
    ffb_synth_step(&s, &c, VEH_CLASS_TRUCKS, 380, &tel, 0, 0, 40000, 0.02f, &o);
    assert(o.spring_pct <= 18 && o.damper_pct >= 26 && o.damper_pct <= 32);

    /* Bicycle at 12 m/s (~43 km/h) lights 4-5 LEDs thanks to per-class rpm_top_mps=14.5 */
    ffb_synth_reset(&s);
    tel.vclass = VEH_CLASS_BICYCLES;
    tel.speed_mps = 12.5f;
    for (int i = 0; i < 20; i++)
        ffb_synth_step(&s, &c, VEH_CLASS_BICYCLES, 80, &tel, 60000, 0, 32768, 0.02f, &o);
    assert(o.range_deg == 80 && o.led_mask >= 0x0f);

    /* Panic braking ABS cue (brake > 70%, > 25 km/h, decel -8 m/s^2) */
    ffb_synth_reset(&s);
    tel.vclass = VEH_CLASS_SPORTS;
    tel.speed_mps = 22.0f;
    tel.a_fwd = -8.5f;
    tel.a_lat = 0.0f;
    ffb_synth_step(&s, &c, VEH_CLASS_SPORTS, 240, &tel, 0, 60000, 32768, 0.02f, &o);
    assert(o.const_active == 1);

    /* Invert FFB check */
    ffb_synth_reset(&s);
    memset(&tel, 0, sizeof(tel));
    tel.valid = 1;
    tel.in_vehicle = 1;
    tel.vclass = VEH_CLASS_SUPER;
    tel.speed_mps = 35.0f;
    tel.a_lat = 10.0f;
    tel.lat_vel = 4.0f;
    c.invert_ffb = 1;
    for (int i = 0; i < 15; i++)
        ffb_synth_step(&s, &c, VEH_CLASS_SUPER, 220, &tel, 50000, 0, 40000, 0.02f, &o);
    assert(o.const_force > 0x8c);
    assert(abs((o.const_force - 128) + (normal_force - 128)) <= 6);
    c.invert_ffb = 0;

    /* Medium collision (-14 m/s^2) & hard crash strictly capped <=46% in safe_mode */
    ffb_synth_reset(&s);
    tel.speed_mps = 14.0f;
    tel.a_fwd = -14.0f;
    tel.a_lat = 3.0f;
    for (int i = 0; i < 4; i++)
        ffb_synth_step(&s, &c, VEH_CLASS_SPORTS, 240, &tel, 0, 0, 32768, 0.02f, &o);
    assert(o.const_active == 1 && o.const_force < 0x7a);

    tel.a_fwd = -40.0f;
    tel.a_lat = 20.0f;
    for (int i = 0; i < 5; i++)
        ffb_synth_step(&s, &c, VEH_CLASS_SPORTS, 240, &tel, 0, 0, 32768, 0.02f, &o);
    assert(o.const_force <= 187 && o.const_force >= 69); /* <=46% motor/gear protection! */
    printf("PASS test_ffb_synth\n");
}

static void test_g29_encoders(void)
{
    uint8_t cmd[7], on[7];
    g29_encode_range(cmd, 90);
    assert(cmd[0] == 0xf8 && cmd[1] == 0x81 && cmd[2] == 90 && cmd[3] == 0);
    g29_encode_range(cmd, 400);
    assert(cmd[2] == (400 & 0xff) && cmd[3] == (400 >> 8));
    g29_encode_autocenter(cmd, on, 45);
    assert(cmd[0] == 0xfe && cmd[1] == 0x0d && cmd[2] == 4 && cmd[4] == 86 && on[0] == 0x14);
    g29_encode_constant(cmd, 0x9a, 0);
    assert(cmd[0] == 0x11 && cmd[2] == 0x9a);
    g29_encode_damper(cmd, 25, 0);
    assert(cmd[0] == 0x21 && cmd[1] == 0x0c);
    g29_encode_leds(cmd, 0x1f);
    assert(cmd[0] == 0xf8 && cmd[1] == 0x12 && cmd[2] == 0x1f && cmd[6] == 0x01);
    printf("PASS test_g29_encoders\n");
}

static int mock_apply_conf(void *ctx, const ffb_conf_t *c)
{
    *(ffb_conf_t *)ctx = *c;
    return 0;
}

static void test_web_dashboard(void)
{
    ffb_web_snap_t snap;
    memset(&snap, 0, sizeof(snap));
    snprintf(snap.version, sizeof(snap.version), "0.4.0");
    snap.wheel_connected = 1;
    snap.ffb_native = 1;
    snprintf(snap.title, sizeof(snap.title), "PPSA38500");
    snprintf(snap.preset, sizeof(snap.preset), "gta6");
    snprintf(snap.veh_name, sizeof(snap.veh_name), "Super");
    snap.speed_kmh = 182.5f;
    snap.range_deg = 220;
    snap.conf = FFB_CONF_DEFAULT;

    static char resp[WHEELPAD_WEB_MAX_RESP];
    const char *req_html = "GET / HTTP/1.1\r\nHost: ps5\r\n\r\n";
    size_t html_n = wheelpad_web_handle(req_html, strlen(req_html), &snap, NULL, NULL, resp, sizeof(resp));
    assert(html_n > 1000 && strstr(resp, "200 OK") && strstr(resp, "ps5-g29-ffb Cockpit"));

    const char *req_st = "GET /api/status HTTP/1.1\r\nHost: ps5\r\n\r\n";
    size_t n = wheelpad_web_handle(req_st, strlen(req_st), &snap, NULL, NULL, resp, sizeof(resp));
    assert(n > 100 && strstr(resp, "\"veh_name\":\"Super\"") && strstr(resp, "\"clutch_handbrake\":1"));

    ffb_conf_t saved = FFB_CONF_DEFAULT;
    const char *req_post = "POST /api/config HTTP/1.1\r\nHost: 10.30.172.188:26452\r\n"
                           "Origin: http://10.30.172.188:26452\r\nContent-Length: 42\r\n\r\n"
                           "spring=34&damper=14&gain=58&clutch_handbrake=0";
    n = wheelpad_web_handle(req_post, strlen(req_post), &snap, mock_apply_conf, &saved, resp, sizeof(resp));
    assert(n > 100 && strstr(resp, "200 OK") && strstr(resp, "Access-Control-Allow-Origin") == NULL &&
           saved.spring == 34 && saved.damper == 14 && saved.gain == 58 &&
           saved.clutch_handbrake == 0 && saved.safe_mode == 1);

    /* Disabling safe_mode without confirm_unsafe=1 must be rejected (24V 3A protection) */
    const char *req_unsafe = "POST /api/config HTTP/1.1\r\nHost: ps5:26452\r\nContent-Length: 22\r\n\r\n"
                             "safe_mode=0&spring=100";
    n = wheelpad_web_handle(req_unsafe, strlen(req_unsafe), &snap, mock_apply_conf, &saved, resp, sizeof(resp));
    assert(strstr(resp, "400 Bad Request") && strstr(resp, "confirm_unsafe") && saved.safe_mode == 1);

    /* Disabling safe_mode WITH confirm_unsafe=1 is accepted */
    const char *req_unsafe_ok = "POST /api/config HTTP/1.1\r\nHost: ps5:26452\r\nContent-Length: 28\r\n\r\n"
                                "safe_mode=0&confirm_unsafe=1";
    n = wheelpad_web_handle(req_unsafe_ok, strlen(req_unsafe_ok), &snap, mock_apply_conf, &saved, resp, sizeof(resp));
    assert(strstr(resp, "200 OK") && saved.safe_mode == 0);

    /* Cross-origin browser POST must be rejected with 403 Forbidden */
    const char *req_csrf = "POST /api/config HTTP/1.1\r\nHost: 10.30.172.188:26452\r\n"
                           "Origin: http://evil.example\r\nContent-Length: 9\r\n\r\nspring=99";
    n = wheelpad_web_handle(req_csrf, strlen(req_csrf), &snap, mock_apply_conf, &saved, resp, sizeof(resp));
    assert(strstr(resp, "403 Forbidden") != NULL);

    const char *req_404 = "GET /nope HTTP/1.1\r\nHost: ps5\r\n\r\n";
    n = wheelpad_web_handle(req_404, strlen(req_404), &snap, NULL, NULL, resp, sizeof(resp));
    assert(strstr(resp, "404 Not Found") != NULL);

    /* Malformed / truncated / overlong HTTP edge cases for ASan+UBSan */
    const char *req_bad = "POST /api/config HTTP/1.1\r\nHost: ps5\r\n\r\n";
    n = wheelpad_web_handle(req_bad, strlen(req_bad), &snap, mock_apply_conf, &saved, resp, sizeof(resp));
    assert(strstr(resp, "400 Bad Request") != NULL);

    n = wheelpad_web_handle("SHORT", 5, &snap, NULL, NULL, resp, sizeof(resp));
    assert(strstr(resp, "400 Bad Request") != NULL);

    /* Verify built-in racing presets (gt7, f1, racing) */
    assert(BUILTIN_PRESET_COUNT >= 6);
    printf("PASS test_web_dashboard (HTML=%zuB, API status/config, %zu built-in presets)\n", html_n,
           BUILTIN_PRESET_COUNT);
}

static int mock_ctl_read(void *ctx, const char *file, char *buf, size_t cap)
{
    (void)ctx;
    if (!strcmp(file, "presets/default.conf")) {
        int n = snprintf(buf, cap, "steer_range = 360\n");
        return n > 0 ? n : -1;
    }
    return -1;
}
static int mock_ctl_write(void *ctx, const char *file, const char *text) { (void)ctx; (void)file; (void)text; return 0; }
static int mock_ctl_remove(void *ctx, const char *file) { (void)ctx; (void)file; return 0; }
static int mock_ctl_list(void *ctx, char names[][PRESET_NAME_LEN], int max)
{
    (void)ctx;
    if (max < 1) return 0;
    snprintf(names[0], PRESET_NAME_LEN, "default");
    return 1;
}
static void mock_ctl_status(void *ctx, wheelpad_status *st)
{
    (void)ctx;
    memset(st, 0, sizeof(*st));
    st->wheel = 1;
    snprintf(st->title, sizeof(st->title), "PPSA38500");
    snprintf(st->active, sizeof(st->active), "gta6");
    snprintf(st->mode, sizeof(st->mode), "auto");
    st->in.steer = 32768;
}
static void mock_ctl_noop(void *ctx) { (void)ctx; }

static void test_ctl_protocol(void)
{
    const ctl_store store = {NULL, mock_ctl_read, mock_ctl_write, mock_ctl_remove, mock_ctl_list,
                             mock_ctl_status, mock_ctl_noop, mock_ctl_noop};
    char out[4096];
    size_t n = wheelpad_ctl_handle(&store, "STATUS\n", 7, out, sizeof(out));
    assert(n > 10 && strncmp(out, "OK\n", 3) == 0 && strstr(out, "title=PPSA38500"));

    n = wheelpad_ctl_handle(&store, "LIST\n", 5, out, sizeof(out));
    assert(n > 3 && strstr(out, "default\t") != NULL);

    /* Reject traversal / bad preset names & invalid title IDs */
    n = wheelpad_ctl_handle(&store, "GET ../secret\n", 14, out, sizeof(out));
    assert(strncmp(out, "ERR ", 4) == 0);
    n = wheelpad_ctl_handle(&store, "DELETE default\n", 15, out, sizeof(out));
    assert(strncmp(out, "ERR ", 4) == 0);
    n = wheelpad_ctl_handle(&store, "ASSIGN BADID default\n", 21, out, sizeof(out));
    assert(strncmp(out, "ERR ", 4) == 0);
    /* Embedded NUL byte must be rejected cleanly */
    const char nul_req[8] = {'S', 'T', 'A', '\0', 'T', 'U', 'S', '\n'};
    n = wheelpad_ctl_handle(&store, nul_req, sizeof(nul_req), out, sizeof(out));
    assert(strncmp(out, "ERR ", 4) == 0);
    printf("PASS test_ctl_protocol\n");
}

int main(void)
{
    test_all_24_classes_and_327_models();
    test_conf_parser();
    test_pedal_curves_and_overrides();
    test_ffb_synth();
    test_g29_encoders();
    test_web_dashboard();
    test_ctl_protocol();
    printf("ALL TESTS PASSED\n");
    return 0;
}
