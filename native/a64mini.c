/*
 * Motoko native prototype N3.1: experimental AArch64 interpreter.
 *
 * This is a separate build-host lab backend. It loads a static ET_EXEC
 * AArch64 ELF, keeps guest addresses in a private arena, and dispatches
 * SVC instructions through Motoko's syscall entry. It is not a product
 * runtime and it is not Android-verified.
 */
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#ifdef MOTOKO_MK_BRIDGE
#include "mini.h"
#endif
#include "../kernel/host/host.h"

#define IMAGE_LIMIT (64ULL << 20)
#define STACK_SIZE  (1ULL << 20)

typedef struct {
    uint64_t x[31];
    uint64_t sp, pc;
    uint32_t nzcv;
    uint8_t v[32][16];
    uint64_t tpidr;
    uint64_t map_top;
    uint8_t *heap;
    uint64_t heap_base, heap_size, heap_cur;
    struct { uint64_t base, size; uint8_t *host; } maps[16];
    int nmaps;
    uint8_t *image;
    uint64_t image_base, image_size;
    uint8_t *stack;
    uint64_t stack_base;
    int exited;
    int exit_code;
#ifdef MOTOKO_MK_BRIDGE
    cpu mk;
    int bridge_ready;
#endif
} a64cpu;

static void die(const char *msg) {
    fprintf(stderr, "a64mini: %s\n", msg);
    exit(2);
}

static uint8_t *a64_guest_ptr(a64cpu *c, uint64_t va, uint64_t len) {
    if (va >= c->image_base && va + len >= va && va + len <= c->image_base + c->image_size)
        return c->image + (va - c->image_base);
    if (c->heap && va >= c->heap_base && va + len >= va && va + len <= c->heap_base + c->heap_size)
        return c->heap + (va - c->heap_base);
    for (int i = 0; i < c->nmaps; i++) {
        if (va >= c->maps[i].base && va + len >= va && va + len <= c->maps[i].base + c->maps[i].size)
            return c->maps[i].host + (va - c->maps[i].base);
    }
    if (va >= c->stack_base && va + len >= va && va + len <= c->stack_base + STACK_SIZE)
        return c->stack + (va - c->stack_base);
    return NULL;
}

static uint32_t a64_fetch32(a64cpu *c, uint64_t va) {
    uint8_t *p = a64_guest_ptr(c, va, 4);
    if (!p) die("fetch outside guest image");
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static uint64_t a64_fetch64(a64cpu *c, uint64_t va) {
    uint8_t *p = a64_guest_ptr(c, va, 8);
    if (!p) die("load outside guest image");
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

static void a64_store64(a64cpu *c, uint64_t va, uint64_t v) {
    uint8_t *p = a64_guest_ptr(c, va, 8);
    if (!p) die("store outside guest image");
    memcpy(p, &v, 8);
}

static int a64_guest_str(a64cpu *c, uint64_t va, char *out, size_t cap) {
    for (size_t i = 0; i < cap; i++) {
        uint8_t *p = a64_guest_ptr(c, va + i, 1);
        if (!p) return -1;
        out[i] = (char)*p;
        if (!out[i]) return 0;
    }
    return -1;
}

static int under_root(const char *root, const char *path) {
    size_t n = strlen(root);
    return strncmp(path, root, n) == 0 && (path[n] == '/' || path[n] == 0);
}

/* Normalize an absolute guest path and resolve it under MOTOKO_GUEST_ROOT. */
static int guest_path_host(const char *guest, char *out, size_t cap, int follow) {
    const char *root = getenv("MOTOKO_GUEST_ROOT");
    if (!root) root = "/tmp/motoko-guest-root";
    if (guest[0] != '/') return -ENOENT;
    char norm[PATH_MAX];
    size_t used = 0;
    norm[used++] = '/';
    const char *p = guest;
    while (*p) {
        while (*p == '/') p++;
        const char *q = p;
        while (*q && *q != '/') q++;
        size_t n = (size_t)(q - p);
        if (n == 0) break;
        if (n == 1 && p[0] == '.') { p = q; continue; }
        if (n == 2 && p[0] == '.' && p[1] == '.') {
            if (used > 1) {
                if (norm[used - 1] == '/') used--;
                while (used > 1 && norm[used - 1] != '/') used--;
            }
            p = q; continue;
        }
        if (used > 1 && norm[used - 1] != '/') norm[used++] = '/';
        if (used + n >= sizeof(norm)) return -ENAMETOOLONG;
        memcpy(norm + used, p, n); used += n;
        p = q;
    }
    if (used == 0) norm[used++] = '/';
    norm[used] = 0;
    char host[PATH_MAX];
    if (snprintf(host, sizeof(host), "%s%s", root, norm) >= (int)sizeof(host)) return -ENAMETOOLONG;
    char real[PATH_MAX];
    if (realpath(host, real) != NULL) {
        if (!under_root(root, real)) return -EACCES;
        if (strlen(real) >= cap) return -ENAMETOOLONG;
        strcpy(out, real);
        return 0;
    }
    if (follow) { /* target does not exist: verify the parent */
        char parent[PATH_MAX];
        snprintf(parent, sizeof(parent), "%s", host);
        char *slash = strrchr(parent, '/');
        if (!slash || slash == parent) snprintf(parent, sizeof(parent), "%s", root);
        else *slash = 0;
        if (realpath(parent, real) == NULL || !under_root(root, real)) return -EACCES;
        if (strlen(host) >= cap) return -ENAMETOOLONG;
        strcpy(out, host);
        return 0;
    }
    return -ENOENT;
}

static uint64_t sx(uint64_t v, int bits) {
    uint64_t m = 1ULL << (bits - 1);
    v &= (bits == 64) ? ~0ULL : ((1ULL << bits) - 1);
    return (v ^ m) - m;
}

static int load_elf(a64cpu *c, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror("open elf"); return -1; }
    Elf64_Ehdr eh;
    if (fread(&eh, sizeof(eh), 1, f) != 1) { fclose(f); return -1; }
    if (memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 || eh.e_ident[EI_CLASS] != ELFCLASS64 ||
        eh.e_ident[EI_DATA] != ELFDATA2LSB || eh.e_type != ET_EXEC ||
        eh.e_machine != EM_AARCH64) {
        fprintf(stderr, "a64mini: expected a static little-endian ET_EXEC AArch64 ELF\n");
        fclose(f); return -1;
    }
    uint64_t lo = UINT64_MAX, hi = 0;
    Elf64_Phdr ph;
    for (int i = 0; i < eh.e_phnum; i++) {
        if (fseek(f, (long)(eh.e_phoff + (uint64_t)i * eh.e_phentsize), SEEK_SET) != 0 ||
            fread(&ph, sizeof(ph), 1, f) != 1) { fclose(f); return -1; }
        if (ph.p_type != PT_LOAD || ph.p_memsz == 0) continue;
        if (ph.p_vaddr < lo) lo = ph.p_vaddr;
        if (ph.p_vaddr + ph.p_memsz > hi) hi = ph.p_vaddr + ph.p_memsz;
    }
    fclose(f);
    if (lo == UINT64_MAX || hi <= lo || hi - lo > IMAGE_LIMIT) {
        fprintf(stderr, "a64mini: bad load range\n"); return -1;
    }
    c->image_base = lo & ~0xfffULL;
    c->image_size = (hi - c->image_base + 0xfffULL) & ~0xfffULL;
    c->image = mmap(NULL, c->image_size, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (c->image == MAP_FAILED) { perror("mmap image"); return -1; }
    memset(c->image, 0, c->image_size);

    f = fopen(path, "rb");
    if (!f) { perror("reopen elf"); return -1; }
    for (int i = 0; i < eh.e_phnum; i++) {
        if (fseek(f, (long)(eh.e_phoff + (uint64_t)i * eh.e_phentsize), SEEK_SET) != 0 ||
            fread(&ph, sizeof(ph), 1, f) != 1) { fclose(f); return -1; }
        if (ph.p_type != PT_LOAD || ph.p_filesz == 0) continue;
        if (ph.p_filesz > ph.p_memsz) { fclose(f); return -1; }
        uint8_t *dst = c->image + (ph.p_vaddr - c->image_base);
        if (fseek(f, (long)ph.p_offset, SEEK_SET) != 0 || fread(dst, 1, ph.p_filesz, f) != ph.p_filesz) {
            fclose(f); return -1;
        }
    }
    fclose(f);
    c->pc = eh.e_entry;
    c->stack = mmap(NULL, STACK_SIZE, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (c->stack == MAP_FAILED) { perror("mmap stack"); return -1; }
    c->map_top = 0x00007ffffe000000ULL;
    c->heap_base = 0x00007ffffd000000ULL;
    c->heap_size = 8ULL << 20;
    c->heap_cur = c->heap_base;
    c->heap = mmap(NULL, c->heap_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (c->heap == MAP_FAILED) c->heap = NULL;
    c->stack_base = 0x00007fffff000000ULL;
    c->sp = c->stack_base + STACK_SIZE - 128;
    memset(c->stack, 0, STACK_SIZE);
    /* Linux-shaped initial stack: argc=1, argv[0]=NULL, argv[1]=NULL, envp[0]=NULL. */
    uint64_t *st = (uint64_t *)(c->stack + STACK_SIZE - 128);
    st[0] = 1;      /* argc */
    st[1] = 0;      /* argv[0] */
    st[2] = 0;      /* argv[1] */
    st[3] = 0;      /* envp[0] */
    st[4] = 6;      /* AT_PAGESZ */
    st[5] = 4096;
    st[6] = 0;      /* AT_NULL */
    st[7] = 0;
    return 0;
}

static int guest_write(a64cpu *c, int fd, uint64_t va, uint64_t len) {
    uint8_t *p = a64_guest_ptr(c, va, len);
    if (!p) return -EFAULT;
    ssize_t n = write(fd, p, (size_t)len);
    return n < 0 ? -errno : (int)n;
}

static int guest_read(a64cpu *c, int fd, uint64_t va, uint64_t len) {
    uint8_t *p = a64_guest_ptr(c, va, len);
    if (!p) return -EFAULT;
    ssize_t n = read(fd, p, (size_t)len);
    return n < 0 ? -errno : (int)n;
}

#ifdef MOTOKO_MK_BRIDGE
/* Map an AArch64 generic syscall to the x86_64 number used by mk.
 * Only calls whose data layout is identical are bridged.  struct stat,
 * statx, mmap and brk stay on the AArch64 path until their layouts are
 * translated explicitly. */
static uint64_t mk_nr(uint64_t nr) {
    switch (nr) {
    case 63: return 0;    /* read */
    case 64: return 1;    /* write */
    case 56: return 257;  /* openat */
    case 57: return 3;    /* close */
    case 49: return 80;   /* chdir */
    case 50: return 81;   /* fchdir */
    case 17: return 79;   /* getcwd */
    case 34: return 258;  /* mkdirat */
    case 35: return 263;  /* unlinkat */
    case 38: return 264;  /* renameat */
    case 48: return 269;  /* faccessat */
    case 61: return 217;  /* getdents64 */
    case 62: return 8;    /* lseek */
    case 25: return 72;   /* fcntl */
    case 23: return 32;   /* dup */
    case 24: return 292;  /* dup3 */
    case 59: return 293;  /* pipe2 */
    case 93: return 60;   /* exit */
    case 94: return 231;  /* exit_group */
    case 113: return 228; /* clock_gettime */
    case 160: return 63;  /* uname */
    case 169: return 96;  /* gettimeofday */
    case 172: return 39;  /* getpid */
    case 173: return 110; /* getppid */
    case 178: return 186; /* gettid */
    case 278: return 318; /* getrandom */
    default: return UINT64_MAX;
    }
}

static void mk_init(a64cpu *c) {
    if (c->bridge_ready) return;
    memset(&c->mk, 0, sizeof(c->mk));
    for (int i = 0; i < 16; i++) c->mk.fds[i] = -1;
    c->mk.fds[0] = 0; c->mk.fds[1] = 1; c->mk.fds[2] = 2;
    const char *root = getenv("MOTOKO_GUEST_ROOT");
    snprintf(c->mk.root, sizeof(c->mk.root), "%s",
             root && *root ? root : "/tmp/motoko-guest-root");
    char real[PATH_MAX];
    if (realpath(c->mk.root, real) != NULL)
        snprintf(c->mk.root, sizeof(c->mk.root), "%s", real);
    snprintf(c->mk.cwd, sizeof(c->mk.cwd), "/");
    c->bridge_ready = 1;
}

static void mk_sync_in(a64cpu *c, uint64_t nr) {
    cpu *k = &c->mk;
    k->r[0] = nr;
    k->r[7] = c->x[0]; k->r[6] = c->x[1]; k->r[2] = c->x[2];
    k->r[10] = c->x[3]; k->r[8] = c->x[4]; k->r[9] = c->x[5];
    k->mem = c->image; k->base = c->image_base; k->size = c->image_size;
    k->stack = c->stack; k->stack_base = c->stack_base; k->stack_size = STACK_SIZE;
    k->heap = c->heap; k->heap_base = c->heap_base;
    k->heap_size = c->heap_size; k->heap_cur = c->heap_cur;
    k->nvma = 0;
    for (int i = 0; i < c->nmaps && k->nvma < 32; i++) {
        k->vmas[k->nvma].base = c->maps[i].base;
        k->vmas[k->nvma].size = c->maps[i].size;
        k->vmas[k->nvma].host = c->maps[i].host;
        k->vmas[k->nvma].shared = 0;
        k->vmas[k->nvma].prot = 0;
        k->nvma++;
    }
}

int mk_stat_path(cpu *c, int dirfd, const char *name, int flags,
                 struct stat *out);
int mk_fstat_fd(cpu *c, int gfd, struct stat *out);

static void a64_stat_put(uint8_t *p, const struct stat *st) {
    memset(p, 0, 128);
#define PUT64(off, v) do { uint64_t _v = (uint64_t)(v); memcpy(p + (off), &_v, 8); } while (0)
#define PUT32(off, v) do { uint32_t _v = (uint32_t)(v); memcpy(p + (off), &_v, 4); } while (0)
    PUT64(0, st->st_dev);
    PUT64(8, st->st_ino);
    PUT32(16, st->st_mode);
    PUT32(20, st->st_nlink);
    PUT32(24, st->st_uid);
    PUT32(28, st->st_gid);
    PUT64(32, st->st_rdev);
    PUT64(48, st->st_size);
    PUT32(56, st->st_blksize);
    PUT64(64, st->st_blocks);
    PUT64(72, st->st_atim.tv_sec); PUT64(80, st->st_atim.tv_nsec);
    PUT64(88, st->st_mtim.tv_sec); PUT64(96, st->st_mtim.tv_nsec);
    PUT64(104, st->st_ctim.tv_sec); PUT64(112, st->st_ctim.tv_nsec);
#undef PUT64
#undef PUT32
}

static int mk_stat_call(a64cpu *c, uint64_t nr) {
    mk_init(c);
    struct stat st;
    uint8_t *p;
    int e;
    if (nr == 79) { /* newfstatat */
        char name[PATH_MAX];
        if (a64_guest_str(c, c->x[1], name, sizeof(name)) != 0) {
            c->x[0] = (uint64_t)-ENAMETOOLONG; return 0;
        }
        e = mk_stat_path(&c->mk, (int)c->x[0], name, (int)c->x[3], &st);
        p = a64_guest_ptr(c, c->x[2], 128);
    } else { /* fstat */
        e = mk_fstat_fd(&c->mk, (int)c->x[0], &st);
        p = a64_guest_ptr(c, c->x[1], 128);
    }
    if (e != 0) { c->x[0] = (uint64_t)e; return 0; }
    if (!p) { c->x[0] = (uint64_t)-EFAULT; return 0; }
    a64_stat_put(p, &st);
    c->x[0] = 0;
    return 0;
}

static int mk_call(a64cpu *c, uint64_t nr) {
    mk_init(c);
    mk_sync_in(c, mk_nr(nr));
    int r = mk_syscall(&c->mk);
    c->x[0] = c->mk.r[0];
    if (nr == 93 || nr == 94) {
        c->exit_code = (int)c->mk.exit_code;
        c->exited = 1;
    }
    return r;
}

#endif

static int do_syscall(a64cpu *c) {
    uint64_t nr = c->x[8];
#ifdef MOTOKO_MK_BRIDGE
    if (nr == 79 || nr == 80) return mk_stat_call(c, nr);
    uint64_t bridged = mk_nr(nr);
    if (bridged != UINT64_MAX) return mk_call(c, nr);
#endif
    switch (nr) {
    case 500: { /* same Motoko host ABI as x86_64 mk */
        int op = (int)c->x[0];
        char req[256];
        if (a64_guest_str(c, c->x[1], req, sizeof(req)) != 0) {
            c->x[0] = (uint64_t)-ENAMETOOLONG; return 0;
        }
        uint64_t cap = c->x[3];
        if (cap > 4096) cap = 4096;
        if (cap == 0) { c->x[0] = (uint64_t)-EINVAL; return 0; }
        uint8_t *out = a64_guest_ptr(c, c->x[2], cap);
        if (!out) { c->x[0] = (uint64_t)-EFAULT; return 0; }
        int n = mk_host_call(op, req, (char *)out, (size_t)cap);
        c->x[0] = (uint64_t)n;
        return 0;
    }
    case 66: { /* writev */
        int fd = (int)c->x[0];
        uint64_t iov = c->x[1];
        int cnt = (int)c->x[2];
        if (cnt < 0 || cnt > 8) { c->x[0] = (uint64_t)-EINVAL; return 0; }
        ssize_t total = 0;
        for (int i = 0; i < cnt; i++) {
            uint8_t *ip = a64_guest_ptr(c, iov + (uint64_t)i * 16, 16);
            if (!ip) { c->x[0] = (uint64_t)-EFAULT; return 0; }
            uint64_t base, len;
            memcpy(&base, ip, 8); memcpy(&len, ip + 8, 8);
            uint8_t *bp = a64_guest_ptr(c, base, len);
            if (!bp) { c->x[0] = (uint64_t)-EFAULT; return 0; }
            ssize_t n = write(fd, bp, (size_t)len);
            if (n < 0) { c->x[0] = (uint64_t)n; return 0; }
            total += n;
            if ((size_t)n != (size_t)len) break;
        }
        c->x[0] = (uint64_t)total;
        return 0;
    }
    case 64: c->x[0] = (uint64_t)guest_write(c, (int)c->x[0], c->x[1], c->x[2]); return 0; /* write */
    case 63: c->x[0] = (uint64_t)guest_read(c, (int)c->x[0], c->x[1], c->x[2]); return 0;  /* read */
    case 222: { /* mmap */
        uint64_t addr = c->x[0], len = c->x[1];
        int prot = (int)c->x[2], flags = (int)c->x[3];
        if (len == 0) { c->x[0] = (uint64_t)-EINVAL; return 0; }
        if (flags & 0x10) { c->x[0] = (uint64_t)-ENOTSUP; return 0; } /* MAP_FIXED */
        if (!(flags & 0x20) && (int)c->x[4] < 0) { c->x[0] = (uint64_t)-EBADF; return 0; }
        uint64_t rounded = (len + 4095) & ~4095ULL;
        if (rounded < len || rounded > (64ULL << 20)) { c->x[0] = (uint64_t)-ENOMEM; return 0; }
        if (c->nmaps >= 16 || addr) { c->x[0] = (uint64_t)-ENOMEM; return 0; }
        uint8_t *host = mmap(NULL, rounded, prot ? prot : (PROT_READ | PROT_WRITE),
                             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (host == MAP_FAILED) { c->x[0] = (uint64_t)-ENOMEM; return 0; }
        c->map_top -= rounded;
        c->maps[c->nmaps].base = c->map_top;
        c->maps[c->nmaps].size = rounded;
        c->maps[c->nmaps].host = host;
        c->nmaps++;
        c->x[0] = c->map_top;
        return 0;
    }
    case 215: { /* munmap */
        uint64_t addr = c->x[0], len = c->x[1];
        for (int i = 0; i < c->nmaps; i++) {
            if (c->maps[i].base == addr && c->maps[i].size == ((len + 4095) & ~4095ULL)) {
                munmap(c->maps[i].host, c->maps[i].size);
                c->maps[i] = c->maps[c->nmaps - 1];
                c->nmaps--;
                c->x[0] = 0; return 0;
            }
        }
        c->x[0] = (uint64_t)-EINVAL; return 0;
    }
    case 226: c->x[0] = 0; return 0; /* mprotect: recorded only */
    case 233: c->x[0] = 0; return 0; /* madvise */
    case 214: { /* brk */
        uint64_t addr = c->x[0];
        if (!c->heap) { c->x[0] = 0; return 0; }
        if (addr == 0 || (addr >= c->heap_base && addr <= c->heap_base + c->heap_size)) {
            if (addr) c->heap_cur = addr;
            c->x[0] = c->heap_cur;
        } else {
            c->x[0] = c->heap_cur;
        }
        return 0;
    }
    case 29: c->x[0] = (uint64_t)-ENOTTY; return 0; /* ioctl */
    case 56: { /* openat */
        char gp[PATH_MAX], hp[PATH_MAX];
        if (a64_guest_str(c, c->x[1], gp, sizeof(gp)) != 0) { c->x[0] = (uint64_t)-EFAULT; return 0; }
        int e = guest_path_host(gp, hp, sizeof(hp), 1);
        if (e != 0) { c->x[0] = (uint64_t)e; return 0; }
        int fd = openat(AT_FDCWD, hp, (int)c->x[2], (mode_t)c->x[3]);
        c->x[0] = fd < 0 ? (uint64_t)-errno : (uint64_t)fd;
        return 0;
    }
    case 57: { int r = close((int)c->x[0]); c->x[0] = r < 0 ? (uint64_t)-errno : 0; return 0; }
    case 93: case 94: c->exit_code = (int)c->x[0]; c->exited = 1; return 0;
    case 172: c->x[0] = 1; return 0; /* getpid */
    case 96: { /* set_tid_address */
        c->x[0] = 1; return 0;
    }
    case 99: c->x[0] = 0; return 0; /* set_robust_list */
    case 160: { /* uname */
        struct utsname u;
        if (uname(&u) != 0) { c->x[0] = (uint64_t)-errno; return 0; }
        uint8_t *p = a64_guest_ptr(c, c->x[0], 390);
        if (!p) { c->x[0] = (uint64_t)-EFAULT; return 0; }
        memset(p, 0, 390);
        memcpy(p + 0, u.sysname, sizeof(u.sysname));
        memcpy(p + 65, u.nodename, sizeof(u.nodename));
        memcpy(p + 130, u.release, sizeof(u.release));
        memcpy(p + 195, u.version, sizeof(u.version));
        memcpy(p + 260, u.machine, sizeof(u.machine));
        c->x[0] = 0; return 0;
    }
    default:
        fprintf(stderr, "a64mini: unimplemented syscall %" PRIu64 "\n", nr);
        c->x[0] = (uint64_t)-ENOSYS;
        return 0;
    }
}

static uint64_t ror64(uint64_t v, int n) {
    n &= 63;
    return n ? (v >> n) | (v << (64 - n)) : v;
}

static int decode_bitmask(uint32_t insn, uint64_t *mask) {
    int n = (insn >> 22) & 1;
    int imms = (insn >> 10) & 0x3f;
    int immr = (insn >> 16) & 0x3f;
    int levels = (n << 6) | ((~imms) & 0x3f);
    int len = 0;
    for (int i = 6; i >= 0; i--) if (levels & (1 << i)) { len = i; break; }
    if (len < 1) return -1;
    int s = imms & ((1 << len) - 1);
    int r = immr & ((1 << len) - 1);
    uint64_t esize = 1ULL << len;
    uint64_t ones = (s == 63) ? ~0ULL : ((1ULL << (s + 1)) - 1);
    uint64_t welem = ror64(ones & ((esize == 64) ? ~0ULL : ((1ULL << esize) - 1)), r);
    uint64_t out = 0;
    for (uint64_t i = 0; i < 64; i += esize) out |= welem << i;
    *mask = out;
    return 0;
}

static int condition(a64cpu *c, uint32_t cond) {
    int n = (c->nzcv >> 31) & 1, z = (c->nzcv >> 30) & 1;
    int cy = (c->nzcv >> 29) & 1, v = (c->nzcv >> 28) & 1;
    switch (cond & 15) {
    case 0: return z;
    case 1: return !z;
    case 2: return cy;
    case 3: return !cy;
    case 4: return n;
    case 5: return !n;
    case 6: return v;
    case 7: return !v;
    case 8: return cy && !z;
    case 9: return !cy || z;
    case 10: return n == v;
    case 11: return n != v;
    case 12: return !z && n == v;
    case 13: return z || n != v;
    case 14: return 1;
    default: return 0;
    }
}

static void set_sub_flags(a64cpu *c, uint64_t a, uint64_t b, uint64_t r, int is64) {
    int bits = is64 ? 64 : 32;
    uint64_t sign = 1ULL << (bits - 1);
    uint64_t mask = is64 ? ~0ULL : 0xffffffffULL;
    int n = (r & sign) != 0;
    int z = (r & mask) == 0;
    int cy = a >= b;
    uint64_t sa = a & sign, sb = b & sign, sr = r & sign;
    int v = ((sa != sb) && (sr != sa));
    c->nzcv = (uint32_t)((n << 31) | (z << 30) | (cy << 29) | (v << 28));
}

static int step(a64cpu *c) {
    uint64_t pc = c->pc;
    uint32_t insn = a64_fetch32(c, pc);
    if (getenv("A64_DEBUG")) fprintf(stderr, "pc=%" PRIx64 " insn=%08x sp=%" PRIx64 " x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64 " x19=%" PRIx64 "\n", pc, insn, c->sp, c->x[0], c->x[1], c->x[2], c->x[19]);
    c->pc = pc + 4;

    if ((insn & 0x1fe00000U) == 0x1a800000U) { /* csel/csinc/csinv/csneg */
        int sf = (insn >> 31) & 1;
        int op = (insn >> 10) & 3;
        int cond = (insn >> 12) & 0xf;
        int rn = (insn >> 5) & 31, rd = insn & 31, rm = (insn >> 16) & 31;
        uint64_t a = (rn == 31) ? 0 : c->x[rn];
        uint64_t b = (rm == 31) ? 0 : c->x[rm];
        uint64_t r;
        if (condition(c, cond)) r = a;
        else if (op == 0) r = b;
        else if (op == 1) r = b + 1;
        else if (op == 2) r = ~b;
        else r = -b;
        if (!sf) r &= 0xffffffffULL;
        c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x7f400000U) == 0x7a400000U || (insn & 0x7f400000U) == 0x3a400000U) { /* ccmp/ccmn imm */
        int sf = (insn >> 31) & 1;
        int rn = (insn >> 5) & 31;
        int cond = (insn >> 12) & 0xf;
        int imm = (insn >> 16) & 0x1f;
        uint64_t a = c->x[rn];
        if (!sf) a &= 0xffffffffULL;
        if (condition(c, cond)) set_sub_flags(c, a, (uint64_t)imm, a - imm, sf);
        else c->nzcv = (uint32_t)(insn & 0xf);
        return 0;
    }
    if ((insn & 0xffffffe0U) == 0xd53bd040U) { c->x[insn & 31] = c->tpidr; return 0; } /* mrs xN, tpidr_el0 */
    if ((insn & 0xffffffe0U) == 0xd51bd040U) { c->tpidr = c->x[insn & 31]; return 0; } /* msr tpidr_el0, xN */
    if ((insn & 0xfff00000U) == 0xd5300000U) { /* other mrs */
        c->x[insn & 31] = 0;
        return 0;
    }
    if (insn == 0xd50b7423U) return 0; /* dc zva */

    if ((insn & 0x7f000000U) == 0x36000000U || (insn & 0x7f000000U) == 0x37000000U) { /* tbz/tbnz */
        int nz = (insn & 0x01000000U) ? 1 : 0;
        int bit = ((insn >> 19) & 0x1f) | (((insn >> 31) & 1) << 5);
        uint64_t v = c->x[insn & 31];
        uint64_t off = sx(((insn >> 5) & 0x3fff) << 2, 16);
        if (((v >> bit) & 1) == (uint64_t)nz) c->pc = pc + off;
        return 0;
    }
    if ((insn & 0xffe0fc00U) == 0x4e000c00U) { /* dup vD.16b, wN */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint8_t b = (uint8_t)c->x[rn];
        for (int i = 0; i < 16; i++) c->v[rd][i] = b;
        return 0;
    }
    if ((insn & 0xffe0fc00U) == 0x4e003c00U) { /* mov xD, vN.d[0] */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        memcpy(&c->x[rd], c->v[rn], 8);
        return 0;
    }
    if ((insn & 0xffe00000U) == 0x3d800000U) { /* str qN, [Xn, #imm] */
        int rn = (insn >> 5) & 31, rt = insn & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + (uint64_t)((insn >> 10) & 0xfff) * 16;
        uint8_t *p = a64_guest_ptr(c, addr, 16);
        if (!p) die("store outside");
        memcpy(p, c->v[rt], 16);
        return 0;
    }
    if ((insn & 0xffe00c00U) == 0x3c800000U) { /* stur qN, [Xn, #imm9] */
        int rn = (insn >> 5) & 31, rt = insn & 31;
        int64_t imm = sx((insn >> 12) & 0x1ff, 9);
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint8_t *p = a64_guest_ptr(c, base + (uint64_t)imm, 16);
        if (!p) die("store outside");
        memcpy(p, c->v[rt], 16);
        return 0;
    }
    if ((insn & 0xbf000000U) == 0xad000000U) { /* stp/ldp q, q */
        int load = (insn >> 22) & 1;
        int mode = (insn >> 23) & 3;
        int64_t imm = sx((insn >> 15) & 0x7f, 7) * 16;
        int rn = (insn >> 5) & 31, rt = insn & 31, rt2 = (insn >> 10) & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + ((mode == 2 || mode == 3) ? (uint64_t)imm : 0);
        uint8_t *p = a64_guest_ptr(c, addr, 32);
        if (!p) die("vector pair outside");
        if (load) { memcpy(c->v[rt], p, 16); memcpy(c->v[rt2], p + 16, 16); }
        else { memcpy(p, c->v[rt], 16); memcpy(p + 16, c->v[rt2], 16); }
        if (mode == 1 || mode == 3) {
            uint64_t nb = base + (uint64_t)imm;
            if (rn == 31) c->sp = nb; else c->x[rn] = nb;
        }
        return 0;
    }
    if (insn == 0xd4000001) { return do_syscall(c); } /* svc #0 */
    if (insn == 0xd503201f) return 0;                  /* nop */
    if (insn == 0xd65f03c0) { c->pc = c->x[30]; return 0; } /* ret */
    if ((insn & 0xfffffc1fU) == 0xd65f0000U) { c->pc = c->x[(insn >> 5) & 31]; return 0; }
    if ((insn & 0xfffffc1fU) == 0xd61f0000U) { c->pc = c->x[(insn >> 5) & 31]; return 0; }
    if ((insn & 0xfffffc1fU) == 0xd63f0000U) { c->x[30] = c->pc; c->pc = c->x[(insn >> 5) & 31]; return 0; }

    if ((insn & 0xfc000000U) == 0x14000000U || (insn & 0xfc000000U) == 0x94000000U) {
        uint64_t off = sx((insn & 0x03ffffffU) << 2, 28);
        if ((insn & 0xfc000000U) == 0x94000000U) c->x[30] = c->pc;
        c->pc = pc + off;
        return 0;
    }
    if ((insn & 0xff000000U) == 0x54000000U) { /* b.cond */
        uint64_t off = sx(((insn >> 5) & 0x7ffffU) << 2, 21);
        if (condition(c, insn & 0xf)) c->pc = pc + off;
        return 0;
    }
    if ((insn & 0x7e000000U) == 0x34000000U) { /* cbz/cbnz 32/64 */
        int sf = (insn >> 31) & 1;
        int nz = (insn >> 24) & 1;
        uint64_t v = c->x[insn & 31];
        if (!sf) v &= 0xffffffffULL;
        uint64_t off = sx(((insn >> 5) & 0x7ffffU) << 2, 21);
        if ((v == 0) != nz) c->pc = pc + off;
        return 0;
    }

    if ((insn & 0xff800000U) == 0xd2800000U || (insn & 0x7f800000U) == 0x52800000U) { /* movz */
        int sf = (insn >> 31) & 1;
        uint64_t v = (uint64_t)((insn >> 5) & 0xffff) << (((insn >> 21) & 3) * 16);
        c->x[insn & 31] = sf ? v : (uint32_t)v;
        return 0;
    }
    if ((insn & 0xff800000U) == 0xf2800000U || (insn & 0x7f800000U) == 0x72800000U) { /* movk */
        int sf = (insn >> 31) & 1;
        int sh = ((insn >> 21) & 3) * 16;
        uint64_t old = c->x[insn & 31];
        if (!sf) old &= 0xffffffffULL;
        uint64_t v = (old & ~(0xffffULL << sh)) | ((uint64_t)((insn >> 5) & 0xffff) << sh);
        c->x[insn & 31] = sf ? v : (uint32_t)v;
        return 0;
    }
    if ((insn & 0xff800000U) == 0x92800000U || (insn & 0x7f800000U) == 0x12800000U) { /* movn */
        int sf = (insn >> 31) & 1;
        uint64_t v = ~((uint64_t)((insn >> 5) & 0xffff) << (((insn >> 21) & 3) * 16));
        c->x[insn & 31] = sf ? v : (uint32_t)v;
        return 0;
    }
    if ((insn & 0x1f000000U) == 0x10000000U) { /* adr/adrp */
        int adrp = (insn >> 31) & 1;
        uint64_t imm = ((uint64_t)((insn >> 5) & 0x7ffff) << 2) | ((insn >> 29) & 3);
        imm = sx(imm, 21);
        uint64_t v = adrp ? ((pc & ~0xfffULL) + (imm << 12)) : (pc + imm);
        c->x[insn & 31] = v;
        return 0;
    }
    if ((insn & 0x1f000000U) == 0x0b000000U) { /* add/sub shifted or extended */
        int sf = (insn >> 31) & 1;
        int sub = (insn >> 30) & 1;
        int setflags = (insn >> 29) & 1;
        int rn = (insn >> 5) & 31, rd = insn & 31, rm = (insn >> 16) & 31;
        uint64_t a = (rn == 31) ? 0 : c->x[rn];
        uint64_t b = (rm == 31) ? 0 : c->x[rm];
        if (!sf) { a &= 0xffffffffULL; b &= 0xffffffffULL; }
        if ((insn >> 21) & 1) { /* extended register */
            int option = (insn >> 13) & 7;
            int shift = (insn >> 10) & 7;
            switch (option) {
            case 0: b &= 0xff; break;
            case 1: b &= 0xffff; break;
            case 2: b &= 0xffffffffULL; break;
            case 4: b = (uint64_t)(int64_t)(int8_t)b; break;
            case 5: b = (uint64_t)(int64_t)(int16_t)b; break;
            case 6: b = (uint64_t)(int64_t)(int32_t)b; break;
            case 7: break;
            default: break;
            }
            b <<= shift;
        } else {
            int shift = (insn >> 22) & 3;
            int amount = (insn >> 10) & 0x3f;
            if (!sf) amount &= 31;
            if (shift == 0) b <<= amount;
            else if (shift == 1) b = amount ? (b >> amount) : b;
            else if (shift == 2) b = (uint64_t)((int64_t)b >> amount);
            else b = ror64(b, amount);
        }
        uint64_t r = sub ? a - b : a + b;
        if (!sf) r &= 0xffffffffULL;
        if (setflags) set_sub_flags(c, a, sub ? b : (~b + 1), r, sf);
        if (rd == 31) { if (!setflags) c->sp = r; }
        else c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x7f000000U) == 0x1b000000U) { /* madd/msub/mul */
        int sf = (insn >> 31) & 1;
        int sub = (insn >> 15) & 1;
        int rn = (insn >> 5) & 31, rd = insn & 31, rm = (insn >> 16) & 31, ra = (insn >> 10) & 31;
        uint64_t a = c->x[rn], b = c->x[rm], acc = (ra == 31) ? 0 : c->x[ra];
        if (!sf) { a &= 0xffffffffULL; b &= 0xffffffffULL; acc &= 0xffffffffULL; }
        uint64_t r = sub ? (acc - a * b) : (acc + a * b);
        if (!sf) r &= 0xffffffffULL;
        c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x1f800000U) == 0x13000000U) { /* sbfm/bfm/ubfm (shift aliases) */
        int sf = (insn >> 31) & 1;
        int opc = (insn >> 29) & 3;
        int bits = sf ? 64 : 32;
        int immr = (insn >> 16) & 0x3f;
        int imms = (insn >> 10) & 0x3f;
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint64_t a = c->x[rn];
        if (!sf) a &= 0xffffffffULL;
        uint64_t r;
        if (immr == 0 && imms == 31 && bits == 64) {
            r = (opc == 0) ? (uint64_t)(int64_t)(int32_t)a : (uint32_t)a;
        } else if (imms == bits - 1) {
            if (opc == 2) r = a >> immr;
            else if (opc == 0) r = (uint64_t)((int64_t)a >> immr);
            else r = a >> immr;
        } else if (imms < immr && imms < bits) {
            uint64_t rot = (bits == 64) ? ror64(a, immr) : (((a >> immr) | (a << (bits - immr))) & 0xffffffffULL);
            int width = imms + 1;
            uint64_t mask = (width == 64) ? ~0ULL : ((1ULL << width) - 1);
            r = rot & mask;
            if (opc == 0 && width < 64 && (r & (1ULL << (width - 1)))) r |= ~mask;
        } else if (immr <= imms && imms < bits) {
            int width = imms - immr + 1;
            uint64_t mask = (width == 64) ? ~0ULL : ((1ULL << width) - 1);
            r = (a >> immr) & mask;
            if (opc == 0 && width < 64 && (r & (1ULL << (width - 1))))
                r |= ~mask;
        } else {
            fprintf(stderr, "a64mini: unsupported bitfield %08x\n", insn);
            return 127;
        }
        if (!sf) r &= 0xffffffffULL;
        c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x7ffffc00U) == 0x5ac00000U) { /* rbit */
        int sf = (insn >> 31) & 1;
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint64_t a = c->x[rn], r = 0;
        int n = sf ? 64 : 32;
        for (int i = 0; i < n; i++) if (a & (1ULL << i)) r |= 1ULL << (n - 1 - i);
        c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x7ffffc00U) == 0x5ac01000U) { /* clz */
        int sf = (insn >> 31) & 1;
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint64_t a = c->x[rn];
        int n = sf ? 64 : 32;
        int z = 0;
        if (!sf) a &= 0xffffffffULL;
        while (z < n && ((a >> (n - 1 - z)) & 1) == 0) z++;
        c->x[rd] = (uint64_t)z;
        return 0;
    }
    if ((insn & 0x7fe00000U) == 0x1ac00000U) { /* lslv/lsrv/asrv/rorv */
        int sf = (insn >> 31) & 1;
        int op = (insn >> 10) & 3;
        int rn = (insn >> 5) & 31, rd = insn & 31, rm = (insn >> 16) & 31;
        int bits = sf ? 64 : 32;
        int amount = (int)(c->x[rm] & (uint64_t)(bits - 1));
        uint64_t a = c->x[rn];
        if (!sf) a &= 0xffffffffULL;
        uint64_t r;
        if (op == 0) r = a << amount;
        else if (op == 1) r = a >> amount;
        else if (op == 2) r = (uint64_t)((int64_t)(sf ? (int64_t)a : (int64_t)(int32_t)a) >> amount);
        else r = bits == 64 ? ror64(a, amount) : ((a >> amount) | (a << (bits - amount)));
        if (!sf) r &= 0xffffffffULL;
        c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x1f000000U) == 0x0a000000U) { /* and/orr/eor shifted register */
        int sf = (insn >> 31) & 1;
        int opc = (insn >> 29) & 3;
        int shift = (insn >> 22) & 3;
        int inv = (insn >> 21) & 1;
        int amount = (insn >> 10) & 0x3f;
        if (!sf) amount &= 31;
        int rn = (insn >> 5) & 31, rd = insn & 31, rm = (insn >> 16) & 31;
        uint64_t a = (rn == 31) ? 0 : c->x[rn];
        uint64_t b = (rm == 31) ? 0 : c->x[rm];
        if (!sf) { a &= 0xffffffffULL; b &= 0xffffffffULL; }
        if (shift == 0) b <<= amount;
        else if (shift == 1) b >>= amount;
        else if (shift == 2) b = (uint64_t)((int64_t)b >> amount);
        else b = ror64(b, amount);
        if (inv) b = ~b;
        if (!sf) b &= 0xffffffffULL;
        uint64_t r = (opc == 0) ? (a & b) : (opc == 1) ? (a | b) : (a ^ b);
        if (!sf) r &= 0xffffffffULL;
        if (opc == 3) {
            int n = (r >> (sf ? 63 : 31)) & 1;
            c->nzcv = (uint32_t)((n << 31) | ((r == 0) << 30));
        }
        if (rd != 31) c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x1f800000U) == 0x12000000U) { /* and/orr/eor/ands immediate */
        int sf = (insn >> 31) & 1;
        int opc = (insn >> 29) & 3;
        uint64_t mask;
        if (decode_bitmask(insn, &mask) != 0) { fprintf(stderr, "a64mini: bad bitmask\n"); return 127; }
        if (!sf) mask &= 0xffffffffULL;
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint64_t a = (rn == 31) ? c->sp : c->x[rn];
        uint64_t r = (opc == 0) ? (a & mask) : (opc == 1) ? (a | mask) : (a ^ mask);
        if (!sf) r &= 0xffffffffULL;
        if (opc == 3) {
            int n = (r >> (sf ? 63 : 31)) & 1;
            c->nzcv = (uint32_t)((n << 31) | ((r == 0) << 30));
        }
        if (rd == 31) { if (opc != 3) c->sp = r; }
        else c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x1f000000U) == 0x11000000U) { /* add/sub imm */
        int sf = (insn >> 31) & 1;
        int sub = (insn >> 30) & 1;
        int setflags = (insn >> 29) & 1;
        uint64_t imm = (uint64_t)((insn >> 10) & 0xfff);
        if ((insn >> 22) & 1) imm <<= 12;
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint64_t a = (rn == 31) ? c->sp : c->x[rn];
        if (!sf) a &= 0xffffffffULL;
        uint64_t b = imm;
        uint64_t r = sub ? a - b : a + b;
        if (!sf) r &= 0xffffffffULL;
        if (setflags) set_sub_flags(c, a, sub ? b : (~b + 1), r, sf);
        if (rd == 31) {
            if (!setflags) c->sp = r;
        } else {
            c->x[rd] = r;
        }
        return 0;
    }
    if ((insn & 0xffe0ffe0U) == 0xaa0003e0U || (insn & 0x7fe0ffe0U) == 0x2a0003e0U) { /* mov reg */
        int sf = (insn >> 31) & 1;
        uint64_t v = c->x[(insn >> 16) & 31];
        c->x[insn & 31] = sf ? v : (uint32_t)v;
        return 0;
    }
    if ((insn & 0xff000000U) == 0x58000000U || (insn & 0xff000000U) == 0x18000000U) { /* ldr literal */
        uint64_t off = sx(((insn >> 5) & 0x7ffff) << 2, 21);
        uint64_t addr = pc + off;
        int sf = (insn >> 31) & 1;
        c->x[insn & 31] = sf ? a64_fetch64(c, addr) : (uint32_t)a64_fetch32(c, addr);
        return 0;
    }
    if ((insn & 0x3b000000U) == 0x38000000U && ((insn >> 21) & 1)) { /* ldr/str register offset */
        int size = (insn >> 30) & 3;
        int opc = (insn >> 22) & 3;
        int load = (opc == 1);
        int option = (insn >> 13) & 7;
        int scale = (insn >> 12) & 1;
        int rn = (insn >> 5) & 31, rt = insn & 31, rm = (insn >> 16) & 31;
        uint64_t idx = c->x[rm];
        if (option == 2) idx = (uint32_t)idx;
        else if (option == 6) idx = (uint64_t)(int64_t)(int32_t)idx;
        if (scale) idx <<= size;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + idx;
        uint64_t v = 0;
        if (load) {
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) die("load outside"); v = *p; }
            else if (size == 1) { uint16_t x; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) die("load outside"); memcpy(&x, p, 2); v = x; }
            else if (size == 2) { uint32_t x; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) die("load outside"); memcpy(&x, p, 4); v = x; }
            else v = a64_fetch64(c, addr);
            c->x[rt] = (opc == 2) ? (uint64_t)(int64_t)(int32_t)v : ((size == 3) ? v : (uint32_t)v);
        } else {
            v = c->x[rt];
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) die("store outside"); *p = (uint8_t)v; }
            else if (size == 1) { uint16_t x = (uint16_t)v; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) die("store outside"); memcpy(p, &x, 2); }
            else if (size == 2) { uint32_t x = (uint32_t)v; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) die("store outside"); memcpy(p, &x, 4); }
            else a64_store64(c, addr, v);
        }
        return 0;
    }
    if ((insn & 0x3b000000U) == 0x38000000U) { /* ldr/str indexed or unscaled */
        int size = (insn >> 30) & 3;
        int opc = (insn >> 22) & 3;
        int load = (opc == 1);
        int mode = (insn >> 10) & 3;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        int64_t imm = sx((insn >> 12) & 0x1ff, 9);
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + ((mode == 3) ? (uint64_t)imm : 0);
        uint64_t v = 0;
        if (load) {
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) die("load outside"); v = *p; }
            else if (size == 1) { uint16_t x; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) die("load outside"); memcpy(&x, p, 2); v = x; }
            else if (size == 2) { uint32_t x; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) die("load outside"); memcpy(&x, p, 4); v = x; }
            else v = a64_fetch64(c, addr);
            c->x[rt] = (size == 3) ? v : (uint32_t)v;
        } else {
            v = c->x[rt];
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) die("store outside"); *p = (uint8_t)v; }
            else if (size == 1) { uint16_t x = (uint16_t)v; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) die("store outside"); memcpy(p, &x, 2); }
            else if (size == 2) { uint32_t x = (uint32_t)v; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) die("store outside"); memcpy(p, &x, 4); }
            else a64_store64(c, addr, v);
        }
        if (mode == 1 || mode == 3) {
            uint64_t nb = base + (uint64_t)imm;
            if (rn == 31) c->sp = nb; else c->x[rn] = nb;
        }
        return 0;
    }
    if ((insn & 0xffc00000U) == 0xf9400000U || (insn & 0xffc00000U) == 0xf9000000U ||
        (insn & 0xffc00000U) == 0xb9400000U || (insn & 0xffc00000U) == 0xb9000000U ||
        (insn & 0xffc00000U) == 0xb9800000U ||
        (insn & 0xffc00000U) == 0x39400000U || (insn & 0xffc00000U) == 0x39000000U) { /* ldr/str imm */
        int size = (insn >> 30) & 3;
        int opc = (insn >> 22) & 3;
        int load = (opc != 0);
        int rn = (insn >> 5) & 31, rt = insn & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t off = (uint64_t)((insn >> 10) & 0xfff) * (1ULL << size);
        uint64_t addr = base + off;
        uint64_t v = 0;
        if (load) {
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) die("load outside"); v = *p; }
            else if (size == 1) { uint32_t x; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) die("load outside"); memcpy(&x, p, 2); v = x; }
            else if (size == 2) { uint32_t x; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) die("load outside"); memcpy(&x, p, 4); v = x; }
            else { v = a64_fetch64(c, addr); }
            c->x[rt] = (size == 3) ? v : (uint32_t)v;
        } else {
            v = c->x[rt];
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) die("store outside"); *p = (uint8_t)v; }
            else if (size == 1) { uint16_t x = (uint16_t)v; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) die("store outside"); memcpy(p, &x, 2); }
            else if (size == 2) { uint32_t x = (uint32_t)v; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) die("store outside"); memcpy(p, &x, 4); }
            else a64_store64(c, addr, v);
        }
        return 0;
    }
    if ((insn & 0xbf000000U) == 0x29000000U || (insn & 0xbf000000U) == 0x28000000U) { /* stp/ldp w */
        int load = (insn >> 22) & 1;
        int mode = (insn >> 23) & 3;
        int64_t imm = sx((insn >> 15) & 0x7f, 7) * 4;
        int rn = (insn >> 5) & 31, rt = insn & 31, rt2 = (insn >> 10) & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + ((mode == 2 || mode == 3) ? (uint64_t)imm : 0);
        uint32_t v1 = 0, v2 = 0;
        if (load) {
            uint8_t *p = a64_guest_ptr(c, addr, 8);
            if (!p) die("pair outside");
            memcpy(&v1, p, 4); memcpy(&v2, p + 4, 4);
            c->x[rt] = v1; c->x[rt2] = v2;
        } else {
            uint8_t *p = a64_guest_ptr(c, addr, 8);
            if (!p) die("pair outside");
            v1 = (uint32_t)c->x[rt]; v2 = (uint32_t)c->x[rt2];
            memcpy(p, &v1, 4); memcpy(p + 4, &v2, 4);
        }
        if (mode == 1 || mode == 3) {
            uint64_t nb = base + (uint64_t)imm;
            if (rn == 31) c->sp = nb; else c->x[rn] = nb;
        }
        return 0;
    }
    if ((insn & 0xff000000U) == 0xa9000000U || (insn & 0xff000000U) == 0xa8000000U) { /* stp/ldp */
        int load = (insn >> 22) & 1;
        int mode = (insn >> 23) & 3; /* 01 post, 10 offset, 11 pre */
        int64_t imm = sx((insn >> 15) & 0x7f, 7) * 8;
        int rn = (insn >> 5) & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + ((mode == 2 || mode == 3) ? (uint64_t)imm : 0);
        uint64_t rt = c->x[insn & 31], rt2 = c->x[(insn >> 10) & 31];
        if (load) {
            rt = a64_fetch64(c, addr);
            rt2 = a64_fetch64(c, addr + 8);
        } else {
            a64_store64(c, addr, rt);
            a64_store64(c, addr + 8, rt2);
        }
        if (load) { c->x[insn & 31] = rt; c->x[(insn >> 10) & 31] = rt2; }
        if (mode == 1 || mode == 3) {
            uint64_t nb = base + (uint64_t)imm;
            if (rn == 31) c->sp = nb; else c->x[rn] = nb;
        }
        return 0;
    }

    fprintf(stderr, "a64mini: unimplemented instruction %08x at %" PRIx64 "\n", insn, pc);
    return 127;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <aarch64-elf> [args...]\n", argv[0]); return 2; }
    a64cpu c;
    memset(&c, 0, sizeof(c));
    if (load_elf(&c, argv[1]) != 0) return 2;
    if (getenv("A64_DEBUG")) fprintf(stderr, "loaded sp=%" PRIx64 " entry=%" PRIx64 "\n", c.sp, c.pc);
    while (!c.exited) {
        int r = step(&c);
        if (r != 0) return r == 127 ? 2 : 0;
    }
    printf("a64mini: guest exited %d\n", c.exit_code);
    return c.exit_code;
}
