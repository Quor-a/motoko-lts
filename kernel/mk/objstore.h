/* Motoko object store: rootfs as a packed object container + in-memory node
 * table. The guest path is resolved against the node table only; the host is
 * never asked to join a guest path and never runs realpath() as a gate.
 *
 * This is Motoko's own format and implementation. It records the same concept
 * as Appine (object store + node table + object handles) but shares no source,
 * structure layout, or file name with it.
 */
#ifndef MOTOKO_OBJSTORE_H
#define MOTOKO_OBJSTORE_H

#include <stdint.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>

#define MKOBJ_MAGIC0 "MKOBS"          /* 5 bytes */
#define MKOBJ_VERSION 1
#define MKOBJ_NODE_SIZE 256           /* fixed-size node record, easy indexing */
#define MKOBJ_MAX_NAME 128
#define MKOBJ_MAX_LINK 64

/* node types, ordered to match the low bits of st_mode where possible */
enum {
    MKOBJ_T_FILE = 0,
    MKOBJ_T_DIR  = 1,
    MKOBJ_T_SYMLINK = 2,
    MKOBJ_T_CHR  = 3,
    MKOBJ_T_BLK  = 4,
    MKOBJ_T_FIFO = 5,
    MKOBJ_T_SOCK = 6,
};

typedef struct {
    uint64_t id;
    uint64_t parent;
    uint64_t object_off;    /* absolute offset in the container's data section */
    uint64_t object_size;   /* byte length of the object content */
    uint32_t mode;          /* st_mode (type + permission bits) */
    uint32_t uid, gid;
    int64_t  mtime_sec, mtime_nsec;
    uint8_t  type;
    uint8_t  name_len;
    char     name[MKOBJ_MAX_NAME];
    char     link[MKOBJ_MAX_LINK];   /* symlink target, else empty */
} mkobj_node;

typedef struct {
    int fd;                 /* open container file descriptor (host) */
    uint64_t node_count;
    uint64_t data_offset;   /* absolute file offset of the object data section */
    uint64_t root_id;
    mkobj_node *nodes;      /* nodes[1 .. node_count-1], nodes[0] unused */
    uint64_t *first_child;  /* first_child[id] */
    uint64_t *next_sibling; /* next_sibling[id] */
} mkobj_store;

/* Load a .mobj container. Returns 0 on success, -1 on error. */
int mkobj_load(mkobj_store *st, const char *path);
void mkobj_free(mkobj_store *st);

/* Resolve an absolute, already-normalized guest path ("/" or "/a/b") to a node
 * id. Returns 0 when not found. Does not follow symlinks. */
uint64_t mkobj_lookup(mkobj_store *st, const char *path);

/* Fill a host struct stat from a node. Returns 0 on success, -1 on error. */
int mkobj_stat(mkobj_store *st, uint64_t nid, struct stat *sb);

/* Read object content at a byte offset. Returns bytes read (>=0) or -1. */
ssize_t mkobj_read(mkobj_store *st, uint64_t nid, uint64_t off,
                   void *buf, size_t len);

/* Iterate a directory node's children. Caller passes *it = 0 initially. Each
 * call returns a child node id, or 0 when done. */
uint64_t mkobj_next_child(mkobj_store *st, uint64_t nid, uint64_t *it);

/* Convenience: read the symlink target into buf (NUL-terminated if it fits).
 * Returns target length, or -1 if nid is not a symlink. */
ssize_t mkobj_readlink(mkobj_store *st, uint64_t nid, char *buf, size_t cap);

#endif /* MOTOKO_OBJSTORE_H */
