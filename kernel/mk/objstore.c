/* Motoko object store: container loader + in-memory node table.
 * See objstore.h for the format contract. This file is Motoko's own code. */
#define _GNU_SOURCE
#include "objstore.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint64_t rd64(const uint8_t *p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

static uint32_t rd32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

/* Serialized node layout (little-endian, fixed 256 bytes). */
#define NOFF_ID        0
#define NOFF_PARENT    8
#define NOFF_OBJ_OFF   16
#define NOFF_OBJ_SIZE  24
#define NOFF_MODE      32
#define NOFF_UID       36
#define NOFF_GID       40
#define NOFF_MTIME_SEC 44
#define NOFF_MTIME_NS  52
#define NOFF_TYPE      60
#define NOFF_NAME_LEN  61
#define NOFF_NAME      64
#define NOFF_LINK      192

static int read_node(int fd, uint64_t idx, uint64_t base, mkobj_node *n) {
    uint8_t raw[MKOBJ_NODE_SIZE];
    ssize_t r = pread(fd, raw, sizeof(raw), base + idx * MKOBJ_NODE_SIZE);
    if (r != (ssize_t)sizeof(raw)) return -1;
    n->id          = rd64(raw + NOFF_ID);
    n->parent      = rd64(raw + NOFF_PARENT);
    n->object_off  = rd64(raw + NOFF_OBJ_OFF);
    n->object_size = rd64(raw + NOFF_OBJ_SIZE);
    n->mode        = rd32(raw + NOFF_MODE);
    n->uid         = rd32(raw + NOFF_UID);
    n->gid         = rd32(raw + NOFF_GID);
    n->mtime_sec   = (int64_t)rd64(raw + NOFF_MTIME_SEC);
    n->mtime_nsec  = (int64_t)rd64(raw + NOFF_MTIME_NS);
    n->type        = raw[NOFF_TYPE];
    n->name_len    = raw[NOFF_NAME_LEN];
    if (n->name_len >= MKOBJ_MAX_NAME) n->name_len = MKOBJ_MAX_NAME - 1;
    memcpy(n->name, raw + NOFF_NAME, n->name_len);
    n->name[n->name_len] = 0;
    memcpy(n->link, raw + NOFF_LINK, MKOBJ_MAX_LINK);
    n->link[MKOBJ_MAX_LINK - 1] = 0;
    return 0;
}

int mkobj_load(mkobj_store *st, const char *path) {
    memset(st, 0, sizeof(*st));
    st->fd = open(path, O_RDONLY | O_CLOEXEC);
    if (st->fd < 0) return -1;

    uint8_t hdr[40];
    if (pread(st->fd, hdr, sizeof(hdr), 0) != (ssize_t)sizeof(hdr)) goto fail;
    if (memcmp(hdr, MKOBJ_MAGIC0, 5) != 0) goto fail;
    if (hdr[5] != MKOBJ_VERSION) goto fail;
    st->node_count  = rd64(hdr + 8);
    st->data_offset = rd64(hdr + 16);
    st->root_id     = rd64(hdr + 24);

    st->nodes = calloc(st->node_count, sizeof(mkobj_node));
    st->first_child = calloc(st->node_count, sizeof(uint64_t));
    st->next_sibling = calloc(st->node_count, sizeof(uint64_t));
    if (!st->nodes || !st->first_child || !st->next_sibling) goto fail;

    uint64_t base = 40; /* header size */
    for (uint64_t i = 1; i < st->node_count; i++) {
        if (read_node(st->fd, i, base, &st->nodes[i]) != 0) goto fail;
    }
    for (uint64_t i = 1; i < st->node_count; i++) {
        uint64_t p = st->nodes[i].parent;
        if (p == 0 || p >= st->node_count) continue;
        st->next_sibling[i] = st->first_child[p];
        st->first_child[p] = i;
    }
    return 0;

fail:
    mkobj_free(st);
    return -1;
}

void mkobj_free(mkobj_store *st) {
    if (st->fd >= 0) close(st->fd);
    free(st->nodes);
    free(st->first_child);
    free(st->next_sibling);
    memset(st, 0, sizeof(*st));
    st->fd = -1;
}

static uint64_t lookup_at(mkobj_store *st, uint64_t cur, const char *path, int depth);

uint64_t mkobj_lookup(mkobj_store *st, const char *path) {
    if (!st->nodes || st->node_count == 0) return 0;
    if (!path || path[0] != '/') return 0;
    return lookup_at(st, st->root_id, path, 0);
}

/* Resolve one path segment (plus the rest) from `cur`, following symlinks.
 * `.` is skipped and `..` walks the parent pointer so the node table stays the
 * only source of truth; the host directory is never consulted. */
static uint64_t lookup_at(mkobj_store *st, uint64_t cur, const char *path, int depth) {
    if (depth > 40) return 0;
    if (!path) return 0;
    while (*path == '/') path++;
    if (!*path) return cur;

    const char *q = path;
    while (*q && *q != '/') q++;
    size_t n = (size_t)(q - path);
    const char *rest = (*q == '/') ? q + 1 : "";

    if (n == 1 && path[0] == '.') return lookup_at(st, cur, rest, depth);
    if (n == 2 && path[0] == '.' && path[1] == '.') {
        uint64_t p = (cur && cur < st->node_count) ? st->nodes[cur].parent : 0;
        if (!p) return 0;
        return lookup_at(st, p, rest, depth);
    }

    uint64_t child = st->first_child[cur];
    while (child) {
        mkobj_node *cn = &st->nodes[child];
        if (cn->name_len == n && memcmp(cn->name, path, n) == 0) break;
        child = st->next_sibling[child];
    }
    if (!child) return 0;

    if (st->nodes[child].type == MKOBJ_T_SYMLINK) {
        const char *t = st->nodes[child].link;
        uint64_t base = (t[0] == '/') ? st->root_id : cur;
        uint64_t resolved = lookup_at(st, base, t, depth + 1);
        if (!resolved) return 0;
        return lookup_at(st, resolved, rest, depth + 1);
    }
    return *rest ? lookup_at(st, child, rest, depth) : child;
}

int mkobj_stat(mkobj_store *st, uint64_t nid, struct stat *sb) {
    if (nid == 0 || nid >= st->node_count) return -1;
    mkobj_node *n = &st->nodes[nid];
    memset(sb, 0, sizeof(*sb));
    sb->st_mode = n->mode;
    sb->st_uid = n->uid;
    sb->st_gid = n->gid;
    sb->st_size = (off_t)(n->type == MKOBJ_T_SYMLINK ? strlen(n->link) : n->object_size);
    sb->st_ino = n->id;
    sb->st_nlink = (n->type == MKOBJ_T_DIR) ? 2 : 1;
    sb->st_blksize = 4096;
    sb->st_blocks = (sb->st_size + 511) / 512;
    sb->st_mtim.tv_sec = n->mtime_sec;
    sb->st_mtim.tv_nsec = n->mtime_nsec;
    sb->st_atim = sb->st_mtim;
    sb->st_ctim = sb->st_mtim;
    return 0;
}

ssize_t mkobj_read(mkobj_store *st, uint64_t nid, uint64_t off,
                   void *buf, size_t len) {
    if (nid == 0 || nid >= st->node_count) return -1;
    mkobj_node *n = &st->nodes[nid];
    if (n->type != MKOBJ_T_FILE) return -1;
    if (off >= n->object_size) return 0;
    uint64_t avail = n->object_size - off;
    if ((uint64_t)len > avail) len = (size_t)avail;
    uint64_t pos = st->data_offset + n->object_off + off;
    ssize_t r = pread(st->fd, buf, len, (off_t)pos);
    return r;
}

uint64_t mkobj_next_child(mkobj_store *st, uint64_t nid, uint64_t *it) {
    if (!it || nid == 0 || nid >= st->node_count) return 0;
    uint64_t child = *it ? st->next_sibling[*it] : st->first_child[nid];
    *it = child;
    return child;
}

ssize_t mkobj_readlink(mkobj_store *st, uint64_t nid, char *buf, size_t cap) {
    if (nid == 0 || nid >= st->node_count) return -1;
    mkobj_node *n = &st->nodes[nid];
    if (n->type != MKOBJ_T_SYMLINK) return -1;
    size_t l = strlen(n->link);
    if (cap) {
        size_t c = l < cap - 1 ? l : cap - 1;
        memcpy(buf, n->link, c);
        buf[c] = 0;
    }
    return (ssize_t)l;
}
