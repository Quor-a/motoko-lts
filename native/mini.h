#ifndef MOTOKO_MINI_H
#define MOTOKO_MINI_H

#include <limits.h>
#include <stdint.h>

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
    uint8_t fd_kind[16];      /* 0 = host fd, 1 = object-store node */
    uint64_t fd_node[16];     /* node id when fd_kind[i] == 1 */
    uint64_t fd_off[16];      /* read offset when fd_kind[i] == 1 */
    char root[PATH_MAX];
    char cwd[PATH_MAX];
    guest_vma vmas[64];
    int nvma;
    uint64_t map_top;
    int zf;
    int cf;
    int sf;
    int of;
    int exit_code;
} cpu;

static inline uint64_t reg(cpu *c, int n) { return c->r[n]; }
static inline void set_reg(cpu *c, int n, uint64_t v) { c->r[n] = v; }

uint8_t *guest_ptr(cpu *c, uint64_t va, uint64_t len);
/* When the a64 interpreter owns the address space it installs a resolver so
   that mk syscalls see the same regions the instruction core sees. */
extern uint8_t *(*g_guest_ptr_hook)(uint64_t va, uint64_t len);
uint8_t fetch8(cpu *c, uint64_t va);
uint32_t fetch32(cpu *c, uint64_t va);
uint64_t fetch64(cpu *c, uint64_t va);
uint8_t read8(cpu *c, uint64_t va);
void write8(cpu *c, uint64_t va, uint8_t v);
uint16_t read16(cpu *c, uint64_t va);
uint32_t read32(cpu *c, uint64_t va);
void write16(cpu *c, uint64_t va, uint16_t v);
uint64_t read64(cpu *c, uint64_t va);
void write64(cpu *c, uint64_t va, uint64_t v);
void write32(cpu *c, uint64_t va, uint32_t v);

int mk_syscall(cpu *c);

#endif
