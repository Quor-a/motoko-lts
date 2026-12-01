/* Motoko user-space kernel: path, fd table, and syscall service.
 * Compiled with the x86_64 interpreter; it never pokes host registers. */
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
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "../../native/mini.h"
#include "../host/host.h"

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
static int guest_norm_at(cpu *c, int dirfd, const char *name, char *norm, size_t cap);

/* Device passthrough: the guest rootfs cannot carry char devices without
 * mknod privileges, so a tiny allowlist maps them onto host devices. */
static const char *dev_lookup(const char *guest) {
    static const char *names[] = { "/dev/null", "/dev/zero", "/dev/full",
                                   "/dev/random", "/dev/urandom", NULL };
    for (int i = 0; names[i]; i++) if (!strcmp(guest, names[i])) return names[i];
    return NULL;
}

static int guest_norm_at(cpu *c, int dirfd, const char *name, char *norm, size_t cap) {
    char base[PATH_MAX], joined[PATH_MAX];
    if (!name[0]) return -ENOENT;
    if (name[0] == '/') return guest_abs(name, norm, cap);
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
    return guest_abs(joined, norm, cap);
}

static int guest_path_at(cpu *c, int dirfd, const char *name, char *out, size_t cap) {
    char norm[PATH_MAX];
    int e = guest_norm_at(c, dirfd, name, norm, sizeof(norm));
    if (e != 0) return e;
    return guest_path(c, norm, out, cap);
}

static int under_root(cpu *c, const char *path) {
    size_t rl = strlen(c->root);
    if (rl == 1 && c->root[0] == '/') return path[0] == '/';
    return strncmp(path, c->root, rl) == 0 && (!path[rl] || path[rl] == '/');
}

/* Resolve symlinks, then require the real target to stay below guest root.
 * For a create, the final component may not exist, so check its parent. */
/* Resolve a guest path inside the guest root, walking symlinks ourselves:
 * realpath() would follow an absolute /bin/x out to the host filesystem. */
static int resolve_in_root(cpu *c, const char *guest, int follow_final,
                           char *out, size_t cap) {
    char rem[PATH_MAX], cur[PATH_MAX];
    if (snprintf(rem, sizeof(rem), "%s", guest) >= (int)sizeof(rem)) return -ENAMETOOLONG;
    if (snprintf(cur, sizeof(cur), "%s", c->root) >= (int)sizeof(cur)) return -ENAMETOOLONG;
    int depth = 0;
    char *p = rem;
    if (*p && *p != '/') {  /* relative: resolve against guest cwd */
        char base[PATH_MAX];
        if (snprintf(base, sizeof(base), "%s/%s", c->cwd, rem) >= (int)sizeof(base)) return -ENAMETOOLONG;
        snprintf(rem, sizeof(rem), "%s", base);
        p = rem;
    }
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char comp[NAME_MAX + 1];
        size_t n = 0;
        while (*p && *p != '/') { if (n < NAME_MAX) comp[n++] = *p; p++; }
        comp[n] = 0;
        const char *q = p;
        while (*q == '/') q++;
        int last = (*q == 0);
        if (!strcmp(comp, ".")) continue;
        if (!strcmp(comp, "..")) {
            size_t rl = strlen(c->root);
            char *s = strrchr(cur, '/');
            if (s && (size_t)(s - cur) >= rl && s != cur) *s = 0;
            continue;
        }
        char host[PATH_MAX];
        if (snprintf(host, sizeof(host), "%s/%s", cur, comp) >= (int)sizeof(host)) return -ENAMETOOLONG;
        struct stat st;
        if (lstat(host, &st) != 0) {
            if (errno == ENOENT && last) {
                if (strlen(host) >= cap) return -ENAMETOOLONG;
                snprintf(out, cap, "%s", host);
                return 0;
            }
            return -errno;
        }
        if (S_ISLNK(st.st_mode) && (follow_final || !last)) {
            char target[PATH_MAX];
            ssize_t tl = readlink(host, target, sizeof(target) - 1);
            if (tl < 0) return -errno;
            target[tl] = 0;
            {   /* links written by older builds stored the host path */
                size_t rl0 = strlen(c->root);
                if (rl0 > 1 && strncmp(target, c->root, rl0) == 0 &&
                    (target[rl0] == '/' || target[rl0] == 0)) {
                    char t2[PATH_MAX];
                    snprintf(t2, sizeof(t2), "%s", target + rl0);
                    if (!t2[0]) snprintf(t2, sizeof(t2), "/");
                    snprintf(target, sizeof(target), "%s", t2);
                }
            }
            if (++depth > 40) return -ELOOP;
            char rest[PATH_MAX];
            snprintf(rest, sizeof(rest), "%s", p);
            if (target[0] == '/') snprintf(cur, sizeof(cur), "%s", c->root);
            if (snprintf(rem, sizeof(rem), "%s%s", target, rest) >= (int)sizeof(rem)) return -ENAMETOOLONG;
            p = rem;
            continue;
        }
        if (strlen(host) >= sizeof(cur)) return -ENAMETOOLONG;
        snprintf(cur, sizeof(cur), "%s", host);
    }
    if (strlen(cur) >= cap) return -ENAMETOOLONG;
    snprintf(out, cap, "%s", cur);
    return 0;
}

static int secure_host_path(cpu *c, const char *host,
                            int follow_final, char *out, size_t cap) {
    size_t rl = strlen(c->root);
    const char *g = host;
    if (rl == 1 && c->root[0] == '/') g = host;
    else if (strncmp(host, c->root, rl) == 0) g = host + rl;
    if (!*g) g = "/";
    return resolve_in_root(c, g, follow_final, out, cap);
}

static int do_openat(cpu *c, int dirfd, const char *guest,
                     int flags, mode_t mode) {
    char host[PATH_MAX], real[PATH_MAX], norm[PATH_MAX];
    if (mk_dbg("MK_OPEN_DEBUG")) fprintf(stderr, "open[%d] '%s' flags=%#x dirfd=%d\n", c->pid, guest, flags, dirfd);
    int e = guest_norm_at(c, dirfd, guest, norm, sizeof(norm));
    if (e != 0) return e;
    /* Guest O_DIRECTORY / O_LARGEFILE bits are x86_64 numbers; the Android
     * host (and qemu in tests) may reject O_DIRECTORY outright, so neither is
     * forwarded. The directory check is done with fstat below. */
    int want_dir = (flags & 0x10000) != 0;
    int hflags = flags & ~0x10000 & ~0x8000;
    if (flags & O_CREAT) mode &= ~(mode_t)c->umask;
    const char *dev = dev_lookup(norm);
    if (mk_dbg("MK_OPEN_DEBUG")) fprintf(stderr, "  norm=%s dev=%s err=%d\n", norm, dev ? dev : "-", e);
    if (dev) {
        int dfd = open(dev, hflags | O_CLOEXEC, mode);
        if (mk_dbg("MK_OPEN_DEBUG")) fprintf(stderr, "  dev open host=%d errno=%d\n", dfd, errno);
        if (dfd < 0) return -errno;
        int g = alloc_fd(c, dfd, dev);
        if (g < 0) { close(dfd); return -EMFILE; }
        return g;
    }
    e = guest_path(c, norm, host, sizeof(host));
    if (e != 0) { if (mk_dbg("MK_OPEN_DEBUG")) fprintf(stderr, "mk open norm=%s -> %d\n", norm, e); return e; }
    int follow = (flags & O_NOFOLLOW) ? 0 : 1;
    e = secure_host_path(c, host, follow, real, sizeof(real));
    if (e != 0) return e;
    int fd = open(real, hflags | O_CLOEXEC, mode);
    if (fd >= 0 && want_dir) {
        struct stat dst;
        if (fstat(fd, &dst) != 0 || !S_ISDIR(dst.st_mode)) { close(fd); return -ENOTDIR; }
    }
    if (mk_dbg("MK_OPEN_DEBUG"))
        fprintf(stderr, "mk open norm=%s real=%s flags=%#x -> %d (%s)\n", norm, real, flags, fd, fd < 0 ? strerror(errno) : "ok");
    if (fd < 0) return -errno;
    int gfd = alloc_fd(c, fd, real);
    if (gfd < 0) { close(fd); return -EMFILE; }
    return gfd;
}

/* Public path-stat helper shared by engines with a different struct stat
 * layout.  The caller supplies an already-copied guest path. */
int mk_stat_path(cpu *c, int dirfd, const char *name, int flags,
                 struct stat *out) {
    if (!name[0] && (flags & AT_EMPTY_PATH)) {
        int hfd = guest_fd(c, dirfd);
        if (hfd < 0) return -EBADF;
        if (fstat(hfd, out) < 0) return -errno;
        return 0;
    }
    char host[PATH_MAX], real[PATH_MAX];
    int e = guest_path_at(c, dirfd, name, host, sizeof(host));
    if (e != 0) return e;
    int hflags = flags & (AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH);
    e = secure_host_path(c, host, (hflags & AT_SYMLINK_NOFOLLOW) ? 0 : 1,
                         real, sizeof(real));
    if (e != 0) return e;
    if (fstatat(AT_FDCWD, real, out, hflags) < 0) return -errno;
    return 0;
}

int mk_fstat_fd(cpu *c, int gfd, struct stat *out) {
    int hfd = guest_fd(c, gfd);
    if (hfd < 0) return -EBADF;
    if (fstat(hfd, out) < 0) return -errno;
    return 0;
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
    /* Linux returns the raw link text; a later lookup resolves it inside the
     * guest root, so an absolute target like /bin/busybox is still safe. */
    target[n] = 0;
    size_t copy = (size_t)n < len ? (size_t)n : len;
    if (copy) memcpy(buf, target, copy);
    return (int)n;
}

extern char **environ;

static int guest_str(cpu *c, uint64_t va, char *out, size_t cap);

static void free_strvec(char **v) {
    if (!v) return;
    for (int i = 0; v[i]; i++) free(v[i]);
    free(v);
}

static char **read_strvec(cpu *c, uint64_t va, int max) {
    if (!va) return NULL;
    char **v = calloc((size_t)max + 1, sizeof(char *));
    if (!v) return NULL;
    for (int i = 0; i < max; i++) {
        uint8_t *q = guest_ptr(c, va + (uint64_t)i * 8, 8);
        if (!q) { free_strvec(v); return NULL; }
        uint64_t p;
        memcpy(&p, q, 8);
        if (!p) return v;
        char buf[PATH_MAX];
        if (guest_str(c, p, buf, sizeof(buf)) != 0) { free_strvec(v); return NULL; }
        v[i] = strdup(buf);
        if (!v[i]) { free_strvec(v); return NULL; }
    }
    return v;
}


/* x86_64 Linux struct stat is a fixed ABI (144 bytes). When this kernel is
 * compiled for Android the host struct stat is bionic's, so encode the guest
 * layout field by field instead of memcpy'ing the host struct. */
static void st64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static void st32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

static void put_linux_stat(uint8_t *p, const struct stat *st) {
    memset(p, 0, 144);
    st64(p + 0, (uint64_t)st->st_dev);
    st64(p + 8, (uint64_t)st->st_ino);
    st64(p + 16, (uint64_t)st->st_nlink);
    st32(p + 24, (uint32_t)st->st_mode);
    st32(p + 28, (uint32_t)st->st_uid);
    st32(p + 32, (uint32_t)st->st_gid);
    st64(p + 40, (uint64_t)st->st_rdev);
    st64(p + 48, (uint64_t)st->st_size);
    st64(p + 56, (uint64_t)st->st_blksize);
    st64(p + 64, (uint64_t)st->st_blocks);
    st64(p + 72, (uint64_t)st->st_atim.tv_sec);
    st64(p + 80, (uint64_t)st->st_atim.tv_nsec);
    st64(p + 88, (uint64_t)st->st_mtim.tv_sec);
    st64(p + 96, (uint64_t)st->st_mtim.tv_nsec);
    st64(p + 104, (uint64_t)st->st_ctim.tv_sec);
    st64(p + 112, (uint64_t)st->st_ctim.tv_nsec);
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


static void sb_put16(uint8_t *p, size_t off, uint16_t v) { memcpy(p + off, &v, 2); }
static void sb_put32(uint8_t *p, size_t off, uint32_t v) { memcpy(p + off, &v, 4); }
static void sb_put64(uint8_t *p, size_t off, uint64_t v) { memcpy(p + off, &v, 8); }
static void sb_time(uint8_t *p, size_t off, const struct timespec *ts) {
    sb_put64(p, off, (uint64_t)ts->tv_sec);
    sb_put64(p, off + 8, (uint64_t)ts->tv_nsec);
}


static int mk_syscall_inner(cpu *c);

int mk_syscall(cpu *c) {
    uint64_t trnr = c->r[0];
    if (mk_dbg("MK_SYSCALL_TRACE"))
        fprintf(stderr, "mk[%d]: nr=%llu a0=%#llx a1=%#llx a2=%#llx rip=%#llx\n",
                c->pid, (unsigned long long)c->r[0], (unsigned long long)c->r[7],
                (unsigned long long)c->r[6], (unsigned long long)c->r[2],
                (unsigned long long)c->rip);
    int r = mk_syscall_inner(c);
    if (mk_dbg("MK_SYSCALL_TRACE") && trnr <= 300)
        fprintf(stderr, "mk[%d] <= nr=%llu ret=%#llx (%lld)\n",
                c->pid, (unsigned long long)trnr, (unsigned long long)c->r[0], (long long)c->r[0]);
    return r;
}

static int mk_syscall_inner(cpu *c) {
            uint64_t nr = reg(c, 0);
            if (nr == 500) { /* motoko host ABI, not a Linux syscall */
                int op = (int)reg(c, 7);
                uint64_t reqva = reg(c, 6), outva = reg(c, 2), cap = reg(c, 10);
                char req[256];
                if (guest_str(c, reqva, req, sizeof(req)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (cap > 4096) cap = 4096;
                if (cap == 0) { set_reg(c, 0, (uint64_t)-EINVAL); return 0; }
                uint8_t *out = guest_ptr(c, outva, cap);
                if (!out) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                int n = mk_host_call(op, req, (char *)out, (size_t)cap);
                set_reg(c, 0, n < 0 ? (uint64_t)n : (uint64_t)n);
                return 0;
            }
            if (nr == 105 || nr == 106 || nr == 116 || nr == 117 || nr == 119) {
                /* setuid/setgid/setgroups/setresuid/setresgid: guest is already the
                   sandbox's only identity; accept and keep the syscall surface. */
                set_reg(c, 0, 0); return 0;
            }
            if (nr == 13 || nr == 14) { /* rt_sigaction / rt_sigprocmask: single-threaded no-op */
                set_reg(c, 0, 0); return 0;
            }
            if (nr == 1) {
                uint64_t fd = reg(c, 7), buf = reg(c, 6), len = reg(c, 2);
                uint8_t *p = guest_ptr(c, buf, len);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                if (mk_dbg("MINI_DEBUG")) {
                    fprintf(stderr, "mini: write fd=%llu buf=%#llx len=%llu bytes=",
                            (unsigned long long)fd, (unsigned long long)buf,
                            (unsigned long long)len);
                    for (uint64_t i = 0; i < len && i < 8; i++) fprintf(stderr, "%02x ", p[i]);
                    fprintf(stderr, "\n");
                }
                int hfd = guest_fd(c, (int)fd);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                ssize_t n = write(hfd, p, (size_t)len);
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return mk_task_block(c);
                set_reg(c, 0, n < 0 ? (uint64_t)-errno : (uint64_t)n);
                return 0;
            }
            if (nr == 40) { /* sendfile: guest userspace wants a kernel-side copy */
                int out = guest_fd(c, (int)reg(c, 7));
                int in = guest_fd(c, (int)reg(c, 6));
                uint64_t offva = reg(c, 10), count = reg(c, 2);
                if (out < 0 || in < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                uint64_t off = 0;
                int have_off = 0;
                if (offva) {
                    uint8_t *op = guest_ptr(c, offva, 8);
                    if (!op) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                    memcpy(&off, op, 8); have_off = 1;
                }
                char buf[4096];
                uint64_t total = 0;
                while (total < count) {
                    size_t want = (size_t)((count - total) > sizeof(buf) ? sizeof(buf) : (count - total));
                    ssize_t n = have_off ? pread(in, buf, want, (off_t)off) : read(in, buf, want);
                    if (n <= 0) { if (n < 0 && total == 0) set_reg(c, 0, (uint64_t)-errno); else set_reg(c, 0, total); return 0; }
                    ssize_t w = write(out, buf, (size_t)n);
                    if (w <= 0) { set_reg(c, 0, total ? total : (uint64_t)-errno); return 0; }
                    total += (uint64_t)w;
                    if (have_off) off += (uint64_t)n;
                }
                if (have_off) {
                    uint8_t *op = guest_ptr(c, offva, 8);
                    if (op) memcpy(op, &off, 8);
                }
                set_reg(c, 0, total);
                return 0;
            }
            if (nr == 257 || nr == 2) { /* openat / open */
                if (mk_dbg("MK_OPEN_DEBUG"))
                    fprintf(stderr, "mk open nr=%llu dirfd=%lld pathva=%#llx\n",
                            (unsigned long long)nr, (long long)(nr == 257 ? (int64_t)reg(c, 7) : AT_FDCWD),
                            (unsigned long long)(nr == 257 ? reg(c, 6) : reg(c, 7)));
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
                if (mk_dbg("MK_OPEN_DEBUG")) fprintf(stderr, "  openat[%d] '%s' -> %d\n", c->pid, guest, r);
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
                if (mk_dbg("MK_OPEN_DEBUG")) fprintf(stderr, "  openat[%d] '%s' -> %d\n", c->pid, guest, r);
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
                if (mk_dbg("MK_FD_DEBUG")) fprintf(stderr, "mk[%d] dup2 g=%d->%d h=%d->%d\n", c->pid, oldfd, newfd, hfd, nh);
                c->fds[newfd] = nh;
                snprintf(c->fdpath[newfd], sizeof(c->fdpath[newfd]), "%s", c->fdpath[oldfd]);
                set_reg(c, 0, (uint64_t)newfd);
                return 0;
            }
            if (nr == 22 || nr == 293) { /* pipe / pipe2 */
                int p[2];
                if (pipe(p) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL, 0) | O_NONBLOCK);
                fcntl(p[1], F_SETFL, fcntl(p[1], F_GETFL, 0) | O_NONBLOCK);
                int g0 = alloc_fd(c, p[0], "");
                int g1 = (g0 < 0) ? -1 : alloc_fd(c, p[1], "");
                if (mk_dbg("MK_FD_DEBUG"))
                    fprintf(stderr, "mk[%d] pipe host=%d,%d guest=%d,%d\n", c->pid, p[0], p[1], g0, g1);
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
                /* Link content must be the guest-visible path: the guest view is
                 * what readlink() reports and what our resolver parses. */
                snprintf(thost, sizeof(thost), "%s", target);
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
                if (mk_dbg("MK_FD_DEBUG")) fprintf(stderr, "mk[%d] close g=%d h=%d\n", c->pid, gfd, hfd);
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
                if (mk_dbg("MK_FD_DEBUG")) fprintf(stderr, "mk[%d] read g=%d h=%d n=%zd\n", c->pid, (int)fd, hfd, n);
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return mk_task_block(c);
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

                char dnorm[PATH_MAX];
                if (guest_norm_at(c, AT_FDCWD, name, dnorm, sizeof(dnorm)) == 0) {
                    const char *dev = dev_lookup(dnorm);
                    if (dev) {
                        struct stat ds;
                        if (stat(dev, &ds) == 0) {
                            uint8_t *dp = guest_ptr(c, stva, 144);
                            if (!dp) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                            put_linux_stat(dp, &ds);
                            set_reg(c, 0, 0);
                            return 0;
                        }
                    }
                }
                if (guest_path_at(c, AT_FDCWD, name, host, sizeof(host)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                }
                uint8_t *p = guest_ptr(c, stva, 144);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                char real[PATH_MAX];
                int se = secure_host_path(c, host, (nr == 6) ? 0 : 1, real, sizeof(real));
                if (se != 0) { set_reg(c, 0, (uint64_t)se); return 0; }
                struct stat st;
                int r = (nr == 6) ? lstat(real, &st) : stat(real, &st);
                if (r < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                put_linux_stat(p, &st);
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 5) { /* fstat */
                int gfd = (int)reg(c, 7);
                int hfd = guest_fd(c, gfd);
                uint64_t stva = reg(c, 6);
                uint8_t *p = guest_ptr(c, stva, 144);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct stat st;
                if (fstat(hfd, &st) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                put_linux_stat(p, &st);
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
                uint8_t *p = guest_ptr(c, stva, 144);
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
                put_linux_stat(p, &st);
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
                if (mk_dbg("MK_MMAP_DEBUG"))
                    fprintf(stderr, "mk mmap addr=%llx len=%llx prot=%x flags=%x fd=%lld off=%llx map_top=%llx\n",
                            (unsigned long long)addr, (unsigned long long)len, prot, flags,
                            (long long)gfd, (unsigned long long)off, (unsigned long long)c->map_top);
                if (len == 0) { set_reg(c, 0, (uint64_t)-EINVAL); return 0; }
                /* Guest addresses are logical, so a fixed mapping only pins the
                 * logical base; the backing store is allocated by the host. */
                int fixed = (flags & (MAP_FIXED | MAP_FIXED_NOREPLACE)) != 0;
                if (fixed && (addr & 4095ULL)) { set_reg(c, 0, (uint64_t)-EINVAL); return 0; }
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
                if (c->nvma >= 2048) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                /* Every guest mapping carries one trailing guard page: musl and
                 * bash routinely touch the word just past a buffer, and a real
                 * kernel would have a whole page there anyway. */
                uint64_t guard = rounded + 4096;
                if (c->map_top + rounded < c->map_top) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                uint64_t base = fixed ? addr : c->map_top;
                if (!fixed && c->map_top < 0x0000600000000000ULL && addr == 0 && 0) {}

                uint8_t *host;
                if (shared) {
                    host = mmap(NULL, guard, prot, MAP_SHARED, hfd, (off_t)off);
                    if (host == MAP_FAILED) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                } else {
                    host = mmap(NULL, guard, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                    if (host == MAP_FAILED) { set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                    if (hfd >= 0) {
                        size_t done = 0;
                        while (done < rounded) {
                            ssize_t n = pread(hfd, host + done, rounded - done, (off_t)(off + done));
                            if (n < 0) {
                                munmap(host, guard);
                                set_reg(c, 0, (uint64_t)-errno);
                                return 0;
                            }
                            if (n == 0) break; /* short file: anonymous tail stays zero */
                            done += (size_t)n;
                        }
                    }
                }
                c->vmas[c->nvma].base = base;
                c->vmas[c->nvma].size = rounded + 4096;   /* visible guard page */
                c->vmas[c->nvma].host = host;
                c->vmas[c->nvma].shared = shared;
                c->vmas[c->nvma].prot = prot;
                c->nvma++;
                if (!fixed) c->map_top += rounded;
                set_reg(c, 0, base);
                return 0;
            }
            if (nr == 11) { /* munmap: exact VMA only */
                uint64_t addr = reg(c, 7), len = reg(c, 6);
                if (mk_dbg("MK_MMAP_DEBUG"))
                    fprintf(stderr, "mk munmap addr=%llx len=%llx nvma=%d\n",
                            (unsigned long long)addr, (unsigned long long)len, c->nvma);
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
                if (mk_dbg("MK_BRK_DEBUG"))
                    fprintf(stderr, "mk brk req=%llx cur=%llx range=%llx+%llx\n",
                            (unsigned long long)req, (unsigned long long)c->heap_cur,
                            (unsigned long long)c->heap_base, (unsigned long long)c->heap_size);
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
            if (nr == 19) { /* readv */
                int fd = (int)reg(c, 7);
                uint64_t iov = reg(c, 6), cnt = reg(c, 2);
                int hfd = guest_fd(c, fd);
                if (hfd < 0) { set_reg(c, 0, (uint64_t)-EBADF); return 0; }
                uint64_t total = 0;
                for (uint64_t i = 0; i < cnt; i++) {
                    uint8_t *q = guest_ptr(c, iov + i * 16, 16);
                    if (!q) break;
                    uint64_t base, len;
                    memcpy(&base, q, 8);
                    memcpy(&len, q + 8, 8);
                    if (len == 0) continue;
                    uint8_t *p = guest_ptr(c, base, len);
                    if (!p) break;
                    ssize_t n = read(hfd, p, (size_t)len);
                    if (n < 0) {
                        if (total) break;
                        if (errno == EAGAIN || errno == EWOULDBLOCK) return mk_task_block(c);
                        set_reg(c, 0, (uint64_t)-errno);
                        return 0;
                    }
                    total += (uint64_t)n;
                    if ((uint64_t)n < len) break;
                }
                set_reg(c, 0, total);
                return 0;
            }
            if (nr == 235) { /* utimes(path, timeval[2]) */
                uint64_t pathva = reg(c, 7), tva = reg(c, 6);
                char name[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (guest_path_at(c, AT_FDCWD, name, host, sizeof(host)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                }
                int e = secure_host_path(c, host, 1, real, sizeof(real));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                struct timeval tv[2];
                struct timeval *tvp = NULL;
                if (tva) {
                    uint8_t *p = guest_ptr(c, tva, 32);
                    if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                    memcpy(tv, p, 32);
                    tvp = tv;
                }
                int r = utimes(real, tvp);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 261) { /* futimesat */
                int dirfd = (int)reg(c, 7);
                uint64_t pathva = reg(c, 6), tva = reg(c, 2);
                char name[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (guest_path_at(c, dirfd, name, host, sizeof(host)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                }
                int e = secure_host_path(c, host, 1, real, sizeof(real));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                struct timeval tv[2];
                struct timeval *tvp = NULL;
                if (tva) {
                    uint8_t *p = guest_ptr(c, tva, 32);
                    if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                    memcpy(tv, p, 32);
                    tvp = tv;
                }
                int r = utimes(real, tvp);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 280) { /* utimensat */
                int dirfd = (int)reg(c, 7);
                uint64_t pathva = reg(c, 6), tva = reg(c, 2);
                int uflags = (int)reg(c, 10);
                char name[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (guest_path_at(c, dirfd, name, host, sizeof(host)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                }
                int e = secure_host_path(c, host, (uflags & AT_SYMLINK_NOFOLLOW) ? 0 : 1,
                                         real, sizeof(real));
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                struct timespec ts[2];
                struct timespec *tsp = NULL;
                if (tva) {
                    uint8_t *p = guest_ptr(c, tva, 32);
                    if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                    int64_t v[4];
                    memcpy(v, p, 32);
                    ts[0].tv_sec = (time_t)v[0]; ts[0].tv_nsec = (long)v[1];
                    ts[1].tv_sec = (time_t)v[2]; ts[1].tv_nsec = (long)v[3];
                    tsp = ts;
                }
                int r = utimensat(AT_FDCWD, real, tsp, 0);
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 95) { /* umask: per-task, defaults to 022 */
                uint64_t m = reg(c, 7);
                int old = c->umask;
                c->umask = (int)(m & 0777);
                set_reg(c, 0, (uint64_t)old);
                return 0;
            }
            if (nr == 16) { set_reg(c, 0, (uint64_t)-ENOTTY); return 0; } /* ioctl */
            if (nr == 202) {
                if (mk_dbg("MINI_DEBUG")) fprintf(stderr, "futex at=%#llx u=%#llx op=%d val=%d lock=%d\n",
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
            if (nr == 115) { /* getgroups: one supplementary group */
                int size = (int)reg(c, 7);
                if (size == 0) { set_reg(c, 0, 1); return 0; }
                uint8_t *p = guest_ptr(c, reg(c, 6), 4);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                uint32_t gid = 1000;
                memcpy(p, &gid, 4);
                set_reg(c, 0, 1);
                return 0;
            }
            if (nr == 60 || nr == 231) {
                c->exit_code = (int)reg(c, 7);
                return mk_task_exit(c, c->exit_code);
            }
            if (nr == 56 || nr == 57) { /* clone / fork */
                int r = mk_task_fork(c);
                if (r < 0) { set_reg(c, 0, (uint64_t)r); return 0; }
                return 0;
            }
            if (nr == 61) { /* wait4(pid, status, options, rusage) */
                int pid = (int)(int64_t)reg(c, 7);
                uint64_t stva = reg(c, 6);
                int st = 0;
                int r = mk_task_wait(c, pid, &st);

                if (r == 0) return mk_task_block(c);
                if (r < 0) { set_reg(c, 0, (uint64_t)r); return 0; }
                if (stva) {
                    uint8_t *p = guest_ptr(c, stva, 4);
                    if (p) { int32_t v = st; memcpy(p, &v, 4); }

                }
                set_reg(c, 0, (uint64_t)r);
                return 0;
            }
            if (nr == 59) { /* execve */
                char gpath[PATH_MAX], host[PATH_MAX], real[PATH_MAX];
                if (guest_str(c, reg(c, 7), gpath, sizeof(gpath)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (guest_path(c, gpath, host, sizeof(host)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                }
                {
                    int rr = secure_host_path(c, host, 1, real, sizeof(real));
                    if (rr != 0) { set_reg(c, 0, (uint64_t)rr); return 0; }
                    snprintf(host, sizeof(host), "%s", real);
                }
                char **gargv = read_strvec(c, reg(c, 6), 64);
                char **genvp = read_strvec(c, reg(c, 2), 256);
                if (!gargv) { free_strvec(genvp); set_reg(c, 0, (uint64_t)-ENOMEM); return 0; }
                /* binfmt_script: a "#!" file re-execs its interpreter with the
                 * script path inserted after the optional argument. */
                {
                    int sfd = open(host, O_RDONLY);
                    if (sfd >= 0) {
                        char line[256];
                        ssize_t sn = read(sfd, line, sizeof(line) - 1);
                        close(sfd);
                        if (sn > 1 && line[0] == '#' && line[1] == '!') {
                            line[sn] = 0;
                            char *nl = strchr(line, '\n');
                            if (nl) *nl = 0;
                            char *ip = line + 2;
                            while (*ip == ' ' || *ip == '\t') ip++;
                            char *arg = ip;
                            while (*arg && *arg != ' ' && *arg != '\t') arg++;
                            char interp[PATH_MAX];
                            snprintf(interp, sizeof(interp), "%s", ip);
                            char opt[PATH_MAX] = "";
                            if (*arg) {
                                *arg++ = 0;
                                while (*arg == ' ' || *arg == '\t') arg++;
                                snprintf(opt, sizeof(opt), "%s", arg);
                            }
                            /* keep only the interpreter name in `interp` */
                            char *sp = interp;
                            while (*sp && *sp != ' ' && *sp != '\t') sp++;
                            *sp = 0;
                            char *nav[80];
                            int k = 0;
                            nav[k++] = interp;
                            if (opt[0]) nav[k++] = opt;
                            snprintf(host, sizeof(host), "%s", real);
                            nav[k++] = gpath;
                            for (int i = 1; gargv[i] && k < 78; i++) nav[k++] = gargv[i];
                            nav[k] = NULL;
                            char ihost[PATH_MAX], ireal[PATH_MAX];
                            if (guest_path(c, interp, ihost, sizeof(ihost)) != 0) {
                                free_strvec(gargv); free_strvec(genvp);
                                set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                            }
                            if (secure_host_path(c, ihost, 1, ireal, sizeof(ireal)) != 0) {
                                free_strvec(gargv); free_strvec(genvp);
                                set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                            }
                            int ir = mk_task_exec(c, ireal, nav, genvp ? genvp : environ);
                            free_strvec(gargv); free_strvec(genvp);
                            if (ir < 0) { set_reg(c, 0, (uint64_t)ir); return 0; }
                            return 0;
                        }
                    }
                }
                int r = mk_task_exec(c, host, gargv, genvp ? genvp : environ);
                if (r < 0) {
                    free_strvec(gargv); free_strvec(genvp);
                    set_reg(c, 0, (uint64_t)r);
                    return 0;
                }
                free_strvec(gargv); free_strvec(genvp);
                return 0;
            }
            /* rlimits: report a plausible desktop-ish set. */
            if (nr == 97 || nr == 302) { /* getrlimit / prlimit64 */
                /* getrlimit(resource, rlim*) / prlimit64(pid, resource, new, old) */
                uint64_t which = (nr == 302) ? reg(c, 6) : reg(c, 7);
                uint64_t addr  = (nr == 302) ? reg(c, 9) : reg(c, 6);
                struct { uint64_t cur, max; } l;
                switch (which) {
                case 3:  l.cur = 8ULL << 20; l.max = UINT64_MAX; break; /* RLIMIT_STACK */
                case 6:  l.cur = 256; l.max = 4096; break;             /* RLIMIT_NPROC */
                case 7:  l.cur = 1024; l.max = 4096; break;            /* RLIMIT_NOFILE */
                case 0:  l.cur = UINT64_MAX; l.max = UINT64_MAX; break;/* CPU */
                case 9:  l.cur = UINT64_MAX; l.max = UINT64_MAX; break;/* AS */
                default: l.cur = UINT64_MAX; l.max = UINT64_MAX; break;
                }
                if (addr) {
                    write64(c, addr, l.cur);
                    write64(c, addr + 8, l.max);
                }
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 160) { set_reg(c, 0, 0); return 0; }  /* setrlimit: accept */
            if (nr == 121) { set_reg(c, 0, (uint64_t)c->pid); return 0; } /* getpgid */
            if (nr == 41 || nr == 43 || nr == 288) {        /* socket family we do not host */
                set_reg(c, 0, (uint64_t)-EAFNOSUPPORT);
                return 0;
            }
            if (getenv("MK_ENOSYS_VERBOSE"))
                fprintf(stderr, "mini: syscall %llu not implemented (ENOSYS)\n",
                        (unsigned long long)nr);
            set_reg(c, 0, (uint64_t)-ENOSYS);
            return 0;
        }
