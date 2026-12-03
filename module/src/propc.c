/* Android bionic property area, v2 trie (API 26+), ported from AEmulator. */
#define _GNU_SOURCE
#include "propc.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAGIC 0x504f5250u
#define V2 0xfc6ed0abu
#define DATA_OFF 128
#define VALUE_MAX 92

struct prop_area {
    int fd;
    unsigned char *b;
    size_t len;
};

static uint32_t g32(const unsigned char *p, size_t o) { uint32_t v; memcpy(&v, p + o, 4); return v; }
static void p32(unsigned char *p, size_t o, uint32_t v) { memcpy(p + o, &v, 4); }

static int cmp(const unsigned char *a, size_t an, const unsigned char *b, size_t bn)
{
    if (an != bn) return an < bn ? -1 : 1;
    for (size_t i = 0; i < an; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

static size_t dsize(prop_area *pa) { return pa->len > DATA_OFF ? pa->len - DATA_OFF : 0; }

static int alloc_obj(prop_area *pa, size_t size)
{
    size_t a = (size + 3) & ~(size_t)3;
    uint32_t used = g32(pa->b, 0);
    if ((size_t)used + a > dsize(pa)) return -1;
    p32(pa->b, 0, used + (uint32_t)a);
    memset(pa->b + DATA_OFF + used, 0, a);
    return (int)used;
}

static int new_bt(prop_area *pa, const char *name, size_t nl)
{
    int off = alloc_obj(pa, 20 + nl + 1);
    if (off < 0) return -1;
    unsigned char *p = pa->b + DATA_OFF + off;
    p32(p, 0, (uint32_t)nl);
    memcpy(p + 20, name, nl);
    return off;
}

static int new_info(prop_area *pa, const char *name, size_t nl, const char *val, size_t vl)
{
    int off = alloc_obj(pa, 96 + nl + 1);
    if (off < 0) return -1;
    unsigned char *p = pa->b + DATA_OFF + off;
    p32(p, 0, (uint32_t)(vl << 24));
    if (vl) memcpy(p + 4, val, vl);
    memcpy(p + 96, name, nl);
    return off;
}

static int find_bt(prop_area *pa, int root, const char *seg, size_t nl, int alloc)
{
    int cur = root;
    while (cur > 0 && (size_t)cur + 20 <= dsize(pa)) {
        unsigned char *p = pa->b + DATA_OFF + cur;
        uint32_t cl = g32(p, 0);
        int c = cmp((const unsigned char *)seg, nl, p + 20, cl);
        if (!c) return cur;
        if (c < 0) {
            uint32_t l = g32(p, 8);
            if (l) { cur = (int)l; continue; }
            if (!alloc) return -1;
            int n = new_bt(pa, seg, nl);
            if (n < 0) return -1;
            p32(p, 8, (uint32_t)n);
            return n;
        }
        uint32_t r = g32(p, 12);
        if (r) { cur = (int)r; continue; }
        if (!alloc) return -1;
        int n = new_bt(pa, seg, nl);
        if (n < 0) return -1;
        p32(p, 12, (uint32_t)n);
        return n;
    }
    return -1;
}

static int find_prop(prop_area *pa, const char *name, int alloc)
{
    char tmp[512];
    size_t n = strlen(name);
    if (!n || n >= sizeof(tmp)) return -1;
    memcpy(tmp, name, n + 1);
    int cur = 0;
    char *s = tmp;
    while (s) {
        char *dot = strchr(s, '.');
        if (dot) *dot = 0;
        size_t nl = strlen(s);
        if (!nl) return -1;
        unsigned char *p = pa->b + DATA_OFF + cur;
        uint32_t ch = g32(p, 16);
        if (!ch) {
            if (!alloc) return -1;
            int nb = new_bt(pa, s, nl);
            if (nb < 0) return -1;
            p32(p, 16, (uint32_t)nb);
            ch = (uint32_t)nb;
        }
        int nx = find_bt(pa, (int)ch, s, nl, alloc);
        if (nx < 0) return -1;
        cur = nx;
        if (!dot) break;
        s = dot + 1;
    }
    unsigned char *p = pa->b + DATA_OFF + cur;
    uint32_t po = g32(p, 4);
    if (po) return (int)po;
    if (!alloc) return -1;
    int ni = new_info(pa, name, strlen(name), "", 0);
    if (ni < 0) return -1;
    p32(p, 4, (uint32_t)ni);
    return ni;
}

prop_area *pa_create(const char *path, size_t size)
{
    if (size < 4096) size = 131072;
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return NULL;
    if (ftruncate(fd, (off_t)size) < 0) { close(fd); return NULL; }
    unsigned char *b = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (b == MAP_FAILED) { close(fd); return NULL; }
    memset(b, 0, size);
    p32(b, 0, 24);
    p32(b, 8, MAGIC);
    p32(b, 12, V2);
    prop_area *pa = calloc(1, sizeof(*pa));
    if (!pa) { munmap(b, size); close(fd); return NULL; }
    pa->fd = fd; pa->b = b; pa->len = size;
    return pa;
}

prop_area *pa_open(const char *path)
{
    struct stat st;
    int fd = open(path, O_RDWR);
    if (fd < 0) return NULL;
    if (fstat(fd, &st) < 0 || st.st_size < DATA_OFF) { close(fd); return NULL; }
    unsigned char *b = mmap(NULL, (size_t)st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (b == MAP_FAILED) { close(fd); return NULL; }
    if (g32(b, 8) != MAGIC || g32(b, 12) != V2) { munmap(b, (size_t)st.st_size); close(fd); return NULL; }
    prop_area *pa = calloc(1, sizeof(*pa));
    if (!pa) { munmap(b, (size_t)st.st_size); close(fd); return NULL; }
    pa->fd = fd; pa->b = b; pa->len = (size_t)st.st_size;
    return pa;
}

const char *pa_get(prop_area *pa, const char *name, char *out, size_t n)
{
    int off = find_prop(pa, name, 0);
    if (off <= 0 || !n) return NULL;
    unsigned char *p = pa->b + DATA_OFF + off;
    uint32_t serial = g32(p, 0);
    size_t vl = (serial >> 24) & 0xff;
    if (vl >= n) vl = n - 1;
    memcpy(out, p + 4, vl);
    out[vl] = 0;
    return out;
}

int pa_put(prop_area *pa, const char *name, const char *value)
{
    size_t nl = strlen(name), vl = strlen(value);
    if (!nl || nl >= 512) return 0;
    if (vl >= VALUE_MAX) vl = VALUE_MAX - 1;
    int off = find_prop(pa, name, 1);
    if (off <= 0) return 0;
    unsigned char *p = pa->b + DATA_OFF + off;
    uint32_t s0 = g32(p, 0);
    p32(p, 0, s0 | 1);
    if (vl) memcpy(p + 4, value, vl);
    p[4 + vl] = 0;
    p32(p, 0, ((uint32_t)vl << 24) | (((s0 | 1) + 1) & 0xffffff));
    p32(pa->b, 4, g32(pa->b, 4) + 1);
    return 1;
}

void pa_sync(prop_area *pa) { if (pa) msync(pa->b, pa->len, MS_ASYNC); }

void pa_close(prop_area *pa)
{
    if (!pa) return;
    msync(pa->b, pa->len, MS_SYNC);
    munmap(pa->b, pa->len);
    close(pa->fd);
    free(pa);
}
