/*
 * Motoko native prototype N1: a deliberately small x86_64 interpreter.
 *
 * Scope: one static ELF PT_LOAD, the handful of instructions used by
 * native/tests/hello.S, and write/exit syscalls. This is a stepping stone,
 * not a Linux kernel and not an Appine replacement. It never execs the guest
 * and never lets the guest issue a host syscall directly.
 */
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    uint64_t r[16];
    uint64_t rip;
    uint8_t *mem;
    uint64_t base;
    uint64_t size;
    int exit_code;
} cpu;

static uint64_t reg(cpu *c, int n) { return c->r[n]; }
static void set_reg(cpu *c, int n, uint64_t v) { c->r[n] = v; }

static void die(const char *s) { fprintf(stderr, "mini: %s\n", s); _exit(127); }

static uint8_t fetch8(cpu *c, uint64_t va) {
    if (va < c->base || va >= c->base + c->size) die("fetch outside image");
    return c->mem[va - c->base];
}

static uint32_t fetch32(cpu *c, uint64_t va) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)fetch8(c, va + (uint64_t)i) << (8 * i);
    return v;
}

static uint64_t fetch64(cpu *c, uint64_t va) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)fetch8(c, va + (uint64_t)i) << (8 * i);
    return v;
}

/* Only mod=11 (register) and mod=00 rm=101 (RIP-relative) are needed here. */
static int modrm(cpu *c, uint8_t *m, int *mod, int *regf, int *rm) {
    *m = fetch8(c, c->rip++);
    *mod = (*m >> 6) & 3;
    *regf = (*m >> 3) & 7;
    *rm = *m & 7;
    return 0;
}

static int step(cpu *c) {
    uint8_t op = fetch8(c, c->rip++);
    int rexw = 0;
    if (op == 0x48) { rexw = 1; op = fetch8(c, c->rip++); }
    (void)rexw;

    if (op >= 0xb8 && op <= 0xbf) {
        int r = op - 0xb8;
        if (rexw) {
            uint64_t imm = fetch64(c, c->rip);
            c->rip += 8;
            set_reg(c, r, imm);
        } else {
            uint32_t imm = fetch32(c, c->rip);
            c->rip += 4;
            set_reg(c, r, (uint64_t)imm);
        }
        return 0;
    }

    if (op == 0x8d) { /* lea r64, [rip+disp32] */
        uint8_t m; int mod, regf, rm;
        modrm(c, &m, &mod, &regf, &rm);
        if (mod != 0 || rm != 5) die("unsupported lea form");
        int32_t disp = (int32_t)fetch32(c, c->rip);
        c->rip += 4;
        set_reg(c, regf, c->rip + (uint64_t)(int64_t)disp);
        return 0;
    }

    if (op == 0xc7) { /* mov r/m64, imm32 (mod=11, /0) */
        uint8_t m; int mod, regf, rm;
        modrm(c, &m, &mod, &regf, &rm);
        if (mod != 3 || regf != 0) die("unsupported mov form");
        uint32_t imm = fetch32(c, c->rip);
        c->rip += 4;
        set_reg(c, rm, (uint64_t)imm);
        return 0;
    }

    if (op == 0x31) { /* xor r/m32, r32 */
        uint8_t m; int mod, regf, rm;
        modrm(c, &m, &mod, &regf, &rm);
        if (mod != 3) die("unsupported xor form");
        set_reg(c, rm, reg(c, rm) ^ reg(c, regf));
        set_reg(c, rm, (uint32_t)reg(c, rm));
        return 0;
    }

    if (op == 0xc3) { /* ret -> exit 0 */
        set_reg(c, 0, 60);
        set_reg(c, 7, 0);
        return 1;
    }

    if (op == 0x0f) {
        uint8_t op2 = fetch8(c, c->rip++);
        if (op2 != 0x05) die("unsupported 0f opcode");
        uint64_t nr = reg(c, 0);
        if (nr == 1) { /* write */
            uint64_t fd = reg(c, 7), buf = reg(c, 6), len = reg(c, 2);
            if (buf < c->base || buf + len > c->base + c->size) {
                set_reg(c, 0, (uint64_t)-EFAULT);
                return 0;
            }
            ssize_t n = write((int)fd, c->mem + (buf - c->base), (size_t)len);
            set_reg(c, 0, n < 0 ? (uint64_t)-errno : (uint64_t)n);
            return 0;
        }
        if (nr == 60 || nr == 231) { /* exit / exit_group */
            c->exit_code = (int)reg(c, 7);
            return 1;
        }
        fprintf(stderr, "mini: unimplemented syscall %llu\n", (unsigned long long)nr);
        return 127;
    }

    fprintf(stderr, "mini: unimplemented opcode %02x\n", op);
    return 127;
}

static void load(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { perror("open guest"); _exit(127); }
    Elf64_Ehdr eh;
    if (pread(fd, &eh, sizeof(eh), 0) != (ssize_t)sizeof(eh)) die("short ELF header");
    if (eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_machine != EM_X86_64) die("need x86_64 ELF64");
    if (eh.e_phnum == 0 || eh.e_phentsize != sizeof(Elf64_Phdr)) die("bad phdrs");

    Elf64_Phdr *ph = calloc(eh.e_phnum, sizeof(Elf64_Phdr));
    if (!ph) die("oom");
    if (pread(fd, ph, eh.e_phnum * sizeof(Elf64_Phdr), eh.e_phoff) !=
        (ssize_t)(eh.e_phnum * sizeof(Elf64_Phdr))) die("short phdrs");

    uint64_t lo = UINT64_MAX, hi = 0;
    for (int i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        uint64_t a = ph[i].p_vaddr & ~0xfffULL;
        uint64_t b = (ph[i].p_vaddr + ph[i].p_memsz + 0xfff) & ~0xfffULL;
        if (a < lo) lo = a;
        if (b > hi) hi = b;
    }
    if (hi <= lo) die("no PT_LOAD");

    uint64_t span = hi - lo;
    void *p = mmap((void *)lo, span, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (p == MAP_FAILED) { perror("mmap guest"); _exit(127); }

    cpu c = {0};
    c.mem = p; c.base = lo; c.size = span; c.rip = eh.e_entry;
    for (int i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        uint64_t dst = ph[i].p_vaddr;
        if (ph[i].p_filesz) {
            ssize_t n = pread(fd, c.mem + (dst - lo), ph[i].p_filesz, ph[i].p_offset);
            if (n != (ssize_t)ph[i].p_filesz) die("short segment");
        }
        if (ph[i].p_memsz > ph[i].p_filesz)
            memset(c.mem + (dst - lo) + ph[i].p_filesz, 0, ph[i].p_memsz - ph[i].p_filesz);
    }
    close(fd);

    for (;;) {
        if (step(&c) != 0) break;
    }
    fprintf(stderr, "mini: guest exited %d\n", c.exit_code);
    _exit(c.exit_code);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: mini <static-x86_64-elf>\n");
        return 2;
    }
    load(argv[1]);
    return 127;
}
