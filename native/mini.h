#ifndef MOTOKO_MINI_H
#define MOTOKO_MINI_H

#include <limits.h>
#include <stdint.h>

/* Debug switches are read once: calling getenv() per instruction is slow and,
 * worse, its heap use changes the host memory layout between runs. */
int mk_dbg(const char *name);


typedef struct {
    uint64_t base, size;
    uint8_t *host;
    int shared, prot;
} guest_vma;

typedef struct {
    uint64_t r[16];
    uint8_t xmm[16][16];
    long double st[8];   /* x87 stack, top first at st[ftop] */
    int ftop;
    uint16_t fcw;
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
    guest_vma vmas[2048];
    int nvma;
    uint64_t map_top;
    int zf;
    int df;   /* direction flag for string ops */
    int cf;
    int sf;
    int of;
    int exit_code;
    int pid, ppid;
    int umask;
    uint64_t img_entry, img_base, img_ibase;
    int img_fix_pending;
} cpu;

/* cooperative process scheduler (mk task layer) */
int  mk_task_fork(cpu *c);
int  mk_task_exec(cpu *c, const char *hostpath, char **argv, char **envp);
int  mk_task_wait(cpu *c, int pid, int *status);
int  mk_task_block(cpu *c);
int  mk_task_exit(cpu *c, int status);
void mk_task_wake_all(void);
int  mk_task_should_retry(cpu *c);

static inline uint64_t reg(cpu *c, int n) { return c->r[n]; }
static inline void set_reg(cpu *c, int n, uint64_t v) { c->r[n] = v; }
static inline void set_reg8(cpu *c, int n, uint8_t v) {
    c->r[n] = (c->r[n] & ~0xffULL) | v;
}

uint8_t *guest_ptr(cpu *c, uint64_t va, uint64_t len);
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
