/*
 * Native guest engine for bootmenu: runs the bundled libaemu64_<api>.so against
 * an image root mounted by bootmenu itself. No Android framework, no app, no qemu.
 */
#define _GNU_SOURCE
#include "propc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <linux/loop.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/uio.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_SVC 32
#define MAX_CONN 8

#define MAX_ARGV 16
#define MAX_SOCK 10

typedef struct {
    char name[64];
    char *argv[MAX_ARGV];
    int argc;
    int uid, gid, delay;
    struct { char name[40]; char mode[24]; } sock[MAX_SOCK];
    int nsock;
    pid_t pid;
} service;

static char g_root[PATH_MAX];
static char g_work[PATH_MAX];
static char g_module[PATH_MAX];
static char g_engine[PATH_MAX];
static char g_image_dir[PATH_MAX];
#define MAX_EXPORT 48
static char g_bootclasspath[8192];
static char g_exp_k[MAX_EXPORT][64], g_exp_v[MAX_EXPORT][1024];
static int g_nexp;
static int g_w = 540, g_h = 960, g_api = 28;
static int g_system_image;
static int g_lower_mounted, g_system_mounted, g_vendor_mounted, g_root_mounted;
static int g_upperfs_mounted, g_data_bound;
static int g_lock_fd = -1;
static int g_w_set, g_h_set, g_api_set;
static int g_fb = -1;
static size_t g_fb_page;
static prop_area *g_props;
static int g_prop_listen = -1, g_input_listen = -1, g_host_listen = -1, g_log_fd = -1;
static pid_t g_prop_pid = -1;
static long long g_started_ms;
static int g_guest_fd[MAX_CONN], g_nguest;
static int g_host_fd = -1;
static service g_svc[MAX_SVC];
static int g_nsvc;
static pid_t g_daemon[3];
static volatile sig_atomic_t g_quit;

static void write_status(const char *state);
static long long now_ms(void);
static int safe_work_path(const char *p);
static void release_stale(void);
static int lock_instance(void);

static void logmsg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "aemu: ");
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

static int mkdir_p(const char *p)
{
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", p);
    for (char *s = tmp + 1; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        mkdir(tmp, 0755);
        *s = '/';
    }
    return mkdir(tmp, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

static char *read_text(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return NULL; }
    char *s = malloc((size_t)n + 1);
    if (!s) { fclose(f); return NULL; }
    s[fread(s, 1, (size_t)n, f)] = 0;
    fclose(f);
    return s;
}

static void load_props_file(const char *path)
{
    char *s = read_text(path);
    if (!s) return;
    char *line = s, *nl;
    while (line && *line) {
        nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p && *p != '#' && *p != '[') {
            char *eq = strchr(p, '=');
            if (eq) {
                *eq = 0;
                char *v = eq + 1;
                while (*v == ' ' || *v == '\t') v++;
                char *e = v + strlen(v);
                while (e > v && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
                if (*p) pa_put(g_props, p, v);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(s);
}

static void prepare_props(const char *base)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/props", g_work);
    unlink(path);
    if (base && *base) {
        FILE *in = fopen(base, "rb");
        FILE *out = fopen(path, "wb");
        if (in && out) {
            char buf[65536];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
        }
        if (in) fclose(in);
        if (out) fclose(out);
    }
    /* bionic refuses to map an area writable by group or other, and the
     * boot environment runs with umask 0, which makes fopen create 0666. */
    chmod(path, 0644);
    g_props = pa_open(path);
    if (!g_props) g_props = pa_create(path, 131072);
    if (!g_props) { logmsg("property area failed at %s", path); return; }

    char p[PATH_MAX];
    const char *files[] = {
        "system/build.prop", "vendor/build.prop", "product/build.prop",
        "system/etc/prop.default", "vendor/default.prop", "odm/etc/build.prop",
    };
    for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", g_root, files[i]);
        load_props_file(p);
    }
    char res[16];
    snprintf(res, sizeof(res), "%d", g_w > g_h ? g_w : g_h);
    pa_put(g_props, "ro.property_service.version", "2");
    pa_put(g_props, "ro.kernel.qemu", "1");
    pa_put(g_props, "qemu.gles", "2");
    pa_put(g_props, "ro.kernel.qemu.gles", "2");
    pa_put(g_props, "ro.hardware.egl", "swiftshader");
    pa_put(g_props, "ro.aemu.host", "native");
    pa_put(g_props, "ro.zygote", "zygote64");
    pa_put(g_props, "ro.product.cpu.abilist", "arm64-v8a");
    pa_put(g_props, "ro.product.cpu.abilist64", "arm64-v8a");
    pa_put(g_props, "ro.product.cpu.abilist32", "");
    pa_put(g_props, "ro.sf.lcd_density", "240");
    pa_put(g_props, "qemu.sf.lcd_density", "240");
    pa_put(g_props, "debug.hwui.renderer", "skia");
    pa_put(g_props, "persist.sys.binary_xml", "true");
    if (!pa_get(g_props, "ro.build.version.sdk", res, sizeof(res)) || atoi(res) == 0) {
        char b[16];
        snprintf(b, sizeof(b), "%d", g_api);
        pa_put(g_props, "ro.build.version.sdk", b);
    }
}

static int read_api_from_root(void)
{
    char p[PATH_MAX], *s, *line, *nl;
    snprintf(p, sizeof(p), "%s/system/build.prop", g_root);
    s = read_text(p);
    if (!s) return 0;
    int api = 0;
    line = s;
    while (line && *line) {
        nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (!strncmp(line, "ro.build.version.sdk=", 21)) api = atoi(line + 21);
        line = nl ? nl + 1 : NULL;
    }
    free(s);
    return api;
}

static int setup_fb(void)
{
    char p[PATH_MAX], geom[64];
    snprintf(p, sizeof(p), "%s/dev/graphics", g_root);
    mkdir_p(p);
    snprintf(p, sizeof(p), "%s/dev/graphics/fb0", g_root);
    g_fb_page = (size_t)g_w * (size_t)g_h * 4;
    g_fb = open(p, O_RDWR | O_CREAT, 0600);
    if (g_fb < 0) { logmsg("fb0: %s", strerror(errno)); return 0; }
    if (ftruncate(g_fb, (off_t)(g_fb_page * 2)) < 0) { logmsg("fb0 truncate: %s", strerror(errno)); return 0; }
    snprintf(geom, sizeof(geom), "%d %d\n", g_w, g_h);
    snprintf(p, sizeof(p), "%s/dhd.fbgeom", g_root);
    int f = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f >= 0) { ssize_t r = write(f, geom, strlen(geom)); (void)r; close(f); }
    return 1;
}

static int fs_at(int fd, off_t off)
{
    unsigned char b[2048];
    if (pread(fd, b, sizeof(b), off) != (ssize_t)sizeof(b)) return 0;
    if (b[1080] == 0x53 && b[1081] == 0xef) return 1;
    uint32_t m;
    memcpy(&m, b + 1024, 4);
    return m == 0xE2E1F5E0;
}

static int find_partition_offset(const char *img)
{
    unsigned char b[4096];
    int fd = open(img, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = pread(fd, b, sizeof(b), 0);
    if (n < 2048) { close(fd); return -1; }
    if (fs_at(fd, 0)) { close(fd); return 0; }

    int hit = -1;
    if (!memcmp(b + 512, "EFI PART", 8) && n >= 2048) {
        uint64_t ent_lba, first;
        uint32_t count;
        memcpy(&ent_lba, b + 512 + 72, 8);
        memcpy(&count, b + 512 + 80, 4);
        if (count > 128) count = 128;
        for (uint32_t i = 0; i < count && hit < 0; i++) {
            unsigned char e[128];
            if (pread(fd, e, sizeof(e), (off_t)(ent_lba * 512 + (uint64_t)i * 128)) != (ssize_t)sizeof(e)) break;
            int zero = 1;
            for (int k = 0; k < 16; k++) if (e[k]) { zero = 0; break; }
            if (zero) continue;
            memcpy(&first, e + 32, 8);
            if (fs_at(fd, (off_t)(first * 512))) hit = (int)(first * 512);
        }
    }
    if (hit < 0 && b[510] == 0x55 && b[511] == 0xaa) {
        for (int i = 0; i < 4 && hit < 0; i++) {
            unsigned char *e = b + 446 + i * 16;
            if (!e[4]) continue;
            uint32_t lba;
            memcpy(&lba, e + 8, 4);
            if (lba && fs_at(fd, (off_t)lba * 512)) hit = (int)((off_t)lba * 512);
        }
    }
    close(fd);
    return hit;
}
static int loop_mount(const char *img, int offset, const char *target)
{
    int ctl = open("/dev/loop-control", O_RDWR);
    if (ctl < 0) { logmsg("loop-control: %s", strerror(errno)); return -1; }
    int num = ioctl(ctl, LOOP_CTL_GET_FREE);
    close(ctl);
    if (num < 0) { logmsg("loop get free: %s", strerror(errno)); return -1; }
    char dev[64];
    snprintf(dev, sizeof(dev), "/dev/block/loop%d", num);
    int lfd = open(dev, O_RDWR);
    if (lfd < 0) {
        snprintf(dev, sizeof(dev), "/dev/loop%d", num);
        lfd = open(dev, O_RDWR);
        if (lfd < 0 && mknod(dev, S_IFBLK | 0600, makedev(7, num)) == 0)
            lfd = open(dev, O_RDWR);
    }
    int ifd = open(img, O_RDONLY);
    if (lfd < 0 || ifd < 0) { logmsg("loop open %s/%s: %s", dev, img, strerror(errno)); if (lfd >= 0) close(lfd); if (ifd >= 0) close(ifd); return -1; }
    if (ioctl(lfd, LOOP_SET_FD, ifd) < 0) { logmsg("LOOP_SET_FD: %s", strerror(errno)); close(lfd); close(ifd); return -1; }
    struct loop_info64 li;
    memset(&li, 0, sizeof(li));
    li.lo_offset = (uint64_t)offset;
    li.lo_flags = LO_FLAGS_AUTOCLEAR | LO_FLAGS_READ_ONLY;
    if (ioctl(lfd, LOOP_SET_STATUS64, &li) < 0) {
        li.lo_flags = LO_FLAGS_AUTOCLEAR;
        ioctl(lfd, LOOP_SET_STATUS64, &li);
    }
    close(ifd);
    int rc = mount(dev, target, "ext4", MS_RDONLY, NULL);
    if (rc < 0) rc = mount(dev, target, "erofs", MS_RDONLY, NULL);
    if (rc < 0) logmsg("mount %s: %s", dev, strerror(errno));
    else g_lower_mounted = 1;
    close(lfd);
    return rc;
}

static int copy_tree(const char *src, const char *dst)
{
    DIR *d = opendir(src);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sp[PATH_MAX], dp[PATH_MAX];
        snprintf(sp, sizeof(sp), "%s/%s", src, e->d_name);
        snprintf(dp, sizeof(dp), "%s/%s", dst, e->d_name);
        struct stat st;
        if (lstat(sp, &st) < 0) continue;
        if (S_ISDIR(st.st_mode)) {
            mkdir_p(dp);
            copy_tree(sp, dp);
        } else if (S_ISREG(st.st_mode)) {
            int in = open(sp, O_RDONLY);
            if (in < 0) continue;
            mode_t mode = (st.st_mode & 0111) || strstr(dp, "/bin/") ? 0755 : 0644;
            int out = open(dp, O_WRONLY | O_CREAT | O_TRUNC, mode);
            if (out >= 0) {
                char buf[65536];
                ssize_t n;
                while ((n = read(in, buf, sizeof(buf))) > 0) {
                    char *w = buf;
                    while (n > 0) {
                        ssize_t k = write(out, w, (size_t)n);
                        if (k <= 0) break;
                        w += k;
                        n -= k;
                    }
                    if (n > 0) break;
                }
                fchmod(out, mode);
                close(out);
            }
            close(in);
        }
    }
    closedir(d);
    return 0;
}

/* A system-as-root image often ships an empty vendor. Only then do we add
 * the engine's graphics HALs; a real vendor keeps its own. */
static int vendor_has_graphics(void)
{
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/vendor/bin/hw", g_root);
    DIR *d = opendir(p);
    if (!d) return 0;
    int hit = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strncmp(de->d_name, "android.hardware.graphics", 25)) { hit = 1; break; }
    }
    closedir(d);
    return hit;
}

static void install_hal_assets(void)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", g_engine);
    char *slash = strrchr(dir, '/');
    if (!slash) return;
    *slash = 0;
    const char *tag = strrchr(dir, '/');
    tag = tag ? tag + 1 : dir;
    int num = *tag != 0;
    for (const char *c = tag; *c; c++) if (*c < '0' || *c > '9') { num = 0; break; }
    if (!num) return;
    snprintf(slash, (size_t)(sizeof(dir) - (size_t)(slash - dir)), "/hal");
    struct stat st;
    if (stat(dir, &st) < 0 || !S_ISDIR(st.st_mode)) return;
    logmsg("graphics HALs: %s", dir);
    copy_tree(dir, g_root);
}

/* 64-bit programs draw with SwiftShader, the same build for every release. */
static void install_gl_assets(void)
{
    char dir[PATH_MAX], check[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", g_engine);
    char *slash = strrchr(dir, '/');
    if (!slash) return;
    *slash = 0;
    slash = strrchr(dir, '/');
    if (!slash) return;
    *slash = 0;
    snprintf(slash, (size_t)(sizeof(dir) - (size_t)(slash - dir)), "/gl");
    struct stat st;
    if (stat(dir, &st) < 0 || !S_ISDIR(st.st_mode)) return;
    snprintf(check, sizeof(check), "%s/vendor/lib64/egl/libEGL_swiftshader.so", g_root);
    if (access(check, F_OK) == 0) return;
    logmsg("SwiftShader: %s", dir);
    copy_tree(dir, g_root);
}

static int prepare_root(const char *img)
{
    char meta[PATH_MAX], root[PATH_MAX];
    snprintf(meta, sizeof(meta), "%s/image.json", img);
    snprintf(root, sizeof(root), "%s/root", img);
    struct stat st;
    if (stat(meta, &st) == 0 && stat(root, &st) == 0 && S_ISDIR(st.st_mode)) {
        snprintf(g_root, sizeof(g_root), "%s", root);
        if (!g_work[0]) snprintf(g_work, sizeof(g_work), "%s/run", img);
        mkdir_p(g_work);
        if (lock_instance() < 0) return -1;
        return 0;
    }
    if (stat(img, &st) < 0 || !S_ISREG(st.st_mode)) {
        logmsg("image not found: %s", img);
        return -1;
    }
    if (!g_work[0]) snprintf(g_work, sizeof(g_work), "/data/local/bootmenu/aemu");
    if (!safe_work_path(g_work)) {
        logmsg("unsafe work dir: %s", g_work);
        return -1;
    }
    mkdir_p(g_work);
    if (lock_instance() < 0) return -1;
    release_stale();
    snprintf(g_root, sizeof(g_root), "%s/root", g_work);
    /* /data is f2fs with the casefold feature: every dentry carries
     * DCACHE_OP_HASH, and overlayfs rejects such a filesystem as a layer.
     * The writable layer therefore lives on tmpfs. Guest /data is bind
     * mounted from /data so app data still survives a reboot. */
    char upperfs[PATH_MAX], lower[PATH_MAX], upper[PATH_MAX], wdir[PATH_MAX];
    snprintf(lower, sizeof(lower), "%s/lower", g_work);
    snprintf(upperfs, sizeof(upperfs), "%s/upperfs", g_work);
    mkdir_p(lower); mkdir_p(upperfs); mkdir_p(g_root);
    if (mount("tmpfs", upperfs, "tmpfs", 0, "mode=0755,size=4g") < 0) {
        logmsg("tmpfs upper: %s", strerror(errno));
        return -1;
    }
    g_upperfs_mounted = 1;
    snprintf(upper, sizeof(upper), "%s/upper", upperfs);
    snprintf(wdir, sizeof(wdir), "%s/work", upperfs);
    mkdir_p(upper); mkdir_p(wdir);
    int off = find_partition_offset(img);
    if (off < 0) { logmsg("no ext4 filesystem found in %s", img); return -1; }
    if (loop_mount(img, off, lower) < 0) return -1;
    char opts[PATH_MAX * 3];
    snprintf(opts, sizeof(opts), "lowerdir=%s,upperdir=%s,workdir=%s", lower, upper, wdir);
    char sp[PATH_MAX];
    snprintf(sp, sizeof(sp), "%s/system/build.prop", lower);
    struct stat ss;
    int system_only = stat(sp, &ss) != 0;
    if (system_only) {
        char sysdir[PATH_MAX];
        snprintf(sysdir, sizeof(sysdir), "%s/system", g_root);
        mkdir_p(sysdir);
        if (mount("overlay", sysdir, "overlay", 0, opts) < 0) {
            logmsg("overlay mount on system: %s", strerror(errno));
            return -1;
        }
        g_system_mounted = 1;
        char vdir[PATH_MAX], vup[PATH_MAX], vwk[PATH_MAX], vopts[PATH_MAX * 3];
        snprintf(vdir, sizeof(vdir), "%s/vendor", g_root);
        mkdir_p(vdir);
        struct stat vs;
        if (stat("/vendor", &vs) == 0 && S_ISDIR(vs.st_mode)) {
            snprintf(vup, sizeof(vup), "%s/vendorup", upperfs);
            snprintf(vwk, sizeof(vwk), "%s/vendorwk", upperfs);
            mkdir_p(vup);
            mkdir_p(vwk);
            snprintf(vopts, sizeof(vopts), "lowerdir=/vendor,upperdir=%s,workdir=%s", vup, vwk);
            if (mount("overlay", vdir, "overlay", 0, vopts) < 0)
                logmsg("vendor overlay: %s", strerror(errno));
            else
                g_vendor_mounted = 1;
        }
        const char *ext[] = { "odm", "product", "system_ext" };
        for (unsigned i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) {
            char host[64], guest[PATH_MAX];
            snprintf(host, sizeof(host), "/%s", ext[i]);
            snprintf(guest, sizeof(guest), "%s/%s", g_root, ext[i]);
            struct stat es;
            if (stat(host, &es) == 0 && S_ISDIR(es.st_mode) && lstat(guest, &ss) != 0)
                symlink(host, guest);
        }
        g_system_image = 1;
    } else if (mount("overlay", g_root, "overlay", 0, opts) < 0) {
        logmsg("overlay mount: %s", strerror(errno));
        return -1;
    } else {
        g_root_mounted = 1;
        char pd[PATH_MAX], gd[PATH_MAX];
        snprintf(pd, sizeof(pd), "%s/data", g_work);
        snprintf(gd, sizeof(gd), "%s/data", g_root);
        mkdir_p(pd);
        mkdir_p(gd);
        if (mount(pd, gd, NULL, MS_BIND, NULL) < 0)
            logmsg("bind guest data: %s", strerror(errno));
        else
            g_data_bound = 1;
    }
    const char *dirs[] = { "data", "data/local/tmp", "cache", "dev", "dev/socket",
                           "dev/graphics", "dev/log", "proc", "sys", "mnt", "storage",
                           "acct", "config", "data/property", "data/misc" };
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/%s", g_root, dirs[i]);
        mkdir_p(p);
    }
    const char *sub[] = { "data/dalvik-cache/arm64", "data/dalvik-cache/arm",
                          "data/misc/keystore", "data/system" };
    for (unsigned i = 0; i < sizeof(sub) / sizeof(sub[0]); i++) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/%s", g_root, sub[i]);
        mkdir_p(p);
    }
    const char *logs[] = { "main", "system", "radio", "events", "crash" };
    for (unsigned i = 0; i < sizeof(logs) / sizeof(logs[0]); i++) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/dev/log/%s", g_root, logs[i]);
        int fd = open(p, O_WRONLY | O_CREAT, 0644);
        if (fd >= 0) close(fd);
    }
    char bp[PATH_MAX];
    snprintf(bp, sizeof(bp), "%s/dev/binder", g_root);
    struct stat bs;
    if (lstat(bp, &bs) < 0) mkdir(bp, 0755);
    return 0;
}

static int json_int(const char *s, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p && *p != ':') p++;
    if (*p == ':') p++;
    return atoi(p);
}

static void read_image_meta(const char *img)
{
    char p[PATH_MAX], *s;
    snprintf(p, sizeof(p), "%s/image.json", img);
    s = read_text(p);
    if (!s) return;
    int api = json_int(s, "api");
    if (!g_api_set && api > 0) g_api = api;
    const char *set = strstr(s, "\"settings\"");
    if (set) {
        int w = json_int(set, "width");
        int h = json_int(set, "height");
        if (!g_w_set && w > 0) g_w = w;
        if (!g_h_set && h > 0) g_h = h;
    }
    free(s);
}

static int usable(const char *p)
{
    if (access(p, F_OK) != 0) return -1;
    if (access(p, X_OK) != 0) chmod(p, 0755);
    return access(p, X_OK) == 0 ? 0 : -1;
}

static int find_lib_api(const char *name, int api, char *out, size_t n)
{
    snprintf(out, n, "%s/engine/%d/%s", g_module, api, name);
    return usable(out);
}

static int find_lib(const char *name, char *out, size_t n)
{
    if (find_lib_api(name, g_api, out, n) == 0) return 0;
    snprintf(out, n, "%s/engine/%s", g_module, name);
    if (usable(out) == 0) return 0;
    out[0] = 0;
    return -1;
}

static int find_engine(void)
{
    char name[64];
    for (int api = g_api; api >= 21; api--) {
        snprintf(name, sizeof(name), "libaemu64_%d.so", api);
        if (find_lib_api(name, api, g_engine, sizeof(g_engine)) == 0) return 0;
    }
    logmsg("engine missing: libaemu64_%d.so", g_api);
    return -1;
}

static void setenvf(char ***env, const char *fmt, ...)
{
    char buf[PATH_MAX * 2], *eq;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    eq = strchr(buf, '=');
    size_t kl = 0;
    if (eq) kl = (size_t)(eq - buf);
    size_t n = 0;
    while ((*env)[n]) {
        if (kl && !strncmp((*env)[n], buf, kl) && (*env)[n][kl] == '=') {
            free((*env)[n]);
            (*env)[n] = strdup(buf);
            return;
        }
        n++;
    }
    *env = realloc(*env, (n + 2) * sizeof(char *));
    (*env)[n] = strdup(buf);
    (*env)[n + 1] = NULL;
}

static char **build_env(service *s)
{
    char **e = calloc(1, sizeof(char *));
    if (!e) return NULL;
    setenvf(&e, "PATH=/system/bin:/system/xbin:/vendor/bin");
    setenvf(&e, "LD_LIBRARY_PATH=/vendor/lib64:/system/lib64");
    setenvf(&e, "ANDROID_ROOT=/system");
    setenvf(&e, "ANDROID_DATA=/data");
    setenvf(&e, "ANDROID_ASSETS=/system/app");
    setenvf(&e, "ANDROID_STORAGE=/storage");
    setenvf(&e, "EXTERNAL_STORAGE=/storage/emulated/0");
    setenvf(&e, "HOME=/data");
    setenvf(&e, "TMPDIR=/data/local/tmp");
    setenvf(&e, "TZ=UTC");
    setenvf(&e, "AEMU64_ROOT=%s", g_root);
    setenvf(&e, "AEMU64_PROPS=%s/props", g_work);
    setenvf(&e, "AEMU64_BINDER=%s/binder.sock", g_work);
    setenvf(&e, "AEMU64_HWBINDER=%s/hwbinder.sock", g_work);
    setenvf(&e, "AEMU64_VNDBINDER=%s/vndbinder.sock", g_work);
    setenvf(&e, "AEMU64_INPUT=%s/input.sock", g_work);
    setenvf(&e, "AEMU64_FB=%dx%d", g_w, g_h);
    setenvf(&e, "AEMU64_CRASH=1");
    if (s->uid) setenvf(&e, "AEMU64_ID=%d,%d", s->uid, s->gid ? s->gid : s->uid);
    for (int i = 0; i < s->nsock; i++)
        setenvf(&e, "AEMU64_SOCK_%s=%s/sock/%s.sock,%s", s->sock[i].name, g_work,
                s->sock[i].name, s->sock[i].mode);
    for (int i = 0; i < g_nexp; i++) setenvf(&e, "%s=%s", g_exp_k[i], g_exp_v[i]);
    if (g_bootclasspath[0]) setenvf(&e, "BOOTCLASSPATH=%s", g_bootclasspath);
    return e;
}

static int guest_is32(const char *prog)
{
    if (!prog || prog[0] != '/') return 0;
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s%s", g_root, prog);
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;
    unsigned char h[20];
    ssize_t n = read(fd, h, sizeof(h));
    close(fd);
    if (n < 20 || memcmp(h, "\177ELF", 4)) return 0;
    return h[4] == 1;   /* ELFCLASS32 */
}

static int spawn(service *s)
{
    char logp[PATH_MAX];
    if (!g_engine[0] || !s->argc) return -1;
    if (guest_is32(s->argv[0])) {
        logmsg("skipping %s: 32-bit program (no translator)", s->name);
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) { logmsg("fork %s: %s", s->name, strerror(errno)); return -1; }
    if (pid == 0) {
        snprintf(logp, sizeof(logp), "%s/%s.log", g_work, s->name);
        int fd = open(logp, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
        char *av[MAX_ARGV + 4];
        int n = 0;
        av[n++] = g_engine;
        av[n++] = s->argv[0];
        for (int i = 0; i < s->argc; i++) av[n++] = s->argv[i];
        av[n] = NULL;
        char **env = build_env(s);
        execve(g_engine, av, env);
        _exit(127);
    }
    logmsg("started %s pid %d", s->name, (int)pid);
    return pid;
}

static service *svc_new(const char *name, int uid, int gid, int delay)
{
    if (g_nsvc >= MAX_SVC) return NULL;
    service *s = &g_svc[g_nsvc++];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "%s", name);
    s->uid = uid;
    s->gid = gid;
    s->delay = delay;
    return s;
}

static void svc_arg(service *s, const char *a)
{
    if (s->argc >= MAX_ARGV) return;
    s->argv[s->argc++] = strdup(a);
}

static void svc_simple(const char *name, const char *prog, int uid, int gid, int delay)
{
    service *s = svc_new(name, uid, gid, delay);
    if (s) svc_arg(s, prog);
}

static void svc_sock(service *s, const char *name, const char *mode)
{
    if (!s || s->nsock >= MAX_SOCK) return;
    snprintf(s->sock[s->nsock].name, sizeof(s->sock[0].name), "%s", name);
    snprintf(s->sock[s->nsock].mode, sizeof(s->sock[0].mode), "%s", mode);
    s->nsock++;
}

static int file_ok(const char *rel)
{
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s", g_root, rel);
    return access(p, X_OK) == 0;
}

/* --- minimal JSON reader for the importer's image.json --- */

static const char *jskip(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *jstring(const char *p, char *out, size_t n)
{
    size_t k = 0;
    p++;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p) c = *p++;
        if (k + 1 < n) out[k++] = c;
    }
    out[k] = 0;
    return *p ? p + 1 : p;
}

static const char *jskipval(const char *p);

static void parse_image_meta(void)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/image.json", g_image_dir);
    char *json = read_text(path);
    if (!json) return;
    const char *p = strstr(json, "\"bootclasspath\"");
    if (p && (p = strchr(p, ':'))) {
        p = jskip(p + 1);
        if (*p == '"') jstring(p, g_bootclasspath, sizeof(g_bootclasspath));
    }
    p = strstr(json, "\"exports\"");
    if (p && (p = strchr(p, ':'))) {
        p = jskip(p + 1);
        if (*p == '{') {
            p = jskip(p + 1);
            while (*p && *p != '}' && g_nexp < MAX_EXPORT) {
                char k[64], v[1024];
                if (*p != '"') { p++; continue; }
                p = jstring(p, k, sizeof(k));
                p = jskip(p);
                if (*p == ':') p++;
                p = jskip(p);
                if (*p == '"') {
                    p = jstring(p, v, sizeof(v));
                    if (strcmp(k, "PATH") && strcmp(k, "LD_LIBRARY_PATH") &&
                        strcmp(k, "BOOTCLASSPATH") && strcmp(k, "LD_PRELOAD")) {
                        snprintf(g_exp_k[g_nexp], sizeof(g_exp_k[0]), "%s", k);
                        snprintf(g_exp_v[g_nexp], sizeof(g_exp_v[0]), "%s", v);
                        g_nexp++;
                    }
                } else {
                    p = jskipval(p);
                }
                p = jskip(p);
                if (*p == ',') p++;
            }
        }
    }
    free(json);
}

static const char *jskipval(const char *p)
{
    p = jskip(p);
    if (*p == '"') return jstring(p, (char[1]){0}, 1);
    if (*p == '{' || *p == '[') {
        char open = *p, close = open == '{' ? '}' : ']';
        int d = 0;
        while (*p) {
            if (*p == '"') { p = jstring(p, (char[1]){0}, 1); continue; }
            if (*p == open) d++;
            else if (*p == close && --d == 0) return p + 1;
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}

static const char *jobject_end(const char *p)
{
    int d = 0;
    while (*p) {
        if (*p == '"') { p = jstring(p, (char[1]){0}, 1); continue; }
        if (*p == '{') d++;
        else if (*p == '}' && --d == 0) return p;
        p++;
    }
    return p;
}

static void parse_service(const char *p, const char *end)
{
    service *s = svc_new("", 0, 0, 0);
    char key[64];
    if (!s) return;
    p = jskip(p + 1);
    while (p < end) {
        p = jskip(p);
        if (p >= end || *p != '"') break;
        p = jstring(p, key, sizeof(key));
        p = jskip(p);
        if (*p == ':') p++;
        p = jskip(p);
        if (!strcmp(key, "argv") && *p == '[') {
            p++;
            while (*p && *p != ']') {
                p = jskip(p);
                if (*p == '"') {
                    char a[PATH_MAX];
                    p = jstring(p, a, sizeof(a));
                    if (!s->argc && !s->name[0]) {
                        const char *b = strrchr(a, '/');
                        snprintf(s->name, sizeof(s->name), "%s", b ? b + 1 : a);
                    }
                    svc_arg(s, a);
                } else {
                    p = jskipval(p);
                }
                p = jskip(p);
                if (*p == ',') p++;
            }
            if (*p == ']') p++;
        } else if (!strcmp(key, "sockets") && *p == '{') {
            p = jskip(p + 1);
            while (*p && *p != '}' && s->nsock < MAX_SOCK) {
                char n[40], m[24];
                p = jskip(p);
                p = jstring(p, n, sizeof(n));
                p = jskip(p);
                if (*p == ':') p++;
                p = jskip(p);
                p = jstring(p, m, sizeof(m));
                snprintf(s->sock[s->nsock].name, sizeof(s->sock[0].name), "%s", n);
                snprintf(s->sock[s->nsock].mode, sizeof(s->sock[0].mode), "%s", m);
                s->nsock++;
                p = jskip(p);
                if (*p == ',') p++;
            }
            if (*p == '}') p++;
        } else if (!strcmp(key, "name")) {
            p = jstring(p, s->name, sizeof(s->name));
        } else if (!strcmp(key, "uid")) {
            s->uid = atoi(p);
            p = jskipval(p);
        } else if (!strcmp(key, "gid")) {
            s->gid = atoi(p);
            p = jskipval(p);
        } else if (!strcmp(key, "delayMs")) {
            s->delay = atoi(p);
            p = jskipval(p);
        } else {
            p = jskipval(p);
        }
        p = jskip(p);
        if (*p == ',') p++;
    }
    if (!s->argc) g_nsvc--;
}

static int parse_image_services(void)
{
    char path[PATH_MAX], *json;
    const char *p, *end;
    int n = 0;
    snprintf(path, sizeof(path), "%s/image.json", g_image_dir);
    json = read_text(path);
    if (!json) return 0;
    p = strstr(json, "\"services\"");
    if (!p || !(p = strchr(p, '['))) { free(json); return 0; }
    p++;
    while (*p) {
        p = jskip(p);
        if (*p == ']') break;
        if (*p != '{') { p++; continue; }
        end = jobject_end(p);
        parse_service(p, end);
        n++;
        p = end + 1;
        p = jskip(p);
        if (*p == ',') p++;
    }
    free(json);
    return n;
}

static void build_default_services(void)
{
    service *s;
    svc_simple("servicemanager", "/system/bin/servicemanager", 0, 0, 1500);
    if (g_api >= 26 && file_ok("system/bin/hwservicemanager")) {
        s = svc_new("hwservicemanager", 0, 0, 800);
        svc_arg(s, "/system/bin/hwservicemanager");
        svc_sock(s, "hwservicemanager", "0660");
    }
    if (g_api >= 26 && file_ok("system/bin/vndservicemanager")) {
        s = svc_new("vndservicemanager", 0, 0, 500);
        svc_arg(s, "/system/bin/vndservicemanager");
        svc_arg(s, "/dev/vndbinder");
    }
    if (file_ok("vendor/bin/hw/android.hardware.configstore@1.0-service")) {
        s = svc_new("configstore", 1000, 1000, 300);
        svc_arg(s, "/vendor/bin/hw/android.hardware.configstore@1.0-service");
    }
    if (file_ok("vendor/bin/hw/android.hardware.graphics.allocator-service.aemu"))
        svc_simple("allocator", "/vendor/bin/hw/android.hardware.graphics.allocator-service.aemu", 0, 0, 400);
    else if (file_ok("vendor/bin/hw/android.hardware.graphics.allocator@2.0-service"))
        svc_simple("allocator", "/vendor/bin/hw/android.hardware.graphics.allocator@2.0-service", 0, 0, 400);
    if (file_ok("vendor/bin/hw/android.hardware.graphics.composer@2.1-service"))
        svc_simple("composer", "/vendor/bin/hw/android.hardware.graphics.composer@2.1-service", 0, 0, 700);
    if (g_api >= 14 && file_ok("system/bin/surfaceflinger"))
        svc_simple("surfaceflinger", "/system/bin/surfaceflinger", 0, 0, 2000);
    if (file_ok("system/bin/bootanimation")) {
        s = svc_new("bootanim", 1003, 1003, 1500);
        svc_arg(s, "/system/bin/bootanimation");
    }
    if (file_ok("system/bin/healthd"))
        svc_simple("healthd", "/system/bin/healthd", 0, 0, 500);
    if (file_ok("system/bin/keystore")) {
        s = svc_new("keystore", 0, 0, 300);
        svc_arg(s, "/system/bin/keystore");
        svc_arg(s, "/data/misc/keystore");
        if (g_api <= 17) svc_sock(s, "keystore", "0666");
    }
    if (file_ok("system/bin/installd")) {
        s = svc_new("installd", 0, 0, 300);
        svc_arg(s, "/system/bin/installd");
        if (g_api < 26) svc_sock(s, "installd", "0600");
    }
    if (file_ok("system/bin/netd")) {
        s = svc_new("netd", 0, 0, 500);
        svc_arg(s, "/system/bin/netd");
        if (g_api >= 14 && g_api < 29) {
            svc_sock(s, "netd", "0660");
            svc_sock(s, "dnsproxyd", "0660");
            svc_sock(s, "mdns", "0660");
        }
    }
    if (g_api >= 11 && file_ok("system/bin/drmserver"))
        svc_simple("drmserver", "/system/bin/drmserver", 0, 0, 500);
    if (file_ok("system/bin/mediaserver"))
        svc_simple("mediaserver", "/system/bin/mediaserver", 0, 0, 1000);

    const char *app = file_ok("system/bin/app_process64") ? "/system/bin/app_process64" :
                      file_ok("system/bin/app_process") ? "/system/bin/app_process" : NULL;
    if (app) {
        s = svc_new("zygote", 0, 0, 0);
        svc_arg(s, app);
        svc_arg(s, "-Xzygote");
        svc_arg(s, "/system/bin");
        svc_arg(s, "--zygote");
        svc_arg(s, "--start-system-server");
        if (g_api >= 29) svc_arg(s, "--socket-name=zygote");
        svc_sock(s, "zygote", "0666");
        if (g_api >= 29) svc_sock(s, "usap_pool_primary", "0660");
    }
}

static void reap(void)
{
    int st;
    pid_t p;
    while ((p = waitpid(-1, &st, WNOHANG)) > 0) {
        const char *n = "?";
        for (int i = 0; i < g_nsvc; i++) if (g_svc[i].pid == p) { n = g_svc[i].name; break; }
        for (int i = 0; i < 3; i++) if (g_daemon[i] == p) {
            n = i == 0 ? "binderd" : i == 1 ? "hwbinderd" : "vndbinderd";
            break;
        }
        if (WIFSIGNALED(st)) logmsg("%s (pid %d) died: signal %d", n, (int)p, WTERMSIG(st));
        else if (WIFEXITED(st) && WEXITSTATUS(st)) logmsg("%s (pid %d) exited: %d", n, (int)p, WEXITSTATUS(st));
    }
}

static void read_proc_line(const char *path, char *out, size_t n)
{
    out[0] = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    ssize_t r = read(fd, out, n - 1);
    close(fd);
    if (r <= 0) { out[0] = 0; return; }
    out[r] = 0;
    for (char *p = out; *p; p++) if (*p == '\n') { *p = 0; break; }
}

/* The spinning processes are always in userspace, so /proc/<pid>/syscall
 * only ever says "running". Stop each thread for a moment and read its pc. */
struct arm_regs { unsigned long regs[31], sp, pc, pstate; };

static int maps_resolve(pid_t pid, unsigned long pc, char *out, size_t n)
{
    char mp[64];
    snprintf(mp, sizeof(mp), "/proc/%d/maps", (int)pid);
    int fd = open(mp, O_RDONLY);
    if (fd < 0) return 0;
    static char maps[262144];
    ssize_t len = read(fd, maps, sizeof(maps) - 1);
    close(fd);
    if (len <= 0) return 0;
    maps[len] = 0;
    char *line = maps;
    while (line && *line) {
        char *e = strchr(line, '\n');
        if (e) *e = 0;
        unsigned long lo = 0, hi = 0, off = 0;
        char perms[8];
        if (sscanf(line, "%lx-%lx %7s %lx", &lo, &hi, perms, &off) == 4 && pc >= lo && pc < hi) {
            char *path = strchr(line, '/');
            snprintf(out, n, "%s+0x%lx", path ? path : "[anon]", pc - lo + off);
            return 1;
        }
        line = e ? e + 1 : NULL;
    }
    return 0;
}

static void sample_threads(pid_t pid, FILE *f)
{
    char tp[64];
    snprintf(tp, sizeof(tp), "/proc/%d/task", (int)pid);
    DIR *d = opendir(tp);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        pid_t tid = (pid_t)atoi(de->d_name);
        if (ptrace(PTRACE_ATTACH, tid, NULL, NULL) < 0) {
            fprintf(f, "  tid=%-6d attach: %s\n", (int)tid, strerror(errno));
            continue;
        }
        int st;
        waitpid(tid, &st, __WALL);
        struct arm_regs r;
        struct iovec io = { &r, sizeof(r) };
        if (ptrace(PTRACE_GETREGSET, tid, (void *)1 /*NT_PRSTATUS*/, &io) == 0) {
            char where[320];
            if (!maps_resolve(pid, r.pc, where, sizeof(where)))
                snprintf(where, sizeof(where), "?");
            fprintf(f, "  tid=%-6d pc=%s\n", (int)tid, where);
        }
        ptrace(PTRACE_DETACH, tid, NULL, NULL);
    }
    closedir(d);
}

static void diag_one(FILE *f, const char *name, pid_t pid)
{
    char p[PATH_MAX], buf[512];
    snprintf(p, sizeof(p), "/proc/%d/stat", (int)pid);
    read_proc_line(p, buf, sizeof(buf));
    char st = '?';
    char *q = strrchr(buf, ')');
    if (q && q[1] == ' ' && q[2]) st = q[2];
    char wch[128];
    snprintf(p, sizeof(p), "/proc/%d/wchan", (int)pid);
    read_proc_line(p, wch, sizeof(wch));
    char sc[256];
    snprintf(p, sizeof(p), "/proc/%d/syscall", (int)pid);
    read_proc_line(p, sc, sizeof(sc));
    unsigned long utime = 0, stime = 0;
    if (q) {
        unsigned long long vals[2];
        int got = sscanf(q + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu",
                         &vals[0], &vals[1]);
        if (got == 2) { utime = (unsigned long)vals[0]; stime = (unsigned long)vals[1]; }
    }
    fprintf(f, "%-16s pid=%-6d state=%c cpu=%lu wchan=%s syscall=%s\n",
            name, (int)pid, st, utime + stime, wch[0] ? wch : "-", sc[0] ? sc : "-");
    if (st == 'R') sample_threads(pid, f);
}

static void dump_diag(const char *why)
{
    char path[PATH_MAX], v1[128], v2[128];
    snprintf(path, sizeof(path), "%s/diag.txt", g_work);
    FILE *f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "== %s at %lld ms\n", why, now_ms() - g_started_ms);
    fprintf(f, "hwservicemanager.ready=%s service.bootanim.exit=%s\n",
            pa_get(g_props, "hwservicemanager.ready", v1, sizeof(v1)) ? v1 : "(unset)",
            pa_get(g_props, "service.bootanim.exit", v2, sizeof(v2)) ? v2 : "(unset)");
    for (int i = 0; i < g_nsvc; i++)
        if (g_svc[i].pid > 0) diag_one(f, g_svc[i].name, g_svc[i].pid);
    if (g_prop_pid > 0) diag_one(f, "prop-service", g_prop_pid);
    fclose(f);
    logmsg("diag: %s written", why);
}

static void poll_bootanim_exit(void)
{
    static int done;
    char v[16];
    if (done || !pa_get(g_props, "service.bootanim.exit", v, sizeof(v)) || v[0] != '1') return;
    done = 1;
    for (int i = 0; i < g_nsvc; i++) {
        if (strcmp(g_svc[i].name, "bootanim") || g_svc[i].pid <= 0) continue;
        kill(g_svc[i].pid, SIGTERM);
        g_svc[i].pid = 0;
        logmsg("boot animation finished");
    }
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* liblog sends every record to /dev/socket/logdw; without a receiver the
 * guest's own logs are lost. Keep them in the work dir, which survives a stop. */
static void start_logd(void)
{
    char p[PATH_MAX];
    static const char *const names[] = { "main", "system", "radio", "events", "crash" };
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char cur[PATH_MAX], old[PATH_MAX];
        snprintf(cur, sizeof(cur), "%s/logcat-%s", g_work, names[i]);
        snprintf(old, sizeof(old), "%s/logcat-%s.prev", g_work, names[i]);
        rename(cur, old);
    }
    snprintf(p, sizeof(p), "%s/dev/socket/logdw", g_root);
    unlink(p);
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) { logmsg("logd socket: %s", strerror(errno)); return; }
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", p);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        logmsg("logd bind: %s", strerror(errno));
        close(fd);
        return;
    }
    g_log_fd = fd;
}

static void drain_logd(void)
{
    char buf[5 * 1024 + 64];
    for (;;) {
        ssize_t n = recv(g_log_fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n <= 0) break;
        if (n <= 12) continue;
        int id = (unsigned char)buf[0];
        const char *name = id == 0 ? "main" : id == 1 ? "radio" : id == 3 ? "system" :
                           id == 4 ? "main" : NULL;
        if (!name) continue;
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/logcat-%s", g_work, name);
        int fd = open(p, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd < 0) continue;
        ssize_t w = write(fd, buf + 11, (size_t)n - 11);
        (void)w;
        if (buf[n - 1] != 0) {
            char z = 0;
            ssize_t k = write(fd, &z, 1);
            (void)k;
        }
        close(fd);
    }
}

static void start_all(void)
{
    int n = parse_image_services();
    if (n > 0) {
        logmsg("image: %d services from image.json", g_nsvc);
    } else {
        build_default_services();
    }

    for (int i = 0; i < g_nsvc; i++) {
        g_svc[i].pid = spawn(&g_svc[i]);
        if (g_svc[i].delay > 0) usleep((useconds_t)g_svc[i].delay * 1000);
    }
    write_status("READY");
}

static void start_binder(void)
{
    char bin[PATH_MAX], name[64];
    snprintf(name, sizeof(name), "libbinderd64.so");
    if (find_lib(name, bin, sizeof(bin)) < 0) { logmsg("binderd missing: %s", name); return; }
    const char *socks[] = { "binder.sock", "hwbinder.sock", "vndbinder.sock" };
    int n = g_api >= 26 ? 3 : 1;
    for (int i = 0; i < n; i++) {
        char path[PATH_MAX], logp[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", g_work, socks[i]);
        unlink(path);
        pid_t pid = fork();
        if (pid == 0) {
            snprintf(logp, sizeof(logp), "%s/%s.log", g_work, socks[i]);
            int fd = open(logp, O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
            execl(bin, bin, path, (char *)NULL);
            _exit(127);
        }
        g_daemon[i] = pid;
        logmsg("binderd %s pid %d", socks[i], (int)pid);
    }
    for (int i = 0; i < n; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", g_work, socks[i]);
        for (int t = 0; t < 150; t++) {
            struct stat st;
            if (stat(path, &st) == 0) break;
            usleep(20000);
        }
    }
}

static void on_prop_set(const char *name, const char *value)
{
    if (strcmp(name, "service.bootanim.exit") || !value || value[0] != '1') return;
    for (int i = 0; i < g_nsvc; i++) {
        if (strcmp(g_svc[i].name, "bootanim") || g_svc[i].pid <= 0) continue;
        kill(g_svc[i].pid, SIGTERM);
        g_svc[i].pid = 0;
        logmsg("boot animation finished");
    }
}

static void serve_prop_client(int fd)
{
    unsigned char b[256];
    struct timeval tv = { 2, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ssize_t n = recv(fd, b, 4, MSG_WAITALL);
    if (n != 4) return;
    uint32_t cmd;
    memcpy(&cmd, b, 4);
    if (cmd == 0x00020001u) {
        int32_t len;
        char name[256], value[256];
        if (recv(fd, &len, 4, MSG_WAITALL) != 4 || len < 0 || len >= (int)sizeof(name)) return;
        if (recv(fd, name, (size_t)len, MSG_WAITALL) != len) return;
        name[len] = 0;
        if (recv(fd, &len, 4, MSG_WAITALL) != 4 || len < 0 || len >= (int)sizeof(value)) return;
        if (recv(fd, value, (size_t)len, MSG_WAITALL) != len) return;
        value[len] = 0;
        int ok = pa_put(g_props, name, value);
        on_prop_set(name, value);
        int32_t r = ok ? 0 : -1;
        send(fd, &r, 4, 0);
        return;
    }
    unsigned char body[124];
    if (recv(fd, body, sizeof(body), MSG_WAITALL) != (ssize_t)sizeof(body)) return;
    char name[32], value[92];
    memcpy(name, body, 32); name[31] = 0;
    memcpy(value, body + 32, 92); value[91] = 0;
    if (cmd == 1) { pa_put(g_props, name, value); on_prop_set(name, value); }
}

static void start_prop_service(void)
{
    char dir[PATH_MAX], p[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/dev/socket", g_root);
    mkdir_p(dir);
    snprintf(p, sizeof(p), "%s/property_service", dir);
    unlink(p);
    g_prop_listen = socket(AF_UNIX, SOCK_STREAM, 0);
    if (g_prop_listen < 0) return;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", p);
    if (bind(g_prop_listen, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(g_prop_listen, 8) < 0) {
        logmsg("property service: %s", strerror(errno));
        return;
    }
    chmod(p, 0666);
    /* A dedicated process answers immediately, even while start_all() is
     * still spawning services; otherwise early property setters time out. */
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        for (;;) {
            int c = accept(g_prop_listen, NULL, NULL);
            if (c < 0) {
                if (errno == EINTR) continue;
                break;
            }
            serve_prop_client(c);
            close(c);
        }
        _exit(0);
    }
    if (pid > 0) {
        g_prop_pid = pid;
        close(g_prop_listen);
        g_prop_listen = -1;
        logmsg("property service pid %d", (int)pid);
    }
}

static int unix_listen(const char *path, int dgram)
{
    struct sockaddr_un sa;
    int fd = socket(AF_UNIX, dgram ? SOCK_DGRAM : SOCK_STREAM, 0);
    if (fd < 0) return -1;
    unlink(path);
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || (!dgram && listen(fd, 8) < 0)) {
        close(fd);
        return -1;
    }
    return fd;
}

static void start_input(void)
{
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/input.sock", g_work);
    g_input_listen = unix_listen(p, 0);
    if (g_input_listen < 0) logmsg("input socket: %s", strerror(errno));
    snprintf(p, sizeof(p), "%s/host.sock", g_work);
    g_host_listen = unix_listen(p, 0);
    if (g_host_listen < 0) logmsg("host socket: %s", strerror(errno));
}

/* Protocol A stream (matches AEmulator InputService): a 64-bit guest reads a
 * 24-byte struct input_event, so time is two longs. */
typedef struct {
    long sec, usec;
    uint16_t type, code;
    int32_t value;
} guest_ev;

static int g_btn_down;

static void ev_add(guest_ev *b, int *n, int type, int code, int value)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    b[*n].sec = ts.tv_sec;
    b[*n].usec = ts.tv_nsec / 1000;
    b[*n].type = (uint16_t)type;
    b[*n].code = (uint16_t)code;
    b[*n].value = value;
    (*n)++;
}

static void handle_touch(int x, int y, int down)
{
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= g_w) x = g_w - 1;
    if (y >= g_h) y = g_h - 1;
    guest_ev b[12];
    int n = 0;
    if (down) {
        ev_add(b, &n, 3, 57, 1);          /* ABS_MT_TRACKING_ID */
        ev_add(b, &n, 3, 53, x);          /* ABS_MT_POSITION_X */
        ev_add(b, &n, 3, 54, y);          /* ABS_MT_POSITION_Y */
        ev_add(b, &n, 3, 48, 40);         /* ABS_MT_TOUCH_MAJOR */
        ev_add(b, &n, 3, 58, 64);         /* ABS_MT_PRESSURE */
        ev_add(b, &n, 0, 2, 0);           /* SYN_MT_REPORT */
        if (!g_btn_down) { ev_add(b, &n, 1, 330, 1); g_btn_down = 1; }
    } else {
        ev_add(b, &n, 3, 57, -1);
        ev_add(b, &n, 0, 2, 0);
        if (g_btn_down) { ev_add(b, &n, 1, 330, 0); g_btn_down = 0; }
    }
    ev_add(b, &n, 0, 0, 0);               /* SYN_REPORT */
    for (int i = 0; i < g_nguest; i++)
        if (g_guest_fd[i] >= 0) send(g_guest_fd[i], b, (size_t)n * sizeof(guest_ev), MSG_NOSIGNAL);
}

static void write_status(const char *state)
{
    char p[PATH_MAX], tmp[PATH_MAX];
    snprintf(p, sizeof(p), "%s/status", g_work);
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "ROOT=%s\nWORK=%s\nWIDTH=%d\nHEIGHT=%d\nAPI=%d\nSTATE=%s\n",
            g_root, g_work, g_w, g_h, g_api, state);
    fclose(f);
    rename(tmp, p);
}

/* Refuse anything that is not a private work path. A bad g_root of "/" or
 * "/system" must never reach umount2(), or cleanup would detach the real
 * system. Everything this program mounts lives under /data. */
static int safe_work_path(const char *p)
{
    if (!p || !p[0]) return 0;
    if (strncmp(p, "/data/", 6)) return 0;
    size_t n = strlen(p);
    if (n < 8 || n >= PATH_MAX) return 0;
    if (!strcmp(p, "/data/media") || !strcmp(p, "/data/media/0") ||
        !strcmp(p, "/data/local") || !strcmp(p, "/data/adb"))
        return 0;
    if (strstr(p, "/../") || !strcmp(p + n - 3, "/..")) return 0;
    return 1;
}

/* One guest per work dir. A second start must not share the fb or the root. */
static int lock_instance(void)
{
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/lock", g_work);
    g_lock_fd = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (g_lock_fd < 0) {
        logmsg("lock %s: %s", p, strerror(errno));
        return 0;
    }
    if (flock(g_lock_fd, LOCK_EX | LOCK_NB) < 0) {
        logmsg("another instance is already running for this image");
        close(g_lock_fd);
        g_lock_fd = -1;
        return -1;
    }
    return 0;
}

/* Drop layers left behind by a previous run that was killed before cleanup. */
static void release_stale(void)
{
    if (!safe_work_path(g_work)) return;
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/root/data", g_work);
    umount2(p, MNT_DETACH);
    snprintf(p, sizeof(p), "%s/root/system", g_work);
    umount2(p, MNT_DETACH);
    snprintf(p, sizeof(p), "%s/root", g_work);
    umount2(p, MNT_DETACH);
    snprintf(p, sizeof(p), "%s/upperfs", g_work);
    umount2(p, MNT_DETACH);
    snprintf(p, sizeof(p), "%s/lower", g_work);
    umount2(p, MNT_DETACH);
}

static void release_mounts(void)
{
    if (!safe_work_path(g_root) || !safe_work_path(g_work)) {
        logmsg("refusing to release mounts outside /data work paths");
        return;
    }
    char p[PATH_MAX];
    if (g_data_bound) {
        snprintf(p, sizeof(p), "%s/data", g_root);
        umount2(p, MNT_DETACH);
        g_data_bound = 0;
    }
    if (g_vendor_mounted) {
        snprintf(p, sizeof(p), "%s/vendor", g_root);
        umount2(p, MNT_DETACH);
        g_vendor_mounted = 0;
    }
    if (g_system_mounted) {
        snprintf(p, sizeof(p), "%s/system", g_root);
        umount2(p, MNT_DETACH);
        g_system_mounted = 0;
    }
    if (g_root_mounted) {
        umount2(g_root, MNT_DETACH);
        g_root_mounted = 0;
    }
    if (g_upperfs_mounted) {
        snprintf(p, sizeof(p), "%s/upperfs", g_work);
        umount2(p, MNT_DETACH);
        g_upperfs_mounted = 0;
    }
    if (g_lower_mounted) {
        snprintf(p, sizeof(p), "%s/lower", g_work);
        umount2(p, MNT_DETACH);
        g_lower_mounted = 0;
    }
}

static void cleanup(void)
{
    if (g_prop_pid > 0) kill(g_prop_pid, SIGTERM);
    for (int i = 0; i < g_nsvc; i++) if (g_svc[i].pid > 0) kill(g_svc[i].pid, SIGTERM);
    for (int i = 0; i < 3; i++) if (g_daemon[i] > 0) kill(g_daemon[i], SIGTERM);
    usleep(300000);
    for (int i = 0; i < g_nsvc; i++) if (g_svc[i].pid > 0) kill(g_svc[i].pid, SIGKILL);
    for (int i = 0; i < 3; i++) if (g_daemon[i] > 0) kill(g_daemon[i], SIGKILL);
    if (g_log_fd >= 0) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/dev/socket/logdw", g_root);
        unlink(p);
        close(g_log_fd);
        g_log_fd = -1;
    }
    release_mounts();
    if (g_props) pa_close(g_props);
    write_status("STOPPED");
}

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

static void usage(void)
{
    fprintf(stderr, "usage: aemu_guest --img PATH --work DIR --module DIR [--width W --height H] [--api N] [--inspect]\n");
}

int main(int argc, char **argv)
{
    const char *img = NULL;
    int inspect = 0;
    g_module[0] = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--img") && i + 1 < argc) img = argv[++i];
        else if (!strcmp(argv[i], "--work") && i + 1 < argc) snprintf(g_work, sizeof(g_work), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--module") && i + 1 < argc) snprintf(g_module, sizeof(g_module), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--width") && i + 1 < argc) { g_w = atoi(argv[++i]); g_w_set = 1; }
        else if (!strcmp(argv[i], "--height") && i + 1 < argc) { g_h = atoi(argv[++i]); g_h_set = 1; }
        else if (!strcmp(argv[i], "--api") && i + 1 < argc) { g_api = atoi(argv[++i]); g_api_set = 1; }
        else if (!strcmp(argv[i], "--inspect")) inspect = 1;
        else { usage(); return 2; }
    }
    if (!img) { usage(); return 2; }
    snprintf(g_image_dir, sizeof(g_image_dir), "%s", img);
    if (!g_module[0]) snprintf(g_module, sizeof(g_module), "/data/adb/modules/oneui9_bootmenu");
    if (g_w < 1 || g_h < 1) { g_w = 540; g_h = 960; }

    if (prepare_root(img) < 0) { release_mounts(); return 1; }
    char meta[PATH_MAX];
    struct stat mst;
    snprintf(meta, sizeof(meta), "%s/image.json", img);
    if (stat(meta, &mst) == 0) {
        read_image_meta(img);
    } else {
        int api = read_api_from_root();
        if (!g_api_set && api > 0) g_api = api;
    }
    if (g_api <= 0) g_api = 28;
    mkdir_p(g_work);
    {
        char sd[PATH_MAX];
        snprintf(sd, sizeof(sd), "%s/sock", g_work);
        mkdir_p(sd);
    }
    parse_image_meta();

    char base[PATH_MAX];
    snprintf(base, sizeof(base), "%s/../props.base", g_work);
    if (access(base, R_OK) != 0) {
        snprintf(base, sizeof(base), "%s/props.base", dirname(strdup(img)));
    }
    prepare_props(base[0] ? base : NULL);
    if (!setup_fb()) { release_mounts(); return 1; }
    if (find_engine() < 0) { release_mounts(); return 1; }
    if (g_system_image || !vendor_has_graphics()) { install_hal_assets(); install_gl_assets(); }
    write_status("PREPARED");
    if (inspect) {
        printf("root=%s\nwork=%s\napi=%d\nsize=%dx%d\nengine=%s\n",
               g_root, g_work, g_api, g_w, g_h, g_engine);
        char v[128];
        printf("sdk=%s\n", pa_get(g_props, "ro.build.version.sdk", v, sizeof(v)) ? v : "?");
        printf("release=%s\n", pa_get(g_props, "ro.build.version.release", v, sizeof(v)) ? v : "?");
        printf("model=%s\n", pa_get(g_props, "ro.product.model", v, sizeof(v)) ? v : "?");
        if (!parse_image_services()) build_default_services();
        printf("services=%d\n", g_nsvc);
        for (int i = 0; i < g_nsvc; i++) {
            printf("  %s uid=%d gid=%d delay=%d sockets=%d", g_svc[i].name,
                   g_svc[i].uid, g_svc[i].gid, g_svc[i].delay, g_svc[i].nsock);
            for (int a = 0; a < g_svc[i].argc; a++) printf(" %s", g_svc[i].argv[a]);
            putchar('\n');
        }
        release_mounts();
        return 0;
    }

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGPIPE, SIG_IGN);
    start_binder();
    start_prop_service();
    start_logd();
    start_input();
    start_all();
    g_started_ms = now_ms();
    {
        char dp[PATH_MAX];
        snprintf(dp, sizeof(dp), "%s/diag.txt", g_work);
        FILE *df = fopen(dp, "w");
        if (df) fclose(df);
    }
    logmsg("guest started, root=%s api=%d %dx%d", g_root, g_api, g_w, g_h);

    while (!g_quit) {
        struct pollfd pfd[4 + MAX_CONN];
        int np = 0;
        int ii = -1, hi = -1, li = -1;
        if (g_input_listen >= 0) { ii = np; pfd[np].fd = g_input_listen; pfd[np].events = POLLIN; np++; }
        if (g_host_listen >= 0) { hi = np; pfd[np].fd = g_host_listen; pfd[np].events = POLLIN; np++; }
        if (g_log_fd >= 0) { li = np; pfd[np].fd = g_log_fd; pfd[np].events = POLLIN; np++; }
        for (int i = 0; i < g_nguest; i++) { pfd[np].fd = g_guest_fd[i]; pfd[np].events = 0; np++; }
        int n = poll(pfd, (nfds_t)np, 200);
        if (n < 0 && errno != EINTR) break;
        if (ii >= 0 && (pfd[ii].revents & POLLIN)) {
            int c = accept(g_input_listen, NULL, NULL);
            if (c >= 0 && g_nguest < MAX_CONN) { g_guest_fd[g_nguest++] = c; logmsg("input client connected"); }
        }
        if (g_host_fd < 0 && hi >= 0 && (pfd[hi].revents & POLLIN)) {
            g_host_fd = accept(g_host_listen, NULL, NULL);
            logmsg("host control connected");
        }
        if (li >= 0 && (pfd[li].revents & POLLIN)) drain_logd();
        if (g_host_fd >= 0) {
            int32_t cmd[3];
            ssize_t r = recv(g_host_fd, cmd, sizeof(cmd), MSG_DONTWAIT);
            if (r == (ssize_t)sizeof(cmd)) handle_touch(cmd[0], cmd[1], cmd[2]);
            else if (r == 0) { close(g_host_fd); g_host_fd = -1; }
        }
        poll_bootanim_exit();
        long long up = now_ms() - g_started_ms;
        static int d1, d2, d3;
        if (!d1 && up >= 15000) { d1 = 1; dump_diag("15s"); }
        if (!d2 && up >= 45000) { d2 = 1; dump_diag("45s"); }
        if (!d3 && up >= 120000) { d3 = 1; dump_diag("120s"); }
        reap();
    }
    cleanup();
    return 0;
}
