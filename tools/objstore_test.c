/* Standalone object-store sanity test: load a .mobj and exercise lookup,
 * stat, read, readlink and directory iteration. Not part of the runtime. */
#include <stdio.h>
#include <string.h>
#include "../kernel/mk/objstore.h"

static const char *typename(uint8_t t) {
    switch (t) {
        case MKOBJ_T_FILE: return "file";
        case MKOBJ_T_DIR: return "dir";
        case MKOBJ_T_SYMLINK: return "symlink";
        case MKOBJ_T_CHR: return "chr";
        case MKOBJ_T_BLK: return "blk";
        case MKOBJ_T_FIFO: return "fifo";
        case MKOBJ_T_SOCK: return "sock";
    }
    return "?";
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <container.mobj> [path ...]\n", argv[0]); return 2; }
    mkobj_store st;
    if (mkobj_load(&st, argv[1]) != 0) { fprintf(stderr, "load failed\n"); return 1; }
    printf("nodes=%llu root=%llu data_off=%llu\n",
           (unsigned long long)st.node_count,
           (unsigned long long)st.root_id,
           (unsigned long long)st.data_offset);

    if (argc >= 3) {
        for (int i = 2; i < argc; i++) {
            uint64_t nid = mkobj_lookup(&st, argv[i]);
            printf("lookup(%s) = %llu\n", argv[i], (unsigned long long)nid);
            if (!nid) continue;
            mkobj_node *n = &st.nodes[nid];
            printf("  name=%s type=%s mode=%o size=%llu\n",
                   n->name, typename(n->type), n->mode,
                   (unsigned long long)n->object_size);
            if (n->type == MKOBJ_T_DIR) {
                uint64_t it = 0, c;
                while ((c = mkobj_next_child(&st, nid, &it))) {
                    printf("    child: %s (%s)\n", st.nodes[c].name, typename(st.nodes[c].type));
                }
            } else if (n->type == MKOBJ_T_SYMLINK) {
                printf("  link -> %s\n", n->link);
            } else if (n->type == MKOBJ_T_FILE && n->object_size <= 128) {
                char buf[129];
                ssize_t r = mkobj_read(&st, nid, 0, buf, sizeof(buf) - 1);
                if (r >= 0) { buf[r] = 0; printf("  content: %s\n", buf); }
            }
        }
    } else {
        /* list root */
        uint64_t it = 0, c;
        printf("root children:\n");
        while ((c = mkobj_next_child(&st, st.root_id, &it))) {
            printf("  %s (%s)\n", st.nodes[c].name, typename(st.nodes[c].type));
        }
    }

    mkobj_free(&st);
    return 0;
}
