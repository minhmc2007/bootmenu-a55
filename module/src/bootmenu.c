/*
 * Menu display and KEY_POWER wait for post-fs-data, before zygote exists.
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
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "font.h"

#define DEF_TITLE    "OneUI 9 Boot Menu"
#define DEF_STATUS   "Success"
#define DEF_MESSAGE  "Press POWER button to continue booting process"
#define DEF_TIMEOUT  300

#define EV_KEY_       0x01
#define KEY_POWER_    116
#define KEY_MAX_BITS  96              /* (KEY_MAX+7)/8 = 96 */

#define COL_BG      0x050708
#define COL_PANEL   0x0c1116
#define COL_GREEN   0x39dc78
#define COL_GREEN_D 0x1f5c3a
#define COL_WHITE   0xf0f0f0
#define COL_DIM     0x8a929c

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
#define BM_EVIOCGBIT(len) _IOC(_IOC_READ, 'E', 0x20 + EV_KEY_, (len))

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

static void cnv_fill(canvas *c, uint32_t rgb)
{
    size_t n = (size_t)c->w * c->h;
    for (size_t i = 0; i < n; i++) c->px[i] = rgb;
}

static void cnv_blend(canvas *c, int x, int y, uint32_t rgb, int cov)
{
    if (x < 0 || y < 0 || x >= c->w || y >= c->h || cov <= 0) return;
    if (cov > 255) cov = 255;
    uint32_t dst = c->px[y * (size_t)c->w + x];
    int dr = (dst >> 16) & 0xff, dg = (dst >> 8) & 0xff, db = dst & 0xff;
    int sr = (rgb >> 16) & 0xff, sg = (rgb >> 8) & 0xff, sb = rgb & 0xff;
    int a = cov, ia = 255 - cov;
    uint32_t r = (uint32_t)((dr * ia + sr * a) / 255);
    uint32_t g = (uint32_t)((dg * ia + sg * a) / 255);
    uint32_t b = (uint32_t)((db * ia + sb * a) / 255);
    c->px[y * (size_t)c->w + x] = (r << 16) | (g << 8) | b;
}

static void cnv_rect(canvas *c, int x, int y, int w, int h, uint32_t rgb)
{
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            if (i >= 0 && j >= 0 && i < c->w && j < c->h)
                c->px[j * (size_t)c->w + i] = rgb;
}

static double seg_dist(double x, double y, double ax, double ay, double bx, double by)
{
    double dx = bx - ax, dy = by - ay;
    double t = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy);
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    double px_ = ax + t * dx, py_ = ay + t * dy;
    double ex = x - px_, ey = y - py_;
    return sqrt(ex * ex + ey * ey);
}

static void cnv_line(canvas *c, double ax, double ay, double bx, double by,
                     double halfw, uint32_t rgb)
{
    int pad = (int)halfw + 3;
    int x0 = (int)(ax < bx ? ax : bx) - pad, x1 = (int)(ax > bx ? ax : bx) + pad;
    int y0 = (int)(ay < by ? ay : by) - pad, y1 = (int)(ay > by ? ay : by) + pad;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            double d = seg_dist(x + 0.5, y + 0.5, ax, ay, bx, by);
            double cov = halfw - d + 0.5;
            if (cov > 0) cnv_blend(c, x, y, rgb, (int)(cov * 255.0 + 0.5));
        }
}

static void cnv_ring(canvas *c, int cx, int cy, double r, double halfw, uint32_t rgb)
{
    for (int y = (int)(cy - r - halfw - 2); y <= (int)(cy + r + halfw + 2); y++)
        for (int x = (int)(cx - r - halfw - 2); x <= (int)(cx + r + halfw + 2); x++) {
            double d = seg_dist(x + 0.5, y + 0.5, cx, cy, cx + 0.001, cy);
            double cov = halfw - fabs(d - r) + 0.5;
            if (cov > 0) cnv_blend(c, x, y, rgb, (int)(cov * 255.0 + 0.5));
        }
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

static void cnv_text(canvas *c, int x, int y, int scale, uint32_t rgb, const char *s)
{
    int cx = x;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned ch = *p;
        if (ch < BM_FONT_FIRST || ch >= BM_FONT_FIRST + BM_FONT_N) continue;
        const unsigned char *g = bm_font[ch - BM_FONT_FIRST];
        int gw = g[0];
        for (int gy = 0; gy < BM_FONT_H; gy++) {
            const unsigned char *row = g + 2 + gy * BM_FONT_ROW_BYTES;
            for (int gx = 0; gx < gw && gx < 24; gx++) {
                if (row[gx >> 3] & (0x80 >> (gx & 7)))
                    cnv_rect(c, cx + gx * scale, y + gy * scale, scale, scale, rgb);
            }
        }
        cx += g[1] * scale;
    }
}

static void cnv_text_center(canvas *c, int y, int scale, uint32_t rgb, const char *s)
{
    cnv_text(c, (c->w - text_w(scale, s)) / 2, y, scale, rgb, s);
}

static const char *g_title = DEF_TITLE;
static const char *g_status = DEF_STATUS;
static const char *g_message = DEF_MESSAGE;
static const char *g_info = "";
static int g_accepted = 0;
static int g_soft = 0;

static int pick_scale(int w, int h)
{
    int s = 1;
    while ((long)BM_FONT_H * s * 8 < h / 6 && (long)14 * s * 30 < w / 2) s++;
    if (s > 8) s = 8;
    return s;
}

static void wrap(const char *msg, int maxw, int scale, char out[][128], int maxlines, int *nlines)
{
    *nlines = 0;
    const char *p = msg;
    while (*p && *nlines < maxlines) {
        char line[128];
        line[0] = 0;
        while (*p) {
            while (*p == ' ') p++;
            if (!*p) break;
            size_t wlen = 0;
            while (p[wlen] && p[wlen] != ' ') wlen++;
            char word[96];
            if (wlen > sizeof(word) - 1) wlen = sizeof(word) - 1;
            memcpy(word, p, wlen);
            word[wlen] = 0;
            int wl = text_w(scale, word);
            int cur = line[0] ? text_w(scale, line) + text_w(scale, " ") : 0;
            if (line[0] && cur + wl > maxw) break;
            if (line[0]) strcat(line, " ");
            strncat(line, word, sizeof(line) - strlen(line) - 1);
            p += wlen;
        }
        if (!line[0]) break;
        strncpy(out[*nlines], line, 127);
        out[*nlines][127] = 0;
        (*nlines)++;
    }
}

static void render_frame(canvas *c, int seconds_left)
{
    int W = c->w, H = c->h;
    int s = pick_scale(W, H);
    int glyph_h = BM_FONT_H * s;

    cnv_fill(c, COL_BG);

    cnv_rect(c, 0, 0, W, 3, COL_PANEL);
    cnv_rect(c, 0, H - 3, W, 3, COL_PANEL);

    cnv_text_center(c, H / 14, s, COL_DIM, g_title);
    if (g_info[0])
        cnv_text_center(c, H / 14 + glyph_h + s * 4, s > 2 ? s - 1 : s, COL_DIM, g_info);

    int cy = (int)(H * 0.34);
    int r = (int)(glyph_h * 2.6);
    if (r < 48) r = 48;
    if (r > W / 4) r = W / 4;
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = (W / 2) - r; x <= (W / 2) + r; x++) {
            double d = seg_dist(x + 0.5, y + 0.5, W / 2, cy, W / 2 + 0.001, cy);
            if (d < r * 0.92) cnv_blend(c, x, y, COL_GREEN_D, 235);
        }
    cnv_ring(c, W / 2, cy, r * 0.92, 3.0 * s, COL_GREEN);
    double t = r * 0.10;
    cnv_line(c, W / 2 - r * 0.42, cy + r * 0.02, W / 2 - r * 0.10, cy + r * 0.34, t, COL_GREEN);
    cnv_line(c, W / 2 - r * 0.10, cy + r * 0.34, W / 2 + r * 0.48, cy - r * 0.30, t, COL_GREEN);

    int st_s = s * 2;
    cnv_text_center(c, cy + r + glyph_h, st_s, COL_GREEN, g_status);

    int sy = cy + r + glyph_h + st_s * BM_FONT_H + glyph_h / 2;
    cnv_rect(c, W / 2 - W * 28 / 100, sy, W * 56 / 100, 2 * s, 0x30363d);

    char lines[6][128];
    int nlines = 0;
    wrap(g_message, (int)(W * 0.86), s, lines, 6, &nlines);
    int my = sy + glyph_h;
    for (int i = 0; i < nlines; i++)
        cnv_text_center(c, my + i * (glyph_h + glyph_h / 2), s, COL_WHITE, lines[i]);

    char buf[128];
    int ky = my + nlines * (glyph_h + glyph_h / 2) + glyph_h / 2;
    if (g_accepted)
        cnv_text_center(c, ky, s, COL_GREEN, "Power key received - continuing boot...");
    else {
        snprintf(buf, sizeof(buf), "auto-continue in %d s", seconds_left);
        cnv_text_center(c, ky, s, COL_DIM, buf);
    }

    cnv_text_center(c, H - (int)(glyph_h * 2.6), s > 2 ? s - 1 : s, COL_DIM,
                    "KernelSU module  |  log: /sdcard/boot.log");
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
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        unsigned char keybits[KEY_MAX_BITS];
        memset(keybits, 0, sizeof(keybits));
        if (ioctl(fd, BM_EVIOCGBIT(sizeof(keybits)), keybits) < 0) {
            close(fd);
            continue;
        }
        int byte = KEY_POWER_ / 8, bit = KEY_POWER_ % 8;
        if (!(keybits[byte] & (1u << bit))) { close(fd); continue; }
        char name[64] = "?";
        if (ioctl(fd, _IOC(_IOC_READ, 'E', 0x06, sizeof(name) - 1), name) < 0)
            name[0] = '?', name[1] = 0;
        bm_log("input: %s (%s) has KEY_POWER - watching", path, name);
        g_kfds[g_nkeys].fd = fd;
        g_kfds[g_nkeys].events = POLLIN;
        g_kfd_ids[g_nkeys] = fd;
        snprintf(g_kdev_names[g_nkeys], sizeof(g_kdev_names[0]), "%s", name);
        g_nkeys++;
    }
    closedir(d);
    bm_log("input: %d KEY_POWER device(s)", g_nkeys);
    return g_nkeys;
}

static int input_drain(void)
{
    static struct bm_input_event evs[64];
    int pressed = 0;
    for (int i = 0; i < g_nkeys; i++) {
        if (!(g_kfds[i].revents & POLLIN)) continue;
        for (;;) {
            ssize_t r = read(g_kfd_ids[i], evs, sizeof(evs));
            if (r <= 0) break;
            size_t n = (size_t)r / sizeof(struct bm_input_event);
            for (size_t k = 0; k < n; k++) {
                if (evs[k].type != EV_KEY_ || evs[k].code != KEY_POWER_) continue;
                bm_log("input: KEY_POWER value=%d (%s)", evs[k].value, g_kdev_names[i]);
                if (evs[k].value == 1) pressed = 1;
            }
        }
    }
    return pressed;
}

static void buzz(const char *path)
{
    if (!path || !path[0]) return;
    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        bm_log("vibe: %s not available (%s)", path, strerror(errno));
        return;
    }
    ssize_t r = write(fd, "150\n", 4);
    (void)r;
    close(fd);
    bm_log("vibe: haptic ack sent (%s)", path);
}

static void on_signal(int sig)
{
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
        "bootmenu - OneUI 9 Boot Menu (pre-zygote)\n"
        "options:\n"
        "  --timeout SEC   seconds to wait for the power key (default %d)\n"
        "  --title TEXT    menu title\n"
        "  --status TEXT   big status line (default \"%s\")\n"
        "  --message TEXT  instruction line (default \"%s\")\n"
        "  --info TEXT     dim info line (device/OS)\n"
        "  --log PATH      append log lines here\n"
        "  --fb PATH       framebuffer path (default /dev/graphics/fb0)\n"
        "  --vibe PATH     vibrator node (default /sys/class/timed_output/vibrator/enable)\n"
        "  --soft          soft/userspace reboot: force fbdev to become scanout\n"
        "  --test WxH FILE render one frame to a PPM file and exit (host debugging)\n",
        DEF_TIMEOUT, DEF_STATUS, DEF_MESSAGE);
}

int main(int argc, char **argv)
{
    int timeout = DEF_TIMEOUT;
    const char *fbpath = "/dev/graphics/fb0";
    const char *vibepath = "/sys/class/timed_output/vibrator/enable";
    const char *logpath = NULL;
    int have_test = 0;
    int test_w = 1080, test_h = 2340;
    char test_path[256] = "";

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--timeout") && i + 1 < argc) timeout = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--title") && i + 1 < argc) g_title = argv[++i];
        else if (!strcmp(argv[i], "--status") && i + 1 < argc) g_status = argv[++i];
        else if (!strcmp(argv[i], "--message") && i + 1 < argc) g_message = argv[++i];
        else if (!strcmp(argv[i], "--info") && i + 1 < argc) g_info = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) logpath = argv[++i];
        else if (!strcmp(argv[i], "--fb") && i + 1 < argc) fbpath = argv[++i];
        else if (!strcmp(argv[i], "--vibe") && i + 1 < argc) vibepath = argv[++i];
        else if (!strcmp(argv[i], "--soft")) g_soft = 1;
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

    if (have_test) {
        g_disp.type = 3;
        g_disp.w = test_w;
        g_disp.h = test_h;
        snprintf(g_disp.test_path, sizeof(g_disp.test_path), "%s", test_path);
        canvas c = { g_disp.w, g_disp.h, NULL };
        c.px = calloc((size_t)c.w * c.h, 4);
        if (!c.px) { bm_log("oom"); return EXIT_FATAL; }
        render_frame(&c, timeout);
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

    if (!input_scan()) {
        bm_log("bootmenu: no KEY_POWER input device, failing open after notice");
        if (have_disp) {
            canvas c = { g_disp.w, g_disp.h, NULL };
            c.px = calloc((size_t)c.w * c.h, 4);
            if (c.px) {
                g_message = "No POWER key device found - continuing in 10 s";
                render_frame(&c, 10);
                disp_commit(&c);
                free(c.px);
            }
        }
        sleep(10);
        return EXIT_FAILOPEN;
    }

    canvas c = { g_disp.w, g_disp.h, NULL };
    if (have_disp) {
        c.px = calloc((size_t)c.w * c.h, 4);
        if (!c.px) { bm_log("oom"); return EXIT_FATAL; }
    }

    if (!have_disp)
        bm_log("display: menu will run blind (waiting for power key anyway)");

    time_t deadline = time(NULL) + timeout;
    int last_left = -1;

    for (;;) {
        int left = (int)(deadline - time(NULL));
        if (left <= 0) {
            bm_log("bootmenu: timeout after %ds - continuing boot", timeout);
            break;
        }
        if (have_disp && (left != last_left || last_left < 0)) {
            last_left = left;
            render_frame(&c, left);
            disp_commit(&c);
        }
        int r = poll(g_kfds, (nfds_t)g_nkeys, 30);
        if (g_disp.type == 2)
            drm_keepalive();
        if (r > 0 && input_drain()) {
            g_accepted = 1;
            buzz(vibepath);
            bm_log("bootmenu: POWER pressed - continuing boot");
            if (have_disp) {
                render_frame(&c, 0);
                disp_commit(&c);
            }
            struct timespec ts = { 0, 600000000 };
            nanosleep(&ts, NULL);
            return EXIT_POWER;
        }
        if (r < 0 && errno != EINTR) {
            bm_log("poll error: %s", strerror(errno));
            break;
        }
    }

    free(c.px);
    bm_log("bootmenu: exit (timeout path)");
    return EXIT_TIMEOUT;
}
