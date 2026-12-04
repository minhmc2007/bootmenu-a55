/*
 * Boot menu and Alpine console for the pre-zygote stage.
 * DRM dumb buffer first, fbdev as fallback.
 */

#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <dirent.h>
#include <time.h>
#include <signal.h>
#include <ctype.h>
#include <limits.h>
#include <sched.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <linux/input.h>
#include <arpa/inet.h>

#include "font.h"

#define DEF_TITLE    "Android Boot Menu"
#define DEF_ALPINE   "/data/local/alpine"
#define DEF_TIMEOUT  300

#define EV_KEY_          0x01
#define EV_ABS_          0x03
#define KEY_VOLUMEDOWN_  114
#define KEY_VOLUMEUP_    115
#define KEY_POWER_       116
#define KEY_BTN_TOUCH_   330
#define ABS_MT_POSITION_X_ 0x35
#define ABS_MT_POSITION_Y_ 0x36
#define ABS_MT_TRACKING_ID_ 0x39
#define KEY_MAX_BITS     96

#define COL_BG      0x050708
#define COL_PANEL   0x0c1116
#define COL_GREEN   0x39dc78
#define COL_GREEN_D 0x1f5c3a
#define COL_WHITE   0xf0f0f0
#define COL_DIM     0x8a929c
#define COL_SEL     0x14261c
#define COL_RED     0xd05050

#define DOS_BG       0x000000
#define DOS_FG       0xaaaaaa
#define DOS_BRIGHT   0xffffff
#define DOS_DIM      0x6e6e6e
#define DOS_FRAME    0x8c8c8c
#define DOS_TITLE_BG 0x262626
#define DOS_SEL_BG   0xaaaaaa
#define DOS_SEL_FG   0x000000
#define DOS_WARN     0xfc5454

#define TERM_MAX_COLS 200
#define TERM_MAX_ROWS 120

/* linux ABI structures (self-defined, no kernel headers) */

struct bm_bitfield { uint32_t offset, length, msb_right; };

struct bm_fb_var {
    uint32_t xres, yres, xres_virtual, yres_virtual, xoffset, yoffset;
    uint32_t bits_per_pixel, grayscale;
    struct bm_bitfield red, green, blue, transp;
    uint32_t nonstd, activate, height, width, accel_flags;
    uint32_t pixclock, left_margin, right_margin, upper_margin, lower_margin;
    uint32_t hsync_len, vsync_len, sync, vmode, rotate, colorspace;
    uint32_t reserved[4];
};

struct bm_fb_fix {
    char id[16];
    unsigned long smem_start;   /* 8 bytes on aarch64 */
    uint32_t smem_len;
    uint32_t type, type_aux, visual;
    uint16_t xpanstep, ypanstep, ywrapstep;
    uint32_t line_length;
    unsigned long mmio_start;
    uint32_t mmio_len, accel;
    uint16_t capabilities[2];
};

#define BM_FBIOGET_VSCREENINFO 0x4600
#define BM_FBIOPUT_VSCREENINFO 0x4601
#define BM_FBIOGET_FSCREENINFO 0x4602
#define BM_FBIOBLANK           0x4611
#define BM_FB_ACTIVATE_FORCE   0x80
#define BM_FB_BLANK_UNBLANK    0

/* evdev: two int64 timeval members on LP64 */
struct bm_input_event {
    int64_t tsec, tusec;
    uint16_t type, code;
    int32_t value;
};

struct bm_absinfo {
    int32_t value, minimum, maximum, fuzz, flat, resolution;
};

#define BM_EVIOCGBIT(len) _IOC(_IOC_READ, 'E', 0x20 + EV_KEY_, (len))
#define BM_EVIOCGBIT_EV(ev, len) _IOC(_IOC_READ, 'E', 0x20 + (ev), (len))
#define BM_EVIOCGABS(abs) _IOC(_IOC_READ, 'E', 0x40 + (abs), sizeof(struct bm_absinfo))

/* DRM mode structures - field order and sizes must match the kernel */
struct bm_modeinfo {
    uint32_t clock;
    uint16_t hdisplay, hsync_start, hsync_end, htotal, hskew;
    uint16_t vdisplay, vsync_start, vsync_end, vtotal, vscan;
    uint32_t vrefresh, flags, type;
    char name[32];
};

struct bm_card_res {
    uint64_t fb_id_ptr, crtc_id_ptr, connector_id_ptr, encoder_id_ptr;
    uint32_t count_fbs, count_crtcs, count_connectors, count_encoders;
    uint32_t min_width, max_width, min_height, max_height;
};

struct bm_get_connector {
    uint64_t encoders_ptr, modes_ptr, props_ptr, prop_values_ptr;
    uint32_t count_modes, count_props, count_encoders;
    uint32_t encoder_id, connector_id, connector_type, connector_type_id;
    uint32_t connection, mm_width, mm_height, subpixel;
};

struct bm_get_encoder {
    uint32_t encoder_id, encoder_type, crtc_id, possible_crtcs, possible_clones;
};

struct bm_create_dumb {
    uint32_t height, width, bpp, flags, handle, pitch;
    uint64_t size;
};

struct bm_map_dumb { uint64_t handle; uint64_t offset; };

struct bm_mode_get_property {
    uint64_t values_ptr, enum_blob_ptr;
    uint32_t prop_id, flags;
    char name[32];
    uint32_t count_values, count_enum_blobs;
};

struct bm_set_property {
    uint64_t value;
    uint32_t prop_id, connector_id;
};

struct bm_fb_dirty {
    uint32_t fb_id, flags, color, num_clips;
    uint64_t clips_ptr;
};

struct bm_fb_cmd {
    uint32_t fb_id, width, height, pitch, bpp, depth, handle;
};

struct bm_crtc {
    uint64_t set_connectors_ptr;
    uint32_t count_connectors, crtc_id, fb_id, x, y, gamma_size;
    uint32_t mode_valid;
    struct bm_modeinfo mode;
};

struct bm_page_flip {
    uint32_t crtc_id, fb_id, flags, reserved;
    uint64_t user_data;
};

#define BM_DRM_SET_MASTER      _IO('d', 0x1e)
#define BM_DRM_DROP_MASTER     _IO('d', 0x1f)
#define BM_DRM_GETRESOURCES    _IOWR('d', 0xA0, struct bm_card_res)
#define BM_DRM_GETCRTC         _IOWR('d', 0xA1, struct bm_crtc)
#define BM_DRM_SETCRTC         _IOWR('d', 0xA2, struct bm_crtc)
#define BM_DRM_GETENCODER      _IOWR('d', 0xA6, struct bm_get_encoder)
#define BM_DRM_GETCONNECTOR    _IOWR('d', 0xA7, struct bm_get_connector)
#define BM_DRM_GETPROPERTY     _IOWR('d', 0xAA, struct bm_mode_get_property)
#define BM_DRM_SETPROPERTY     _IOWR('d', 0xAB, struct bm_set_property)
#define BM_DRM_ADDFB           _IOWR('d', 0xAE, struct bm_fb_cmd)
#define BM_DRM_PAGE_FLIP       _IOWR('d', 0xB0, struct bm_page_flip)
#define BM_DRM_DIRTYFB         _IOWR('d', 0xB1, struct bm_fb_dirty)
#define BM_DRM_CREATE_DUMB     _IOWR('d', 0xB2, struct bm_create_dumb)
#define BM_DRM_MAP_DUMB        _IOWR('d', 0xB3, struct bm_map_dumb)

#define BM_DRM_MODE_CONNECTED  1
#define BM_DRM_MODE_PREFERRED  (1 << 6)

/* exit codes (documented for the shell wrapper) */
#define EXIT_POWER    0   /* power key pressed -> continue boot      */
#define EXIT_TIMEOUT  2   /* no key within timeout -> continue boot  */
#define EXIT_FAILOPEN 3   /* cannot work (no keys / fatal) -> continue immediately */
#define EXIT_FATAL    4   /* unexpected error                        */

static int g_logfd = -1;

static void bm_log(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    time_t t = time(NULL);
    struct tm tmv;
    int n;
    localtime_r(&t, &tmv);
    n = snprintf(buf, sizeof(buf), "%02d-%02d %02d:%02d:%02d ",
                 tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    va_start(ap, fmt);
    n += vsnprintf(buf + n, sizeof(buf) - n - 1, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(buf) - 2) n = (int)sizeof(buf) - 2;
    buf[n] = '\n';
    buf[n + 1] = 0;
    if (g_logfd >= 0) {
        ssize_t r = write(g_logfd, buf, n + 1);
        (void)r;
    }
    fputs(buf, stderr);
}

typedef struct { int w, h; uint32_t *px; } canvas;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void cnv_fill(canvas *c, uint32_t rgb)
{
    size_t n = (size_t)c->w * c->h;
    for (size_t i = 0; i < n; i++) c->px[i] = rgb;
}

static void cnv_rect(canvas *c, int x, int y, int w, int h, uint32_t rgb)
{
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            if (i >= 0 && j >= 0 && i < c->w && j < c->h)
                c->px[j * (size_t)c->w + i] = rgb;
}

static int text_w(int scale, const char *s)
{
    int w = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p >= BM_FONT_FIRST && *p < BM_FONT_FIRST + BM_FONT_N)
            w += bm_font[*p - BM_FONT_FIRST][1] * scale;
    }
    return w;
}

static void cnv_char(canvas *c, int x, int y, int scale, uint32_t rgb, unsigned ch)
{
    if (ch < BM_FONT_FIRST || ch >= BM_FONT_FIRST + BM_FONT_N) return;
    const unsigned char *g = bm_font[ch - BM_FONT_FIRST];
    int gw = g[0];
    for (int gy = 0; gy < BM_FONT_H; gy++) {
        const unsigned char *row = g + 2 + gy * BM_FONT_ROW_BYTES;
        for (int gx = 0; gx < gw && gx < 24; gx++)
            if (row[gx >> 3] & (0x80 >> (gx & 7)))
                cnv_rect(c, x + gx * scale, y + gy * scale, scale, scale, rgb);
    }
}

static void cnv_text(canvas *c, int x, int y, int scale, uint32_t rgb, const char *s)
{
    int cx = x;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned ch = *p;
        if (ch < BM_FONT_FIRST || ch >= BM_FONT_FIRST + BM_FONT_N) continue;
        cnv_char(c, cx, y, scale, rgb, ch);
        cx += bm_font[ch - BM_FONT_FIRST][1] * scale;
    }
}

static void cnv_text_center(canvas *c, int y, int scale, uint32_t rgb, const char *s)
{
    cnv_text(c, (c->w - text_w(scale, s)) / 2, y, scale, rgb, s);
}

static void cnv_text_fit_center(canvas *c, int y, int scale, uint32_t rgb, const char *s)
{
    int max = c->w * 84 / 100;
    while (scale > 1 && text_w(scale, s) > max) scale--;
    cnv_text_center(c, y, scale, rgb, s);
}

static const char *g_title = DEF_TITLE;
static const char *g_alpine_root = DEF_ALPINE;
static const char *g_vibepath = "/sys/class/timed_output/vibrator/enable";
static int g_vib_fd = -1;
static int g_vib_effect = -1;
static int g_vib_tried;
static const char *g_notice = "";
static char g_notice_buf[PATH_MAX + 48];
static int g_soft = 0;
static int g_alpine_ok = 0;
static char g_kernel[128] = "";
static char g_ram[64] = "";

static void alpine_check(void)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/bin/busybox", g_alpine_root);
    g_alpine_ok = access(path, F_OK) == 0;
}

static void read_sysinfo(void)
{
    struct utsname u;
    if (uname(&u) == 0)
        snprintf(g_kernel, sizeof(g_kernel), "%s", u.release);

    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return;
    char line[128];
    long long total = 0, avail = 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "MemTotal: %lld kB", &total) == 1) continue;
        if (sscanf(line, "MemAvailable: %lld kB", &avail) == 1) continue;
    }
    fclose(f);
    if (total > 0)
        snprintf(g_ram, sizeof(g_ram), "RAM %lld / %lld MB",
                 (total - avail) / 1024, total / 1024);
}

typedef struct display {
    int type;              /* 0 none, 1 fbdev, 2 drm, 3 test/ppm */
    int w, h;
    int fb_fd;
    uint8_t *fb_map;
    size_t fb_maplen;
    struct bm_fb_fix fix;
    struct bm_fb_var var;
    int drm_fd;
    uint32_t drm_fb_id[2], drm_crtc_id, drm_conn_id;
    int drm_master;
    struct bm_modeinfo drm_mode;
    uint8_t *drm_map[2];
    size_t drm_maplen[2];
    uint32_t drm_pitch;
    int drm_front;      /* buffer currently scanned out */
    int dirty_logged;
    int flip_logged;
    int flip_ok;
    char test_path[256];
} display;

static display g_disp;

static int fb_open(const char *path)
{
    memset(&g_disp, 0, sizeof(g_disp));
    g_disp.fb_fd = open(path, O_RDWR);
    if (g_disp.fb_fd < 0) {
        bm_log("fbdev: open %s failed: %s", path, strerror(errno));
        return 0;
    }
    if (ioctl(g_disp.fb_fd, BM_FBIOGET_VSCREENINFO, &g_disp.var) < 0 ||
        ioctl(g_disp.fb_fd, BM_FBIOGET_FSCREENINFO, &g_disp.fix) < 0) {
        bm_log("fbdev: fb ioctls failed: %s", strerror(errno));
        close(g_disp.fb_fd);
        g_disp.fb_fd = -1;
        return 0;
    }
    if (g_disp.var.bits_per_pixel != 16 && g_disp.var.bits_per_pixel != 32) {
        bm_log("fbdev: unsupported bpp %u", g_disp.var.bits_per_pixel);
        close(g_disp.fb_fd);
        g_disp.fb_fd = -1;
        return 0;
    }
    g_disp.fb_map = (uint8_t *)mmap(NULL, g_disp.fix.smem_len, PROT_READ | PROT_WRITE,
                                    MAP_SHARED, g_disp.fb_fd, 0);
    if (g_disp.fb_map == MAP_FAILED) {
        bm_log("fbdev: mmap failed: %s", strerror(errno));
        g_disp.fb_map = NULL;
        close(g_disp.fb_fd);
        g_disp.fb_fd = -1;
        return 0;
    }
    g_disp.type = 1;
    g_disp.w = (int)g_disp.var.xres;
    g_disp.h = (int)g_disp.var.yres;
    g_disp.fb_maplen = g_disp.fix.smem_len;
    bm_log("fbdev: %s %ux%u bpp=%u line=%u (%s), rotate=%u",
         path, g_disp.var.xres, g_disp.var.yres, g_disp.var.bits_per_pixel,
         g_disp.fix.line_length, g_disp.fix.id, g_disp.var.rotate);
    return 1;
}

/*
 * After a soft reboot, SurfaceFlinger (now stopped) last programmed the
 * framebuffer. Writing the fbdev buffer alone leaves the old composed frame
 * on screen. A forced set_par puts fbdev's own buffer on the CRTC.
 */
static int fb_takeover(void)
{
    for (int attempt = 0; attempt < 10; attempt++) {
        struct bm_fb_var v = g_disp.var;
        v.activate = BM_FB_ACTIVATE_FORCE;
        if (ioctl(g_disp.fb_fd, BM_FBIOPUT_VSCREENINFO, &v) == 0) {
            ioctl(g_disp.fb_fd, BM_FBIOBLANK, BM_FB_BLANK_UNBLANK);
            if (ioctl(g_disp.fb_fd, BM_FBIOGET_VSCREENINFO, &v) == 0) {
                g_disp.var = v;
                g_disp.w = (int)v.xres;
                g_disp.h = (int)v.yres;
            }
            bm_log("fbdev: forced set_par, fbdev buffer is on screen now");
            return 1;
        }
        if (attempt == 0)
            bm_log("fbdev: set_par failed: %s - retrying", strerror(errno));
        struct timespec ts = { 0, 300000000 };
        nanosleep(&ts, NULL);
    }
    bm_log("fbdev: could not take the display over: %s", strerror(errno));
    return 0;
}

static void fb_commit(canvas *c)
{
    struct bm_fb_var *v = &g_disp.var;
    struct bm_fb_fix *f = &g_disp.fix;
    int bpp = v->bits_per_pixel / 8;
    uint32_t min_line = (uint32_t)(v->xres * v->bits_per_pixel / 8);
    uint32_t line_len = f->line_length;
    if (line_len < min_line) line_len = min_line;   /* some drivers report a short line_length */
    uint32_t rl = v->red.length, gl = v->green.length, bl = v->blue.length;
    uint32_t ro = v->red.offset, go = v->green.offset, bo = v->blue.offset;
    if (rl == 0 || gl == 0 || bl == 0) { rl = 8; gl = 8; bl = 8; ro = 16; go = 8; bo = 0; }

    for (int y = 0; y < c->h && (uint32_t)y < v->yres; y++) {
        int fy = y + (int)v->yoffset;
        if (fy < 0 || (uint32_t)fy >= v->yres_virtual) continue;
        uint8_t *row = g_disp.fb_map + (size_t)fy * line_len;
        for (int x = 0; x < c->w && (uint32_t)x < v->xres; x++) {
            uint32_t rgb = c->px[y * (size_t)c->w + x];
            uint32_t r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
            int fx = x + (int)v->xoffset;
            size_t off = (size_t)fx * bpp;
            if (off + (size_t)bpp > line_len) continue;
            if (bpp == 4) {
                uint32_t rv = rl >= 8 ? r : (r >> (8 - rl));
                uint32_t gv = gl >= 8 ? g : (g >> (8 - gl));
                uint32_t bv = bl >= 8 ? b : (b >> (8 - bl));
                uint32_t word = (rv << ro) | (gv << go) | (bv << bo);
                memcpy(row + off, &word, 4);
            } else {
                uint32_t rv = r >> (8 - rl);
                uint32_t gv = g >> (8 - gl);
                uint32_t bv = b >> (8 - bl);
                uint16_t word = (uint16_t)((rv << ro) | (gv << go) | (bv << bo));
                memcpy(row + off, &word, 2);
            }
        }
    }
}

static int drm_setup_crtc(display *d, struct bm_card_res *res, uint32_t *crtc_ids,
                          uint32_t *conn_ids)
{
    for (uint32_t ci = 0; ci < res->count_connectors; ci++) {
        uint32_t conn_id = conn_ids[ci];
        struct bm_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = conn_id;
        conn.count_modes = 0;              /* first call: learn the mode count */
        conn.modes_ptr = 0;
        if (ioctl(d->drm_fd, BM_DRM_GETCONNECTOR, &conn) < 0) {
            bm_log("drm: getconnector(%u) failed: %s", conn_id, strerror(errno));
            continue;
        }
        bm_log("drm: connector %u type=%u status=%u modes=%u enc=%u",
               conn_id, conn.connector_type, conn.connection,
               conn.count_modes, conn.encoder_id);
        if (conn.count_modes == 0)
            continue;
        if (conn.connection != BM_DRM_MODE_CONNECTED)
            bm_log("drm: connector %u is not marked connected, trying anyway", conn_id);

        /* The kernel copies modes only when the offered count is large enough. */
        uint32_t total = conn.count_modes;
        if (total > 256) total = 256;
        struct bm_modeinfo *modes = calloc(total, sizeof(struct bm_modeinfo));
        if (!modes) continue;
        conn.modes_ptr = (uint64_t)(uintptr_t)modes;
        conn.count_modes = total;
        /* The kernel copies props/encoders when their counts are nonzero and
         * does not check the pointers; clear the counts from the first call. */
        conn.props_ptr = 0;
        conn.prop_values_ptr = 0;
        conn.count_props = 0;
        conn.encoders_ptr = 0;
        conn.count_encoders = 0;
        if (ioctl(d->drm_fd, BM_DRM_GETCONNECTOR, &conn) < 0) {
            bm_log("drm: getconnector(%u) modes failed: %s", conn_id, strerror(errno));
            free(modes);
            continue;
        }
        uint32_t nmodes = conn.count_modes;
        if (nmodes > total) nmodes = total;
        if (nmodes == 0 || !modes[0].hdisplay) {
            free(modes);
            continue;
        }
        struct bm_modeinfo best = modes[0];
        for (uint32_t m = 0; m < nmodes; m++)
            if (modes[m].type & BM_DRM_MODE_PREFERRED && modes[m].hdisplay) {
                best = modes[m];
                break;
            }
        free(modes);
        struct bm_get_encoder enc;
        memset(&enc, 0, sizeof(enc));
        enc.encoder_id = conn.encoder_id;
        uint32_t crtc_id = 0;
        if (conn.encoder_id && ioctl(d->drm_fd, BM_DRM_GETENCODER, &enc) == 0) {
            bm_log("drm: encoder %u type=%u crtc=%u possible_crtcs=%x",
                   enc.encoder_id, enc.encoder_type, enc.crtc_id, enc.possible_crtcs);
            if (enc.crtc_id) {
                crtc_id = enc.crtc_id;
            } else {
                for (uint32_t k = 0; k < res->count_crtcs; k++) {
                    if (enc.possible_crtcs & (1u << k)) { crtc_id = crtc_ids[k]; break; }
                }
            }
        }
        if (!crtc_id) {
            for (uint32_t k = 0; k < res->count_crtcs; k++) { crtc_id = crtc_ids[k]; break; }
        }
        d->drm_conn_id = conn_id;
        d->drm_crtc_id = crtc_id;

        /* Reuse the connector's preferred mode. A CRTC left disabled by the
         * framework may report mode_valid with zeroed timing fields. */
        struct bm_crtc crtc;
        memset(&crtc, 0, sizeof(crtc));
        crtc.crtc_id = crtc_id;
        if (ioctl(d->drm_fd, BM_DRM_GETCRTC, &crtc) == 0 && crtc.mode_valid)
            bm_log("drm: crtc %u current mode clock=%u %ux%u flags=%x",
                   crtc_id, crtc.mode.clock, crtc.mode.hdisplay,
                   crtc.mode.vdisplay, crtc.mode.flags);
        d->drm_mode = best;
        bm_log("drm: using mode clock=%u %ux%u flags=%x",
               best.clock, best.hdisplay, best.vdisplay, best.flags);

        d->w = (int)d->drm_mode.hdisplay;
        d->h = (int)d->drm_mode.vdisplay;
        bm_log("drm: connector %u -> crtc %u, mode %ux%u%s", conn_id, crtc_id,
             d->w, d->h, d->drm_mode.name);
        return 1;
    }
    return 0;
}

static void drm_power_on(display *d)
{
    if (!d->drm_conn_id) return;
    struct bm_get_connector conn;
    memset(&conn, 0, sizeof(conn));
    conn.connector_id = d->drm_conn_id;
    conn.count_props = 64;
    uint32_t ids[64];
    uint64_t vals[64];
    memset(ids, 0, sizeof(ids));
    memset(vals, 0, sizeof(vals));
    conn.props_ptr = (uint64_t)(uintptr_t)ids;
    conn.prop_values_ptr = (uint64_t)(uintptr_t)vals;
    if (ioctl(d->drm_fd, BM_DRM_GETCONNECTOR, &conn) < 0) return;
    uint32_t n = conn.count_props;
    if (n > 64) n = 64;
    for (uint32_t i = 0; i < n; i++) {
        struct bm_mode_get_property p;
        memset(&p, 0, sizeof(p));
        p.prop_id = ids[i];
        if (ioctl(d->drm_fd, BM_DRM_GETPROPERTY, &p) < 0) continue;
        if (strncmp(p.name, "DPMS", 4) != 0 || p.name[4] != 0) continue;
        struct bm_set_property sp;
        memset(&sp, 0, sizeof(sp));
        sp.value = 0; /* DRM_MODE_DPMS_ON */
        sp.prop_id = ids[i];
        sp.connector_id = d->drm_conn_id;
        if (ioctl(d->drm_fd, BM_DRM_SETPROPERTY, &sp) == 0)
            bm_log("drm: connector %u DPMS on", d->drm_conn_id);
        else
            bm_log("drm: DPMS on failed: %s", strerror(errno));
        return;
    }
}

static int drm_add_fb(int idx)
{
    struct bm_create_dumb dumb;
    memset(&dumb, 0, sizeof(dumb));
    dumb.height = (uint32_t)g_disp.h;
    dumb.width = (uint32_t)g_disp.w;
    dumb.bpp = 32;
    if (ioctl(g_disp.drm_fd, BM_DRM_CREATE_DUMB, &dumb) < 0) {
        bm_log("drm: create_dumb failed: %s", strerror(errno));
        return 0;
    }
    struct bm_map_dumb mapd;
    memset(&mapd, 0, sizeof(mapd));
    mapd.handle = dumb.handle;
    if (ioctl(g_disp.drm_fd, BM_DRM_MAP_DUMB, &mapd) < 0) {
        bm_log("drm: map_dumb failed: %s", strerror(errno));
        return 0;
    }
    uint8_t *map = (uint8_t *)mmap(NULL, dumb.size, PROT_READ | PROT_WRITE,
                                   MAP_SHARED, g_disp.drm_fd, (off_t)mapd.offset);
    if (map == MAP_FAILED) {
        bm_log("drm: mmap dumb buffer failed: %s", strerror(errno));
        return 0;
    }
    struct bm_fb_cmd addfb;
    memset(&addfb, 0, sizeof(addfb));
    addfb.width = dumb.width; addfb.height = dumb.height;
    addfb.pitch = dumb.pitch; addfb.bpp = 32; addfb.depth = 24;
    addfb.handle = dumb.handle;
    if (ioctl(g_disp.drm_fd, BM_DRM_ADDFB, &addfb) < 0) {
        bm_log("drm: addfb failed: %s", strerror(errno));
        munmap(map, dumb.size);
        return 0;
    }
    g_disp.drm_map[idx] = map;
    g_disp.drm_maplen[idx] = dumb.size;
    g_disp.drm_fb_id[idx] = addfb.fb_id;
    g_disp.drm_pitch = dumb.pitch;
    if (idx == 0)
        bm_log("drm: dumb width=%u height=%u bpp=%u pitch=%u size=%llu handle=%u",
               dumb.width, dumb.height, dumb.bpp, dumb.pitch,
               (unsigned long long)dumb.size, dumb.handle);
    return 1;
}

static void drm_release(void)
{
    for (int i = 0; i < 2; i++) {
        if (g_disp.drm_map[i]) {
            munmap(g_disp.drm_map[i], g_disp.drm_maplen[i]);
            g_disp.drm_map[i] = NULL;
        }
    }
    if (g_disp.drm_fd < 0) return;
    if (g_disp.drm_master)
        ioctl(g_disp.drm_fd, BM_DRM_DROP_MASTER);
    g_disp.drm_master = 0;
    close(g_disp.drm_fd);
    g_disp.drm_fd = -1;
}

static int drm_set_mode(uint32_t fb_id)
{
    struct bm_crtc set;
    memset(&set, 0, sizeof(set));
    set.set_connectors_ptr = (uint64_t)(uintptr_t)&g_disp.drm_conn_id;
    set.count_connectors = 1;
    set.crtc_id = g_disp.drm_crtc_id;
    set.fb_id = fb_id;
    set.x = 0; set.y = 0;
    set.mode_valid = 1;
    set.mode = g_disp.drm_mode;
    int rc = -1;
    for (int attempt = 0; attempt < 8; attempt++) {
        rc = ioctl(g_disp.drm_fd, BM_DRM_SETCRTC, &set);
        if (rc == 0) break;
        if (attempt == 0)
            bm_log("drm: setcrtc failed: %s - retrying", strerror(errno));
        struct timespec ts = { 0, 250000000 };
        nanosleep(&ts, NULL);
    }
    if (rc < 0) return 0;
    struct bm_crtc now;
    memset(&now, 0, sizeof(now));
    now.crtc_id = g_disp.drm_crtc_id;
    if (ioctl(g_disp.drm_fd, BM_DRM_GETCRTC, &now) == 0)
        bm_log("drm: setcrtc ok, crtc fb=%u valid=%u %ux%u",
               now.fb_id, now.mode_valid, now.mode.hdisplay, now.mode.vdisplay);
    else
        bm_log("drm: setcrtc ok (fb %u), getcrtc readback failed: %s",
               fb_id, strerror(errno));
    return 1;
}

static int drm_open(const char *path)
{
    memset(&g_disp, 0, sizeof(g_disp));
    g_disp.drm_fd = open(path, O_RDWR | O_CLOEXEC);
    if (g_disp.drm_fd < 0) {
        bm_log("drm: open %s failed: %s", path, strerror(errno));
        return 0;
    }
    uint32_t fb_ids[64], crtc_ids[64], conn_ids[64], enc_ids[64];
    memset(fb_ids, 0, sizeof(fb_ids));
    memset(crtc_ids, 0, sizeof(crtc_ids));
    memset(conn_ids, 0, sizeof(conn_ids));
    memset(enc_ids, 0, sizeof(enc_ids));
    struct bm_card_res res;
    memset(&res, 0, sizeof(res));
    res.fb_id_ptr = (uint64_t)(uintptr_t)fb_ids;
    res.crtc_id_ptr = (uint64_t)(uintptr_t)crtc_ids;
    res.connector_id_ptr = (uint64_t)(uintptr_t)conn_ids;
    res.encoder_id_ptr = (uint64_t)(uintptr_t)enc_ids;
    res.count_fbs = 64; res.count_crtcs = 64; res.count_connectors = 64; res.count_encoders = 64;
    if (ioctl(g_disp.drm_fd, BM_DRM_GETRESOURCES, &res) < 0) {
        bm_log("drm: getresources failed: %s", strerror(errno));
        close(g_disp.drm_fd);
        g_disp.drm_fd = -1;
        return 0;
    }
    bm_log("drm: %s fbs=%u crtcs=%u connectors=%u encoders=%u",
           path, res.count_fbs, res.count_crtcs, res.count_connectors, res.count_encoders);
    /* getresources copies nothing when counts exceed the arrays; no phone
     * needs more than 64 of any resource. */
    if (res.count_fbs > 64 || res.count_crtcs > 64 ||
        res.count_connectors > 64 || res.count_encoders > 64) {
        bm_log("drm: too many resources (%u/%u/%u/%u)",
               res.count_fbs, res.count_crtcs, res.count_connectors, res.count_encoders);
        close(g_disp.drm_fd);
        g_disp.drm_fd = -1;
        return 0;
    }
    if (!drm_setup_crtc(&g_disp, &res, crtc_ids, conn_ids)) {
        bm_log("drm: no connected connector with a mode");
        close(g_disp.drm_fd);
        g_disp.drm_fd = -1;
        return 0;
    }

    /* SurfaceFlinger may still be releasing master right after a soft reboot. */
    for (int attempt = 0; attempt < 8; attempt++) {
        if (ioctl(g_disp.drm_fd, BM_DRM_SET_MASTER) == 0) {
            g_disp.drm_master = 1;
            break;
        }
        if (attempt == 0)
            bm_log("drm: SET_MASTER failed: %s - retrying", strerror(errno));
        struct timespec ts = { 0, 250000000 };
        nanosleep(&ts, NULL);
    }
    if (!g_disp.drm_master)
        bm_log("drm: no master, trying setcrtc anyway");

    /* The composer's teardown can leave the CRTC enabled with no planes, and
     * the DPU then only does a partial update that never re-enables the panel.
     * Disable first so the following setcrtc is a full modeset. */
    struct bm_crtc off;
    memset(&off, 0, sizeof(off));
    off.crtc_id = g_disp.drm_crtc_id;
    if (ioctl(g_disp.drm_fd, BM_DRM_SETCRTC, &off) == 0)
        bm_log("drm: crtc %u disabled for a clean modeset", g_disp.drm_crtc_id);
    else
        bm_log("drm: crtc disable failed: %s (continuing)", strerror(errno));

    for (int i = 0; i < 2; i++) {
        if (!drm_add_fb(i)) {
            drm_release();
            return 0;
        }
    }
    if (!drm_set_mode(g_disp.drm_fb_id[0])) {
        bm_log("drm: setcrtc failed: %s - releasing master so the framework can start",
               strerror(errno));
        drm_release();
        return 0;
    }
    g_disp.drm_front = 0;
    drm_power_on(&g_disp);
    g_disp.type = 2;
    return 1;
}

static void drm_commit(canvas *c)
{
    for (int b = 0; b < 2; b++) {
        if (!g_disp.drm_map[b]) continue;
        for (int y = 0; y < c->h; y++) {
            size_t off = (size_t)y * g_disp.drm_pitch;
            if (off + (size_t)c->w * 4 > g_disp.drm_maplen[b]) break;
            memcpy(g_disp.drm_map[b] + off, c->px + (size_t)y * c->w,
                   (size_t)c->w * 4); /* XRGB8888 LE == 0x00RRGGBB */
        }
    }
    struct bm_fb_dirty dirty;
    memset(&dirty, 0, sizeof(dirty));
    dirty.fb_id = g_disp.drm_fb_id[g_disp.drm_front];
    if (ioctl(g_disp.drm_fd, BM_DRM_DIRTYFB, &dirty) < 0 && !g_disp.dirty_logged) {
        g_disp.dirty_logged = 1;
        bm_log("drm: dirtyfb failed: %s", strerror(errno));
    }
}

/* The DPU parks the panel in self refresh 50 ms after the last commit, and a
 * hibernated CRTC shows nothing until the next full modeset. Flip between the
 * two buffers while the menu waits so it never gets there. */
static void drm_keepalive(void)
{
    static long long last_ms;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    long long now = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    if (last_ms && now - last_ms < 30) return;
    last_ms = now;

    int next = 1 - g_disp.drm_front;
    struct bm_page_flip flip;
    memset(&flip, 0, sizeof(flip));
    flip.crtc_id = g_disp.drm_crtc_id;
    flip.fb_id = g_disp.drm_fb_id[next];
    if (ioctl(g_disp.drm_fd, BM_DRM_PAGE_FLIP, &flip) == 0) {
        if (!g_disp.flip_ok) {
            g_disp.flip_ok = 1;
            bm_log("drm: page flip ok");
        }
        g_disp.drm_front = next;
        g_disp.flip_logged = 0;
        return;
    }
    int err = errno;
    if (!g_disp.flip_logged) {
        g_disp.flip_logged = 1;
        bm_log("drm: page flip failed: %s", strerror(err));
    }
    /* EINVAL means the CRTC went to self refresh, which rejects legacy flips. */
    if (err == EINVAL && drm_set_mode(g_disp.drm_fb_id[g_disp.drm_front]))
        g_disp.flip_logged = 0;
}

static void test_commit(canvas *c)
{
    FILE *f = fopen(g_disp.test_path, "wb");
    if (!f) { bm_log("test: cannot open %s: %s", g_disp.test_path, strerror(errno)); return; }
    fprintf(f, "P6\n%d %d\n255\n", c->w, c->h);
    for (int y = 0; y < c->h; y++) {
        for (int x = 0; x < c->w; x++) {
            uint32_t p = c->px[y * (size_t)c->w + x];
            unsigned char rgb[3] = { (unsigned char)(p >> 16), (unsigned char)(p >> 8), (unsigned char)p };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
    bm_log("test: wrote %s (%dx%d)", g_disp.test_path, c->w, c->h);
}

static void disp_commit(canvas *c)
{
    switch (g_disp.type) {
    case 1: fb_commit(c); break;
    case 2: drm_commit(c); break;
    case 3: test_commit(c); break;
    default: break;
    }
}

#define MAX_KEYS 12
static struct pollfd g_kfds[MAX_KEYS];
static int g_kfd_ids[MAX_KEYS];
static char g_kdev_names[MAX_KEYS][64];
static int g_nkeys = 0;

struct key_event { int code, value; };

static int key_present(const unsigned char *bits, int code)
{
    return bits[code / 8] & (1u << (code % 8));
}

static int input_scan(void)
{
    DIR *d = opendir("/dev/input");
    if (!d) {
        bm_log("input: opendir /dev/input failed: %s", strerror(errno));
        return 0;
    }
    struct dirent *de;
    while ((de = readdir(d)) && g_nkeys < MAX_KEYS) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[280];
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned char keybits[KEY_MAX_BITS];
        memset(keybits, 0, sizeof(keybits));
        if (ioctl(fd, BM_EVIOCGBIT(sizeof(keybits)), keybits) < 0) {
            close(fd);
            continue;
        }
        int has_power = key_present(keybits, KEY_POWER_);
        int has_up = key_present(keybits, KEY_VOLUMEUP_);
        int has_down = key_present(keybits, KEY_VOLUMEDOWN_);
        if (!has_power && !has_up && !has_down) { close(fd); continue; }
        char name[64] = "?";
        if (ioctl(fd, _IOC(_IOC_READ, 'E', 0x06, sizeof(name) - 1), name) < 0)
            name[0] = '?', name[1] = 0;
        bm_log("input: %s (%s) power=%d volup=%d voldown=%d - watching",
               path, name, has_power, has_up, has_down);
        g_kfds[g_nkeys].fd = fd;
        g_kfds[g_nkeys].events = POLLIN;
        g_kfd_ids[g_nkeys] = fd;
        snprintf(g_kdev_names[g_nkeys], sizeof(g_kdev_names[0]), "%s", name);
        g_nkeys++;
    }
    closedir(d);
    bm_log("input: %d key device(s)", g_nkeys);
    return g_nkeys;
}

static int input_drain(struct key_event *out, int max)
{
    static struct bm_input_event evs[64];
    int n = 0;
    for (int i = 0; i < g_nkeys && n < max; i++) {
        for (;;) {
            ssize_t r = read(g_kfd_ids[i], evs, sizeof(evs));
            if (r <= 0) break;
            size_t cnt = (size_t)r / sizeof(struct bm_input_event);
            for (size_t k = 0; k < cnt && n < max; k++) {
                if (evs[k].type != EV_KEY_) continue;
                if (evs[k].code != KEY_POWER_ &&
                    evs[k].code != KEY_VOLUMEUP_ &&
                    evs[k].code != KEY_VOLUMEDOWN_) continue;
                if (evs[k].value != 2)
                    bm_log("input: %s code=%d value=%d",
                           g_kdev_names[i], evs[k].code, evs[k].value);
                out[n].code = evs[k].code;
                out[n].value = evs[k].value;
                n++;
            }
        }
    }
    return n;
}

static int g_touch_fd = -1;
static int g_touch_xmin, g_touch_xmax = 1079;
static int g_touch_ymin, g_touch_ymax = 2339;
static int g_touch_x, g_touch_y;
static int g_touch_down;
static int g_touch_start_x, g_touch_start_y;
static int g_touch_have_x, g_touch_have_y;
static int g_touch_moved;

#define TOUCH_SLOP 40

static int touch_open(void)
{
    DIR *d = opendir("/dev/input");
    if (!d) return -1;

    int fallback = -1;
    char fallback_name[64] = "";
    struct dirent *de;
    while ((de = readdir(d))) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[280];
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;

        unsigned char absbits[8];
        memset(absbits, 0, sizeof(absbits));
        if (ioctl(fd, BM_EVIOCGBIT_EV(EV_ABS_, sizeof(absbits)), absbits) < 0 ||
            !key_present(absbits, ABS_MT_POSITION_X_) ||
            !key_present(absbits, ABS_MT_POSITION_Y_)) {
            close(fd);
            continue;
        }

        char name[64] = "?";
        if (ioctl(fd, _IOC(_IOC_READ, 'E', 0x06, sizeof(name) - 1), name) < 0)
            name[0] = '?', name[1] = 0;

        if (strstr(name, "touchscreen")) {
            if (fallback >= 0) close(fallback);
            g_touch_fd = fd;
            snprintf(fallback_name, sizeof(fallback_name), "%s", name);
            break;
        }
        if (fallback < 0) {
            fallback = fd;
            snprintf(fallback_name, sizeof(fallback_name), "%s", name);
        } else {
            close(fd);
        }
    }
    closedir(d);

    if (g_touch_fd < 0) g_touch_fd = fallback;

    if (g_touch_fd < 0) {
        bm_log("touch: no multitouch device");
        return -1;
    }

    struct bm_absinfo ai;
    if (ioctl(g_touch_fd, BM_EVIOCGABS(ABS_MT_POSITION_X_), &ai) == 0) {
        g_touch_xmin = ai.minimum;
        g_touch_xmax = ai.maximum;
    }
    if (ioctl(g_touch_fd, BM_EVIOCGABS(ABS_MT_POSITION_Y_), &ai) == 0) {
        g_touch_ymin = ai.minimum;
        g_touch_ymax = ai.maximum;
    }
    bm_log("touch: %s x=%d..%d y=%d..%d",
           fallback_name, g_touch_xmin, g_touch_xmax,
           g_touch_ymin, g_touch_ymax);
    return 0;
}

static int touch_read(int *tx, int *ty)
{
    static struct bm_input_event evs[64];
    int tap = 0;
    if (g_touch_fd < 0) return 0;

    for (;;) {
        ssize_t r = read(g_touch_fd, evs, sizeof(evs));
        if (r <= 0) break;
        size_t cnt = (size_t)r / sizeof(evs[0]);
        for (size_t i = 0; i < cnt; i++) {
            struct bm_input_event *e = &evs[i];
            if (e->type == EV_ABS_) {
                if (e->code == ABS_MT_POSITION_X_) {
                    g_touch_x = e->value;
                    if (g_touch_down) {
                        if (!g_touch_have_x) {
                            g_touch_start_x = e->value;
                            g_touch_have_x = 1;
                        } else if (abs(e->value - g_touch_start_x) > TOUCH_SLOP) {
                            g_touch_moved = 1;
                        }
                    }
                } else if (e->code == ABS_MT_POSITION_Y_) {
                    g_touch_y = e->value;
                    if (g_touch_down) {
                        if (!g_touch_have_y) {
                            g_touch_start_y = e->value;
                            g_touch_have_y = 1;
                        } else if (abs(e->value - g_touch_start_y) > TOUCH_SLOP) {
                            g_touch_moved = 1;
                        }
                    }
                } else if (e->code == ABS_MT_TRACKING_ID_) {
                    if (e->value >= 0) {
                        g_touch_down = 1;
                        g_touch_have_x = g_touch_have_y = 0;
                        g_touch_start_x = g_touch_x;
                        g_touch_start_y = g_touch_y;
                        g_touch_moved = 0;
                    } else if (g_touch_down) {
                        g_touch_down = 0;
                        if (!g_touch_moved) {
                            *tx = g_touch_x;
                            *ty = g_touch_y;
                            tap = 1;
                        }
                    }
                }
            } else if (e->type == EV_KEY_ && e->code == KEY_BTN_TOUCH_) {
                if (e->value && !g_touch_down) {
                    g_touch_down = 1;
                    g_touch_have_x = g_touch_have_y = 0;
                    g_touch_start_x = g_touch_x;
                    g_touch_start_y = g_touch_y;
                    g_touch_moved = 0;
                } else if (!e->value && g_touch_down) {
                    g_touch_down = 0;
                    if (!g_touch_moved) {
                        *tx = g_touch_x;
                        *ty = g_touch_y;
                        tap = 1;
                    }
                }
            }
        }
    }
    return tap;
}

static void touch_flush(void)
{
    static struct bm_input_event evs[64];
    if (g_touch_fd < 0) return;
    while (read(g_touch_fd, evs, sizeof(evs)) > 0) {}
    g_touch_down = 0;
    g_touch_have_x = g_touch_have_y = 0;
    g_touch_moved = 0;
}

static int input_pending(void)
{
    struct pollfd pfds[1 + MAX_KEYS];
    int np = 0;
    if (g_touch_fd >= 0) {
        pfds[np].fd = g_touch_fd;
        pfds[np].events = POLLIN;
        pfds[np].revents = 0;
        np++;
    }
    for (int i = 0; i < g_nkeys; i++) {
        pfds[np].fd = g_kfds[i].fd;
        pfds[np].events = POLLIN;
        pfds[np].revents = 0;
        np++;
    }
    if (np == 0) return 0;
    return poll(pfds, (nfds_t)np, 0) > 0;
}

static int vib_ff_open(void)
{
    if (g_vib_tried) return g_vib_fd;
    g_vib_tried = 1;

    DIR *d = opendir("/dev/input");
    if (!d) return -1;
    int fallback = -1;
    char picked[64] = "";
    struct dirent *de;
    while ((de = readdir(d))) {
        if (strncmp(de->d_name, "event", 5)) continue;
        char path[280], name[64] = "?";
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned char ff[16];
        memset(ff, 0, sizeof(ff));
        if (ioctl(fd, BM_EVIOCGBIT_EV(EV_FF, sizeof(ff)), ff) < 0 ||
            !key_present(ff, FF_CONSTANT)) {
            close(fd);
            continue;
        }
        ioctl(fd, _IOC(_IOC_READ, 'E', 0x06, sizeof(name) - 1), name);
        if (strstr(name, "vibrator")) {
            if (fallback >= 0) close(fallback);
            g_vib_fd = fd;
            snprintf(picked, sizeof(picked), "%s", name);
            break;
        }
        if (fallback < 0) {
            fallback = fd;
            snprintf(picked, sizeof(picked), "%s", name);
        } else {
            close(fd);
        }
    }
    closedir(d);
    if (g_vib_fd < 0) g_vib_fd = fallback;
    if (g_vib_fd >= 0) bm_log("vibe: force feedback %s", picked);
    return g_vib_fd;
}

static int vib_ff_play(void)
{
    if (vib_ff_open() < 0) return -1;
    if (g_vib_effect < 0) {
        struct ff_effect e;
        memset(&e, 0, sizeof(e));
        e.type = FF_CONSTANT;
        e.id = -1;
        e.replay.length = 60;
        e.u.constant.level = 0x4000;
        if (ioctl(g_vib_fd, EVIOCSFF, &e) < 0) {
            bm_log("vibe: EVIOCSFF %s", strerror(errno));
            return -1;
        }
        g_vib_effect = e.id;
    }
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = EV_FF;
    ev.code = (uint16_t)g_vib_effect;
    ev.value = 1;
    if (write(g_vib_fd, &ev, sizeof(ev)) != (ssize_t)sizeof(ev)) {
        bm_log("vibe: play %s", strerror(errno));
        return -1;
    }
    return 0;
}

static void buzz(const char *path)
{
    if (path && path[0]) {
        int fd = open(path, O_WRONLY);
        if (fd >= 0) {
            ssize_t r = write(fd, "150\n", 4);
            (void)r;
            close(fd);
            bm_log("vibe: haptic ack sent (%s)", path);
            return;
        }
    }
    if (vib_ff_play() == 0) return;
    bm_log("vibe: no vibrator");
}

static int ui_scale(int w)
{
    int s = w / 420;
    if (s < 1) s = 1;
    if (s > 4) s = 4;
    return s;
}

static const char *g_items[] = { "Android", "Alpine Linux", "File Manager" };
#define N_ITEMS ((int)(sizeof(g_items) / sizeof(g_items[0])))
#define MENU_HELP N_ITEMS
#define N_BUTTONS (N_ITEMS + 1)

typedef struct {
    int x, w, top, title_h, body_y, bottom;
} menu_frame;

typedef struct {
    int x, w, y, row_h;
} menu_list;

static void menu_frame_geom(canvas *c, menu_frame *f)
{
    int W = c->w, H = c->h;
    int s = ui_scale(W);

    f->w = W * 86 / 100;
    f->x = (W - f->w) / 2;
    f->top = H / 16;
    f->bottom = H * 92 / 100;
    f->title_h = BM_FONT_H * (s + 1) + BM_FONT_H * s;
    f->body_y = f->top + f->title_h;
}

static void menu_list_geom(canvas *c, menu_list *m)
{
    menu_frame f;
    int s = ui_scale(c->w);
    int row_h = BM_FONT_H * (s + 1) + BM_FONT_H * (s + 1) / 2;

    menu_frame_geom(c, &f);
    m->x = f.x + 2 * BM_FONT_ADVANCE * s;
    m->w = f.w - 4 * BM_FONT_ADVANCE * s;
    m->row_h = row_h;
    m->y = f.body_y + ((f.bottom - f.body_y) - N_BUTTONS * row_h) / 2;
}

static void upcase(char *dst, size_t n, const char *src)
{
    size_t i;

    for (i = 0; src[i] && i + 1 < n; i++)
        dst[i] = (char)toupper((unsigned char)src[i]);
    dst[i] = 0;
}

static void draw_menu_frame(canvas *c, const menu_frame *f, const char *title)
{
    int s = ui_scale(c->w);
    int ts = s + 1;
    int lw = 2 * s;

    cnv_fill(c, DOS_BG);
    cnv_rect(c, f->x, f->top, f->w, f->title_h, DOS_TITLE_BG);
    while (ts > s && text_w(ts, title) > f->w - 8 * s)
        ts--;
    cnv_text_center(c, f->top + (f->title_h - BM_FONT_H * ts) / 2,
                    ts, DOS_BRIGHT, title);

    cnv_rect(c, f->x, f->top, f->w, lw, DOS_FRAME);
    cnv_rect(c, f->x, f->bottom - lw, f->w, lw, DOS_FRAME);
    cnv_rect(c, f->x, f->top, lw, f->bottom - f->top, DOS_FRAME);
    cnv_rect(c, f->x + f->w - lw, f->top, lw, f->bottom - f->top, DOS_FRAME);
    cnv_rect(c, f->x, f->body_y, f->w, lw, DOS_FRAME);
}

static void render_menu(canvas *c, int sel, int seconds_left)
{
    menu_frame f;
    menu_list m;
    int s = ui_scale(c->w);
    int ts = s + 1;
    int gh = BM_FONT_H * s;
    int tgh = BM_FONT_H * ts;
    int rh;
    char buf[128];

    menu_frame_geom(c, &f);
    menu_list_geom(c, &m);
    upcase(buf, sizeof(buf), g_title);
    draw_menu_frame(c, &f, buf);

    int y = f.body_y + gh;
    if (g_kernel[0]) {
        upcase(buf, sizeof(buf), g_kernel);
        cnv_text_center(c, y, s, DOS_DIM, buf);
        y += gh + gh / 4;
    }
    if (g_ram[0]) {
        upcase(buf, sizeof(buf), g_ram);
        cnv_text_center(c, y, s, DOS_DIM, buf);
    }

    rh = m.row_h - s * 4;
    for (int i = 0; i < N_ITEMS; i++) {
        int ry = m.y + i * m.row_h;
        int ty = ry + (rh - tgh) / 2;
        uint32_t col = i == sel ? DOS_SEL_FG : DOS_FG;

        if (i == sel)
            cnv_rect(c, m.x, ry, m.w, rh, DOS_SEL_BG);
        if (i == 1 && !g_alpine_ok && i != sel)
            col = DOS_WARN;
        upcase(buf, sizeof(buf), g_items[i]);
        if (i == sel)
            cnv_char(c, m.x + BM_FONT_ADVANCE * s, ty, ts, col, '>');
        cnv_text(c, m.x + 4 * BM_FONT_ADVANCE * s, ty, ts, col, buf);
    }

    int hy = m.y + N_ITEMS * m.row_h;
    int bw = 16 * BM_FONT_ADVANCE * ts;
    if (bw > m.w)
        bw = m.w;
    int bx = m.x + (m.w - bw) / 2;
    cnv_rect(c, bx, hy, bw, rh, DOS_TITLE_BG);
    cnv_rect(c, bx, hy, bw, 2 * s, DOS_FRAME);
    cnv_rect(c, bx, hy + rh - 2 * s, bw, 2 * s, DOS_FRAME);
    cnv_rect(c, bx, hy, 2 * s, rh, DOS_FRAME);
    cnv_rect(c, bx + bw - 2 * s, hy, 2 * s, rh, DOS_FRAME);
    cnv_text(c, bx + (bw - text_w(ts, "HELP")) / 2,
             hy + (rh - tgh) / 2, ts, DOS_BRIGHT, "HELP");

    int fy = f.bottom - 3 * gh;
    cnv_text_center(c, fy, s, DOS_DIM, "VOL +/- SELECT      POWER OK");
    if (g_notice[0]) {
        upcase(buf, sizeof(buf), g_notice);
        cnv_text_center(c, fy - gh - gh / 2, s, DOS_WARN, buf);
    } else if (seconds_left >= 0) {
        snprintf(buf, sizeof(buf), "AUTO ANDROID IN %d S", seconds_left);
        cnv_text_center(c, fy + gh + gh / 2, s, DOS_FG, buf);
    }
}

static void render_help(canvas *c)
{
    static const char *lines[] = {
        "MENU",
        "VOL + / -     MOVE",
        "POWER         START",
        "TAP A BUTTON  START",
        "TAP HELP      THIS PAGE",
        "",
        "ALPINE CONSOLE",
        "TAP A KEY     TYPE",
        "POWER         ENTER",
        "VOL + / -     UP / DOWN",
        "TAP BOTH VOL  KEYBOARD",
        "HOLD BOTH VOL BACK TO MENU",
        "",
        "TAP ANYWHERE TO RETURN",
    };
    menu_frame f;
    int s = ui_scale(c->w);
    int gh = BM_FONT_H * s;
    int step = gh + gh / 3;
    int n = (int)(sizeof(lines) / sizeof(lines[0]));

    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "HELP");

    int x = f.x + 3 * BM_FONT_ADVANCE * s;
    int y = f.body_y + ((f.bottom - f.body_y) - n * step) / 2;
    for (int i = 0; i < n; i++) {
        uint32_t col = DOS_FG;
        if (i == 0 || i == 6)
            col = DOS_BRIGHT;
        else if (i == n - 1)
            col = DOS_DIM;
        if (lines[i][0])
            cnv_text(c, x, y, s, col, lines[i]);
        y += step;
    }
}

static int menu_hit(canvas *c, int x, int y)
{
    menu_list m;
    int s = ui_scale(c->w);

    menu_list_geom(c, &m);
    int rh = m.row_h - s * 4;
    if (x < m.x || x >= m.x + m.w) return -1;
    for (int i = 0; i < N_BUTTONS; i++) {
        int ry = m.y + i * m.row_h;
        if (y >= ry && y < ry + rh) return i;
    }
    return -1;
}

typedef struct {
    int cols, rows, scale;
    int cx, cy;
    char cell[TERM_MAX_ROWS][TERM_MAX_COLS];
    int esc, priv, nparam, param[8];
    int dirty;
} term;

static void term_init(term *t, int cols, int rows, int scale)
{
    memset(t, 0, sizeof(*t));
    t->cols = cols;
    t->rows = rows;
    t->scale = scale;
    for (int y = 0; y < rows; y++)
        memset(t->cell[y], ' ', (size_t)cols);
    t->dirty = 1;
}

static void term_scroll(term *t)
{
    for (int y = 1; y < t->rows; y++)
        memcpy(t->cell[y - 1], t->cell[y], (size_t)t->cols);
    memset(t->cell[t->rows - 1], ' ', (size_t)t->cols);
    t->cy = t->rows - 1;
    t->dirty = 1;
}

static void term_put(term *t, unsigned ch)
{
    if (t->cx >= t->cols) {
        t->cx = 0;
        t->cy++;
        if (t->cy >= t->rows) term_scroll(t);
    }
    t->cell[t->cy][t->cx++] = (char)ch;
    t->dirty = 1;
}

static void term_nl(term *t)
{
    t->cy++;
    if (t->cy >= t->rows) term_scroll(t);
    t->dirty = 1;
}

static void term_erase_line(term *t, int mode)
{
    if (mode == 2) {
        memset(t->cell[t->cy], ' ', (size_t)t->cols);
    } else if (mode == 1) {
        int n = t->cx + 1;
        if (n > t->cols) n = t->cols;
        memset(t->cell[t->cy], ' ', (size_t)n);
    } else {
        int x = t->cx;
        if (x < t->cols) memset(t->cell[t->cy] + x, ' ', (size_t)(t->cols - x));
    }
    t->dirty = 1;
}

static void term_erase_display(term *t, int mode)
{
    if (mode == 2) {
        for (int y = 0; y < t->rows; y++)
            memset(t->cell[y], ' ', (size_t)t->cols);
        t->cx = t->cy = 0;
    } else if (mode == 1) {
        for (int y = 0; y < t->cy; y++)
            memset(t->cell[y], ' ', (size_t)t->cols);
        term_erase_line(t, 1);
    } else {
        term_erase_line(t, 0);
        for (int y = t->cy + 1; y < t->rows; y++)
            memset(t->cell[y], ' ', (size_t)t->cols);
    }
    t->dirty = 1;
}

static int term_arg(term *t, int i, int def)
{
    if (i > t->nparam || t->param[i] == 0) return def;
    return t->param[i];
}

static void term_csi(term *t, char f)
{
    int n = term_arg(t, 0, 1);
    switch (f) {
    case 'A': t->cy -= n; if (t->cy < 0) t->cy = 0; break;
    case 'B': t->cy += n; if (t->cy >= t->rows) t->cy = t->rows - 1; break;
    case 'C': t->cx += n; if (t->cx >= t->cols) t->cx = t->cols - 1; break;
    case 'D': t->cx -= n; if (t->cx < 0) t->cx = 0; break;
    case 'G':
        t->cx = n - 1;
        if (t->cx < 0) t->cx = 0;
        if (t->cx >= t->cols) t->cx = t->cols - 1;
        break;
    case 'd':
        t->cy = n - 1;
        if (t->cy < 0) t->cy = 0;
        if (t->cy >= t->rows) t->cy = t->rows - 1;
        break;
    case 'H': case 'f': {
        int r = term_arg(t, 0, 1), col = term_arg(t, 1, 1);
        t->cy = r - 1;
        t->cx = col - 1;
        if (t->cy < 0) t->cy = 0;
        if (t->cy >= t->rows) t->cy = t->rows - 1;
        if (t->cx < 0) t->cx = 0;
        if (t->cx >= t->cols) t->cx = t->cols - 1;
        break;
    }
    case 'J': term_erase_display(t, t->param[0]); break;
    case 'K': term_erase_line(t, t->param[0]); break;
    default: break;
    }
    t->dirty = 1;
}

static void term_feed(term *t, const unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char b = p[i];

        if (t->esc == 2) {
            if (b >= '0' && b <= '9') {
                if (t->nparam < 7)
                    t->param[t->nparam] = t->param[t->nparam] * 10 + (b - '0');
            } else if (b == ';') {
                if (t->nparam < 7) {
                    t->nparam++;
                    t->param[t->nparam] = 0;
                }
            } else if (b == '?') {
                t->priv = 1;
            } else if (b >= 0x40 && b <= 0x7e) {
                if (!t->priv) term_csi(t, (char)b);
                t->esc = 0;
            } else if (b == 0x1b) {
                t->esc = 1;
            }
            continue;
        }
        if (t->esc == 3) {
            if (b == 0x07) t->esc = 0;
            else if (b == 0x1b) t->esc = 4;
            continue;
        }
        if (t->esc == 4) { t->esc = 0; continue; }
        if (t->esc == 1) {
            if (b == '[') {
                t->esc = 2;
                t->priv = 0;
                t->nparam = 0;
                memset(t->param, 0, sizeof(t->param));
            } else if (b == ']') {
                t->esc = 3;
            } else {
                t->esc = 0;
            }
            continue;
        }

        if (b == 0x1b) { t->esc = 1; continue; }
        if (b == '\n') { term_nl(t); continue; }
        if (b == '\r') { t->cx = 0; t->dirty = 1; continue; }
        if (b == '\b') { if (t->cx > 0) t->cx--; t->dirty = 1; continue; }
        if (b == '\t') {
            t->cx = (t->cx / 8 + 1) * 8;
            if (t->cx >= t->cols) t->cx = t->cols - 1;
            t->dirty = 1;
            continue;
        }
        if (b == '\a') continue;
        if (b >= 0x20 && b <= 0x7e) term_put(t, b);
    }
}

static void render_term(canvas *c, term *t, int kb_open)
{
    int cw = BM_FONT_ADVANCE * t->scale;
    int ch = BM_FONT_H * t->scale;
    int kh = kb_open ? c->h * 45 / 100 : 0;
    int visible = (c->h - kh) / ch;
    if (visible < 1) visible = 1;
    if (visible > t->rows) visible = t->rows;

    int start = 0;
    if (t->cy >= visible) start = t->cy - visible + 1;
    if (start > t->rows - visible) start = t->rows - visible;
    if (start < 0) start = 0;

    cnv_fill(c, 0x000000);
    for (int y = 0; y < visible; y++)
        for (int x = 0; x < t->cols; x++) {
            unsigned char g = (unsigned char)t->cell[y + start][x];
            if (g == ' ') continue;
            cnv_char(c, x * cw, y * ch, t->scale, COL_WHITE, g);
        }
    int cy = t->cy - start;
    if (t->cx < t->cols && cy >= 0 && cy < visible)
        cnv_rect(c, t->cx * cw, cy * ch + ch - 2 * t->scale,
                 cw, 2 * t->scale, COL_GREEN);
}

enum {
    K_CHAR, K_SHIFT, K_CTRL, K_ALT, K_ESC, K_TAB,
    K_LEFT, K_UP, K_DOWN, K_RIGHT, K_DEL, K_ENTER, K_SPACE
};

typedef struct {
    const char *label;
    const char *base;
    const char *shifted;
    unsigned char kind;
    unsigned char weight;
} osk_key;

typedef struct { const osk_key *keys; int n; } osk_row;

#define OSK_CHAR(l, b, s) { l, b, s, K_CHAR, 1 }
#define OSK_FN(l, k, w) { l, NULL, NULL, k, w }

static const osk_key row_tool[] = {
    OSK_FN("Ctrl", K_CTRL, 1), OSK_FN("Alt", K_ALT, 1),
    OSK_FN("Esc", K_ESC, 1), OSK_FN("Tab", K_TAB, 1),
    OSK_FN("<", K_LEFT, 1), OSK_FN("^", K_UP, 1),
    OSK_FN("v", K_DOWN, 1), OSK_FN(">", K_RIGHT, 1),
};
static const osk_key row_num[] = {
    OSK_CHAR("1", "1", "!"), OSK_CHAR("2", "2", "@"),
    OSK_CHAR("3", "3", "#"), OSK_CHAR("4", "4", "$"),
    OSK_CHAR("5", "5", "%"), OSK_CHAR("6", "6", "^"),
    OSK_CHAR("7", "7", "&"), OSK_CHAR("8", "8", "*"),
    OSK_CHAR("9", "9", "("), OSK_CHAR("0", "0", ")"),
};
static const osk_key row_q[] = {
    OSK_CHAR("q", "q", "Q"), OSK_CHAR("w", "w", "W"),
    OSK_CHAR("e", "e", "E"), OSK_CHAR("r", "r", "R"),
    OSK_CHAR("t", "t", "T"), OSK_CHAR("y", "y", "Y"),
    OSK_CHAR("u", "u", "U"), OSK_CHAR("i", "i", "I"),
    OSK_CHAR("o", "o", "O"), OSK_CHAR("p", "p", "P"),
};
static const osk_key row_a[] = {
    OSK_CHAR("a", "a", "A"), OSK_CHAR("s", "s", "S"),
    OSK_CHAR("d", "d", "D"), OSK_CHAR("f", "f", "F"),
    OSK_CHAR("g", "g", "G"), OSK_CHAR("h", "h", "H"),
    OSK_CHAR("j", "j", "J"), OSK_CHAR("k", "k", "K"),
    OSK_CHAR("l", "l", "L"), OSK_FN("Del", K_DEL, 1),
};
static const osk_key row_z[] = {
    OSK_FN("Shift", K_SHIFT, 2),
    OSK_CHAR("z", "z", "Z"), OSK_CHAR("x", "x", "X"),
    OSK_CHAR("c", "c", "C"), OSK_CHAR("v", "v", "V"),
    OSK_CHAR("b", "b", "B"), OSK_CHAR("n", "n", "N"),
    OSK_CHAR("m", "m", "M"), OSK_CHAR(",", ",", "<"),
    OSK_CHAR(".", ".", ">"),
};
static const osk_key row_p[] = {
    OSK_CHAR("-", "-", "_"), OSK_CHAR("=", "=", "+"),
    OSK_CHAR("[", "[", "{"), OSK_CHAR("]", "]", "}"),
    OSK_CHAR(";", ";", ":"), OSK_CHAR("'", "'", "\""),
    OSK_CHAR("\\", "\\", "|"), OSK_CHAR("/", "/", "?"),
    OSK_CHAR("`", "`", "~"),
};
static const osk_key row_bottom[] = {
    OSK_FN("Space", K_SPACE, 6), OSK_FN("Enter", K_ENTER, 4),
};

static const osk_row osk_rows[] = {
    { row_tool, 8 }, { row_num, 10 }, { row_q, 10 },
    { row_a, 10 }, { row_z, 10 }, { row_p, 9 }, { row_bottom, 2 },
};
#define OSK_ROWS ((int)(sizeof(osk_rows) / sizeof(osk_rows[0])))

static int g_kb_open = 1;
static int g_kb_shift, g_kb_ctrl, g_kb_alt;
static char *g_kb_buf;
static size_t g_kb_len, g_kb_cap;
static int g_kb_done, g_kb_cancel;

static void kb_geometry(canvas *c, int *top, int *margin, int *gap, int *rh)
{
    int kh = c->h * 45 / 100;
    int m = c->w / 180;
    if (m < 4) m = 4;
    *top = c->h - kh;
    *margin = m;
    *gap = m;
    *rh = (kh - m * (OSK_ROWS + 1)) / OSK_ROWS;
}

static int kb_key_rect(canvas *c, int row, int col,
                       int *x, int *y, int *w, int *h)
{
    int top, margin, gap, rh;
    kb_geometry(c, &top, &margin, &gap, &rh);
    if (row < 0 || row >= OSK_ROWS) return 0;
    const osk_row *r = &osk_rows[row];
    if (col < 0 || col >= r->n) return 0;

    int total = 0;
    for (int i = 0; i < r->n; i++) total += r->keys[i].weight;
    int avail = c->w - 2 * margin - gap * (r->n - 1);

    int before = 0;
    for (int i = 0; i < col; i++) before += r->keys[i].weight;
    int x0 = margin + (avail * before) / total + col * gap;
    int x1 = margin + (avail * (before + r->keys[col].weight)) / total + col * gap;

    *x = x0;
    *y = top + gap + row * (rh + gap);
    *w = x1 - x0;
    *h = rh;
    return 1;
}

static int kb_key_at(canvas *c, int x, int y, int *row, int *col)
{
    int top, margin, gap, rh;
    kb_geometry(c, &top, &margin, &gap, &rh);
    (void)margin;
    if (y < top + gap) return 0;
    int r = (y - top - gap) / (rh + gap);
    if (r < 0 || r >= OSK_ROWS) return 0;

    int ky = top + gap + r * (rh + gap);
    if (y < ky || y >= ky + rh) return 0;

    const osk_row *rr = &osk_rows[r];
    int total = 0;
    for (int i = 0; i < rr->n; i++) total += rr->keys[i].weight;
    int avail = c->w - 2 * margin - gap * (rr->n - 1);
    for (int i = 0; i < rr->n; i++) {
        int before = 0;
        for (int j = 0; j < i; j++) before += rr->keys[j].weight;
        int x0 = margin + (avail * before) / total + i * gap;
        int x1 = margin + (avail * (before + rr->keys[i].weight)) / total + i * gap;
        if (x >= x0 && x < x1) {
            *row = r;
            *col = i;
            return 1;
        }
    }
    return 0;
}

static void pty_send(int fd, const char *s, size_t n)
{
    while (n > 0) {
        ssize_t r = write(fd, s, n);
        if (r < 0) {
            if (errno == EINTR) continue;
            return;
        }
        s += r;
        n -= (size_t)r;
    }
}

static unsigned char ctrl_char(unsigned char ch)
{
    if (ch >= 'a' && ch <= 'z') return (unsigned char)(ch - 'a' + 1);
    if (ch >= 'A' && ch <= 'Z') return (unsigned char)(ch - 'A' + 1);
    if (ch == ' ') return 0;
    switch (ch) {
    case '[': return 0x1b;
    case '\\': return 0x1c;
    case ']': return 0x1d;
    case '^': return 0x1e;
    case '_': return 0x1f;
    case '?': return 0x7f;
    default: return ch;
    }
}

static void kb_send_bytes(int fd, const char *s, size_t n)
{
    if (g_kb_alt) {
        char esc = 0x1b;
        pty_send(fd, &esc, 1);
        g_kb_alt = 0;
    }
    if (g_kb_ctrl && n == 1) {
        unsigned char ch = ctrl_char((unsigned char)s[0]);
        pty_send(fd, (const char *)&ch, 1);
        g_kb_ctrl = 0;
    } else {
        pty_send(fd, s, n);
        g_kb_ctrl = 0;
    }
    g_kb_shift = 0;
}

static void kb_activate(int fd, int row, int col)
{
    const osk_key *k = &osk_rows[row].keys[col];

    if (g_kb_buf && k->kind == K_CHAR) {
        const char *s = (g_kb_shift && k->shifted) ? k->shifted : k->base;
        if (g_kb_len + 1 < g_kb_cap) {
            g_kb_buf[g_kb_len++] = s[0];
            g_kb_buf[g_kb_len] = 0;
        }
        g_kb_shift = 0;
        return;
    }
    if (g_kb_buf && k->kind == K_DEL) {
        if (g_kb_len > 0) g_kb_buf[--g_kb_len] = 0;
        return;
    }
    if (g_kb_buf && k->kind == K_SPACE) {
        if (g_kb_len + 1 < g_kb_cap) {
            g_kb_buf[g_kb_len++] = ' ';
            g_kb_buf[g_kb_len] = 0;
        }
        return;
    }
    if (g_kb_buf && k->kind == K_ENTER) {
        g_kb_done = 1;
        return;
    }
    if (g_kb_buf && k->kind == K_ESC) {
        g_kb_done = 1;
        g_kb_cancel = 1;
        return;
    }
    if (g_kb_buf && k->kind == K_SHIFT) {
        g_kb_shift = !g_kb_shift;
        return;
    }
    if (fd < 0) return;

    switch (k->kind) {
    case K_SHIFT: g_kb_shift = !g_kb_shift; return;
    case K_CTRL:  g_kb_ctrl = !g_kb_ctrl;   return;
    case K_ALT:   g_kb_alt = !g_kb_alt;     return;
    case K_CHAR: {
        const char *s = (g_kb_shift && k->shifted) ? k->shifted : k->base;
        kb_send_bytes(fd, s, strlen(s));
        return;
    }
    case K_DEL:   kb_send_bytes(fd, "\x7f", 1); return;
    case K_ENTER: kb_send_bytes(fd, "\r", 1); return;
    case K_TAB:   kb_send_bytes(fd, "\t", 1); return;
    case K_ESC:   kb_send_bytes(fd, "\x1b", 1); return;
    case K_SPACE: kb_send_bytes(fd, " ", 1); return;
    case K_LEFT:  kb_send_bytes(fd, "\x1b[D", 3); return;
    case K_UP:    kb_send_bytes(fd, "\x1b[A", 3); return;
    case K_DOWN:  kb_send_bytes(fd, "\x1b[B", 3); return;
    case K_RIGHT: kb_send_bytes(fd, "\x1b[C", 3); return;
    default: return;
    }
}

static void cnv_arrow(canvas *c, int x, int y, int w, int h, int kind, uint32_t rgb)
{
    int cx = x + w / 2, cy = y + h / 2;
    int half = (w < h ? w : h) / 4;
    for (int i = 0; i <= half; i++) {
        int span = i;
        switch (kind) {
        case K_UP:
            cnv_rect(c, cx - span, cy - half + i, span * 2 + 1, 1, rgb);
            break;
        case K_DOWN:
            cnv_rect(c, cx - span, cy + half - i, span * 2 + 1, 1, rgb);
            break;
        case K_LEFT:
            cnv_rect(c, cx - half + i, cy - span, 1, span * 2 + 1, rgb);
            break;
        case K_RIGHT:
            cnv_rect(c, cx + half - i, cy - span, 1, span * 2 + 1, rgb);
            break;
        }
    }
}

static void render_keyboard(canvas *c)
{
    int top, margin, gap, rh;
    kb_geometry(c, &top, &margin, &gap, &rh);
    (void)margin;
    cnv_rect(c, 0, top, c->w, c->h - top, 0x090d11);
    cnv_rect(c, 0, top, c->w, 2, COL_GREEN_D);

    for (int r = 0; r < OSK_ROWS; r++) {
        const osk_row *row = &osk_rows[r];
        for (int i = 0; i < row->n; i++) {
            const osk_key *k = &row->keys[i];
            int x, y, w, h;
            kb_key_rect(c, r, i, &x, &y, &w, &h);

            int active = (k->kind == K_SHIFT && g_kb_shift) ||
                         (k->kind == K_CTRL && g_kb_ctrl) ||
                         (k->kind == K_ALT && g_kb_alt);
            uint32_t bg = 0x141a21;
            uint32_t edge = active ? COL_GREEN : 0x2b333d;
            uint32_t fg = active ? COL_GREEN : COL_WHITE;

            cnv_rect(c, x, y, w, h, edge);
            cnv_rect(c, x + 1, y + 1, w - 2, h - 2, bg);

            if (k->kind >= K_LEFT && k->kind <= K_RIGHT) {
                cnv_arrow(c, x, y, w, h, k->kind, fg);
                continue;
            }

            int sc = 5;
            while (sc > 1 && (text_w(sc, k->label) > w - 6 ||
                              BM_FONT_H * sc > h - 6))
                sc--;
            cnv_text(c, x + (w - text_w(sc, k->label)) / 2,
                     y + (h - BM_FONT_H * sc) / 2, sc, fg, k->label);
        }
    }
}

/* ---- file manager and emulator front end ---- */

static const char *g_fm_root = "/data/media/0";
static const char *g_data_dir = "/data/local/bootmenu";
static const char *g_mod_dir = "/data/adb/modules/oneui9_bootmenu";

#define FM_ROOT_MAX 4096
#define EMU_MAX_IMG 32

enum { FM_HELP, FM_LIST, FM_GENERAL, FM_ACTION, FM_CONFIRM,
       FM_RENAME, FM_EMU, FM_SAVE, FM_WIPE, FM_DELETE };
enum { SORT_TIME, SORT_NAME, SORT_SIZE, SORT_N };

typedef struct {
    char name[256];
    int dir;
    long long size;
    long long mtime;
} fm_entry;

typedef struct {
    int nav3;
    int audio;
    int touch;
    int w, h;
} emu_cfg;

typedef struct {
    char name[256];
    emu_cfg cfg;
} emu_prof;

typedef struct {
    emu_cfg def;
    emu_prof p[EMU_MAX_IMG];
    int n;
} emu_store;

typedef struct {
    int state;
    int sel, top;
    char cwd[FM_ROOT_MAX];
    fm_entry *e;
    int n, cap;
    char file[FM_ROOT_MAX];
    int is_dir;
    char edit[256];
    int edit_len;
    int action_sel;
    int confirm_sel;
    int gen_sel;
    int settings_sel;
    int save_sel;
    int wipe_sel;
    int cfg_img;
    emu_cfg cfg;
    emu_store store;
    int dirty;
    int done;
    int standalone;
    int from_image;
    char path[PATH_MAX];
} fm_state;

static const int emu_res[][2] = {
    { 360, 780 }, { 540, 1170 }, { 720, 1560 }, { 1080, 2340 },
};
#define EMU_NRES ((int)(sizeof(emu_res) / sizeof(emu_res[0])))

static pid_t g_emu_pid;
static void emu_settings_screen(canvas *c, fm_state *s);

static emu_cfg emu_cfg_default(void)
{
    emu_cfg c;
    memset(&c, 0, sizeof(c));
    c.nav3 = 1;
    c.audio = 1;
    c.touch = 1;
    c.w = 1080;
    c.h = 2340;
    return c;
}

static void emu_cfg_parse(emu_cfg *c, const char *key, const char *val)
{
    if (!strcmp(key, "nav3")) c->nav3 = atoi(val) != 0;
    else if (!strcmp(key, "audio")) c->audio = atoi(val) != 0;
    else if (!strcmp(key, "touch")) c->touch = atoi(val) != 0;
    else if (!strcmp(key, "res")) sscanf(val, "%dx%d", &c->w, &c->h);
}

static int emu_store_load(emu_store *s)
{
    char path[PATH_MAX], line[512];
    FILE *f;

    s->def = emu_cfg_default();
    s->n = 0;
    snprintf(path, sizeof(path), "%s/emulator.conf", g_data_dir);
    f = fopen(path, "r");
    if (!f) return 0;

    emu_cfg *cur = &s->def;
    while (fgets(line, sizeof(line), f)) {
        char *p = line, *eq;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '[') {
            char *end = strchr(p, ']');
            if (!end) continue;
            *end = 0;
            if (!strcmp(p + 1, "default")) {
                cur = &s->def;
            } else if (!strncmp(p + 1, "image:", 6) && s->n < EMU_MAX_IMG) {
                snprintf(s->p[s->n].name, sizeof(s->p[s->n].name), "%s", p + 7);
                s->p[s->n].cfg = emu_cfg_default();
                cur = &s->p[s->n].cfg;
                s->n++;
            } else {
                cur = NULL;
            }
            continue;
        }
        if (!cur || *p == '#' || *p == 0) continue;
        eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char *v = eq + 1;
        char *nl = strpbrk(v, "\r\n");
        if (nl) *nl = 0;
        emu_cfg_parse(cur, p, v);
    }
    fclose(f);
    return 1;
}

static void emu_cfg_write(FILE *f, const char *section, const emu_cfg *c)
{
    fprintf(f, "[%s]\nnav3=%d\naudio=%d\ntouch=%d\nres=%dx%d\n",
            section, c->nav3, c->audio, c->touch, c->w, c->h);
}

static int emu_store_save(const emu_store *s)
{
    char path[PATH_MAX], tmp[PATH_MAX];
    FILE *f;

    mkdir(g_data_dir, 0755);
    snprintf(path, sizeof(path), "%s/emulator.conf", g_data_dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "w");
    if (!f) return 0;
    emu_cfg_write(f, "default", &s->def);
    for (int i = 0; i < s->n; i++) {
        char sec[300];
        snprintf(sec, sizeof(sec), "image:%s", s->p[i].name);
        emu_cfg_write(f, sec, &s->p[i].cfg);
    }
    fclose(f);
    if (rename(tmp, path) < 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}

static int emu_prof_index(const emu_store *s, const char *name)
{
    for (int i = 0; i < s->n; i++)
        if (!strcmp(s->p[i].name, name)) return i;
    return -1;
}

static void emu_cfg_for(const emu_store *s, const char *name, emu_cfg *out, int *is_img)
{
    int i = emu_prof_index(s, name);
    if (i >= 0) {
        *out = s->p[i].cfg;
        *is_img = 1;
    } else {
        *out = s->def;
        *is_img = 0;
    }
}

static void emu_cfg_store(emu_store *s, const char *name, const emu_cfg *c)
{
    int i = emu_prof_index(s, name);
    if (i < 0) {
        if (s->n >= EMU_MAX_IMG) return;
        i = s->n++;
        snprintf(s->p[i].name, sizeof(s->p[i].name), "%s", name);
    }
    s->p[i].cfg = *c;
}

static int has_img_ext(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && !strcasecmp(name + n - 4, ".img");
}

static const char *sort_name(int mode)
{
    switch (mode) {
    case SORT_NAME: return "NAME A-Z";
    case SORT_SIZE: return "SIZE BIG -> SMALL";
    default: return "NEWEST FIRST";
    }
}

static int g_fm_sort = SORT_TIME;

static void fm_sort_file(void)
{
    char path[PATH_MAX];
    FILE *f;
    int mode = SORT_TIME;

    snprintf(path, sizeof(path), "%s/files.conf", g_data_dir);
    f = fopen(path, "r");
    if (f) {
        char line[64];
        if (fgets(line, sizeof(line), f) && !strncmp(line, "SORT=", 5))
            mode = atoi(line + 5);
        fclose(f);
    }
    if (mode < 0 || mode >= SORT_N) mode = SORT_TIME;
    g_fm_sort = mode;
}

static void fm_sort_save(void)
{
    char path[PATH_MAX];
    FILE *f;

    mkdir(g_data_dir, 0755);
    snprintf(path, sizeof(path), "%s/files.conf", g_data_dir);
    f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "SORT=%d\n", g_fm_sort);
    fclose(f);
}

static int fm_cmp(const void *a, const void *b)
{
    const fm_entry *x = a, *y = b;

    if (x->dir != y->dir) return y->dir - x->dir;
    if (g_fm_sort == SORT_NAME) return strcasecmp(x->name, y->name);
    if (g_fm_sort == SORT_SIZE) {
        if (x->size < y->size) return 1;
        if (x->size > y->size) return -1;
        return strcasecmp(x->name, y->name);
    }
    if (x->mtime < y->mtime) return 1;
    if (x->mtime > y->mtime) return -1;
    return strcasecmp(x->name, y->name);
}

static void fm_free(fm_state *s)
{
    free(s->e);
    s->e = NULL;
    s->n = s->cap = 0;
}

static int fm_add(fm_state *s, const fm_entry *e)
{
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 64;
        fm_entry *p = realloc(s->e, (size_t)cap * sizeof(*p));
        if (!p) return 0;
        s->e = p;
        s->cap = cap;
    }
    s->e[s->n++] = *e;
    return 1;
}

static void fm_norm(const char *in, char *out, size_t n)
{
    char tmp[PATH_MAX];
    size_t o = 0;
    int abs = in[0] == '/';

    snprintf(tmp, sizeof(tmp), "%s", in);
    if (abs) out[o++] = '/';
    for (char *p = tmp; *p;) {
        while (*p == '/') p++;
        if (!*p) break;
        char *comp = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = 0;
        if (!strcmp(comp, ".")) continue;
        if (!strcmp(comp, "..")) {
            if (o > (size_t)abs) {
                while (o > (size_t)abs && out[o - 1] != '/') o--;
                if (o > (size_t)abs && out[o - 1] == '/') o--;
            }
            continue;
        }
        size_t l = strlen(comp);
        if (o > (size_t)abs && out[o - 1] != '/' && o + 1 < n) out[o++] = '/';
        if (o + l >= n) l = n - o - 1;
        memcpy(out + o, comp, l);
        o += l;
    }
    if (o == 0) out[o++] = '/';
    out[o] = 0;
}

static void fm_load(fm_state *s, const char *path)
{
    DIR *d;
    struct dirent *de;
    char clean[PATH_MAX];

    fm_norm(path, clean, sizeof(clean));
    fm_free(s);
    d = opendir(clean);
    if (!d) {
        snprintf(g_notice_buf, sizeof(g_notice_buf), "cannot open %s", path);
        g_notice = g_notice_buf;
        return;
    }
    snprintf(s->cwd, sizeof(s->cwd), "%s", clean);
    while ((de = readdir(d))) {
        struct stat st;
        fm_entry e;
        char full[PATH_MAX];

        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(full, sizeof(full), "%s/%s", clean, de->d_name);
        if (lstat(full, &st) < 0) continue;
        memset(&e, 0, sizeof(e));
        snprintf(e.name, sizeof(e.name), "%s", de->d_name);
        e.dir = S_ISDIR(st.st_mode);
        e.size = (long long)st.st_size;
        e.mtime = (long long)st.st_mtime;
        if (!fm_add(s, &e)) break;
    }
    closedir(d);
    if (s->n > 1)
        qsort(s->e, (size_t)s->n, sizeof(s->e[0]), fm_cmp);
    if (s->sel < 0) s->sel = 0;
    if (s->sel > s->n + 1) s->sel = s->n + 1;
    s->top = 0;
}

static void fm_size(char *out, size_t n, long long size)
{
    if (size < 1024) snprintf(out, n, "%lldB", size);
    else if (size < 1024 * 1024) snprintf(out, n, "%lldK", size / 1024);
    else if (size < 1024LL * 1024 * 1024) snprintf(out, n, "%lldM", size / (1024 * 1024));
    else snprintf(out, n, "%lldG", size / (1024LL * 1024 * 1024));
}

static void fm_geom(canvas *c, int *x, int *w, int *y, int *row_h, int *rows)
{
    menu_frame f;
    int s = ui_scale(c->w);
    int gh = BM_FONT_H * s;

    menu_frame_geom(c, &f);
    *x = f.x + 3 * BM_FONT_ADVANCE * s;
    *w = f.w - 6 * BM_FONT_ADVANCE * s;
    *row_h = BM_FONT_H * (s + 1) + BM_FONT_H * (s + 1) / 2;
    *y = f.body_y + 2 * gh;
    *rows = (f.bottom - 2 * gh - *y) / *row_h;
    if (*rows < 3) *rows = 3;
}

static int fm_row_at(canvas *c, fm_state *s, int px, int py)
{
    int x, w, y, rh, rows;
    fm_geom(c, &x, &w, &y, &rh, &rows);
    if (px < x || px >= x + w) return -1;
    if (py < y || py >= y + rows * rh) return -1;
    return s->top + (py - y) / rh;
}

static void fm_draw_rows(canvas *c, fm_state *s, int nrows, const char **label, const char **value)
{
    int x, w, y, rh, rows;
    int sc = ui_scale(c->w);
    int ty;
    char buf[512];

    fm_geom(c, &x, &w, &y, &rh, &rows);

    if (s->sel < s->top) s->top = s->sel;
    if (s->sel >= s->top + rows) s->top = s->sel - rows + 1;
    if (s->top < 0) s->top = 0;

    for (int r = 0; r < rows; r++) {
        int i = s->top + r;
        if (i >= nrows) break;
        ty = y + r * rh;
        int idx = r;
        (void)idx;
        if (i == s->sel)
            cnv_rect(c, x - BM_FONT_ADVANCE * sc, ty, w + 2 * BM_FONT_ADVANCE * sc,
                     rh - sc * 4, DOS_SEL_BG);
        uint32_t col = i == s->sel ? DOS_SEL_FG : DOS_FG;
        const char *v = value ? value[i] : NULL;
        snprintf(buf, sizeof(buf), "%s%s", i == s->sel ? ">" : " ", label[i]);
        int maxw = w - (v ? text_w(sc, v) + 2 * BM_FONT_ADVANCE * sc : 0);
        char show[256];
        size_t k = 0;
        for (size_t j = 0; buf[j] && k + 1 < sizeof(show); j++) {
            show[k++] = (char)toupper((unsigned char)buf[j]);
        }
        show[k] = 0;
        while (k > 1 && text_w(sc, show) > maxw) show[--k] = 0;
        cnv_text(c, x, ty + (rh - sc * 4 - BM_FONT_H * sc) / 2, sc, col, show);
        if (v)
            cnv_text(c, x + w - text_w(sc, v), ty + (rh - sc * 4 - BM_FONT_H * sc) / 2,
                     sc, i == s->sel ? DOS_SEL_FG : DOS_DIM, v);
    }
}

static void fm_render_list(canvas *c, fm_state *s)
{
    menu_frame f;
    int scl = ui_scale(c->w);
    int x, w, y, rh, rows;
    char title[300], buf[512];
    int total = 2 + s->n;
    const char **label = calloc((size_t)total + 1, sizeof(char *));
    const char **value = calloc((size_t)total + 1, sizeof(char *));
    char (*store)[300] = calloc((size_t)total + 1, sizeof(*store));

    if (!label || !value || !store) {
        free(label); free(value); free(store);
        return;
    }
    menu_frame_geom(c, &f);
    snprintf(title, sizeof(title), "FILE MANAGER");
    draw_menu_frame(c, &f, title);

    int gh = BM_FONT_H * scl;
    snprintf(buf, sizeof(buf), "PATH: %.60s", s->cwd);
    char up[512];
    upcase(up, sizeof(up), buf);
    cnv_text(c, f.x + 3 * BM_FONT_ADVANCE * scl, f.body_y + gh / 2, scl, DOS_DIM, up);

    snprintf(store[0], 300, "[..]");
    snprintf(store[1], 300, "[GENERAL]");
    for (int i = 0; i < s->n; i++) {
        if (s->e[i].dir)
            snprintf(store[2 + i], 300, "[%s]", s->e[i].name);
        else
            snprintf(store[2 + i], 300, " %s", s->e[i].name);
    }
    for (int i = 0; i < total; i++) label[i] = store[i];

    char (*sizes)[32] = calloc((size_t)total + 1, sizeof(*sizes));
    if (sizes) {
        for (int i = 0; i < s->n; i++)
            if (!s->e[i].dir) fm_size(sizes[2 + i], sizeof(sizes[0]), s->e[i].size);
        for (int i = 0; i < total; i++) value[i] = sizes[i][0] ? sizes[i] : NULL;
    }

    fm_draw_rows(c, s, total, label, value);

    fm_geom(c, &x, &w, &y, &rh, &rows);
    (void)rows;
    snprintf(buf, sizeof(buf), "SORT: %s", sort_name(g_fm_sort));
    cnv_text(c, x, f.bottom - 3 * gh, scl, DOS_DIM, buf);
    cnv_text_fit_center(c, f.bottom - 2 * gh, scl, DOS_DIM,
                        "POWER OPEN   HOLD POWER INFO   HOLD BOTH VOL EXIT");

    free(sizes);
    free(label);
    free(value);
    free(store);
}

static void fm_render_general(canvas *c, fm_state *s)
{
    menu_frame f;
    static const char *labels[] = { "NEWEST FIRST", "NAME A-Z", "SIZE BIG -> SMALL" };
    const char *v[3] = { NULL, NULL, NULL };

    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "GENERAL / SORT");
    fm_draw_rows(c, s, 3, labels, v);

    int gh = BM_FONT_H * ui_scale(c->w);
    cnv_text_center(c, f.bottom - 2 * gh, ui_scale(c->w), DOS_DIM,
                    "POWER APPLY   HOLD BOTH VOL EXIT");
}

static void fm_render_help(canvas *c)
{
    menu_frame f;
    static const char *lines[] = {
        "FILE MANAGER",
        "VOL + / -     MOVE",
        "POWER         OPEN",
        "HOLD POWER    RENAME / DELETE",
        "BOTH VOL      BACK ONE LEVEL",
        "HOLD BOTH VOL EXIT",
        "",
        "FOLDERS FIRST, THEN FILES.",
        "SORTING LIVES IN [GENERAL].",
        "TOUCH A ROW TO ACTIVATE IT.",
        "",
        "POWER = OK",
    };

    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "FILE MANAGER");
    int s = ui_scale(c->w);
    int gh = BM_FONT_H * s;
    int step = gh + gh / 3;
    int n = (int)(sizeof(lines) / sizeof(lines[0]));
    int y = f.body_y + ((f.bottom - f.body_y) - n * step) / 2;
    int x = f.x + 3 * BM_FONT_ADVANCE * s;

    for (int i = 0; i < n; i++) {
        cnv_text(c, x, y, s, i == 0 ? DOS_BRIGHT : DOS_FG, lines[i]);
        y += step;
    }
}

static void fm_render_action(canvas *c, fm_state *s)
{
    menu_frame f;
    const char *labels[4];
    const char *v[4] = { NULL, NULL, NULL, NULL };
    int n = 0;

    if (!s->is_dir) labels[n++] = "OPEN";
    labels[n++] = "RENAME";
    labels[n++] = "DELETE";
    labels[n++] = "CANCEL";

    if (s->sel >= n) s->sel = n - 1;
    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "FILE INFO");
    fm_draw_rows(c, s, n, labels, v);

    int gh = BM_FONT_H * ui_scale(c->w);
    char buf[300];
    snprintf(buf, sizeof(buf), "%.60s", s->file);
    cnv_text_center(c, f.bottom - 3 * gh, ui_scale(c->w), DOS_DIM, buf);
    cnv_text_center(c, f.bottom - 2 * gh, ui_scale(c->w), DOS_DIM,
                    "POWER SELECT   HOLD BOTH VOL EXIT");
}

static void fm_render_confirm(canvas *c, fm_state *s, int running)
{
    menu_frame f;
    int scl = ui_scale(c->w);
    int gh = BM_FONT_H * scl;
    char name[64], buf[300];
    const char *labels[2] = { running ? "CLOSE" : "OPEN", "CANCEL" };
    const char *v[2] = { NULL, NULL };

    snprintf(name, sizeof(name), "%.5s", s->file);
    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "AEMULATOR");

    fm_draw_rows(c, s, 2, labels, v);
    cnv_text_center(c, f.body_y + 7 * gh, scl, DOS_BRIGHT,
                    running ? "CLOSE THIS FIRMWARE?" : "OPEN THIS FIRMWARE?");
    snprintf(buf, sizeof(buf), "%s....IMG", name);
    cnv_text_center(c, f.body_y + 9 * gh, scl, DOS_FG, buf);
    cnv_text_center(c, f.body_y + 11 * gh, scl, DOS_FG, "VIA AEMULATOR");
    cnv_text_fit_center(c, f.bottom - 2 * gh, scl, DOS_DIM, "POWER SELECT   HOLD BOTH VOL EXIT");
}

static void fm_render_rename(canvas *c, fm_state *s)
{
    menu_frame f;
    int scl = ui_scale(c->w);
    int gh = BM_FONT_H * scl;
    char buf[300];

    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "RENAME");
    snprintf(buf, sizeof(buf), "NAME: %s", s->edit);
    upcase(buf, sizeof(buf), buf);
    cnv_text(c, f.x + 3 * BM_FONT_ADVANCE * scl, f.body_y + 3 * gh, scl, DOS_FG, buf);
    cnv_text_fit_center(c, f.bottom - 2 * gh, scl, DOS_DIM,
                        "POWER OK   BOTH VOL CANCEL");
}

static const char *emu_res_name(int w, int h)
{
    static char buf[32];
    snprintf(buf, sizeof(buf), "%dX%d", w, h);
    return buf;
}

static void fm_render_emu(canvas *c, fm_state *s)
{
    menu_frame f;
    char rows[8][300];
    const char *label[8];
    const char *val[8];
    int scl = ui_scale(c->w);
    int gh = BM_FONT_H * scl;
    char res[32], name[300];
    int n = 0;

    snprintf(name, sizeof(name), "%s", s->file);
    snprintf(rows[n], 300, "PROFILE: %s", s->cfg_img ? name : "DEFAULT");
    label[n] = rows[n]; val[n] = NULL; n++;

    snprintf(rows[n], 300, "3-BUTTON NAV: %s", s->cfg.nav3 ? "ON" : "OFF");
    label[n] = rows[n]; val[n] = NULL; n++;

    snprintf(rows[n], 300, "RESOLUTION: %s", emu_res_name(s->cfg.w, s->cfg.h));
    label[n] = rows[n]; val[n] = NULL; n++;

    snprintf(rows[n], 300, "AUDIO: %s", s->cfg.audio ? "ON" : "OFF");
    label[n] = rows[n]; val[n] = NULL; n++;

    snprintf(rows[n], 300, "TOUCH: %s", s->cfg.touch ? "ON" : "OFF");
    label[n] = rows[n]; val[n] = NULL; n++;

    snprintf(rows[n], 300, "GPU ACCEL: DISABLED");
    label[n] = rows[n]; val[n] = NULL; n++;

    snprintf(rows[n], 300, "DELETE GUEST DATA");
    label[n] = rows[n]; val[n] = NULL; n++;

    snprintf(rows[n], 300, "SAVE");
    label[n] = rows[n]; val[n] = NULL; n++;

    (void)res;
    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "AEMULATOR SETTINGS");
    fm_draw_rows(c, s, n, label, val);
    cnv_text_fit_center(c, f.bottom - 2 * gh, scl, DOS_DIM,
                        s->from_image ? "POWER CHANGE / SAVE   BOTH VOL OPEN"
                                      : "POWER CHANGE / SAVE   BOTH VOL BACK");
}

static void fm_render_save(canvas *c, fm_state *s)
{
    menu_frame f;
    const char *labels[2] = { "THIS IMAGE", "GLOBAL SETTING" };
    const char *v[2] = { NULL, NULL };
    int scl = ui_scale(c->w);
    int gh = BM_FONT_H * scl;

    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "SAVE SETTINGS");
    fm_draw_rows(c, s, 2, labels, v);
    cnv_text_center(c, f.body_y + 6 * gh, scl, DOS_FG, "SAVE FOR THIS FIRMWARE");
    cnv_text_center(c, f.body_y + 8 * gh, scl, DOS_FG, "OR AS A GLOBAL SETTING?");
    cnv_text_fit_center(c, f.bottom - 2 * gh, scl, DOS_DIM, "POWER SELECT   HOLD BOTH VOL EXIT");
}

static void fm_render_wipe(canvas *c, fm_state *s)
{
    menu_frame f;
    const char *labels[2] = { "DELETE", "CANCEL" };
    const char *v[2] = { NULL, NULL };
    int scl = ui_scale(c->w);
    int gh = BM_FONT_H * scl;
    char buf[300];

    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "DELETE GUEST DATA");
    fm_draw_rows(c, s, 2, labels, v);
    snprintf(buf, sizeof(buf), "WIPE DATA FOR %.40s ?", s->file);
    cnv_text_center(c, f.body_y + 6 * gh, scl, DOS_WARN, buf);
    cnv_text_fit_center(c, f.bottom - 2 * gh, scl, DOS_DIM, "POWER SELECT   HOLD BOTH VOL EXIT");
}

static void fm_render_delete(canvas *c, fm_state *s)
{
    menu_frame f;
    const char *labels[2] = { "DELETE", "CANCEL" };
    const char *v[2] = { NULL, NULL };
    int scl = ui_scale(c->w);
    int gh = BM_FONT_H * scl;
    char buf[300];

    menu_frame_geom(c, &f);
    draw_menu_frame(c, &f, "DELETE FILE");
    fm_draw_rows(c, s, 2, labels, v);
    snprintf(buf, sizeof(buf), "DELETE %.46s ?", s->file);
    cnv_text_center(c, f.body_y + 6 * gh, scl, DOS_WARN, buf);
    cnv_text_fit_center(c, f.bottom - 2 * gh, scl, DOS_DIM, "POWER SELECT   HOLD BOTH VOL EXIT");
}

static void fm_render(canvas *c, fm_state *s)
{
    switch (s->state) {
    case FM_HELP: fm_render_help(c); break;
    case FM_LIST: fm_render_list(c, s); break;
    case FM_GENERAL: fm_render_general(c, s); break;
    case FM_ACTION: fm_render_action(c, s); break;
    case FM_CONFIRM: fm_render_confirm(c, s, g_emu_pid > 0); break;
    case FM_RENAME: fm_render_rename(c, s); break;
    case FM_EMU: fm_render_emu(c, s); break;
    case FM_SAVE: fm_render_save(c, s); break;
    case FM_WIPE: fm_render_wipe(c, s); break;
    case FM_DELETE: fm_render_delete(c, s); break;
    default: break;
    }
}

static int rm_tree(const char *path)
{
    DIR *d = opendir(path);
    if (!d) return unlink(path) == 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        char p[PATH_MAX];
        struct stat st;
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(p, sizeof(p), "%s/%s", path, de->d_name);
        if (lstat(p, &st) < 0) continue;
        if (S_ISDIR(st.st_mode)) rm_tree(p);
        else unlink(p);
    }
    closedir(d);
    return rmdir(path) == 0;
}

static void guest_path(char *out, size_t n, const char *file)
{
    /* The work dir holds unix sockets, and sun_path is 108 bytes: the full
     * file path does not fit. Keep a short stem plus a stable hash. */
    const char *base = strrchr(file, '/');
    base = base ? base + 1 : file;
    unsigned h = 2166136261u;
    for (const char *p = file; *p; p++) {
        h ^= (unsigned char)*p;
        h *= 16777619u;
    }
    char stem[25];
    size_t k = 0;
    for (const char *p = base; *p && k + 1 < sizeof(stem); p++) {
        unsigned char ch = (unsigned char)*p;
        stem[k++] = (isalnum(ch) || ch == '-' || ch == '_' || ch == '.') ? (char)ch : '_';
    }
    stem[k] = 0;
    snprintf(out, n, "%s/guests/%s-%08x", g_data_dir, stem, h);
}

static pid_t g_emu_pid = -1;

static void emu_stop(void)
{
    if (g_emu_pid > 0) {
        kill(-g_emu_pid, SIGTERM);
        kill(g_emu_pid, SIGTERM);
        int st;
        for (int i = 0; i < 20; i++) {
            if (waitpid(g_emu_pid, &st, WNOHANG) == g_emu_pid) break;
            usleep(100000);
        }
        if (waitpid(g_emu_pid, &st, WNOHANG) == 0) {
            kill(-g_emu_pid, SIGKILL);
            kill(g_emu_pid, SIGKILL);
            waitpid(g_emu_pid, &st, 0);
        }
    }
    g_emu_pid = -1;
    bm_log("emulator: stopped");
}

static int emu_start(const char *file, const emu_cfg *cfg)
{
    char work[PATH_MAX], bin[PATH_MAX], log[PATH_MAX], ws[16], hs[16];
    pid_t pid;

    if (g_emu_pid > 0) return 1;
    guest_path(work, sizeof(work), file);
    snprintf(bin, sizeof(bin), "%s/bin/aemu_guest", g_mod_dir);
    if (access(bin, X_OK) != 0) {
        bm_log("emulator: %s missing", bin);
        return 0;
    }
    mkdir(g_data_dir, 0755);

    snprintf(log, sizeof(log), "%s/emulator.log", g_fm_root);
    snprintf(ws, sizeof(ws), "%d", cfg->w);
    snprintf(hs, sizeof(hs), "%d", cfg->h);

    pid = fork();
    if (pid < 0) {
        bm_log("emulator: fork failed: %s", strerror(errno));
        return 0;
    }
    if (pid == 0) {
        int fd = open(log, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            if (fd > 2) close(fd);
        }
        setpgid(0, 0);
        execl(bin, "aemu_guest", "--img", file, "--work", work,
              "--module", g_mod_dir, "--width", ws, "--height", hs, (char *)NULL);
        _exit(127);
    }
    g_emu_pid = pid;
    bm_log("emulator: started pid %d for %s", (int)pid, file);
    return 1;
}

static int touch_state(int *x, int *y, int *down)
{
    static struct bm_input_event evs[64];
    int changed = 0;

    if (g_touch_fd < 0) return 0;
    for (;;) {
        ssize_t r = read(g_touch_fd, evs, sizeof(evs));
        if (r <= 0) break;
        size_t cnt = (size_t)r / sizeof(evs[0]);
        for (size_t i = 0; i < cnt; i++) {
            struct bm_input_event *e = &evs[i];
            if (e->type == EV_ABS_) {
                if (e->code == ABS_MT_POSITION_X_) { g_touch_x = e->value; changed = 1; }
                else if (e->code == ABS_MT_POSITION_Y_) { g_touch_y = e->value; changed = 1; }
                else if (e->code == ABS_MT_TRACKING_ID_) {
                    g_touch_down = e->value >= 0;
                    changed = 1;
                }
            } else if (e->type == EV_KEY_ && e->code == KEY_BTN_TOUCH_) {
                g_touch_down = e->value != 0;
                changed = 1;
            }
        }
    }
    if (x) *x = g_touch_x;
    if (y) *y = g_touch_y;
    if (down) *down = g_touch_down;
    return changed;
}

enum { EMU_VIEW, EMU_QUICK, EMU_QUICK_SETTINGS, EMU_LOGS };

typedef struct {
    int fd, w, h;
    unsigned char *map;
    uint32_t *px;
    size_t maplen;
} guest_fb;

static int guest_read_file(const char *path, char *out, size_t n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t r = read(fd, out, n - 1);
    close(fd);
    if (r <= 0) return 0;
    out[r] = 0;
    return 1;
}

static int guest_status(const char *work, char *root, size_t rn, int *w, int *h)
{
    char path[PATH_MAX], buf[1024], *line, *nl;
    snprintf(path, sizeof(path), "%s/status", work);
    if (!guest_read_file(path, buf, sizeof(buf))) return 0;
    root[0] = 0;
    line = buf;
    while (line && *line) {
        nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (!strncmp(line, "ROOT=", 5)) snprintf(root, rn, "%s", line + 5);
        else if (!strncmp(line, "WIDTH=", 6)) *w = atoi(line + 6);
        else if (!strncmp(line, "HEIGHT=", 7)) *h = atoi(line + 7);
        line = nl ? nl + 1 : NULL;
    }
    return root[0] != 0;
}

static int guest_fb_open(guest_fb *g, const char *work, int w, int h)
{
    char root[PATH_MAX], path[PATH_MAX];
    struct stat st;

    memset(g, 0, sizeof(*g));
    g->fd = -1;
    if (!guest_status(work, root, sizeof(root), &w, &h)) return 0;
    if (w < 1 || h < 1) return 0;
    snprintf(path, sizeof(path), "%s/dev/graphics/fb0", root);
    g->fd = open(path, O_RDONLY);
    if (g->fd < 0) return 0;
    if (fstat(g->fd, &st) < 0 || (size_t)st.st_size < (size_t)w * h * 4) {
        close(g->fd);
        g->fd = -1;
        return 0;
    }
    g->maplen = (size_t)w * h * 4;
    g->map = mmap(NULL, g->maplen, PROT_READ, MAP_SHARED, g->fd, 0);
    if (g->map == MAP_FAILED) {
        g->map = NULL;
        close(g->fd);
        g->fd = -1;
        return 0;
    }
    g->px = malloc((size_t)w * h * 4);
    if (!g->px) {
        munmap(g->map, g->maplen);
        g->map = NULL;
        close(g->fd);
        g->fd = -1;
        return 0;
    }
    g->w = w;
    g->h = h;
    bm_log("guest: framebuffer %dx%d at %s", w, h, path);
    return 1;
}

static void guest_fb_close(guest_fb *g)
{
    if (g->map) munmap(g->map, g->maplen);
    if (g->px) free(g->px);
    if (g->fd >= 0) close(g->fd);
    memset(g, 0, sizeof(*g));
    g->fd = -1;
}

/* guest fb0 is RGBA bytes; the canvas and DRM buffer are 0x00RRGGBB */
static void guest_fb_refresh(guest_fb *g)
{
    size_t n = (size_t)g->w * g->h;
    const uint32_t *src = (const uint32_t *)g->map;
    for (size_t i = 0; i < n; i++)
        g->px[i] = __builtin_bswap32(src[i]) >> 8;
}

static int guest_fb_has_content(const guest_fb *g)
{
    size_t n = (size_t)g->w * g->h;
    for (size_t i = 0; i < n; i++)
        if (g->px[i] & 0xffffff) return 1;
    return 0;
}

static void guest_rect(const canvas *c, const guest_fb *g, int *dx, int *dy, int *dw, int *dh)
{
    if ((long long)c->w * g->h <= (long long)c->h * g->w) {
        *dw = c->w;
        *dh = (int)((long long)g->h * *dw / g->w);
    } else {
        *dh = c->h;
        *dw = (int)((long long)g->w * *dh / g->h);
    }
    *dx = (c->w - *dw) / 2;
    *dy = (c->h - *dh) / 2;
}

static void guest_draw(canvas *c, const guest_fb *g)
{
    int dx, dy, dw, dh;
    guest_rect(c, g, &dx, &dy, &dw, &dh);
    if (dx == 0 && dy == 0 && dw == g->w && dh == g->h) {
        memcpy(c->px, g->px, (size_t)g->w * g->h * 4);
        return;
    }
    cnv_rect(c, 0, 0, c->w, c->h, 0x000000);
    for (int y = 0; y < dh; y++) {
        int sy = (int)((long long)y * g->h / dh);
        uint32_t *row = g->px + (size_t)sy * g->w;
        uint32_t *out = c->px + (size_t)(dy + y) * c->w + dx;
        for (int x = 0; x < dw; x++)
            out[x] = row[(int)((long long)x * g->w / dw)];
    }
}

static int guest_host_connect(const char *work)
{
    char path[PATH_MAX];
    struct sockaddr_un sa;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    snprintf(path, sizeof(path), "%s/host.sock", work);
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void guest_send_touch(int fd, int x, int y, int down)
{
    int32_t cmd[3] = { x, y, down };
    if (fd >= 0) send(fd, cmd, sizeof(cmd), MSG_NOSIGNAL | MSG_DONTWAIT);
}

#define LOG_MAX_ROWS 256
#define LOG_MAX_COLS 160

static char g_log_rows[LOG_MAX_ROWS][LOG_MAX_COLS];
static int g_log_nrows;

static void log_row_add(const char *s, int n)
{
    if (n > LOG_MAX_COLS - 1) n = LOG_MAX_COLS - 1;
    if (g_log_nrows == LOG_MAX_ROWS) {
        memmove(g_log_rows[0], g_log_rows[1],
                sizeof(g_log_rows[0]) * (LOG_MAX_ROWS - 1));
        g_log_nrows--;
    }
    memcpy(g_log_rows[g_log_nrows], s, (size_t)n);
    g_log_rows[g_log_nrows][n] = 0;
    g_log_nrows++;
}

static void log_add_text(const char *s, int n, int scale, int maxw)
{
    char cur[LOG_MAX_COLS];
    int len = 0, w = 0;

    for (int i = 0; i < n; i++) {
        unsigned ch = (unsigned char)s[i];
        int cw;
        if (ch == '\r') continue;
        if (ch == '\t') ch = ' ';
        if (ch < 0x20 || ch > 0x7e) ch = '?';
        cw = ch >= BM_FONT_FIRST && ch < BM_FONT_FIRST + BM_FONT_N
                 ? bm_font[ch - BM_FONT_FIRST][1] * scale : 0;
        if (len && w + cw > maxw) {
            log_row_add(cur, len);
            len = 0;
            w = 0;
        }
        if (len < LOG_MAX_COLS - 1) {
            cur[len++] = (char)ch;
            w += cw;
        }
    }
    log_row_add(cur, len);
}

static void log_add_lines(const char *s, int n, int scale, int maxw)
{
    int i = 0;

    while (i < n) {
        int j = i;
        while (j < n && s[j] != '\n') j++;
        log_add_text(s + i, j - i, scale, maxw);
        i = j + 1;
    }
}

static void log_parse_android(const char *s, int n, int scale, int maxw)
{
    static char line[4096];
    int i = 0;

    while (i < n) {
        int t0, tlen, m0, mlen, len;
        i++;                                    /* priority byte */
        t0 = i;
        while (i < n && s[i]) i++;
        tlen = i - t0;
        if (i < n) i++;
        m0 = i;
        while (i < n && s[i]) i++;
        mlen = i - m0;
        if (i < n) i++;

        if (tlen > 60) tlen = 60;
        memcpy(line, s + t0, (size_t)tlen);
        len = tlen;
        if (len && mlen) {
            line[len++] = ':';
            line[len++] = ' ';
        }
        if (mlen > (int)sizeof(line) - len - 1) mlen = (int)sizeof(line) - len - 1;
        if (mlen > 0) memcpy(line + len, s + m0, (size_t)mlen);
        len += mlen;
        log_add_lines(line, len, scale, maxw);
    }
}

static char g_log_buf[65536];

static void log_read(const char *path, int android, int scale, int maxw)
{
    struct stat st;
    off_t len;
    ssize_t got = 0;
    int fd = open(path, O_RDONLY);
    int cut;

    if (fd < 0) {
        log_add_text("(log not available yet)", 22, scale, maxw);
        return;
    }
    if (fstat(fd, &st) < 0 || st.st_size <= 0) {
        close(fd);
        log_add_text("(log is empty)", 14, scale, maxw);
        return;
    }
    len = st.st_size;
    cut = len > (off_t)sizeof(g_log_buf) - 1;
    if (cut && lseek(fd, len - (off_t)sizeof(g_log_buf) + 1, SEEK_SET) < 0) {
        close(fd);
        log_add_text("(log not readable)", 17, scale, maxw);
        return;
    }
    if (cut) len = (off_t)sizeof(g_log_buf) - 1;
    while (got < len) {
        ssize_t r = read(fd, g_log_buf + got, (size_t)(len - got));
        if (r <= 0) break;
        got += r;
    }
    close(fd);
    if (got <= 0) {
        log_add_text("(log is empty)", 14, scale, maxw);
        return;
    }

    int i = 0;
    if (cut) {
        if (android) {
            int nul = 0;
            while (i < got && nul < 2) {
                if (!g_log_buf[i]) nul++;
                i++;
            }
        } else {
            while (i < got && g_log_buf[i] != '\n') i++;
            if (i < got) i++;
        }
    }
    if (android)
        log_parse_android(g_log_buf + i, (int)got - i, scale, maxw);
    else
        log_add_lines(g_log_buf + i, (int)got - i, scale, maxw);
}

static void log_render(canvas *c, int android, const char *work)
{
    int scale = 1;
    int gh = BM_FONT_H * scale;
    int ts = 2;
    int th = BM_FONT_H * ts;
    int maxw = c->w - 2 * BM_FONT_ADVANCE;
    int top, bottom, visible, start;
    char path[PATH_MAX];

    if (android)
        snprintf(path, sizeof(path), "%s/logcat-main", work);
    else
        snprintf(path, sizeof(path), "%s/emulator.log", g_fm_root);

    g_log_nrows = 0;
    log_read(path, android, scale, maxw);

    cnv_fill(c, DOS_BG);
    cnv_text(c, BM_FONT_ADVANCE, gh / 3, ts, DOS_BRIGHT,
             android ? "ANDROID LOG" : "EMULATOR LOG");

    top = th + gh;
    bottom = 2 * gh;
    visible = (c->h - top - bottom) / gh;
    if (visible < 1) visible = 1;
    start = g_log_nrows > visible ? g_log_nrows - visible : 0;
    for (int i = 0; i < visible && start + i < g_log_nrows; i++)
        cnv_text(c, BM_FONT_ADVANCE, top + i * gh, scale, DOS_FG,
                 g_log_rows[start + i]);

    cnv_text(c, BM_FONT_ADVANCE, c->h - gh - gh / 2, scale, DOS_DIM,
             android ? "VOL +/- EMULATOR LOG   POWER BACK"
                     : "VOL +/- ANDROID LOG   POWER BACK");
}

static int emu_run(canvas *c, fm_state *s)
{
    guest_fb g;
    const char *file = s->path[0] ? s->path : s->file;
    char work[PATH_MAX];
    int host = -1;
    long long started = now_ms(), last_frame = 0;
    int dirty = 1, shown = 0;
    int vol_up = 0, vol_down = 0, chord = 0;
    long long chord_at = 0;
    int view = EMU_VIEW;
    int qsel = 0;
    int quick_rows = 4;
    int log_src = 0;
    long long last_log = 0;

    memset(&g, 0, sizeof(g));
    g.fd = -1;
    guest_path(work, sizeof(work), file);

    while (g_emu_pid > 0 && now_ms() - started < 20000) {
        int st;
        if (waitpid(g_emu_pid, &st, WNOHANG) == g_emu_pid) {
            bm_log("emulator: exited before display (status %d)", WEXITSTATUS(st));
            g_emu_pid = -1;
            break;
        }
        if (guest_fb_open(&g, work, s->cfg.w, s->cfg.h)) break;
        usleep(200000);
    }
    if (g.fd < 0) {
        if (g_emu_pid <= 0) {
            bm_log("guest: exited before exposing a framebuffer");
            snprintf(g_notice_buf, sizeof(g_notice_buf),
                     "emulator exited - see emulator.log");
        } else {
            bm_log("guest: no framebuffer after 20s");
            snprintf(g_notice_buf, sizeof(g_notice_buf),
                     "emulator did not expose a framebuffer");
        }
        g_notice = g_notice_buf;
        return 0;
    }

    touch_flush();

    while (g_emu_pid > 0) {
        int st;
        if (waitpid(g_emu_pid, &st, WNOHANG) == g_emu_pid) {
            bm_log("emulator: exited");
            g_emu_pid = -1;
            break;
        }
        if (host < 0) host = guest_host_connect(work);

        struct pollfd pfd[1 + MAX_KEYS];
        int np = 0;
        int touch_idx = -1;
        if (g_touch_fd >= 0) {
            touch_idx = np;
            pfd[np].fd = g_touch_fd; pfd[np].events = POLLIN; pfd[np].revents = 0; np++;
        }
        for (int i = 0; i < g_nkeys; i++) {
            pfd[np].fd = g_kfds[i].fd; pfd[np].events = POLLIN; pfd[np].revents = 0; np++;
        }

        poll(pfd, (nfds_t)np, 16);
        if (g_disp.type == 2) drm_keepalive();

        long long now = now_ms();
        if (now - last_frame >= 33) {
            guest_fb_refresh(&g);
            last_frame = now;
            if (!shown && guest_fb_has_content(&g)) {
                shown = 1;
                bm_log("guest: first frame after %lld ms", now_ms() - started);
            }
            if (view == EMU_VIEW) dirty = 1;
        }
        if (view == EMU_LOGS && now - last_log >= 400) {
            last_log = now;
            dirty = 1;
        }

        int tx, ty, td;
        if (touch_idx >= 0 && (pfd[touch_idx].revents & POLLIN)) {
            if (touch_state(&tx, &ty, &td)) {
                int span = g_touch_xmax - g_touch_xmin + 1;
                int span_y = g_touch_ymax - g_touch_ymin + 1;
                int cx = (tx - g_touch_xmin) * c->w / span;
                int cy = (ty - g_touch_ymin) * c->h / span_y;
                if (view == EMU_VIEW) {
                    int dw, dh, dx, dy;
                    guest_rect(c, &g, &dx, &dy, &dw, &dh);
                    if (cx >= dx && cx < dx + dw && cy >= dy && cy < dy + dh) {
                        guest_send_touch(host, (cx - dx) * g.w / dw,
                                         (cy - dy) * g.h / dh, td ? 1 : 0);
                    }
                }
            }
        }

        struct key_event ev[32];
        int n = input_drain(ev, 32);
        for (int i = 0; i < n; i++) {
            struct key_event *e = &ev[i];
            int *st = e->code == KEY_VOLUMEUP_ ? &vol_up :
                      e->code == KEY_VOLUMEDOWN_ ? &vol_down : NULL;
            if (!st) continue;
            if (e->value == 1) {
                if (*st) continue;
                *st = 1;
                if (vol_up && vol_down && !chord) {
                    chord = 1;
                    chord_at = now_ms();
                }
            } else if (e->value == 0) {
                *st = 0;
                if (chord) {
                    if (now_ms() - chord_at < 700) {
                        if (view == EMU_QUICK) {
                            view = EMU_VIEW;
                            dirty = 1;
                        } else {
                            view = EMU_QUICK;
                            qsel = 0;
                            dirty = 1;
                        }
                    }
                    chord = 0;
                }
            }
        }

        if (chord && now_ms() - chord_at >= 700 && view == EMU_VIEW) {
            view = EMU_QUICK;
            qsel = 0;
            dirty = 1;
        }

        if (view == EMU_LOGS) {
            for (int i = 0; i < n; i++) {
                if (ev[i].value != 1) continue;
                if (ev[i].code == KEY_VOLUMEUP_ || ev[i].code == KEY_VOLUMEDOWN_) {
                    log_src ^= 1;
                    last_log = 0;
                    dirty = 1;
                } else if (ev[i].code == KEY_POWER_) {
                    view = EMU_QUICK;
                    dirty = 1;
                }
            }
        }

        if (view == EMU_QUICK) {
            int mv = 0, act = 0;
            for (int i = 0; i < n; i++) {
                if (ev[i].value != 1) continue;
                if (ev[i].code == KEY_VOLUMEUP_) mv = -1;
                else if (ev[i].code == KEY_VOLUMEDOWN_) mv = 1;
                else if (ev[i].code == KEY_POWER_) act = 1;
            }
            if (mv) { qsel = (qsel + quick_rows + mv) % quick_rows; dirty = 1; }
            if (act) {
                if (qsel == 0) { view = EMU_VIEW; dirty = 1; }
                else if (qsel == 1) {
                    s->state = FM_EMU;
                    fm_render(c, s);
                    disp_commit(c);
                    emu_settings_screen(c, s);
                    s->state = FM_CONFIRM;
                    dirty = 1;
                } else if (qsel == 2) {
                    view = EMU_LOGS;
                    log_src = 0;
                    last_log = 0;
                    dirty = 1;
                } else if (qsel == 3) {
                    emu_stop();
                    break;
                }
            }
        }

        if ((dirty || view == EMU_QUICK) && g_disp.type) {
            if (view == EMU_LOGS) {
                log_render(c, log_src, work);
            } else {
                guest_draw(c, &g);
                if (!shown) {
                    int scl = ui_scale(c->w);
                    cnv_text_center(c, c->h / 2 - BM_FONT_H * scl, scl, DOS_FG,
                                    "STARTING ANDROID");
                    cnv_text_center(c, c->h / 2 + BM_FONT_H * scl, scl, DOS_DIM,
                                    "PLEASE WAIT");
                }
            }
            if (view == EMU_QUICK) {
                menu_frame f;
                int scl = ui_scale(c->w);
                int gh = BM_FONT_H * scl;
                static const char *lbl[] = { "RESUME", "SETTINGS", "LOGS", "CLOSE" };
                menu_frame_geom(c, &f);
                cnv_rect(c, 0, 0, c->w, c->h, 0x000000);
                cnv_rect(c, f.x, f.top, f.w, f.bottom - f.top, 0x0a0a0a);
                draw_menu_frame(c, &f, "EMULATOR MENU");
                int y = f.body_y + 3 * gh;
                for (int i = 0; i < 4; i++) {
                    if (i == qsel)
                        cnv_rect(c, f.x + 2 * BM_FONT_ADVANCE * scl, y - gh / 2,
                                 f.w - 4 * BM_FONT_ADVANCE * scl, gh + gh / 2, DOS_SEL_BG);
                    cnv_text(c, f.x + 4 * BM_FONT_ADVANCE * scl, y, scl,
                             i == qsel ? DOS_SEL_FG : DOS_FG, lbl[i]);
                    y += gh + gh / 2;
                }
                cnv_text_center(c, f.bottom - 2 * gh, scl, DOS_DIM,
                                "VOL +/- MOVE   POWER OK");
            }
            disp_commit(c);
            dirty = 0;
        }
    }

    if (host >= 0) close(host);
    guest_fb_close(&g);
    return 1;
}

static void fm_open_selected(fm_state *s)
{
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s/%s", s->cwd, s->file);
    if (s->is_dir) {
        fm_load(s, full);
        s->state = FM_LIST;
        s->sel = 0;
        return;
    }
    if (has_img_ext(s->file)) {
        snprintf(s->path, sizeof(s->path), "%s", full);
        emu_cfg_for(&s->store, s->file, &s->cfg, &s->cfg_img);
        s->from_image = 1;
        s->state = FM_EMU;
        s->sel = 0;
    } else {
        snprintf(g_notice_buf, sizeof(g_notice_buf), "only .img files can be opened");
        g_notice = g_notice_buf;
    }
}

static void fm_do_delete(fm_state *s)
{
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s/%s", s->cwd, s->file);
    if (rm_tree(full)) {
        bm_log("filemanager: deleted %s", full);
        fm_load(s, s->cwd);
        s->state = FM_LIST;
    } else {
        snprintf(g_notice_buf, sizeof(g_notice_buf), "delete failed: %s", strerror(errno));
        g_notice = g_notice_buf;
    }
}

static int fm_run(canvas *c, fm_state *s)
{
    int dirty = 1;
    int power_down = 0;
    long long power_at = 0;
    int vol_up = 0, vol_down = 0, chord = 0, chord_fired = 0;
    long long chord_start = 0;

    touch_flush();
    while (!s->done) {
        if (g_disp.type && dirty) {
            fm_render(c, s);
            if (s->state == FM_RENAME) render_keyboard(c);
            disp_commit(c);
            dirty = 0;
        }

        struct pollfd pfd[1 + MAX_KEYS];
        int np = 0;
        int touch_idx = -1;
        if (g_touch_fd >= 0) {
            touch_idx = np;
            pfd[np].fd = g_touch_fd; pfd[np].events = POLLIN; pfd[np].revents = 0; np++;
        }
        for (int i = 0; i < g_nkeys; i++) {
            pfd[np].fd = g_kfds[i].fd; pfd[np].events = POLLIN; pfd[np].revents = 0; np++;
        }
        poll(pfd, (nfds_t)np, 30);
        if (g_disp.type == 2) drm_keepalive();

        if (touch_idx >= 0 && (pfd[touch_idx].revents & POLLIN)) {
            int rx, ry;
            if (touch_read(&rx, &ry)) {
                int span = g_touch_xmax - g_touch_xmin + 1;
                int span_y = g_touch_ymax - g_touch_ymin + 1;
                int x = (rx - g_touch_xmin) * c->w / span;
                int y = (ry - g_touch_ymin) * c->h / span_y;

                if (s->state == FM_RENAME) {
                    int row, col;
                    if (kb_key_at(c, x, y, &row, &col)) kb_activate(-1, row, col);
                    dirty = 1;
                    continue;
                }
                if (s->state == FM_HELP) { s->state = FM_LIST; dirty = 1; continue; }
                int hit = fm_row_at(c, s, x, y);
                if (hit < 0) { dirty = 1; continue; }
                if (s->state == FM_LIST) {
                    if (hit == 0) {
                        char up[PATH_MAX];
                        snprintf(up, sizeof(up), "%s/..", s->cwd);
                        fm_load(s, up);
                        s->sel = 0;
                    } else if (hit == 1) {
                        s->state = FM_GENERAL;
                        s->sel = g_fm_sort;
                    } else if (hit - 2 < s->n) {
                        s->sel = hit;
                        snprintf(s->file, sizeof(s->file), "%s", s->e[hit - 2].name);
                        s->is_dir = s->e[hit - 2].dir;
                        fm_open_selected(s);
                    }
                } else {
                    int limit = 8;
                    if (s->state == FM_GENERAL) limit = 3;
                    else if (s->state == FM_ACTION) limit = s->is_dir ? 3 : 4;
                    else if (s->state != FM_EMU) limit = 2;
                    if (hit >= 0 && hit < limit) s->sel = hit;
                    if (s->state == FM_GENERAL || s->state == FM_EMU)
                        goto short_power;
                    goto tap_activate;
                }
                dirty = 1;
                continue;
            }
        }

        struct key_event ev[32];
        int n = input_drain(ev, 32);
        for (int i = 0; i < n; i++) {
            struct key_event *e = &ev[i];

            if (e->code == KEY_POWER_) {
                if (e->value == 1) { power_down = 1; power_at = now_ms(); }
                else if (e->value == 0 && power_down) {
                    power_down = 0;
                    if (now_ms() - power_at >= 700) goto long_power;
                    goto short_power;
                }
                continue;
            }
            if (e->code != KEY_VOLUMEUP_ && e->code != KEY_VOLUMEDOWN_) continue;

            int *st = e->code == KEY_VOLUMEUP_ ? &vol_up : &vol_down;
            if (e->value == 1) {
                if (*st) continue;
                *st = 1;
                if (vol_up && vol_down && !chord) {
                    chord = 1;
                    chord_fired = 0;
                    chord_start = now_ms();
                }
            } else if (e->value == 0) {
                *st = 0;
                if (chord) {
                    int quick = !chord_fired;
                    chord = 0;
                    chord_fired = 0;
                    if (quick) goto go_back;
                    continue;
                }
                if (s->state == FM_LIST || s->state == FM_GENERAL) {
                    int count = s->state == FM_LIST ? s->n + 2 : 3;
                    if (e->code == KEY_VOLUMEUP_) s->sel = (s->sel + count - 1) % count;
                    else s->sel = (s->sel + 1) % count;
                    buzz(g_vibepath);
                    dirty = 1;
                } else if (s->state == FM_ACTION || s->state == FM_CONFIRM ||
                           s->state == FM_SAVE || s->state == FM_WIPE ||
                           s->state == FM_DELETE) {
                    int count = s->state == FM_CONFIRM || s->state == FM_SAVE ||
                                s->state == FM_WIPE || s->state == FM_DELETE ? 2 : 4;
                    if (s->state == FM_ACTION && s->is_dir) count = 3;
                    if (e->code == KEY_VOLUMEUP_) s->sel = (s->sel + count - 1) % count;
                    else s->sel = (s->sel + 1) % count;
                    buzz(g_vibepath);
                    dirty = 1;
                } else if (s->state == FM_EMU) {
                    if (e->code == KEY_VOLUMEUP_) s->sel = (s->sel + 7) % 8;
                    else s->sel = (s->sel + 1) % 8;
                    buzz(g_vibepath);
                    dirty = 1;
                }
            }
        }

        if (chord && !chord_fired && now_ms() - chord_start >= 700) {
            bm_log("file manager: both volume keys held - back to menu");
            s->done = 1;
            dirty = 1;
            continue;
        }

        if (s->state == FM_RENAME && g_kb_done) {
            g_kb_done = 0;
            if (!g_kb_cancel) {
                char full[PATH_MAX], dst[PATH_MAX];
                snprintf(full, sizeof(full), "%s/%s", s->cwd, s->file);
                snprintf(dst, sizeof(dst), "%s/%s", s->cwd, s->edit);
                if (rename(full, dst) == 0) {
                    fm_load(s, s->cwd);
                    s->state = FM_LIST;
                    s->sel = 0;
                } else {
                    snprintf(g_notice_buf, sizeof(g_notice_buf), "rename failed: %s", strerror(errno));
                    g_notice = g_notice_buf;
                    s->state = FM_LIST;
                }
            } else {
                s->state = FM_ACTION;
            }
            g_kb_cancel = 0;
            dirty = 1;
        }
        continue;

short_power:
        if (s->state == FM_RENAME) { g_kb_done = 1; continue; }
        if (s->state == FM_HELP) { s->state = FM_LIST; dirty = 1; continue; }
        if (s->state == FM_LIST) {
            if (s->sel == 0) {
                char up[PATH_MAX];
                snprintf(up, sizeof(up), "%s/..", s->cwd);
                fm_load(s, up);
                s->sel = 0;
            } else if (s->sel == 1) {
                s->state = FM_GENERAL;
                s->sel = g_fm_sort;
            } else if (s->sel - 2 < s->n) {
                snprintf(s->file, sizeof(s->file), "%s", s->e[s->sel - 2].name);
                s->is_dir = s->e[s->sel - 2].dir;
                fm_open_selected(s);
            }
            dirty = 1;
            continue;
        }
        if (s->state == FM_GENERAL) {
            g_fm_sort = s->sel;
            fm_sort_save();
            fm_load(s, s->cwd);
            s->state = FM_LIST;
            s->sel = 0;
            dirty = 1;
            continue;
        }
        if (s->state == FM_ACTION || s->state == FM_CONFIRM ||
            s->state == FM_SAVE || s->state == FM_WIPE ||
            s->state == FM_DELETE) {
            goto tap_activate;
        }
        if (s->state == FM_EMU) {
            int row = s->sel;
            if (row == 0) {
                if (s->cfg_img) {
                    s->cfg_img = 0;
                    s->cfg = s->store.def;
                } else {
                    emu_cfg_for(&s->store, s->file, &s->cfg, &s->cfg_img);
                }
            } else if (row == 1) s->cfg.nav3 = !s->cfg.nav3;
            else if (row == 2) {
                int cur = 0;
                for (int i = 0; i < EMU_NRES; i++)
                    if (emu_res[i][0] == s->cfg.w && emu_res[i][1] == s->cfg.h) cur = i;
                cur = (cur + 1) % EMU_NRES;
                s->cfg.w = emu_res[cur][0];
                s->cfg.h = emu_res[cur][1];
            } else if (row == 3) s->cfg.audio = !s->cfg.audio;
            else if (row == 4) s->cfg.touch = !s->cfg.touch;
            else if (row == 6) { s->state = FM_WIPE; s->wipe_sel = 0; s->sel = 0; }
            else if (row == 7) { s->state = FM_SAVE; s->save_sel = 0; s->sel = 0; }
            dirty = 1;
            continue;
        }
        continue;

long_power:
        if (s->state == FM_LIST && s->sel >= 2 && s->sel - 2 < s->n) {
            snprintf(s->file, sizeof(s->file), "%s", s->e[s->sel - 2].name);
            s->is_dir = s->e[s->sel - 2].dir;
            s->state = FM_ACTION;
            s->action_sel = 0;
            s->sel = 0;
            dirty = 1;
        } else if (s->state == FM_CONFIRM && g_emu_pid > 0) {
            emu_stop();
            dirty = 1;
        }
        continue;

tap_activate:
        if (s->state == FM_ACTION) {
            int nrow = s->is_dir ? 3 : 4;
            if (s->sel >= nrow) s->sel = nrow - 1;
            if (!s->is_dir && s->sel == 0) {
                fm_open_selected(s);
            } else if (s->sel == (s->is_dir ? 0 : 1)) {
                snprintf(s->edit, sizeof(s->edit), "%s", s->file);
                s->edit_len = (int)strlen(s->edit);
                g_kb_buf = s->edit;
                g_kb_cap = sizeof(s->edit) - 1;
                g_kb_len = (size_t)s->edit_len;
                g_kb_done = g_kb_cancel = 0;
                s->state = FM_RENAME;
                g_kb_open = 1;
            } else if (s->sel == (s->is_dir ? 1 : 2)) {
                s->state = FM_DELETE;
                s->sel = 0;
            } else {
                s->state = FM_LIST;
            }
            dirty = 1;
            continue;
        }
        if (s->state == FM_CONFIRM) {
            if (s->sel == 0) {
                if (g_emu_pid > 0) {
                    emu_stop();
                } else {
                    emu_cfg_for(&s->store, s->file, &s->cfg, &s->cfg_img);
                    emu_start(s->path[0] ? s->path : s->file, &s->cfg);
                    emu_run(c, s);
                }
            }
            s->state = FM_LIST;
            s->from_image = 0;
            dirty = 1;
            continue;
        }
        if (s->state == FM_SAVE) {
            if (s->save_sel == 0) {
                emu_cfg_store(&s->store, s->file, &s->cfg);
            } else {
                s->store.def = s->cfg;
            }
            emu_store_save(&s->store);
            s->state = s->from_image ? FM_CONFIRM : FM_EMU;
            s->sel = s->from_image ? 0 : 7;
            dirty = 1;
            continue;
        }
        if (s->state == FM_WIPE) {
            if (s->sel == 0) {
                char gp[PATH_MAX];
                guest_path(gp, sizeof(gp), s->file);
                rm_tree(gp);
                bm_log("emulator: wiped %s", gp);
            }
            s->state = FM_EMU;
            s->sel = 6;
            dirty = 1;
            continue;
        }
        if (s->state == FM_DELETE) {
            if (s->sel == 0) fm_do_delete(s);
            else s->state = FM_LIST;
            dirty = 1;
            continue;
        }
        continue;

go_back:
        chord = 0;
        vol_up = vol_down = 0;
        if (s->state == FM_HELP) { s->done = 1; }
        else if (s->state == FM_LIST) {
            if (strcmp(s->cwd, g_fm_root)) {
                char up[PATH_MAX];
                snprintf(up, sizeof(up), "%s/..", s->cwd);
                fm_load(s, up);
                s->sel = 0;
            }
        } else if (s->state == FM_RENAME) {
            g_kb_buf = NULL;
            s->state = FM_ACTION;
        } else if (s->state == FM_EMU && s->standalone) {
            s->done = 1;
        } else if (s->state == FM_EMU && s->from_image) {
            s->state = FM_CONFIRM;
            s->sel = 0;
        } else if (s->state == FM_EMU || s->state == FM_GENERAL ||
                   s->state == FM_ACTION || s->state == FM_CONFIRM ||
                   s->state == FM_SAVE || s->state == FM_WIPE ||
                   s->state == FM_DELETE) {
            s->state = FM_LIST;
        }
        dirty = 1;
    }
    return 1;
}

static int file_manager(canvas *c)
{
    fm_state s;

    memset(&s, 0, sizeof(s));
    s.state = FM_HELP;
    s.sel = 0;
    emu_store_load(&s.store);
    fm_sort_file();
    fm_load(&s, g_fm_root);
    s.state = FM_HELP;

    fm_run(c, &s);
    fm_free(&s);
    return 1;
}

static void emu_settings_screen(canvas *c, fm_state *s)
{
    fm_state t;

    memset(&t, 0, sizeof(t));
    snprintf(t.file, sizeof(t.file), "%s", s->file);
    snprintf(t.path, sizeof(t.path), "%s", s->path);
    t.store = s->store;
    emu_cfg_for(&t.store, t.file, &t.cfg, &t.cfg_img);
    t.state = FM_EMU;
    t.standalone = 1;
    t.sel = 0;
    fm_run(c, &t);
    s->store = t.store;
}

static int alpine_mounts(const char *root)
{
    if (unshare(CLONE_NEWNS) < 0)
        return 0;
    mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL);

    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/proc", root);
    mount("proc", p, "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    snprintf(p, sizeof(p), "%s/sys", root);
    mount("/sys", p, NULL, MS_BIND | MS_REC, NULL);
    snprintf(p, sizeof(p), "%s/dev", root);
    mount("/dev", p, NULL, MS_BIND | MS_REC, NULL);
    snprintf(p, sizeof(p), "%s/tmp", root);
    mount("tmpfs", p, "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
    return 1;
}

static int alpine_console(canvas *c)
{
    char path[PATH_MAX];
    struct stat st;
    snprintf(path, sizeof(path), "%s/bin/busybox", g_alpine_root);
    if (stat(path, &st) < 0) {
        snprintf(g_notice_buf, sizeof(g_notice_buf),
                 "alpine root not found: %s", g_alpine_root);
        g_notice = g_notice_buf;
        bm_log("alpine: %s missing: %s", path, strerror(errno));
        return 0;
    }

    int scale = 2;
    int cols = 80, rows = 24;
    if (g_disp.w > 0 && g_disp.h > 0) {
        cols = g_disp.w / (BM_FONT_ADVANCE * scale);
        rows = g_disp.h / (BM_FONT_H * scale);
        if (cols < 20) {
            scale = 1;
            cols = g_disp.w / BM_FONT_ADVANCE;
            rows = g_disp.h / BM_FONT_H;
        }
    }
    if (cols > TERM_MAX_COLS) cols = TERM_MAX_COLS;
    if (rows > TERM_MAX_ROWS) rows = TERM_MAX_ROWS;
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;

    int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (master < 0) {
        bm_log("alpine: posix_openpt failed: %s", strerror(errno));
        return 0;
    }
    if (grantpt(master) < 0 || unlockpt(master) < 0) {
        bm_log("alpine: grantpt/unlockpt failed: %s", strerror(errno));
        close(master);
        return 0;
    }
    char *slave_name = ptsname(master);
    if (!slave_name) {
        bm_log("alpine: ptsname failed: %s", strerror(errno));
        close(master);
        return 0;
    }
    char slave[128];
    snprintf(slave, sizeof(slave), "%s", slave_name);

    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col = (unsigned short)cols;
    ws.ws_row = (unsigned short)rows;
    ioctl(master, TIOCSWINSZ, &ws);

    bm_log("alpine: console %dx%d, root %s", cols, rows, g_alpine_root);

    pid_t pid = fork();
    if (pid < 0) {
        bm_log("alpine: fork failed: %s", strerror(errno));
        close(master);
        return 0;
    }
    if (pid == 0) {
        setsid();
        int sfd = open(slave, O_RDWR);
        if (sfd < 0) _exit(127);
        ioctl(sfd, TIOCSCTTY, 0);
        dup2(sfd, 0);
        dup2(sfd, 1);
        dup2(sfd, 2);
        if (sfd > 2) close(sfd);
        close(master);

        if (!alpine_mounts(g_alpine_root))
            bm_log("alpine: mount setup failed: %s", strerror(errno));
        if (chroot(g_alpine_root) < 0) {
            bm_log("alpine: chroot failed: %s", strerror(errno));
            _exit(127);
        }
        chdir("/");
        setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
        setenv("HOME", "/root", 1);
        setenv("TERM", "linux", 1);
        execl("/bin/sh", "-sh", (char *)NULL);
        _exit(127);
    }

    term t;
    term_init(&t, cols, rows, scale);

    int running = 1;
    int dirty = 1;
    int status = 0;
    char buf[4096];

    int vol_up = 0, vol_down = 0;
    int chord_up = 0, chord_down = 0;
    int chord_active = 0, chord_fired = 0;
    long long chord_start = 0;

    g_kb_open = 1;
    g_kb_shift = g_kb_ctrl = g_kb_alt = 0;
    touch_flush();

    while (running) {
        struct pollfd pfds[2 + MAX_KEYS];
        int np = 0;
        pfds[np].fd = master;
        pfds[np].events = POLLIN;
        pfds[np].revents = 0;
        np++;

        int touch_idx = -1;
        if (g_touch_fd >= 0) {
            touch_idx = np;
            pfds[np].fd = g_touch_fd;
            pfds[np].events = POLLIN;
            pfds[np].revents = 0;
            np++;
        }

        for (int i = 0; i < g_nkeys; i++) {
            pfds[np].fd = g_kfd_ids[i];
            pfds[np].events = POLLIN;
            pfds[np].revents = 0;
            np++;
        }

        poll(pfds, (nfds_t)np, 30);
        if (g_disp.type == 2) drm_keepalive();

        if (pfds[0].revents & POLLIN) {
            ssize_t n = read(master, buf, sizeof(buf));
            if (n > 0)
                term_feed(&t, (const unsigned char *)buf, (size_t)n);
            else if (n == 0)
                running = 0;
        }

        if (touch_idx >= 0 && (pfds[touch_idx].revents & POLLIN)) {
            int rx, ry;
            if (touch_read(&rx, &ry)) {
                int span = g_touch_xmax - g_touch_xmin + 1;
                int span_y = g_touch_ymax - g_touch_ymin + 1;
                int x = (rx - g_touch_xmin) * c->w / span;
                int y = (ry - g_touch_ymin) * c->h / span_y;
                if (g_kb_open && x >= 0 && x < c->w && y >= 0 && y < c->h) {
                    int row, col;
                    if (kb_key_at(c, x, y, &row, &col)) {
                        kb_activate(master, row, col);
                        dirty = 1;
                    }
                }
            }
        }

        struct key_event ev[32];
        int n = input_drain(ev, 32);
        for (int i = 0; i < n; i++) {
            struct key_event *e = &ev[i];

            if (e->code == KEY_POWER_) {
                if (e->value == 1) {
                    char cr = '\r';
                    pty_send(master, &cr, 1);
                }
                continue;
            }
            if (e->code != KEY_VOLUMEUP_ && e->code != KEY_VOLUMEDOWN_)
                continue;

            int *state = e->code == KEY_VOLUMEUP_ ? &vol_up : &vol_down;
            int *chord = e->code == KEY_VOLUMEUP_ ? &chord_up : &chord_down;
            const char *arrow = e->code == KEY_VOLUMEUP_ ? "\x1b[A" : "\x1b[B";

            if (e->value == 1) {
                if (*state) continue;
                *state = 1;
                if (vol_up && vol_down && !chord_active) {
                    chord_active = 1;
                    chord_fired = 0;
                    chord_up = chord_down = 1;
                    chord_start = now_ms();
                }
            } else if (e->value == 0) {
                *state = 0;
                if (chord_active) {
                    if (!chord_fired && now_ms() - chord_start < 700) {
                        g_kb_open = !g_kb_open;
                        dirty = 1;
                        bm_log("alpine: keyboard %s", g_kb_open ? "open" : "hidden");
                    }
                    chord_active = 0;
                }
                int suppress = *chord;
                *chord = 0;
                if (!vol_up && !vol_down)
                    chord_up = chord_down = 0;
                if (!suppress)
                    pty_send(master, arrow, 3);
            }
        }

        if (chord_active && !chord_fired && now_ms() - chord_start >= 700) {
            chord_fired = 1;
            bm_log("alpine: both volume keys held - back to menu");
            running = 0;
        }

        if (waitpid(pid, &status, WNOHANG) == pid) {
            bm_log("alpine: shell exited status=%d", status);
            running = 0;
        }

        if ((dirty || t.dirty) && g_disp.type) {
            render_term(c, &t, g_kb_open);
            if (g_kb_open) render_keyboard(c);
            disp_commit(c);
            dirty = 0;
            t.dirty = 0;
        }
    }

    if (waitpid(pid, &status, WNOHANG) == 0) {
        kill(-pid, SIGKILL);
        waitpid(pid, &status, 0);
    }
    close(master);
    return 1;
}

#define MENU_ANDROID 0
#define MENU_ALPINE  1
#define MENU_FILEMANAGER 2
#define MENU_TIMEOUT 4

static int menu_run(canvas *c, int timeout)
{
    int sel = 0;
    int help = 0;
    int dirty = 1;
    int last_left = -2;
    time_t deadline = timeout > 0 ? time(NULL) + timeout : 0;

    alpine_check();
    touch_flush();

    for (;;) {
        int left = deadline ? (int)(deadline - time(NULL)) : -1;
        if (deadline && left <= 0) {
            if (!input_pending())
                return MENU_TIMEOUT;
            deadline = 0;
            left = -1;
        }

        if (g_disp.type && (dirty || left != last_left)) {
            if (help)
                render_help(c);
            else
                render_menu(c, sel, left);
            disp_commit(c);
            last_left = left;
            dirty = 0;
        }

        struct pollfd pfds[1 + MAX_KEYS];
        int np = 0;
        int touch_idx = -1;
        if (g_touch_fd >= 0) {
            touch_idx = np;
            pfds[np].fd = g_touch_fd;
            pfds[np].events = POLLIN;
            pfds[np].revents = 0;
            np++;
        }
        for (int i = 0; i < g_nkeys; i++) {
            pfds[np].fd = g_kfds[i].fd;
            pfds[np].events = POLLIN;
            pfds[np].revents = 0;
            np++;
        }
        poll(pfds, (nfds_t)np, 30);
        if (g_disp.type == 2) drm_keepalive();

        if (touch_idx >= 0 && (pfds[touch_idx].revents & POLLIN)) {
            int rx, ry;
            if (touch_read(&rx, &ry)) {
                deadline = 0;
                if (help) {
                    help = 0;
                    dirty = 1;
                } else {
                    int span = g_touch_xmax - g_touch_xmin + 1;
                    int span_y = g_touch_ymax - g_touch_ymin + 1;
                    int x = (rx - g_touch_xmin) * c->w / span;
                    int y = (ry - g_touch_ymin) * c->h / span_y;
                    int hit = menu_hit(c, x, y);
                    if (hit == MENU_ANDROID) {
                        bm_log("menu: selected %s (touch)", g_items[0]);
                        return MENU_ANDROID;
                    } else if (hit == MENU_ALPINE) {
                        sel = MENU_ALPINE;
                        if (!g_alpine_ok) {
                            g_notice = "Alpine Linux is not installed";
                            buzz(g_vibepath);
                            dirty = 1;
                        } else {
                            bm_log("menu: selected %s (touch)", g_items[1]);
                            return MENU_ALPINE;
                        }
                    } else if (hit == MENU_FILEMANAGER) {
                        bm_log("menu: file manager (touch)");
                        return MENU_FILEMANAGER;
                    } else if (hit == MENU_HELP) {
                        help = 1;
                        dirty = 1;
                    }
                }
            }
        }

        struct key_event ev[32];
        int n = input_drain(ev, 32);
        for (int i = 0; i < n; i++) {
            if (ev[i].value != 1) continue;
            deadline = 0;
            if (help) {
                help = 0;
                dirty = 1;
                continue;
            }
            if (ev[i].code == KEY_VOLUMEUP_) {
                sel = (sel + N_ITEMS - 1) % N_ITEMS;
                g_notice = "";
                buzz(g_vibepath);
                dirty = 1;
            } else if (ev[i].code == KEY_VOLUMEDOWN_) {
                sel = (sel + 1) % N_ITEMS;
                g_notice = "";
                buzz(g_vibepath);
                dirty = 1;
            } else if (ev[i].code == KEY_POWER_) {
                buzz(g_vibepath);
                if (sel == 1 && !g_alpine_ok) {
                    g_notice = "Alpine Linux is not installed";
                    dirty = 1;
                    continue;
                }
                bm_log("menu: selected %s", g_items[sel]);
                if (sel == MENU_FILEMANAGER)
                    return MENU_FILEMANAGER;
                return sel == 0 ? MENU_ANDROID : MENU_ALPINE;
            }
        }
    }
}

static void render_test(canvas *c, const char *screen, int timeout)
{
    if (!strcmp(screen, "help")) {
        render_help(c);
        return;
    }
    if (!strncmp(screen, "fm", 2) || !strncmp(screen, "emu", 3)) {
        fm_state s;
        memset(&s, 0, sizeof(s));
        emu_store_load(&s.store);
        fm_sort_file();
        fm_load(&s, g_fm_root);
        s.state = FM_LIST;
        for (int i = 0; i < s.n; i++) {
            if (!s.e[i].dir && has_img_ext(s.e[i].name)) {
                snprintf(s.file, sizeof(s.file), "%s", s.e[i].name);
                break;
            }
        }
        if (!s.file[0]) snprintf(s.file, sizeof(s.file), "lineage-17.img");
        if (!strcmp(screen, "fm-help")) s.state = FM_HELP;
        else if (!strcmp(screen, "fm-general")) { s.state = FM_GENERAL; s.sel = g_fm_sort; }
        else if (!strcmp(screen, "fm-action")) { s.state = FM_ACTION; s.sel = 0; }
        else if (!strcmp(screen, "fm-confirm")) { s.state = FM_CONFIRM; s.sel = 0; }
        else if (!strcmp(screen, "fm-rename")) {
            s.state = FM_RENAME;
            snprintf(s.edit, sizeof(s.edit), "%s", s.file);
            s.edit_len = (int)strlen(s.edit);
            g_kb_buf = s.edit;
            g_kb_cap = sizeof(s.edit) - 1;
            g_kb_len = (size_t)s.edit_len;
        } else if (!strcmp(screen, "emu-save")) { s.state = FM_SAVE; s.sel = 0; }
        else if (!strcmp(screen, "emu-wipe")) { s.state = FM_WIPE; s.sel = 0; }
        else if (!strcmp(screen, "emu-settings")) {
            emu_cfg_for(&s.store, s.file, &s.cfg, &s.cfg_img);
            s.state = FM_EMU;
            s.sel = 0;
        }
        fm_render(c, &s);
        if (s.state == FM_RENAME) render_keyboard(c);
        g_kb_buf = NULL;
        fm_free(&s);
        return;
    }
    render_menu(c, 0, timeout);
}

static void on_signal(int sig)
{
    (void)sig;
    if (g_emu_pid > 0) {
        kill(-g_emu_pid, SIGTERM);
        kill(g_emu_pid, SIGTERM);
    }
    if (g_logfd >= 0) {
        const char msg[] = "signal: terminated by signal\n";
        ssize_t r = write(g_logfd, msg, sizeof(msg) - 1);
        (void)r;
    }
    _exit(EXIT_FATAL);
}

static void usage(void)
{
    fprintf(stderr,
        "bootmenu - Android Boot Menu and Alpine console (pre-zygote)\n"
        "options:\n"
        "  --timeout SEC   seconds to wait on the first menu (default %d)\n"
        "  --title TEXT    menu title\n"
        "  --alpine PATH   Alpine rootfs (default %s)\n"
        "  --log PATH      append log lines here\n"
        "  --fb PATH       framebuffer path (default /dev/graphics/fb0)\n"
        "  --vibe PATH     vibrator node (default /sys/class/timed_output/vibrator/enable)\n"
        "  --soft          soft/userspace reboot: force fbdev to become scanout\n"
        "  --test WxH FILE render one screen to a PPM file and exit (host debugging)\n"
        "  --screen NAME   test screen: menu, help, fm-*, emu-*\n",
        DEF_TIMEOUT, DEF_ALPINE);
}

int main(int argc, char **argv)
{
    int timeout = DEF_TIMEOUT;
    const char *fbpath = "/dev/graphics/fb0";
    const char *logpath = NULL;
    int have_test = 0;
    int test_w = 1080, test_h = 2340;
    char test_path[256] = "";
    char guest_fb_path[256] = "", guest_out_path[256] = "";
    int guest_fb_w = 540, guest_fb_h = 960;
    const char *screen = "menu";

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--timeout") && i + 1 < argc) timeout = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--title") && i + 1 < argc) g_title = argv[++i];
        else if (!strcmp(argv[i], "--alpine") && i + 1 < argc) g_alpine_root = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) logpath = argv[++i];
        else if (!strcmp(argv[i], "--fb") && i + 1 < argc) fbpath = argv[++i];
        else if (!strcmp(argv[i], "--fm-root") && i + 1 < argc) g_fm_root = argv[++i];
        else if (!strcmp(argv[i], "--data-dir") && i + 1 < argc) g_data_dir = argv[++i];
        else if (!strcmp(argv[i], "--mod-dir") && i + 1 < argc) g_mod_dir = argv[++i];
        else if (!strcmp(argv[i], "--vibe") && i + 1 < argc) g_vibepath = argv[++i];
        else if (!strcmp(argv[i], "--soft")) g_soft = 1;
        else if (!strcmp(argv[i], "--screen") && i + 1 < argc) screen = argv[++i];
        else if (!strcmp(argv[i], "--guest-test") && i + 3 < argc) {
            if (sscanf(argv[++i], "%dx%d", &guest_fb_w, &guest_fb_h) != 2) { usage(); return EXIT_FATAL; }
            snprintf(guest_fb_path, sizeof(guest_fb_path), "%s", argv[++i]);
            snprintf(guest_out_path, sizeof(guest_out_path), "%s", argv[++i]);
        }
        else if (!strcmp(argv[i], "--test") && i + 2 < argc) {
            have_test = 1;
            if (sscanf(argv[++i], "%dx%d", &test_w, &test_h) != 2) { usage(); return EXIT_FATAL; }
            snprintf(test_path, sizeof(test_path), "%s", argv[++i]);
        } else { usage(); return EXIT_FATAL; }
    }
    if (timeout < 5) timeout = 5;

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGPIPE, SIG_IGN);

    if (logpath) {
        g_logfd = open(logpath, O_WRONLY | O_APPEND | O_CREAT, 0644);
        if (g_logfd < 0) g_logfd = open("/dev/null", O_WRONLY);
    }

    bm_log("bootmenu: start (pid %d, uid %d)", (int)getpid(), (int)getuid());
    if (g_soft) bm_log("bootmenu: soft/userspace reboot - taking display from the stopped framework");
    read_sysinfo();

    if (guest_fb_path[0]) {
        guest_fb g;
        struct stat st;
        memset(&g, 0, sizeof(g));
        g.fd = open(guest_fb_path, O_RDONLY);
        if (g.fd < 0) { fprintf(stderr, "guest-test: %s\n", strerror(errno)); return 4; }
        if (fstat(g.fd, &st) < 0 || (size_t)st.st_size < (size_t)guest_fb_w * guest_fb_h * 4) {
            fprintf(stderr, "guest-test: short file\n");
            return 5;
        }
        g.w = guest_fb_w;
        g.h = guest_fb_h;
        g.maplen = (size_t)g.w * g.h * 4;
        g.map = mmap(NULL, g.maplen, PROT_READ, MAP_SHARED, g.fd, 0);
        if (g.map == MAP_FAILED) { fprintf(stderr, "guest-test: mmap\n"); return 6; }
        g.px = malloc(g.maplen);
        if (!g.px) return EXIT_FATAL;
        guest_fb_refresh(&g);
        g_disp.type = 3;
        g_disp.w = 1080;
        g_disp.h = 2340;
        snprintf(g_disp.test_path, sizeof(g_disp.test_path), "%s", guest_out_path);
        canvas c = { g_disp.w, g_disp.h, NULL };
        c.px = calloc((size_t)c.w * c.h, 4);
        if (!c.px) return EXIT_FATAL;
        guest_draw(&c, &g);
        disp_commit(&c);
        free(c.px);
        guest_fb_close(&g);
        return 0;
    }

    if (have_test) {
        g_disp.type = 3;
        g_disp.w = test_w;
        g_disp.h = test_h;
        snprintf(g_disp.test_path, sizeof(g_disp.test_path), "%s", test_path);
        canvas c = { g_disp.w, g_disp.h, NULL };
        c.px = calloc((size_t)c.w * c.h, 4);
        if (!c.px) { bm_log("oom"); return EXIT_FATAL; }
        render_test(&c, screen, timeout);
        disp_commit(&c);
        free(c.px);
        bm_log("bootmenu: test mode done");
        return 0;
    }

    int have_disp = 0;
    /* DRM first: on a soft reboot fbdev can still point at a buffer the
     * stopped framework used. A modeset puts our own buffer on the CRTC. */
    for (int card = 0; card < 4 && !have_disp; card++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/dri/card%d", card);
        if (drm_open(path)) have_disp = 1;
    }
    if (!have_disp) {
        if (fb_open(fbpath)) {
            have_disp = 1;
        } else if (strcmp(fbpath, "/dev/fb0") != 0 && fb_open("/dev/fb0")) {
            have_disp = 1;
        }
        if (have_disp && g_soft) fb_takeover();
    }
    bm_log("display: %s", have_disp ? (g_disp.type == 1 ? "fbdev" : "drm") : "UNAVAILABLE");

    canvas c = { g_disp.w, g_disp.h, NULL };
    if (have_disp) {
        c.px = calloc((size_t)c.w * c.h, 4);
        if (!c.px) { bm_log("oom"); return EXIT_FATAL; }
    }

    if (!input_scan()) {
        bm_log("bootmenu: no key input device, failing open after notice");
        if (have_disp) {
            g_notice = "No volume or power key device found";
            render_menu(&c, 0, 10);
            disp_commit(&c);
        }
        sleep(10);
        free(c.px);
        return EXIT_FAILOPEN;
    }

    touch_open();

    if (!have_disp)
        bm_log("display: menu will run blind (waiting for keys anyway)");

    int first = 1;
    for (;;) {
        int r = menu_run(&c, first ? timeout : 0);
        first = 0;
        if (r == MENU_TIMEOUT) {
            bm_log("bootmenu: timeout after %ds - continuing boot", timeout);
            emu_stop();
            free(c.px);
            return EXIT_TIMEOUT;
        }
        if (r == MENU_ANDROID) {
            bm_log("bootmenu: Android selected - continuing boot");
            emu_stop();
            free(c.px);
            return EXIT_POWER;
        }
        g_notice = "";
        if (r == MENU_FILEMANAGER)
            file_manager(&c);
        else
            alpine_console(&c);
    }
}
