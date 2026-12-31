/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WheelPad: makes a Logitech G29 show up as a DualSense, for the whole console.
 *
 * Reads the wheel over USB with exclusive access (the route wheelprobe-usb confirmed on 13.60) and feeds a
 * virtual DualSense registered through /dev/hid. It touches no game, no system process and not libScePad.
 * The only thing it looks at outside itself is which game is running (process list + sceKernelGetAppInfo,
 * read-only, as padscan does), to pick a preset.
 *
 * The /dev/hid interface (ioctls, descriptor, report layout) was found by FGG-XSense and is used here as
 * AnyController (GPL-3.0, tested by its author on 13.60) documents it.
 *
 * Files in /data/wheelprobe/:
 *   wheelpad.txt       log, with timing figures every 10 s while the wheel is connected
 *   wheelpad.conf      which preset (auto = by the running game) and how often the pad is updated
 *   presets/NAME.conf  one file per preset; edits apply within a second
 * The WheelPad app manages these through a control service on 127.0.0.1:WHEELPAD_CTL_PORT (loopback only; see
 * wheelpad_ctl.h).
 * To stop it: create /data/wheelprobe/stop. Sending the payload again replaces the running copy. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>

#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usbdi.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "gta6_telemetry.h"
#include "probe_common.h"
#include "wheelpad_ctl.h"
#include "wheelpad_ffb.h"
#include "wheelpad_map.h"
#include "wheelpad_web.h"

#define FFB_VERSION "0.4.1"

#define PID_FILE PROBE_DIR "/wheelpad.pid"
#define CONF_FILE PROBE_DIR "/wheelpad.conf"
#define FFB_CONF_FILE PROBE_DIR "/ffb.conf"
#define PRESET_DIR PROBE_DIR "/presets"
#define STOP_FILE PROBE_DIR "/stop"

#define SCAN_MS 1000         /* between looks for a wheel */
#define RETRY_MS 15000       /* after a failed open: each one resets the wheel, which may recalibrate */
#define KEEP_PAD_MS 10000    /* a wheel unplugged for less than this keeps its virtual pad */
#define HOUSEKEEPING_MS 1000 /* periodic in-memory telemetry/stats snapshot (0 FS syscalls in RT loop) */
#define STATS_MS 10000       /* timing line in the log */
#define TITLE_MS 1000        /* background game/file watcher cadence */
#define TEL_LOST_DEBOUNCE_US 1000000u /* keep vehicle range across transient loading/telemetry dips */
#define MAX_ERRORS 50        /* in a row */
#define MAX_PRESETS 16

static _Atomic int g_quit;

static void on_signal(int sig)
{
    (void)sig;
    atomic_store_explicit(&g_quit, 1, memory_order_relaxed);
}

/* Lock-protected async log & notification ring buffers so the 250 Hz / 100 Hz
 * real-time loop NEVER calls fopen/write/fsync/ShellUI IPC on the hot path. */
#define RT_LOG_SLOTS 16
#define RT_NOTIFY_SLOTS 4
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_rt_logs[RT_LOG_SLOTS][512];
static int g_rt_log_head, g_rt_log_tail;
static char g_rt_notifies[RT_NOTIFY_SLOTS][192];
static int g_rt_notify_head, g_rt_notify_tail;

static void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void rt_log(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0)
        return;
    pthread_mutex_lock(&g_log_lock);
    const int next = (g_rt_log_tail + 1) & (RT_LOG_SLOTS - 1);
    if (next != g_rt_log_head) {
        memcpy(g_rt_logs[g_rt_log_tail], buf, sizeof(buf));
        g_rt_log_tail = next;
    }
    pthread_mutex_unlock(&g_log_lock);
}

static void rt_notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void rt_notify(const char *fmt, ...)
{
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0)
        return;
    pthread_mutex_lock(&g_log_lock);
    const int next = (g_rt_notify_tail + 1) & (RT_NOTIFY_SLOTS - 1);
    if (next != g_rt_notify_head) {
        memcpy(g_rt_notifies[g_rt_notify_tail], buf, sizeof(buf));
        g_rt_notify_tail = next;
    }
    pthread_mutex_unlock(&g_log_lock);
}

static void drain_rt_messages(void)
{
    for (;;) {
        char lmsg[512];
        char nmsg[192];
        lmsg[0] = 0;
        nmsg[0] = 0;
        pthread_mutex_lock(&g_log_lock);
        if (g_rt_log_head != g_rt_log_tail) {
            memcpy(lmsg, g_rt_logs[g_rt_log_head], sizeof(lmsg));
            g_rt_log_head = (g_rt_log_head + 1) & (RT_LOG_SLOTS - 1);
        }
        if (g_rt_notify_head != g_rt_notify_tail) {
            memcpy(nmsg, g_rt_notifies[g_rt_notify_head], sizeof(nmsg));
            g_rt_notify_head = (g_rt_notify_head + 1) & (RT_NOTIFY_SLOTS - 1);
        }
        pthread_mutex_unlock(&g_log_lock);
        if (!lmsg[0] && !nmsg[0])
            break;
        if (lmsg[0])
            probe_log("%s", lmsg);
        if (nmsg[0])
            probe_notify("%s", nmsg);
    }
}

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* ---------------------------------------------------------------- virtual DualSense */

#define HID_ADD_DEVICE 0xC018482AUL
#define HID_INSERT_DATA 0x8018482CUL
#define HID_DEL_DEVICE 0x80104850UL
#define HID_CMD_ADD 3
#define HID_CMD_DEL 5
#define VDEV_USER 1 /* what AnyController registers under; the console then asks who is using it */

typedef struct {
    uint32_t cmd; /* HID_CMD_ADD, or the handle for an insert */
    uint32_t reserved;
    void *data; /* device descriptor, or vpad_report */
    void *out;  /* int32_t handle (add) */
} hid_request;

typedef struct {
    uint8_t cmd;
    uint8_t reserved[7];
    uint32_t handle;
    uint32_t reserved2;
} hid_del_request;

typedef struct {
    uint8_t reserved0[0x0c];
    uint32_t buttons; /* 0x0c */
    uint8_t lx, ly, rx, ry, l2, r2;
    uint8_t reserved1;
    uint8_t active; /* 0x17 */
    uint8_t reserved2[0x60];
    float orientation[4]; /* 0x78: x, y, z, w */
    uint8_t reserved3[0x18];
} vpad_report;

_Static_assert(sizeof(hid_request) == 24 && sizeof(hid_del_request) == 16, "ioctl sizes");
_Static_assert(sizeof(vpad_report) == 0xa0 && offsetof(vpad_report, active) == 0x17 &&
                   offsetof(vpad_report, orientation) == 0x78, "the kernel reads a 0xa0-byte report");

static int g_hid = -1;
static int32_t g_pad = -1;

static int vpad_add(void)
{
    uint8_t desc[168];
    memset(desc, 0, sizeof(desc));
    desc[0x00] = 3; /* DualSense */
    desc[0x1c] = VDEV_USER;
    desc[0x20] = 1; /* class: pad */
    int32_t handle = -1;
    hid_request q = {HID_CMD_ADD, 0, desc, &handle};
    if (ioctl(g_hid, HID_ADD_DEVICE, &q) != 0) {
        probe_log("pad: HID_ADD_DEVICE error %d\n", errno);
        return -1;
    }
    if (handle < 0) {
        probe_log("pad: HID_ADD_DEVICE gave handle %d\n", handle);
        return -1;
    }
    g_pad = handle;
    probe_log("pad: virtual DualSense added, handle %d\n", handle);
    return 0;
}

static int vpad_send(const pad_state *s)
{
    vpad_report r;
    memset(&r, 0, sizeof(r));
    r.buttons = s->buttons;
    r.lx = s->lx;
    r.ly = s->ly;
    r.rx = s->rx;
    r.ry = s->ry;
    r.l2 = s->l2;
    r.r2 = s->r2;
    r.active = 1;
    r.orientation[3] = 1.0f;
    hid_request q = {(uint32_t)g_pad, 0, &r, NULL};
    return ioctl(g_hid, HID_INSERT_DATA, &q) == 0 ? 0 : -errno;
}

/* A virtual pad outlives its payload, so this has to run on every way out. */
static void vpad_remove(void)
{
    if (g_pad < 0)
        return;
    const pad_state neutral = PAD_NEUTRAL;
    (void)vpad_send(&neutral);
    hid_del_request q;
    memset(&q, 0, sizeof(q));
    q.cmd = HID_CMD_DEL;
    q.handle = (uint32_t)g_pad;
    if (ioctl(g_hid, HID_DEL_DEVICE, &q) != 0)
        probe_log("pad: HID_DEL_DEVICE error %d (a restart clears the pad)\n", errno);
    else
        probe_log("pad: virtual DualSense removed\n");
    g_pad = -1;
}

/* ---------------------------------------------------------------- the wheel over USB */

/* G29 in PS4 mode (0xc260, EP 0x84, 64B report) or PS3 native mode (0xc24f, EP 0x81, 12B report).
 * If found in PS3 compat mode (0xc294, Driving Force EX), sends hid-lg4ff's two-report native switch
 * so the wheel re-enumerates as 0xc24f on the next scan. */
#define G29_VID 0x046d
#define G29_PID 0xc260
#define G29_PID_PS3 0xc24f
#define G29_PID_COMPAT 0xc294
#define G29_IFACE 0
#define G29_EP_IN 0x84
#define G29_EP_OUT_PS4 0x03
#define G29_EP_IN_PS3 0x81

static int g_usb = -1;
static uint16_t g_wheel_pid;
static uint8_t g_wheel_ep = G29_EP_IN;
static uint64_t g_ps4_switch_at;
static int g_ffb_hw_range = 900;
static ffb_conf_t g_ffb_conf = FFB_CONF_DEFAULT;
static int g_ffb_last_range = -1;
static int g_ffb_last_spring = -1;
static int g_ffb_last_damper = -1;
static int g_ffb_damper_running;
static int g_ffb_const_running;
static int g_ffb_last_const = -1;
static int g_ffb_last_led_mask = -1;
static unsigned g_ffb_tx_ok;
static int g_usb_errors;
static struct usb_fs_endpoint g_ep[2];
static uint8_t g_rx[G29_REPORT_LEN];
static void *g_frame[1] = {g_rx};
static uint32_t g_rx_len[1];
static uint8_t g_tx[8];
static void *g_tx_frame[1] = {g_tx};
static uint32_t g_tx_len[1];
static int g_tx_open;
static int g_tx_busy;
static uint8_t g_tx_q[16][7]; /* critical FIFO: range, spring, damper, stop */
static int g_tx_head, g_tx_tail;
static int g_tx_const_pending; /* latest-wins slot: 100 Hz constant-force never starves FIFO */
static uint8_t g_tx_const_cmd[7];
static int g_tx_led_pending; /* latest-wins slot: shift LEDs */
static uint8_t g_tx_led_cmd[7];
static int g_tx_ok_logged, g_tx_err_logged;

static void g29_tx_kick(void)
{
    if (g_usb < 0 || !g_tx_open || g_tx_busy)
        return;
    if (g_tx_head != g_tx_tail) {
        memcpy(g_tx, g_tx_q[g_tx_head], 7);
        g_tx_head = (g_tx_head + 1) & 15;
    } else if (g_tx_const_pending) {
        memcpy(g_tx, g_tx_const_cmd, 7);
        g_tx_const_pending = 0;
    } else if (g_tx_led_pending) {
        memcpy(g_tx, g_tx_led_cmd, 7);
        g_tx_led_pending = 0;
    } else {
        return;
    }
    g_tx_len[0] = 7;
    g_ep[1].status = -1;
    g_ep[1].flags = 0;
    struct usb_fs_start st;
    memset(&st, 0, sizeof(st));
    st.ep_index = 1;
    if (ioctl(g_usb, USB_FS_START, &st) == 0) {
        g_tx_busy = 1;
    } else if (g_tx_err_logged < 5) {
        g_tx_err_logged++;
        rt_log("ffb: USB_FS_START tx error %d\n", errno);
    }
}

static int g29_ffb_queue(const uint8_t cmd[7])
{
    if (g_usb < 0 || !g_tx_open)
        return -ENODEV;
    const int next = (g_tx_tail + 1) & 15;
    if (next == g_tx_head)
        return -ENOSPC;
    memcpy(g_tx_q[g_tx_tail], cmd, 7);
    g_tx_tail = next;
    g29_tx_kick();
    return 0;
}

static int g29_ffb_queue_const(const uint8_t cmd[7])
{
    if (g_usb < 0 || !g_tx_open)
        return -ENODEV;
    memcpy(g_tx_const_cmd, cmd, 7);
    g_tx_const_pending = 1;
    g29_tx_kick();
    return 0;
}

static int g29_ffb_queue_led(const uint8_t cmd[7])
{
    if (g_usb < 0 || !g_tx_open)
        return -ENODEV;
    memcpy(g_tx_led_cmd, cmd, 7);
    g_tx_led_pending = 1;
    g29_tx_kick();
    return 0;
}

static int g29_send_hid_out(int fd, uint8_t report_id, const uint8_t *cmd, size_t len)
{
    uint8_t buf[16];
    if (len > sizeof(buf))
        return -EINVAL;
    memcpy(buf, cmd, len);
    struct usb_ctl_request req;
    memset(&req, 0, sizeof(req));
    req.ucr_data = buf;
    req.ucr_request.bmRequestType = UT_WRITE_CLASS_INTERFACE; /* 0x21 */
    req.ucr_request.bRequest = 0x09;                          /* HID SET_REPORT */
    USETW(req.ucr_request.wValue, (uint16_t)(0x0200u | report_id));
    USETW(req.ucr_request.wIndex, G29_IFACE);
    USETW(req.ucr_request.wLength, (uint16_t)len);
    return ioctl(fd, USB_DO_REQUEST, &req) == 0 ? 0 : -errno;
}

static int g29_send_hid_out7(int fd, const uint8_t cmd[7])
{
    return g29_send_hid_out(fd, 0, cmd, 7);
}

static int g29_send_intr_out(int fd, uint8_t ep_out, const uint8_t *data, size_t len)
{
    uint8_t tx[16];
    if (len > sizeof(tx))
        return -EINVAL;
    memcpy(tx, data, len);
    struct usb_fs_endpoint ep[1];
    memset(ep, 0, sizeof(ep));
    void *frame[1] = {tx};
    uint32_t flen[1] = {(uint32_t)len};
    struct usb_fs_init init;
    memset(&init, 0, sizeof(init));
    init.pEndpoints = ep;
    init.ep_index_max = 1;
    struct usb_fs_open o;
    memset(&o, 0, sizeof(o));
    o.max_bufsize = (uint32_t)len;
    o.max_frames = 1;
    o.ep_no = ep_out;
    if (ioctl(fd, USB_FS_INIT, &init) != 0)
        return -errno;
    int rc = 0;
    if (ioctl(fd, USB_FS_OPEN, &o) != 0) {
        rc = -errno;
    } else {
        ep[0].ppBuffer = frame;
        ep[0].pLength = flen;
        ep[0].nFrames = 1;
        ep[0].timeout = 1000;
        struct usb_fs_start st;
        memset(&st, 0, sizeof(st));
        if (ioctl(fd, USB_FS_START, &st) != 0) {
            rc = -errno;
        } else {
            struct usb_fs_complete comp;
            memset(&comp, 0, sizeof(comp));
            for (int i = 0; i < 40; i++) {
                if (ioctl(fd, USB_FS_COMPLETE, &comp) == 0) {
                    rc = ep[0].status == 0 ? 0 : -1000 - ep[0].status;
                    break;
                }
                if (errno != EBUSY && errno != EINTR) {
                    rc = -errno;
                    break;
                }
                usleep(25000);
            }
        }
        struct usb_fs_close cl;
        memset(&cl, 0, sizeof(cl));
        (void)ioctl(fd, USB_FS_CLOSE, &cl);
    }
    struct usb_fs_uninit un;
    memset(&un, 0, sizeof(un));
    (void)ioctl(fd, USB_FS_UNINIT, &un);
    return rc;
}

static void g29_switch_ps4_to_native(int fd, const char *path)
{
    static const uint8_t pkt_rev[8] = {0x30, 0xf8, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t pkt_sw[8] = {0x30, 0xf8, 0x09, 0x05, 0x01, 0x01, 0x00, 0x00};
    int iface = G29_IFACE;
    if (ioctl(fd, USB_IFACE_DRIVER_ACTIVE, &iface) == 0) {
        iface = G29_IFACE;
        (void)ioctl(fd, USB_IFACE_DRIVER_DETACH, &iface);
    }
    int r1 = g29_send_intr_out(fd, G29_EP_OUT_PS4, pkt_rev, sizeof(pkt_rev));
    usleep(30000);
    int r2 = g29_send_intr_out(fd, G29_EP_OUT_PS4, pkt_sw, sizeof(pkt_sw));
    if (r2 != 0) {
        int c1 = g29_send_hid_out(fd, 0x30, pkt_rev, sizeof(pkt_rev));
        usleep(30000);
        int c2 = g29_send_hid_out(fd, 0x30, pkt_sw, sizeof(pkt_sw));
        probe_log("wheel: G29 PS4 (0xc260) at %s -> switch to native FFB 0xc24f (intr=%d,%d ctl=%d,%d)\n",
                  path, r1, r2, c1, c2);
    } else {
        probe_log("wheel: G29 PS4 (0xc260) at %s -> switch to native FFB 0xc24f (intr=%d,%d)\n", path, r1, r2);
    }
}

static void g29_ffb_set_range(int deg)
{
    uint8_t cmd[7];
    g29_encode_range(cmd, deg);
    const int rc = g29_ffb_queue(cmd);
    if (rc == 0) {
        g_ffb_hw_range = deg < 40 ? 40 : (deg > 900 ? 900 : deg);
        g_ffb_last_range = g_ffb_hw_range;
    }
    rt_log("ffb: set hardware range %d deg (rc=%d)\n", deg, rc);
}

static void g29_ffb_set_spring(int pct, int log_it)
{
    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    if (pct == 0) {
        uint8_t off[7];
        g29_encode_autocenter_off(off);
        const int rc = g29_ffb_queue(off);
        g_ffb_last_spring = 0;
        if (log_it)
            rt_log("ffb: autocenter spring OFF (rc=%d)\n", rc);
        return;
    }
    uint8_t set_cmd[7], on_cmd[7];
    g29_encode_autocenter(set_cmd, on_cmd, pct);
    const int r1 = g29_ffb_queue(set_cmd);
    const int r2 = g29_ffb_queue(on_cmd);
    g_ffb_last_spring = pct;
    if (log_it)
        rt_log("ffb: autocenter spring %d%% (k=%u clip=%u rc=%d,%d)\n", pct, set_cmd[2], set_cmd[4], r1, r2);
}

static void g29_ffb_set_damper(int pct)
{
    if (pct <= 0) {
        if (g_ffb_damper_running) {
            uint8_t cmd[7];
            g29_encode_damper_stop(cmd);
            (void)g29_ffb_queue(cmd);
            g_ffb_damper_running = 0;
        }
        g_ffb_last_damper = 0;
        return;
    }
    uint8_t cmd[7];
    g29_encode_damper(cmd, pct, g_ffb_damper_running);
    if (g29_ffb_queue(cmd) == 0) {
        g_ffb_damper_running = 1;
        g_ffb_last_damper = pct;
    }
}

static void g29_ffb_set_constant(uint8_t force, int active)
{
    if (!active) {
        g_tx_const_pending = 0;
        if (g_ffb_const_running) {
            uint8_t cmd[7];
            g29_encode_constant_stop(cmd);
            (void)g29_ffb_queue(cmd);
            g_ffb_const_running = 0;
            g_ffb_last_const = -1;
        }
        return;
    }
    if (g_ffb_const_running && g_ffb_last_const == (int)force)
        return;
    uint8_t cmd[7];
    g29_encode_constant(cmd, force, g_ffb_const_running);
    if (g29_ffb_queue_const(cmd) == 0) {
        g_ffb_const_running = 1;
        g_ffb_last_const = (int)force;
    }
}

static void g29_ffb_set_leds(uint8_t mask)
{
    mask &= 0x1fu;
    if ((int)mask == g_ffb_last_led_mask)
        return;
    uint8_t cmd[7];
    g29_encode_leds(cmd, mask);
    if (g29_ffb_queue_led(cmd) == 0)
        g_ffb_last_led_mask = (int)mask;
}

static void g29_switch_compat_to_native(int fd, const char *path)
{
    static const uint8_t cmd1[7] = {0xf8, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t cmd2[7] = {0xf8, 0x09, 0x05, 0x01, 0x01, 0x00, 0x00};
    int iface = G29_IFACE;
    if (ioctl(fd, USB_IFACE_DRIVER_ACTIVE, &iface) == 0) {
        iface = G29_IFACE;
        (void)ioctl(fd, USB_IFACE_DRIVER_DETACH, &iface);
    }
    const int r1 = g29_send_hid_out7(fd, cmd1);
    const int r2 = g29_send_hid_out7(fd, cmd2);
    probe_log("wheel: G29 PS3 compat (0xc294) at %s -> switch to native 0xc24f (rc=%d,%d)\n", path, r1, r2);
}

/* Translate a 12-byte G29 PS3 native (046d:c24f) report into WheelPad's 64-byte PS4 report layout. */
static void g29_ps3_to_ps4_report(const uint8_t *in, uint8_t out[G29_REPORT_LEN])
{
    memset(out, 0, G29_REPORT_LEN);
    out[0] = G29_REPORT_ID;
    const uint32_t b = ((uint32_t)in[0] >> 4) | ((uint32_t)in[1] << 4) |
                       ((uint32_t)in[2] << 12) | ((uint32_t)in[3] << 20);
    /* byte 5: low nibble D-pad hat (0..7, 8 released); high nibble Square/Cross/Circle/Triangle */
    uint8_t b5 = (uint8_t)(in[0] & 0x0f);
    if (b & (1u << 1)) b5 |= 0x10; /* Square (btn 2) */
    if (b & (1u << 0)) b5 |= 0x20; /* Cross  (btn 1) */
    if (b & (1u << 2)) b5 |= 0x40; /* Circle (btn 3) */
    if (b & (1u << 3)) b5 |= 0x80; /* Triangle (btn 4) */
    out[5] = b5;
    /* byte 6: L1(left paddle), R1(right paddle), L2, R2, Share, Options, L3, R3 */
    uint8_t b6 = 0;
    if (b & (1u << 5))  b6 |= 0x01; /* Left paddle  (btn 6) */
    if (b & (1u << 4))  b6 |= 0x02; /* Right paddle (btn 5) */
    if (b & (1u << 7))  b6 |= 0x04; /* L2 button    (btn 8) */
    if (b & (1u << 6))  b6 |= 0x08; /* R2 button    (btn 7) */
    if (b & (1u << 8))  b6 |= 0x10; /* Share        (btn 9) */
    if (b & (1u << 9))  b6 |= 0x20; /* Options      (btn 10) */
    if (b & (1u << 11)) b6 |= 0x40; /* L3           (btn 12) */
    if (b & (1u << 10)) b6 |= 0x80; /* R3           (btn 11) */
    out[6] = b6;
    /* byte 7: PS button (btn 25) */
    if (b & (1u << 24)) out[7] = 0x01;
    /* bytes 43..44: steering 16-bit LE, scaled from hardware range back to 900-deg counts so
     * wheelpad_map.c's preset steer_range matches the hardware stop 1:1 with zero double-scaling. */
    const int32_t raw_steer = (int32_t)(uint16_t)(in[4] | (in[5] << 8));
    int32_t scaled = 32768 + ((raw_steer - 32768) * g_ffb_hw_range) / 900;
    if (scaled < 0) scaled = 0;
    if (scaled > 65535) scaled = 65535;
    out[43] = (uint8_t)(scaled & 0xff);
    out[44] = (uint8_t)((scaled >> 8) & 0xff);
    /* bytes 45..50: gas, brake, clutch (expand 8-bit 0x00..0xff to 16-bit 0x0000..0xffff) */
    out[45] = out[46] = in[6];
    out[47] = out[48] = in[7];
    out[49] = out[50] = in[8];
    /* byte 54: red dial press/CCW/CW, Minus, Plus */
    uint8_t b54 = 0;
    if (b & (1u << 23)) b54 |= 0x01; /* Dial press (btn 24) */
    if (b & (1u << 22)) b54 |= 0x02; /* Dial CCW   (btn 23) */
    if (b & (1u << 21)) b54 |= 0x04; /* Dial CW    (btn 22) */
    if (b & (1u << 20)) b54 |= 0x08; /* Minus      (btn 21) */
    if (b & (1u << 19)) b54 |= 0x10; /* Plus       (btn 20) */
    out[54] = b54;
}

static int wheel_find(void)
{
    for (int bus = 0; bus <= 5; bus++)
        for (int addr = 1; addr <= 20; addr++) {
            char path[24];
            snprintf(path, sizeof(path), "/dev/ugen%d.%d", bus, addr);
            const int fd = open(path, O_RDWR | O_NONBLOCK);
            if (fd < 0)
                continue;
            struct usb_device_descriptor dd;
            memset(&dd, 0, sizeof(dd));
            if (ioctl(fd, USB_GET_DEVICE_DESC, &dd) == 0 && UGETW(dd.idVendor) == G29_VID) {
                const uint16_t pid = UGETW(dd.idProduct);
                const uint16_t bcd = UGETW(dd.bcdDevice);
                if (pid == G29_PID) {
                    if (!probe_flag_exists("ffb_off")) {
                        const uint64_t now = now_us();
                        if (!g_ps4_switch_at) {
                            g_ps4_switch_at = now;
                            g29_switch_ps4_to_native(fd, path);
                            close(fd);
                            return -1;
                        }
                        if (now - g_ps4_switch_at < 3500000u) {
                            close(fd);
                            return -1;
                        }
                    }
                    g_wheel_pid = pid;
                    g_wheel_ep = G29_EP_IN;
                    g_ffb_hw_range = 900;
                    probe_log("wheel: G29 (PS4 0xc260) at %s\n", path);
                    return fd;
                }
                if (pid == G29_PID_PS3) {
                    g_wheel_pid = pid;
                    g_wheel_ep = G29_EP_IN_PS3;
                    g_ps4_switch_at = 0;
                    g_ffb_hw_range = 900;
                    g_ffb_last_range = -1;
                    g_ffb_last_spring = -1;
                    g_ffb_last_damper = -1;
                    g_ffb_damper_running = 0;
                    g_ffb_const_running = 0;
                    g_ffb_last_const = -1;
                    g_ffb_last_led_mask = -1;
                    probe_log("wheel: G29 (PS3 native FFB 0xc24f) at %s\n", path);
                    return fd;
                }
                if (pid == G29_PID_COMPAT && ((bcd & 0xfff8u) == 0x1350u || (bcd & 0xff00u) == 0x8900u)) {
                    g29_switch_compat_to_native(fd, path);
                    close(fd);
                    return -1;
                }
            }
            close(fd);
        }
    return -1;
}

static int wheel_start_read(void)
{
    g_rx_len[0] = sizeof(g_rx);
    g_ep[0].status = -1;
    struct usb_fs_start s;
    memset(&s, 0, sizeof(s));
    return ioctl(g_usb, USB_FS_START, &s) == 0 ? 0 : -errno;
}

/* Lets go of the wheel. give_back: re-enumerate it, so the console's own driver takes it again. */
static void wheel_close(int give_back)
{
    if (g_usb < 0)
        return;
    if (give_back && g_wheel_pid == G29_PID_PS3 && g_tx_open) {
        g29_ffb_set_constant(0x80u, 0);
        g29_ffb_set_damper(0);
        g29_ffb_set_spring(0, 1);
        g29_ffb_set_leds(0);
        for (int i = 0; i < 20 && (g_tx_busy || g_tx_head != g_tx_tail || g_tx_const_pending || g_tx_led_pending); i++) {
            struct usb_fs_complete comp;
            memset(&comp, 0, sizeof(comp));
            if (ioctl(g_usb, USB_FS_COMPLETE, &comp) == 0 && comp.ep_index == 1) {
                g_tx_busy = 0;
                g29_tx_kick();
            } else {
                usleep(10000);
            }
        }
    }
    if (g_tx_open) {
        struct usb_fs_close c1;
        memset(&c1, 0, sizeof(c1));
        c1.ep_index = 1;
        (void)ioctl(g_usb, USB_FS_CLOSE, &c1);
        g_tx_open = 0;
    }
    g_tx_busy = 0;
    g_tx_head = g_tx_tail = 0;
    g_tx_const_pending = 0;
    g_tx_led_pending = 0;
    struct usb_fs_close c;
    memset(&c, 0, sizeof(c));
    (void)ioctl(g_usb, USB_FS_CLOSE, &c);
    struct usb_fs_uninit u;
    memset(&u, 0, sizeof(u));
    (void)ioctl(g_usb, USB_FS_UNINIT, &u);
    int zero = 0;
    if (give_back && ioctl(g_usb, USB_DEVICEENUMERATE, &zero) != 0)
        probe_log("wheel: give back error %d - unplug and replug the wheel\n", errno);
    close(g_usb);
    g_usb = -1;
}

/* 0: the wheel is ours and being read. 1: no wheel there. < 0: a wheel we could not take. */
static int wheel_open(void)
{
    g_usb = wheel_find();
    if (g_usb < 0)
        return 1;
    int iface = G29_IFACE;
    if (ioctl(g_usb, USB_IFACE_DRIVER_ACTIVE, &iface) == 0) {
        iface = G29_IFACE;
        if (ioctl(g_usb, USB_IFACE_DRIVER_DETACH, &iface) != 0) {
            const int e = errno;
            probe_log("wheel: driver detach error %d\n", e);
            close(g_usb);
            g_usb = -1;
            return -e;
        }
        probe_log("wheel: taken from the console's driver\n");
    }
    memset(g_ep, 0, sizeof(g_ep));
    g_tx_open = 0;
    g_tx_busy = 0;
    g_tx_head = g_tx_tail = 0;
    g_tx_const_pending = 0;
    g_tx_led_pending = 0;
    g_tx_ok_logged = g_tx_err_logged = 0;
    struct usb_fs_init init;
    memset(&init, 0, sizeof(init));
    init.pEndpoints = g_ep;
    init.ep_index_max = (g_wheel_pid == G29_PID_PS3) ? 2 : 1;
    struct usb_fs_open o;
    memset(&o, 0, sizeof(o));
    o.max_bufsize = sizeof(g_rx);
    o.max_frames = 1;
    o.ep_no = g_wheel_ep;
    int rc = ioctl(g_usb, USB_FS_INIT, &init) == 0 && ioctl(g_usb, USB_FS_OPEN, &o) == 0 ? 0 : -errno;
    if (rc == 0) {
        g_ep[0].ppBuffer = g_frame;
        g_ep[0].pLength = g_rx_len;
        g_ep[0].nFrames = 1;
        g_ep[0].flags = USB_FS_FLAG_SINGLE_SHORT_OK;
        g_ep[0].timeout = USB_FS_TIMEOUT_NONE; /* one read stays pending: no report can fall in a gap */
        if (g_wheel_pid == G29_PID_PS3) {
            static const uint8_t out_eps[] = {0x01, 0x02, 0x03};
            for (size_t i = 0; i < sizeof(out_eps); i++) {
                struct usb_fs_open txo;
                memset(&txo, 0, sizeof(txo));
                txo.max_bufsize = sizeof(g_tx);
                txo.max_frames = 1;
                txo.ep_index = 1;
                txo.ep_no = out_eps[i];
                if (ioctl(g_usb, USB_FS_OPEN, &txo) == 0) {
                    g_ep[1].ppBuffer = g_tx_frame;
                    g_ep[1].pLength = g_tx_len;
                    g_ep[1].nFrames = 1;
                    g_ep[1].timeout = 500;
                    g_tx_open = 1;
                    probe_log("ffb: opened Interrupt OUT EP 0x%02x (max_pkt=%u)\n", out_eps[i],
                              txo.max_packet_length);
                    break;
                }
            }
            if (!g_tx_open)
                probe_log("ffb: could not open Interrupt OUT EP (errno=%d)\n", errno);
        }
        rc = wheel_start_read();
    }
    if (rc != 0) {
        probe_log("wheel: cannot read endpoint %#x, error %d\n", g_wheel_ep, -rc);
        wheel_close(1);
        return rc;
    }
    g_usb_errors = 0;
    return 0;
}

/* Next report into out: its length, 0 if there is none yet, < 0 if the wheel is gone. */
static int wheel_read(uint8_t *out)
{
    for (int tries = 0; tries < 8; tries++) {
        struct usb_fs_complete c;
        memset(&c, 0, sizeof(c));
        if (ioctl(g_usb, USB_FS_COMPLETE, &c) != 0)
            return errno == EBUSY || errno == EINTR ? 0 : -errno;
        if (c.ep_index == 1) {
            g_tx_busy = 0;
            if (g_ep[1].status == 0) {
                g_ffb_tx_ok++;
                if (!g_tx_ok_logged++)
                    rt_log("ffb: first Interrupt OUT transfer succeeded\n");
            } else if (g_tx_err_logged < 5) {
                g_tx_err_logged++;
                rt_log("ffb: Interrupt OUT transfer status=%d\n", g_ep[1].status);
            }
            g29_tx_kick();
            continue;
        }
        const int status = g_ep[0].status;
        int n = 0;
        if (status == 0) {
            n = (int)(g_rx_len[0] < sizeof(g_rx) ? g_rx_len[0] : sizeof(g_rx));
            if (g_wheel_pid == G29_PID_PS3) {
                if (n >= 12) {
                    g29_ps3_to_ps4_report(g_rx, out);
                    n = G29_REPORT_LEN;
                } else {
                    n = 0;
                }
            } else {
                memcpy(out, g_rx, (size_t)n);
            }
            g_usb_errors = 0;
        } else if (++g_usb_errors >= MAX_ERRORS) {
            return -1000 - status;
        }
        g_ep[0].flags = USB_FS_FLAG_SINGLE_SHORT_OK | (status ? USB_FS_FLAG_CLEAR_STALL : 0);
        const int rc = wheel_start_read();
        return rc < 0 ? rc : n;
    }
    return 0;
}

/* ---------------------------------------------------------------- which game is running */

/* sceKernelGetAppInfo layout (as used by PoorDS4 and padscan) */
typedef struct {
    uint32_t app_id;
    uint64_t unknown1;
    char title_id[14];
    char unknown2[0x3c];
} app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

static pthread_mutex_t g_title_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_title[16]; /* "" while no game runs */
static pid_t g_game_pid = -1;

/* Shared config state updated exclusively on the background watcher thread and
 * consumed lock-free via generation counters in the 250 Hz / 100 Hz RT loop. */
static pthread_mutex_t g_cfg_lock = PTHREAD_MUTEX_INITIALIZER;
static wheelpad_conf g_bg_conf = WHEELPAD_CONF_DEFAULT;
static wheel_preset g_bg_presets[MAX_PRESETS];
static int g_bg_npresets;
static ffb_conf_t g_bg_ffb_conf = FFB_CONF_DEFAULT;
static _Atomic uint32_t g_cfg_gen = 0;
static _Atomic uint32_t g_ffb_gen = 0;
static _Atomic int g_ctl_changed = 0;
static int g_web_conf_dirty = 0; /* protected by g_snap_lock */

static void bg_housekeeping_step(void);

/* Any "ABCD12345" title ID except system apps (NPXS...), as padscan does. */
static int looks_like_game(const char *t)
{
    if (!strncmp(t, "NPXS", 4))
        return 0;
    for (int i = 0; i < 9; i++)
        if (i < 4 ? (t[i] < 'A' || t[i] > 'Z') : (t[i] < '0' || t[i] > '9'))
            return 0;
    return 1;
}

static void find_game(char *out, size_t cap, pid_t *pid_out)
{
    out[0] = 0;
    *pid_out = -1;
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || !len)
        return;
    len += len / 4;
    uint8_t *b = malloc(len);
    if (!b || sysctl(mib, 4, b, &len, NULL, 0) != 0) {
        free(b);
        return;
    }
    for (size_t off = 0; off + sizeof(int) <= len;) {
        const struct kinfo_proc *p = (const struct kinfo_proc *)(b + off);
        if (p->ki_structsize <= 0)
            break;
        off += (size_t)p->ki_structsize;
        if (p->ki_pid <= 1 || p->ki_pid == getpid())
            continue;
        app_info_t info;
        memset(&info, 0, sizeof(info));
        if (sceKernelGetAppInfo(p->ki_pid, &info) != 0)
            continue;
        info.title_id[sizeof(info.title_id) - 1] = 0;
        if (looks_like_game(info.title_id)) {
            snprintf(out, cap, "%s", info.title_id);
            *pid_out = p->ki_pid;
            break;
        }
    }
    free(b);
}

/* Background thread: handles process walks, config/preset/stop-file watching,
 * and async log/notification draining so the RT wheel loop never touches disk. */
static void *title_thread(void *arg)
{
    (void)arg;
    int tick = 0;
    while (!atomic_load_explicit(&g_quit, memory_order_relaxed)) {
        if ((tick % 20) == 0) {
            char t[16];
            pid_t gpid = -1;
            find_game(t, sizeof(t), &gpid);
            pthread_mutex_lock(&g_title_lock);
            memcpy(g_title, t, sizeof(g_title));
            g_game_pid = gpid;
            pthread_mutex_unlock(&g_title_lock);
        }
        bg_housekeeping_step();
        drain_rt_messages();
        tick++;
        usleep(100000);
    }
    drain_rt_messages();
    return NULL;
}

static void current_title(char *out, pid_t *pid_out)
{
    pthread_mutex_lock(&g_title_lock);
    memcpy(out, g_title, sizeof(g_title));
    if (pid_out)
        *pid_out = g_game_pid;
    pthread_mutex_unlock(&g_title_lock);
}

/* ---------------------------------------------------------------- settings and presets */

static const char DEFAULT_CONF[] = "# WheelPad. Save the file and changes apply within a second.\n"
                                   "\n"
                                   "# Which preset from presets/: auto picks it by the running game\n"
                                   "# (the title = lines in each preset), else default.\n"
                                   "preset = auto\n"
                                   "\n"
                                   "# Virtual DualSense updates a second, 30-250. If steering lags, try 60 or 250\n"
                                   "# and say which felt better.\n"
                                   "send_hz = 125\n";

static int read_file(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    const size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    return (int)n;
}

/* -1: no file. 0: empty, or too long to read whole (an upload cut short, or not a settings file), so it must
 * not be applied. 1: the whole text is in buf. */
static int read_settings(const char *path, char *buf, size_t cap)
{
    const int n = read_file(path, buf, cap);
    if (n < 0)
        return -1;
    return n > 0 && (size_t)n < cap - 1;
}

#define UNUSABLE_FILE "the file is empty or too long"

/* Writes a temporary file and renames it over path, so a reader never sees half a file. */
static int write_file(const char *path, const char *text)
{
    char tmp[200];
    snprintf(tmp, sizeof(tmp), "%s.saving", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    const size_t n = strlen(text);
    const int ok = fwrite(text, 1, n, f) == n;
    if (fclose(f) != 0 || !ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* Size + mtime of a file, to notice edits. 0 if it is missing. */
static uint64_t file_stamp(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return 0;
    return (uint64_t)st.st_mtime * 1000003u + (uint64_t)st.st_size + 1;
}

/* First run of this version: writes the built-in presets that aren't there yet, and moves a wheelpad.conf
 * from the version before presets out of the way. */
static void install_files(void)
{
    mkdir(PRESET_DIR, 0777);
    for (size_t i = 0; i < BUILTIN_PRESET_COUNT; i++) {
        char path[128];
        snprintf(path, sizeof(path), PRESET_DIR "/%s.conf", BUILTIN_PRESETS[i].name);
        static char old[8192];
        if (!file_stamp(path))
            write_file(path, BUILTIN_PRESETS[i].text);
        else if (read_settings(path, old, sizeof(old)) > 0 && preset_is_retired(BUILTIN_PRESETS[i].name, old)) {
            write_file(path, BUILTIN_PRESETS[i].text);
            probe_log("settings: %s.conf updated to this version's built-in preset\n", BUILTIN_PRESETS[i].name);
        }
    }
    char text[4096];
    if (read_file(CONF_FILE, text, sizeof(text)) >= 0 && !strstr(text, "preset")) {
        rename(CONF_FILE, CONF_FILE ".old");
        probe_log("settings: old wheelpad.conf kept as wheelpad.conf.old; steering settings now live in presets/\n");
    }
    if (!file_stamp(CONF_FILE))
        write_file(CONF_FILE, DEFAULT_CONF);
    char ffb_txt[2048];
    if (!file_stamp(FFB_CONF_FILE)) {
        write_file(FFB_CONF_FILE, DEFAULT_FFB_CONF_TEXT);
        probe_log("ffb: wrote default %s\n", FFB_CONF_FILE);
    } else if (read_file(FFB_CONF_FILE, ffb_txt, sizeof(ffb_txt)) >= 0) {
        if (!strstr(ffb_txt, "auto_vehicle")) {
            write_file(FFB_CONF_FILE, DEFAULT_FFB_CONF_TEXT);
            probe_log("ffb: upgraded %s\n", FFB_CONF_FILE);
        } else if (!strstr(ffb_txt, "foot_yield") || !strstr(ffb_txt, "road") ||
                   !strstr(ffb_txt, "safe_mode") || !strstr(ffb_txt, "clutch_handbrake")) {
            ffb_conf_t migrated;
            ffb_conf_parse(ffb_txt, &migrated);
            char out_txt[1024];
            ffb_conf_format(&migrated, out_txt, sizeof(out_txt));
            if (write_file(FFB_CONF_FILE, out_txt) == 0)
                probe_log("ffb: atomically migrated %s (safe_mode=%d)\n", FFB_CONF_FILE, migrated.safe_mode);
        }
    }
}

static wheel_preset g_presets[MAX_PRESETS];
static int g_npresets;

static uint64_t presets_stamp(void)
{
    uint64_t sum = 0;
    DIR *d = opendir(PRESET_DIR);
    if (!d)
        return 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (strstr(e->d_name, ".saving"))
            continue;
        char path[160];
        snprintf(path, sizeof(path), PRESET_DIR "/%s", e->d_name);
        sum = sum * 31 + file_stamp(path) + (uint64_t)e->d_namlen;
    }
    closedir(d);
    return sum;
}

static const wheel_preset *find_preset(const wheel_preset *list, int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(list[i].name, name))
            return &list[i];
    return NULL;
}

/* default.conf first: the other presets start from it, so a change there applies to all of them.
 * A file with a line that isn't understood (a typo, or an upload cut short) is not applied: the preset keeps
 * what it had before, so a bad edit never leaves the wheel half-mapped. */
static void load_presets(void)
{
    static char text[8192];
    static wheel_preset old[MAX_PRESETS];
    char bad[200];
    const int nold = g_npresets;
    memcpy(old, g_presets, sizeof(old));

    wheel_preset base;
    preset_defaults(&base, "default");
    const int got = read_settings(PRESET_DIR "/default.conf", text, sizeof(text));
    if (got >= 0) {
        const int n = got ? preset_parse(text, &base, bad, sizeof(bad)) : 1;
        if (!got)
            snprintf(bad, sizeof(bad), UNUSABLE_FILE);
        if (n) {
            const wheel_preset *keep = find_preset(old, nold, "default");
            probe_notify("WheelPad: default.conf not applied, %d line(s) not understood: %s", n, bad);
            if (keep)
                base = *keep;
            else
                preset_defaults(&base, "default");
        }
    }
    g_presets[0] = base;
    g_npresets = 1;
    base.ntitles = 0;
    memset(base.titles, 0, sizeof(base.titles));

    DIR *d = opendir(PRESET_DIR);
    for (struct dirent *e; d && (e = readdir(d)) && g_npresets < MAX_PRESETS;) {
        const size_t len = strlen(e->d_name);
        if (len < 6 || len - 5 >= PRESET_NAME_LEN || strcmp(e->d_name + len - 5, ".conf") ||
            !strcmp(e->d_name, "default.conf"))
            continue;
        char path[160];
        snprintf(path, sizeof(path), PRESET_DIR "/%s", e->d_name);
        const int got = read_settings(path, text, sizeof(text));
        if (got < 0)
            continue;
        wheel_preset *p = &g_presets[g_npresets];
        *p = base;
        snprintf(p->name, sizeof(p->name), "%.*s", (int)(len - 5), e->d_name);
        const int n = got ? preset_parse(text, p, bad, sizeof(bad)) : 1;
        if (!got)
            snprintf(bad, sizeof(bad), UNUSABLE_FILE);
        if (n) {
            const wheel_preset *keep = find_preset(old, nold, p->name);
            probe_notify("WheelPad: %s not applied, %d line(s) not understood: %s%s", e->d_name, n, bad,
                         keep ? ". Keeping the previous version" : "");
            if (!keep)
                continue;
            *p = *keep;
        }
        g_npresets++;
    }
    if (d)
        closedir(d);
    for (int i = 0; i < g_npresets; i++) {
        const wheel_preset *p = &g_presets[i];
        probe_log("preset %s: %d title(s)%s%s, steer_range %d, steer_dead %d, min_stick %d, steer_curve %d\n",
                  p->name, p->ntitles, p->ntitles ? " first " : "", p->ntitles ? p->titles[0] : "", p->steer_range,
                  p->steer_dead, p->min_stick, p->steer_curve);
    }
}

/* Like the presets: a file with a line that isn't understood leaves the settings as they were. */
static wheelpad_conf load_conf(const wheelpad_conf *previous)
{
    wheelpad_conf c = WHEELPAD_CONF_DEFAULT;
    char text[4096];
    const int got = read_settings(CONF_FILE, text, sizeof(text));
    if (got >= 0) {
        const int bad = got ? wheelpad_conf_parse(text, &c) : 1;
        if (bad) {
            if (got)
                probe_notify("WheelPad: wheelpad.conf not applied, %d line(s) not understood", bad);
            else
                probe_notify("WheelPad: wheelpad.conf not applied, " UNUSABLE_FILE);
            c = previous ? *previous : (wheelpad_conf)WHEELPAD_CONF_DEFAULT;
        }
    }
    probe_log("settings: preset %s, send_hz %d\n", c.preset, c.send_hz);
    return c;
}

static void load_ffb_conf_into(ffb_conf_t *dst)
{
    char text[2048];
    if (read_settings(FFB_CONF_FILE, text, sizeof(text)) > 0)
        ffb_conf_parse(text, dst);
    else
        *dst = FFB_CONF_DEFAULT;
    probe_log("ffb: conf spring=%d%% damper=%d%% gain=%d%% road=%d%% safe=%d fx=%d auto=%d range=%d leds=%d inv=%d yield=%d clutch_hb=%d\n",
              dst->spring, dst->damper, dst->gain, dst->road, dst->safe_mode,
              dst->effects, dst->auto_vehicle, dst->range, dst->leds,
              dst->invert_ffb, dst->foot_yield, dst->clutch_handbrake);
}

static void build_effective_preset(const wheel_preset *base, veh_class_t vclass, int use_veh, wheel_preset *out)
{
    veh_apply_preset_overrides(base, vclass, use_veh, out);
    veh_apply_clutch_handbrake(base, vclass, g_ffb_conf.clutch_handbrake, out);
    /* Keep software steering range strictly 1:1 with hardware lock-to-lock stop
     * when the user sets a manual range override (prevents double-scaling). */
    if (g_ffb_conf.range > 0) {
        int r = g_ffb_conf.range;
        if (r < 40) r = 40;
        if (r > 900) r = 900;
        out->steer_range = r;
    }
}

static void g29_ffb_apply_output(const ffb_output_t *o, int force_log)
{
    if (g_usb < 0 || g_wheel_pid != G29_PID_PS3 || !g_tx_open)
        return;
    if (o->range_deg != g_ffb_last_range)
        g29_ffb_set_range(o->range_deg);
    if (g_ffb_last_spring < 0 || (o->spring_pct == 0) != (g_ffb_last_spring == 0) ||
        abs(o->spring_pct - g_ffb_last_spring) >= 5) {
        g29_ffb_set_spring(o->spring_pct, force_log || g_ffb_last_spring < 0);
    }
    if (g_ffb_last_damper < 0 || (o->damper_pct == 0) != (g_ffb_last_damper == 0) ||
        abs(o->damper_pct - g_ffb_last_damper) >= 4) {
        g29_ffb_set_damper(o->damper_pct);
    }
    g29_ffb_set_constant(o->const_force, o->const_active);
    g29_ffb_set_leds(o->led_mask);
}

/* The preset to use now: the one wheelpad.conf names, else the one for the running game. */
static int choose_preset_from(const wheel_preset *list, int count, const wheelpad_conf *c, const char *title)
{
    static char warned[PRESET_NAME_LEN];
    if (strcmp(c->preset, "auto")) {
        for (int i = 0; i < count; i++)
            if (!strcmp(list[i].name, c->preset))
                return i;
        if (strcmp(warned, c->preset)) {
            snprintf(warned, sizeof(warned), "%s", c->preset);
            rt_notify("WheelPad: no preset called %s in presets/, picking by game instead", c->preset);
        }
    }
    return preset_for_title(list, count, title);
}

/* ---------------------------------------------------------------- one copy at a time */

/* Asks a running copy to stop gracefully via loopback control port (and stop file fallback),
 * avoiding waiting 4s on a recycled PID. */
static void replace_running_copy(void)
{
    /* Fast graceful stop via 127.0.0.1:WHEELPAD_CTL_PORT if an instance is listening */
    int sent_ctl_stop = 0;
    const int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd >= 0) {
        struct timeval tv = {0, 300000};
        setsockopt(sfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(sfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        struct sockaddr_in a;
        memset(&a, 0, sizeof(a));
        a.sin_len = sizeof(a);
        a.sin_family = AF_INET;
        a.sin_port = htons(WHEELPAD_CTL_PORT);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(sfd, (struct sockaddr *)&a, sizeof(a)) == 0) {
            (void)send(sfd, "STOP\n", 5, 0);
            shutdown(sfd, SHUT_WR);
            char tmp[32];
            (void)recv(sfd, tmp, sizeof(tmp), 0);
            sent_ctl_stop = 1;
        }
        close(sfd);
    }

    int old = 0;
    FILE *f = fopen(PID_FILE, "r");
    if (f) {
        if (fscanf(f, "%d", &old) != 1)
            old = 0;
        fclose(f);
    }
    if (sent_ctl_stop || (old > 0 && old != getpid() && kill(old, 0) == 0)) {
        if (!sent_ctl_stop) {
            const int fd = open(STOP_FILE, O_WRONLY | O_CREAT, 0666);
            if (fd >= 0)
                close(fd);
        }
        const int max_wait = sent_ctl_stop ? 30 : 20;
        for (int i = 0; i < max_wait && access(PID_FILE, F_OK) == 0; i++)
            usleep(100000);
    }
    unlink(STOP_FILE);
    f = fopen(PID_FILE, "w");
    if (f) {
        fprintf(f, "%d\n", getpid());
        fclose(f);
    }
}

/* ---------------------------------------------------------------- timing figures */

typedef struct {
    uint64_t since;
    unsigned reports, sends, send_errors, wakes, idle_wakes;
    uint64_t lag_sum, lag_max;  /* wheel change -> sent to the pad, us */
    unsigned lag_n;
    uint64_t ioctl_max, late_max; /* HID_INSERT_DATA time; how late a send was against its slot, us */
    unsigned late_4ms;            /* sends more than 4 ms late */
} timing;

static void timing_format(timing *t, uint64_t now, int use_poll, int hz, char *buf, size_t cap)
{
    const double secs = (now - t->since) / 1e6;
    if (secs > 0)
        snprintf(buf, cap,
                 "timing: %.0f wheel reports/s, %.0f pad updates/s (%d asked), wheel->pad lag avg %.1f ms max %.1f "
                 "ms, pad call max %.2f ms, late max %.2f ms (%u over 4 ms), %s wake (%u wakes, %u empty), %u send errors\n",
                 t->reports / secs, t->sends / secs, hz, t->lag_n ? t->lag_sum / 1000.0 / t->lag_n : 0.0,
                 t->lag_max / 1000.0, t->ioctl_max / 1000.0, t->late_max / 1000.0, t->late_4ms, use_poll ? "poll" : "timer",
                 t->wakes, t->idle_wakes, t->send_errors);
    else if (cap)
        buf[0] = 0;
    memset(t, 0, sizeof(*t));
    t->since = now;
}

/* ---------------------------------------------------------------- main loop */

/* ---------------------------------------------------------------- control service (the WheelPad app) */

static pthread_mutex_t g_snap_lock = PTHREAD_MUTEX_INITIALIZER;
static wheelpad_status g_snap;         /* what STATUS and INPUT report; the main loop keeps it current */
static ffb_web_snap_t g_web_snap;      /* live telemetry & config for HTTP cockpit on :26452 */
static ffb_conf_t g_web_pending_conf;  /* updated via POST /api/config */

static int ctl_path(const char *file, char *path, size_t cap)
{
    /* wheelpad_ctl only ever names these two shapes, with checked preset names; refuse anything else */
    if (strcmp(file, "wheelpad.conf") && (strncmp(file, "presets/", 8) || strchr(file + 8, '/') || strstr(file, "..")))
        return -1;
    return snprintf(path, cap, PROBE_DIR "/%s", file) < (int)cap ? 0 : -1;
}

static int ctl_read(void *ctx, const char *file, char *buf, size_t cap)
{
    (void)ctx;
    char path[200];
    return ctl_path(file, path, sizeof(path)) ? -1 : read_file(path, buf, cap);
}

static int ctl_write(void *ctx, const char *file, const char *text)
{
    (void)ctx;
    char path[200];
    if (ctl_path(file, path, sizeof(path)))
        return -1;
    mkdir(PRESET_DIR, 0777);
    return write_file(path, text);
}

static int ctl_remove(void *ctx, const char *file)
{
    (void)ctx;
    char path[200];
    return ctl_path(file, path, sizeof(path)) ? -1 : unlink(path);
}

static int ctl_list(void *ctx, char names[][PRESET_NAME_LEN], int max)
{
    (void)ctx;
    int n = 0;
    DIR *d = opendir(PRESET_DIR);
    for (struct dirent *e; d && (e = readdir(d)) && n < max;) {
        const size_t len = strlen(e->d_name);
        if (len >= 6 && len - 5 < PRESET_NAME_LEN && !strcmp(e->d_name + len - 5, ".conf"))
            snprintf(names[n++], PRESET_NAME_LEN, "%.*s", (int)(len - 5), e->d_name);
    }
    if (d)
        closedir(d);
    return n;
}

static void ctl_status(void *ctx, wheelpad_status *st)
{
    (void)ctx;
    pthread_mutex_lock(&g_snap_lock);
    *st = g_snap;
    pthread_mutex_unlock(&g_snap_lock);
}

static void ctl_stop(void *ctx)
{
    (void)ctx;
    atomic_store_explicit(&g_quit, 1, memory_order_relaxed);
}

static void ctl_changed(void *ctx)
{
    (void)ctx;
    atomic_store_explicit(&g_ctl_changed, 1, memory_order_release);
}

static const ctl_store CTL_STORE = {NULL,       ctl_read,   ctl_write, ctl_remove, ctl_list,
                                    ctl_status, ctl_stop,   ctl_changed};

static int ctl_listen(void)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_len = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_port = htons(WHEELPAD_CTL_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* the console itself only */
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void ctl_serve(int c)
{
    static char req[WHEELPAD_CTL_MAX_REQUEST + 1], out[32768];
    struct timeval tv = {2, 0};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    const int on = 1;
    setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
    size_t len = 0;
    for (;;) { /* the app sends its request and then shuts down its side */
        const ssize_t n = recv(c, req + len, sizeof(req) - len, 0);
        if (n <= 0)
            break;
        len += (size_t)n;
        if (len == sizeof(req))
            break;
    }
    const size_t n = wheelpad_ctl_handle(&CTL_STORE, req, len, out, sizeof(out));
    for (size_t sent = 0; sent < n;) {
        const ssize_t w = send(c, out + sent, n - sent, 0);
        if (w <= 0)
            break;
        sent += (size_t)w;
    }
}

static void *ctl_thread(void *arg)
{
    (void)arg;
    int fd = -1, told = 0;
    while (!atomic_load_explicit(&g_quit, memory_order_relaxed)) {
        if (fd < 0 && (fd = ctl_listen()) < 0) {
            if (!told++)
                probe_log("app: cannot listen on 127.0.0.1:%d (error %d); retrying\n", WHEELPAD_CTL_PORT, errno);
            sleep(2);
            continue;
        }
        if (told) {
            probe_log("app: listening on 127.0.0.1:%d\n", WHEELPAD_CTL_PORT);
            told = 0;
        }
        struct pollfd pfd = {fd, POLLIN, 0};
        if (poll(&pfd, 1, 500) <= 0)
            continue;
        const int c = accept(fd, NULL, NULL);
        if (c >= 0) {
            ctl_serve(c);
            close(c);
        }
    }
    if (fd >= 0)
        close(fd);
    return NULL;
}

/* ---------------------------------------------------------------- live web cockpit (:26452) */

static int web_apply_conf(void *ctx, const ffb_conf_t *new_conf)
{
    (void)ctx;
    char text[1024];
    ffb_conf_format(new_conf, text, sizeof(text));
    if (write_file(FFB_CONF_FILE, text) != 0)
        return -1;
    pthread_mutex_lock(&g_snap_lock);
    g_web_pending_conf = *new_conf;
    g_web_snap.conf = *new_conf;
    g_web_conf_dirty = 1;
    pthread_mutex_unlock(&g_snap_lock);
    return 0;
}

static int web_listen(void)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_len = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_port = htons(WHEELPAD_WEB_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 6) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void web_serve(int c)
{
    static char req[WHEELPAD_WEB_MAX_REQ + 1], resp[WHEELPAD_WEB_MAX_RESP];
    struct timeval tv = {0, 500000}; /* 500ms timeout so a stalled mobile tab never hangs :26452 */
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    const int on = 1;
    setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));

    size_t len = 0;
    size_t need = 0;
    int got_hdr = 0;
    while (len < WHEELPAD_WEB_MAX_REQ) {
        const ssize_t n = recv(c, req + len, WHEELPAD_WEB_MAX_REQ - len, 0);
        if (n <= 0)
            break;
        len += (size_t)n;
        req[len] = 0;
        if (!got_hdr) {
            const char *he = strstr(req, "\r\n\r\n");
            if (he) {
                got_hdr = 1;
                const size_t hdr_len = (size_t)(he - req) + 4;
                size_t cl = 0;
                for (const char *p = req; p < he;) {
                    if (!strncasecmp(p, "Content-Length:", 15)) {
                        long v = strtol(p + 15, NULL, 10);
                        if (v > 0)
                            cl = (size_t)v;
                        break;
                    }
                    const char *nl = strstr(p, "\r\n");
                    if (!nl)
                        break;
                    p = nl + 2;
                }
                need = hdr_len + cl;
                if (need > WHEELPAD_WEB_MAX_REQ)
                    need = WHEELPAD_WEB_MAX_REQ;
            }
        }
        if (got_hdr && len >= need)
            break;
    }

    ffb_web_snap_t snap;
    pthread_mutex_lock(&g_snap_lock);
    snap = g_web_snap;
    pthread_mutex_unlock(&g_snap_lock);

    const size_t out_n = wheelpad_web_handle(req, len, &snap, web_apply_conf, NULL, resp, sizeof(resp));
    for (size_t sent = 0; sent < out_n;) {
        const ssize_t w = send(c, resp + sent, out_n - sent, 0);
        if (w <= 0)
            break;
        sent += (size_t)w;
    }
}

static void *web_thread(void *arg)
{
    (void)arg;
    int fd = -1, told = 0;
    while (!atomic_load_explicit(&g_quit, memory_order_relaxed)) {
        if (fd < 0 && (fd = web_listen()) < 0) {
            if (!told++)
                probe_log("web: cannot listen on :%d (error %d); retrying\n", WHEELPAD_WEB_PORT, errno);
            sleep(2);
            continue;
        }
        if (!told || told > 1) {
            probe_log("web: live cockpit listening on http://<PS5-IP>:%d\n", WHEELPAD_WEB_PORT);
            told = 1;
        }
        struct pollfd pfd = {fd, POLLIN, 0};
        if (poll(&pfd, 1, 250) <= 0)
            continue;
        const int c = accept(fd, NULL, NULL);
        if (c >= 0) {
            web_serve(c);
            close(c);
        }
    }
    if (fd >= 0)
        close(fd);
    return NULL;
}

static uint64_t g_bg_conf_stamp, g_bg_dir_stamp, g_bg_ffb_stamp;
static uint64_t g_bg_conf_seen, g_bg_dir_seen, g_bg_ffb_seen;
static uint64_t g_bg_conf_seen_at, g_bg_dir_seen_at, g_bg_ffb_seen_at;
static uint64_t g_bg_next_fs_check;

static void bg_init_config(void)
{
    wheelpad_conf c = load_conf(NULL);
    ffb_conf_t fc = FFB_CONF_DEFAULT;
    load_ffb_conf_into(&fc);
    pthread_mutex_lock(&g_cfg_lock);
    g_bg_conf = c;
    g_bg_ffb_conf = fc;
    load_presets();
    memcpy(g_bg_presets, g_presets, sizeof(g_bg_presets));
    g_bg_npresets = g_npresets;
    pthread_mutex_unlock(&g_cfg_lock);
    pthread_mutex_lock(&g_snap_lock);
    g_web_snap.conf = fc;
    pthread_mutex_unlock(&g_snap_lock);
    g_bg_conf_stamp = g_bg_conf_seen = file_stamp(CONF_FILE);
    g_bg_dir_stamp = g_bg_dir_seen = presets_stamp();
    g_bg_ffb_stamp = g_bg_ffb_seen = file_stamp(FFB_CONF_FILE);
    g_bg_next_fs_check = now_us() + HOUSEKEEPING_MS * 1000u;
    atomic_fetch_add_explicit(&g_cfg_gen, 1u, memory_order_release);
    atomic_fetch_add_explicit(&g_ffb_gen, 1u, memory_order_release);
}

/* Runs ONLY on title_thread (100ms cadence): all FS stat/opendir/fopen/fsync live here. */
static void bg_housekeeping_step(void)
{
    const uint64_t now = now_us();

    /* 1. Immediate web cockpit config apply */
    int web_dirty = 0;
    ffb_conf_t pending_fc = FFB_CONF_DEFAULT;
    pthread_mutex_lock(&g_snap_lock);
    if (g_web_conf_dirty) {
        web_dirty = 1;
        g_web_conf_dirty = 0;
        pending_fc = g_web_pending_conf;
    }
    pthread_mutex_unlock(&g_snap_lock);
    if (web_dirty) {
        pthread_mutex_lock(&g_cfg_lock);
        g_bg_ffb_conf = pending_fc;
        pthread_mutex_unlock(&g_cfg_lock);
        atomic_fetch_add_explicit(&g_ffb_gen, 1u, memory_order_release);
        g_bg_ffb_stamp = g_bg_ffb_seen = file_stamp(FFB_CONF_FILE);
        probe_log("web: applied spring=%d%% damper=%d%% gain=%d%% road=%d%% safe=%d clutch_hb=%d range=%d\n",
                  pending_fc.spring, pending_fc.damper, pending_fc.gain, pending_fc.road,
                  pending_fc.safe_mode, pending_fc.clutch_handbrake, pending_fc.range);
    }

    /* 2. Immediate loopback control-service reload */
    if (atomic_exchange_explicit(&g_ctl_changed, 0, memory_order_acq_rel)) {
        wheelpad_conf next_c = load_conf(&g_bg_conf);
        pthread_mutex_lock(&g_cfg_lock);
        g_bg_conf = next_c;
        load_presets();
        memcpy(g_bg_presets, g_presets, sizeof(g_bg_presets));
        g_bg_npresets = g_npresets;
        pthread_mutex_unlock(&g_cfg_lock);
        atomic_fetch_add_explicit(&g_cfg_gen, 1u, memory_order_release);
        g_bg_conf_stamp = g_bg_conf_seen = file_stamp(CONF_FILE);
        g_bg_dir_stamp = g_bg_dir_seen = presets_stamp();
    }

    /* 3. Periodic 1s stop-file & FTP-edit watcher */
    if (now < g_bg_next_fs_check)
        return;
    g_bg_next_fs_check = now + HOUSEKEEPING_MS * 1000u;

    if (probe_stop_requested()) {
        atomic_store_explicit(&g_quit, 1, memory_order_relaxed);
        return;
    }

    const uint64_t cs = file_stamp(CONF_FILE), ds = presets_stamp(), fs = file_stamp(FFB_CONF_FILE);
    if (cs != g_bg_conf_seen) {
        g_bg_conf_seen = cs;
        g_bg_conf_seen_at = now;
    }
    if (ds != g_bg_dir_seen) {
        g_bg_dir_seen = ds;
        g_bg_dir_seen_at = now;
    }
    if (fs != g_bg_ffb_seen) {
        g_bg_ffb_seen = fs;
        g_bg_ffb_seen_at = now;
    }
    if (cs != g_bg_conf_stamp && now - g_bg_conf_seen_at >= 1000000u) {
        g_bg_conf_stamp = cs;
        wheelpad_conf next_c = load_conf(&g_bg_conf);
        pthread_mutex_lock(&g_cfg_lock);
        g_bg_conf = next_c;
        pthread_mutex_unlock(&g_cfg_lock);
        atomic_fetch_add_explicit(&g_cfg_gen, 1u, memory_order_release);
    }
    if (ds != g_bg_dir_stamp && now - g_bg_dir_seen_at >= 1000000u) {
        g_bg_dir_stamp = ds;
        pthread_mutex_lock(&g_cfg_lock);
        load_presets();
        memcpy(g_bg_presets, g_presets, sizeof(g_bg_presets));
        g_bg_npresets = g_npresets;
        pthread_mutex_unlock(&g_cfg_lock);
        atomic_fetch_add_explicit(&g_cfg_gen, 1u, memory_order_release);
    }
    if (fs != g_bg_ffb_stamp && now - g_bg_ffb_seen_at >= 1000000u) {
        g_bg_ffb_stamp = fs;
        ffb_conf_t next_fc = FFB_CONF_DEFAULT;
        load_ffb_conf_into(&next_fc);
        pthread_mutex_lock(&g_cfg_lock);
        g_bg_ffb_conf = next_fc;
        pthread_mutex_unlock(&g_cfg_lock);
        atomic_fetch_add_explicit(&g_ffb_gen, 1u, memory_order_release);
    }
}

static int run(void)
{
    wheelpad_conf conf = WHEELPAD_CONF_DEFAULT;
    wheel_preset presets[MAX_PRESETS];
    int npresets = 0;
    uint32_t cfg_gen = 0, ffb_gen = 0;
    pthread_mutex_lock(&g_cfg_lock);
    conf = g_bg_conf;
    g_ffb_conf = g_bg_ffb_conf;
    memcpy(presets, g_bg_presets, sizeof(presets));
    npresets = g_bg_npresets;
    cfg_gen = atomic_load_explicit(&g_cfg_gen, memory_order_acquire);
    ffb_gen = atomic_load_explicit(&g_ffb_gen, memory_order_acquire);
    pthread_mutex_unlock(&g_cfg_lock);

    int active = -1;
    char title[16] = "", shown_title[16] = "-";
    pid_t game_pid = -1;

    gta6_tel_ctx_t tel_ctx;
    gta6_tel_init(&tel_ctx);
    gta6_sample_t tel;
    memset(&tel, 0, sizeof(tel));
    ffb_synth_t ffb_synth;
    ffb_synth_reset(&ffb_synth);
    ffb_output_t ffb_out;
    memset(&ffb_out, 0, sizeof(ffb_out));

    /* Representative quick-cycle list for manual Plus + Minus override */
    static const veh_class_t MANUAL_CYCLE[] = {
        VEH_CLASS_SUPER, VEH_CLASS_MUSCLE, VEH_CLASS_SEDANS, VEH_CLASS_OFFROAD,
        VEH_CLASS_TRUCKS, VEH_CLASS_MOTORCYCLES, VEH_CLASS_BOATS, VEH_CLASS_PLANES,
    };
    const int manual_cycle_n = (int)(sizeof(MANUAL_CYCLE) / sizeof(MANUAL_CYCLE[0]));
    int manual_idx = -1; /* -1 = Auto (all 24 GTA VI classes live), 0..7 = manual quick-cycle */
    veh_class_t veh_class = VEH_CLASS_SPORTS;
    veh_class_t cand_class = VEH_CLASS_SPORTS;
    uint64_t cand_since = 0;
    uint64_t tel_lost_since = 0;
    int combo_prev = 0;
    int use_veh_range = 0;
    int foot_yielding = 0;
    int yield_neutral_sent = 0;
    uint32_t yield_last_btns = 0;
    uint8_t r2_peak = 0, l2_peak = 0;
    float last_lag_avg = 0.0f, last_lag_max = 0.0f;
    uint64_t login_grace_until = 0;
    wheel_preset eff_preset;
    memset(&eff_preset, 0, sizeof(eff_preset));

    wheel_input in;
    memset(&in, 0, sizeof(in));
    in.steer = 32768;
    int have_input = 0;
    uint32_t latched = 0; /* buttons pressed since the last pad update, so a quick tap is never lost */
    uint64_t changed_at = 0; /* first wheel change not yet sent to the pad */
    dial_state dial;
    memset(&dial, 0, sizeof(dial));
    steer_motion motion;
    memset(&motion, 0, sizeof(motion));

    uint64_t now = now_us();
    uint64_t next_scan = 0, next_check = 0, next_send = now, last_send_us = 0, next_tel = now, next_ffb = now,
             last_ffb_us = now, lost_at = 0;
    uint64_t period = 1000000u / (unsigned)conf.send_hz;
    unsigned reports = 0, rate_reports = 0;
    uint64_t rate_since = now;
    int rate = 0;
    int told_waiting = 0, told_failed = 0, send_errors = 0, use_poll = 1, empty_in_row = 0;
    timing tm;
    memset(&tm, 0, sizeof(tm));
    tm.since = now;

    while (!atomic_load_explicit(&g_quit, memory_order_relaxed)) {
        now = now_us();

        const uint32_t cur_cfg_gen = atomic_load_explicit(&g_cfg_gen, memory_order_acquire);
        const uint32_t cur_ffb_gen = atomic_load_explicit(&g_ffb_gen, memory_order_acquire);
        if (now >= next_check || cur_cfg_gen != cfg_gen || cur_ffb_gen != ffb_gen) {
            next_check = now + HOUSEKEEPING_MS * 1000u;
            if (cur_cfg_gen != cfg_gen || cur_ffb_gen != ffb_gen) {
                pthread_mutex_lock(&g_cfg_lock);
                if (cur_cfg_gen != cfg_gen) {
                    conf = g_bg_conf;
                    memcpy(presets, g_bg_presets, sizeof(presets));
                    npresets = g_bg_npresets;
                    period = 1000000u / (unsigned)conf.send_hz;
                    cfg_gen = cur_cfg_gen;
                    active = -1;
                }
                if (cur_ffb_gen != ffb_gen) {
                    g_ffb_conf = g_bg_ffb_conf;
                    ffb_gen = cur_ffb_gen;
                    if (active >= 0 && active < npresets)
                        build_effective_preset(&presets[active], veh_class, use_veh_range, &eff_preset);
                }
                pthread_mutex_unlock(&g_cfg_lock);
            }
            current_title(title, &game_pid);
            const int want = choose_preset_from(presets, npresets, &conf, title);
            if (want != active || strcmp(title, shown_title)) {
                if (want != active)
                    rt_notify("WheelPad: %s preset%s%s", presets[want].name, title[0] ? " for " : "", title);
                rt_log("game: %s (pid %d), preset %s\n", title[0] ? title : "none", (int)game_pid,
                       presets[want].name);
                active = want;
                memcpy(shown_title, title, sizeof(shown_title));
                build_effective_preset(&presets[active], veh_class, use_veh_range, &eff_preset);
            }
            if (now - rate_since >= 1000000u) {
                rate = (int)((uint64_t)(reports - rate_reports) * 1000000u / (now - rate_since));
                rate_reports = reports;
                rate_since = now;
            }
            pthread_mutex_lock(&g_snap_lock);
            g_snap.wheel = g_usb >= 0;
            memcpy(g_snap.title, title, sizeof(g_snap.title));
            snprintf(g_snap.active, sizeof(g_snap.active), "%s", active >= 0 ? presets[active].name : "default");
            snprintf(g_snap.mode, sizeof(g_snap.mode), "%s", conf.preset);
            g_snap.reports_per_s = g_usb >= 0 ? rate : 0;
            if (g_usb < 0) {
                memset(&g_snap.in, 0, sizeof(g_snap.in));
                g_snap.in.steer = 32768;
                g_snap.pad = PAD_NEUTRAL;
            }
            pthread_mutex_unlock(&g_snap_lock);
            if (g_usb >= 0 && now - tm.since >= STATS_MS * 1000u) {
                last_lag_avg = tm.lag_n ? (float)(tm.lag_sum / 1000.0 / tm.lag_n) : 0.0f;
                last_lag_max = (float)(tm.lag_max / 1000.0);
                char line[512];
                timing_format(&tm, now, use_poll, conf.send_hz, line, sizeof(line));
                if (g_wheel_pid == G29_PID_PS3) {
                    const veh_profile_t *vp = veh_profile_get(veh_class);
                    const size_t used = strlen(line);
                    snprintf(line + used, sizeof(line) - used,
                             "ffb: cls=%s (%s%s) tel=%s veh=0x%08x spd=%.0fkm/h a=(%.1f,%.1f,%.1f) susp=(%.2f,%.2f) ped=(%u,%u) range=%d sp=%d%% dp=%d%% cf=0x%02x tx=%u\n",
                             vp->name, manual_idx < 0 ? "auto" : "manual",
                             foot_yielding ? ",yield" : "",
                             tel.valid ? (tel.in_vehicle ? "veh" : "foot") : "off",
                             tel.model_hash, tel.speed_mps * 3.6f, tel.a_fwd, tel.a_lat, tel.a_up,
                             tel.roll_rate, tel.pitch_rate, (unsigned)r2_peak, (unsigned)l2_peak,
                             ffb_out.range_deg, ffb_out.spring_pct, ffb_out.damper_pct,
                             ffb_out.const_force, g_ffb_tx_ok);
                    r2_peak = 0;
                    l2_peak = 0;
                }
                rt_log("%s", line);
            }
        }

        if (g_usb < 0 && now >= next_scan) {
            next_scan = now + SCAN_MS * 1000u;
            const int rc = wheel_open();
            if (rc < 0)
                next_scan = now + RETRY_MS * 1000u;
            if (rc > 0 && !told_waiting) {
                told_waiting = 1;
                rt_notify("WheelPad: waiting for the G29. Switch on PS4, power and USB connected");
            } else if (rc < 0 && !told_failed) {
                told_failed = 1;
                rt_notify("WheelPad: found the G29 but cannot read it (error %d). Retrying", -rc);
            } else if (rc == 0) {
                if (g_pad < 0 && vpad_add() != 0) {
                    rt_notify("WheelPad: the console refused the virtual DualSense. See wheelpad.txt");
                    return 1;
                }
                told_waiting = told_failed = 0;
                lost_at = 0;
                login_grace_until = now + 10000000u; /* 10s so user can press X to pick profile */
                memset(&tm, 0, sizeof(tm));
                tm.since = now;
                ffb_synth_reset(&ffb_synth);
                if (active >= 0)
                    build_effective_preset(&presets[active], veh_class, use_veh_range, &eff_preset);
                ffb_synth_step(&ffb_synth, &g_ffb_conf, veh_class, eff_preset.steer_range, &tel,
                               in.pedal[0], in.pedal[1], in.steer, 0.02f, &ffb_out);
                g29_ffb_apply_output(&ffb_out, 1);
                rt_notify("WheelPad FFB %s: G29 connected%s. Press X on the wheel", FFB_VERSION,
                          g_wheel_pid == G29_PID_PS3 ? " (FFB)" : "");
            }
        }

        int got_wheel = 0;
        if (g_usb >= 0) {
            uint8_t r[G29_REPORT_LEN];
            int n = 0;
            for (int i = 0; i < 16 && (n = wheel_read(r)) > 0; i++) {
                wheel_input w;
                if (!g29_read(r, (size_t)n, &w))
                    continue;
                if (!reports++)
                    rt_log("wheel: first report received\n");
                tm.reports++;
                got_wheel = 1;
                dial_report(&dial, &w);
                latched |= w.held;
                if (!have_input || memcmp(&w, &in, sizeof(w)))
                    changed_at = changed_at ? changed_at : now;
                in = w;
                have_input = 1;
            }
            if (use_poll) {
                /* poll() said "ready" but nothing came: if that keeps happening it isn't a real wake-up */
                empty_in_row = got_wheel || n < 0 ? 0 : empty_in_row + 1;
                if (empty_in_row > 2000) {
                    use_poll = 0;
                    rt_log("wheel: poll() keeps waking with no report; using 2ms low-latency timer\n");
                }
            }
            if (n < 0) {
                rt_log("wheel: lost (error %d) after %u reports\n", n, reports);
                wheel_close(0);
                memset(&in, 0, sizeof(in)); /* never leave the gas or a button held */
                in.steer = 32768;
                have_input = 0;
                latched = 0;
                changed_at = 0;
                memset(&dial, 0, sizeof(dial));
                memset(&motion, 0, sizeof(motion));
                lost_at = now;
                next_scan = now + SCAN_MS * 1000u;
            }
        }

        if (g_pad >= 0 && lost_at && now - lost_at > KEEP_PAD_MS * 1000u) {
            vpad_remove();
            lost_at = 0;
            rt_notify("WheelPad: G29 disconnected. Plug it back in to carry on");
        }

        /* Ultra-low-latency DualSense update: runs BEFORE telemetry/FFB and flushes immediately
         * whenever a fresh G29 USB report arrives (rate-limited to <= 500 Hz) or on the steady slot. */
        const int fresh_send = got_wheel && changed_at && (now - last_send_us >= 2000u);
        if (g_pad >= 0 && (now >= next_send || fresh_send)) {
            if (now >= next_send) {
                if (now - next_send > tm.late_max)
                    tm.late_max = now - next_send;
                tm.late_4ms += now - next_send > 4000;
                next_send = now - next_send < period ? next_send + period : now + period;
            } else {
                next_send = now + period;
            }
            last_send_us = now;
            wheel_input w = in;
            w.held = (w.held | latched) & ~(SRC_BIT(SRC_DIAL_CW) | SRC_BIT(SRC_DIAL_CCW));
            w.held |= dial_held(&dial, now / 1000);
            latched = 0;

            /* Plus + Minus cycles manual quick-classes (Auto -> Super -> Muscle -> Sedan -> Off-Road -> Truck -> Bike -> Boat -> Plane -> Auto) */
            const int combo_now = (w.held & (SRC_BIT(SRC_PLUS) | SRC_BIT(SRC_MINUS))) ==
                                  (SRC_BIT(SRC_PLUS) | SRC_BIT(SRC_MINUS));
            if (combo_now)
                w.held &= ~(SRC_BIT(SRC_PLUS) | SRC_BIT(SRC_MINUS));
            if (combo_now && !combo_prev) {
                if (manual_idx < 0)
                    manual_idx = 0;
                else if (++manual_idx >= manual_cycle_n)
                    manual_idx = -1;
                if (manual_idx < 0) {
                    use_veh_range = tel.valid ? 1 : 0;
                    veh_class = tel.valid ? (tel.in_vehicle ? tel.vclass : VEH_CLASS_FOOT) : VEH_CLASS_SPORTS;
                    build_effective_preset(&presets[active], veh_class, use_veh_range, &eff_preset);
                    rt_log("ffb: mode -> Auto (GTA VI 24-class)\n");
                    rt_notify("WheelPad FFB: Auto (GTA VI)");
                } else {
                    veh_class = MANUAL_CYCLE[manual_idx];
                    use_veh_range = 1;
                    build_effective_preset(&presets[active], veh_class, 1, &eff_preset);
                    const veh_profile_t *vp = veh_profile_get(veh_class);
                    rt_log("ffb: manual class -> %s (%d deg)\n", vp->name, eff_preset.steer_range);
                    rt_notify("WheelPad FFB: %s (%d deg)", vp->name, eff_preset.steer_range);
                }
            }
            combo_prev = combo_now;

            steer_motion_update(&motion, &w, now);
            foot_yielding = (g_ffb_conf.foot_yield && manual_idx < 0 && tel.valid && !tel.in_vehicle &&
                             veh_class == VEH_CLASS_FOOT);
            if (w.held & SRC_BIT(SRC_PS))
                login_grace_until = now + 10000000u; /* pressing PS allows picking user with wheel */
            pad_state s;
            int do_send = 1;
            if (foot_yielding) {
                s = PAD_NEUTRAL;
                if (now < login_grace_until) {
                    pad_state tmp;
                    wheel_map(&w, &eff_preset, &tmp);
                    s.buttons = tmp.buttons & (PAD_CROSS | PAD_CIRCLE | PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_PS);
                } else if (w.held & SRC_BIT(SRC_PS)) {
                    s.buttons = PAD_PS;
                }
                if (yield_neutral_sent && s.buttons == yield_last_btns)
                    do_send = 0;
                else {
                    yield_neutral_sent = 1;
                    yield_last_btns = s.buttons;
                }
            } else {
                yield_neutral_sent = 0;
                yield_last_btns = 0;
                wheel_map(&w, &eff_preset, &s);
                if (s.r2 > r2_peak)
                    r2_peak = s.r2;
                if (s.l2 > l2_peak)
                    l2_peak = s.l2;
            }
            const uint64_t t0 = now_us();
            const int rc = do_send ? vpad_send(&s) : 0;
            pthread_mutex_lock(&g_snap_lock);
            g_snap.in = w;
            g_snap.pad = s;
            {
                const veh_profile_t *vp = veh_profile_get(veh_class);
                snprintf(g_web_snap.version, sizeof(g_web_snap.version), "%s", FFB_VERSION);
                g_web_snap.wheel_connected = g_usb >= 0;
                g_web_snap.ffb_native = (g_usb >= 0 && g_wheel_pid == G29_PID_PS3);
                memcpy(g_web_snap.title, title, sizeof(g_web_snap.title));
                snprintf(g_web_snap.preset, sizeof(g_web_snap.preset), "%s", active >= 0 ? presets[active].name : "default");
                snprintf(g_web_snap.veh_name, sizeof(g_web_snap.veh_name), "%s", vp->name);
                g_web_snap.manual_mode = manual_idx >= 0;
                g_web_snap.foot_yielding = foot_yielding;
                g_web_snap.tel_valid = tel.valid;
                g_web_snap.in_vehicle = tel.in_vehicle;
                g_web_snap.model_hash = tel.model_hash;
                g_web_snap.speed_kmh = tel.speed_mps * 3.6f;
                g_web_snap.a_fwd = tel.a_fwd;
                g_web_snap.a_lat = tel.a_lat;
                g_web_snap.a_up = tel.a_up;
                g_web_snap.steer_deg = ((float)w.steer - 32768.0f) * (900.0f / 65536.0f);
                g_web_snap.gas_pct = (int)(w.pedal[0] * 100u / 65535u);
                g_web_snap.brake_pct = (int)(w.pedal[1] * 100u / 65535u);
                g_web_snap.clutch_pct = (int)(w.pedal[2] * 100u / 65535u);
                g_web_snap.r2 = s.r2;
                g_web_snap.l2 = s.l2;
                g_web_snap.handbrake_on = (s.buttons & PAD_R1) ? 1 : 0;
                g_web_snap.range_deg = ffb_out.range_deg > 0 ? ffb_out.range_deg : eff_preset.steer_range;
                g_web_snap.spring_pct = ffb_out.spring_pct;
                g_web_snap.damper_pct = ffb_out.damper_pct;
                g_web_snap.const_pct = ((int)ffb_out.const_force - 128) * 100 / 127;
                g_web_snap.thermal_pct = ffb_out.thermal_pct;
                g_web_snap.led_mask = ffb_out.led_mask;
                g_web_snap.reports_per_s = rate;
                g_web_snap.lag_avg_ms = last_lag_avg;
                g_web_snap.lag_max_ms = last_lag_max;
                g_web_snap.tx_ok = g_ffb_tx_ok;
                if (!g_web_conf_dirty)
                    g_web_snap.conf = g_ffb_conf;
            }
            pthread_mutex_unlock(&g_snap_lock);
            const uint64_t t1 = now_us();
            if (t1 - t0 > tm.ioctl_max)
                tm.ioctl_max = t1 - t0;
            tm.sends++;
            if (changed_at) {
                tm.lag_sum += t1 - changed_at;
                tm.lag_n++;
                if (t1 - changed_at > tm.lag_max)
                    tm.lag_max = t1 - changed_at;
                changed_at = 0;
            }
            if (rc == 0) {
                send_errors = 0;
            } else {
                tm.send_errors++;
                if (++send_errors == 1)
                    rt_log("pad: HID_INSERT_DATA error %d\n", -rc);
                else if (send_errors >= MAX_ERRORS) {
                    rt_notify("WheelPad: the console stopped accepting input (error %d). Send the payload again",
                              -rc);
                    return 1;
                }
            }
        }

        /* 50 Hz read-only GTA VI telemetry + 100 Hz silky FFB interpolation (runs AFTER vpad_send()). */
        if (g_usb >= 0 && now >= next_tel) {
            next_tel = now + 20000u;
            if (g_ffb_conf.auto_vehicle && !strcmp(title, "PPSA38500") && game_pid > 1) {
                (void)gta6_tel_poll(&tel_ctx, game_pid, now, &tel);
            } else {
                memset(&tel, 0, sizeof(tel));
                tel.vclass = VEH_CLASS_SPORTS;
            }

            if (manual_idx >= 0) {
                tel_lost_since = 0;
                const veh_class_t mcls = MANUAL_CYCLE[manual_idx];
                if (veh_class != mcls || !use_veh_range) {
                    veh_class = mcls;
                    use_veh_range = 1;
                    build_effective_preset(&presets[active], veh_class, use_veh_range, &eff_preset);
                }
            } else if (tel.valid) {
                tel_lost_since = 0;
                const veh_class_t target = tel.in_vehicle ? tel.vclass : VEH_CLASS_FOOT;
                if (target != cand_class) {
                    cand_class = target;
                    cand_since = now;
                } else if ((target != veh_class || !use_veh_range) && now - cand_since >= 350000u) {
                    veh_class = target;
                    use_veh_range = 1;
                    build_effective_preset(&presets[active], veh_class, use_veh_range, &eff_preset);
                    const veh_profile_t *vp = veh_profile_get(veh_class);
                    rt_log("ffb: auto vehicle -> %s (model=0x%08x class=%u range=%d gas_c=%d brk_c=%d%s)\n",
                           vp->name, tel.model_hash, tel.gta_class, eff_preset.steer_range,
                           eff_preset.gas_curve, eff_preset.brake_curve,
                           (!tel.in_vehicle && g_ffb_conf.foot_yield) ? ", yielding to DualSense" : "");
                    if (tel.in_vehicle)
                        rt_notify("WheelPad FFB: %s (%d deg)", vp->name, eff_preset.steer_range);
                    else if (g_ffb_conf.foot_yield)
                        rt_notify("WheelPad FFB: On Foot (DualSense priority)");
                }
            } else if (use_veh_range) {
                /* Debounce transient loading-screen / mdbg_copyout dips before resetting range */
                if (!tel_lost_since)
                    tel_lost_since = now;
                else if (now - tel_lost_since >= TEL_LOST_DEBOUNCE_US) {
                    tel_lost_since = 0;
                    use_veh_range = 0;
                    veh_class = VEH_CLASS_SPORTS;
                    build_effective_preset(&presets[active], veh_class, 0, &eff_preset);
                }
            }
        }

        if (g_usb >= 0 && g_wheel_pid == G29_PID_PS3 && g_tx_open && now >= next_ffb) {
            const float dt_s = (float)(now - last_ffb_us) * 1e-6f;
            last_ffb_us = now;
            next_ffb = now + 10000u; /* 100 Hz silky motor interpolation */
            ffb_synth_step(&ffb_synth, &g_ffb_conf, veh_class, eff_preset.steer_range, &tel,
                           in.pedal[0], in.pedal[1], in.steer, dt_s, &ffb_out);
            g29_ffb_apply_output(&ffb_out, 0);
        }

        /* Sleep until the next update is due; cap timer sleep at 2 ms when connected so fresh USB
         * reports from the G29 are picked up and flushed to /dev/hid with sub-millisecond lag. */
        now = now_us();
        uint64_t wait = g_pad >= 0 ? (next_send > now ? next_send - now : 0) : 10000;
        if (g_usb >= 0 && !use_poll && wait > 2000)
            wait = 2000;
        if (g_usb < 0 && wait > 10000)
            wait = 10000;
        if (wait > 50000)
            wait = 50000;
        if (!wait)
            continue;
        struct timespec ts = {0, (long)wait * 1000};
        if (g_usb >= 0 && use_poll) {
            struct pollfd pfd = {g_usb, POLLIN | POLLRDNORM, 0};
            const int pr = ppoll(&pfd, 1, &ts, NULL);
            tm.wakes++;
            if (pr == 0)
                tm.idle_wakes++;
            if (pr < 0 && errno != EINTR) {
                use_poll = 0;
                rt_log("wheel: poll() error %d; using the timer instead\n", errno);
            }
        } else {
            nanosleep(&ts, NULL);
            tm.wakes++;
        }
    }
    rt_log("done: %u wheel reports\n", reports);
    return 0;
}

int main(void)
{
    mkdir(PROBE_DIR, 0777);
    replace_running_copy();
    probe_log_open("wheelpad.txt");
    probe_log("WheelPad %s + ps5-g29-ffb %s starting (pid %d)\n", WHEELPAD_VERSION, FFB_VERSION, getpid());
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGPIPE, SIG_IGN);
    probe_raise_rights();
    install_files();
    bg_init_config();

    pthread_t tid, ctl_tid, web_tid;
    const int have_thread = pthread_create(&tid, NULL, title_thread, NULL) == 0;
    const int have_ctl = pthread_create(&ctl_tid, NULL, ctl_thread, NULL) == 0;
    const int have_web = pthread_create(&web_tid, NULL, web_thread, NULL) == 0;
    if (!have_ctl)
        probe_log("app: cannot start the control service; the WheelPad app won't reach this copy\n");
    if (!have_web)
        probe_log("web: cannot start live cockpit thread\n");
    if (!have_thread)
        probe_log("game: cannot start the game watcher; presets go by wheelpad.conf only\n");

    int rc = 1;
    g_hid = open("/dev/hid", O_RDWR);
    if (g_hid < 0)
        probe_notify("WheelPad: cannot open /dev/hid (error %d)", errno);
    else
        rc = run();

    atomic_store_explicit(&g_quit, 1, memory_order_relaxed);
    vpad_remove();
    wheel_close(1);
    if (g_hid >= 0)
        close(g_hid);
    if (have_thread)
        pthread_join(tid, NULL);
    if (have_ctl)
        pthread_join(ctl_tid, NULL);
    if (have_web)
        pthread_join(web_tid, NULL);
    drain_rt_messages();
    probe_notify("WheelPad: stopped%s", rc ? " after an error. Log: /data/wheelprobe/wheelpad.txt" : ", wheel handed back");
    unlink(STOP_FILE);
    unlink(PID_FILE);
    return rc;
}
