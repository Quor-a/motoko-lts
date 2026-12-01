/*
 * Motoko native prototype N2.9: x86_64 interpreter + root-scoped VFS gate.
 *
 * Scope: one static ELF image, a small integer instruction subset, and a
 * write/exit syscall entry. The guest never execs and never issues a host
 * syscall directly. This is a lab prototype, not the product runtime.
 */
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/time.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    uint64_t base, size;
    uint8_t *host;
    int shared, prot;
} guest_vma;

typedef struct {
    uint64_t r[16];
    uint8_t xmm[16][16];
    uint64_t rip;
    uint8_t *mem;
    uint64_t base, size;
    uint8_t *stack;
    uint64_t stack_base, stack_size;
    uint8_t *heap;
    uint64_t heap_base, heap_size, heap_cur;
    uint64_t fs_base;
    int fs_prefix;
    int fds[16];
    char fdpath[16][PATH_MAX];
    char root[PATH_MAX];
    char cwd[PATH_MAX];
    guest_vma vmas[32];
    int nvma;
    uint64_t map_top;
    int zf;
    int cf;
    int sf;
    int of;
    int exit_code;
} cpu;

static uint64_t reg(cpu *c, int n) { return c->r[n]; }
static void set_reg(cpu *c, int n, uint64_t v) { c->r[n] = v; }
static void die(const char *s) { fprintf(stderr, "mini: %s\n", s); _exit(127); }
static uint8_t *guest_ptr(cpu *c, uint64_t va, uint64_t len);

static int guest_fd(cpu *c, int fd) {
    if (fd < 0 || fd >= 16) return -1;
    return c->fds[fd];
}

static int alloc_fd(cpu *c, int host_fd, const char *host_path) {
    for (int i = 3; i < 16; i++) {
        if (c->fds[i] < 0) {
            c->fds[i] = host_fd;
            snprintf(c->fdpath[i], sizeof(c->fdpath[i]), "%s", host_path);
            return i;
        }
    }
    return -1;
}

static int guest_path(cpu *c, const char *guest, char *out, size_t cap);
static int under_root(cpu *c, const char *path);

/* Normalize an absolute guest path without touching the host. `..` folds
 * within the guest namespace and is clamped at `/`, so it can never climb
 * above the guest root. */
static int guest_abs(const char *in, char *out, size_t cap) {
    if (in[0] != '/') return -EINVAL;
    size_t used = 0;
    const char *p = in;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *q = p;
        while (*q && *q != '/') q++;
        size_t n = (size_t)(q - p);
        if (n == 1 && p[0] == '.') { p = q; continue; }
        if (n == 2 && p[0] == '.' && p[1] == '.') {
            while (used > 1 && out[used - 1] != '/') used--;
            if (used > 1) used--;
            p = q;
            continue;
        }
        if (used + 1 + n >= cap) return -ENAMETOOLONG;
        out[used++] = '/';
        memcpy(out + used, p, n);
        used += n;
        p = q;
    }
    if (used == 0) {
        if (cap < 2) return -ENAMETOOLONG;
        out[used++] = '/';
    }
    out[used] = 0;
    return 0;
}

/* Resolve an absolute or dirfd-relative guest path to a host path. */
static int guest_path_at(cpu *c, int dirfd, const char *name, char *out, size_t cap) {
    if (!name[0]) return -ENOENT;
    char base[PATH_MAX], joined[PATH_MAX], norm[PATH_MAX];
    if (name[0] == '/') {
        int e = guest_abs(name, norm, sizeof(norm));
        if (e != 0) return e;
    } else {
        if (dirfd == AT_FDCWD) {
            snprintf(base, sizeof(base), "%s", c->cwd);
        } else {
            if (dirfd < 0 || dirfd >= 16 || c->fds[dirfd] < 0 || !c->fdpath[dirfd][0])
                return -EBADF;
            const char *hp = c->fdpath[dirfd];
            size_t rl = strlen(c->root);
            if (!under_root(c, hp)) return -EBADF;
            if (strlen(hp) == rl) snprintf(base, sizeof(base), "/");
            else snprintf(base, sizeof(base), "%s", hp + rl);
        }
        size_t bl = strlen(base), nl = strlen(name);
        if (bl + 1 + nl >= sizeof(joined)) return -ENAMETOOLONG;
        memcpy(joined, base, bl);
        joined[bl] = '/';
        memcpy(joined + bl + 1, name, nl + 1);
        int e = guest_abs(joined, norm, sizeof(norm));
        if (e != 0) return e;
    }
    return guest_path(c, norm, out, cap);
}

static int under_root(cpu *c, const char *path) {
    size_t rl = strlen(c->root);
    if (rl == 1 && c->root[0] == '/') return path[0] == '/';
    return strncmp(path, c->root, rl) == 0 && (!path[rl] || path[rl] == '/');
}

/* Resolve symlinks, then require the real target to stay below guest root.
 * For a create, the final component may not exist, so check its parent. */
static int secure_host_path(cpu *c, const char *host,
                            int follow_final, char *out, size_t cap) {
    char rp[PATH_MAX];
    if (follow_final && realpath(host, rp) != NULL) {
        if (!under_root(c, rp)) return -EACCES;
        if (strlen(rp) >= cap) return -ENAMETOOLONG;
        snprintf(out, cap, "%s", rp);
        return 0;
    }
    if (follow_final && errno != ENOENT) return -errno;

    char parent[PATH_MAX], base[PATH_MAX];
    if (strlen(host) >= sizeof(parent)) return -ENAMETOOLONG;
    snprintf(parent, sizeof(parent), "%s", host);
    char *slash = strrchr(parent, '/');
    if (!slash) return -ENOENT;
    snprintf(base, sizeof(base), "%s", slash + 1);
    if (slash == parent) slash[1] = 0;
    else *slash = 0;
    if (realpath(parent, rp) == NULL) return -errno;
    if (!under_root(c, rp)) return -EACCES;
    size_t used = strlen(rp), bl = strlen(base);
    if (used + 1 + bl >= cap) return -ENAMETOOLONG;
    memcpy(out, rp, used);
    if (used == 0 || rp[used - 1] != '/') out[used++] = '/';
    memcpy(out + used, base, bl + 1);
    return 0;
}

static int do_openat(cpu *c, int dirfd, const char *guest,
                     int flags, mode_t mode) {
    char host[PATH_MAX], real[PATH_MAX];
    int e = guest_path_at(c, dirfd, guest, host, sizeof(host));
    if (e != 0) return e;
    int follow = (flags & O_NOFOLLOW) ? 0 : 1;
    e = secure_host_path(c, host, follow, real, sizeof(real));
    if (e != 0) return e;
    int fd = open(real, flags | O_CLOEXEC, mode);
    if (fd < 0) return -errno;
    int gfd = alloc_fd(c, fd, real);
    if (gfd < 0) { close(fd); return -EMFILE; }
    return gfd;
}

static int readlink_guest(cpu *c, int dirfd, const char *name,
                          uint8_t *buf, size_t len) {
    char host[PATH_MAX], real[PATH_MAX], target[PATH_MAX];
    int e = guest_path_at(c, dirfd, name, host, sizeof(host));
    if (e != 0) return e;
    e = secure_host_path(c, host, 0, real, sizeof(real));
    if (e != 0) return e;
    ssize_t n = readlink(real, target, sizeof(target) - 1);
    if (n < 0) return -errno;
    target[n] = 0;
    if (target[0] == '/') {
        if (!under_root(c, target)) return -EACCES;
        size_t rl = strlen(c->root);
        if (strlen(target) == rl) snprintf(target, sizeof(target), "/");
        else snprintf(target, sizeof(target), "%s", target + rl);
    } else {
        char resolved[PATH_MAX];
        if (realpath(real, resolved) == NULL || !under_root(c, resolved)) return -EACCES;
    }
    n = (ssize_t)strlen(target);
    size_t copy = (size_t)n < len ? (size_t)n : len;
    if (copy) memcpy(buf, target, copy);
    return (int)n;
}

static int guest_str(cpu *c, uint64_t va, char *out, size_t cap) {
    for (size_t i = 0; i < cap; i++) {
        uint8_t *p = guest_ptr(c, va + i, 1);
        if (!p) return -1;
        out[i] = (char)*p;
        if (!out[i]) return 0;
    }
    return -1;
}

/* Map an absolute guest path under the configured guest root. */
static int guest_path(cpu *c, const char *guest, char *out, size_t cap) {
    char norm[PATH_MAX];
    int e = guest_abs(guest, norm, sizeof(norm));
    if (e != 0) return e;
    size_t rl = strlen(c->root);
    if (rl >= cap) return -ENAMETOOLONG;
    memcpy(out, c->root, rl);
    size_t used = rl;
    if (strcmp(norm, "/") != 0) {
        if (used + strlen(norm) >= cap) return -ENAMETOOLONG;
        memcpy(out + used, norm, strlen(norm) + 1);
        used += strlen(norm);
    } else {
        out[used] = 0;
    }
    return 0;
}

static uint8_t *guest_ptr(cpu *c, uint64_t va, uint64_t len) {
    for (int i = 0; i < c->nvma; i++) {
        guest_vma *v = &c->vmas[i];
        if (va >= v->base && va + len <= v->base + v->size)
            return v->host + (va - v->base);
    }
    if (va >= c->base && va + len <= c->base + c->size)
        return c->mem + (va - c->base);
    if (c->stack && va >= c->stack_base && va + len <= c->stack_base + c->stack_size)
        return c->stack + (va - c->stack_base);
    if (c->heap && va >= c->heap_base && va + len <= c->heap_base + c->heap_size)
        return c->heap + (va - c->heap_base);
    return NULL;
}

static uint8_t fetch8(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 1);
    if (!p) die("fetch outside guest memory");
    return *p;
}

static uint32_t fetch32(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 4);
    if (!p) die("fetch outside guest memory");
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static uint64_t fetch64(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 8);
    if (!p) die("fetch outside guest memory");
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

static uint8_t read8(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 1);
    if (!p) die("read outside guest memory");
    return *p;
}

static void write8(cpu *c, uint64_t va, uint8_t v) {
    uint8_t *p = guest_ptr(c, va, 1);
    if (!p) die("write outside guest memory");
    *p = v;
}

static uint16_t read16(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 2);
    if (!p) die("read outside guest memory");
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}

static uint32_t read32(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 4);
    if (!p) die("read outside guest memory");
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static void write16(cpu *c, uint64_t va, uint16_t v) {
    uint8_t *p = guest_ptr(c, va, 2);
    if (!p) die("write outside guest memory");
    memcpy(p, &v, 2);
}

static uint64_t read64(cpu *c, uint64_t va) { return fetch64(c, va); }
static void write64(cpu *c, uint64_t va, uint64_t v) {
    uint8_t *p = guest_ptr(c, va, 8);
    if (!p) die("write outside guest memory");
    memcpy(p, &v, 8);
}

static void write32(cpu *c, uint64_t va, uint32_t v) {
    uint8_t *p = guest_ptr(c, va, 4);
    if (!p) die("write outside guest memory");
    memcpy(p, &v, 4);
}

typedef struct {
    int is_reg;
    int reg;
    int rm;
    uint64_t addr;
} operand;

static void read128(cpu *c, uint64_t addr, uint8_t out[16]) {
    uint8_t *p = guest_ptr(c, addr, 16);
    if (!p) die("read128 outside guest");
    memcpy(out, p, 16);
}

static void write128(cpu *c, uint64_t addr, const uint8_t in[16]) {
    uint8_t *p = guest_ptr(c, addr, 16);
    if (!p) die("write128 outside guest");
    memcpy(p, in, 16);
}

static void sb_put16(uint8_t *p, size_t off, uint16_t v) { memcpy(p + off, &v, 2); }
static void sb_put32(uint8_t *p, size_t off, uint32_t v) { memcpy(p + off, &v, 4); }
static void sb_put64(uint8_t *p, size_t off, uint64_t v) { memcpy(p + off, &v, 8); }
static void sb_time(uint8_t *p, size_t off, const struct timespec *ts) {
    sb_put64(p, off, (uint64_t)ts->tv_sec);
    sb_put64(p, off + 8, (uint64_t)ts->tv_nsec);
}

static void sse_src(cpu *c, operand o, uint8_t out[16]) {
    if (o.is_reg) memcpy(out, c->xmm[o.rm], 16);
    else read128(c, o.addr, out);
}

static void sse_bin(cpu *c, operand o, int op) {
    uint8_t a[16], b[16];
    memcpy(a, c->xmm[o.reg], 16);
    sse_src(c, o, b);
    for (int i = 0; i < 16; i++) {
        if (op == 0) a[i] ^= b[i];
        else if (op == 1) a[i] &= b[i];
        else if (op == 2) a[i] |= b[i];
    }
    memcpy(c->xmm[o.reg], a, 16);
}


static operand decode_modrm(cpu *c, int rex) {
    uint8_t m = fetch8(c, c->rip++);
    int mod = (m >> 6) & 3;
    int regf = ((m >> 3) & 7) | ((rex & 4) ? 8 : 0);
    int rm = (m & 7) | ((rex & 1) ? 8 : 0);
    operand o = {0};
    o.reg = regf;
    if (mod == 3) {
        o.is_reg = 1;
        o.rm = rm;
        return o;
    }

    uint64_t addr = 0;
    int rm_low = m & 7;
    if (rm_low == 4) {
        uint8_t sib = fetch8(c, c->rip++);
        int scale = 1 << ((sib >> 6) & 3);
        int index = ((sib >> 3) & 7) | ((rex & 2) ? 8 : 0);
        int base = (sib & 7) | ((rex & 1) ? 8 : 0);
        if (index != 4) addr += reg(c, index) * (uint64_t)scale;
        if (mod == 0 && (sib & 7) == 5) {
            addr += (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip);
            c->rip += 4;
        } else {
            addr += reg(c, base);
        }
    } else if (mod == 0 && rm_low == 5) {
        uint64_t next = c->rip + 4;
        addr = next + (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip);
        c->rip += 4;
    } else {
        addr = reg(c, rm);
    }
    if (mod == 1) {
        addr += (uint64_t)(int64_t)(int8_t)fetch8(c, c->rip++);
    } else if (mod == 2) {
        addr += (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip);
        c->rip += 4;
    }
    o.addr = addr + (c->fs_prefix ? c->fs_base : 0);
    return o;
}

static void alu64(cpu *c, int op, int rmreg, uint64_t v) {
    uint64_t a = reg(c, rmreg);
    switch (op) {
    case 0: a += v; c->zf = (a == 0); break;
    case 1: a |= v; c->zf = (a == 0); break;
    case 2: a += v + c->cf; c->zf = (a == 0); break;
    case 3: a -= v + c->cf; c->zf = (a == 0); break;
    case 4: a &= v; c->zf = (a == 0); break;
    case 6: a ^= v; c->zf = (a == 0); break;
    case 5: {
        uint64_t old = a;
        c->cf = (old < v);
        a -= v;
        c->zf = (a == 0);
        c->sf = ((int8_t)a < 0);
        c->of = (((old ^ v) & (old ^ a)) >> 63) & 1;
        break;
    }
    case 7: {
        uint64_t r = a - v;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = ((int64_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 63) & 1;
        return;
    }
    default: fprintf(stderr, "alu op=%d\n", op); die("unsupported ALU op");
    }
    set_reg(c, rmreg, a);
}

static void alu8_mem(cpu *c, int op, operand *o, uint8_t v) {
    if (o->is_reg) {
        uint8_t a = (uint8_t)reg(c, o->rm);
        switch (op) {
        case 0: a += v; set_reg(c, o->rm, a); break;
        case 1: a |= v; set_reg(c, o->rm, a); break;
        case 2: a += v + c->cf; set_reg(c, o->rm, a); break;
        case 3: a -= v + c->cf; set_reg(c, o->rm, a); break;
        case 4: a &= v; set_reg(c, o->rm, a); c->zf = (a == 0); break;
        case 5: c->cf = (a < v); a -= v; set_reg(c, o->rm, a); c->zf = (a == 0); break;
        case 6: a ^= v; set_reg(c, o->rm, a); c->zf = (a == 0); break;
        case 7: {
            uint8_t r = a - v;
            c->zf = (r == 0);
            c->cf = (a < v);
            c->sf = ((int8_t)r < 0);
            c->of = (((a ^ v) & (a ^ r)) >> 7) & 1;
            break;
        }
        default: fprintf(stderr, "alu8 op=%d\n", op); die("unsupported ALU8 op");
        }
        return;
    }
    uint8_t a = read8(c, o->addr);
    switch (op) {
    case 0: a += v; break;
    case 4: a &= v; c->zf = (a == 0); break;
    case 5: {
        uint64_t old = a;
        c->cf = (old < v);
        a -= v;
        c->zf = (a == 0);
        c->sf = ((int8_t)a < 0);
        c->of = (((old ^ v) & (old ^ a)) >> 63) & 1;
        break;
    }
    case 7: c->zf = (a == v); c->cf = (a < v); return;
    default: fprintf(stderr, "alu8 op=%d\n", op); die("unsupported ALU8 op");
    }
    uint8_t *p = guest_ptr(c, o->addr, 1);
    if (!p) die("write outside guest memory");
    *p = a;
}

static void alu_mem(cpu *c, int op, operand *o, uint64_t v) {
    if (o->is_reg) {
        alu64(c, op, o->rm, v);
        return;
    }
    uint64_t a = read64(c, o->addr);
    switch (op) {
    case 0: a += v; c->zf = (a == 0); break;
    case 1: a |= v; c->zf = (a == 0); break;
    case 2: a += v + c->cf; c->zf = (a == 0); break;
    case 3: a -= v + c->cf; c->zf = (a == 0); break;
    case 4: a &= v; c->zf = (a == 0); break;
    case 5: {
        uint64_t old = a;
        c->cf = (old < v);
        a -= v;
        c->zf = (a == 0);
        c->sf = ((int64_t)a < 0);
        c->of = (((old ^ v) & (old ^ a)) >> 63) & 1;
        break;
    }
    case 6: a ^= v; c->zf = (a == 0); break;
    case 7: c->zf = (a == v); c->cf = (a < v); return;
    default: fprintf(stderr, "alu op=%d\n", op); die("unsupported ALU op");
    }
    write64(c, o->addr, a);
}

static void push(cpu *c, uint64_t v) {
    uint64_t sp = reg(c, 4) - 8;
    write64(c, sp, v);
    set_reg(c, 4, sp);
}

static uint64_t pop(cpu *c) {
    uint64_t sp = reg(c, 4);
    uint64_t v = read64(c, sp);
    set_reg(c, 4, sp + 8);
    return v;
}

static int step(cpu *c) {
    uint8_t op = fetch8(c, c->rip++);
    if (getenv("MINI_TRACE_ALL"))
        fprintf(stderr, "T %#llx op=%02x rdi=%#llx rax=%#llx\n",
            (unsigned long long)c->rip, op, (unsigned long long)reg(c,7),
            (unsigned long long)reg(c,0));
    c->fs_prefix = 0;
    if (op == 0x64) { c->fs_prefix = 1; op = fetch8(c, c->rip++); }
    if (op == 0xf0) op = fetch8(c, c->rip++); /* lock prefix */

    int rex = 0;
    while ((op & 0xf0) == 0x40) {
        rex = op;
        op = fetch8(c, c->rip++);
    }

    if (op == 0x66) { /* common 16-bit operand forms */
        uint8_t p = fetch8(c, c->rip++);
        if ((p & 0xf0) == 0x40) {
            rex = p;
            p = fetch8(c, c->rip++);
        }
        if (p == 0x25) { /* and ax, imm16 */
            uint16_t imm = read16(c, c->rip);
            c->rip += 2;
            uint16_t ax = (uint16_t)reg(c, 0) & imm;
            c->r[0] = (c->r[0] & ~0xffffULL) | ax;
            c->zf = (ax == 0);
            c->cf = c->of = 0;
            return 0;
        }
        if (p == 0x89) { /* mov r/m16, r16 */
            operand o = decode_modrm(c, rex);
            uint16_t v = (uint16_t)reg(c, o.reg);
            if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffffULL) | v;
            else write16(c, o.addr, v);
            return 0;
        }
        if (p == 0x8b) { /* mov r16, r/m16 */
            operand o = decode_modrm(c, rex);
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            c->r[o.reg] = (c->r[o.reg] & ~0xffffULL) | v;
            return 0;
        }
        if (p == 0x3d) { /* cmp ax, imm16 */
            uint16_t imm = read16(c, c->rip);
            c->rip += 2;
            uint16_t a = (uint16_t)reg(c, 0);
            uint16_t r = a - imm;
            c->zf = (r == 0);
            c->cf = (a < imm);
            c->sf = ((int16_t)r < 0);
            c->of = (((a ^ imm) & (a ^ r)) >> 15) & 1;
            return 0;
        }
        if (p == 0x3b) { /* cmp ax, r/m16 */
            operand o = decode_modrm(c, rex);
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            uint16_t a = (uint16_t)reg(c, o.reg);
            uint16_t r = a - v;
            c->zf = (r == 0);
            c->cf = (a < v);
            c->sf = ((int16_t)r < 0);
            c->of = (((a ^ v) & (a ^ r)) >> 15) & 1;
            return 0;
        }
        if (p == 0xc1 || p == 0xd1) { /* shift r/m16, imm8 / 1 */
            operand o = decode_modrm(c, rex);
            uint8_t cnt = (p == 0xc1) ? fetch8(c, c->rip++) : 1;
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            switch (o.reg) {
            case 4: v = (uint16_t)(v << (cnt & 15)); break; /* shl */
            case 5: v = (uint16_t)(v >> (cnt & 15)); break; /* shr */
            case 7: v = (uint16_t)((int16_t)v >> (cnt & 15)); break; /* sar */
            case 0: { uint8_t n = cnt & 15; if (n) v = (uint16_t)((v << n) | (v >> (16 - n))); break; }
            case 1: { uint8_t n = cnt & 15; if (n) v = (uint16_t)((v >> n) | (v << (16 - n))); break; }
            default: die("unsupported 16-bit shift");
            }
            if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffffULL) | v;
            else write16(c, o.addr, v);
            return 0;
        }
        if (p == 0x0f) { /* 66 0f SSE / multi-byte nop */
            uint8_t q = fetch8(c, c->rip++);
            if (q == 0xef || q == 0x57 || q == 0x54 || q == 0x56) {
                operand o = decode_modrm(c, rex);
                int kind = (q == 0xef) ? 0 : (q == 0x54) ? 1 : (q == 0x56) ? 2 : 0;
                sse_bin(c, o, kind);
                return 0;
            }
            if (q == 0x6f || q == 0x28) { /* movdqa / movapd load */
                operand o = decode_modrm(c, rex);
                uint8_t v[16];
                sse_src(c, o, v);
                memcpy(c->xmm[o.reg], v, 16);
                return 0;
            }
            if (q == 0x7f || q == 0x29) { /* movdqa / movapd store */
                operand o = decode_modrm(c, rex);
                if (o.is_reg) memcpy(c->xmm[o.rm], c->xmm[o.reg], 16);
                else write128(c, o.addr, c->xmm[o.reg]);
                return 0;
            }
            if (q == 0x6e) { /* movq xmm, r/m64 */
                operand o = decode_modrm(c, rex);
                uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
                memset(c->xmm[o.reg], 0, 16);
                memcpy(c->xmm[o.reg], &v, 8);
                return 0;
            }
            if (q == 0x7e) { /* movq r/m64, xmm */
                operand o = decode_modrm(c, rex);
                uint64_t v;
                memcpy(&v, c->xmm[o.reg], 8);
                if (o.is_reg) set_reg(c, o.rm, v);
                else write64(c, o.addr, v);
                return 0;
            }
            if (q == 0x1f) {
                uint8_t m = fetch8(c, c->rip++);
                if ((m & 0xc0) != 0xc0) {
                    if ((m & 0x07) == 4) fetch8(c, c->rip++);
                    int mod = (m >> 6) & 3;
                    if (mod == 1) c->rip++;
                    if (mod == 2) c->rip += 4;
                }
                return 0;
            }
            die("unsupported 66 0f opcode");
        }
        if (getenv("MINI_DEBUG"))
            fprintf(stderr, "mini: 66 %02x at %#llx\n", p, (unsigned long long)(c->rip - 2));
        die("unsupported 66 opcode");
    }

    if (op == 0x90) return 0;
    if (op == 0xf3) {
        uint8_t a = fetch8(c, c->rip++);
        if (a == 0x0f) {
            uint8_t b = fetch8(c, c->rip++);
            uint8_t d = fetch8(c, c->rip++);
            if (b == 0x1e && (d == 0xfa || d == 0xfb)) return 0;
            if (getenv("MINI_DEBUG"))
                fprintf(stderr, "mini: f3 0f %02x %02x at %#llx\n", b, d,
                        (unsigned long long)c->rip);
        }
        if (a == 0xc3) { c->rip = pop(c); return 0; }
        if (a == 0x90) return 0;
        if (a == 0x48) {
            uint8_t b = fetch8(c, c->rip++);
            if (b == 0xab) { /* rep stosq */
                while (reg(c, 1)) {
                    write64(c, reg(c, 7), reg(c, 0));
                    set_reg(c, 7, reg(c, 7) + 8);
                    set_reg(c, 1, reg(c, 1) - 1);
                }
                return 0;
            }
            if (b == 0xa5) { /* rep movsq */
                while (reg(c, 1)) {
                    write64(c, reg(c, 7), read64(c, reg(c, 6)));
                    set_reg(c, 7, reg(c, 7) + 8);
                    set_reg(c, 6, reg(c, 6) + 8);
                    set_reg(c, 1, reg(c, 1) - 1);
                }
                return 0;
            }
        }
        if (a == 0xab) { /* rep stosd */
            while (reg(c, 1)) {
                uint8_t *p = guest_ptr(c, reg(c, 7), 4);
                if (!p) die("stos outside guest memory");
                uint32_t v = (uint32_t)reg(c, 0);
                memcpy(p, &v, 4);
                set_reg(c, 7, reg(c, 7) + 4);
                set_reg(c, 1, reg(c, 1) - 1);
            }
            return 0;
        }
        if (getenv("MINI_DEBUG")) fprintf(stderr, "mini: f3 %02x at %#llx\n", a, (unsigned long long)c->rip);
        die("unsupported f3 prefix");
    }

    if (op >= 0xb8 && op <= 0xbf) {
        int r = (op - 0xb8) | ((rex & 1) ? 8 : 0);
        if (rex & 8) {
            uint64_t imm = fetch64(c, c->rip);
            c->rip += 8;
            set_reg(c, r, imm);
        } else {
            uint32_t imm = fetch32(c, c->rip);
            c->rip += 4;
            set_reg(c, r, imm);
        }
        return 0;
    }

    if (op >= 0x50 && op <= 0x57) {
        push(c, reg(c, (op - 0x50) | ((rex & 1) ? 8 : 0)));
        return 0;
    }
    if (op >= 0x58 && op <= 0x5f) {
        int r = (op - 0x58) | ((rex & 1) ? 8 : 0);
        set_reg(c, r, pop(c));
        return 0;
    }

    if (op == 0x98) { /* cltq / cwde */
        set_reg(c, 0, (rex & 8) ? (uint64_t)(int64_t)(int32_t)reg(c, 0)
                                : (uint32_t)(int16_t)reg(c, 0));
        return 0;
    }
    if (op == 0x99) { /* cqo / cdq */
        if (rex & 8) set_reg(c, 2, (uint64_t)((int64_t)reg(c, 0) < 0 ? -1 : 0));
        else set_reg(c, 2, (uint32_t)((int32_t)reg(c, 0) < 0 ? -1 : 0));
        return 0;
    }

    if (op == 0x69 || op == 0x6b) { /* imul r, r/m, imm */
        operand o = decode_modrm(c, rex);
        uint64_t a = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t imm = (op == 0x69)
            ? (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip)
            : (uint64_t)(int64_t)(int8_t)fetch8(c, c->rip);
        if (op == 0x69) c->rip += 4;
        uint64_t r = a * imm;
        if (!(rex & 8)) r = (uint32_t)r;
        set_reg(c, o.reg, r);
        c->zf = (r == 0);
        c->sf = (rex & 8) ? ((int64_t)r < 0) : ((int32_t)r < 0);
        c->cf = c->of = 0;
        return 0;
    }

    if (op == 0x63) { /* movsxd r64, r/m32 */
        operand o = decode_modrm(c, rex);
        uint32_t v = o.is_reg ? (uint32_t)reg(c, o.rm) : read32(c, o.addr);
        set_reg(c, o.reg, (uint64_t)(int64_t)(int32_t)v);
        return 0;
    }

    if (op == 0x8d) {
        operand o = decode_modrm(c, rex);
        if (o.is_reg) die("lea with register operand");
        set_reg(c, o.reg, o.addr);
        return 0;
    }

    if (op == 0x8b) {
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm)
                              : ((rex & 8) ? read64(c, o.addr) : read32(c, o.addr));
        if (!(rex & 8)) v = (uint32_t)v;
        set_reg(c, o.reg, v);
        return 0;
    }

    if (op == 0x89) {
        operand o = decode_modrm(c, rex);
        uint64_t v = reg(c, o.reg);
        if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
        else if (rex & 8) write64(c, o.addr, v);
        else write32(c, o.addr, (uint32_t)v);
        return 0;
    }

    if (op == 0xc7) { /* mov r/m, imm32; REX.W sign-extends imm32 */
        operand o = decode_modrm(c, rex);
        uint32_t imm = fetch32(c, c->rip);
        c->rip += 4;
        uint64_t v = (rex & 8) ? (uint64_t)(int64_t)(int32_t)imm : imm;
        if (o.is_reg) set_reg(c, o.rm, v);
        else if (rex & 8) write64(c, o.addr, v);
        else write32(c, o.addr, imm);
        return 0;
    }

    if (op == 0x19 || op == 0x1b) { /* sbb r/m, r / sbb r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t a = o.is_reg ? reg(c, o.rm) : (rex & 8 ? read64(c, o.addr) : read32(c, o.addr));
        uint64_t b = (op == 0x19)
            ? reg(c, o.reg)
            : (o.is_reg ? reg(c, o.rm) : (rex & 8 ? read64(c, o.addr) : read32(c, o.addr)));
        int dest = (op == 0x19) ? o.rm : o.reg;
        uint64_t r;
        int borrow = c->cf ? 1 : 0;
        if (rex & 8) {
            r = a - b - (uint64_t)borrow;
            c->cf = (a < b) || (borrow && a == b);
            c->zf = (r == 0);
            c->sf = ((int64_t)r < 0);
            c->of = (((a ^ b) & (a ^ r)) >> 63) & 1;
        } else {
            uint32_t aa = (uint32_t)a, bb = (uint32_t)b;
            uint32_t rr = aa - bb - (uint32_t)borrow;
            r = rr;
            c->cf = (aa < bb) || (borrow && aa == bb);
            c->zf = (rr == 0);
            c->sf = ((int32_t)rr < 0);
            c->of = (((aa ^ bb) & (aa ^ rr)) >> 31) & 1;
        }
        if (o.is_reg) set_reg(c, dest, r);
        else if (rex & 8) write64(c, o.addr, r);
        else write32(c, o.addr, (uint32_t)r);
        return 0;
    }

    if (op == 0x83 || op == 0x81) {
        operand o = decode_modrm(c, rex);
        uint64_t imm;
        if (op == 0x83) {
            imm = (uint64_t)(int64_t)(int8_t)fetch8(c, c->rip++);
        } else {
            imm = (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip);
            c->rip += 4;
        }
        alu_mem(c, o.reg, &o, imm);
        return 0;
    }

    if (op == 0xa4) { /* movsb */
        uint8_t v = read8(c, reg(c, 6));
        uint8_t *p = guest_ptr(c, reg(c, 7), 1);
        if (!p) {
            fprintf(stderr, "movsb rdi=%#llx rsi=%#llx rdx=%#llx rip=%#llx\n",
                    (unsigned long long)reg(c,7), (unsigned long long)reg(c,6),
                    (unsigned long long)reg(c,2), (unsigned long long)(c->rip-1));
            die("movsb outside guest");
        }
        *p = v;
        set_reg(c, 6, reg(c, 6) + 1);
        set_reg(c, 7, reg(c, 7) + 1);
        return 0;
    }

    if (op == 0xa5) { /* movs */
        uint64_t v = (rex & 8) ? read64(c, reg(c, 6)) : read32(c, reg(c, 6));
        if (rex & 8) write64(c, reg(c, 7), v); else {
            uint8_t *p = guest_ptr(c, reg(c, 7), 4);
            if (!p) die("movs outside guest");
            memcpy(p, &v, 4);
        }
        uint64_t step = (rex & 8) ? 8 : 4;
        set_reg(c, 6, reg(c, 6) + step);
        set_reg(c, 7, reg(c, 7) + step);
        return 0;
    }

    if (op == 0xaa) { /* stosb */
        uint8_t *p = guest_ptr(c, reg(c, 7), 1);
        if (!p) die("stosb outside guest");
        *p = (uint8_t)reg(c, 0);
        set_reg(c, 7, reg(c, 7) + 1);
        return 0;
    }

    if (op == 0x09) { /* or r/m, r */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        v |= reg(c, o.reg);
        c->zf = (v == 0);
        c->cf = 0; c->of = 0;
        if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
        else write64(c, o.addr, v);
        return 0;
    }

    if (op == 0x0b) { /* or r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t r = reg(c, o.reg) | v;
        c->zf = (r == 0);
        c->cf = 0; c->of = 0;
        set_reg(c, o.reg, (rex & 8) ? r : (uint32_t)r);
        return 0;
    }

    if (op == 0x21) { /* and r/m, r */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        v &= reg(c, o.reg);
        c->zf = (v == 0);
        c->cf = 0;
        if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
        else write64(c, o.addr, v);
        return 0;
    }

    if (op == 0x25) { /* and eax/rax, imm32 */
        uint64_t v = reg(c, 0) & fetch32(c, c->rip);
        c->rip += 4;
        set_reg(c, 0, (rex & 8) ? v : (uint32_t)v);
        c->zf = (v == 0);
        c->cf = 0;
        return 0;
    }

    if (op == 0xc0 || op == 0xd0 || op == 0xd2) { /* shifts, byte */
        operand o = decode_modrm(c, rex);
        uint8_t v = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        unsigned n = (op == 0xd0) ? 1 : (op == 0xd2) ? (unsigned)(reg(c, 1) & 7) : fetch8(c, c->rip++);
        if (n == 0) return 0;
        switch (o.reg) {
        case 4: v = (uint8_t)(v << n); break;
        case 5: v = (uint8_t)(v >> n); break;
        case 7: v = (uint8_t)((int8_t)v >> n); break;
        case 0: if (n) v = (uint8_t)((v << n) | (v >> (8 - n))); break;
        case 1: if (n) v = (uint8_t)((v >> n) | (v << (8 - n))); break;
        default: die("unsupported byte shift");
        }
        if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffULL) | v;
        else write8(c, o.addr, v);
        c->zf = (v == 0);
        c->sf = ((int8_t)v < 0);
        return 0;
    }

    if (op == 0xc1 || op == 0xd1 || op == 0xd3) { /* shifts */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        unsigned n = (op == 0xd1) ? 1 : (op == 0xd3) ? (unsigned)(reg(c, 1) & 63) : fetch8(c, c->rip++);
        if (n == 0) return 0;
        switch (o.reg) {
        case 4: v <<= n; break;
        case 5: v >>= n; break;
        case 7: v = (uint64_t)((int64_t)v >> n); break;
        default: die("unsupported shift");
        }
        if (!(rex & 8)) v = (uint32_t)v;
        if (o.is_reg) set_reg(c, o.rm, v); else write64(c, o.addr, v);
        c->zf = (v == 0);
        c->sf = ((int64_t)v < 0);
        return 0;
    }

    if (op == 0xff) { /* group 5 */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        switch (o.reg) {
        case 0: /* inc */
            v++;
            if (!(rex & 8)) v = (uint32_t)v;
            c->zf = (v == 0);
            c->sf = ((int64_t)v < 0);
            c->of = (v == (uint64_t)1 << ((rex & 8) ? 63 : 31));
            if (o.is_reg) set_reg(c, o.rm, v);
            else if (rex & 8) write64(c, o.addr, v); else write32(c, o.addr, (uint32_t)v);
            return 0;
        case 1: /* dec */
            v--;
            if (!(rex & 8)) v = (uint32_t)v;
            c->zf = (v == 0);
            c->sf = ((int64_t)v < 0);
            c->of = (v == (((uint64_t)1 << ((rex & 8) ? 63 : 31)) - 1));
            if (o.is_reg) set_reg(c, o.rm, v);
            else if (rex & 8) write64(c, o.addr, v); else write32(c, o.addr, (uint32_t)v);
            return 0;
        case 2: /* call */
            push(c, c->rip);
            c->rip = v;
            return 0;
        case 4: /* jmp */
            c->rip = v;
            return 0;
        case 6: /* push */
            push(c, v);
            return 0;
        default: die("unsupported group5 op");
        }
    }

    if (op == 0xc6) { /* mov r/m8, imm8 */
        operand o = decode_modrm(c, rex);
        uint8_t imm = fetch8(c, c->rip++);
        if (o.is_reg) set_reg(c, o.rm, imm);
        else {
            uint8_t *p = guest_ptr(c, o.addr, 1);
            if (!p) die("write outside guest memory");
            *p = imm;
        }
        return 0;
    }

    if (op == 0xf6) { /* group 3 byte */
        operand o = decode_modrm(c, rex);
        uint8_t v = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        switch (o.reg) {
        case 0: {
            uint8_t imm = fetch8(c, c->rip++);
            c->zf = ((v & imm) == 0);
            c->cf = 0;
            return 0;
        }
        case 2: v = (uint8_t)~v; break;
        case 3: v = (uint8_t)-v; c->zf = (v == 0); break;
        default: die("unsupported group3 byte op");
        }
        if (o.is_reg) set_reg(c, o.rm, v);
        else { uint8_t *p = guest_ptr(c, o.addr, 1); if (!p) die("f6 write outside"); *p = v; }
        return 0;
    }

    if (op == 0xf7) { /* group 3 */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        switch (o.reg) {
        case 0: { /* test r/m, imm32 */
            uint32_t imm = fetch32(c, c->rip);
            c->rip += 4;
            c->zf = ((v & imm) == 0);
            c->cf = 0;
            return 0;
        }
        case 2: /* not */
            v = ~v;
            if (!(rex & 8)) v = (uint32_t)v;
            break;
        case 3: { /* neg */
            uint64_t old = v;
            if (rex & 8) {
                v = 0ULL - old;
                c->cf = (old != 0);
                c->of = (old == 0x8000000000000000ULL);
            } else {
                uint32_t old32 = (uint32_t)v;
                v = 0U - old32;
                c->cf = (old32 != 0);
                c->of = (old32 == 0x80000000U);
            }
            c->zf = (v == 0);
            c->sf = (rex & 8) ? ((int64_t)v < 0) : ((int32_t)v < 0);
            break;
        }
        case 4: { /* mul r/m */
            unsigned __int128 p = (unsigned __int128)reg(c, 0) * v;
            set_reg(c, 0, (uint64_t)p);
            set_reg(c, 2, (uint64_t)(p >> 64));
            c->cf = c->of = (p >> 64) != 0;
            return 0;
        }
        case 5: { /* imul r/m, one-operand */
            __int128 p = (__int128)(int64_t)reg(c, 0) * (int64_t)v;
            set_reg(c, 0, (uint64_t)p);
            set_reg(c, 2, (uint64_t)(p >> 64));
            c->cf = c->of = (p != (__int128)(int64_t)(uint64_t)p);
            return 0;
        }
        case 6: { /* div r/m */
            if (v == 0) { set_reg(c, 0, (uint64_t)-EINVAL); break; }
            unsigned __int128 n = ((unsigned __int128)reg(c, 2) << 64) | reg(c, 0);
            set_reg(c, 0, (uint64_t)(n / v));
            set_reg(c, 2, (uint64_t)(n % v));
            return 0;
        }
        case 7: { /* idiv r/m */
            if (v == 0) { set_reg(c, 0, (uint64_t)-EINVAL); break; }
            __int128 n = ((__int128)(int64_t)reg(c, 2) << 64) | (int64_t)reg(c, 0);
            set_reg(c, 0, (uint64_t)(n / (int64_t)v));
            set_reg(c, 2, (uint64_t)(n % (int64_t)v));
            return 0;
        }
        default: die("unsupported group3 op");
        }
        if (o.is_reg) set_reg(c, o.rm, v);
        else write64(c, o.addr, v);
        return 0;
    }

    if (op == 0x80) { /* group 1, byte immediate */
        operand o = decode_modrm(c, rex);
        uint8_t imm = fetch8(c, c->rip++);
        alu8_mem(c, o.reg, &o, imm);
        return 0;
    }

    if (op == 0x3b) { /* cmp r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = reg(c, o.reg);
        uint64_t r = a - v;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = ((int64_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 63) & 1;
        return 0;
    }

    if (op == 0x3d) { /* cmp eax/rax, imm32 */
        uint64_t v = fetch32(c, c->rip);
        c->rip += 4;
        uint64_t a = reg(c, 0);
        uint64_t r = a - v;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = ((int64_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 63) & 1;
        return 0;
    }

    if (op == 0x03) { /* add r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = reg(c, o.reg) + v;
        set_reg(c, o.reg, (rex & 8) ? a : (uint32_t)a);
        c->zf = ((rex & 8) ? a : (uint32_t)a) == 0;
        c->cf = a < reg(c, o.reg);
        return 0;
    }

    if (op == 0x01) { /* add r/m, r */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = v + reg(c, o.reg);
        if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? a : (uint32_t)a);
        else write64(c, o.addr, a);
        return 0;
    }

    if (op == 0x29) { /* sub r/m, r */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = v - reg(c, o.reg);
        c->cf = v < reg(c, o.reg);
        c->zf = a == 0;
        if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? a : (uint32_t)a);
        else write64(c, o.addr, a);
        return 0;
    }

    if (op == 0x2b) { /* sub r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = reg(c, o.reg) - v;
        c->cf = reg(c, o.reg) < v;
        c->zf = a == 0;
        set_reg(c, o.reg, (rex & 8) ? a : (uint32_t)a);
        return 0;
    }

    if (op == 0x31) {
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        v ^= reg(c, o.reg);
        if (o.is_reg) {
            set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
        } else {
            write64(c, o.addr, v);
        }
        return 0;
    }

    if (op == 0x38) { /* cmp r/m8, r8 */
        operand o = decode_modrm(c, rex);
        uint8_t a = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        uint8_t v = (uint8_t)reg(c, o.reg);
        uint8_t r = a - v;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = ((int8_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 7) & 1;
        return 0;
    }
    if (op == 0x3c) { /* cmp al, imm8 */
        uint8_t a = (uint8_t)reg(c, 0);
        uint8_t v = fetch8(c, c->rip++);
        uint8_t r = a - v;
        c->zf = (r == 0); c->cf = (a < v);
        c->sf = ((int8_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 7) & 1;
        return 0;
    }
    if (op == 0x3d) { /* cmp eax, imm32 */
        uint32_t a = (uint32_t)reg(c, 0);
        uint32_t v = fetch32(c, c->rip); c->rip += 4;
        uint32_t r = a - v;
        c->zf = (r == 0); c->cf = (a < v);
        c->sf = ((int32_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 31) & 1;
        return 0;
    }
    if (op == 0x39) {
        operand o = decode_modrm(c, rex);
        uint64_t a = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t v = reg(c, o.reg);
        uint64_t r = a - v;
        c->zf = (a == v);
        c->cf = (a < v);
        c->sf = ((int64_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 63) & 1;
        return 0;
    }

    if (op == 0xa8) { /* test al, imm8 */
        uint8_t a = (uint8_t)reg(c, 0), v = fetch8(c, c->rip++);
        uint8_t r = a & v;
        c->zf = (r == 0);
        c->sf = ((int8_t)r < 0);
        c->cf = 0; c->of = 0;
        return 0;
    }

    if (op == 0xa9) { /* test rax/eax, imm32 */
        uint64_t v = fetch32(c, c->rip);
        c->rip += 4;
        uint64_t r = reg(c, 0) & v;
        if (!(rex & 8)) r = (uint32_t)r;
        c->zf = (r == 0);
        c->sf = ((int64_t)r < 0);
        c->cf = 0; c->of = 0;
        return 0;
    }

    if (op == 0x84) { /* test r/m8, r8 */
        operand o = decode_modrm(c, rex);
        uint8_t a = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        uint8_t r = a & (uint8_t)reg(c, o.reg);
        c->zf = (r == 0);
        c->sf = ((int8_t)r < 0);
        c->cf = 0;
        c->of = 0;
        return 0;
    }

    if (op == 0x86) { /* xchg r/m8, r8 */
        operand o = decode_modrm(c, rex);
        uint8_t v = (uint8_t)reg(c, o.reg);
        uint8_t old = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        if (o.is_reg) set_reg(c, o.rm, v);
        else { uint8_t *p = guest_ptr(c, o.addr, 1); if (!p) die("xchg outside guest"); *p = v; }
        set_reg(c, o.reg, old);
        return 0;
    }

    if (op == 0x87) { /* xchg r/m, r */
        operand o = decode_modrm(c, rex);
        uint64_t v = reg(c, o.reg);
        uint64_t old = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        if (o.is_reg) set_reg(c, o.rm, v);
        else write64(c, o.addr, v);
        set_reg(c, o.reg, (rex & 8) ? old : (uint32_t)old);
        return 0;
    }

    if (op == 0x88) { /* mov r/m8, r8 */
        operand o = decode_modrm(c, rex);
        uint8_t v = (uint8_t)reg(c, o.reg);
        if (o.is_reg) set_reg(c, o.rm, v);
        else {
            uint8_t *p = guest_ptr(c, o.addr, 1);
            if (!p) die("write outside guest memory");
            *p = v;
        }
        return 0;
    }

    if (op == 0x8a) { /* mov r8, r/m8 */
        operand o = decode_modrm(c, rex);
        set_reg(c, o.reg, o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr));
        return 0;
    }

    if (op == 0x85) {
        operand o = decode_modrm(c, rex);
        uint64_t a = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t r = a & reg(c, o.reg);
        if (!(rex & 8)) r = (uint32_t)r;
        c->zf = (r == 0);
        c->sf = (rex & 8) ? ((int64_t)r < 0) : ((int32_t)r < 0);
        c->cf = 0;
        c->of = 0;
        return 0;
    }

    if (op == 0x6a) {
        push(c, (uint64_t)(int64_t)(int8_t)fetch8(c, c->rip++));
        return 0;
    }

    if (op == 0x68) {
        push(c, (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip));
        c->rip += 4;
        return 0;
    }

    if (op == 0xe8) {
        int32_t rel = (int32_t)fetch32(c, c->rip);
        c->rip += 4;
        push(c, c->rip);
        c->rip += (uint64_t)(int64_t)rel;
        if (getenv("MINI_DEBUG") && (c->rip == 0x401b36 || c->rip == 0x401aa6 || c->rip == 0x401b87))
            fprintf(stderr, "call %#llx rdi=%#llx rsi=%#llx rdx=%#llx rcx=%#llx\n",
                (unsigned long long)c->rip, (unsigned long long)reg(c,7),
                (unsigned long long)reg(c,6), (unsigned long long)reg(c,2), (unsigned long long)reg(c,1));
        return 0;
    }
    if (op == 0xe9) {
        int32_t rel = (int32_t)fetch32(c, c->rip);
        c->rip += 4;
        c->rip += (uint64_t)(int64_t)rel;
        return 0;
    }
    if (op == 0xeb) {
        int8_t rel = (int8_t)fetch8(c, c->rip++);
        c->rip += (uint64_t)(int64_t)rel;
        return 0;
    }
    if (op >= 0x78 && op <= 0x7f) { /* signed short jumps */
        uint64_t base = c->rip;
        uint8_t rb = fetch8(c, base);
        c->rip = base + 1;
        int8_t rel = (int8_t)rb;
        int take;
        switch (op) {
        case 0x78: take = c->sf; break;                     /* js */
        case 0x79: take = !c->sf; break;                    /* jns */
        case 0x7c: take = c->sf != c->of; break;            /* jl */
        case 0x7d: take = c->sf == c->of; break;            /* jge */
        case 0x7e: take = c->zf || (c->sf != c->of); break; /* jle */
        case 0x7f: take = !c->zf && (c->sf == c->of); break;/* jg */
        default: take = 0; break;
        }
        if (take) c->rip += (uint64_t)(int64_t)rel;
        return 0;
    }

    if (op >= 0x72 && op <= 0x77) {
        int8_t rel = (int8_t)fetch8(c, c->rip++);
        int take;
        switch (op) {
        case 0x72: take = c->cf; break;              /* jb */
        case 0x73: take = !c->cf; break;             /* jae */
        case 0x74: take = c->zf; break;              /* je */
        case 0x75: take = !c->zf; break;             /* jne */
        case 0x76: take = c->cf || c->zf; break;     /* jbe */
        case 0x77: take = !c->cf && !c->zf; break;   /* ja */
        default: take = 0; break;
        }
        if (take) c->rip += (uint64_t)(int64_t)rel;
        return 0;
    }

    if (op == 0xc3) {
        c->rip = pop(c);
        return 0;
    }

    if (op == 0x0f) {
        uint8_t op2 = fetch8(c, c->rip++);
        if (op2 == 0xef || op2 == 0x57 || op2 == 0x54 || op2 == 0x56) {
            operand o = decode_modrm(c, rex);
            int kind = (op2 == 0xef) ? 0 : (op2 == 0x54) ? 1 : (op2 == 0x56) ? 2 : 0;
            sse_bin(c, o, kind);
            return 0;
        }
        if (op2 == 0x28 || op2 == 0x10) { /* movaps / movups load */
            operand o = decode_modrm(c, rex);
            uint8_t v[16];
            sse_src(c, o, v);
            memcpy(c->xmm[o.reg], v, 16);
            return 0;
        }
        if (op2 == 0x29 || op2 == 0x11) { /* movaps / movups store */
            operand o = decode_modrm(c, rex);
            if (o.is_reg) memcpy(c->xmm[o.rm], c->xmm[o.reg], 16);
            else write128(c, o.addr, c->xmm[o.reg]);
            return 0;
        }
        if (op2 == 0x6e) { /* movd xmm, r/m32 */
            operand o = decode_modrm(c, rex);
            uint32_t v = o.is_reg ? (uint32_t)reg(c, o.rm) : read32(c, o.addr);
            memset(c->xmm[o.reg], 0, 16);
            memcpy(c->xmm[o.reg], &v, 4);
            return 0;
        }
        if (op2 == 0x7e) { /* movd r/m32, xmm */
            operand o = decode_modrm(c, rex);
            uint32_t v;
            memcpy(&v, c->xmm[o.reg], 4);
            if (o.is_reg) set_reg(c, o.rm, v);
            else write32(c, o.addr, v);
            return 0;
        }
        if (op2 == 0x05) {
            uint64_t nr = reg(c, 0);
            if (nr == 1) {
                uint64_t fd = reg(c, 7), buf = reg(c, 6), len = reg(c, 2);
                uint8_t *p = guest_ptr(c, buf, len);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                if (getenv("MINI_DEBUG")) {
                    fprintf(stderr, "mini: write fd=%llu buf=%#llx len=%llu bytes=",
                            (unsigned long long)fd, (unsigned long long)buf,
                            (unsigned long long)len);
                    for (uint64_t i = 0; i < len && i < 8; i++) fprintf(stderr, "%02x ", p[i]);
                    fprintf(stderr, "\n");
                }
                int hfd = guest_fd(c, (int)fd);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                ssize_t n = write(hfd, p, (size_t)len);
                set_reg(c, 0, n < 0 ? (uint64_t)-errno : (uint64_t)n);
                return 0;
            }
            if (nr == 257 || nr == 2) { /* openat / open */
                int dirfd = (int)reg(c, 7);
                uint64_t pathva = reg(c, 6);
                int flags = (int)reg(c, 2);
                mode_t mode = (mode_t)reg(c, 10);
                if (nr == 2) { dirfd = AT_FDCWD; pathva = reg(c, 7); flags = (int)reg(c, 6); mode = (mode_t)reg(c, 2); }
                char guest[PATH_MAX];
                if (guest_str(c, pathva, guest, sizeof(guest)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                int r = do_openat(c, dirfd, guest, flags, mode);
                set_reg(c, 0, (uint64_t)r);
                return 0;
            }
            if (nr == 437) { /* openat2 */
                int dirfd = (int)reg(c, 7);
                uint64_t pathva = reg(c, 6), howva = reg(c, 2), sz = reg(c, 10);
                char guest[PATH_MAX];
                if (guest_str(c, pathva, guest, sizeof(guest)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (sz < 24) { set_reg(c, 0, (uint64_t)-EINVAL); return 0; }
                uint8_t *hp = guest_ptr(c, howva, 24);
                if (!hp) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                uint64_t how[3];
                memcpy(how, hp, sizeof(how));
                int flags = (int)how[0];
                mode_t mode = (mode_t)how[1];
                uint64_t resolve = how[2];
                /* We already enforce RESOLVE_IN_ROOT/BENEATH semantics by
                 * confining every path to the guest root; reject unknown bits. */
                if (resolve & ~0x3fULL) { set_reg(c, 0, (uint64_t)-EINVAL); return 0; }
                int r = do_openat(c, dirfd, guest, flags, mode);
                set_reg(c, 0, (uint64_t)r);
                return 0;
            }
            if (nr == 32) { /* dup */
                int gfd = (int)reg(c, 7);
                int hfd = guest_fd(c, gfd);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                int nh = dup(hfd);
                if (nh < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                int ng = alloc_fd(c, nh, c->fdpath[gfd]);
                if (ng < 0) { close(nh); set_reg(c, 0, (uint64_t)-EMFILE); return 0; }
                set_reg(c, 0, (uint64_t)ng);
                return 0;
            }
            if (nr == 33 || nr == 292) { /* dup2 / dup3 */
                int oldfd = (int)reg(c, 7), newfd = (int)reg(c, 6);
                int hfd = guest_fd(c, oldfd);
                if (hfd < 0 || newfd < 0 || newfd >= 16) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                if (newfd == oldfd) { set_reg(c, 0, (uint64_t)newfd); return 0; }
                int nh = dup(hfd);
                if (nh < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                if (c->fds[newfd] >= 0) close(c->fds[newfd]);
                c->fds[newfd] = nh;
                snprintf(c->fdpath[newfd], sizeof(c->fdpath[newfd]), "%s", c->fdpath[oldfd]);
                set_reg(c, 0, (uint64_t)newfd);
                return 0;
            }
            if (nr == 22 || nr == 293) { /* pipe / pipe2 */
                int p[2];
                if (pipe(p) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                int g0 = alloc_fd(c, p[0], "");
                int g1 = (g0 < 0) ? -1 : alloc_fd(c, p[1], "");
                if (g0 < 0 || g1 < 0) {
                    if (g0 >= 0) { close(c->fds[g0]); c->fds[g0] = -1; c->fdpath[g0][0] = 0; }
                    close(p[0]); close(p[1]);
                    set_reg(c, 0, (uint64_t)-EMFILE);
                    return 0;
                }
                uint8_t *out = guest_ptr(c, reg(c, 7), 8);
                if (!out) {
                    close(p[0]); close(p[1]);
                    c->fds[g0] = -1; c->fds[g1] = -1;
                    set_reg(c, 0, (uint64_t)-EFAULT);
                    return 0;
                }
                int32_t fds[2] = { g0, g1 };
                memcpy(out, fds, 8);
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 72) { /* fcntl */
                int gfd = (int)reg(c, 7);
                int cmd = (int)reg(c, 6);
                long arg = (long)reg(c, 2);
                int hfd = guest_fd(c, gfd);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                if (cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC) {
                    int nh = fcntl(hfd, cmd, arg);
                    if (nh < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                    int ngfd = alloc_fd(c, nh, c->fdpath[gfd]);
                    if (ngfd < 0) {
                        close(nh);
                        set_reg(c, 0, (uint64_t)-EMFILE);
                        return 0;
                    }
                    set_reg(c, 0, (uint64_t)ngfd);
                    return 0;
                }
                long r = fcntl(hfd, cmd, arg);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : (uint64_t)r);
                return 0;
            }
            if (nr == 88 || nr == 266) { /* symlink / symlinkat */
                int newdir = (nr == 266) ? (int)reg(c, 6) : AT_FDCWD;
                uint64_t tgtva = reg(c, 7);
                uint64_t linkva = (nr == 266) ? reg(c, 2) : reg(c, 6);
                char target[PATH_MAX], linkg[PATH_MAX], linkh[PATH_MAX], linkr[PATH_MAX], thost[PATH_MAX];
                if (guest_str(c, tgtva, target, sizeof(target)) != 0 ||
                    guest_str(c, linkva, linkg, sizeof(linkg)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (target[0] == '/') {
                    int e = guest_path(c, target, thost, sizeof(thost));
                    if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                } else {
                    snprintf(thost, sizeof(thost), "%s", target);
                }
                int e = guest_path_at(c, newdir, linkg, linkh, sizeof(linkh));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = secure_host_path(c, linkh, 0, linkr, sizeof(linkr));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                int r = (nr == 266) ? symlinkat(thost, AT_FDCWD, linkr) : symlink(thost, linkr);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 86 || nr == 265) { /* link / linkat */
                int olddir = (nr == 265) ? (int)reg(c, 7) : AT_FDCWD;
                int newdir = (nr == 265) ? (int)reg(c, 2) : AT_FDCWD;
                uint64_t oldva = (nr == 265) ? reg(c, 6) : reg(c, 7);
                uint64_t newva = (nr == 265) ? reg(c, 10) : reg(c, 6);
                int flags = (nr == 265) ? (int)reg(c, 8) : 0;
                char g1[PATH_MAX], g2[PATH_MAX], h1[PATH_MAX], h2[PATH_MAX], r1[PATH_MAX], r2[PATH_MAX];
                if (guest_str(c, oldva, g1, sizeof(g1)) != 0 || guest_str(c, newva, g2, sizeof(g2)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                int e = guest_path_at(c, olddir, g1, h1, sizeof(h1));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = guest_path_at(c, newdir, g2, h2, sizeof(h2));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = secure_host_path(c, h1, (flags & AT_SYMLINK_FOLLOW) ? 1 : 0, r1, sizeof(r1));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = secure_host_path(c, h2, 0, r2, sizeof(r2));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                int r = link(r1, r2);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 83 || nr == 258) { /* mkdir / mkdirat */
                int dirfd = (nr == 258) ? (int)reg(c, 7) : AT_FDCWD;
                uint64_t pathva = (nr == 258) ? reg(c, 6) : reg(c, 7);
                mode_t mode = (mode_t)((nr == 258) ? reg(c, 2) : reg(c, 6));
                char guest[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                if (guest_str(c, pathva, guest, sizeof(guest)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                int e = guest_path_at(c, dirfd, guest, host, sizeof(host));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = secure_host_path(c, host, 0, real, sizeof(real));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                int r = mkdir(real, mode);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 84) { /* rmdir */
                char guest[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                if (guest_str(c, reg(c, 7), guest, sizeof(guest)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                int e = guest_path_at(c, AT_FDCWD, guest, host, sizeof(host));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = secure_host_path(c, host, 0, real, sizeof(real));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                int r = rmdir(real);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 87 || nr == 263) { /* unlink / unlinkat */
                int dirfd = (nr == 263) ? (int)reg(c, 7) : AT_FDCWD;
                uint64_t pathva = (nr == 263) ? reg(c, 6) : reg(c, 7);
                int flags = (nr == 263) ? (int)reg(c, 2) : 0;
                char guest[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                if (guest_str(c, pathva, guest, sizeof(guest)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                int e = guest_path_at(c, dirfd, guest, host, sizeof(host));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = secure_host_path(c, host, 0, real, sizeof(real));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                int r = unlinkat(AT_FDCWD, real, flags);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 82 || nr == 264) { /* rename / renameat */
                int olddir = (nr == 264) ? (int)reg(c, 7) : AT_FDCWD;
                int newdir = (nr == 264) ? (int)reg(c, 2) : AT_FDCWD;
                uint64_t oldva = (nr == 264) ? reg(c, 6) : reg(c, 7);
                uint64_t newva = (nr == 264) ? reg(c, 10) : reg(c, 6);
                char g1[PATH_MAX], g2[PATH_MAX], h1[PATH_MAX], h2[PATH_MAX], r1[PATH_MAX], r2[PATH_MAX];
                if (guest_str(c, oldva, g1, sizeof(g1)) != 0 || guest_str(c, newva, g2, sizeof(g2)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                int e = guest_path_at(c, olddir, g1, h1, sizeof(h1));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = guest_path_at(c, newdir, g2, h2, sizeof(h2));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = secure_host_path(c, h1, 0, r1, sizeof(r1));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = secure_host_path(c, h2, 0, r2, sizeof(r2));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                int r = rename(r1, r2);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 80) { /* chdir */
                uint64_t pathva = reg(c, 7);
                char name[PATH_MAX], joined[PATH_MAX], guest[PATH_MAX], host[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (name[0] == '/') {
                    if (strlen(name) >= sizeof(joined)) { set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0; }
                    snprintf(joined, sizeof(joined), "%s", name);
                } else {
                    size_t cl = strlen(c->cwd), nl = strlen(name);
                    if (cl + 1 + nl >= sizeof(joined)) { set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0; }
                    memcpy(joined, c->cwd, cl);
                    joined[cl] = '/';
                    memcpy(joined + cl + 1, name, nl + 1);
                }
                int e = guest_abs(joined, guest, sizeof(guest));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                e = guest_path(c, guest, host, sizeof(host));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                char real[PATH_MAX];
                e = secure_host_path(c, host, 1, real, sizeof(real));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                struct stat st;
                if (stat(real, &st) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                if (!S_ISDIR(st.st_mode)) { set_reg(c, 0, (uint64_t)-ENOTDIR); return 0; }
                snprintf(c->cwd, sizeof(c->cwd), "%s", guest);
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 81) { /* fchdir */
                int gfd = (int)reg(c, 7);
                int hfd = guest_fd(c, gfd);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                const char *hp = c->fdpath[gfd];
                size_t rl = strlen(c->root);
                if (!under_root(c, hp)) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                char guest[PATH_MAX];
                if (strlen(hp) == rl) snprintf(guest, sizeof(guest), "/");
                else snprintf(guest, sizeof(guest), "%s", hp + rl);
                struct stat st;
                if (fstat(hfd, &st) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                if (!S_ISDIR(st.st_mode)) { set_reg(c, 0, (uint64_t)-ENOTDIR); return 0; }
                snprintf(c->cwd, sizeof(c->cwd), "%s", guest);
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 79) { /* getcwd */
                uint64_t buf = reg(c, 7), size = reg(c, 6);
                size_t n = strlen(c->cwd);
                if (size < n + 1) { set_reg(c, 0, (uint64_t)-ERANGE); return 0; }
                uint8_t *p = guest_ptr(c, buf, size);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                memcpy(p, c->cwd, n + 1);
                set_reg(c, 0, n);
                return 0;
            }
            if (nr == 332) { /* statx */
                int dirfd = (int)reg(c, 7);
                uint64_t pathva = reg(c, 6), flags = reg(c, 2), bufva = reg(c, 8);
                char guest[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                if (guest_str(c, pathva, guest, sizeof(guest)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                int follow = (flags & AT_SYMLINK_NOFOLLOW) ? 0 : 1;
                struct stat st;
                if ((flags & AT_EMPTY_PATH) && guest[0] == 0) {
                    if (dirfd < 0 || dirfd >= 16 || !c->fdpath[dirfd][0]) {
                        set_reg(c, 0, (uint64_t)-EBADF); return 0;
                    }
                    snprintf(real, sizeof(real), "%s", c->fdpath[dirfd]);
                    if (stat(real, &st) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                } else {
                    int e = guest_path_at(c, dirfd, guest, host, sizeof(host));
                    if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                    e = secure_host_path(c, host, follow, real, sizeof(real));
                    if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                    if ((follow ? stat(real, &st) : lstat(real, &st)) < 0) {
                        set_reg(c, 0, (uint64_t)-errno); return 0;
                    }
                }
                uint8_t *p = guest_ptr(c, bufva, 256);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                memset(p, 0, 256);
                sb_put32(p, 0, 0x7ff); /* STATX_BASIC_STATS */
                sb_put32(p, 4, (uint32_t)st.st_blksize);
                sb_put32(p, 16, (uint32_t)st.st_nlink);
                sb_put32(p, 20, (uint32_t)st.st_uid);
                sb_put32(p, 24, (uint32_t)st.st_gid);
                sb_put16(p, 28, (uint16_t)st.st_mode);
                sb_put64(p, 32, (uint64_t)st.st_ino);
                sb_put64(p, 40, (uint64_t)st.st_size);
                sb_put64(p, 48, (uint64_t)st.st_blocks);
                sb_time(p, 64, &st.st_atim);
                sb_time(p, 96, &st.st_ctim);
                sb_time(p, 112, &st.st_mtim);
                sb_put32(p, 128, (uint32_t)major(st.st_rdev));
                sb_put32(p, 132, (uint32_t)minor(st.st_rdev));
                sb_put32(p, 136, (uint32_t)major(st.st_dev));
                sb_put32(p, 140, (uint32_t)minor(st.st_dev));
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 21 || nr == 269 || nr == 439) { /* access / faccessat / faccessat2 */
                int dirfd = (nr == 21) ? AT_FDCWD : (int)reg(c, 7);
                uint64_t pathva = (nr == 21) ? reg(c, 7) : reg(c, 6);
                int mode = (int)((nr == 21) ? reg(c, 6) : reg(c, 2));
                int flags = (nr == 21) ? 0 : (int)reg(c, 10);
                char guest[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                if (guest_str(c, pathva, guest, sizeof(guest)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                int e = guest_path_at(c, dirfd, guest, host, sizeof(host));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                int follow = (flags & AT_SYMLINK_NOFOLLOW) ? 0 : 1;
                e = secure_host_path(c, host, follow, real, sizeof(real));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                int r = faccessat(AT_FDCWD, real, mode, flags);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 318) { /* getrandom */
                uint64_t buf = reg(c, 7), len = reg(c, 6), flags = reg(c, 2);
                if (len == 0) { set_reg(c, 0, 0); return 0; }
                uint8_t *p = guest_ptr(c, buf, len);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                long r = syscall(SYS_getrandom, p, len, flags);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : (uint64_t)r);
                return 0;
            }
            if (nr == 228) { /* clock_gettime */
                int clk = (int)reg(c, 7);
                uint64_t tp = reg(c, 6);
                uint8_t *p = guest_ptr(c, tp, 16);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct timespec ts;
                if (clock_gettime(clk, &ts) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                memcpy(p, &ts, 16);
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 96) { /* gettimeofday */
                uint64_t tv = reg(c, 7);
                uint8_t *p = guest_ptr(c, tv, 16);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct timeval t;
                if (gettimeofday(&t, NULL) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                memcpy(p, &t, 16);
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 201) { /* time */
                uint64_t loc = reg(c, 7);
                time_t t = time(NULL);
                if (loc) {
                    uint8_t *p = guest_ptr(c, loc, 8);
                    if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                    memcpy(p, &t, 8);
                }
                set_reg(c, 0, (uint64_t)t);
                return 0;
            }
            if (nr == 24) { set_reg(c, 0, 0); return 0; } /* sched_yield */
            if (nr == 3) { /* close */
                int gfd = (int)reg(c, 7);
                int hfd = guest_fd(c, gfd);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                int r = close(hfd);
                c->fds[gfd] = -1;
                c->fdpath[gfd][0] = 0;
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 8) { /* lseek */
                int gfd = (int)reg(c, 7);
                int hfd = guest_fd(c, gfd);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                off_t r = lseek(hfd, (off_t)(int64_t)reg(c, 6), (int)reg(c, 2));
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : (uint64_t)r);
                return 0;
            }
            if (nr == 0) { /* read */
                uint64_t fd = reg(c, 7), buf = reg(c, 6), len = reg(c, 2);
                uint8_t *p = guest_ptr(c, buf, len);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                int hfd = guest_fd(c, (int)fd);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                ssize_t n = read(hfd, p, (size_t)len);
                set_reg(c, 0, n < 0 ? (uint64_t)-errno : (uint64_t)n);
                return 0;
            }
            if (nr == 89 || nr == 267) { /* readlink / readlinkat */
                int dirfd = (nr == 267) ? (int)reg(c, 7) : AT_FDCWD;
                uint64_t pathva = (nr == 267) ? reg(c, 6) : reg(c, 7);
                uint64_t bufva = (nr == 267) ? reg(c, 2) : reg(c, 6);
                uint64_t len = (nr == 267) ? reg(c, 10) : reg(c, 2);
                char name[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                uint8_t *p = guest_ptr(c, bufva, len);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                int r = readlink_guest(c, dirfd, name, p, (size_t)len);
                set_reg(c, 0, (uint64_t)(int64_t)r);
                return 0;
            }
            if (nr == 4 || nr == 6) { /* stat / lstat */
                uint64_t pathva = reg(c, 7), stva = reg(c, 6);
                char name[PATH_MAX], host[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (guest_path_at(c, AT_FDCWD, name, host, sizeof(host)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                }
                uint8_t *p = guest_ptr(c, stva, sizeof(struct stat));
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                char real[PATH_MAX];
                int se = secure_host_path(c, host, (nr == 6) ? 0 : 1, real, sizeof(real));
                if (se != 0) { set_reg(c, 0, (uint64_t)se); return 0; }
                struct stat st;
                int r = (nr == 6) ? lstat(real, &st) : stat(real, &st);
                if (r < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                memcpy(p, &st, sizeof(st));
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 5) { /* fstat */
                int gfd = (int)reg(c, 7);
                int hfd = guest_fd(c, gfd);
                uint64_t stva = reg(c, 6);
                uint8_t *p = guest_ptr(c, stva, sizeof(struct stat));
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct stat st;
                if (fstat(hfd, &st) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                memcpy(p, &st, sizeof(st));
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 137 || nr == 138) { /* statfs / fstatfs */
                struct statfs hs;
                int hfd = -1;
                if (nr == 138) {
                    hfd = guest_fd(c, (int)reg(c, 7));
                    if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                    if (fstatfs(hfd, &hs) != 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                } else {
                    uint64_t pathva = reg(c, 7);
                    char gp[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                    if (guest_str(c, pathva, gp, sizeof(gp)) != 0 ||
                        guest_path(c, gp, host, sizeof(host)) != 0 ||
                        secure_host_path(c, host, 1, real, sizeof(real)) != 0) {
                        set_reg(c, 0, (uint64_t)-EFAULT); return 0;
                    }
                    if (statfs(real, &hs) != 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                }
                uint8_t *out = guest_ptr(c, reg(c, 6), 120);
                if (!out) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                memset(out, 0, 120);
                uint64_t v;
                v = (uint64_t)hs.f_type; memcpy(out + 0, &v, 8);
                v = (uint64_t)hs.f_bsize; memcpy(out + 8, &v, 8);
                v = (uint64_t)hs.f_blocks; memcpy(out + 16, &v, 8);
                v = (uint64_t)hs.f_bfree; memcpy(out + 24, &v, 8);
                v = (uint64_t)hs.f_bavail; memcpy(out + 32, &v, 8);
                v = (uint64_t)hs.f_files; memcpy(out + 40, &v, 8);
                v = (uint64_t)hs.f_ffree; memcpy(out + 48, &v, 8);
                memcpy(out + 56, &hs.f_fsid, 8);
                v = (uint64_t)hs.f_namelen; memcpy(out + 64, &v, 8);
                v = (uint64_t)hs.f_frsize; memcpy(out + 72, &v, 8);
                v = (uint64_t)hs.f_flags; memcpy(out + 80, &v, 8);
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 262) { /* newfstatat */
                int dirfd = (int)reg(c, 7);
                uint64_t pathva = reg(c, 6), stva = reg(c, 2);
                int flags = (int)reg(c, 10);
                char name[PATH_MAX], host[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                uint8_t *p = guest_ptr(c, stva, sizeof(struct stat));
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct stat st;
                if (!name[0] && (flags & AT_EMPTY_PATH)) {
                    int hfd = guest_fd(c, dirfd);
                    if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                    if (fstat(hfd, &st) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                } else {
                    int e = guest_path_at(c, dirfd, name, host, sizeof(host));
                    if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                    int hflags = flags & (AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH);
                    char real[PATH_MAX];
                    int se = secure_host_path(c, host, (hflags & AT_SYMLINK_NOFOLLOW) ? 0 : 1,
                                              real, sizeof(real));
                    if (se != 0) { set_reg(c, 0, (uint64_t)se); return 0; }
                    if (fstatat(AT_FDCWD, real, &st, hflags) < 0) {
                        set_reg(c, 0, (uint64_t)-errno); return 0;
                    }
                }
                memcpy(p, &st, sizeof(st));
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 217) { /* getdents64 */
                int gfd = (int)reg(c, 7);
                uint64_t buf = reg(c, 6), len = reg(c, 2);
                int hfd = guest_fd(c, gfd);
                uint8_t *p = guest_ptr(c, buf, len);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                long n = syscall(SYS_getdents64, hfd, p, (size_t)len);
                set_reg(c, 0, n < 0 ? (uint64_t)-errno : (uint64_t)n);
                return 0;
            }
            if (nr == 63) { /* uname */
                uint8_t *p = guest_ptr(c, reg(c, 7), sizeof(struct utsname));
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct utsname u;
                memset(&u, 0, sizeof(u));
                snprintf(u.sysname, sizeof(u.sysname), "Motoko");
                snprintf(u.nodename, sizeof(u.nodename), "motoko-native");
                snprintf(u.release, sizeof(u.release), "N2");
                snprintf(u.version, sizeof(u.version), "Motoko native runtime");
                snprintf(u.machine, sizeof(u.machine), "x86_64");
                memcpy(p, &u, sizeof(u));
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 102 || nr == 107) { set_reg(c, 0, 1000); return 0; } /* getuid/geteuid */
            if (nr == 104 || nr == 108) { set_reg(c, 0, 1000); return 0; } /* getgid/getegid */
            if (nr == 39) { set_reg(c, 0, 1); return 0; } /* getpid */
            if (nr == 110) { set_reg(c, 0, 0); return 0; } /* getppid */
            if (nr == 186) { set_reg(c, 0, 1); return 0; } /* gettid */
            if (nr == 9) { /* mmap: anonymous, private snapshot, or shared file */
                uint64_t addr = reg(c, 7), len = reg(c, 6);
                int prot = (int)reg(c, 2);
                int flags = (int)reg(c, 10);
                int gfd = (int)reg(c, 8);
                uint64_t off = reg(c, 9);
                (void)addr;
                if (len == 0) { set_reg(c, 0, (uint64_t)-EINVAL); return 0; }
                if (flags & MAP_FIXED) { set_reg(c, 0, (uint64_t)-ENOTSUP); return 0; }
                int shared = !!(flags & MAP_SHARED);
                if (shared && (flags & MAP_ANONYMOUS)) { set_reg(c, 0, (uint64_t)-ENOTSUP); return 0; }
                uint64_t rounded = (len + 4095ULL) & ~4095ULL;
                if (rounded < len || rounded > (64ULL << 20)) {
                    set_reg(c, 0, (uint64_t)-ENOMEM); return 0;
                }
                if (off & 4095ULL) { set_reg(c, 0, (uint64_t)-EINVAL); return 0; }
                int hfd = -1;
                if (!(flags & MAP_ANONYMOUS)) {
                    hfd = guest_fd(c, gfd);
                    if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                }
                if (c->nvma >= 32) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                if (c->map_top + rounded < c->map_top) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                uint64_t base = c->map_top;
                uint8_t *host;
                if (shared) {
                    host = mmap(NULL, rounded, prot, MAP_SHARED, hfd, (off_t)off);
                    if (host == MAP_FAILED) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                } else {
                    host = mmap(NULL, rounded, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                    if (host == MAP_FAILED) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                    if (hfd >= 0) {
                        size_t done = 0;
                        while (done < rounded) {
                            ssize_t n = pread(hfd, host + done, rounded - done, (off_t)(off + done));
                            if (n < 0) {
                                munmap(host, rounded);
                                set_reg(c, 0, (uint64_t)-errno);
                                return 0;
                            }
                            if (n == 0) break; /* short file: anonymous tail stays zero */
                            done += (size_t)n;
                        }
                    }
                }
                c->vmas[c->nvma].base = base;
                c->vmas[c->nvma].size = rounded;
                c->vmas[c->nvma].host = host;
                c->vmas[c->nvma].shared = shared;
                c->vmas[c->nvma].prot = prot;
                c->nvma++;
                c->map_top += rounded;
                set_reg(c, 0, base);
                return 0;
            }
            if (nr == 11) { /* munmap: exact VMA only */
                uint64_t addr = reg(c, 7), len = reg(c, 6);
                for (int i = 0; i < c->nvma; i++) {
                    if (c->vmas[i].base == addr && len == c->vmas[i].size) {
                        munmap(c->vmas[i].host, c->vmas[i].size);
                        c->vmas[i] = c->vmas[c->nvma - 1];
                        c->nvma--;
                        set_reg(c, 0, 0);
                        return 0;
                    }
                }
                set_reg(c, 0, (uint64_t)-EINVAL);
                return 0;
            }
            if (nr == 25) { /* mremap: anonymous/private resizing, MAYMOVE */
                uint64_t oldaddr = reg(c, 7), oldlen = reg(c, 6), newlen = reg(c, 2);
                int flags = (int)reg(c, 10);
                if (flags & (MREMAP_FIXED | MREMAP_DONTUNMAP)) { set_reg(c, 0, (uint64_t)-EINVAL); return 0; }
                uint64_t nr = (newlen + 4095ULL) & ~4095ULL;
                uint64_t orr = (oldlen + 4095ULL) & ~4095ULL;
                if (nr < newlen || nr > (64ULL << 20)) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                for (int i = 0; i < c->nvma; i++) {
                    guest_vma *v = &c->vmas[i];
                    if (v->base != oldaddr || v->size != orr) continue;
                    if (v->shared) { set_reg(c, 0, (uint64_t)-ENOTSUP); return 0; }
                    if (nr <= v->size) {
                        v->size = nr;
                        set_reg(c, 0, oldaddr);
                        return 0;
                    }
                    if (!(flags & MREMAP_MAYMOVE)) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                    if (c->map_top + nr < c->map_top) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                    uint8_t *nh = mmap(NULL, nr, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                    if (nh == MAP_FAILED) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                    memcpy(nh, v->host, v->size);
                    uint64_t nb = c->map_top;
                    munmap(v->host, v->size);
                    v->host = nh;
                    v->base = nb;
                    v->size = nr;
                    c->map_top += nr;
                    set_reg(c, 0, nb);
                    return 0;
                }
                set_reg(c, 0, (uint64_t)-EINVAL);
                return 0;
            }
            if (nr == 26) { /* msync */
                uint64_t addr = reg(c, 7), len = reg(c, 6);
                int flags = (int)reg(c, 2);
                for (int i = 0; i < c->nvma; i++) {
                    guest_vma *v = &c->vmas[i];
                    if (v->base == addr && (len == 0 || len == v->size)) {
                        if (!v->shared) { set_reg(c, 0, 0); return 0; }
                        int r = msync(v->host, len ? len : v->size, flags);
                        set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                        return 0;
                    }
                }
                set_reg(c, 0, (uint64_t)-EINVAL);
                return 0;
            }
            if (nr == 28) { set_reg(c, 0, 0); return 0; } /* madvise */
            if (nr == 10) { set_reg(c, 0, 0); return 0; } /* mprotect */
            if (nr == 12) { /* brk */
                uint64_t req = reg(c, 7);
                if (req == 0) { set_reg(c, 0, c->heap_cur); return 0; }
                if (req < c->heap_base || req > c->heap_base + c->heap_size) {
                    set_reg(c, 0, c->heap_cur);
                    return 0;
                }
                c->heap_cur = req;
                set_reg(c, 0, req);
                return 0;
            }
            if (nr == 158) { /* arch_prctl */
                uint64_t code = reg(c, 7), addr = reg(c, 6);
                if (code == 0x1002) { c->fs_base = addr; set_reg(c, 0, 0); return 0; }
                if (code == 0x1003) {
                    uint8_t *p = guest_ptr(c, addr, 8);
                    if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                    memcpy(p, &c->fs_base, 8);
                    set_reg(c, 0, 0);
                    return 0;
                }
                set_reg(c, 0, (uint64_t)-EINVAL);
                return 0;
            }
            if (nr == 20) { /* writev */
                int fd = (int)reg(c, 7);
                uint64_t iov = reg(c, 6), cnt = reg(c, 2);
                uint64_t total = 0;
                for (uint64_t i = 0; i < cnt; i++) {
                    uint8_t *q = guest_ptr(c, iov + i * 16, 16);
                    if (!q) break;
                    uint64_t base, len;
                    memcpy(&base, q, 8);
                    memcpy(&len, q + 8, 8);
                    uint8_t *p = guest_ptr(c, base, len);
                    if (!p) break;
                    int hfd = guest_fd(c, fd);
                    if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                    ssize_t n = write(hfd, p, (size_t)len);
                    if (n < 0) { if (total) break; set_reg(c, 0, (uint64_t)-errno); return 0; }
                    total += (uint64_t)n;
                    if ((uint64_t)n < len) break;
                }
                set_reg(c, 0, total);
                return 0;
            }
            if (nr == 16) { set_reg(c, 0, (uint64_t)-ENOTTY); return 0; } /* ioctl */
            if (nr == 202) {
                if (getenv("MINI_DEBUG")) fprintf(stderr, "futex at=%#llx u=%#llx op=%d val=%d lock=%d\n",
                    (unsigned long long)c->rip, (unsigned long long)reg(c,7), (int)reg(c,6), (int)reg(c,2),
                    (int)read32(c, reg(c,7)));
                if ((reg(c, 6) & 0x7f) == 0) {
                    uint8_t *p = guest_ptr(c, reg(c, 7), 4);
                    if (p) { uint32_t z = 0; memcpy(p, &z, 4); }
                    set_reg(c, 0, (uint64_t)-EAGAIN);
                } else {
                    set_reg(c, 0, 0);
                }
                return 0;
            } /* futex: single-threaded */
            if (nr == 218) { set_reg(c, 0, 1); return 0; } /* set_tid_address */
            if (nr == 273) { set_reg(c, 0, 0); return 0; } /* set_robust_list */
            if (nr == 334) { set_reg(c, 0, (uint64_t)-ENOSYS); return 0; } /* rseq */
            if (nr == 60 || nr == 231) {
                c->exit_code = (int)reg(c, 7);
                return 1;
            }
            fprintf(stderr, "mini: unimplemented syscall %llu\n",
                    (unsigned long long)nr);
            return 127;
        }
        if (op2 == 0xa3 || op2 == 0xb3 || op2 == 0xab || op2 == 0xbb) { /* bt/btr/bts/btc */
            operand o = decode_modrm(c, rex);
            uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
            int bits = (rex & 8) ? 64 : 32;
            uint64_t bit = reg(c, o.reg) & (bits - 1);
            c->cf = (v >> bit) & 1;
            if (op2 == 0xb3) v &= ~(1ULL << bit);
            if (op2 == 0xab) v |= (1ULL << bit);
            if (op2 == 0xbb) v ^= (1ULL << bit);
            if (op2 != 0xa3) {
                if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
                else if (rex & 8) write64(c, o.addr, v); else write32(c, o.addr, (uint32_t)v);
            }
            return 0;
        }
        if (op2 >= 0x80 && op2 <= 0x8f) { /* near conditional jumps rel32 */
            int32_t rel = (int32_t)fetch32(c, c->rip);
            c->rip += 4;
            int take;
            switch (op2) {
            case 0x80: take = c->of; break;
            case 0x81: take = !c->of; break;
            case 0x82: take = c->cf; break;
            case 0x83: take = !c->cf; break;
            case 0x84: take = c->zf; break;
            case 0x85: take = !c->zf; break;
            case 0x86: take = c->cf || c->zf; break;
            case 0x87: take = !c->cf && !c->zf; break;
            case 0x88: take = c->sf; break;
            case 0x89: take = !c->sf; break;
            case 0x8c: take = c->sf != c->of; break;
            case 0x8d: take = c->sf == c->of; break;
            case 0x8e: take = c->zf || (c->sf != c->of); break;
            case 0x8f: take = !c->zf && (c->sf == c->of); break;
            default: take = 0; break;
            }
            if (take) c->rip += (uint64_t)(int64_t)rel;
            return 0;
        }
        if (op2 >= 0x90 && op2 <= 0x9f) { /* setcc */
            operand o = decode_modrm(c, rex);
            int v;
            switch (op2) {
            case 0x90: v = c->of; break;
            case 0x91: v = !c->of; break;
            case 0x92: v = c->cf; break;
            case 0x93: v = !c->cf; break;
            case 0x94: v = c->zf; break;
            case 0x95: v = !c->zf; break;
            case 0x96: v = c->cf || c->zf; break;
            case 0x97: v = !c->cf && !c->zf; break;
            case 0x9c: v = c->sf != c->of; break;
            case 0x9d: v = c->sf == c->of; break;
            case 0x9e: v = c->zf || (c->sf != c->of); break;
            case 0x9f: v = !c->zf && (c->sf == c->of); break;
            default: v = 0; break;
            }
            v = v ? 1 : 0;
            if (o.is_reg) set_reg(c, o.rm, v);
            else { uint8_t *p = guest_ptr(c, o.addr, 1); if (!p) die("setcc outside guest"); *p = (uint8_t)v; }
            return 0;
        }
        if (op2 >= 0x40 && op2 <= 0x4f) { /* cmovcc */
            operand o = decode_modrm(c, rex);
            int take;
            switch (op2) {
            case 0x44: take = c->zf; break;
            case 0x45: take = !c->zf; break;
            case 0x42: take = c->cf; break;
            case 0x43: take = !c->cf; break;
            case 0x46: take = c->cf || c->zf; break;
            case 0x47: take = !c->cf && !c->zf; break;
            case 0x4c: take = c->sf != c->of; break;
            case 0x4d: take = c->sf == c->of; break;
            case 0x4e: take = c->zf || (c->sf != c->of); break;
            case 0x4f: take = !c->zf && (c->sf == c->of); break;
            default: take = 0; break;
            }
            if (take) {
                uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
                set_reg(c, o.reg, (rex & 8) ? v : (uint32_t)v);
            }
            return 0;
        }
        if (op2 == 0xaf) { /* imul r, r/m */
            operand o = decode_modrm(c, rex);
            uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
            uint64_t a = (uint64_t)((int64_t)reg(c, o.reg) * (int64_t)v);
            set_reg(c, o.reg, (rex & 8) ? a : (uint32_t)a);
            c->zf = (a == 0);
            c->sf = ((int64_t)a < 0);
            return 0;
        }
        if (op2 == 0xb1) { /* cmpxchg r/m, r */
            operand o = decode_modrm(c, rex);
            uint64_t src = reg(c, o.reg);
            uint64_t dst = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
            if (dst == reg(c, 0)) {
                if (o.is_reg) set_reg(c, o.rm, src); else write64(c, o.addr, src);
                c->zf = 1;
            } else {
                set_reg(c, 0, dst);
                c->zf = 0;
            }
            return 0;
        }
        if (op2 >= 0x82 && op2 <= 0x87) { /* near unsigned conditional */
            int32_t rel = (int32_t)fetch32(c, c->rip);
            c->rip += 4;
            int take;
            switch (op2) {
            case 0x82: take = c->cf; break;
            case 0x83: take = !c->cf; break;
            case 0x84: take = c->zf; break;
            case 0x85: take = !c->zf; break;
            case 0x86: take = c->cf || c->zf; break;
            case 0x87: take = !c->cf && !c->zf; break;
            default: take = 0; break;
            }
            if (take) c->rip += (uint64_t)(int64_t)rel;
            return 0;
        }
        if (op2 == 0xb6 || op2 == 0xbe) { /* movzx/movsx r64, r/m8 */
            operand o = decode_modrm(c, rex);
            uint8_t v = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
            set_reg(c, o.reg, (op2 == 0xbe)
                    ? (uint64_t)(int64_t)(int8_t)v : (uint64_t)v);
            return 0;
        }
        if (op2 == 0xb7 || op2 == 0xbf) { /* movzx/movsx r64, r/m16 */
            operand o = decode_modrm(c, rex);
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            set_reg(c, o.reg, (op2 == 0xbf)
                    ? (uint64_t)(int64_t)(int16_t)v : (uint64_t)v);
            return 0;
        }
        if (op2 == 0x1f) {
            uint8_t m = fetch8(c, c->rip++);
            if ((m & 0xc0) != 0xc0) {
                if ((m & 0x07) == 4) fetch8(c, c->rip++);
                int mod = (m >> 6) & 3;
                if (mod == 1) c->rip++;
                if (mod == 2) c->rip += 4;
            }
            return 0;
        }
        if (getenv("MINI_DEBUG")) fprintf(stderr, "mini: 0f %02x at %#llx\n", op2, (unsigned long long)(c->rip - 2));
        die("unsupported 0f opcode");
    }

    fprintf(stderr, "mini: unimplemented opcode %02x at %#llx\n", op, (unsigned long long)(c->rip - 1));
    return 127;
}

static uint64_t push_bytes(cpu *c, uint64_t top, const void *data, size_t len) {
    top -= len;
    uint8_t *p = guest_ptr(c, top, len);
    if (!p) die("string outside stack");
    memcpy(p, data, len);
    return top;
}

static uint64_t push_cstr(cpu *c, uint64_t top, const char *s) {
    return push_bytes(c, top, s, strlen(s) + 1);
}

static void build_stack(cpu *c, int argc, char **argv, const Elf64_Ehdr *eh,
                        uint64_t entry, uint64_t phdr) {
    extern char **environ;
    int envc = 0;
    while (environ && environ[envc]) envc++;
    c->stack_size = 1 << 20;
    c->stack = mmap(NULL, c->stack_size, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (c->stack == MAP_FAILED) die("stack mmap failed");
    c->stack_base = (uint64_t)c->stack;
    uint64_t top = c->stack_base + c->stack_size;

    uint64_t *argp = calloc((size_t)argc, sizeof(uint64_t));
    uint64_t *envp = calloc((size_t)(envc ? envc : 1), sizeof(uint64_t));
    if (!argp || !envp) die("oom");

    for (int i = 0; i < argc; i++) {
        top = push_cstr(c, top, argv[i]);
        argp[i] = top;
    }
    for (int i = 0; i < envc; i++) {
        top = push_cstr(c, top, environ[i]);
        envp[i] = top;
    }
    top = push_cstr(c, top, "x86_64");
    uint64_t platform = top;
    top = push_cstr(c, top, argv[0]);
    uint64_t execfn = top;
    unsigned char random[16];
    for (int i = 0; i < 16; i++) random[i] = (unsigned char)(0x4d + i);
    top = push_bytes(c, top, random, sizeof(random));
    uint64_t random_ptr = top;

    uint64_t aux[40];
    int auxc = 0;
#define AUX(k, v) do { aux[auxc++] = (uint64_t)(k); aux[auxc++] = (uint64_t)(v); } while (0)
    AUX(AT_PHDR, phdr);
    AUX(AT_PHENT, sizeof(Elf64_Phdr));
    AUX(AT_PHNUM, eh->e_phnum);
    AUX(AT_PAGESZ, 4096);
    AUX(AT_BASE, 0);
    AUX(AT_FLAGS, 0);
    AUX(AT_ENTRY, entry);
    AUX(AT_UID, getuid());
    AUX(AT_EUID, geteuid());
    AUX(AT_GID, getgid());
    AUX(AT_EGID, getegid());
    AUX(AT_SECURE, 0);
    AUX(AT_RANDOM, random_ptr);
    AUX(AT_EXECFN, execfn);
    AUX(AT_PLATFORM, platform);
    AUX(AT_HWCAP, 0);
    AUX(AT_CLKTCK, 100);
    AUX(AT_NULL, 0);
#undef AUX

    size_t words = 1 + (size_t)argc + 1 + (size_t)envc + 1 + (size_t)auxc;
    uint64_t sp = (top - words * sizeof(uint64_t)) & ~(uint64_t)15;
    uint64_t *q = (uint64_t *)guest_ptr(c, sp, words * sizeof(uint64_t));
    if (!q) die("vector outside stack");
    *q++ = (uint64_t)argc;
    for (int i = 0; i < argc; i++) *q++ = argp[i];
    *q++ = 0;
    for (int i = 0; i < envc; i++) *q++ = envp[i];
    *q++ = 0;
    for (int i = 0; i < auxc; i++) *q++ = aux[i];

    set_reg(c, 4, sp);
    free(argp);
    free(envp);
}

static void load(const char *path, int argc, char **argv) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { perror("open guest"); _exit(127); }
    Elf64_Ehdr eh;
    if (pread(fd, &eh, sizeof(eh), 0) != (ssize_t)sizeof(eh)) die("short ELF header");
    if (eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_machine != EM_X86_64) die("need x86_64 ELF64");
    if (eh.e_phnum == 0 || eh.e_phentsize != sizeof(Elf64_Phdr)) die("bad phdrs");

    Elf64_Phdr *ph = calloc(eh.e_phnum, sizeof(Elf64_Phdr));
    if (!ph) die("oom");
    if (pread(fd, ph, eh.e_phnum * sizeof(Elf64_Phdr), eh.e_phoff) !=
        (ssize_t)(eh.e_phnum * sizeof(Elf64_Phdr))) die("short phdrs");

    uint64_t lo = UINT64_MAX, hi = 0;
    for (int i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        uint64_t a = ph[i].p_vaddr & ~0xfffULL;
        uint64_t b = (ph[i].p_vaddr + ph[i].p_memsz + 0xfff) & ~0xfffULL;
        if (a < lo) lo = a;
        if (b > hi) hi = b;
    }
    if (hi <= lo) die("no PT_LOAD");

    uint64_t span = hi - lo;
    void *p = mmap((void *)lo, span, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (p == MAP_FAILED) { perror("mmap guest"); _exit(127); }

    cpu c = {0};
    for (int i = 0; i < 16; i++) { c.fds[i] = -1; c.fdpath[i][0] = 0; }
    c.fds[0] = 0; c.fds[1] = 1; c.fds[2] = 2;
    const char *root = getenv("MOTOKO_GUEST_ROOT");
    snprintf(c.root, sizeof(c.root), "%s", root && *root ? root : "/tmp/motoko-guest-root");
    size_t root_len = strlen(c.root);
    if (root_len > 1 && c.root[root_len - 1] == '/') c.root[root_len - 1] = 0;
    char real_root[PATH_MAX];
    if (realpath(c.root, real_root) != NULL) snprintf(c.root, sizeof(c.root), "%s", real_root);
    snprintf(c.cwd, sizeof(c.cwd), "/");
    c.map_top = 0x0000600000000000ULL;
    c.mem = p; c.base = lo; c.size = span; c.rip = eh.e_entry;
    for (int i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        uint64_t dst = ph[i].p_vaddr;
        if (ph[i].p_filesz) {
            ssize_t n = pread(fd, c.mem + (dst - lo), ph[i].p_filesz, ph[i].p_offset);
            if (n != (ssize_t)ph[i].p_filesz) die("short segment");
        }
        if (ph[i].p_memsz > ph[i].p_filesz)
            memset(c.mem + (dst - lo) + ph[i].p_filesz, 0, ph[i].p_memsz - ph[i].p_filesz);
    }
    close(fd);

    c.heap_size = 16 << 20;
    c.heap_base = 0x10000000ULL;
    c.heap = mmap((void *)c.heap_base, c.heap_size, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (c.heap == MAP_FAILED) die("heap mmap failed");
    c.heap_cur = c.heap_base;

    build_stack(&c, argc, argv, &eh, eh.e_entry, lo + eh.e_phoff);

    for (;;) {
        if (step(&c) != 0) break;
    }
    fprintf(stderr, "mini: guest exited %d\n", c.exit_code);
    _exit(c.exit_code);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: mini <static-x86_64-elf> [args...]\n");
        return 2;
    }
    load(argv[1], argc - 1, argv + 1);
    return 127;
}
