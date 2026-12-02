/* Pack a host directory tree into a Motoko object-store container (.mobj).
 *
 * Usage: mkobjstore <root-dir> <out.mobj>
 *
 * The output is Motoko's own format (see kernel/mk/objstore.h). It does not
 * read or write Appine code or data structures.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "../kernel/mk/objstore.h"

typedef struct {
    mkobj_node node;
    char src[4096];   /* source path for regular files */
} entry;

static entry *ents;
static size_t nent, cap;
static uint64_t data_size;

static void add_entry(const mkobj_node *n, const char *src) {
    if (nent == cap) {
        cap = cap ? cap * 2 : 4096;
        ents = realloc(ents, cap * sizeof(*ents));
        if (!ents) { perror("realloc"); exit(1); }
    }
    ents[nent].node = *n;
    if (src) snprintf(ents[nent].src, sizeof(ents[nent].src), "%s", src);
    else ents[nent].src[0] = 0;
    nent++;
}

static uint8_t type_of(mode_t m) {
    switch (m & S_IFMT) {
        case S_IFREG:  return MKOBJ_T_FILE;
        case S_IFDIR:  return MKOBJ_T_DIR;
        case S_IFLNK:  return MKOBJ_T_SYMLINK;
        case S_IFCHR:  return MKOBJ_T_CHR;
        case S_IFBLK:  return MKOBJ_T_BLK;
        case S_IFIFO:  return MKOBJ_T_FIFO;
        case S_IFSOCK: return MKOBJ_T_SOCK;
    }
    return MKOBJ_T_FILE;
}

static void walk(const char *dirpath, uint64_t parent) {
    DIR *d = opendir(dirpath);
    if (!d) { perror(dirpath); return; }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[4096];
        snprintf(full, sizeof(full), "%s/%s", dirpath, de->d_name);
        struct stat sb;
        if (lstat(full, &sb) != 0) { perror(full); continue; }

        mkobj_node n;
        memset(&n, 0, sizeof(n));
        n.id = nent + 1;               /* reserve id 0; root gets id 1 */
        n.parent = parent;
        n.mode = sb.st_mode;
        n.uid = sb.st_uid;
        n.gid = sb.st_gid;
        n.mtime_sec = sb.st_mtim.tv_sec;
        n.mtime_nsec = sb.st_mtim.tv_nsec;
        n.type = type_of(sb.st_mode);
        size_t nl = strlen(de->d_name);
        if (nl >= MKOBJ_MAX_NAME) nl = MKOBJ_MAX_NAME - 1;
        memcpy(n.name, de->d_name, nl);
        n.name_len = (uint8_t)nl;

        if (n.type == MKOBJ_T_FILE) {
            n.object_off = data_size;
            n.object_size = (uint64_t)sb.st_size;
            data_size += (uint64_t)sb.st_size;
            add_entry(&n, full);
        } else if (n.type == MKOBJ_T_SYMLINK) {
            ssize_t r = readlink(full, n.link, MKOBJ_MAX_LINK - 1);
            if (r < 0) r = 0;
            n.link[r] = 0;
            add_entry(&n, NULL);
        } else {
            add_entry(&n, NULL);
        }
        uint64_t myid = n.id;

        if (n.type == MKOBJ_T_DIR) walk(full, myid);
    }
    closedir(d);
}

static void wr64b(FILE *f, uint64_t v) { fwrite(&v, 8, 1, f); }
static void wr32b(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }

static void write_node_rec(FILE *f, const mkobj_node *n) {
    uint8_t raw[MKOBJ_NODE_SIZE];
    memset(raw, 0, sizeof(raw));
    memcpy(raw + 0, &n->id, 8);
    memcpy(raw + 8, &n->parent, 8);
    memcpy(raw + 16, &n->object_off, 8);
    memcpy(raw + 24, &n->object_size, 8);
    memcpy(raw + 32, &n->mode, 4);
    memcpy(raw + 36, &n->uid, 4);
    memcpy(raw + 40, &n->gid, 4);
    memcpy(raw + 44, &n->mtime_sec, 8);
    memcpy(raw + 52, &n->mtime_nsec, 8);
    raw[60] = n->type;
    raw[61] = n->name_len;
    memcpy(raw + 64, n->name, n->name_len);
    memcpy(raw + 192, n->link, MKOBJ_MAX_LINK);
    fwrite(raw, sizeof(raw), 1, f);
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <root-dir> <out.mobj>\n", argv[0]);
        return 2;
    }
    const char *root = argv[1];
    const char *out = argv[2];

    struct stat rs;
    if (lstat(root, &rs) != 0 || !S_ISDIR(rs.st_mode)) {
        fprintf(stderr, "mkobjstore: %s is not a directory\n", root);
        return 2;
    }

    /* root node id = 1 */
    mkobj_node rootnode;
    memset(&rootnode, 0, sizeof(rootnode));
    rootnode.id = 1;
    rootnode.parent = 0;
    rootnode.mode = rs.st_mode;
    rootnode.uid = rs.st_uid;
    rootnode.gid = rs.st_gid;
    rootnode.mtime_sec = rs.st_mtim.tv_sec;
    rootnode.mtime_nsec = rs.st_mtim.tv_nsec;
    rootnode.type = MKOBJ_T_DIR;
    rootnode.name_len = 0;
    add_entry(&rootnode, NULL);

    walk(root, 1);

    FILE *f = fopen(out, "wb");
    if (!f) { perror(out); return 1; }

    uint64_t node_count = nent + 1;       /* include slot 0 */
    uint64_t data_offset = 40 + node_count * MKOBJ_NODE_SIZE;

    fwrite("MKOBS", 5, 1, f);
    uint8_t ver = MKOBJ_VERSION;
    fwrite(&ver, 1, 1, f);
    uint8_t pad[2] = {0, 0};
    fwrite(pad, 2, 1, f);
    wr64b(f, node_count);
    wr64b(f, data_offset);
    wr64b(f, 1);                          /* root id */
    uint64_t zero = 0;
    wr64b(f, zero);                       /* reserved, keep 40-byte header */

    /* slot 0 is unused */
    mkobj_node empty;
    memset(&empty, 0, sizeof(empty));
    write_node_rec(f, &empty);
    for (size_t i = 0; i < nent; i++) write_node_rec(f, &ents[i].node);

    /* object data section, in node order (object_off is already cumulative) */
    for (size_t i = 0; i < nent; i++) {
        if (ents[i].node.type != MKOBJ_T_FILE) continue;
        int sfd = open(ents[i].src, O_RDONLY | O_CLOEXEC);
        if (sfd < 0) { perror(ents[i].src); continue; }
        char buf[65536];
        ssize_t r;
        while ((r = read(sfd, buf, sizeof(buf))) > 0) {
            if (fwrite(buf, 1, (size_t)r, f) != (size_t)r) {
                perror("fwrite"); return 1;
            }
        }
        close(sfd);
    }

    fclose(f);
    fprintf(stderr, "mkobjstore: %zu nodes, %llu data bytes -> %s\n",
            nent, (unsigned long long)data_size, out);
    return 0;
}
