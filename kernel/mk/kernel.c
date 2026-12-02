/* Motoko user-space kernel: path, fd table, and syscall service.
 * Built for the engine it is linked into; it never pokes host registers. */
#define _GNU_SOURCE
#include <dirent.h>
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
#include <sys/utsname.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "../../native/mini.h"
#include "../host/host.h"
#include "objstore.h"

static int guest_abs(const char *in, char *out, size_t cap);
static int under_root(cpu *c, const char *path);

/* Object-store state: one read-only rootfs view per guest process. Loaded
 * lazily from MOTOKO_OBJSTORE so the host-directory path still works when it
 * is unset (kept for the writable layer and existing regression tests). */
static mkobj_store g_obj;
static int g_obj_loaded;

/* Guest paths under these mount points are writable and stay on the host
 * directory layer. Everything else is the read-only object store. */
static const char *const writable_mounts[] = {
    "/tmp", "/workspace", "/root", "/home", "/dev", "/proc", "/sys",
    "/run", "/var", "/data", "/mnt", "/media", "/srv", "/opt", "/sdcard",
};

static int mk_obj_ready(void) {
    if (g_obj_loaded) return 1;
    const char *p = getenv("MOTOKO_OBJSTORE");
    if (!p || !p[0]) return 0;
    if (mkobj_load(&g_obj, p) != 0) return 0;
    g_obj_loaded = 1;
    return 1;
}

static int mk_is_writable_mount(const char *norm) {
    if (!norm[0] || strcmp(norm, "/") == 0) return 0;
    size_t n = sizeof(writable_mounts) / sizeof(writable_mounts[0]);
    for (size_t i = 0; i < n; i++) {
        const char *m = writable_mounts[i];
        size_t ml = strlen(m);
        if (strncmp(norm, m, ml) == 0 &&
            (norm[ml] == 0 || norm[ml] == '/')) return 1;
    }
    return 0;
}

/* Normalize a dirfd-relative guest path inside the guest namespace. Unlike
 * guest_path_at, this never joins the host root. */
static int guest_norm_at(cpu *c, int dirfd, const char *name, char *out, size_t cap) {
    if (!name[0]) return -ENOENT;
    char base[PATH_MAX], joined[PATH_MAX], norm[PATH_MAX];
    if (name[0] == '/') {
        return guest_abs(name, out, cap);
    }
    if (dirfd == AT_FDCWD) {
        snprintf(base, sizeof(base), "%s", c->cwd);
    } else {
        if (dirfd < 0 || dirfd >= 16) return -EBADF;
        if (c->fd_kind[dirfd] == 1) {
            /* object node fd: derive its guest path from the node table only */
            uint64_t nid = c->fd_node[dirfd];
            if (nid == 0 || nid >= g_obj.node_count) return -EBADF;
            /* walk parents to reconstruct the path; fallback "/" if root */
            char tmp[PATH_MAX] = "";
            size_t used = 0;
            uint64_t cur = nid;
            char *parts[64];
            int np = 0;
            while (cur && cur != g_obj.root_id && np < 64) {
                parts[np++] = (char *)g_obj.nodes[cur].name;
                cur = g_obj.nodes[cur].parent;
            }
            while (np) {
                const char *pn = parts[--np];
                size_t pl = strlen(pn);
                if (used + 1 + pl >= sizeof(tmp)) return -ENAMETOOLONG;
                tmp[used++] = '/';
                memcpy(tmp + used, pn, pl);
                used += pl;
            }
            if (used == 0) tmp[used++] = '/';
            tmp[used] = 0;
            snprintf(base, sizeof(base), "%s", tmp);
        } else {
            if (c->fds[dirfd] < 0 || !c->fdpath[dirfd][0]) return -EBADF;
            const char *hp = c->fdpath[dirfd];
            size_t rl = strlen(c->root);
            if (!under_root(c, hp)) return -EBADF;
            if (strlen(hp) == rl) snprintf(base, sizeof(base), "/");
            else snprintf(base, sizeof(base), "%s", hp + rl);
        }
    }
    size_t bl = strlen(base), nl = strlen(name);
    if (bl + 1 + nl >= sizeof(joined)) return -ENAMETOOLONG;
    memcpy(joined, base, bl);
    joined[bl] = '/';
    memcpy(joined + bl + 1, name, nl + 1);
    return guest_abs(joined, norm, sizeof(norm)) == 0
               ? (strlen(norm) < cap ? (snprintf(out, cap, "%s", norm), 0) : -ENAMETOOLONG)
               : -ENAMETOOLONG;
}

static int open_obj(cpu *c, uint64_t nid) {
    for (int i = 3; i < 16; i++) {
        if (c->fds[i] < 0) {
            c->fds[i] = -1;
            c->fdpath[i][0] = 0;
            c->fd_kind[i] = 1;
            c->fd_node[i] = nid;
            c->fd_off[i] = 0;
            return i;
        }
    }
    return -1;
}

static long obj_read(cpu *c, int gfd, uint8_t *buf, size_t len) {
    ssize_t n = mkobj_read(&g_obj, c->fd_node[gfd], c->fd_off[gfd], buf, len);
    if (n < 0) return -EINVAL;
    c->fd_off[gfd] += (uint64_t)n;
    return (long)n;
}

static long obj_lseek(cpu *c, int gfd, uint64_t off, int whence) {
    uint64_t size = g_obj.nodes[c->fd_node[gfd]].object_size;
    uint64_t base = c->fd_off[gfd];
    uint64_t npos;
    switch (whence) {
        case SEEK_SET: npos = off; break;
        case SEEK_CUR: npos = base + off; break;
        case SEEK_END: npos = size + off; break;
        default: return -EINVAL;
    }
    c->fd_off[gfd] = npos;
    return (long)npos;
}

static uint8_t obj_dtype(uint8_t t) {
    switch (t) {
        case MKOBJ_T_FILE: return DT_REG;
        case MKOBJ_T_DIR: return DT_DIR;
        case MKOBJ_T_SYMLINK: return DT_LNK;
        case MKOBJ_T_CHR: return DT_CHR;
        case MKOBJ_T_BLK: return DT_BLK;
        case MKOBJ_T_FIFO: return DT_FIFO;
        case MKOBJ_T_SOCK: return DT_SOCK;
    }
    return DT_UNKNOWN;
}

static long obj_getdents(cpu *c, int gfd, uint8_t *buf, size_t len) {
    uint64_t nid = c->fd_node[gfd];
    size_t used = 0;
    uint64_t child = c->fd_off[gfd] ? g_obj.next_sibling[c->fd_off[gfd]]
                                    : g_obj.first_child[nid];
    while (child) {
        mkobj_node *n = &g_obj.nodes[child];
        size_t namelen = n->name_len;
        unsigned short reclen = (unsigned short)(19 + namelen);
        reclen = (unsigned short)((reclen + 7) & ~7u);
        if (used + reclen > len) break;
        uint64_t ino = n->id;
        int64_t off = (int64_t)child;
        memcpy(buf + used, &ino, 8);
        memcpy(buf + used + 8, &off, 8);
        unsigned short rl = reclen;
        memcpy(buf + used + 16, &rl, 2);
        buf[used + 18] = obj_dtype(n->type);
        memcpy(buf + used + 19, n->name, namelen);
        buf[used + 19 + namelen] = 0;
        used += reclen;
        c->fd_off[gfd] = child;
        child = g_obj.next_sibling[child];
    }
    return (long)used;
}

/* Refuse mutation of a read-only object-store path. Returns 0 if the write
 * may proceed through the host layer, or a negative errno. */
static int mk_ro_check(cpu *c, int dirfd, const char *guest) {
    if (!mk_obj_ready()) return 0;
    char norm[PATH_MAX];
    int e = guest_norm_at(c, dirfd, guest, norm, sizeof(norm));
    if (e != 0) return e;
    if (!mk_is_writable_mount(norm) && mkobj_lookup(&g_obj, norm)) return -EROFS;
    return 0;
}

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
    if (getenv("A64_DEBUG")) fprintf(stderr, "[mk do_openat \"%s\" dirfd=%d flags=%x]\n", guest, dirfd, flags);
    if (mk_obj_ready()) {
        char norm[PATH_MAX];
        int e = guest_norm_at(c, dirfd, guest, norm, sizeof(norm));
        if (e != 0) return e;
        if (!mk_is_writable_mount(norm)) {
            uint64_t nid = mkobj_lookup(&g_obj, norm);
            if (nid) {
                if (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND))
                    return -EROFS;
                if ((flags & O_DIRECTORY) && g_obj.nodes[nid].type != MKOBJ_T_DIR)
                    return -ENOTDIR;
                return open_obj(c, nid);
            }
            return -ENOENT;
        }
    }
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


/* Object-store aware stat for a guest path (used by statx). */
static int mk_stat_guest(cpu *c, int dirfd, const char *name, int flags, struct stat *st) {
    memset(st, 0, sizeof(*st));
    if (!name[0] && (flags & AT_EMPTY_PATH)) {
        if (mk_obj_ready() && dirfd >= 0 && dirfd < 16 && c->fd_kind[dirfd] == 1) {
            return mkobj_stat(&g_obj, c->fd_node[dirfd], st) == 0 ? 0 : -EBADF;
        }
        int hfd = guest_fd(c, dirfd);
        if (hfd < 0) return -EBADF;
        return fstat(hfd, st) < 0 ? -errno : 0;
    }
    if (mk_obj_ready()) {
        char norm[PATH_MAX];
        int e = guest_norm_at(c, dirfd, name, norm, sizeof(norm));
        if (e != 0) return e;
        if (!mk_is_writable_mount(norm)) {
            uint64_t nid = mkobj_lookup(&g_obj, norm);
            if (!nid) return -ENOENT;
            return mkobj_stat(&g_obj, nid, st) == 0 ? 0 : -ENOENT;
        }
    }
    char host[PATH_MAX], real[PATH_MAX];
    int e = guest_path_at(c, dirfd, name, host, sizeof(host));
    if (e != 0) return e;
    int hflags = flags & (AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH);
    e = secure_host_path(c, host, (hflags & AT_SYMLINK_NOFOLLOW) ? 0 : 1, real, sizeof(real));
    if (e != 0) return e;
    if (fstatat(AT_FDCWD, real, st, hflags) < 0) return -errno;
    return 0;
}

static void mk_fill_statx(uint8_t *p, const struct stat *st) {
    memset(p, 0, 160);
    uint32_t u32; uint64_t u64; uint16_t u16;
    u32 = 0x7ff; memcpy(p + 0, &u32, 4);            /* STATX_BASIC_STATS */
    u32 = 4096;  memcpy(p + 4, &u32, 4);            /* blksize */
    u64 = 0;     memcpy(p + 8, &u64, 8);            /* attributes */
    u32 = (uint32_t)st->st_nlink; memcpy(p + 16, &u32, 4);
    u32 = (uint32_t)st->st_uid;   memcpy(p + 20, &u32, 4);
    u32 = (uint32_t)st->st_gid;   memcpy(p + 24, &u32, 4);
    u16 = (uint16_t)st->st_mode;  memcpy(p + 28, &u16, 2);
    u16 = 0;                      memcpy(p + 30, &u16, 2);
    u64 = (uint64_t)st->st_ino;   memcpy(p + 32, &u64, 8);
    u64 = (uint64_t)st->st_size;  memcpy(p + 40, &u64, 8);
    u64 = (uint64_t)st->st_blocks; memcpy(p + 48, &u64, 8);
    u64 = 0;                      memcpy(p + 56, &u64, 8);
    struct { int64_t sec; uint32_t nsec; int32_t rsv; } ts;
    ts.sec = st->st_atime; ts.nsec = 0; ts.rsv = 0; memcpy(p + 64, &ts, 16);
    memset(p + 80, 0, 16);
    ts.sec = st->st_ctime; memcpy(p + 96, &ts, 16);
    ts.sec = st->st_mtime; memcpy(p + 112, &ts, 16);
    u32 = (uint32_t)major(st->st_rdev); memcpy(p + 128, &u32, 4);
    u32 = (uint32_t)minor(st->st_rdev); memcpy(p + 132, &u32, 4);
    u32 = (uint32_t)major(st->st_dev);  memcpy(p + 136, &u32, 4);
    u32 = (uint32_t)minor(st->st_dev);  memcpy(p + 140, &u32, 4);
    u64 = 0; memcpy(p + 144, &u64, 8);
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


static void sb_put16(uint8_t *p, size_t off, uint16_t v) { memcpy(p + off, &v, 2); }
static void sb_put32(uint8_t *p, size_t off, uint32_t v) { memcpy(p + off, &v, 4); }
static void sb_put64(uint8_t *p, size_t off, uint64_t v) { memcpy(p + off, &v, 8); }
static void sb_time(uint8_t *p, size_t off, const struct timespec *ts) {
    sb_put64(p, off, (uint64_t)ts->tv_sec);
    sb_put64(p, off + 8, (uint64_t)ts->tv_nsec);
}


int mk_syscall(cpu *c) {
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
                int gfd = (int)fd;
                if (gfd >= 0 && gfd < 16 && c->fd_kind[gfd] == 1) {
                    set_reg(c, 0, (uint64_t)-EROFS); return 0;
                }
                int hfd = guest_fd(c, gfd);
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
                int ro = mk_ro_check(c, newdir, linkg);
                if (ro != 0) { set_reg(c, 0, (uint64_t)ro); return 0; }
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
                int ro = mk_ro_check(c, olddir, g1);
                if (ro == 0) ro = mk_ro_check(c, newdir, g2);
                if (ro != 0) { set_reg(c, 0, (uint64_t)ro); return 0; }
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
                int ro = mk_ro_check(c, dirfd, guest);
                if (ro != 0) { set_reg(c, 0, (uint64_t)ro); return 0; }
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
                int ro = mk_ro_check(c, AT_FDCWD, guest);
                if (ro != 0) { set_reg(c, 0, (uint64_t)ro); return 0; }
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
                int ro = mk_ro_check(c, dirfd, guest);
                if (ro != 0) { set_reg(c, 0, (uint64_t)ro); return 0; }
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
                int ro = mk_ro_check(c, olddir, g1);
                if (ro == 0) ro = mk_ro_check(c, newdir, g2);
                if (ro != 0) { set_reg(c, 0, (uint64_t)ro); return 0; }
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
                if (mk_obj_ready()) {
                    if ((flags & AT_EMPTY_PATH) && guest[0] == 0 && dirfd >= 0 &&
                        dirfd < 16 && c->fd_kind[dirfd] == 1) {
                        if (mkobj_stat(&g_obj, c->fd_node[dirfd], &st) != 0) {
                            set_reg(c, 0, (uint64_t)-EBADF); return 0;
                        }
                        goto statx_fill;
                    }
                    char norm[PATH_MAX];
                    int e = guest_norm_at(c, dirfd, guest, norm, sizeof(norm));
                    if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                    if (!mk_is_writable_mount(norm)) {
                        uint64_t nid = mkobj_lookup(&g_obj, norm);
                        if (!nid) { set_reg(c, 0, (uint64_t)-ENOENT); return 0; }
                        if (mkobj_stat(&g_obj, nid, &st) != 0) {
                            set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                        }
                        goto statx_fill;
                    }
                }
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
statx_fill:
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
                char guest[PATH_MAX];
                if (guest_str(c, pathva, guest, sizeof(guest)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                if (mk_obj_ready()) {
                    char norm[PATH_MAX];
                    int e = guest_norm_at(c, dirfd, guest, norm, sizeof(norm));
                    if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                    if (!mk_is_writable_mount(norm)) {
                        uint64_t nid = mkobj_lookup(&g_obj, norm);
                        if (!nid) { set_reg(c, 0, (uint64_t)-ENOENT); return 0; }
                        if (mode & W_OK) { set_reg(c, 0, (uint64_t)-EROFS); return 0; }
                        set_reg(c, 0, 0);
                        return 0;
                    }
                }
                char host[PATH_MAX], real[PATH_MAX];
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
                if (gfd < 0 || gfd >= 16 || c->fds[gfd] < 0) {
                    set_reg(c, 0, (uint64_t)-EBADF); return 0;
                }
                if (c->fd_kind[gfd] == 1) {
                    c->fds[gfd] = -1;
                    c->fdpath[gfd][0] = 0;
                    c->fd_kind[gfd] = 0;
                    c->fd_node[gfd] = 0;
                    c->fd_off[gfd] = 0;
                    set_reg(c, 0, 0);
                    return 0;
                }
                int hfd = c->fds[gfd];
                int r = close(hfd);
                c->fds[gfd] = -1;
                c->fdpath[gfd][0] = 0;
                set_reg(c, 0, r < 0 ? (uint64_t)-errno : 0);
                return 0;
            }
            if (nr == 8) { /* lseek */
                int gfd = (int)reg(c, 7);
                if (gfd >= 0 && gfd < 16 && c->fd_kind[gfd] == 1) {
                    long r = obj_lseek(c, gfd, reg(c, 6), (int)reg(c, 2));
                    set_reg(c, 0, (uint64_t)(int64_t)r);
                    return 0;
                }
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
                int gfd = (int)fd;
                if (gfd >= 0 && gfd < 16 && c->fd_kind[gfd] == 1) {
                    long n = obj_read(c, gfd, p, (size_t)len);
                    set_reg(c, 0, (uint64_t)(int64_t)n);
                    return 0;
                }
                int hfd = guest_fd(c, gfd);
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
                if (mk_obj_ready()) {
                    char norm[PATH_MAX];
                    int e = guest_norm_at(c, dirfd, name, norm, sizeof(norm));
                    if (e == 0 && !mk_is_writable_mount(norm)) {
                        uint64_t nid = mkobj_lookup(&g_obj, norm);
                        if (nid) {
                            ssize_t r = mkobj_readlink(&g_obj, nid, (char *)p, (size_t)len);
                            set_reg(c, 0, (uint64_t)(int64_t)r);
                            return 0;
                        }
                        set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                    }
                }
                int r = readlink_guest(c, dirfd, name, p, (size_t)len);
                set_reg(c, 0, (uint64_t)(int64_t)r);
                return 0;
            }
            if (nr == 4 || nr == 6) { /* stat / lstat */
                uint64_t pathva = reg(c, 7), stva = reg(c, 6);
                char name[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                uint8_t *p = guest_ptr(c, stva, sizeof(struct stat));
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct stat st;
                if (mk_obj_ready()) {
                    char norm[PATH_MAX];
                    int e = guest_norm_at(c, AT_FDCWD, name, norm, sizeof(norm));
                    if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                    if (!mk_is_writable_mount(norm)) {
                        uint64_t nid = mkobj_lookup(&g_obj, norm);
                        if (nid) {
                            if (mkobj_stat(&g_obj, nid, &st) != 0) {
                                set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                            }
                            memcpy(p, &st, sizeof(st));
                            set_reg(c, 0, 0);
                            return 0;
                        }
                        set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                    }
                }
                char host[PATH_MAX], real[PATH_MAX];
                if (guest_path_at(c, AT_FDCWD, name, host, sizeof(host)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                }
                int se = secure_host_path(c, host, (nr == 6) ? 0 : 1, real, sizeof(real));
                if (se != 0) { set_reg(c, 0, (uint64_t)se); return 0; }
                int r = (nr == 6) ? lstat(real, &st) : stat(real, &st);
                if (r < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                memcpy(p, &st, sizeof(st));
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 5) { /* fstat */
                int gfd = (int)reg(c, 7);
                uint64_t stva = reg(c, 6);
                uint8_t *p = guest_ptr(c, stva, sizeof(struct stat));
                if (gfd < 0 || gfd >= 16 || c->fds[gfd] < 0) {
                    set_reg(c, 0, (uint64_t)-EBADF); return 0;
                }
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct stat st;
                if (c->fd_kind[gfd] == 1) {
                    if (mkobj_stat(&g_obj, c->fd_node[gfd], &st) != 0) {
                        set_reg(c, 0, (uint64_t)-EBADF); return 0;
                    }
                } else {
                    if (fstat(c->fds[gfd], &st) < 0) { set_reg(c, 0, (uint64_t)-errno); return 0; }
                }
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
                char name[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                uint8_t *p = guest_ptr(c, stva, sizeof(struct stat));
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct stat st;
                if (mk_obj_ready()) {
                    if (!name[0] && (flags & AT_EMPTY_PATH) && dirfd >= 0 &&
                        dirfd < 16 && c->fd_kind[dirfd] == 1) {
                        if (mkobj_stat(&g_obj, c->fd_node[dirfd], &st) != 0) {
                            set_reg(c, 0, (uint64_t)-EBADF); return 0;
                        }
                        memcpy(p, &st, sizeof(st));
                        set_reg(c, 0, 0);
                        return 0;
                    }
                    char norm[PATH_MAX];
                    int e = guest_norm_at(c, dirfd, name, norm, sizeof(norm));
                    if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                    if (!mk_is_writable_mount(norm)) {
                        uint64_t nid = mkobj_lookup(&g_obj, norm);
                        if (!nid) { set_reg(c, 0, (uint64_t)-ENOENT); return 0; }
                        if (mkobj_stat(&g_obj, nid, &st) != 0) {
                            set_reg(c, 0, (uint64_t)-ENOENT); return 0;
                        }
                        memcpy(p, &st, sizeof(st));
                        set_reg(c, 0, 0);
                        return 0;
                    }
                }
                char host[PATH_MAX];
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

            if (nr == 332) { /* statx */
                int dirfd = (int)reg(c, 7);
                uint64_t pathva = reg(c, 6), bufva = reg(c, 8);
                int flags = (int)reg(c, 2);
                char name[PATH_MAX];
                if (guest_str(c, pathva, name, sizeof(name)) != 0) {
                    set_reg(c, 0, (uint64_t)-ENAMETOOLONG); return 0;
                }
                uint8_t *p = guest_ptr(c, bufva, 160);
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                struct stat st;
                int e = mk_stat_guest(c, dirfd, name, flags, &st);
                if (e != 0) { set_reg(c, 0, (uint64_t)e); return 0; }
                mk_fill_statx(p, &st);
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 217) { /* getdents64 */
                int gfd = (int)reg(c, 7);
                uint64_t buf = reg(c, 6), len = reg(c, 2);
                uint8_t *p = guest_ptr(c, buf, len);
                if (gfd < 0 || gfd >= 16 || c->fds[gfd] < 0) {
                    set_reg(c, 0, (uint64_t)-EBADF); return 0;
                }
                if (!p) { set_reg(c, 0, (uint64_t)-EFAULT); return 0; }
                if (c->fd_kind[gfd] == 1) {
                    long n = obj_getdents(c, gfd, p, (size_t)len);
                    set_reg(c, 0, (uint64_t)(int64_t)n);
                    return 0;
                }
                int hfd = c->fds[gfd];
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
                snprintf(u.machine, sizeof(u.machine), "aarch64");
                memcpy(p, &u, sizeof(u));
                set_reg(c, 0, 0);
                return 0;
            }
            if (nr == 102 || nr == 107) { set_reg(c, 0, 1000); return 0; } /* getuid/geteuid */
            if (nr == 104 || nr == 108) { set_reg(c, 0, 1000); return 0; } /* getgid/getegid */
            if (nr == 105 || nr == 106 || nr == 117 || nr == 119 || nr == 116) { set_reg(c, 0, 0); return 0; } /* set*id */
            if (nr == 39) { set_reg(c, 0, (uint64_t)getpid()); return 0; } /* getpid */
            if (nr == 110) { set_reg(c, 0, (uint64_t)getppid()); return 0; } /* getppid */
            if (nr == 109) { /* setpgid(pid, pgid) */
                int r = setpgid((pid_t)(int)reg(c, 7), (pid_t)(int)reg(c, 6));
                set_reg(c, 0, r < 0 ? (uint64_t)(-errno) : 0);
                return 0;
            }
            if (nr == 111) { set_reg(c, 0, (uint64_t)getpgrp()); return 0; } /* getpgrp */
            if (nr == 112) { set_reg(c, 0, (uint64_t)setsid()); return 0; } /* setsid */
            if (nr == 124) { set_reg(c, 0, (uint64_t)getsid((pid_t)(int)reg(c, 7))); return 0; } /* getsid */
            if (nr == 186) { set_reg(c, 0, (uint64_t)syscall(SYS_gettid)); return 0; } /* gettid */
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
                if (req < c->heap_cur) {
                    uint64_t from = ((req - c->heap_base + 0xFFF) & ~0xFFFull) + c->heap_base;
                    uint64_t used = c->heap_cur - c->heap_base;
                    uint64_t to = c->heap_base + ((used + 0xFFF) & ~0xFFFull);
                    if (to > from) memset(c->heap + (from - c->heap_base), 0, to - from);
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
