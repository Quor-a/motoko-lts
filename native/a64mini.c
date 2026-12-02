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
#include <math.h>
#include <signal.h>
#if defined(__GLIBC__)
#include <execinfo.h>
#endif
#include <sys/stat.h>
#include <sys/wait.h>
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
    struct { uint64_t base, size; uint8_t *host; } maps[64];
    int nmaps;
    uint8_t *image;
    uint64_t image_base, image_size;
    uint64_t phdr_addr;           /* AT_PHDR */
    uint16_t phentsize, phnum;    /* AT_PHENT / AT_PHNUM */
    uint64_t entry;               /* AT_ENTRY */
    uint8_t *interp;              /* dynamic linker image (ld-linux-aarch64) */
    uint64_t interp_base, interp_size, interp_entry;
    uint8_t *stack;
    uint64_t stack_base;
    int exited;
    int exit_code;
#ifdef MOTOKO_MK_BRIDGE
    cpu mk;
    int bridge_ready;
#endif
} a64cpu;

static volatile uint64_t g_watch;
static volatile uint64_t g_watch2;
static uint8_t g_bytes[8];
static a64cpu g_c;
static int g_is_child;   /* set after host fork(): this process is a guest child */
static uint64_t g_exec_count;

static uint64_t g_die_pc;
static void die(const char *msg) {
    fprintf(stderr, "a64mini: %s (pc=%" PRIx64 " pid=%d)\n", msg, g_die_pc, (int)getpid());
    exit(2);
}

/* The heap is a real Linux heap: whole pages are valid up to the requested
 * break, and everything above it is unmapped.  Letting guest code read or
 * write past the break silently is how a stale arena pointer turns into
 * "malloc corruption"; the page-rounded end is what Linux actually maps. */
static uint64_t a64_heap_limit(a64cpu *c) {
    uint64_t used = c->heap_cur > c->heap_base ? c->heap_cur - c->heap_base : 0;
    return c->heap_base + ((used + 0xFFFull) & ~0xFFFull);
}

static uint8_t *a64_guest_ptr(a64cpu *c, uint64_t va, uint64_t len) {
    if (va >= c->image_base && va + len >= va && va + len <= c->image_base + c->image_size)
        return c->image + (va - c->image_base);
    if (c->interp && va >= c->interp_base && va + len >= va && va + len <= c->interp_base + c->interp_size)
        return c->interp + (va - c->interp_base);
    if (c->heap && va >= c->heap_base && va + len >= va && va + len <= a64_heap_limit(c))
        return c->heap + (va - c->heap_base);
    for (int i = 0; i < c->nmaps; i++) {
        if (va >= c->maps[i].base && va + len >= va && va + len <= c->maps[i].base + c->maps[i].size)
            return c->maps[i].host + (va - c->maps[i].base);
    }
    if (va >= c->stack_base && va + len >= va && va + len <= c->stack_base + STACK_SIZE)
        return c->stack + (va - c->stack_base);
    return NULL;
}

static unsigned long g_tot, g_sysseen, g_ring[64], g_ri;
static uint64_t a64_guest_span(a64cpu *c, uint64_t va) {
    if (va >= c->image_base && va <= c->image_base + c->image_size)
        return c->image_base + c->image_size - va;
    if (c->interp && va >= c->interp_base && va <= c->interp_base + c->interp_size)
        return c->interp_base + c->interp_size - va;
    if (c->heap && va >= c->heap_base && va <= a64_heap_limit(c))
        return a64_heap_limit(c) - va;
    for (int i = 0; i < c->nmaps; i++) {
        if (va >= c->maps[i].base && va <= c->maps[i].base + c->maps[i].size)
            return c->maps[i].base + c->maps[i].size - va;
    }
    if (va >= c->stack_base && va <= c->stack_base + STACK_SIZE)
        return c->stack_base + STACK_SIZE - va;
    return 0;
}

static uint64_t g_wpc_lo, g_wpc_hi; static int g_wpc_seen;
static a64cpu *g_cur;
static uint8_t *a64_ptr_hook(uint64_t va, uint64_t len) {
    if (!g_cur) return NULL;
    uint8_t *p = a64_guest_ptr(g_cur, va, len);
    if (!p && getenv("A64_PTR")) {
        fprintf(stderr, "[a64 size=%" PRIx64 " nmaps=%d]\n", g_cur->image_size, g_cur->nmaps);
        for (int i = 0; i < g_cur->nmaps; i++)
            fprintf(stderr, "  map base=%" PRIx64 " size=%" PRIx64 "\n", g_cur->maps[i].base, g_cur->maps[i].size);
    }
    return p;
}

static void a64_host_segv(int sig) {
    (void)sig;
    if (g_cur) {
        uint32_t ins = 0;
        uint8_t *q = a64_guest_ptr(g_cur, g_cur->pc, 4);
        if (q) memcpy(&ins, q, 4);
        fprintf(stderr, "[HOST SEGV] guest pc=%016" PRIx64 " insn=%08x x0=%016" PRIx64 " x1=%016" PRIx64 " sp=%016" PRIx64 " x29=%016" PRIx64 "\n",
                g_cur->pc, ins, g_cur->x[0], g_cur->x[1], g_cur->x[31], g_cur->x[29]);
        fprintf(stderr, "  last pcs:");
        for (int k = 48; k < 64; k++) fprintf(stderr, " %" PRIx64, g_ring[(g_ri - 64 + k) & 63]);
        fprintf(stderr, "\n");
#if defined(__GLIBC__)
        void *bt[32];
        int nb = backtrace(bt, 32);
        backtrace_symbols_fd(bt, nb, 2);
#endif
    }
    _exit(139);
}

static uint32_t a64_fetch32(a64cpu *c, uint64_t va) {
    uint8_t *p = a64_guest_ptr(c, va, 4);
    if (!p) {
        fprintf(stderr, "a64mini: fetch outside va=%" PRIx64 " pc=%" PRIx64 " sp=%" PRIx64 "\n", va, c->pc, c->x[31]);
        for (int i = 0; i < c->nmaps; i++)
            fprintf(stderr, "  map[%d] base=%" PRIx64 " size=%" PRIx64 "\n", i, c->maps[i].base, c->maps[i].size);
        fprintf(stderr, "  image=%" PRIx64 "..%" PRIx64 " interp=%" PRIx64 "..%" PRIx64 " heap=%" PRIx64 "..%" PRIx64 " stack=%" PRIx64 "..%" PRIx64 "\n",
            c->image_base, c->image_base + c->image_size, c->interp_base, c->interp_base + c->interp_size,
            c->heap_base, c->heap_base + c->heap_size, c->stack_base, c->stack_base + STACK_SIZE);
        uint64_t tp = c->tpidr;
        fprintf(stderr, "[TLS dump tp=%" PRIx64 " x19=%" PRIx64 "]\n", tp, c->x[19]);
        for (int k = -0x40; k < 0x80; k += 8) {
            uint8_t *qq = a64_guest_ptr(c, c->x[19] + (uint64_t)k, 8);
            uint64_t qv = 0;
            if (qq) memcpy(&qv, qq, 8);
            fprintf(stderr, "  x19%+05d: %016" PRIx64 "\n", k, qv);
        }
        for (int off = -0x100; off < 0x300; off += 16) {
            uint8_t *pp = a64_guest_ptr(c, tp + (uint64_t)off, 16);
            uint64_t a = 0, b = 0;
            if (pp) { memcpy(&a, pp, 8); memcpy(&b, pp + 8, 8); }
            fprintf(stderr, "  tp%+05d: %016" PRIx64 " %016" PRIx64 "\n", off, a, b);
        }
        die("fetch outside guest image");
    }
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static uint64_t a64_fetch64(a64cpu *c, uint64_t va) {
    uint8_t *p = a64_guest_ptr(c, va, 8);
    if (!p) {
        fprintf(stderr, "a64mini: load outside guest image va=%" PRIx64 " pc=%" PRIx64 " sp=%" PRIx64 "\n", va, c->pc, c->x[31]);
        fprintf(stderr, "  x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64 " x3=%" PRIx64 " x20=%" PRIx64 " x24=%" PRIx64 " x26=%" PRIx64 "\n",
            c->x[0], c->x[1], c->x[2], c->x[3], c->x[20], c->x[24], c->x[26]);
        uint8_t *td = a64_guest_ptr(c, c->tpidr + 0x10, 48);
        if (td) {
            for (int i = 0; i < 48; i += 8) { uint64_t qv = 0; memcpy(&qv, td + i, 8); fprintf(stderr, "  tp+%02x: %016" PRIx64 "\n", 0x10 + i, qv); }
        }
        for (int i = 0; i < c->nmaps; i++) {
            if (c->maps[i].size > 0x1ad100 + 16) { uint64_t qv = 0; memcpy(&qv, c->maps[i].host + 0x1ad100, 8); fprintf(stderr, "  map[%d]+1ad100: %016" PRIx64 "\n", i, qv); }
        }
        for (int i = 0; i < c->nmaps; i++)
            fprintf(stderr, "  map[%d] base=%" PRIx64 " size=%" PRIx64 "\n", i, c->maps[i].base, c->maps[i].size);
        fprintf(stderr, "  image=%" PRIx64 "..%" PRIx64 " interp=%" PRIx64 "..%" PRIx64 " heap=%" PRIx64 "..%" PRIx64 " stack=%" PRIx64 "..%" PRIx64 "\n",
            c->image_base, c->image_base + c->image_size, c->interp_base, c->interp_base + c->interp_size,
            c->heap_base, c->heap_base + c->heap_size, c->stack_base, c->stack_base + STACK_SIZE);
        /* walk the link_map list from the loader's map to see where it derails */
        uint64_t lm = 0x70040b48ULL;
        for (int k = 0; k < 10; k++) {
            uint8_t *q = a64_guest_ptr(c, lm, 48);
            if (!q) { fprintf(stderr, "  linkmap %" PRIx64 " <unmapped>\n", lm); break; }
            uint64_t l_addr, l_next, l_prev; uint64_t l_name = 0;
            memcpy(&l_addr, q, 8);
            memcpy(&l_name, q + 8, 8);
            memcpy(&l_next, q + 24, 8);
            memcpy(&l_prev, q + 32, 8);
            char nm[64] = "?";
            if (l_name) { char *np = a64_guest_ptr(c, l_name, 64); if (np) { snprintf(nm, sizeof(nm), "%.60s", np); } }
            fprintf(stderr, "  linkmap[%d] %" PRIx64 " l_addr=%" PRIx64 " next=%" PRIx64 " prev=%" PRIx64 " name=%s\n", k, lm, l_addr, l_next, l_prev, nm);
            if (!l_next || l_next == lm) break;
            lm = l_next;
        }
        /* dump the loader map searchlist */
        {
            uint64_t ld_lm = 0x70040b48ULL;
            for (int off = 1000; off <= 1060; off += 8) {
                uint8_t *q = a64_guest_ptr(c, ld_lm + off, 8);
                if (q) { uint64_t v = 0; memcpy(&v, q, 8); fprintf(stderr, "  ld[%d]=%" PRIx64 "\n", off, v); }
            }
            uint8_t *q = a64_guest_ptr(c, ld_lm + 1032, 8);
            if (q) {
                uint64_t rlist = 0; memcpy(&rlist, q, 8);
                fprintf(stderr, "  ld rlist=%" PRIx64 "\n", rlist);
                for (int i = 0; i < 8; i++) {
                    uint8_t *r = a64_guest_ptr(c, rlist + (uint64_t)i * 8, 8);
                    if (!r) break;
                    uint64_t v = 0; memcpy(&v, r, 8);
                    if (!v) break;
                    fprintf(stderr, "    ld.rlist[%d]=%" PRIx64 "\n", i, v);
                }
            }
        }
        for (int i = 0; i < c->nmaps; i++) {
            uint64_t b = c->maps[i].base, sz = c->maps[i].size;
            for (uint64_t off = 0; off + 48 <= sz; off += 8) {
                uint8_t *q = a64_guest_ptr(c, b + off, 48);
                if (!q) break;
                uint64_t l_addr, l_next; memcpy(&l_addr, q, 8); memcpy(&l_next, q + 24, 8);
                if (l_addr == 0x40000000ULL || l_addr == 0x70000000ULL || l_addr == 0x7ffffdf60000ULL || l_addr == 0x7ffffdd30000ULL) {
                    uint64_t l_name = 0; memcpy(&l_name, q + 8, 8);
                    char nm[64] = "?";
                    if (l_name) { char *np = a64_guest_ptr(c, l_name, 64); if (np) snprintf(nm, sizeof(nm), "%.60s", np); }
                    fprintf(stderr, "  found linkmap-like @ %" PRIx64 " l_addr=%" PRIx64 " next=%" PRIx64 " name=%s\n", b + off, l_addr, l_next, nm);
                }
            }
        }
        /* dump the searchlist of the libc link_map and the stray stack target */
        {
            uint64_t libc_lm = 0x7ffffdf19000ULL;
            uint8_t *q = a64_guest_ptr(c, libc_lm + 1032, 8);
            if (q) {
                uint64_t rlist = 0; memcpy(&rlist, q, 8);
                fprintf(stderr, "  libc rlist=%" PRIx64 "\n", rlist);
                for (int i = 0; i < 4; i++) {
                    uint8_t *r = a64_guest_ptr(c, rlist + (uint64_t)i * 8, 8);
                    uint64_t v = 0;
                    if (r) { memcpy(&v, r, 8); fprintf(stderr, "    rlist[%d]=%" PRIx64 "\n", i, v); }
                    else fprintf(stderr, "    rlist[%d]=<unmapped>\n", i);
                }
            }
            uint8_t *s = a64_guest_ptr(c, 0x7ffffdf17b00ULL, 0x80);
            if (s) {
                for (int i = 0; i < 0x80; i += 16) {
                    fprintf(stderr, "  rl %" PRIx64 ":", 0x7ffffdf17b00ULL + i);
                    for (int j = 0; j < 16; j++) fprintf(stderr, " %02x", s[i + j]);
                    fprintf(stderr, "\n");
                }
            }
            /* dump libc link_map searchlist header */
            {
                uint64_t lc = 0x7ffffdf19000ULL;
                for (int off = 1024; off <= 1064; off += 8) {
                    uint8_t *q = a64_guest_ptr(c, lc + off, 8);
                    if (q) { uint64_t v = 0; memcpy(&v, q, 8); fprintf(stderr, "  libc[%d]=%" PRIx64 "\n", off, v); }
                }
            }
            uint8_t *s2 = a64_guest_ptr(c, 0x7fffff0ff400ULL, 0x100);
            if (s2) {
                for (int i = 0; i < 0x100; i += 16) {
                    fprintf(stderr, "  stack %" PRIx64 ":", 0x7fffff0ff400ULL + i);
                    for (int j = 0; j < 16; j++) fprintf(stderr, " %02x", s2[i + j]);
                    fprintf(stderr, "\n");
                }
            }
        }
        exit(2);
    }
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

static void a64_store64(a64cpu *c, uint64_t va, uint64_t v) {
    if (getenv("A64_DEBUG") && va >= 0x7ffffdddd760ULL && va < 0x7ffffdddd800ULL) {
        fprintf(stderr, "[TPW64 va=%" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 "]\n", va, v, c->pc);
    }
    if (getenv("A64_DEBUG") && va == 0x7ffffdffe4f0ULL) {
        fprintf(stderr, "[TLS_OFF_W va=%" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 "]\n", va, v, c->pc);
    }
    if (getenv("A64_DEBUG") && va == 0x7003fb48ULL) {
        fprintf(stderr, "[GUARDW va=7003fb48 v=%" PRIx64 " pc=%" PRIx64 " x0=%" PRIx64 " x1=%" PRIx64 "]\n", v, c->pc, c->x[0], c->x[1]);
        uint8_t *r = a64_guest_ptr(c, 0x7003fb28ULL, 16);
        if (r) {
            uint64_t a, b; memcpy(&a, r, 8); memcpy(&b, r + 8, 8);
            fprintf(stderr, "  rand16[0]=%016" PRIx64 " rand16[8]=%016" PRIx64 "\n", a, b);
        }
    }
    if (getenv("A64_HPROBE") && c->heap && va >= c->heap_base) {
        uint64_t off = va - c->heap_base;
        if (off >= 0x7c0 && off < 0x860)
            fprintf(stderr, "[HP64 +%" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 "]\n", off, v, c->pc);
        uint64_t lim = a64_heap_limit(c) - c->heap_base;
        if (off >= lim - 0x40 && off < lim)
            fprintf(stderr, "[HPTAIL64 +%" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 "]\n", off, v, c->pc);
    }
    if (getenv("A64_DEBUG") && c->heap && va >= c->heap_base + 0x6800 && va < c->heap_base + 0x6b00) {
        fprintf(stderr, "[HEAPW6 va=+%04" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 "]\n", va - c->heap_base, v, c->pc);
    }
    if (getenv("A64_DEBUG")) {
        for (int mi = 0; mi < c->nmaps; mi++) {
            if (va >= c->maps[mi].base && va < c->maps[mi].base + c->maps[mi].size) {
                uint64_t off = va - c->maps[mi].base;
                if (off >= 0x1afd80 && off < 0x1afe00)
                    fprintf(stderr, "[TLSGOTW off=%" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 "]\n", off, v, c->pc);
                break;
            }
        }
    }
    if (0) {
        fprintf(stderr, "[HSTORE64 va=%" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 "]\n", va, v, c->pc);
    }
    uint8_t *p = a64_guest_ptr(c, va, 8);
    {
        uintptr_t pc_ = (uintptr_t)p;
        uintptr_t gc_ = (uintptr_t)&g_c;
        if (p && pc_ >= gc_ - 64 && pc_ < gc_ + sizeof(a64cpu) + 64) {
            fprintf(stderr, "[STORE-TO-GC va=%" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 " p=%p gc=%p]\n", va, v, c->pc, p, (void*)&g_c);
        }
    }
    if (!p) {
        fprintf(stderr, "a64mini: store outside va=%" PRIx64 " pc=%" PRIx64 " x22=%" PRIx64 " x23=%" PRIx64 " x19=%" PRIx64 " x24=%" PRIx64 " x25=%" PRIx64 "\n",
                va, c->pc, c->x[22], c->x[23], c->x[19], c->x[24], c->x[25]);
        die("store outside guest image");
    }
    memcpy(p, &v, 8);
}

static void a64_watch_small(a64cpu *c, uint64_t va, uint64_t v, int sz) {
    if (getenv("A64_HPROBE") && c->heap && va >= c->heap_base) {
        uint64_t off = va - c->heap_base;
        if (off >= 0x7c0 && off < 0x860)
            fprintf(stderr, "[HP%d +%" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 "]\n", sz, off, v, c->pc);
        uint64_t lim = a64_heap_limit(c) - c->heap_base;
        if (off >= lim - 0x40 && off < lim)
            fprintf(stderr, "[HPTAIL%d +%" PRIx64 " v=%" PRIx64 " pc=%" PRIx64 "]\n", sz, off, v, c->pc);
    }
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

/* Map one AArch64 ELF's PT_LOAD segments into a private arena.
 * dyn_base is used for ET_DYN (PIE); ET_EXEC uses dyn_base 0 and honors the
 * file's own p_vaddr. Returns the interpreter path (if any) in interp_out. */
static int map_elf(const char *path, uint64_t dyn_base,
                   uint8_t **out_img, uint64_t *out_base, uint64_t *out_size,
                   uint64_t *out_entry, uint64_t *out_phdr,
                   uint16_t *out_phent, uint16_t *out_phnum,
                   char *interp_out, size_t interp_cap) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror("open elf"); return -1; }
    Elf64_Ehdr eh;
    if (fread(&eh, sizeof(eh), 1, f) != 1) { fclose(f); return -1; }
    if (memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 || eh.e_ident[EI_CLASS] != ELFCLASS64 ||
        eh.e_ident[EI_DATA] != ELFDATA2LSB || eh.e_machine != EM_AARCH64 ||
        (eh.e_type != ET_EXEC && eh.e_type != ET_DYN)) {
        fprintf(stderr, "a64mini: expected a little-endian AArch64 ELF\n");
        fclose(f); return -1;
    }
    uint64_t lo = UINT64_MAX, hi = 0;
    Elf64_Phdr ph;
    char interp[PATH_MAX] = "";
    for (int i = 0; i < eh.e_phnum; i++) {
        if (fseek(f, (long)(eh.e_phoff + (uint64_t)i * eh.e_phentsize), SEEK_SET) != 0 ||
            fread(&ph, sizeof(ph), 1, f) != 1) { fclose(f); return -1; }
        if (ph.p_type == PT_INTERP && interp_cap) {
            if (fseek(f, (long)ph.p_offset, SEEK_SET) == 0 &&
                fread(interp, 1, sizeof(interp) - 1, f) > 0) interp[sizeof(interp) - 1] = 0;
        }
        if (ph.p_type != PT_LOAD || ph.p_memsz == 0) continue;
        uint64_t v = dyn_base ? dyn_base + ph.p_vaddr : ph.p_vaddr;
        if (v < lo) lo = v;
        if (v + ph.p_memsz > hi) hi = v + ph.p_memsz;
    }
    if (lo == UINT64_MAX || hi <= lo || hi - lo > IMAGE_LIMIT) {
        fprintf(stderr, "a64mini: bad load range for %s\n", path);
        fclose(f); return -1;
    }
    uint64_t base = lo & ~0xfffULL;
    uint64_t size = (hi - base + 0xfffULL) & ~0xfffULL;
    uint8_t *img = mmap(NULL, size, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (img == MAP_FAILED) { perror("mmap image"); fclose(f); return -1; }
    memset(img, 0, size);

    for (int i = 0; i < eh.e_phnum; i++) {
        if (fseek(f, (long)(eh.e_phoff + (uint64_t)i * eh.e_phentsize), SEEK_SET) != 0 ||
            fread(&ph, sizeof(ph), 1, f) != 1) { fclose(f); return -1; }
        if (ph.p_type != PT_LOAD || ph.p_filesz == 0) continue;
        if (ph.p_filesz > ph.p_memsz) { fclose(f); return -1; }
        uint64_t v = dyn_base ? dyn_base + ph.p_vaddr : ph.p_vaddr;
        uint8_t *dst = img + (v - base);
        if (fseek(f, (long)ph.p_offset, SEEK_SET) != 0 ||
            fread(dst, 1, ph.p_filesz, f) != ph.p_filesz) {
            fclose(f); return -1;
        }
    }
    fclose(f);

    *out_img = img;
    *out_base = base;
    *out_size = size;
    *out_entry = dyn_base ? dyn_base + eh.e_entry : eh.e_entry;
    *out_phdr = dyn_base ? dyn_base + eh.e_phoff : eh.e_phoff;
    *out_phent = eh.e_phentsize;
    *out_phnum = eh.e_phnum;
    if (interp_out) snprintf(interp_out, interp_cap, "%s", interp);
    return 0;
}

static int load_elf(a64cpu *c, const char *path, int g_argc, char **g_argv, char **g_envp) {
    char interp_guest[PATH_MAX];
    uint64_t phdr; uint16_t phent, phnum; uint64_t entry;
    if (map_elf(path, 0x40000000ULL, &c->image, &c->image_base, &c->image_size,
                &entry, &phdr, &phent, &phnum, interp_guest, sizeof(interp_guest)) != 0)
        return -1;
    c->phdr_addr = phdr; c->phentsize = phent; c->phnum = phnum; c->entry = entry;

    c->interp = NULL; c->interp_base = c->interp_size = 0; c->interp_entry = 0;
    if (interp_guest[0]) {
        const char *root = getenv("MOTOKO_GUEST_ROOT");
        if (!root) root = "/tmp/motoko-guest-root";
        char interp_host[PATH_MAX * 2];
        snprintf(interp_host, sizeof(interp_host), "%s%s", root, interp_guest);
        uint64_t iphdr, ientry; uint16_t iphent, iphnum;
        if (map_elf(interp_host, 0x70000000ULL, &c->interp, &c->interp_base, &c->interp_size,
                    &ientry, &iphdr, &iphent, &iphnum, NULL, 0) == 0) {
            c->interp_entry = ientry;
        }
    }

    c->stack = mmap(NULL, STACK_SIZE, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (c->stack == MAP_FAILED) { perror("mmap stack"); return -1; }
    /* Anonymous guest mappings live well away from the image, interpreter
     * (0x70000000), heap (0x7ffffd000000) and stack (0x7fffff000000), so a
     * large mmap can never overlap them and shadow the heap. */
    c->map_top = 0x00007b0000000000ULL;
    c->heap_base = 0x00007ff000000000ULL;
    /* Reserve a generous virtual range up front: pages are only committed
     * when touched, and the break can then move anywhere inside it without
     * the host mapping ending before glibc expects memory to exist. */
    c->heap_size = 1ULL << 30;
    c->heap_cur = c->heap_base;
    c->heap = mmap(NULL, c->heap_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (c->heap == MAP_FAILED) c->heap = NULL;
    c->stack_base = 0x00007fffff000000ULL;
    memset(c->stack, 0, STACK_SIZE);

    /* Guest argv: g_argv[0] is the program name, g_argv[1..] are the args. */
    if (g_argc < 1) g_argc = 1;
    if (g_argc > 63) g_argc = 63;

    /* Count envp entries. */
    int g_envc = 0;
    if (g_envp) while (g_envp[g_envc]) g_envc++;
    if (g_envc > 255) g_envc = 255;

    /* Size the string block: argv/envp strings + "aarch64" + 16-byte AT_RANDOM. */
    size_t str_total = 8 + 16;              /* platform + random */
    for (int i = 0; i < g_argc; i++) str_total += strlen(g_argv[i]) + 1;
    for (int i = 0; i < g_envc; i++) str_total += strlen(g_envp[i]) + 1;
    size_t aux_entries = 19;   /* includes the AT_NULL terminator pair */
    size_t ptr_total = (1 + (size_t)g_argc + 1 + (size_t)g_envc + 1 + aux_entries * 2) * 8;
    size_t layout = (str_total + ptr_total + 15) & ~15ULL;
    uint8_t *sb = c->stack + STACK_SIZE - layout;   /* sp after setup */

    /* String block lives above the pointer table (higher addresses): the
       strings grow downward from the top of the stack, and the argv/envp/auxv
       pointer table occupies the area below them.  Writing the strings first
       and then the pointer table from `sb` keeps them from overlapping. */
    uint8_t *strp = sb + ptr_total + str_total;
    uint64_t rand_va, plat_va;
    strp -= 16; rand_va = c->stack_base + (strp - c->stack);
    memcpy(strp, "motoko-rng-0000", 16);
    strp -= 8; plat_va = c->stack_base + (strp - c->stack);
    memcpy(strp, "aarch64", 8);
    uint64_t argv_va[64], envp_va[256];
    for (int i = g_envc - 1; i >= 0; i--) {
        size_t n = strlen(g_envp[i]) + 1;
        strp -= n; envp_va[i] = c->stack_base + (strp - c->stack);
        memcpy(strp, g_envp[i], n);
    }
    for (int i = g_argc - 1; i >= 0; i--) {
        size_t n = strlen(g_argv[i]) + 1;
        strp -= n; argv_va[i] = c->stack_base + (strp - c->stack);
        memcpy(strp, g_argv[i], n);
    }

    uint64_t *q = (uint64_t *)sb;
    *q++ = (uint64_t)g_argc;                 /* argc */
    for (int i = 0; i < g_argc; i++) *q++ = argv_va[i];
    *q++ = 0;                                 /* argv terminator */
    for (int i = 0; i < g_envc; i++) *q++ = envp_va[i];
    *q++ = 0;                                 /* envp terminator */
    *q++ = 3;  *q++ = phdr;                   /* AT_PHDR */
    *q++ = 4;  *q++ = phent;                  /* AT_PHENT */
    *q++ = 5;  *q++ = phnum;                  /* AT_PHNUM */
    *q++ = 6;  *q++ = 4096;                   /* AT_PAGESZ */
    *q++ = 7;  *q++ = c->interp ? c->interp_base : 0; /* AT_BASE */
    *q++ = 8;  *q++ = 0;                      /* AT_FLAGS */
    *q++ = 9;  *q++ = c->entry;               /* AT_ENTRY */
    *q++ = 11; *q++ = 0;                      /* AT_UID */
    *q++ = 12; *q++ = 0;                      /* AT_EUID */
    *q++ = 13; *q++ = 0;                      /* AT_GID */
    *q++ = 14; *q++ = 0;                      /* AT_EGID */
    *q++ = 15; *q++ = plat_va;                /* AT_PLATFORM */
    *q++ = 16; *q++ = 0;                      /* AT_HWCAP */
    *q++ = 17; *q++ = 100;                    /* AT_CLKTCK */
    *q++ = 23; *q++ = 0;                      /* AT_SECURE */
    *q++ = 25; *q++ = rand_va;                /* AT_RANDOM */
    *q++ = 31; *q++ = argv_va[0];             /* AT_EXECFN */
    *q++ = 51; *q++ = 5120;                   /* AT_MINSIGSTKSZ */
    *q++ = 0;  *q++ = 0;                      /* AT_NULL */
    c->sp = c->stack_base + (sb - c->stack);

    if (getenv("A64_DEBUG")) {
        uint8_t *rp = c->stack + (rand_va - c->stack_base);
        fprintf(stderr, "[RANDVA=%" PRIx64 " plat=%" PRIx64 "]", rand_va, plat_va);
        for (int i = 0; i < 16; i++) fprintf(stderr, " %02x", rp[i]);
        fprintf(stderr, "\n");
        uint64_t *qq = (uint64_t *)sb;
        fprintf(stderr, "[ARGV argc=%" PRIu64 " sp=%" PRIx64 "]\n", qq[0], c->sp);
        for (int i = 0; i < g_argc; i++) {
            uint8_t *s = c->stack + (qq[1 + i] - c->stack_base);
            fprintf(stderr, "  argv[%d]=%" PRIx64 " \"%s\"\n", i, qq[1 + i], s);
        }
    }

    c->pc = c->interp ? c->interp_entry : c->entry;
    return 0;
}

static int guest_write(a64cpu *c, int fd, uint64_t va, uint64_t len) {
    ssize_t total = 0;
    while (len) {
        uint8_t *p = a64_guest_ptr(c, va, 1);
        uint64_t span = p ? a64_guest_span(c, va) : 0;
        if (!p || span == 0) return total ? (int)total : -EFAULT;
        uint64_t chunk = span < len ? span : len;
        ssize_t n = write(fd, p, (size_t)chunk);
        if (n <= 0) return total ? (int)total : (n < 0 ? -errno : 0);
        total += n; va += (uint64_t)n; len -= (uint64_t)n;
        if ((uint64_t)n != chunk) break;
    }
    return (int)total;
}

static int guest_read(a64cpu *c, int fd, uint64_t va, uint64_t len) {
    ssize_t total = 0;
    if (getenv("A64_IO_TRACE")) fprintf(stderr, "[read fd=%d va=%" PRIx64 " len=%" PRIu64 "]\n", fd, va, len);
    while (len) {
        uint8_t *p = a64_guest_ptr(c, va, 1);
        uint64_t span = p ? a64_guest_span(c, va) : 0;
        if (!p || span == 0) {
            if (getenv("A64_IO_TRACE")) fprintf(stderr, "[read EFAULT va=%" PRIx64 " len=%" PRIu64 " span=%" PRIx64 "]\n", va, len, span);
            return total ? (int)total : -EFAULT;
        }
        uint64_t chunk = span < len ? span : len;
        ssize_t n = read(fd, p, (size_t)chunk);
        if (n <= 0) return total ? (int)total : (n < 0 ? -errno : 0);
        total += n; va += (uint64_t)n; len -= (uint64_t)n;
        if ((uint64_t)n != chunk) break;
    }
    return (int)total;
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
    case 66: return 20;   /* writev */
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
    case 146: return 105; /* setuid */
    case 144: return 106; /* setgid */
    case 203: return 117; /* setresuid */
    case 205: return 119; /* setresgid */
    case 208: return 116; /* setgroups */
    case 172: return 39;  /* getpid */
    case 173: return 110; /* getppid */
    case 154: return 109; /* setpgid */
    case 155: return 111; /* getpgrp */
    case 156: return 124; /* getsid */
    case 157: return 112; /* setsid */
    case 178: return 186; /* gettid */
    case 278: return 318; /* getrandom */
    case 43: return 137;  /* statfs */
    case 44: return 138;  /* fstatfs */
    case 291: return 332; /* statx */
    case 439: return 269; /* faccessat2 -> faccessat */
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
    for (int i = 0; i < c->nmaps && k->nvma < 64; i++) {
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
    if (getenv("A64_DEBUG") && nr == 56) {
        char dbg[256];
        if (a64_guest_str(c, c->x[1], dbg, sizeof(dbg)) == 0)
            fprintf(stderr, "[mk openat path=\"%s\" dirfd=%d flags=%lx]\n", dbg, (int)c->x[0], (unsigned long)c->x[2]);
        uint8_t *sp = a64_guest_ptr(c, 0x7001ce80ULL, 32);
        if (sp) fprintf(stderr, "[mk dir=0x7001ce80: %s]\n", (char *)sp);
    }
    int r = mk_syscall(&c->mk);
    c->x[0] = c->mk.r[0];
    if (nr == 93 || nr == 94) {
        c->exit_code = (int)c->mk.exit_code;
        c->exited = 1;
        return 0;
    }
    return r;
}

#endif


/* Replace the current guest image in place (execve semantics).  Keeps the
   bridge fd table (c->mk) but drops every guest mapping and the CPU state. */
static int a64_exec_replace(a64cpu *c, const char *hostpath, int argc, char **argv, char **envp) {
    if (c->image) { munmap(c->image, c->image_size); c->image = NULL; }
    if (c->interp) { munmap(c->interp, c->interp_size); c->interp = NULL; }
    if (c->stack) { munmap(c->stack, STACK_SIZE); c->stack = NULL; }
    if (c->heap) { munmap(c->heap, c->heap_size); c->heap = NULL; }
    for (int i = 0; i < c->nmaps; i++) {
        if (c->maps[i].host) munmap(c->maps[i].host, c->maps[i].size);
        c->maps[i].host = NULL;
    }
    c->nmaps = 0;
    memset(c->x, 0, sizeof(c->x));
    memset(c->v, 0, sizeof(c->v));
    c->sp = 0; c->nzcv = 0; c->tpidr = 0;
    c->exited = 0; c->exit_code = 0;
    c->image_size = c->interp_size = 0;
    return load_elf(c, hostpath, argc, argv, envp);
}

/* Copy a guest argv/envp vector into host strings. */
static int a64_get_vec(a64cpu *c, uint64_t vec, char **out, int cap) {
    int n = 0;
    if (!vec) { out[0] = NULL; return 0; }
    while (n < cap - 1) {
        uint8_t *p8 = a64_guest_ptr(c, vec + (uint64_t)n * 8, 8);
        if (!p8) break;
        uint64_t sptr; memcpy(&sptr, p8, 8);
        if (!sptr) break;
        char tmp[PATH_MAX];
        if (a64_guest_str(c, sptr, tmp, sizeof(tmp)) != 0) break;
        out[n++] = strdup(tmp);
    }
    out[n] = NULL;
    return n;
}
static void a64_free_vec(char **v, int n) { for (int i = 0; i < n; i++) free(v[i]); }

static int do_syscall(a64cpu *c) {
    g_sysseen = g_tot;
    if (getenv("A64_LOOP")) {
        static uint64_t lnr; static uint64_t lpc; static int same; static int dumped;
        if (c->x[8] != lnr || c->pc != lpc) { lnr = c->x[8]; lpc = c->pc; same = 0; dumped = 0; }
        if (++same > 200 && !dumped) {
            dumped = 1;
            char pth[PATH_MAX];
            int ok = (c->x[1] && a64_guest_str(c, c->x[1], pth, sizeof(pth)) == 0);
            fprintf(stderr, "[LOOP nr=%" PRIu64 " pc=%" PRIx64 " cnt=%d path=%s]\n", lnr, lpc, same, ok ? pth : "?");
            uint64_t fp = c->x[29];
            for (int k = 0; k < 14 && fp; k++) {
                uint8_t *rec = a64_guest_ptr(c, fp, 16);
                if (!rec) break;
                uint64_t prev = *(uint64_t *)rec, ra = *(uint64_t *)(rec + 8);
                fprintf(stderr, "  bt[%d] ret=%" PRIx64 "\n", k, ra);
                if (prev <= fp) break;
                fp = prev;
            }
        }
    }
    uint64_t nr = c->x[8];
    if (getenv("A64_SYS") && nr != 500)
        fprintf(stderr, "[sys %" PRIu64 " (%" PRIx64 ",%" PRIx64 ",%" PRIx64 ",%" PRIx64 ") pc=%" PRIx64 "]\n",
                nr, c->x[0], c->x[1], c->x[2], c->x[3], c->pc);
    if (getenv("A64_DEBUG") && (nr == 293 || nr == 261 || nr == 59 || nr == 292 || nr == 293)) {
        fprintf(stderr, "[SVC nr=%" PRIu64 " x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64 " pc=%" PRIx64 "]\n", nr, c->x[0], c->x[1], c->x[2], c->pc);
    }
#ifdef MOTOKO_MK_BRIDGE

    if (nr == 79 || nr == 80) return mk_stat_call(c, nr);
    if (getenv("A64_RW") && (nr == 63 || nr == 64)) {
        uint8_t *a = a64_guest_ptr(c, c->x[1], c->x[2]);
        mk_sync_in(c, nr);
        uint8_t *b = guest_ptr(&c->mk, c->x[1], c->x[2]);
        fprintf(stderr, "[RW nr=%" PRIu64 " va=%" PRIx64 " len=%" PRIx64 " a64=%p mk=%p%s]\n",
                nr, c->x[1], c->x[2], (void*)a, (void*)b,
                (a && (!b || a != b)) ? " MISMATCH" : "");
        if (a && (!b || a != b)) {
            for (int i = 0; i < c->mk.nvma; i++)
                fprintf(stderr, "  vma[%d] base=%" PRIx64 " size=%" PRIx64 " host=%p\n",
                        i, c->mk.vmas[i].base, c->mk.vmas[i].size, (void*)c->mk.vmas[i].host);
        }
    }
    uint64_t bridged = mk_nr(nr);
    if (bridged != UINT64_MAX) return mk_call(c, nr);
#endif
    switch (nr) {
    case 220: { /* clone / fork */
        uint64_t flags = c->x[0];
        if (flags & 0x00010000ULL /* CLONE_VM */) { c->x[0] = (uint64_t)-ENOSYS; return 0; }
        fflush(NULL);
        pid_t pid = fork();
        if (pid < 0) { c->x[0] = (uint64_t)-EAGAIN; return 0; }
        if (getenv("A64_PROC")) fprintf(stderr, "[fork pid=%d child=%d pc=%" PRIx64 "]\n", (int)getpid(), (int)pid, c->pc);
        if (pid == 0) {
            g_is_child = 1;
            c->exited = 0; c->exit_code = 0;
            c->x[0] = 0;
        } else {
            c->x[0] = (uint64_t)pid;
        }
        return 0;
    }
    case 221: { /* execve */
        char gpath[PATH_MAX];
        if (a64_guest_str(c, c->x[0], gpath, sizeof(gpath)) != 0) { c->x[0] = (uint64_t)-ENAMETOOLONG; return 0; }
        char hostpath[PATH_MAX * 2];
        int pr = guest_path_host(gpath, hostpath, sizeof(hostpath), 1);
        if (pr != 0) {
            if (getenv("A64_DEBUG")) fprintf(stderr, "[execve %s -> %d]\n", gpath, pr);
            c->x[0] = (uint64_t)pr; return 0;
        }
        char *av[64], *ep[256];
        int ac = a64_get_vec(c, c->x[1], av, 64);
        int ec = a64_get_vec(c, c->x[2], ep, 256);
        if (ac == 0) { av[0] = strdup(gpath); av[1] = NULL; ac = 1; }
        if (getenv("A64_DEBUG")) {
            char a0[PATH_MAX]; char e0[PATH_MAX];
            if (a64_guest_str(c, c->x[1] ? c->x[1] : 0, a0, sizeof(a0)) != 0) a0[0] = 0;
            e0[0] = 0;
            fprintf(stderr, "[execve host=%s ac=%d]\n", hostpath, ac);
            (void)a0; (void)e0;
        }
        g_exec_count++;
        if (getenv("A64_PROC")) fprintf(stderr, "[exec pid=%d host=%s]\n", (int)getpid(), hostpath);
        fflush(NULL);
        int rc = a64_exec_replace(c, hostpath, ac, av, ep);
        if (rc != 0) {
            a64_free_vec(av, ac); a64_free_vec(ep, ec);
            c->x[0] = (uint64_t)-ENOEXEC;
            return 0;
        }
        a64_free_vec(av, ac); a64_free_vec(ep, ec);
        return 0;
    }
    case 260: { /* wait4 */
        pid_t pid = (pid_t)(int)c->x[0];
        uint64_t status_va = c->x[1];
        int options = (int)c->x[2];
        uint64_t rusage_va = c->x[3];
        int st = 0;
        fflush(NULL);
        if (getenv("A64_PROC")) { static int seq; fprintf(stderr, "[wait#%d pid=%d opt=%x me=%d]\n", ++seq, (int)pid, options, (int)getpid()); fflush(stderr); }
        pid_t r = waitpid(pid, &st, options);
        if (getenv("A64_PROC")) { fprintf(stderr, "[waitret pid=%d r=%d st=%x e=%d]\n", (int)pid, (int)r, st, errno); fflush(stderr); }
        if (r < 0) { c->x[0] = (uint64_t)(-errno); return 0; }
        if (status_va) {
            uint8_t *p = a64_guest_ptr(c, status_va, 4);
            if (p) memcpy(p, &st, 4);
        }
        if (rusage_va) {
            uint8_t *p = a64_guest_ptr(c, rusage_va, 144);
            if (p) memset(p, 0, 144);
        }
        c->x[0] = (uint64_t)r;
        return 0;
    }
    case 129: { /* kill */
        int r = kill((pid_t)(int)c->x[0], (int)c->x[1]);
        c->x[0] = r < 0 ? (uint64_t)(-errno) : 0;
        return 0;
    }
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
        if (cnt < 0 || cnt > 1024) { c->x[0] = (uint64_t)-EINVAL; return 0; }
        ssize_t total = 0;
        for (int i = 0; i < cnt; i++) {
            uint8_t *ip = a64_guest_ptr(c, iov + (uint64_t)i * 16, 16);
            if (!ip) { c->x[0] = (uint64_t)-EFAULT; return 0; }
            uint64_t base, len;
            memcpy(&base, ip, 8); memcpy(&len, ip + 8, 8);
            if (getenv("A64_DEBUG")) fprintf(stderr, "[writev iov%d base=%" PRIx64 " len=%" PRIu64 "]\n", i, base, len);
            uint64_t remain = len;
            while (remain) {
                uint8_t *bp = a64_guest_ptr(c, base, 1);
                uint64_t span = bp ? a64_guest_span(c, base) : 0;
                if (!bp || span == 0) { c->x[0] = total ? (uint64_t)total : (uint64_t)-EFAULT; return 0; }
                uint64_t chunk = span < remain ? span : remain;
                ssize_t n = write(fd, bp, (size_t)chunk);
                if (n <= 0) { c->x[0] = total ? (uint64_t)total : (uint64_t)(n < 0 ? -errno : 0); return 0; }
                total += n; base += (uint64_t)n; remain -= (uint64_t)n;
                if ((uint64_t)n != chunk) break;
            }
            if (remain) break;
        }
        c->x[0] = (uint64_t)total;
        return 0;
    }
    case 64: c->x[0] = (uint64_t)guest_write(c, (int)c->x[0], c->x[1], c->x[2]); return 0; /* write */
    case 63: c->x[0] = (uint64_t)guest_read(c, (int)c->x[0], c->x[1], c->x[2]); return 0;  /* read */
    case 179: { /* sysinfo */
        uint8_t *p = a64_guest_ptr(c, c->x[0], 112);
        if (!p) { c->x[0] = (uint64_t)-EFAULT; return 0; }
        memset(p, 0, 112);
        uint64_t vals[6] = { 120, 0, 0, 512ULL << 20, 1, 24 };  /* uptime, load0, totalram, freeram, procs */
        vals[0] = 120; vals[1] = 0; vals[2] = 1ULL << 30; vals[3] = 512ULL << 20; vals[4] = 1; vals[5] = 24;
        memcpy(p, &vals[0], 8);                     /* uptime */
        memcpy(p + 8, &vals[1], 8); memcpy(p + 16, &vals[1], 8); memcpy(p + 24, &vals[1], 8); /* loads */
        memcpy(p + 32, &vals[2], 8);                /* totalram */
        memcpy(p + 40, &vals[3], 8);                /* freeram */
        memcpy(p + 48, &vals[1], 8);                /* sharedram */
        memcpy(p + 56, &vals[1], 8);                /* bufferram */
        memcpy(p + 64, &vals[1], 8);                /* totalswap */
        memcpy(p + 72, &vals[1], 8);                /* freeswap */
        uint16_t procs = 24; memcpy(p + 80, &procs, 2);
        memcpy(p + 88, &vals[1], 8);                /* totalhigh */
        memcpy(p + 96, &vals[1], 8);                /* freehigh */
        uint32_t mu = 1; memcpy(p + 104, &mu, 4);   /* mem_unit */
        c->x[0] = 0;
        return 0;
    }
    case 223: c->x[0] = 0; return 0; /* fadvise64: advisory only */
    case 285: c->x[0] = (uint64_t)-ENOSYS; return 0; /* copy_file_range: let libc fall back */
    case 123: { /* sched_getaffinity: report one usable CPU */
        uint64_t maskva = c->x[1];
        uint64_t len = c->x[2];
        uint8_t *p = maskva ? a64_guest_ptr(c, maskva, 8) : NULL;
        if (p && len >= 8) { memset(p, 0, 8); p[0] = 1; c->x[0] = 8; }
        else c->x[0] = (uint64_t)-EINVAL;
        return 0;
    }
    case 222: { /* mmap */
        uint64_t addr = c->x[0], len = c->x[1];
        int prot = (int)c->x[2], flags = (int)c->x[3];
        int gfd = (int)c->x[4];
        uint64_t off = c->x[5];
        if (getenv("A64_DEBUG")) fprintf(stderr, "[mmap addr=%" PRIx64 " len=%" PRIx64 " prot=%x flags=%x fd=%d off=%" PRIx64 "]\n",
            addr, len, prot, flags, gfd, off);
        if (len == 0) { c->x[0] = (uint64_t)-EINVAL; return 0; }
        uint64_t rounded = (len + 4095) & ~4095ULL;
        if (rounded < len || rounded > (256ULL << 20)) { c->x[0] = (uint64_t)-ENOMEM; return 0; }
        int hfd = -1;
        if (gfd >= 0) {
            if (gfd < 16 && c->mk.fd_kind[gfd] == 0) hfd = c->mk.fds[gfd];
            else { c->x[0] = (uint64_t)-ENODEV; return 0; }
        }
        int fixed = (flags & 0x10) != 0;
        if (fixed) {
            uint64_t a = addr & ~4095ULL;
            int found = -1;
            for (int i = 0; i < c->nmaps; i++) {
                if (a >= c->maps[i].base && a + rounded <= c->maps[i].base + c->maps[i].size) {
                    found = i; break;
                }
            }
            if (found < 0) {
                if (c->nmaps >= 64) { c->x[0] = (uint64_t)-ENOMEM; return 0; }
                uint8_t *host = mmap(NULL, rounded, PROT_READ | PROT_WRITE,
                                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (host == MAP_FAILED) { c->x[0] = (uint64_t)-ENOMEM; return 0; }
                c->maps[c->nmaps].base = a;
                c->maps[c->nmaps].size = rounded;
                c->maps[c->nmaps].host = host;
                found = c->nmaps++;
            }
            uint8_t *dst = c->maps[found].host + (a - c->maps[found].base);
            if (hfd >= 0) {
                uint64_t remain = len, pos = off;
                uint8_t *w = dst;
                while (remain) {
                    ssize_t n = pread(hfd, w, remain, (off_t)pos);
                    if (n <= 0) { memset(w, 0, remain); break; }
                    w += n; pos += (uint64_t)n; remain -= (uint64_t)n;
                }
            }
            c->x[0] = addr;
            return 0;
        }
        if (c->nmaps >= 64) { c->x[0] = (uint64_t)-ENOMEM; return 0; }
        /* Host backing store must be writable: the guest writes its data
           segments and bss before mprotect, and mprotect is logical only. */
        (void)prot;
        uint8_t *host = mmap(NULL, rounded, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (host == MAP_FAILED) { c->x[0] = (uint64_t)-ENOMEM; return 0; }
        if (hfd >= 0) {
            uint64_t remain = len, pos = off;
            uint8_t *w = host;
            while (remain) {
                ssize_t n = pread(hfd, w, remain, (off_t)pos);
                if (n <= 0) { memset(w, 0, remain); break; }
                w += n; pos += (uint64_t)n; remain -= (uint64_t)n;
            }
        }
        c->map_top -= rounded;
        c->maps[c->nmaps].base = c->map_top;
        c->maps[c->nmaps].size = rounded;
        c->maps[c->nmaps].host = host;
        c->nmaps++;
        c->x[0] = c->map_top;
        if (getenv("A64_DEBUG")) fprintf(stderr, "[mmap RET=%" PRIx64 "]\n", c->map_top);
        return 0;
    }
    case 215: { /* munmap */
        uint64_t addr = c->x[0], len = c->x[1];
        uint64_t rounded = (len + 4095) & ~4095ULL;
        uint64_t end = addr + rounded;
        if (getenv("A64_DEBUG")) fprintf(stderr, "[munmap addr=%" PRIx64 " len=%" PRIx64 "]\n", addr, len);
        for (int i = 0; i < c->nmaps; i++) {
            uint64_t mbase = c->maps[i].base, mend = mbase + c->maps[i].size;
            if (addr < mbase || end > mend) continue;
            if (mbase == addr && mend == end) { /* whole map */
                munmap(c->maps[i].host, c->maps[i].size);
                c->maps[i] = c->maps[c->nmaps - 1];
                c->nmaps--;
                c->x[0] = 0; return 0;
            }
            if (mbase == addr) { /* trim head */
                c->maps[i].host += rounded;
                c->maps[i].base += rounded;
                c->maps[i].size -= rounded;
                c->x[0] = 0; return 0;
            }
            if (mend == end) { /* trim tail */
                c->maps[i].size -= rounded;
                c->x[0] = 0; return 0;
            }
            /* split: keep head, shrink the rest into a tail-only map */
            uint8_t *nh = c->maps[i].host + (end - mbase);
            c->maps[i].size = addr - mbase;
            if (c->nmaps >= 64) { c->x[0] = (uint64_t)-ENOMEM; return 0; }
            c->maps[c->nmaps].base = end;
            c->maps[c->nmaps].size = mend - end;
            c->maps[c->nmaps].host = nh;
            c->nmaps++;
            c->x[0] = 0; return 0;
        }
        c->x[0] = (uint64_t)-EINVAL; return 0;
    }
    case 167: { /* prctl: keep the thread name, ignore the rest */
        if ((int)c->x[0] == 16 && c->x[1]) {
            uint8_t *p = a64_guest_ptr(c, c->x[1], 16); if (p) { memset(p, 0, 16); strcpy((char*)p, "motoko"); }
        }
        c->x[0] = 0; return 0;
    }
    case 163: { /* getrlimit */
        uint8_t *p = a64_guest_ptr(c, c->x[1], 16); if (!p) { c->x[0] = (uint64_t)-EFAULT; return 0; }
        uint64_t cur = ~0ULL, max = ~0ULL;
        if (c->x[0] == 7) { cur = max = 1024; }        /* RLIMIT_NOFILE */
        memcpy(p, &cur, 8); memcpy(p + 8, &max, 8);
        c->x[0] = 0; return 0;
    }
    case 164: c->x[0] = 0; return 0; /* setrlimit */
    case 232: c->x[0] = (uint64_t)-ENOSYS; return 0; /* epoll_pwait */
    case 88: case 452: c->x[0] = 0; return 0; /* utimensat: timestamps are advisory */
    case 226: c->x[0] = 0; return 0; /* mprotect: recorded only */
    case 233: c->x[0] = 0; return 0; /* madvise */
    case 214: { /* brk */
        uint64_t addr = c->x[0];
        uint64_t old = c->heap_cur;
        if (getenv("A64_BRK_TRACE")) {
            uint64_t *hp = (uint64_t *)(c->heap + 0);
            fprintf(stderr, "[brk pre pc=%" PRIx64 " x0=%" PRIx64 " cur=%" PRIx64 "]", c->pc, addr, old);
        }
        if (!c->heap) { c->x[0] = 0; return 0; }
        if (addr == 0) {
            if (getenv("A64_BRK_TRACE")) fprintf(stderr, "[brk QUERY pc=%" PRIx64 " -> %" PRIx64 "]", c->pc, old);
            c->x[0] = old; return 0;
        }
        if (addr < c->heap_base || addr > c->heap_base + c->heap_size) {
            if (getenv("A64_BRK_TRACE")) fprintf(stderr, "[brk REJECT %" PRIx64 " cur=%" PRIx64 "]\n", addr, old);
            c->x[0] = old; return 0;
        }
        if (addr < old) {
            /* Linux really unmaps the released pages; regrown pages must read
             * as zero again, so drop the contents instead of keeping them. */
            uint64_t from = ((addr - c->heap_base + 0xFFF) & ~0xFFFull) + c->heap_base;
            uint64_t to   = a64_heap_limit(c);
            if (to > from) memset(c->heap + (from - c->heap_base), 0, to - from);
        }
        c->heap_cur = addr;
        c->x[0] = addr;
        if (getenv("A64_BRK_TRACE")) fprintf(stderr, "[brk %" PRIx64 " -> %" PRIx64 " limit=%" PRIx64 "]\n", old, addr, a64_heap_limit(c));
        return 0;
    }
    case 29: c->x[0] = (uint64_t)-ENOTTY; return 0; /* ioctl */
    case 56: { /* openat */
        char gp[PATH_MAX], hp[PATH_MAX];
        if (getenv("A64_DEBUG")) fprintf(stderr, "[openat x1=%" PRIx64 "]\n", c->x[1]);
        if (a64_guest_str(c, c->x[1], gp, sizeof(gp)) != 0) { c->x[0] = (uint64_t)-EFAULT; return 0; }
        int e = guest_path_host(gp, hp, sizeof(hp), 1);
        if (getenv("A64_DEBUG")) fprintf(stderr, "[openat \"%s\" -> \"%s\" e=%d]\n", gp, hp, e);
        if (e != 0) { c->x[0] = (uint64_t)e; return 0; }
        int fd = openat(AT_FDCWD, hp, (int)c->x[2], (mode_t)c->x[3]);
        c->x[0] = fd < 0 ? (uint64_t)-errno : (uint64_t)fd;
        return 0;
    }
    case 57: { int r = close((int)c->x[0]); c->x[0] = r < 0 ? (uint64_t)-errno : 0; return 0; }
    case 78: { /* readlinkat */
        char gp[PATH_MAX], host[PATH_MAX], target[PATH_MAX], out[PATH_MAX];
        if (a64_guest_str(c, c->x[1], gp, sizeof(gp)) != 0) { c->x[0] = (uint64_t)-EFAULT; return 0; }
        const char *root = getenv("MOTOKO_GUEST_ROOT");
        if (!root) root = "/tmp/motoko-guest-root";
        if (gp[0] == '/') snprintf(host, sizeof(host), "%s%s", root, gp);
        else snprintf(host, sizeof(host), "%s/%s", root, gp);
        ssize_t n = readlink(host, target, sizeof(target) - 1);
        if (n < 0) { c->x[0] = (uint64_t)-errno; return 0; }
        target[n] = 0;
        size_t rl = strlen(root);
        if (target[0] == '/' && strncmp(target, root, rl) == 0) {
            if (target[rl] == 0) strcpy(out, "/");
            else strcpy(out, target + rl);
        } else {
            strcpy(out, target);
        }
        size_t bufsiz = c->x[3], m = strlen(out);
        if (m > bufsiz) m = bufsiz;
        uint8_t *p = a64_guest_ptr(c, c->x[2], m);
        if (!p) { c->x[0] = (uint64_t)-EFAULT; return 0; }
        if (m) memcpy(p, out, m);
        c->x[0] = (uint64_t)m;
        return 0;
    }
    case 93: case 94: c->exit_code = (int)c->x[0]; c->exited = 1; return 0;
    case 172: c->x[0] = 1; return 0; /* getpid */
    case 173: c->x[0] = 1; return 0; /* getppid */
    case 174: case 175: case 176: case 177: c->x[0] = 0; return 0; /* getuid/geteuid/getgid/getegid */
    case 131: c->x[0] = 0; return 0; /* tgkill */
    case 132: c->x[0] = 0; return 0; /* sigaltstack */
    case 134: c->x[0] = 0; return 0; /* rt_sigaction */
    case 135: c->x[0] = 0; return 0; /* rt_sigprocmask */
    case 136: c->x[0] = 0; return 0; /* rt_sigpending */
    case 137: c->x[0] = 0; return 0; /* rt_sigqueueinfo */
    case 96: { /* set_tid_address */
        c->x[0] = 1; return 0;
    }
    case 99: c->x[0] = 0; return 0; /* set_robust_list */
    case 160: { /* uname: always report aarch64 guest */
        uint8_t *p = a64_guest_ptr(c, c->x[0], 390);
        if (!p) { c->x[0] = (uint64_t)-EFAULT; return 0; }
        memset(p, 0, 390);
        strcpy((char *)p + 0, "Linux");
        strcpy((char *)p + 65, "localhost");
        strcpy((char *)p + 130, "5.15.0-motoko");
        strcpy((char *)p + 195, "#1 SMP Motoko");
        strcpy((char *)p + 260, "aarch64");
        c->x[0] = 0; return 0;
    }
    case 293: { /* rseq: accept registration, report a valid single CPU */
        uint64_t area = c->x[0];
        uint32_t len = (uint32_t)c->x[1];
        if (area && len >= 32) {
            uint8_t *p = a64_guest_ptr(c, area, 32);
            if (!p) { c->x[0] = (uint64_t)-EFAULT; return 0; }
            memset(p, 0, 32);
        }
        c->x[0] = 0; return 0;
    }
    case 261: { /* prlimit64: ignore, report success */
        c->x[0] = 0; return 0;
    }
    case 198: { /* socket: not supported yet */
        c->x[0] = (uint64_t)-ENOSYS; return 0;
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
    uint64_t elem_mask = (esize == 64) ? ~0ULL : ((1ULL << esize) - 1);
    uint64_t val = ones & elem_mask;
    uint64_t welem;
    if (r == 0) welem = val;
    else if (esize == 64) welem = ror64(val, r);
    else welem = ((val >> r) | (val << (esize - r))) & elem_mask;
    uint64_t out = 0;
    for (uint64_t i = 0; i < 64; i += esize) out |= welem << i;
    *mask = out;
    return 0;
}

static uint64_t advsimd_expand_imm(int op, int cmode, uint8_t imm8, int *esize) {
    int cm = (cmode >> 1) & 7; /* cmode[3:1] */
    uint64_t imm = 0;
    switch (cm) {
    case 0: imm = imm8; *esize = 32; break;
    case 1: imm = (uint64_t)imm8 << 8; *esize = 32; break;
    case 2: imm = (uint64_t)imm8 << 16; *esize = 32; break;
    case 3: imm = (uint64_t)imm8 << 24; *esize = 32; break;
    case 4: imm = (uint64_t)imm8 | ((uint64_t)imm8 << 8); *esize = 16; break;
    case 5: imm = ((uint64_t)imm8 | ((uint64_t)imm8 << 8)) << 8; *esize = 16; break;
    case 6:
        if ((cmode & 1) == 0) imm = (uint64_t)imm8 | (0xffULL << 8);
        else imm = (uint64_t)imm8 | (0xffffULL << 8);
        *esize = 32; break;
    case 7:
        if (op == 0 && (cmode & 1) == 0) { imm = imm8; *esize = 8; }
        else { for (int i = 0; i < 8; i++) imm |= (uint64_t)imm8 << (i * 8); *esize = 64; }
        break;
    }
    return imm;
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
    g_die_pc = pc;
    {
        static uint64_t hit[4]; static int nhit = -1;
        if (nhit < 0) { nhit = 0; const char *e = getenv("A64_PCHIT");
            while (e && *e && nhit < 4) { hit[nhit++] = strtoull(e, (char **)&e, 16); if (*e == ',') e++; } }
        for (int i = 0; i < nhit; i++) if (pc == hit[i]) {
            fprintf(stderr, "[PCHIT %" PRIx64 "] x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64 " x3=%" PRIx64 " x4=%" PRIx64 " x5=%" PRIx64 " sp=%" PRIx64 " x30=%" PRIx64 "\n",
                    pc, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[5], c->sp, c->x[30]);
            fprintf(stderr, "   x19=%" PRIx64 " x20=%" PRIx64 " x21=%" PRIx64 " x22=%" PRIx64 "\n", c->x[19], c->x[20], c->x[21], c->x[22]);
            fprintf(stderr, "   ring:");
            for (int k = 0; k < 32; k++) fprintf(stderr, " %" PRIx64, g_ring[(g_ri - 32 + k) & 63]);
            fprintf(stderr, "\n");
        }
    }
    uint32_t insn = a64_fetch32(c, pc);
    static FILE *tlog = NULL;
    static int tlog_init = 0;
    if (!tlog_init) { tlog_init = 1; if (access("/tmp/a64trace.on", F_OK) == 0) tlog = fopen("/tmp/a64trace.log", "w"); }
    if (tlog && (pc & 0xfffff) >= 0x2fa0 && (pc & 0xfffff) <= 0x2ff0) {
        for (int i = 0; i < c->nmaps; i++)
            if (pc >= c->maps[i].base && pc < c->maps[i].base + c->maps[i].size && (pc - c->maps[i].base) >= 0xa2f00 && (pc - c->maps[i].base) <= 0xa2ff0) {
                fprintf(tlog, "V %" PRIx64 " v0=%016" PRIx64 " v1=%016" PRIx64 " v2=%016" PRIx64 " v3=%016" PRIx64 " x0=%" PRIx64 " x3=%" PRIx64 " x4=%" PRIx64 "\n",
                        pc, *(uint64_t *)c->v[0], *(uint64_t *)c->v[1], *(uint64_t *)c->v[2], *(uint64_t *)c->v[3], c->x[0], c->x[3], c->x[4]);
                break;
            }
    }
    if (tlog) fprintf(tlog, "%" PRIx64 " %08x x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64 " x19=%" PRIx64 " x20=%" PRIx64 " x21=%" PRIx64 " sp=%" PRIx64 "\n", pc, insn, c->x[0], c->x[1], c->x[2], c->x[19], c->x[20], c->x[21], c->sp);
    g_tot++; g_ring[g_ri++ & 63] = pc;
    if (getenv("A64_HOT")) {
        static uint64_t hp[8192], hc[8192];
        uint64_t i = (pc >> 2) & 8191;
        for (int k = 0; k < 64; k++) { uint64_t j = (i + (uint64_t)k) & 8191; if (hp[j] == pc || hp[j] == 0) { hp[j] = pc; hc[j]++; break; } }
        if ((g_tot % 5000000ULL) == 0) {
            for (int a = 0; a < 10; a++) {
                uint64_t best = 0, bi = 0;
                for (int j = 0; j < 8192; j++) if (hc[j] > best) { best = hc[j]; bi = (uint64_t)j; }
                if (best > 1000) fprintf(stderr, "[HOT %lu%% pc=%" PRIx64 " cnt=%lu]\n", g_tot / 1000, hp[bi], (unsigned long)best);
                hc[bi] = 0;
            }
            memset(hc, 0, sizeof(hc));
        }
    }
    if (getenv("A64_COUNT") && g_tot <= 200) fprintf(stderr, "[C %lu pc=%" PRIx64 " insn=%08x sp=%" PRIx64 " x0=%" PRIx64 "]\n", g_tot, pc, insn, c->sp, c->x[0]);
    if (getenv("A64_WD") && (g_tot & 0x7fff) == 0 && g_tot - g_sysseen > (unsigned long)atoi(getenv("A64_WD"))) {
        fprintf(stderr, "[WD stuck tot=%lu lastsys=%lu pc=%" PRIx64 " sp=%" PRIx64 " x30=%" PRIx64 "]\n", g_tot, g_sysseen, pc, c->sp, c->x[30]);
        fprintf(stderr, "[WD recent:");
        for (int k = 0; k < 16; k++) fprintf(stderr, " %" PRIx64, g_ring[(g_ri - 16 + k) & 63]);
        fprintf(stderr, "]\n");
        if (getenv("A64_WD_DIE")) exit(9);
    }
    if (getenv("A64_PCN")) {
        static unsigned long cnt; static unsigned long lim = 0;
        if (!lim) lim = strtoul(getenv("A64_PCN"), NULL, 10);
        if (++cnt % lim == 0) {
            fprintf(stderr, "[PCN %lu pc=%" PRIx64 " x0=%" PRIx64 " x1=%" PRIx64 " sp=%" PRIx64 " x30=%" PRIx64 "]\n", cnt, pc, c->x[0], c->x[1], c->sp, c->x[30]);
            if (cnt > 20 * lim) exit(9);
        }
    }
    if (getenv("A64_STRL")) {
        static int inr = 0; static uint64_t ent = 0, arg = 0;
        int now = 0;
        for (int i = 0; i < c->nmaps; i++) {
            if (pc >= c->maps[i].base && pc < c->maps[i].base + c->maps[i].size) {
                uint64_t o = pc - c->maps[i].base;
                if (o >= 0xa2e00 && o < 0xa3100) now = 1;
                break;
            }
        }
        if (now && !inr) { inr = 1; ent = pc; arg = c->x[0]; }
        else if (!now && inr) {
            inr = 0;
            uint8_t *sv = a64_guest_ptr(c, arg, 64);
            unsigned long hl = 0, hl2 = 0;
            if (sv) { while (sv[hl] && hl < 64) hl++; }
            uint8_t *rv = a64_guest_ptr(c, arg + c->x[0], 8);
            if (rv) { while (rv[hl2] && hl2 < 8) hl2++; }
            fprintf(stderr, "[STRL ent=%" PRIx64 " ret=%" PRIx64 " hostlen=%lu cont=%lu text=\"%.32s\"%s]\n",
                    ent, c->x[0], hl, hl2, sv ? (char *)sv : "?", c->x[0] != hl ? " MISMATCH" : "");
        }
    }
    if (getenv("A64_DEBUG") && pc == 0x7ffffdde0000ULL + 0x27d0c && getenv("A64_ABORT")) {
        fprintf(stderr, "[ABORT-IN caller x30=%" PRIx64 " x0=%" PRIx64 " sp=%" PRIx64 "]\n", c->x[30], c->x[0], c->sp);
    }
    if (getenv("A64_DEBUG") && getenv("A64_STRLEN")) {
        for (int i = 0; i < c->nmaps; i++) {
            if (pc >= c->maps[i].base && pc < c->maps[i].base + c->maps[i].size) {
                uint64_t o = pc - c->maps[i].base;
                if (o == 0xf9374 || o == 0xf9398) {
                    uint8_t *s0 = a64_guest_ptr(c, c->x[19], 64);
                    if (getenv("A64_SCHK")) {
                        unsigned long host_len = 0;
                        if (s0) { while (s0[host_len] && host_len < 64) host_len++; }
                        fprintf(stderr, "[SCHK o=%" PRIx64 " strlen=%" PRIx64 " destlen=%" PRIx64 " src=%" PRIx64 " dst=%" PRIx64 " hostlen=%lu text=\"%.32s\"%s]\n",
                                o, c->x[0], c->x[20], c->x[19], c->x[21], host_len, s0 ? (char *)s0 : "?",
                                (c->x[0] != host_len && o == 0xf9374) ? " MISMATCH" : "");
                    }
                }
                if (o >= 0xa3000 && o <= 0xa3088) {
                    fprintf(stderr, "[STR o=%" PRIx64 " x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64 " x4=%" PRIx64 " v1=%016" PRIx64 " %016" PRIx64 " v2=%016" PRIx64 "]\n",
                            o, c->x[0], c->x[1], c->x[2], c->x[4],
                            *(uint64_t *)c->v[1], *(uint64_t *)(c->v[1] + 8), *(uint64_t *)c->v[2]);
                }
                break;
            }
        }
    }
    if (getenv("A64_INITVAR") && (pc == 0x4005b788 || pc == 0x4005b78c || pc == 0x4005b7ac)) {
        uint8_t *sv = a64_guest_ptr(c, c->x[28], 48);
        fprintf(stderr, "[IV pc=%" PRIx64 " x28=%" PRIx64 " x20=%" PRIx64 " x0=%" PRIx64 " str=\"%.40s\"]\n",
                pc, c->x[28], c->x[20], c->x[0], sv ? (char *)sv : "?");
    }
    if (getenv("A64_DEBUG") && (pc == 0x40059660 || pc == 0x4005967c)) {
        char sbuf[256]; sbuf[0] = 0;
        uint8_t *sp_ = a64_guest_ptr(c, c->x[23] ? c->x[23] : 1, 1);
        if (sp_) { int n = 0; for (; n < 200; n++) { uint8_t *q = a64_guest_ptr(c, c->x[23] + (uint64_t)n, 1); if (!q) break; sbuf[n] = (char)*(uint8_t *)q; if (sbuf[n] == 0) break; } sbuf[n < 200 ? n : 199] = 0; }
        fprintf(stderr, "[STRCPYCHK pc=%" PRIx64 " x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64 " x23=%" PRIx64 " s=\"%s\" len=%d]\n",
                pc, c->x[0], c->x[1], c->x[2], c->x[23], sbuf, (int)strlen(sbuf));
    }
    if (getenv("A64_DEBUG") && (pc == 0x400b1840 || pc == 0x400b189c)) {
        fprintf(stderr, "[BINDVAR pc=%" PRIx64 " insn=%08x x0=%" PRIx64 " x1=%" PRIx64 " x20=%" PRIx64 " x30=%" PRIx64 "]\n",
                pc, insn, c->x[0], c->x[1], c->x[20], c->x[30]);
    }
    if (getenv("A64_DEBUG") && (pc == 0x400ce8b8 || pc == 0x400ce8bc || pc == 0x400ce8c0)) {
        uint64_t nb = c->x[19] + 0xc28;
        uint8_t *f72 = a64_guest_ptr(c, nb + 72, 4);
        uint8_t *f80 = a64_guest_ptr(c, nb + 80, 8);
        fprintf(stderr, "[PFIN pc=%" PRIx64 " insn=%08x x19=%" PRIx64 " nb=%" PRIx64 " f72=%x f80=%" PRIx64 "]\n",
                pc, insn, c->x[19], nb, f72 ? *(uint32_t *)f72 : 0xdead, f80 ? *(uint64_t *)f80 : 0xdead);
    }
    if (getenv("A64_DEBUG") && (pc == 0x400472e0 || pc == 0x40047314 || pc == 0x400972d0 || pc == 0x400972f8)) {
        fprintf(stderr, "[VNREF pc=%" PRIx64 " insn=%08x x0=%" PRIx64 " x19=%" PRIx64 " x20=%" PRIx64 " x29=%" PRIx64 " sp=%" PRIx64 " x30=%" PRIx64 "]\n",
                pc, insn, c->x[0], c->x[19], c->x[20], c->x[29], c->sp, c->x[30]);
    }
    if (getenv("A64_DEBUG") && (pc == 0x400cd05c || pc == 0x400cd070 || pc == 0x400cd150 || pc == 0x400cd1c0 || pc == 0x400cc410 || pc == 0x400cc0fc)) {
        fprintf(stderr, "[PFLOW pc=%" PRIx64 " insn=%08x x0=%" PRIx64 " w23=%" PRIx64 " x24=%" PRIx64 " x21=%" PRIx64 "]\n",
                pc, insn, c->x[0], (uint32_t)c->x[23], c->x[24], c->x[21]);
    }
    static uint64_t last_hp7b = 0, last_hp7f = 0;
    if (c->heap && getenv("A64_DEBUG")) {
        uint64_t *hp = (uint64_t *)c->heap;
        uint64_t v7b = hp[0x7b]; /* [0x3d8] = top size after malloc(e) */
        uint64_t v7f = hp[0x7f]; /* [0x3f8] = top size after malloc(18) */
        if (v7b != last_hp7b) {
            fprintf(stderr, "[HP7B %" PRIx64 " -> %" PRIx64 " at pc=%" PRIx64 " insn=%08x]\n",
                last_hp7b, v7b, pc, insn);
            last_hp7b = v7b;
        }
        if (v7f != last_hp7f) {
            fprintf(stderr, "[HP7F %" PRIx64 " -> %" PRIx64 " at pc=%" PRIx64 " insn=%08x]\n",
                last_hp7f, v7f, pc, insn);
            last_hp7f = v7f;
        }
    }
    if (getenv("A64_TRACE")) fprintf(stderr, "pc=%" PRIx64 " insn=%08x sp=%" PRIx64 " x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64 " x3=%" PRIx64 " x4=%" PRIx64 " x20=%" PRIx64 " x8=%" PRIx64 " x19=%" PRIx64 " x28=%" PRIx64 " x5=%" PRIx64 " x22=%" PRIx64 "\n", pc, insn, c->sp, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[20], c->x[8], c->x[19], c->x[28], c->x[5], c->x[22]);
    if (getenv("A64_DEBUG") && pc > 0x7ffff0000000ULL && insn == 0xca010000U) {
        uint64_t ft = c->x[24];
        fprintf(stderr, "[NSSFUNC ft=%" PRIx64 " x0=%" PRIx64 " x1(guard)=%" PRIx64 "]\n", ft, c->x[0], c->x[1]);
        uint8_t *p = a64_guest_ptr(c, ft, 64);
        if (p) for (int i = 0; i < 8; i++) { uint64_t v = 0; memcpy(&v, p + i*8, 8); fprintf(stderr, "  ft%d=%" PRIx64 "\n", i, v); }
    }
    if (getenv("A64_DEBUG") && (pc & 0xfffffULL) == 0x1e534ULL && pc > 0x7ffff0000000ULL) {
        fprintf(stderr, "[GPW x1(TP)=%" PRIx64 " x0(off)=%" PRIx64 " -> x19=%" PRIx64 "]\n", c->x[1], c->x[0], c->x[1] + c->x[0]);
    }
    if (getenv("A64_DEBUG") && pc == 0x7000fc7cULL) {
        fprintf(stderr, "[UDIV x19=%" PRIx64 " x21=%" PRIx64 "]\n", c->x[19], c->x[21]);
    }
    if (getenv("A64_DEBUG") && pc == 0x700182c8ULL) {
        uint64_t ra = c->x[1];
        uint8_t *r = a64_guest_ptr(c, ra, 16);
        fprintf(stderr, "[DLRAND ptr=%" PRIx64 "]", ra);
        if (r) for (int i = 0; i < 16; i++) fprintf(stderr, " %02x", r[i]);
        fprintf(stderr, "\n");
    }
    if (getenv("A64_DEBUG") && pc > 0x7ffff0000000ULL && (pc & 0xfffffULL) == 0x10f90ULL) {
        uint64_t ni = c->x[0];
        fprintf(stderr, "[NSS2IN ni=%" PRIx64 "]", ni);
        uint8_t *q = a64_guest_ptr(c, ni, 8);
        uint64_t sv = 0;
        if (q) { memcpy(&sv, q, 8); fprintf(stderr, " *ni=%" PRIx64 "", sv); }
        q = a64_guest_ptr(c, sv, 64);
        if (q) for (int i = 0; i < 8; i++) { uint64_t v = 0; memcpy(&v, q + i*8, 8); fprintf(stderr, " sv%d=%" PRIx64 "", i, v); }
        fprintf(stderr, "\n");
    }
    if (getenv("A64_DEBUG") && pc > 0x7ffff0000000ULL && (pc & 0xfffffULL) == 0x10fc8ULL) {
        /* __nss_next2: ldr x0,[x4,#16] -> dump the nss functions table */
        uint64_t ft = c->x[4] + 16;
        uint64_t ni = c->x[19];
        fprintf(stderr, "[NSSFT x4=%" PRIx64 " ni=%" PRIx64 " lr=%" PRIx64 " fp=%" PRIx64 "]", c->x[4], ni, c->x[30], c->x[29]);
        {
            uint8_t *q = a64_guest_ptr(c, ni, 32);
            if (q) for (int i = 0; i < 4; i++) { uint64_t v = 0; memcpy(&v, q + i*8, 8); fprintf(stderr, " ni%d=%" PRIx64 "", i, v); }
        }
        fprintf(stderr, "\n");
        for (int i = 0; i < 12; i++) {
            uint8_t *p = a64_guest_ptr(c, ft + (uint64_t)i * 8, 8);
            uint64_t v = 0;
            if (p) memcpy(&v, p, 8);
            fprintf(stderr, "  ft[%d] = %" PRIx64 "\n", i, v);
        }
    }
    if (getenv("A64_DEBUG") && (pc & 0xfffffULL) == 0x10f3cULL && pc > 0x7ffff0000000ULL) {
        /* __nss_lookup: ldr x0,[x4,#16] -> x4 = functions table base */
        uint64_t ft = c->x[4];
        fprintf(stderr, "[NSSLK fct=%" PRIx64 "]\n", ft);
        for (int i = 0; i < 16; i++) {
            uint8_t *p = a64_guest_ptr(c, ft + (uint64_t)i * 8, 8);
            uint64_t v = 0;
            if (p) memcpy(&v, p, 8);
            fprintf(stderr, "  fct[%d] = %" PRIx64 "\n", i, v);
        }
    }
    if (getenv("A64_DEBUG") && (pc & 0xfffffULL) == 0x10918ULL) {
        /* __nss_module_get_function: eor x0,x0,x1 -> x0=demangled ptr, x1=guard */
        uint64_t guard = c->x[1];
        uint64_t demangled = c->x[0];
        /* also read the GOT slot for __pointer_chk_guard to verify address */
        uint64_t libc_base = pc - 0x110918ULL;
        uint64_t got = 0;
        uint8_t *gp = a64_guest_ptr(c, libc_base + 0x1af6e8ULL, 8);
        uint64_t guard_addr = 0;
        if (gp) memcpy(&guard_addr, gp, 8);
        uint8_t *gv = a64_guest_ptr(c, guard_addr, 8);
        uint64_t guard_val = 0;
        if (gv) memcpy(&guard_val, gv, 8);
        fprintf(stderr, "[NSSDEM demangled=%" PRIx64 " guard(x1)=%" PRIx64 " got=%" PRIx64 " guard_addr=%" PRIx64 " guard_val=%" PRIx64 "]\n",
            demangled, guard, got, guard_addr, guard_val);
    }
    if (getenv("A64_DEBUG") && pc == 0x7ffffddc6470ULL) {
        uint64_t *hp = (uint64_t *)c->heap;
        fprintf(stderr, "[MALLOC req=%" PRIx64 " hp0=%" PRIx64 " hp1=%" PRIx64 " hp2=%" PRIx64 " hp3=%" PRIx64 "]\n",
            c->x[0], hp[0], hp[1], hp[2], hp[3]);
    }
    if (getenv("A64_DEBUG") && pc == 0x7ffffddc4c54ULL) {
        fprintf(stderr, "[INTMALLOC av=%" PRIx64 " bytes=%" PRIx64 "]\n", c->x[0], c->x[1]);
    }
    if (getenv("A64_DEBUG") && pc == 0x7000271cULL) {
        fprintf(stderr, "[STNULL x26=%" PRIx64 " w24=%u x24=%" PRIx64 " target=%" PRIx64 "]\n", c->x[26], (uint32_t)c->x[24], c->x[24], c->x[26] + (uint64_t)((uint32_t)c->x[24]) * 8);
    }
    if (getenv("A64_DEBUG") && pc == 0x7001c700ULL) {
        uint8_t *mp = a64_guest_ptr(c, c->x[1], 16);
        fprintf(stderr, "[mcp dst=%" PRIx64 " src=%" PRIx64 " n=%" PRIx64 " x5=%" PRIx64 " x26=%" PRIx64 "]", c->x[0], c->x[1], c->x[2], c->x[5], c->x[26]);
        if (mp) fprintf(stderr, " src[0]=%016" PRIx64 " src[8]=%016" PRIx64, *(uint64_t*)mp, *(uint64_t*)(mp+8));
        fprintf(stderr, "\n");
    }
    if (getenv("A64_DEBUG") && (pc == 0x7001bfa8ULL || pc == 0x7001bfe0ULL)) {
        fprintf(stderr, "[vv]"); for (int i=0;i<16;i++) fprintf(stderr," %02x", c->v[1][i]); fprintf(stderr,"\n");
        fprintf(stderr, "[v2]"); for (int i=0;i<16;i++) fprintf(stderr," %02x", c->v[2][i]); fprintf(stderr,"\n");
        fprintf(stderr, "[v3]"); for (int i=0;i<16;i++) fprintf(stderr," %02x", c->v[3][i]); fprintf(stderr,"\n");
        fprintf(stderr, "[v5]"); for (int i=0;i<16;i++) fprintf(stderr," %02x", c->v[5][i]); fprintf(stderr,"\n");
    }
    c->pc = pc + 4;
    if (getenv("A64_LDQ") && (insn == 0x4e20bc01U || insn == 0x4e21bc22U))
        fprintf(stderr, "[SEEN insn=%08x pc=%" PRIx64 "]\n", insn, pc);

    if ((insn & 0x1fe00000U) == 0x1a800000U) { /* csel/csinc/csinv/csneg */
        int sf = (insn >> 31) & 1;
        /* op is split across bit 30 and bit 10: 00 csel, 01 csinc, 10 csinv, 11 csneg */
        int op = (((insn >> 30) & 1) << 1) | ((insn >> 10) & 1);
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
    if ((insn & 0x7f400000U) == 0x7a400000U || (insn & 0x7f400000U) == 0x3a400000U) { /* ccmp/ccmn */
        int sf = (insn >> 31) & 1;
        int sub = (insn >> 30) & 1; /* 1 = ccmp (sub), 0 = ccmn (add) */
        int rn = (insn >> 5) & 31;
        int cond = (insn >> 12) & 0xf;
        int is_reg = ((insn >> 11) & 1) == 0;
        uint64_t b = is_reg ? c->x[(insn >> 16) & 31] : (uint64_t)((insn >> 16) & 0x1f);
        uint64_t a = c->x[rn];
        if (!sf) { a &= 0xffffffffULL; b &= 0xffffffffULL; }
        if (condition(c, cond)) {
            if (sub) {
                uint64_t r = a - b;
                if (!sf) r &= 0xffffffffULL;
                set_sub_flags(c, a, b, r, sf);
            } else {
                uint64_t r = a + b;
                if (!sf) r &= 0xffffffffULL;
                int bits = sf ? 64 : 32;
                uint64_t sign = 1ULL << (bits - 1);
                uint64_t mask = sf ? ~0ULL : 0xffffffffULL;
                int n = (r & sign) != 0;
                int z = (r & mask) == 0;
                int cy = (a + b) > mask;
                uint64_t sa = a & sign, sb = b & sign, sr = r & sign;
                int v = ((sa == sb) && (sr != sa));
                c->nzcv = (uint32_t)((n << 31) | (z << 30) | (cy << 29) | (v << 28));
            }
        } else c->nzcv = (insn & 0xf) << 28;
        return 0;
    }
    if ((insn & 0xffffffe0U) == 0xd53bd040U) { if ((insn & 31) != 31) c->x[insn & 31] = c->tpidr; return 0; } /* mrs xN, tpidr_el0 */
    if ((insn & 0xffffffe0U) == 0xd51bd040U) { uint64_t nv = ((insn & 31) == 31) ? 0 : c->x[insn & 31]; if (getenv("A64_DEBUG")) fprintf(stderr, "[MSR tpidr=0x%" PRIx64 " pc=%" PRIx64 "]\n", nv, c->pc); c->tpidr = nv; return 0; } /* msr tpidr_el0, xN */
    if ((insn & 0xffffffe0U) == 0xd53b00e0U) { if ((insn & 31) != 31) c->x[insn & 31] = 0x10; return 0; } /* mrs xN, dczid_el0 */
    if ((insn & 0xfff00000U) == 0xd5300000U) { /* other mrs */
        if ((insn & 31) != 31) c->x[insn & 31] = 0;
        return 0;
    }
    if (insn == 0xd50b7423U) return 0; /* dc zva */

    if ((insn & 0x7f000000U) == 0x36000000U || (insn & 0x7f000000U) == 0x37000000U) { /* tbz/tbnz */
        int nz = (insn & 0x01000000U) ? 1 : 0;
        int bit = ((insn >> 19) & 0x1f) | (((insn >> 31) & 1) << 5);
        uint64_t v = ((insn & 31) == 31) ? 0 : c->x[insn & 31];
        uint64_t off = sx(((insn >> 5) & 0x3fff) << 2, 16);
        if (((v >> bit) & 1) == (uint64_t)nz) c->pc = pc + off;
        return 0;
    }
    if ((insn & 0xffe0fc00U) == 0x4e000c00U) { /* dup vD.<T>, wN (element size from imm5) */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        int imm5 = (insn >> 16) & 0x1f;
        int esize = 8, eb = imm5;
        while (eb > 1) { eb >>= 1; esize <<= 1; }
        if (esize > 64) esize = 64;
        int n = 16 / (esize / 8);
        uint64_t val = c->x[rn];
        for (int i = 0; i < n; i++)
            memcpy(c->v[rd] + i * (esize / 8), &val, esize / 8);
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
        if (getenv("A64_DEBUG") && ((addr >= 0x7ffffdf17b00ULL && addr < 0x7ffffdf17b40ULL) || (addr >= 0x7ffffdf19000ULL && addr < 0x7ffffdf19420ULL)))
            fprintf(stderr, "[STRQ va=%" PRIx64 " v0=%016" PRIx64 " pc=%" PRIx64 "]\n", addr, *(uint64_t*)c->v[rt], c->pc);
        memcpy(p, c->v[rt], 16);
        if (getenv("A64_LDQ"))
            fprintf(stderr, "[STRQ2 rt=%d addr=%" PRIx64 " d0=%016" PRIx64 " d1=%016" PRIx64 "]\n", rt, addr,
                    (unsigned long long)*(uint64_t *)c->v[rt], (unsigned long long)*(uint64_t *)(c->v[rt] + 8));
        return 0;
    }
    if ((insn & 0x3F200C00U) == 0x3C000000U) { /* ldur/stur SIMD&FP unscaled offset; bits11-10=00 excludes pre/post-index */
        int size = (insn >> 30) & 3;
        int v = (insn >> 26) & 1;
        int opc = (insn >> 22) & 3;
        int L = opc & 1;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        int64_t imm = sx((insn >> 12) & 0x1ff, 9);
        int nbytes = (opc >= 2) ? 16 : (1 << size);
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint8_t *p = a64_guest_ptr(c, base + (uint64_t)imm, nbytes);
        if (!p) die("simd mem outside");
        if (L) memcpy(c->v[rt], p, nbytes);
        else memcpy(p, c->v[rt], nbytes);
        return 0;
    }
    if ((insn & 0x3E000000U) == 0x2C000000U) { /* stp/ldp SIMD&FP (s/d/q, signed/pre/post) */
        int opc = (insn >> 30) & 3;   /* 0=s(4B), 1=d(8B), 2=q(16B) */
        int load = (insn >> 22) & 1;
        int mode = (insn >> 23) & 3;
        int nbytes = 4 << opc;
        int64_t imm = sx((insn >> 15) & 0x7f, 7) * nbytes;
        int rn = (insn >> 5) & 31, rt = insn & 31, rt2 = (insn >> 10) & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + ((mode == 2 || mode == 3) ? (uint64_t)imm : 0);
        uint8_t *p = a64_guest_ptr(c, addr, nbytes * 2);
        if (!p) {
            fprintf(stderr, "a64mini: stp/ldp-q outside insn=%08x pc=%" PRIx64 " rn=%d rt=%d rt2=%d base=%" PRIx64 " imm=%" PRId64 " addr=%" PRIx64 "\n",
                    insn, c->pc, rn, rt, rt2, base, imm, addr);
            fprintf(stderr, "  x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64 " x3=%" PRIx64 " x4=%" PRIx64 " x30=%" PRIx64 " x29=%" PRIx64 "\n", c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[30], c->x[29]);
            fprintf(stderr, "  image=[%" PRIx64 ",%" PRIx64 ") interp=[%" PRIx64 ",%" PRIx64 ") stack=[%" PRIx64 ",%" PRIx64 ") heap=[%" PRIx64 ",%" PRIx64 ")\n",
                    c->image_base, c->image_base + c->image_size, c->interp_base, c->interp_base + c->interp_size,
                    c->stack_base, c->stack_base + STACK_SIZE, c->heap_base, c->heap_base + c->heap_size);
            for (int mi = 0; mi < c->nmaps; mi++)
                fprintf(stderr, "  map[%d]=[%" PRIx64 ",%" PRIx64 ")\n", mi, c->maps[mi].base, c->maps[mi].base + c->maps[mi].size);
            uint64_t fp = c->x[29];
            for (int fi = 0; fi < 12 && fp; fi++) {
                uint8_t *pp = a64_guest_ptr(c, fp, 16);
                if (!pp) break;
                uint64_t nf, ra; memcpy(&nf, pp, 8); memcpy(&ra, pp + 8, 8);
                fprintf(stderr, "  bt[%d] ret=%" PRIx64 "\n", fi, ra);
                fp = nf;
            }
            exit(3);
        }
        if (load) { memcpy(c->v[rt], p, nbytes); memcpy(c->v[rt2], p + nbytes, nbytes); }
        else {
            if (getenv("A64_DEBUG") && ((addr >= 0x7ffffdf17b00ULL && addr < 0x7ffffdf17b40ULL) || (addr >= 0x7ffffdf19000ULL && addr < 0x7ffffdf19420ULL)))
                fprintf(stderr, "[STPQ va=%" PRIx64 " v0=%016" PRIx64 " pc=%" PRIx64 "]\n", addr, *(uint64_t*)c->v[rt], c->pc);
            memcpy(p, c->v[rt], nbytes); memcpy(p + nbytes, c->v[rt2], nbytes);
        }
        if (mode == 1 || mode == 3) {
            uint64_t nb = base + (uint64_t)imm;
            if (rn == 31) c->sp = nb; else c->x[rn] = nb;
        }
        return 0;
    }
    if ((insn & 0x9FF80C00U) == 0x0F000400U) { /* movi (vector) */
        int q = (insn >> 30) & 1;
        int op = (insn >> 29) & 1;
        int cmode = (insn >> 12) & 0xf;
        uint8_t imm8 = (uint8_t)((((insn >> 16) & 0x7) << 5) | ((insn >> 5) & 0x1f));
        int rd = insn & 31;
        int esize;
        uint64_t imm = advsimd_expand_imm(op, cmode, imm8, &esize);
        int nbytes = q ? 16 : 8;
        int ebytes = esize / 8;
        for (int off = 0; off < nbytes; off += ebytes)
            for (int b = 0; b < ebytes; b++)
                c->v[rd][off + b] = (uint8_t)(imm >> (b * 8));
        return 0;
    }
    if ((insn & 0xBF200000U) == 0x0C000000U) { /* ld1/ld2/ld3/ld4 (multiple structures, no offset) */
        int q = (insn >> 30) & 1;
        int L = (insn >> 22) & 1;
        int opcode = (insn >> 12) & 0xf;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        int nreg = 0;
        switch (opcode) {
        case 7:  nreg = 1; break; /* ld1/st1 */
        case 10: nreg = 2; break; /* ld1/st1 */
        case 6:  nreg = 3; break; /* ld1/st1 */
        case 2:  nreg = 4; break; /* ld1/st1 */
        case 4:  nreg = 2; break; /* ld2/st2 */
        case 5:  nreg = 3; break; /* ld2/st2 */
        case 1:  nreg = 3; break; /* ld3/st3 */
        case 0:  nreg = 4; break; /* ld4/st4 */
        default: die("unimplemented SIMD multi load/store");
        }
        int rbytes = q ? 16 : 8;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint8_t *p = a64_guest_ptr(c, base, (uint64_t)rbytes * nreg);
        if (!p) {
            fprintf(stderr, "a64mini: simd multi outside base=%" PRIx64 " pc=%" PRIx64 " nreg=%d rbytes=%d rn=%d insn=%08x x0=%" PRIx64 " x19=%" PRIx64 " x20=%" PRIx64 " x30=%" PRIx64 "\n",
                    base, c->pc, nreg, rbytes, rn, insn, c->x[0], c->x[19], c->x[20], c->x[30]);
            die("simd multi load/store outside");
        }
        for (int i = 0; i < nreg; i++) {
            int v = (rt + i) & 31;
            if (L) memcpy(c->v[v], p + (uint64_t)i * rbytes, rbytes);
            else memcpy(p + (uint64_t)i * rbytes, c->v[v], rbytes);
        }
        return 0;
    }
    if ((insn & 0xBFFFFC00U) == 0x0CDF7000U) { /* ld1 {vN.8b/16b/4h/8h/2s/4s/1d/2d}, [xN], #8/#16 (post-index) */
        int q = (insn >> 30) & 1;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        int nbytes = q ? 16 : 8;
        uint8_t *p = a64_guest_ptr(c, base, nbytes);
        if (!p) die("ld1 post-index outside");
        memcpy(c->v[rt], p, nbytes);
        if (!q) memset(c->v[rt] + 8, 0, 8);
        uint64_t nb = base + (uint64_t)nbytes;
        if (rn == 31) c->sp = nb; else c->x[rn] = nb;
        return 0;
    }
    if ((insn & 0xBF3FFC00U) == 0x0D00CC00U) { /* ld1r {vN.8b/16b/4h/8h/2s/4s/1d/2d}, [xN] */
        int q = (insn >> 30) & 1;
        int size = (insn >> 10) & 3;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        int esize = 1 << size;
        int nbytes = q ? 16 : 8;
        uint8_t *p = a64_guest_ptr(c, base, esize);
        if (!p) die("ld1r outside");
        for (int off = 0; off < nbytes; off += esize)
            memcpy(c->v[rt] + off, p, esize);
        return 0;
    }
    if ((insn & 0xBF3FFC00U) == 0x0E209800U) { /* cmeq (vector, zero) */
        int q = (insn >> 30) & 1;
        int esize = 8 << ((insn >> 22) & 3);
        int rn = (insn >> 5) & 31, rd = insn & 31;
        int nbytes = q ? 16 : 8, ebytes = esize / 8;
        for (int off = 0; off < nbytes; off += ebytes) {
            int eq = 1;
            for (int b = 0; b < ebytes; b++) if (c->v[rn][off + b] != 0) eq = 0;
            for (int b = 0; b < ebytes; b++) c->v[rd][off + b] = eq ? 0xff : 0;
        }
        if (!q) memset(c->v[rd] + 8, 0, 8);
        return 0;
    }
    if ((insn & 0xBF20FC00U) == 0x2E208C00U) { /* cmeq (vector, register) */
        int q = (insn >> 30) & 1;
        int esize = 8 << ((insn >> 22) & 3);
        int rm = (insn >> 16) & 31, rn = (insn >> 5) & 31, rd = insn & 31;
        int nbytes = q ? 16 : 8, ebytes = esize / 8;
        for (int off = 0; off < nbytes; off += ebytes) {
            int eq = 1;
            for (int b = 0; b < ebytes; b++) if (c->v[rn][off + b] != c->v[rm][off + b]) eq = 0;
            for (int b = 0; b < ebytes; b++) c->v[rd][off + b] = eq ? 0xff : 0;
        }
        if (!q) memset(c->v[rd] + 8, 0, 8);
        return 0;
    }
    if ((insn & 0xBF200000U) == 0x2E000000U) { /* ext Vd, Vn, Vm, #index */
        int q = (insn >> 30) & 1;  /* bit30 in enc: 0x2e000000 vs 0x6e000000 */
        int rn = (insn >> 5) & 31, rd = insn & 31, rm = (insn >> 16) & 31;
        int index = (insn >> 11) & 0xf;
        int nbytes = q ? 16 : 8;
        uint8_t tmp[32];
        memcpy(tmp, c->v[rn], nbytes);
        memcpy(tmp + nbytes, c->v[rm], nbytes);
        memcpy(c->v[rd], tmp + index, nbytes);
        if (!q) memset(c->v[rd] + 8, 0, 8);
        return 0;
    }
    if ((insn & 0x9F20F400U) == 0x0E203400U) { /* cmhs/cmhi/cmgt/cmge (vector, register) */
        int q = (insn >> 30) & 1;
        int u = (insn >> 29) & 1;
        int gt = (insn >> 11) & 1;
        int esize = 8 << ((insn >> 22) & 3);
        int rm = (insn >> 16) & 31, rn = (insn >> 5) & 31, rd = insn & 31;
        int nbytes = q ? 16 : 8, ebytes = esize / 8;
        for (int off = 0; off < nbytes; off += ebytes) {
            uint64_t a = 0, b = 0;
            memcpy(&a, c->v[rn] + off, ebytes);
            memcpy(&b, c->v[rm] + off, ebytes);
            int cmp;
            if (u) {
                cmp = gt ? (a >= b) : (a > b);
            } else {
                int64_t sa = a, sb = b;
                if (ebytes == 1) { sa = (int8_t)a; sb = (int8_t)b; }
                else if (ebytes == 2) { sa = (int16_t)a; sb = (int16_t)b; }
                else if (ebytes == 4) { sa = (int32_t)a; sb = (int32_t)b; }
                cmp = gt ? (sa >= sb) : (sa > sb);
            }
            for (int b2 = 0; b2 < ebytes; b2++) c->v[rd][off + b2] = cmp ? 0xff : 0;
        }
        if (!q) memset(c->v[rd] + 8, 0, 8);
        return 0;
    }
    if ((insn & 0x1F20FC00U) == 0x0E201C00U) { /* SIMD logical: and/bic/orr/orn/eor/bsl/bit/bif (vector) */
        int q = (insn >> 30) & 1;
        int u = (insn >> 29) & 1;
        int sz = (insn >> 22) & 3;
        int rm = (insn >> 16) & 31, rn = (insn >> 5) & 31, rd = insn & 31;
        int nbytes = q ? 16 : 8;
        int op = (u << 2) | sz;
        uint8_t vd[16];
        memcpy(vd, c->v[rd], 16);
        for (int i = 0; i < nbytes; i++) {
            uint8_t a = c->v[rn][i], b = c->v[rm][i], d = vd[i];
            uint8_t r;
            switch (op) {
            case 0: r = a & b; break;                 /* and: Vd = Vn & Vm */
            case 1: r = a & (uint8_t)~b; break;       /* bic: Vd = Vn & ~Vm */
            case 2: r = a | b; break;                 /* orr: Vd = Vn | Vm */
            case 3: r = a | (uint8_t)~b; break;       /* orn: Vd = Vn | ~Vm */
            case 4: r = a ^ b; break;                 /* eor: Vd = Vn ^ Vm */
            case 5: r = (a & d) | (b & (uint8_t)~d); break; /* bsl: Vd? Vn : Vm */
            case 6: r = (a & b) | (d & (uint8_t)~b); break; /* bit: Vm? Vn : Vd */
            default: r = (d & b) | (a & (uint8_t)~b); break;/* bif: Vm? Vd : Vn */
            }
            c->v[rd][i] = r;
        }
        if (!q) memset(c->v[rd] + 8, 0, 8);
        if (getenv("A64_DEBUG") && op == 4) {
            fprintf(stderr, "[VEOR rd=%d rn=%d rm=%d res=%016" PRIx64 " a=%016" PRIx64 " b=%016" PRIx64 " pc=%" PRIx64 "]\n",
                rd, rn, rm, *(uint64_t*)c->v[rd], *(uint64_t*)c->v[rn], *(uint64_t*)c->v[rm], c->pc);
        }
        return 0;
    }
    if ((insn & 0x9F80FC00U) == 0x0F008400U) { /* shrn/shrn2 (shift right narrow) */
        int q = (insn >> 30) & 1;
        int u = (insn >> 29) & 1;
        int immh = (insn >> 19) & 0xf;
        int immb = (insn >> 16) & 0x7;
        int rn = (insn >> 5) & 31, rd = insn & 31;
        int hs = 0;
        for (int i = 0; i < 3; i++) if (immh & (1 << i)) hs = i;
        int esize = 8 << hs;                    /* dest element size */
        int selem = esize * 2;                  /* source element size */
        int shift = 2 * esize - ((immh << 3) | immb);
        int elements = 64 / esize;
        int ebytes = esize / 8;
        uint8_t *dst = c->v[rd] + (u ? 8 : 0);
        for (int e = 0; e < elements; e++) {
            uint64_t val = 0;
            memcpy(&val, c->v[rn] + e * (selem / 8), selem / 8);
            val >>= shift;
            for (int b = 0; b < ebytes; b++) dst[e * ebytes + b] = (uint8_t)(val >> (b * 8));
        }
        if (!u) memset(c->v[rd] + 8, 0, 8);
        return 0;
    }
    if ((insn & 0xFFE0FC00U) == 0x1E601000U || (insn & 0xFFE0FC00U) == 0x1E201000U) { /* fmov <d|s>N, #imm8 */
        unsigned imm8 = (unsigned)((insn >> 13) & 0xFF);
        int b6 = (imm8 >> 6) & 1;
        uint64_t sign = (uint64_t)((imm8 >> 7) & 1);
        uint64_t fexp = ((uint64_t)(~b6 & 1) << 10) | ((uint64_t)(b6 ? 0xFFu : 0u) << 2) | ((imm8 >> 4) & 3);
        uint64_t frac = (uint64_t)(imm8 & 0xF);
        double dv;
        if ((insn & 0x00600000U) == 0x00400000U) {          /* double form */
            uint64_t bits = (sign << 63) | (fexp << 52) | (frac << 48);
            memcpy(&dv, &bits, 8);
        } else {
            uint32_t bits = (uint32_t)((sign << 31) | (((fexp >> 3) & 0xFF) << 23) | ((frac & 0xF) << 19));
            float fv; memcpy(&fv, &bits, 4); dv = (double)fv;
            memcpy(c->v[insn & 31], &fv, 4); memset(c->v[insn & 31] + 4, 0, 12);
            return 0;
        }
        memcpy(c->v[insn & 31], &dv, 8); memset(c->v[insn & 31] + 8, 0, 8);
        return 0;
    }
    if ((insn & 0xFFE0FC00U) == 0x5E60D800U || (insn & 0xFFE0FC00U) == 0x7E60D800U) {
        /* scvtf/ucvtf dN, dN: convert the integer held in the FP register */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint64_t uv; memcpy(&uv, c->v[rn], 8);
        double dv = ((insn & 0xFFE0FC00U) == 0x7E60D800U) ? (double)(unsigned long)uv : (double)(int64_t)uv;
        memcpy(c->v[rd], &dv, 8); memset(c->v[rd] + 8, 0, 8);
        return 0;
    }
    if ((insn & 0x3F200C00U) == 0x1E200800U) { /* scalar FP: fmul/fdiv/fadd/fsub */
        int type = (insn >> 22) & 3;
        int op = (insn >> 10) & 0x3f;
        int rm = (insn >> 16) & 31, rn = (insn >> 5) & 31, rd = insn & 31;
        double a, b, r;
        if (type == 0) { float fa, fb, fr; memcpy(&fa, c->v[rn], 4); memcpy(&fb, c->v[rm], 4);
            switch (op) {
            case 2: fr = fa * fb; break;
            case 6: fr = fa / fb; break;
            case 10: fr = fa + fb; break;
            case 14: fr = fa - fb; break;
            default: return 127;
            }
            memcpy(c->v[rd], &fr, 4); memset(c->v[rd] + 4, 0, 12);
        } else {
            memcpy(&a, c->v[rn], 8); memcpy(&b, c->v[rm], 8);
            switch (op) {
            case 2: r = a * b; break;
            case 6: r = a / b; break;
            case 10: r = a + b; break;
            case 14: r = a - b; break;
            default: return 127;
            }
            memcpy(c->v[rd], &r, 8); memset(c->v[rd] + 8, 0, 8);
        }
        return 0;
    }
    if ((insn & 0xFFFFFC00U) == 0x1E220000U || (insn & 0xFFFFFC00U) == 0x1E230000U ||
        (insn & 0xFFFFFC00U) == 0x9E620000U || (insn & 0xFFFFFC00U) == 0x9E630000U ||
        (insn & 0xFFFFFC00U) == 0x9E220000U || (insn & 0xFFFFFC00U) == 0x9E230000U) {
        /* scvtf/ucvtf from general register: <s|d>N, <w|x>N */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        int cls = insn & 0xFFFFFC00U;
        int sf = (cls == 0x9E620000U || cls == 0x9E630000U || cls == 0x9E220000U || cls == 0x9E230000U);
        int sgn = (cls == 0x1E220000U || cls == 0x9E620000U || cls == 0x9E220000U);
        double dv;
        if (sf) dv = sgn ? (double)(int64_t)c->x[rn] : (double)(uint64_t)c->x[rn];
        else dv = sgn ? (double)(int32_t)(uint32_t)c->x[rn] : (double)(uint32_t)c->x[rn];
        if ((insn >> 22) & 1) { float fv = (float)dv; memcpy(c->v[rd], &fv, 4); memset(c->v[rd] + 4, 0, 12); }
        else { memcpy(c->v[rd], &dv, 8); memset(c->v[rd] + 8, 0, 8); }
        return 0;
    }
    if ((insn & 0xFFA0FC00U) == 0x1E202000U) { /* fcmp/fcmpe <Vn>, <Vm|#0.0> */
        int type = (insn >> 22) & 3;
        int rn = (insn >> 5) & 31, rm = (insn >> 16) & 31;
        double a;
        if (type == 0) { float f; memcpy(&f, c->v[rn], 4); a = (double)f; }
        else { memcpy(&a, c->v[rn], 8); }
        double b = 0.0;
        if (rm != 0) {
            if (type == 0) { float f; memcpy(&f, c->v[rm], 4); b = (double)f; }
            else { memcpy(&b, c->v[rm], 8); }
        }
        if (a != a || b != b) c->nzcv = 0x3u << 28;       /* unordered */
        else if (a == b) c->nzcv = 0x6u << 28;           /* equal */
        else if (a < b) c->nzcv = 0x8u << 28;            /* less than */
        else c->nzcv = 0x2u << 28;                       /* greater than */
        if ((insn >> 4) & 1) { /* fcmpe: signal on quiet NaN, ignore exceptions */ }
        return 0;
    }
    if ((insn & 0x7F20FC00U) == 0x1E200000U) {
        /* scalar FP -> integer: fcvtzs/zu, fcvtns/nu, fcvtas/au, fcvtps/pu, fcvtms/mu */
        int sf = (insn >> 31) & 1;
        int type = (insn >> 22) & 3;      /* 0 single, 1 double */
        int rmode = (insn >> 19) & 3;
        int op3 = (insn >> 16) & 7;       /* bit16 unsigned flag, bit18 "away" */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        if (op3 == 0 || op3 == 1 || op3 == 4 || op3 == 5) {
            double v;
            if (type == 0) { float f; memcpy(&f, c->v[rn], 4); v = (double)f; }
            else { memcpy(&v, c->v[rn], 8); }
            if (op3 & 4) v = (v >= 0) ? floor(v + 0.5) : ceil(v - 0.5);
            else if (rmode == 0) v = nearbyint(v);
            else if (rmode == 1) v = ceil(v);
            else if (rmode == 2) v = floor(v);
            else v = trunc(v);
            uint64_t r;
            if (isnan(v)) r = 0;
            else if (sf) {
                if (op3 & 1) r = (v <= 0.0) ? 0 : (v >= 18446744073709551616.0 ? UINT64_MAX : (uint64_t)v);
                else if (v >= 9223372036854775807.0) r = (uint64_t)INT64_MAX;
                else if (v <= -9223372036854775808.0) r = (uint64_t)INT64_MIN;
                else r = (uint64_t)(int64_t)v;
            } else {
                if (op3 & 1) r = (v <= 0.0) ? 0 : (v >= 4294967296.0 ? 0xFFFFFFFFu : (uint32_t)v);
                else if (v >= 2147483647.0) r = 0x7FFFFFFFu;
                else if (v <= -2147483648.0) r = 0x80000000u;
                else r = (uint32_t)(int32_t)v;
            }
            c->x[rd] = r;
            return 0;
        }
    }
    if ((insn & 0x5F207C00U) == 0x1E204000U) {
        /* scalar FP one-source: fabs/fneg/fsqrt/frint*  (bits18-16 + opcode2) */
        int type = (insn >> 22) & 3;
        int opx = (int)(((insn >> 16) & 7) << 8) | (int)((insn >> 10) & 0x3F);
        int rn = (insn >> 5) & 31, rd = insn & 31;
        double a;
        if (type == 0) { float f; memcpy(&f, c->v[rn], 4); a = (double)f; }
        else { memcpy(&a, c->v[rn], 8); }
        double r = a;
        switch (opx) {
        case 0x010: {                                                   /* fmov <d|s>N, <d|s>M (register) */
            int rm = (insn >> 16) & 31;
            if (type == 0) { float f; memcpy(&f, c->v[rm], 4); r = (double)f; }
            else { memcpy(&r, c->v[rm], 8); }
            break;
        }
        case 0x030: r = a < 0 ? -a : a; break;                          /* fabs */
        case 0x110: r = -a; break;                                      /* fneg */
        case 0x130: r = a < 0 ? -sqrt(-a) : sqrt(a); break;             /* fsqrt */
        case 0x410: r = nearbyint(a); break;                            /* frintn */
        case 0x430: r = ceil(a); break;                                 /* frintp */
        case 0x510: r = floor(a); break;                                /* frintm */
        case 0x530: r = trunc(a); break;                                /* frintz */
        case 0x610: r = (a >= 0) ? floor(a + 0.5) : ceil(a - 0.5); break; /* frinta */
        case 0x710: r = nearbyint(a); break;                            /* frintx */
        case 0x730: r = nearbyint(a); break;                            /* frinti */
        default: return 127;
        }
        if (type == 0) { float f = (float)r; memcpy(c->v[rd], &f, 4); memset(c->v[rd] + 4, 0, 12); }
        else { memcpy(c->v[rd], &r, 8); memset(c->v[rd] + 8, 0, 8); }
        return 0;
    }
    if ((insn & 0xFFFFFC00U) == 0x1E260000U) { /* fmov wN,sN */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint32_t v; memcpy(&v, c->v[rn], 4); c->x[rd] = v; return 0;
    }
    if ((insn & 0xFFFFFC00U) == 0x1E270000U) { /* fmov sN,wN */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint32_t v = (uint32_t)c->x[rn];
        memcpy(c->v[rd], &v, 4); memset(c->v[rd] + 4, 0, 12); return 0;
    }
    if ((insn & 0xFFFFFC00U) == 0x9EAE0000U) { /* fmov xN,vM.d[1] */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        memcpy(&c->x[rd], c->v[rn] + 8, 8); return 0;
    }
    if ((insn & 0xFFFFFC00U) == 0x9EAF0000U) { /* fmov vM.d[1],xN */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        memcpy(c->v[rd] + 8, &c->x[rn], 8); return 0;
    }
    if ((insn & 0xFFE0FC00U) == 0x9E600000U) { /* fmov xN,dN / fmov dN,xN */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        if ((insn >> 16) & 1) {
            memcpy(c->v[rd], &c->x[rn], 8);
            memset(c->v[rd] + 8, 0, 8);
        } else {
            memcpy(&c->x[rd], c->v[rn], 8);
        }
        return 0;
    }
    if ((insn & 0xFF20FC00U) == 0x5E000400U) { /* mov dN,Vm.d[idx] (DUP element, 64-bit) */
        int imm5 = (insn >> 16) & 0x1f, rn = (insn >> 5) & 31, rd = insn & 31;
        int idx = imm5 >> 3;
        memcpy(c->v[rd], c->v[rn] + idx * 8, 8);
        memset(c->v[rd] + 8, 0, 8);
        return 0;
    }
    if ((insn & 0x3F000000U) == 0x08000000U && ((insn >> 15) & 1) && ((insn >> 10) & 3) == 3) {
        /* LDAPR/LDAXR/LDAR/STLXR/STLR: one guest thread, so the exclusive
           monitor is trivially granted and ordering is a no-op. */
        int size = (insn >> 30) & 3, rt = insn & 31, rn = (insn >> 5) & 31;
        int rs = (insn >> 16) & 31;
        uint64_t addr = (rn == 31) ? c->sp : c->x[rn];
        int nb = 1 << size;
        uint8_t *p = a64_guest_ptr(c, addr, (uint64_t)nb);
        if (!p) { fprintf(stderr, "a64mini: atomic load outside %016" PRIx64 "\n", addr); return 127; }
        if ((insn >> 22) & 1) {                       /* load (acquire or plain) */
            uint64_t v = 0; memcpy(&v, p, (size_t)nb);
            c->x[rt] = v;
        } else {                                      /* store (release, maybe status) */
            uint64_t v = c->x[rt];
            memcpy(p, &v, (size_t)nb);
            if (rs != 31) c->x[rs] = 0;               /* exclusive store always succeeds */
        }
        return 0;
    }
    if ((insn & 0x3F000000U) == 0x3D000000U) { /* ldr/str SIMD&FP unsigned offset */
        int size = (insn >> 30) & 3, opc = (insn >> 23) & 1, L = (insn >> 22) & 1;
        int imm12 = (insn >> 10) & 0xfff;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        int nbytes, scale;
        if (size == 0 && opc == 0) { nbytes = 1; scale = 1; }
        else if (size == 1) { nbytes = 2; scale = 2; }
        else if (size == 2) { nbytes = 4; scale = 4; }
        else if (size == 3) { nbytes = 8; scale = 8; }
        else { nbytes = 16; scale = 16; }
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + (uint64_t)imm12 * scale;
        uint8_t *p = a64_guest_ptr(c, addr, nbytes);
        if (!p) die("simd mem outside");
        if (L) memcpy(c->v[rt], p, nbytes);
        else memcpy(p, c->v[rt], nbytes);
        if (getenv("A64_LDQ"))
            fprintf(stderr, "[Q%d pc=%" PRIx64 " %s rt=%d n=%d d0=%016" PRIx64 " d1=%016" PRIx64 "]",
                    L, c->pc, L ? "ld" : "st", rt, nbytes,
                    (unsigned long long)*(uint64_t *)c->v[rt], (unsigned long long)*(uint64_t *)(c->v[rt] + 8));
        return 0;
    }
    if ((insn & 0x3F000400U) == 0x3C000400U) { /* ldr/str SIMD&FP post/pre-index */
        int size = (insn >> 30) & 3, opc = (insn >> 23) & 1, L = (insn >> 22) & 1;
        int64_t imm9 = sx((insn >> 12) & 0x1ff, 9);
        int pre = (insn >> 11) & 1;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        int nbytes;
        if (size == 0 && opc == 0) nbytes = 1;
        else if (size == 1) nbytes = 2;
        else if (size == 2) nbytes = 4;
        else if (size == 3) nbytes = 8;
        else nbytes = 16;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = pre ? (base + imm9) : base;
        uint8_t *p = a64_guest_ptr(c, addr, nbytes);
        if (!p) die("simd mem outside");
        if (L) memcpy(c->v[rt], p, nbytes);
        else {
            if (getenv("A64_DEBUG") && c->heap && addr >= c->heap_base && addr < c->heap_base + 0x7000 && nbytes == 16) {
                fprintf(stderr, "[SIMDSTRQ va=+%04" PRIx64 " v=%016" PRIx64 " pc=%" PRIx64 "]\n", addr - c->heap_base, *(uint64_t*)c->v[rt], c->pc);
            }
            memcpy(p, c->v[rt], nbytes);
        }
        uint64_t wb = base + imm9;
        if (rn == 31) c->sp = wb; else c->x[rn] = wb;
        return 0;
    }
    if ((insn & 0x3F200C00U) == 0x3C200800U) { /* ldr/str SIMD&FP register offset */
        int size = (insn >> 30) & 3, opc = (insn >> 23) & 1, L = (insn >> 22) & 1;
        int rn = (insn >> 5) & 31, rt = insn & 31, rm = (insn >> 16) & 31;
        int option = (insn >> 13) & 7;
        int scale = (insn >> 12) & 1;
        int nbytes;
        if (size == 0 && opc == 0) nbytes = 1;
        else if (size == 1) nbytes = 2;
        else if (size == 2) nbytes = 4;
        else if (size == 3) nbytes = 8;
        else nbytes = 16;
        uint64_t idx = c->x[rm];
        if (option == 2) idx = (uint32_t)idx;
        else if (option == 6) idx = (uint64_t)(int64_t)(int32_t)idx;
        if (scale) idx <<= size;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + idx;
        uint8_t *p = a64_guest_ptr(c, addr, nbytes);
        if (!p) die("simd reg-off mem outside");
        if (L) memcpy(c->v[rt], p, nbytes);
        else memcpy(p, c->v[rt], nbytes);
        return 0;
    }
    if ((insn & 0x9F20FC00U) == 0x0E208400U) { /* add/sub (vector, all sizes incl .2d) */
        int q = (insn >> 30) & 1;
        int sub = (insn >> 29) & 1;
        int esize = 8 << ((insn >> 22) & 3);
        int ebytes = esize / 8;
        int lanes = (q ? 16 : 8) / ebytes;
        int rm = (insn >> 16) & 31, rn = (insn >> 5) & 31, rd = insn & 31;
        uint64_t mask = (esize == 64) ? ~0ULL : ((1ULL << esize) - 1);
        uint8_t out[16];
        memset(out, 0, 16);
        for (int i = 0; i < lanes; i++) {
            uint64_t a = 0, b = 0, r;
            memcpy(&a, c->v[rn] + i * ebytes, ebytes);
            memcpy(&b, c->v[rm] + i * ebytes, ebytes);
            r = sub ? (a - b) : (a + b);
            r &= mask;
            memcpy(out + i * ebytes, &r, ebytes);
        }
        memcpy(c->v[rd], out, 16);
        return 0;
    }
    if (((insn & 0xBF20FC00U) == 0x0E20A400U) || /* smaxp */
        ((insn & 0xBF20FC00U) == 0x0E20AC00U) || /* sminp */
        ((insn & 0xBF20FC00U) == 0x2E20A400U) || /* umaxp */
        ((insn & 0xBF20FC00U) == 0x2E20AC00U) || /* uminp */
        ((insn & 0xBF20FC00U) == 0x0E20BC00U)) { /* addp */
        int q = (insn >> 30) & 1;
        int u = (insn >> 29) & 1;
        int esize = 8 << ((insn >> 22) & 3);
        int op = (insn >> 11) & 3; /* 0=max 1=min 2=add 3=addp */
        int rm = (insn >> 16) & 31, rn = (insn >> 5) & 31, rd = insn & 31;
        int nbytes = q ? 16 : 8, ebytes = esize / 8, nlanes = nbytes / ebytes, half = nlanes / 2;
        uint8_t vtmp[16];
        memset(vtmp, 0, 16);
        for (int src = 0; src < (q ? 2 : 1); src++) {
            uint8_t *base = src ? c->v[rm] : c->v[rn];
            for (int i = 0; i < half; i++) {
                uint64_t a = 0, b = 0, m = 0;
                memcpy(&a, base + (2 * i) * ebytes, ebytes);
                memcpy(&b, base + (2 * i + 1) * ebytes, ebytes);
                if (op == 2 || op == 3) {
                    m = a + b;
                } else if (op == 0) {
                    if (u) { m = (a > b) ? a : b; }
                    else {
                        int64_t sa, sb;
                        if (ebytes == 1) { sa = (int8_t)a; sb = (int8_t)b; }
                        else if (ebytes == 2) { sa = (int16_t)a; sb = (int16_t)b; }
                        else if (ebytes == 4) { sa = (int32_t)a; sb = (int32_t)b; }
                        else { sa = (int64_t)a; sb = (int64_t)b; }
                        m = (uint64_t)((sa > sb) ? sa : sb);
                    }
                } else {
                    if (u) { m = (a < b) ? a : b; }
                    else {
                        int64_t sa, sb;
                        if (ebytes == 1) { sa = (int8_t)a; sb = (int8_t)b; }
                        else if (ebytes == 2) { sa = (int16_t)a; sb = (int16_t)b; }
                        else if (ebytes == 4) { sa = (int32_t)a; sb = (int32_t)b; }
                        else { sa = (int64_t)a; sb = (int64_t)b; }
                        m = (uint64_t)((sa < sb) ? sa : sb);
                    }
                }
                for (int j = 0; j < ebytes; j++) vtmp[(src * half + i) * ebytes + j] = (uint8_t)(m >> (j * 8));
            }
        }
        if (!q) memset(vtmp + 8, 0, 8);
        memcpy(c->v[rd], vtmp, 16);
        if (getenv("A64_ADDP"))
            fprintf(stderr, "[ADDP pc=%" PRIx64 " insn=%08x q=%d esz=%d op=%d rn=%d rm=%d rd=%d res0=%016" PRIx64 " res1=%016" PRIx64 "]",
                    c->pc, insn, q, esize, op, rn, rm, rd,
                    (unsigned long long)*(uint64_t *)c->v[rd], (unsigned long long)*(uint64_t *)(c->v[rd] + 8));
        return 0;
    }
    if (insn == 0xd4000001) { return do_syscall(c); } /* svc #0 */
    if (insn == 0xd503201f) return 0;                  /* nop */
    if ((insn & 0xfffff01fU) == 0xd503301fU) return 0; /* dmb/dsb/isb (barrier = nop) */
    if (insn == 0xd65f03c0) { c->pc = c->x[30]; return 0; } /* ret */
    if ((insn & 0xfffffc1fU) == 0xd65f0000U) { c->pc = c->x[(insn >> 5) & 31]; return 0; }
    if ((insn & 0xfffffc1fU) == 0xd61f0000U) { c->pc = c->x[(insn >> 5) & 31]; return 0; }
    if ((insn & 0xfffffc1fU) == 0xd63f0000U) { c->x[30] = c->pc; c->pc = c->x[(insn >> 5) & 31]; return 0; }

    if ((insn & 0x1FA0FC00U) == 0x1A000000U) { /* adc/sbc/adcs/sbcs (register) */
        int sf = (insn >> 31) & 1, sub = (insn >> 30) & 1, setf = (insn >> 29) & 1;
        int rm = (insn >> 16) & 31, rn = (insn >> 5) & 31, rd = insn & 31;
        int width = sf ? 64 : 32;
        uint64_t carry = (c->nzcv >> 29) & 1;
        uint64_t a = c->x[rn], b = c->x[rm], r;
        if (!sf) { a &= 0xFFFFFFFFULL; b &= 0xFFFFFFFFULL; }
        uint64_t bin = carry ? 0 : 1;
        if (sub) {
            r = (a - b - bin) & (sf ? ~0ULL : 0xFFFFFFFFULL);
        } else {
            r = (a + b + carry) & (sf ? ~0ULL : 0xFFFFFFFFULL);
        }
        c->x[rd] = r;
        if (setf) {
            int cflag, vflag;
            if (sf) {
                cflag = sub ? ((a >= b + bin) ? 1 : 0) : ((a + b + carry) < a ? 1 : 0);
                vflag = sub ? (int)(((a ^ b) & (a ^ r)) >> 63) & 1
                            : (int)(((a ^ r) & (b ^ r)) >> 63) & 1;
            } else {
                cflag = sub ? ((uint64_t)(a - b - bin) > 0xFFFFFFFFULL ? 0 : 1)
                            : (((a + b + carry) > 0xFFFFFFFFULL) ? 1 : 0);
                vflag = sub ? (int)(((a ^ b) & (a ^ r)) >> 31) & 1
                            : (int)(((a ^ r) & (b ^ r)) >> 31) & 1;
            }
            c->nzcv = (uint32_t)(((r >> (width - 1)) & 1) << 31)
                    | (uint32_t)((r == 0) << 30)
                    | (uint32_t)((cflag & 1) << 29)
                    | (uint32_t)((vflag & 1) << 28);
        }
        return 0;
    }
    if ((insn & 0xFFE00000U) == 0x93C00000U || (insn & 0xFFE00000U) == 0x13800000U) { /* extr / ror (imm) */
        int sf = (insn >> 31) & 1;
        int lsb = (int)((insn >> 10) & (sf ? 63 : 31));
        uint64_t rm = c->x[(insn >> 16) & 31], rn = c->x[(insn >> 5) & 31], r;
        if (lsb == 0) r = rn;
        else if (sf) r = (rm >> lsb) | (rn << (64 - lsb));
        else r = (uint32_t)(((uint32_t)rm >> lsb) | ((uint32_t)rn << (32 - lsb)));
        if (!sf) r = (uint32_t)r;
        c->x[insn & 31] = r;
        return 0;
    }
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
        int extended = (insn >> 21) & 1;
        uint64_t a = (rn == 31) ? (extended ? c->sp : 0) : c->x[rn];
        uint64_t b = (rm == 31) ? 0 : c->x[rm];
        if (!sf) { a &= 0xffffffffULL; b &= 0xffffffffULL; }
        if (extended) { /* extended register */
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
    if ((insn & 0x7fe00000U) == 0x1b000000U) { /* madd/msub/mul (bit 23:21==000; excludes umulh/smulh) */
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
    if ((insn & 0xffe0fc00U) == 0x9bc07c00U) { /* umulh */
        int rn = (insn >> 5) & 31, rm = (insn >> 16) & 31, rd = insn & 31;
        unsigned __int128 a = c->x[rn], b = c->x[rm];
        c->x[rd] = (uint64_t)((a * b) >> 64);
        return 0;
    }
    if ((insn & 0xffe0fc00U) == 0x9b407c00U) { /* smulh */
        int rn = (insn >> 5) & 31, rm = (insn >> 16) & 31, rd = insn & 31;
        __int128 a = (int64_t)c->x[rn], b = (int64_t)c->x[rm];
        c->x[rd] = (uint64_t)((a * b) >> 64);
        return 0;
    }
    if ((insn & 0xff600000U) == 0x9b200000U || (insn & 0xff600000U) == 0x9ba00000U) { /* smaddl/smsubl/smull/smnegl + unsigned */
        int uns = (insn >> 23) & 1;
        int s = (insn >> 15) & 1;
        int rm = (insn >> 16) & 31, ra = (insn >> 10) & 31, rn = (insn >> 5) & 31, rd = insn & 31;
        int64_t a = uns ? (int64_t)(uint32_t)c->x[rn] : (int64_t)(int32_t)c->x[rn];
        int64_t b = uns ? (int64_t)(uint32_t)c->x[rm] : (int64_t)(int32_t)c->x[rm];
        int64_t acc = (ra == 31) ? 0 : (int64_t)c->x[ra];
        c->x[rd] = (uint64_t)(s ? (acc - a * b) : (acc + a * b));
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
            /* 提取源低 (imms+1) 位，左移 (bits-immr)：LSL/UBFIZ/SBFIZ/BFI */
            int width = imms + 1;
            uint64_t smask = (width == 64) ? ~0ULL : ((1ULL << width) - 1);
            uint64_t field = a & smask;
            if (opc == 0 && width < 64) {
                /* SBFIZ: sign-extend the width-bit field */
                field = (uint64_t)((int64_t)(field << (64 - width)) >> (64 - width));
            }
            field <<= (bits - immr);
            if (getenv("A64_DEBUG") && opc == 0) fprintf(stderr, "[SBFIZ a=%" PRIx64 " field=%" PRIx64 " pc=%" PRIx64 "]\n", a, field, c->pc);
            if (opc == 1) { /* BFI：保留目标其他位 */
                uint64_t dmask = smask << (bits - immr);
                r = (c->x[rd] & ~dmask) | field;
            } else {
                r = field;
            }
        } else if (immr <= imms && imms < bits) {
            int width = imms - immr + 1;
            uint64_t mask = (width == 64) ? ~0ULL : ((1ULL << width) - 1);
            if (opc == 1) { /* BFXIL：替换低位，保留高位 */
                uint64_t field = (a >> immr) & mask;
                r = (c->x[rd] & ~mask) | field;
            } else {
                r = (a >> immr) & mask;
                if (opc == 0 && width < 64 && (r & (1ULL << (width - 1))))
                    r |= ~mask;
            }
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
    if ((insn & 0xfffffc00U) == 0xdac00c00U) { /* rev (64-bit byte reverse) */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        c->x[rd] = __builtin_bswap64(c->x[rn]);
        return 0;
    }
    if ((insn & 0xfffffc00U) == 0xdac00800U) { /* rev32 (reverse bytes in each 32-bit half) */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint64_t a = c->x[rn];
        c->x[rd] = ((uint64_t)__builtin_bswap32((uint32_t)a) << 32) | __builtin_bswap32((uint32_t)(a >> 32));
        return 0;
    }
    if ((insn & 0xfffffc00U) == 0xdac00400U) { /* rev16 (reverse bytes in each 16-bit half) */
        int rn = (insn >> 5) & 31, rd = insn & 31;
        uint64_t a = c->x[rn], r = 0;
        for (int i = 0; i < 4; i++) {
            uint16_t h = (uint16_t)(a >> (i * 16));
            h = (uint16_t)((h >> 8) | (h << 8));
            r |= (uint64_t)h << (i * 16);
        }
        c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x7fe0fc00U) == 0x1ac00800U) { /* udiv */
        int sf = (insn >> 31) & 1;
        int rn = (insn >> 5) & 31, rd = insn & 31, rm = (insn >> 16) & 31;
        uint64_t a = c->x[rn], b = c->x[rm];
        uint64_t r;
        if (!sf) { a &= 0xffffffffULL; b &= 0xffffffffULL; r = b ? a / b : 0; r &= 0xffffffffULL; }
        else r = b ? a / b : 0;
        c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x7fe0fc00U) == 0x1ac00c00U) { /* sdiv */
        int sf = (insn >> 31) & 1;
        int rn = (insn >> 5) & 31, rd = insn & 31, rm = (insn >> 16) & 31;
        uint64_t r;
        if (!sf) {
            int32_t a = (int32_t)c->x[rn], b = (int32_t)c->x[rm];
            r = b ? (uint64_t)(uint32_t)(a / b) : 0;
        } else {
            int64_t a = (int64_t)c->x[rn], b = (int64_t)c->x[rm];
            r = b ? (uint64_t)(a / b) : 0;
        }
        c->x[rd] = r;
        return 0;
    }
    if ((insn & 0x7fe00000U) == 0x1ac00000U && (insn & 0x2000U)) { /* lslv/lsrv/asrv/rorv */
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
        uint64_t r = (opc == 0 || opc == 3) ? (a & b) : (opc == 1) ? (a | b) : (a ^ b);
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
        uint64_t a = (rn == 31) ? 0 : c->x[rn];
        uint64_t r = (opc == 0 || opc == 3) ? (a & mask) : (opc == 1) ? (a | mask) : (a ^ mask);
        if (!sf) r &= 0xffffffffULL;
        if (opc == 3) {
            int n = (r >> (sf ? 63 : 31)) & 1;
            c->nzcv = (uint32_t)((n << 31) | ((r == 0) << 30));
        }
        if (rd != 31) c->x[rd] = r;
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
    if ((insn & 0x3f200000U) == 0x38200000U) { /* ldr/str register offset */
        int size = (insn >> 30) & 3;
        int opc = (insn >> 22) & 3;
        int load = (opc != 0);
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
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", addr, c->pc); die("load outside"); } v = *p; }
            else if (size == 1) { uint16_t x; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", addr, c->pc); die("load outside"); } memcpy(&x, p, 2); v = x; }
            else if (size == 2) { uint32_t x; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", addr, c->pc); die("load outside"); } memcpy(&x, p, 4); v = x; }
            else v = a64_fetch64(c, addr);
            if (rt != 31) {
                if (opc == 2) {
                    if (size == 0) c->x[rt] = (uint64_t)(int64_t)(int8_t)v;
                    else if (size == 1) c->x[rt] = (uint64_t)(int64_t)(int16_t)v;
                    else c->x[rt] = (uint64_t)(int64_t)(int32_t)v;
                } else if (opc == 3 && size != 3) {
                    if (size == 0) c->x[rt] = (uint32_t)(int32_t)(int8_t)v;
                    else if (size == 1) c->x[rt] = (uint32_t)(int32_t)(int16_t)v;
                    else c->x[rt] = (uint32_t)v;
                } else {
                    c->x[rt] = (size == 3) ? v : (uint32_t)v;
                }
            }
        } else {
            v = (rt == 31) ? 0 : c->x[rt];
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) die("store outside"); a64_watch_small(c, addr, v, 1); *p = (uint8_t)v; }
            else if (size == 1) { uint16_t x = (uint16_t)v; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) die("store outside"); a64_watch_small(c, addr, v, 2); memcpy(p, &x, 2); }
            else if (size == 2) { uint32_t x = (uint32_t)v; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) die("store outside"); a64_watch_small(c, addr, v, 4); memcpy(p, &x, 4); }
            else a64_store64(c, addr, v);
        }
        return 0;
    }
    if ((insn & 0x3f200000U) == 0x38000000U) { /* ldr/str indexed or unscaled */
        int size = (insn >> 30) & 3;
        int opc = (insn >> 22) & 3;
        int load = (opc != 0);
        int mode = (insn >> 10) & 3;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        int64_t imm = sx((insn >> 12) & 0x1ff, 9);
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t addr = base + ((mode != 1) ? (uint64_t)imm : 0);
        uint64_t v = 0;
        if (load) {
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", addr, c->pc); die("load outside"); } v = *p; }
            else if (size == 1) { uint16_t x; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", addr, c->pc); die("load outside"); } memcpy(&x, p, 2); v = x; }
            else if (size == 2) { uint32_t x; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", addr, c->pc); die("load outside"); } memcpy(&x, p, 4); v = x; }
            else v = a64_fetch64(c, addr);
            if (rt != 31) {
                if (opc == 2) {
                    if (size == 0) c->x[rt] = (uint64_t)(int64_t)(int8_t)v;
                    else if (size == 1) c->x[rt] = (uint64_t)(int64_t)(int16_t)v;
                    else c->x[rt] = (uint64_t)(int64_t)(int32_t)v;
                } else if (opc == 3 && size != 3) {
                    if (size == 0) c->x[rt] = (uint32_t)(int32_t)(int8_t)v;
                    else if (size == 1) c->x[rt] = (uint32_t)(int32_t)(int16_t)v;
                    else c->x[rt] = (uint32_t)v;
                } else {
                    c->x[rt] = (size == 3) ? v : (uint32_t)v;
                }
            }
        } else {
            v = (rt == 31) ? 0 : c->x[rt];
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) die("store outside"); a64_watch_small(c, addr, v, 1); *p = (uint8_t)v; }
            else if (size == 1) { uint16_t x = (uint16_t)v; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) die("store outside"); a64_watch_small(c, addr, v, 2); memcpy(p, &x, 2); }
            else if (size == 2) { uint32_t x = (uint32_t)v; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) die("store outside"); a64_watch_small(c, addr, v, 4); memcpy(p, &x, 4); }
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
        (insn & 0xffc00000U) == 0x39400000U || (insn & 0xffc00000U) == 0x39000000U ||
        (insn & 0xffc00000U) == 0x39800000U || (insn & 0xffc00000U) == 0x39c00000U ||
        (insn & 0xffc00000U) == 0x79400000U || (insn & 0xffc00000U) == 0x79000000U ||
        (insn & 0xffc00000U) == 0x79800000U || (insn & 0xffc00000U) == 0x79c00000U) { /* ldr/str imm */
        int size = (insn >> 30) & 3;
        int opc = (insn >> 22) & 3;
        int load = (opc != 0);
        int rn = (insn >> 5) & 31, rt = insn & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t off = (uint64_t)((insn >> 10) & 0xfff) * (1ULL << size);
        uint64_t addr = base + off;
        uint64_t v = 0;
        if (load) {
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", addr, c->pc); die("load outside"); } v = *p; }
            else if (size == 1) { uint32_t x; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", addr, c->pc); die("load outside"); } memcpy(&x, p, 2); v = x; }
            else if (size == 2) { uint32_t x; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", addr, c->pc); die("load outside"); } memcpy(&x, p, 4); v = x; }
            else { v = a64_fetch64(c, addr); }
            if (rt != 31) {
                if (opc == 2) {
                    if (size == 0) c->x[rt] = (uint64_t)(int64_t)(int8_t)v;
                    else if (size == 1) c->x[rt] = (uint64_t)(int64_t)(int16_t)v;
                    else c->x[rt] = (uint64_t)(int64_t)(int32_t)v;
                } else if (opc == 3) {
                    if (size == 0) c->x[rt] = (uint32_t)(int32_t)(int8_t)v;
                    else c->x[rt] = (uint32_t)(int32_t)(int16_t)v;
                } else {
                    c->x[rt] = (size == 3) ? v : (uint32_t)v;
                }
            }
        } else {
            v = (rt == 31) ? 0 : c->x[rt];
            if (size == 0) { uint8_t *p = a64_guest_ptr(c, addr, 1); if (!p) die("store outside"); a64_watch_small(c, addr, v, 1); *p = (uint8_t)v; }
            else if (size == 1) { uint16_t x = (uint16_t)v; uint8_t *p = a64_guest_ptr(c, addr, 2); if (!p) die("store outside"); a64_watch_small(c, addr, v, 2); memcpy(p, &x, 2); }
            else if (size == 2) { uint32_t x = (uint32_t)v; uint8_t *p = a64_guest_ptr(c, addr, 4); if (!p) die("store outside"); a64_watch_small(c, addr, v, 4); memcpy(p, &x, 4); }
            else a64_store64(c, addr, v);
        }
        return 0;
    }
    if ((insn & 0xfffffc00U) == 0xc89ffc00U || (insn & 0xfffffc00U) == 0x889ffc00U) { /* stlr (release store = str) */
        int sf = (insn >> 31) & 1;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t v = (rt == 31) ? 0 : c->x[rt];
        if (!sf) v &= 0xffffffffULL;
        if (sf) a64_store64(c, base, v);
        else { uint32_t x = (uint32_t)v; uint8_t *p = a64_guest_ptr(c, base, 4); if (!p) die("store outside"); memcpy(p, &x, 4); }
        return 0;
    }
    if ((insn & 0xfffffc00U) == 0xc8dffc00U || (insn & 0xfffffc00U) == 0x88dffc00U) { /* ldar (acquire load = ldr) */
        int sf = (insn >> 31) & 1;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t v = sf ? a64_fetch64(c, base) : 0;
        if (!sf) { uint32_t x; uint8_t *p = a64_guest_ptr(c, base, 4); if (!p) { fprintf(stderr, "a64mini: load outside va=%" PRIx64 " pc=%" PRIx64 "\n", base, c->pc); die("load outside"); } memcpy(&x, p, 4); v = x; }
        if (rt != 31) c->x[rt] = v;
        return 0;
    }
    if ((insn & 0xffe07c00U) == 0x88407c00U || (insn & 0xffe07c00U) == 0xc8407c00U) { /* ldxr/ldaxr (exclusive load = plain load) */
        int size = (insn >> 30) & 3;
        int rn = (insn >> 5) & 31, rt = insn & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t v;
        if (size == 2) { uint32_t x; uint8_t *p = a64_guest_ptr(c, base, 4); if (!p) die("ldxr outside"); memcpy(&x, p, 4); v = x; }
        else v = a64_fetch64(c, base);
        if (rt != 31) c->x[rt] = v;
        return 0;
    }
    if ((insn & 0xffe07c00U) == 0x88007c00U || (insn & 0xffe07c00U) == 0xc8007c00U) { /* stxr/stlxr (exclusive store = plain store, succeed) */
        int size = (insn >> 30) & 3;
        int rn = (insn >> 5) & 31, rt = insn & 31, rs = (insn >> 16) & 31;
        uint64_t base = (rn == 31) ? c->sp : c->x[rn];
        uint64_t v = (rt == 31) ? 0 : c->x[rt];
        if (size == 2) { uint32_t x = (uint32_t)v; uint8_t *p = a64_guest_ptr(c, base, 4); if (!p) { if (rs != 31) c->x[rs] = 1; return 0; } memcpy(p, &x, 4); }
        else { uint8_t *p = a64_guest_ptr(c, base, 8); if (!p) { if (rs != 31) c->x[rs] = 1; return 0; } memcpy(p, &v, 8); }
        if (rs != 31) c->x[rs] = 0;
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
            if (rt != 31) c->x[rt] = v1;
            if (rt2 != 31) c->x[rt2] = v2;
        } else {
            uint8_t *p = a64_guest_ptr(c, addr, 8);
            if (!p) die("pair outside");
            v1 = (rt == 31) ? 0 : (uint32_t)c->x[rt];
            v2 = (rt2 == 31) ? 0 : (uint32_t)c->x[rt2];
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
        uint64_t rt = (insn & 31) == 31 ? 0 : c->x[insn & 31];
        uint64_t rt2 = ((insn >> 10) & 31) == 31 ? 0 : c->x[(insn >> 10) & 31];
        if (getenv("A64_DEBUG") && !load) fprintf(stderr, "[stp %" PRIx64 " <- %" PRIx64 ",%" PRIx64 "]\n", addr, rt, rt2);
        if (load) {
            rt = a64_fetch64(c, addr);
            rt2 = a64_fetch64(c, addr + 8);
            if (getenv("A64_DEBUG")) fprintf(stderr, "[LDP fetch addr=%" PRIx64 " rt=%016" PRIx64 " rt2=%016" PRIx64 "]\n", addr, rt, rt2);
        } else {
            a64_store64(c, addr, rt);
            a64_store64(c, addr + 8, rt2);
        }
        if (load) { int rr = insn & 31, rr2 = (insn >> 10) & 31;
            if (rr != 31) c->x[rr] = rt;
            if (rr2 != 31) c->x[rr2] = rt2;
        }
        if (mode == 1 || mode == 3) {
            uint64_t nb = base + (uint64_t)imm;
            if (rn == 31) c->sp = nb; else c->x[rn] = nb;
        }
        g_watch2 = c->x[1];
        return 0;
    }

    if ((insn & 0xfffff01fU) == 0xd503201fU) return 0; /* hint: nop/paciasp/autiasp/... */

    if ((insn & 0xffe0001fU) == 0xd4200000U) { /* brk #imm: glibc trap -> dump heap */
        uint64_t *hp = (uint64_t *)c->heap;
        fprintf(stderr, "[BRK trap at %" PRIx64 " sp=%" PRIx64 " x30=%" PRIx64 " x0=%" PRIx64 " x1=%" PRIx64 "]\n", pc, c->sp, c->x[30], c->x[0], c->x[1]);
        for (int i = 0; i < 40; i++) {
            uint8_t *sp8 = a64_guest_ptr(c, c->sp + (uint64_t)i * 8, 8);
            fprintf(stderr, "  sp+%02x = %016" PRIx64 "\n", i * 8, sp8 ? *(uint64_t *)sp8 : 0);
        }
        {
            uint64_t fp = c->x[29];
            for (int k = 0; k < 10 && fp; k++) {
                uint8_t *rec = a64_guest_ptr(c, fp, 16);
                if (!rec) break;
                uint64_t prev = *(uint64_t *)rec, ra = *(uint64_t *)(rec + 8);
                fprintf(stderr, "  bt[%d] fp=%" PRIx64 " ret=%" PRIx64 "\n", k, fp, ra);
                if (prev <= fp) break;
                fp = prev;
            }
        }
        fprintf(stderr, "  --- last pcs:");
        for (int i = 0; i < 64; i++) fprintf(stderr, " %" PRIx64, g_ring[(g_ri - 64 + i) & 63]);
        fprintf(stderr, "\n");
        fprintf(stderr, "  image=%" PRIx64 "..%" PRIx64 " interp=%" PRIx64 "..%" PRIx64 "\n",
                c->image_base, c->image_base + c->image_size, c->interp_base, c->interp_base + c->interp_size);
        for (int i = 0; i < c->nmaps; i++)
            fprintf(stderr, "  map[%02d] %" PRIx64 "..%" PRIx64 "\n", i, c->maps[i].base, c->maps[i].base + c->maps[i].size);
        uint64_t p = 0;
        for (int i = 0; i < 80 && p + 16 <= c->heap_size; i++) {
            uint64_t sz = hp[(p + 8) / 8] & ~7ULL;
            int inuse = (int)(hp[(p + 8) / 8] & 1);
            fprintf(stderr, "  chunk%02d @+%05" PRIx64 " size=%" PRIx64 " inuse=%d\n", i, p, sz, inuse);
            if (sz == 0 || sz < 16) {
                fprintf(stderr, "  --- walk stopped at +%" PRIx64 " cur=%" PRIx64 "\n", p, c->heap_cur);
                for (int k = -2; k < 6; k++) {
                    int64_t off = (int64_t)p + (int64_t)k * 8;
                    if (off >= 0 && (uint64_t)off < c->heap_size)
                        fprintf(stderr, "   +%" PRIx64 " = %016" PRIx64 "\n", (uint64_t)off, hp[off / 8]);
                }
                uint64_t lim = a64_heap_limit(c) - c->heap_base;
                fprintf(stderr, "  --- tail (limit - 0x80), limit=+%" PRIx64 ":\n", lim);
                for (uint64_t q = lim >= 0x80 ? lim - 0x80 : 0; q < lim; q += 8)
                    fprintf(stderr, "   +%" PRIx64 " = %016" PRIx64 "\n", q, hp[q / 8]);
                break;
            }
            p += sz;
        }
    }

    fprintf(stderr, "a64mini: unimplemented instruction %08x at %" PRIx64 " (bmask=%d)%s\n", insn, pc,
            (int)((insn & 0xfc000000U) == 0x14000000U || (insn & 0xfc000000U) == 0x94000000U),
            (insn & 0xfc000000U) == 0x14000000U ? " [looks like B]" : "");
    return 127;
}

static void a64_alarm_handler(int sig) {
    (void)sig;
    const char *m = "[ALARM] spin detected, host backtrace follows\n";
    write(2, m, strlen(m));
#if defined(__GLIBC__)
    void *bt[24];
    int n = backtrace(bt, 24);
    backtrace_symbols_fd(bt, n, 2);
#endif
    _exit(9);
}

int main(int argc, char **argv) {
    if (getenv("A64_ALARM")) { alarm((unsigned)atoi(getenv("A64_ALARM"))); }
    if (argc < 2) { fprintf(stderr, "usage: %s <aarch64-elf> [args...]\n", argv[0]); return 2; }
    a64cpu *c = &g_c;
    memset(c, 0, sizeof(*c));
    g_cur = c;
    g_guest_ptr_hook = a64_ptr_hook;   /* mk syscalls resolve through the a64 map */
    signal(SIGSEGV, a64_host_segv);
    static char *genv[512]; int ge = 0;
    for (char **e = environ; e && *e && ge < 511; e++) {
        if (strncmp(*e, "A64_", 4) == 0) continue;   /* keep debug switches out of the guest env */
        if (strncmp(*e, "MOTOKO_DEBUG", 12) == 0) continue;
        genv[ge++] = *e;
    }
    genv[ge] = NULL;
    static char *gargv[256];
    int gac = argc - 1;
    if (gac > 255) gac = 255;
    gargv[0] = argv[1];
    for (int i = 1; i < gac; i++) gargv[i] = argv[i + 1];
    /* The host path is only used to open the ELF; the guest must see its own
       path (/bin/bash, /usr/bin/ls, ...) as argv[0]. */
    char a0[PATH_MAX];
    const char *gr0 = getenv("MOTOKO_GUEST_ROOT");
    if (gr0 && *gr0) {
        size_t rl = strlen(gr0);
        if (strncmp(argv[1], gr0, rl) == 0 && (argv[1][rl] == '/' || argv[1][rl] == 0)) {
            snprintf(a0, sizeof(a0), "%s", argv[1][rl] == 0 ? "/" : argv[1] + rl);
            gargv[0] = a0;
        }
    }
    if (load_elf(c, argv[1], gac, gargv, genv) != 0) return 2;
    int debug = getenv("A64_DEBUG") != NULL;
    if (debug) fprintf(stderr, "loaded sp=%" PRIx64 " entry=%" PRIx64 "\n", c->sp, c->pc);
    static uint64_t hot_pc[1024]; static unsigned hot_i;
    if (getenv("A64_WPC")) {
        char buf[64]; snprintf(buf, sizeof(buf), "%s", getenv("A64_WPC"));
        char *dash = strchr(buf, '-');
        if (dash) { *dash = 0; g_wpc_lo = strtoull(buf, NULL, 16); g_wpc_hi = strtoull(dash + 1, NULL, 16); }
    }
    while (!c->exited) {
        hot_pc[hot_i++ & 1023u] = c->pc;
        if (g_wpc_hi && c->pc >= g_wpc_lo && c->pc < g_wpc_hi && g_wpc_seen < 400) {
            uint32_t insn = 0; uint8_t *ip = a64_guest_ptr(c, c->pc, 4); if (ip) memcpy(&insn, ip, 4);
            fprintf(stderr, "[WPC pc=%" PRIx64 " insn=%08x x9=%" PRIx64 " x10=%" PRIx64 " x14=%" PRIx64 " x15=%" PRIx64 " x20=%" PRIx64 " x26=%" PRIx64 " x4=%" PRIx64 " lr=%" PRIx64 "]\n",
                    c->pc, insn, c->x[9], c->x[10], c->x[14], c->x[15], c->x[20], c->x[26], c->x[4], c->x[30]);
            g_wpc_seen++;
        }
        if (getenv("A64_HOT") && (hot_i & ((1u << 20) - 1u)) == 0) {
            uint64_t best = 0; unsigned cnt = 0;
            for (unsigned i = 0; i < 1024; i++) {
                unsigned n = 0;
                for (unsigned j = 0; j < 1024; j++)
                    if ((hot_pc[i] >> 12) == (hot_pc[j] >> 12)) n++;
                if (n > cnt) { cnt = n; best = hot_pc[i] >> 12; }
            }
            uint64_t top[5] = {0}; unsigned topn[5] = {0};
            for (unsigned i = 0; i < 1024; i++) {
                if ((hot_pc[i] >> 12) != best) continue;
                unsigned k;
                for (k = 0; k < 5; k++) if (top[k] == hot_pc[i]) { topn[k]++; break; }
                if (k == 5) for (k = 0; k < 5; k++) if (!topn[k]) { top[k] = hot_pc[i]; topn[k] = 1; break; }
            }
            fprintf(stderr, "[HOT total=%" PRIu64 " page=%" PRIx64 "000 hits=%u/1024]", (uint64_t)hot_i, best, cnt);
            for (unsigned k = 0; k < 5; k++) if (top[k]) {
                uint64_t va = top[k];
                uint8_t *pp = a64_guest_ptr(c, va, 4);
                uint32_t insn = 0; if (pp) memcpy(&insn, pp, 4);
                fprintf(stderr, " %" PRIx64 "(x%u,insn=%08x)", va, topn[k], insn);
            }
            fprintf(stderr, "\n");
            static int dumpat_done;
            if (getenv("A64_HOTAT") && !dumpat_done) {
                uint64_t va0 = strtoull(getenv("A64_HOTAT"), NULL, 16);
                dumpat_done = 1;
                fprintf(stderr, "[DUMPAT %" PRIx64 "]\n", va0);
                for (int d = -10; d <= 40; d++) {
                    uint8_t *pp = a64_guest_ptr(c, va0 + d * 4, 4);
                    uint32_t insn = 0; if (pp) memcpy(&insn, pp, 4);
                    fprintf(stderr, "  %" PRIx64 " %08x%s\n", va0 + d * 4, insn, d == 0 ? " <--" : "");
                }
            }
            if (getenv("A64_HOTDUMP")) for (int t = 0; t < 5; t++) if (top[t]) {
                uint64_t va0 = top[t] & ~3ULL;
                fprintf(stderr, "[DUMP around %" PRIx64 "]\n", va0);
                for (int d = -28; d <= 28; d++) {
                    uint8_t *pp = a64_guest_ptr(c, va0 + d * 4, 4);
                    uint32_t insn = 0; if (pp) memcpy(&insn, pp, 4);
                    fprintf(stderr, "  %" PRIx64 " %08x%s\n", va0 + d * 4, insn, d == 0 ? " <--" : "");
                }
                for (int i = 0; i < c->nmaps; i++)
                    if (va0 >= c->maps[i].base && va0 < c->maps[i].base + c->maps[i].size)
                        fprintf(stderr, "[region base=%" PRIx64 " size=%" PRIx64 "]\n", c->maps[i].base, c->maps[i].size);
            }
            fflush(stderr);
        }
        int r = step(c);
        if (debug) {
            uint64_t x1v_direct = c->x[1];
            uint64_t x1v_memcpy = 0;
            memcpy(&x1v_memcpy, &c->x[1], 8);
            uint64_t x1v_volatile = *(volatile uint64_t *)&c->x[1];
            if (x1v_direct == 0xDEADBEEFCAFEBABEULL || x1v_memcpy == 0xDEADBEEFCAFEBABEULL || x1v_volatile == 0xDEADBEEFCAFEBABEULL) {
                fprintf(stderr, "[X1BAD after step pc=%" PRIx64 " x0=%016" PRIx64 " p=%p watch=%016" PRIx64 " w2=%016" PRIx64 " bytes=%02x%02x%02x%02x%02x%02x%02x%02x direct=%016" PRIx64 " memcpy=%016" PRIx64 " vol=%016" PRIx64 "]\n",
                    c->pc, c->x[0], (void*)&c->x[1], g_watch, g_watch2,
                    g_bytes[0], g_bytes[1], g_bytes[2], g_bytes[3], g_bytes[4], g_bytes[5], g_bytes[6], g_bytes[7],
                    x1v_direct, x1v_memcpy, x1v_volatile);
            }
        }
        if (r != 0) {
            fflush(NULL);
            fprintf(stderr, "a64mini: step failed r=%d pc=%" PRIx64 " insn=%08x exit_code=%d pid=%d\n", r, c->pc, a64_fetch32(c, c->pc), c->exit_code, (int)getpid());
            if (g_is_child) _exit(r == 127 ? 2 : c->exit_code);
            return r == 127 ? 2 : 0;
        }
    }
    fflush(NULL);
    if (g_is_child) _exit(c->exit_code & 0xff);
    fprintf(stderr, "a64mini: guest exited %d\n", c->exit_code);
    return c->exit_code;
}
