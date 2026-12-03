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
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_SVC 32
#define MAX_CONN 8

typedef struct {
    char name[64];
    char prog[PATH_MAX];
    char arg[PATH_MAX];
    int uid, gid;
    pid_t pid;
} service;

static char g_root[PATH_MAX];
static char g_work[PATH_MAX];
static char g_module[PATH_MAX];
static char g_engine[PATH_MAX];
static int g_w = 540, g_h = 960, g_api = 28;
static int g_w_set, g_h_set, g_api_set;
static int g_fb = -1;
static size_t g_fb_page;
static prop_area *g_props;
static int g_prop_listen = -1, g_input_listen = -1, g_host_listen = -1;
static int g_guest_fd[MAX_CONN], g_nguest;
static int g_host_fd = -1;
static service g_svc[MAX_SVC];
static int g_nsvc;
static pid_t g_daemon[3];
static volatile sig_atomic_t g_quit;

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

static int find_partition_offset(const char *img)
{
    unsigned char b[4096];
    int fd = open(img, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, b, sizeof(b));
    close(fd);
    if (n < 2048) return -1;
    if (b[1080] == 0x53 && b[1081] == 0xef) return 0;
    if (b[0] == 'A' && b[1] == 'N' && b[2] == 'D' && b[3] == 'R') {
        uint32_t blk;
        memcpy(&blk, b + 4, 4);
        if (blk >= 512 && blk <= 4096) {
            fd = open(img, O_RDONLY);
            if (fd < 0) return -1;
            lseek(fd, (off_t)blk * 2048, SEEK_SET);
            n = read(fd, b, sizeof(b));
            close(fd);
            if (n >= 2048 && b[1080] == 0x53 && b[1081] == 0xef) return (int)((off_t)blk * 2048);
        }
    }
    return -1;
}

static int loop_mount(const char *img, int offset, const char *target)
{
    int ctl = open("/dev/loop-control", O_RDWR);
    if (ctl < 0) { logmsg("loop-control: %s", strerror(errno)); return -1; }
    int num = ioctl(ctl, LOOP_CTL_GET_FREE);
    close(ctl);
    if (num < 0) { logmsg("loop get free: %s", strerror(errno)); return -1; }
    char dev[64];
    snprintf(dev, sizeof(dev), "/dev/loop%d", num);
    int lfd = open(dev, O_RDWR);
    int ifd = open(img, O_RDONLY);
    if (lfd < 0 || ifd < 0) { logmsg("loop open %s/%s: %s", dev, img, strerror(errno)); if (lfd >= 0) close(lfd); if (ifd >= 0) close(ifd); return -1; }
    if (ioctl(lfd, LOOP_SET_FD, ifd) < 0) { logmsg("LOOP_SET_FD: %s", strerror(errno)); close(lfd); close(ifd); return -1; }
    struct loop_info64 li;
    memset(&li, 0, sizeof(li));
    li.lo_offset = (uint64_t)offset;
    ioctl(lfd, LOOP_SET_STATUS64, &li);
    close(ifd);
    int rc = mount(dev, target, "ext4", MS_RDONLY, NULL);
    if (rc < 0) rc = mount(dev, target, "erofs", MS_RDONLY, NULL);
    if (rc < 0) logmsg("mount %s: %s", dev, strerror(errno));
    close(lfd);
    return rc;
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
        return 0;
    }
    if (stat(img, &st) < 0 || !S_ISREG(st.st_mode)) {
        logmsg("image not found: %s", img);
        return -1;
    }
    if (!g_work[0]) snprintf(g_work, sizeof(g_work), "/data/local/bootmenu/aemu");
    char lower[PATH_MAX], upper[PATH_MAX], wdir[PATH_MAX];
    snprintf(lower, sizeof(lower), "%s/lower", g_work);
    snprintf(upper, sizeof(upper), "%s/upper", g_work);
    snprintf(wdir, sizeof(wdir), "%s/work", g_work);
    mkdir_p(lower); mkdir_p(upper); mkdir_p(wdir); mkdir_p(g_root);
    int off = find_partition_offset(img);
    if (off < 0) { logmsg("no ext4 filesystem found in %s", img); return -1; }
    if (loop_mount(img, off, lower) < 0) return -1;
    char opts[PATH_MAX * 3];
    snprintf(opts, sizeof(opts), "lowerdir=%s,upperdir=%s,workdir=%s", lower, upper, wdir);
    if (mount("overlay", g_root, "overlay", 0, opts) < 0) {
        logmsg("overlay mount: %s", strerror(errno));
        return -1;
    }
    const char *dirs[] = { "data", "data/local/tmp", "cache", "dev", "dev/socket",
                           "dev/graphics", "dev/log", "proc", "sys", "mnt", "storage",
                           "acct", "config", "data/property", "data/misc" };
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/%s", g_root, dirs[i]);
        mkdir_p(p);
    }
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

static int find_lib(const char *name, char *out, size_t n)
{
    snprintf(out, n, "%s/engine/%d/%s", g_module, g_api, name);
    if (access(out, X_OK) == 0) return 0;
    snprintf(out, n, "%s/engine/%s", g_module, name);
    if (access(out, X_OK) == 0) return 0;
    out[0] = 0;
    return -1;
}

static int find_engine(void)
{
    char name[64];
    snprintf(name, sizeof(name), "libaemu64_%d.so", g_api);
    if (find_lib(name, g_engine, sizeof(g_engine)) < 0) {
        logmsg("engine missing: %s", name);
        return -1;
    }
    return 0;
}

static void setenvf(char ***env, const char *fmt, ...)
{
    char buf[PATH_MAX * 2];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    size_t n = 0;
    while ((*env)[n]) n++;
    *env = realloc(*env, (n + 2) * sizeof(char *));
    (*env)[n] = strdup(buf);
    (*env)[n + 1] = NULL;
}

static char **build_env(int uid, int gid)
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
    if (uid) setenvf(&e, "AEMU64_ID=%d,%d", uid, gid ? gid : uid);
    return e;
}

static int spawn(const char *name, const char *prog, const char *arg, int uid, int gid)
{
    char logp[PATH_MAX];
    if (!g_engine[0]) return -1;
    pid_t pid = fork();
    if (pid < 0) { logmsg("fork %s: %s", name, strerror(errno)); return -1; }
    if (pid == 0) {
        snprintf(logp, sizeof(logp), "%s/%s.log", g_work, name);
        int fd = open(logp, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
        char *argv[8];
        int n = 0;
        argv[n++] = g_engine;
        argv[n++] = (char *)prog;
        if (arg && *arg) argv[n++] = (char *)arg;
        argv[n] = NULL;
        char **env = build_env(uid, gid);
        execve(g_engine, argv, env);
        _exit(127);
    }
    logmsg("started %s pid %d", name, (int)pid);
    return pid;
}

static void svc_add(const char *name, const char *prog, const char *arg, int uid, int gid)
{
    if (g_nsvc >= MAX_SVC) return;
    service *s = &g_svc[g_nsvc++];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "%s", name);
    snprintf(s->prog, sizeof(s->prog), "%s", prog);
    if (arg) snprintf(s->arg, sizeof(s->arg), "%s", arg);
    s->uid = uid; s->gid = gid;
}

static int file_ok(const char *rel)
{
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s", g_root, rel);
    return access(p, X_OK) == 0;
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
        int32_t r = ok ? 0 : -1;
        send(fd, &r, 4, 0);
        return;
    }
    unsigned char body[124];
    if (recv(fd, body, sizeof(body), MSG_WAITALL) != (ssize_t)sizeof(body)) return;
    char name[32], value[92];
    memcpy(name, body, 32); name[31] = 0;
    memcpy(value, body + 32, 92); value[91] = 0;
    if (cmd == 1) pa_put(g_props, name, value);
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
    if (bind(g_prop_listen, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(g_prop_listen, 8) < 0)
        logmsg("property service: %s", strerror(errno));
    else
        chmod(p, 0666);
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

static void start_all(void)
{
    char p[PATH_MAX];
    if (file_ok("system/bin/servicemanager"))
        svc_add("servicemanager", "/system/bin/servicemanager", NULL, 0, 0);
    if (g_api >= 26 && file_ok("system/bin/hwservicemanager"))
        svc_add("hwservicemanager", "/system/bin/hwservicemanager", NULL, 0, 0);
    if (g_api >= 26 && file_ok("system/bin/vndservicemanager"))
        svc_add("vndservicemanager", "/system/bin/vndservicemanager", "/dev/vndbinder", 0, 0);
    if (file_ok("vendor/bin/hw/android.hardware.graphics.allocator@2.0-service"))
        svc_add("allocator", "/vendor/bin/hw/android.hardware.graphics.allocator@2.0-service", NULL, 0, 0);
    if (file_ok("vendor/bin/hw/android.hardware.graphics.composer@2.1-service"))
        svc_add("composer", "/vendor/bin/hw/android.hardware.graphics.composer@2.1-service", NULL, 0, 0);
    if (file_ok("vendor/bin/hw/android.hardware.configstore@1.0-service"))
        svc_add("configstore", "/vendor/bin/hw/android.hardware.configstore@1.0-service", NULL, 0, 0);
    if (file_ok("system/bin/surfaceflinger"))
        svc_add("surfaceflinger", "/system/bin/surfaceflinger", NULL, 0, 0);
    if (file_ok("system/bin/bootanimation"))
        svc_add("bootanim", "/system/bin/bootanimation", NULL, 1003, 1003);

    for (int i = 0; i < g_nsvc; i++) {
        g_svc[i].pid = spawn(g_svc[i].name, g_svc[i].prog, g_svc[i].arg, g_svc[i].uid, g_svc[i].gid);
        int delay = 600;
        if (!strcmp(g_svc[i].name, "surfaceflinger")) delay = 1500;
        if (!strcmp(g_svc[i].name, "bootanim")) delay = 0;
        if (delay) usleep((useconds_t)delay * 1000);
    }
    snprintf(p, sizeof(p), "READY");
    write_status(p);
}

static void cleanup(void)
{
    for (int i = 0; i < g_nsvc; i++) if (g_svc[i].pid > 0) kill(g_svc[i].pid, SIGTERM);
    for (int i = 0; i < 3; i++) if (g_daemon[i] > 0) kill(g_daemon[i], SIGTERM);
    usleep(300000);
    for (int i = 0; i < g_nsvc; i++) if (g_svc[i].pid > 0) kill(g_svc[i].pid, SIGKILL);
    for (int i = 0; i < 3; i++) if (g_daemon[i] > 0) kill(g_daemon[i], SIGKILL);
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
    if (!g_module[0]) snprintf(g_module, sizeof(g_module), "/data/adb/modules/oneui9_bootmenu");
    if (g_w < 1 || g_h < 1) { g_w = 540; g_h = 960; }

    if (prepare_root(img) < 0) return 1;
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

    char base[PATH_MAX];
    snprintf(base, sizeof(base), "%s/../props.base", g_work);
    if (access(base, R_OK) != 0) {
        snprintf(base, sizeof(base), "%s/props.base", dirname(strdup(img)));
    }
    prepare_props(base[0] ? base : NULL);
    if (!setup_fb()) return 1;
    if (find_engine() < 0) return 1;
    write_status("PREPARED");
    if (inspect) {
        printf("root=%s\nwork=%s\napi=%d\nsize=%dx%d\nengine=%s\n",
               g_root, g_work, g_api, g_w, g_h, g_engine);
        char v[128];
        printf("sdk=%s\n", pa_get(g_props, "ro.build.version.sdk", v, sizeof(v)) ? v : "?");
        printf("release=%s\n", pa_get(g_props, "ro.build.version.release", v, sizeof(v)) ? v : "?");
        printf("model=%s\n", pa_get(g_props, "ro.product.model", v, sizeof(v)) ? v : "?");
        return 0;
    }

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGPIPE, SIG_IGN);
    start_binder();
    start_prop_service();
    start_input();
    start_all();
    logmsg("guest started, root=%s api=%d %dx%d", g_root, g_api, g_w, g_h);

    while (!g_quit) {
        struct pollfd pfd[3 + MAX_CONN];
        int np = 0;
        int pi = -1, ii = -1, hi = -1;
        if (g_prop_listen >= 0) { pi = np; pfd[np].fd = g_prop_listen; pfd[np].events = POLLIN; np++; }
        if (g_input_listen >= 0) { ii = np; pfd[np].fd = g_input_listen; pfd[np].events = POLLIN; np++; }
        if (g_host_listen >= 0) { hi = np; pfd[np].fd = g_host_listen; pfd[np].events = POLLIN; np++; }
        for (int i = 0; i < g_nguest; i++) { pfd[np].fd = g_guest_fd[i]; pfd[np].events = 0; np++; }
        int n = poll(pfd, (nfds_t)np, 200);
        if (n < 0 && errno != EINTR) break;
        if (pi >= 0 && (pfd[pi].revents & POLLIN)) {
            int c = accept(g_prop_listen, NULL, NULL);
            if (c >= 0) { serve_prop_client(c); close(c); }
        }
        if (ii >= 0 && (pfd[ii].revents & POLLIN)) {
            int c = accept(g_input_listen, NULL, NULL);
            if (c >= 0 && g_nguest < MAX_CONN) { g_guest_fd[g_nguest++] = c; logmsg("input client connected"); }
        }
        if (g_host_fd < 0 && hi >= 0 && (pfd[hi].revents & POLLIN)) {
            g_host_fd = accept(g_host_listen, NULL, NULL);
            logmsg("host control connected");
        }
        if (g_host_fd >= 0) {
            int32_t cmd[3];
            ssize_t r = recv(g_host_fd, cmd, sizeof(cmd), MSG_DONTWAIT);
            if (r == (ssize_t)sizeof(cmd)) handle_touch(cmd[0], cmd[1], cmd[2]);
            else if (r == 0) { close(g_host_fd); g_host_fd = -1; }
        }
        int st;
        while (waitpid(-1, &st, WNOHANG) > 0) {}
    }
    cleanup();
    return 0;
}
