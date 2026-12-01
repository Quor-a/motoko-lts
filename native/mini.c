/*
 * Motoko native prototype N2.9: x86_64 interpreter + root-scoped VFS gate.
 *
 * Scope: one static ELF image, a small integer instruction subset, and a
 * write/exit syscall entry. The guest never execs and never issues a host
 * syscall directly. This is a lab prototype, not the product runtime.
 */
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
#include <sys/time.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include "mini.h"

static void die(const char *s) { fprintf(stderr, "mini: %s\n", s); _exit(127); }

uint8_t *guest_ptr(cpu *c, uint64_t va, uint64_t len) {
    static uint8_t zero_length;
    if (len == 0) return &zero_length;
    for (int i = 0; i < c->nvma; i++) {
        guest_vma *v = &c->vmas[i];
        if (va >= v->base && va + len <= v->base + v->size)
            return v->host + (va - v->base);
    }
    if (va >= c->base && va + len <= c->base + c->size)
        return c->mem + (va - c->base);
    if (c->stack && va >= c->stack_base && va + len <= c->stack_base + c->stack_size)
        return c->stack + (va - c->stack_base);
    if (c->heap && va >= c->heap_base && va + len <= c->heap_base + c->heap_size)
        return c->heap + (va - c->heap_base);
    if (getenv("MINI_PTR_DEBUG"))
        fprintf(stderr, "ptr fail va=%llx len=%llx rip=%llx base=%llx size=%llx stack=%llx+%llx heap=%llx+%llx nvma=%d\n",
                (unsigned long long)va, (unsigned long long)len,
                (unsigned long long)c->rip, (unsigned long long)c->base,
                (unsigned long long)c->size, (unsigned long long)c->stack_base,
                (unsigned long long)c->stack_size, (unsigned long long)c->heap_base,
                (unsigned long long)c->heap_size, c->nvma);
    return NULL;
}

uint8_t fetch8(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 1);
    if (!p) die("fetch outside guest memory");
    return *p;
}

uint32_t fetch32(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 4);
    if (!p) die("fetch outside guest memory");
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

uint64_t fetch64(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 8);
    if (!p) die("fetch outside guest memory");
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

uint8_t read8(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 1);
    if (!p) die("read outside guest memory");
    return *p;
}

void write8(cpu *c, uint64_t va, uint8_t v) {
    uint8_t *p = guest_ptr(c, va, 1);
    if (!p) die("write outside guest memory");
    *p = v;
}

uint16_t read16(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 2);
    if (!p) die("read outside guest memory");
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}

uint32_t read32(cpu *c, uint64_t va) {
    uint8_t *p = guest_ptr(c, va, 4);
    if (!p) die("read outside guest memory");
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

void write16(cpu *c, uint64_t va, uint16_t v) {
    uint8_t *p = guest_ptr(c, va, 2);
    if (!p) die("write outside guest memory");
    memcpy(p, &v, 2);
}

uint64_t read64(cpu *c, uint64_t va) { return fetch64(c, va); }
void write64(cpu *c, uint64_t va, uint64_t v) {
    uint8_t *p = guest_ptr(c, va, 8);
    if (!p) die("write outside guest memory");
    memcpy(p, &v, 8);
}

void write32(cpu *c, uint64_t va, uint32_t v) {
    uint8_t *p = guest_ptr(c, va, 4);
    if (!p) die("write outside guest memory");
    memcpy(p, &v, 4);
}

typedef struct {
    int is_reg;
    int reg;
    int rm;
    uint64_t addr;
    int rip_rel;
} operand;

static void read128(cpu *c, uint64_t addr, uint8_t out[16]) {
    uint8_t *p = guest_ptr(c, addr, 16);
    if (!p) die("read128 outside guest");
    memcpy(out, p, 16);
}

static void write128(cpu *c, uint64_t addr, const uint8_t in[16]) {
    if (getenv("MINI_WATCH") && addr <= 0x7009f890 && 0x7009f890 < addr + 16)
        fprintf(stderr, "WATCH write128 addr=%llx rip=%llx\n",
                (unsigned long long)addr, (unsigned long long)c->rip);
    uint8_t *p = guest_ptr(c, addr, 16);
    if (!p) die("write128 outside guest");
    memcpy(p, in, 16);
}

static void sse_src(cpu *c, operand o, uint8_t out[16]) {
    if (o.is_reg) memcpy(out, c->xmm[o.rm], 16);
    else read128(c, o.addr, out);
}

static void sse_bin(cpu *c, operand o, int op) {
    uint8_t a[16], b[16];
    memcpy(a, c->xmm[o.reg], 16);
    sse_src(c, o, b);
    for (int i = 0; i < 16; i++) {
        if (op == 0) a[i] ^= b[i];
        else if (op == 1) a[i] &= b[i];
        else if (op == 2) a[i] |= b[i];
    }
    memcpy(c->xmm[o.reg], a, 16);
}


static operand decode_modrm(cpu *c, int rex) {
    uint8_t m = fetch8(c, c->rip++);
    int mod = (m >> 6) & 3;
    int regf = ((m >> 3) & 7) | ((rex & 4) ? 8 : 0);
    int rm = (m & 7) | ((rex & 1) ? 8 : 0);
    operand o = {0};
    o.reg = regf;
    if (mod == 3) {
        o.is_reg = 1;
        o.rm = rm;
        return o;
    }

    uint64_t addr = 0;
    int rm_low = m & 7;
    if (rm_low == 4) {
        uint8_t sib = fetch8(c, c->rip++);
        int scale = 1 << ((sib >> 6) & 3);
        int index = ((sib >> 3) & 7) | ((rex & 2) ? 8 : 0);
        int base = (sib & 7) | ((rex & 1) ? 8 : 0);
        if (index != 4) addr += reg(c, index) * (uint64_t)scale;
        if (mod == 0 && (sib & 7) == 5) {
            addr += (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip);
            c->rip += 4;
        } else {
            addr += reg(c, base);
        }
    } else if (mod == 0 && rm_low == 5) {
        uint64_t next = c->rip + 4;
        addr = next + (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip);
        c->rip += 4;
        o.rip_rel = 1;
    } else {
        addr = reg(c, rm);
    }
    if (mod == 1) {
        addr += (uint64_t)(int64_t)(int8_t)fetch8(c, c->rip++);
    } else if (mod == 2) {
        addr += (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip);
        c->rip += 4;
    }
    o.addr = addr + (c->fs_prefix ? c->fs_base : 0);
    return o;
}

static operand decode_modrm_imm(cpu *c, int rex, int imm_bytes) {
    operand o = decode_modrm(c, rex);
    if (o.rip_rel) o.addr += (uint64_t)imm_bytes;
    return o;
}

static void alu64(cpu *c, int op, int rmreg, uint64_t v, int wide) {
    uint64_t mask = wide ? UINT64_MAX : UINT32_MAX;
    uint64_t a = reg(c, rmreg) & mask;
    v &= mask;
    switch (op) {
    case 0: a = (a + v) & mask; c->zf = (a == 0); break;
    case 1: a = (a | v) & mask; c->zf = (a == 0); break;
    case 2: a = (a + v + c->cf) & mask; c->zf = (a == 0); break;
    case 3: a = (a - v - c->cf) & mask; c->zf = (a == 0); break;
    case 4: a = (a & v) & mask; c->zf = (a == 0); break;
    case 6: a = (a ^ v) & mask; c->zf = (a == 0); break;
    case 5: {
        uint64_t old = a;
        c->cf = (old < v);
        a = (a - v) & mask;
        c->zf = (a == 0);
        c->sf = wide ? ((int64_t)a < 0) : ((int32_t)a < 0);
        c->of = (((old ^ v) & (old ^ a)) >> (wide ? 63 : 31)) & 1;
        break;
    }
    case 7: {
        uint64_t r = (a - v) & mask;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = wide ? ((int64_t)r < 0) : ((int32_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> (wide ? 63 : 31)) & 1;
        return;
    }
    default: fprintf(stderr, "alu op=%d\n", op); die("unsupported ALU op");
    }
    c->sf = wide ? ((int64_t)a < 0) : ((int32_t)a < 0);
    c->of = 0;
    set_reg(c, rmreg, a);
}

static uint8_t read_byte_reg(cpu *c, int n, int rex) {
    if (!rex && n >= 4 && n < 8) return (uint8_t)(reg(c, n - 4) >> 8);
    return (uint8_t)reg(c, n);
}

static void write_byte_reg(cpu *c, int n, int rex, uint8_t v) {
    if (!rex && n >= 4 && n < 8) {
        int r = n - 4;
        set_reg(c, r, (reg(c, r) & ~0xff00ULL) | ((uint64_t)v << 8));
    } else {
        set_reg8(c, n, v);
    }
}

static int alu8_core(cpu *c, int op, uint8_t a, uint8_t v, uint8_t *out) {
    uint8_t r = 0;
    int write = 1;
    switch (op) {
    case 0: { unsigned s = (unsigned)a + v; r = (uint8_t)s; c->cf = (s > 0xff);
              c->of = (((a ^ r) & (v ^ r)) >> 7) & 1; break; }
    case 1: r = (uint8_t)(a | v); c->cf = 0; c->of = 0; break;
    case 2: { unsigned s = (unsigned)a + v + (unsigned)c->cf; r = (uint8_t)s; c->cf = (s > 0xff);
              c->of = (((a ^ r) & (v ^ r)) >> 7) & 1; break; }
    case 3: { int s = (int)a - (int)v - (int)c->cf; r = (uint8_t)s; c->cf = (s < 0);
              c->of = (((a ^ v) & (a ^ r)) >> 7) & 1; break; }
    case 4: r = (uint8_t)(a & v); c->cf = 0; c->of = 0; break;
    case 5: { int s = (int)a - (int)v; r = (uint8_t)s; c->cf = (s < 0);
              c->of = (((a ^ v) & (a ^ r)) >> 7) & 1; break; }
    case 6: r = (uint8_t)(a ^ v); c->cf = 0; c->of = 0; break;
    case 7: { int s = (int)a - (int)v; r = (uint8_t)s; c->cf = (s < 0); write = 0;
              c->of = (((a ^ v) & (a ^ r)) >> 7) & 1; break; }
    default: fprintf(stderr, "alu8 op=%d\n", op); die("unsupported ALU8 op");
    }
    c->zf = (r == 0);
    c->sf = ((int8_t)r < 0);
    *out = r;
    return write;
}

static void alu8_mem(cpu *c, int op, operand *o, uint8_t v, int rex) {
    uint8_t a = o->is_reg ? read_byte_reg(c, o->rm, rex) : read8(c, o->addr);
    uint8_t r;
    int write = alu8_core(c, op, a, v, &r);
    if (!write) return;
    if (o->is_reg) write_byte_reg(c, o->rm, rex, r);
    else write8(c, o->addr, r);
}

static void alu_mem(cpu *c, int op, operand *o, uint64_t v, int wide) {
    if (o->is_reg) {
        alu64(c, op, o->rm, v, wide);
        return;
    }
    uint64_t mask = wide ? UINT64_MAX : UINT32_MAX;
    uint64_t a = wide ? read64(c, o->addr) : read32(c, o->addr);
    v &= mask;
    switch (op) {
    case 0: a = (a + v) & mask; c->zf = (a == 0); break;
    case 1: a = (a | v) & mask; c->zf = (a == 0); break;
    case 2: a = (a + v + c->cf) & mask; c->zf = (a == 0); break;
    case 3: a = (a - v - c->cf) & mask; c->zf = (a == 0); break;
    case 4: a = (a & v) & mask; c->zf = (a == 0); break;
    case 5: {
        uint64_t old = a;
        c->cf = (old < v);
        a = (a - v) & mask;
        c->zf = (a == 0);
        c->sf = wide ? ((int64_t)a < 0) : ((int32_t)a < 0);
        c->of = (((old ^ v) & (old ^ a)) >> (wide ? 63 : 31)) & 1;
        break;
    }
    case 6: a = (a ^ v) & mask; c->zf = (a == 0); break;
    case 7: {
        uint64_t r = (a - v) & mask;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = wide ? ((int64_t)r < 0) : ((int32_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> (wide ? 63 : 31)) & 1;
        return;
    }
    default: fprintf(stderr, "alu op=%d\n", op); die("unsupported ALU op");
    }
    c->sf = wide ? ((int64_t)a < 0) : ((int32_t)a < 0);
    c->of = 0;
    if (wide) write64(c, o->addr, a); else write32(c, o->addr, (uint32_t)a);
}

static uint64_t alu_result(cpu *c, int operation, uint64_t a, uint64_t b, int bits) {
    uint64_t mask = bits == 64 ? UINT64_MAX : ((1ULL << bits) - 1);
    unsigned sign = bits - 1;
    uint64_t r = 0, carry = c->cf ? 1 : 0;
    a &= mask;
    b &= mask;
    switch (operation) {
    case 0: case 2: { /* add / adc */
        __uint128_t sum = (__uint128_t)a + b + (operation == 2 ? carry : 0);
        r = (uint64_t)sum & mask;
        c->cf = bits == 64 ? (sum >> 64) != 0 : (sum >> bits) != 0;
        c->of = ((~(a ^ b) & (a ^ r)) >> sign) & 1;
        break;
    }
    case 3: case 5: case 7: { /* sbb / sub / cmp */
        uint64_t sub = b + (operation == 3 ? carry : 0);
        r = (a - sub) & mask;
        c->cf = a < b || (operation == 3 && carry && a == b);
        c->of = (((a ^ b) & (a ^ r)) >> sign) & 1;
        break;
    }
    case 1: r = a | b; c->cf = c->of = 0; break;
    case 4: r = a & b; c->cf = c->of = 0; break;
    case 6: r = a ^ b; c->cf = c->of = 0; break;
    default: die("invalid ALU operation");
    }
    c->zf = r == 0;
    c->sf = (r >> sign) & 1;
    return r;
}

static uint64_t read_int_operand(cpu *c, operand *o, int bits) {
    if (o->is_reg) {
        uint64_t v = reg(c, o->rm);
        return bits == 64 ? v : (uint32_t)v;
    }
    return bits == 64 ? read64(c, o->addr) : read32(c, o->addr);
}

static void write_int_operand(cpu *c, operand *o, int bits, uint64_t v) {
    if (o->is_reg) set_reg(c, o->rm, bits == 64 ? v : (uint32_t)v);
    else if (bits == 64) write64(c, o->addr, v);
    else write32(c, o->addr, (uint32_t)v);
}

static void exec_alu_modrm(cpu *c, int rex, int operation, int reg_dest) {
    operand o = decode_modrm(c, rex);
    int bits = (rex & 8) ? 64 : 32;
    uint64_t a = reg_dest ? reg(c, o.reg) : read_int_operand(c, &o, bits);
    uint64_t b = reg_dest ? read_int_operand(c, &o, bits) : reg(c, o.reg);
    uint64_t r = alu_result(c, operation, a, b, bits);
    if (operation == 7) return;
    if (reg_dest) set_reg(c, o.reg, bits == 64 ? r : (uint32_t)r);
    else write_int_operand(c, &o, bits, r);
}

static void exec_alu8_modrm(cpu *c, int rex, int operation, int reg_dest) {
    operand o = decode_modrm(c, rex);
    uint8_t mem = 0;
    if (!o.is_reg && reg_dest) mem = read8(c, o.addr);
    uint8_t a = reg_dest ? read_byte_reg(c, o.reg, rex)
                         : (o.is_reg ? read_byte_reg(c, o.rm, rex) : read8(c, o.addr));
    uint8_t b = reg_dest ? (o.is_reg ? read_byte_reg(c, o.rm, rex) : mem)
                         : read_byte_reg(c, o.reg, rex);
    uint8_t r = (uint8_t)alu_result(c, operation, a, b, 8);
    if (operation == 7) return;
    if (reg_dest) write_byte_reg(c, o.reg, rex, r);
    else if (o.is_reg) write_byte_reg(c, o.rm, rex, r);
    else write8(c, o.addr, r);
}

static void exec_alu_accumulator(cpu *c, int rex, int operation, int byte) {
    int bits = byte ? 8 : ((rex & 8) ? 64 : 32);
    uint64_t imm;
    if (byte) imm = fetch8(c, c->rip++);
    else {
        imm = fetch32(c, c->rip);
        c->rip += 4;
        if (bits == 64) imm = (uint64_t)(int64_t)(int32_t)imm;
    }
    uint64_t a = byte ? (uint8_t)reg(c, 0) : (bits == 64 ? reg(c, 0) : (uint32_t)reg(c, 0));
    uint64_t r = alu_result(c, operation, a, imm, bits);
    if (operation == 7) return;
    if (byte) set_reg8(c, 0, (uint8_t)r);
    else set_reg(c, 0, bits == 64 ? r : (uint32_t)r);
}

static void push(cpu *c, uint64_t v) {
    uint64_t sp = reg(c, 4) - 8;
    write64(c, sp, v);
    set_reg(c, 4, sp);
}

static uint64_t pop(cpu *c) {
    uint64_t sp = reg(c, 4);
    uint64_t v = read64(c, sp);
    set_reg(c, 4, sp + 8);
    return v;
}


typedef struct {
    uint64_t symtab, strtab, rela, relasz, jmprel, pltrelsz;
} dyninfo;

static uint64_t image_pointer(uint64_t base, uint64_t value) {
    return value < base ? base + value : value;
}

static dyninfo dynamic_info(cpu *c, uint64_t base) {
    dyninfo d = {0};
    uint64_t phoff = read64(c, base + 32);
    uint16_t phentsize = read16(c, base + 54);
    uint16_t phnum = read16(c, base + 56);
    uint64_t dynamic = 0;
    for (uint16_t i = 0; i < phnum; i++) {
        uint64_t ph = base + phoff + (uint64_t)i * phentsize;
        if (read32(c, ph) == PT_DYNAMIC) dynamic = base + read64(c, ph + 16);
    }
    if (!dynamic) return d;
    for (unsigned i = 0; i < 256; i++) {
        uint64_t tag = read64(c, dynamic + i * 16);
        uint64_t val = read64(c, dynamic + i * 16 + 8);
        if (tag == DT_NULL) break;
        switch (tag) {
        case DT_SYMTAB: d.symtab = image_pointer(base, val); break;
        case DT_STRTAB: d.strtab = image_pointer(base, val); break;
        case DT_RELA: d.rela = image_pointer(base, val); break;
        case DT_RELASZ: d.relasz = val; break;
        case DT_JMPREL: d.jmprel = image_pointer(base, val); break;
        case DT_PLTRELSZ: d.pltrelsz = val; break;
        }
    }
    return d;
}

static void relocation_name(cpu *c, dyninfo *d, uint64_t sym_index,
                            char *name, size_t cap) {
    uint64_t sym = d->symtab + sym_index * 24;
    uint32_t off = read32(c, sym);
    size_t n = 0;
    while (n + 1 < cap) {
        char ch = (char)read8(c, d->strtab + off + n);
        name[n++] = ch;
        if (!ch) return;
    }
    name[n] = 0;
}

/* Resolve musl GOT references to objects copy-relocated into the main PIE.
 * This is symbol-driven and contains no applet-specific addresses. */
static void interpose_copy_relocations(cpu *c, uint64_t app, uint64_t interp) {
    dyninfo a = dynamic_info(c, app), d = dynamic_info(c, interp);
    if (!a.symtab || !a.strtab || a.strtab <= a.symtab ||
        !d.symtab || !d.strtab) return;
    uint64_t app_count = (a.strtab - a.symtab) / 24;
    if (app_count > 65536) return;
    for (int table = 0; table < 2; table++) {
        uint64_t at = table ? d.jmprel : d.rela;
        uint64_t size = table ? d.pltrelsz : d.relasz;
        for (uint64_t off = 0; off + 24 <= size; off += 24) {
            uint64_t r_offset = read64(c, at + off);
            uint64_t r_info = read64(c, at + off + 8);
            if ((uint32_t)r_info != R_X86_64_GLOB_DAT) continue;
            char name[128];
            relocation_name(c, &d, r_info >> 32, name, sizeof(name));
            for (uint64_t i = 0; i < app_count; i++) {
                uint64_t asym = a.symtab + i * 24;
                if (read32(c, asym) == 0 || read16(c, asym + 6) == SHN_UNDEF ||
                    (read8(c, asym + 4) & 0xf) != STT_OBJECT) continue;
                char candidate[128];
                relocation_name(c, &a, i, candidate, sizeof(candidate));
                if (strcmp(name, candidate) != 0) continue;
                write64(c, image_pointer(interp, r_offset),
                        app + read64(c, asym + 8));
                break;
            }
        }
    }
}

static uint64_t g_ring[512];
static unsigned g_ring_n;

static void ring_dump(void) {
    unsigned n = g_ring_n < 512 ? g_ring_n : 512;
    fprintf(stderr, "== ring last %u ==\n", n);
    for (unsigned i = 0; i < n; i++)
        fprintf(stderr, "%#llx\n", (unsigned long long)g_ring[(g_ring_n - n + i) & 511]);
}

static int step(cpu *c) {
    if (getenv("MINI_RING")) g_ring[g_ring_n++ & 511] = c->rip;
    if (getenv("MINI_LEX_DEBUG") && (c->rip == 0x40046c2e || c->rip == 0x40046c53)) {
        uint64_t pf = read64(c, 0x400c6010);
        fprintf(stderr, "CH %d '%c' pf=%#llx nleft=%d nextc=%#llx strpush=%#llx\n", (int)reg(c,0),
                reg(c,0) >= 32 && reg(c,0) < 127 ? (char)reg(c,0) : '.',
                (unsigned long long)pf, (int)read32(c, pf + 0x10), (unsigned long long)read64(c, pf + 0x18),
                (unsigned long long)read64(c, pf + 0x28));
    }
    if (getenv("MINI_ERR_DEBUG") && c->rip == 0x40044433) {
        uint64_t pf = read64(c, 0x400c6010);
        for (int i = 0; i < 4 && pf; i++) {
            fprintf(stderr, "PF[%d] %#llx nleft=%d nextc=%#llx buf=%#llx strpush=%#llx fd=%d\n", i,
                (unsigned long long)pf, (int)read32(c, pf + 0x10), (unsigned long long)read64(c, pf + 0x18),
                (unsigned long long)read64(c, pf + 0x20), (unsigned long long)read64(c, pf + 0x28), (int)read32(c, pf + 0x0c));
            uint64_t nx = read64(c, pf + 0x18);
            uint8_t *q = guest_ptr(c, nx, 16);
            if (q) { fprintf(stderr, "   at nextc: "); for (int j = 0; j < 16; j++) fputc(q[j] >= 32 && q[j] < 127 ? q[j] : '.', stderr); fprintf(stderr, "\n"); }
            pf = read64(c, pf + 0x28);
        }
        uint64_t tp = read64(c, 0x400c6528);
        fprintf(stderr, "TOKPTR %#llx\n", (unsigned long long)tp);
        for (int k = -32; k < 64; k += 16) {
            uint8_t *q = guest_ptr(c, (uint64_t)((int64_t)tp + k), 16);
            if (!q) { fprintf(stderr, "  %+d unmapped\n", k); continue; }
            fprintf(stderr, "  %+4d ", k);
            for (int j = 0; j < 16; j++) fprintf(stderr, "%02x", q[j]);
            fprintf(stderr, "  ");
            for (int j = 0; j < 16; j++) fputc(q[j] >= 32 && q[j] < 127 ? q[j] : '.', stderr);
            fprintf(stderr, "\n");
        }
    }
    if (getenv("MINI_LEX_DEBUG") && (c->rip == 0x40046c2e || c->rip == 0x40046c53)) {
        uint64_t pf = read64(c, 0x400c6010);
        fprintf(stderr, "CH %d '%c' pf=%#llx nleft=%d nextc=%#llx strpush=%#llx\n", (int)reg(c,0),
                reg(c,0) >= 32 && reg(c,0) < 127 ? (char)reg(c,0) : '.',
                (unsigned long long)pf, (int)read32(c, pf + 0x10), (unsigned long long)read64(c, pf + 0x18),
                (unsigned long long)read64(c, pf + 0x28));
    }
    if (getenv("MINI_ERR_DEBUG") && c->rip == 0x40044433) {
        for (uint64_t g = 0x400c6500; g < 0x400c6560; g += 8) {
            uint64_t v = read64(c, g);
            fprintf(stderr, "G %#llx = %#llx\n", (unsigned long long)g, (unsigned long long)v);
        }
        for (uint64_t g = 0x400c6690; g < 0x400c66a0; g += 8)
            fprintf(stderr, "S %#llx = %#llx\n", (unsigned long long)g, (unsigned long long)read64(c, g));
    }
    if (getenv("MINI_ERR_DEBUG") && c->rip == 0x40044433)
        fprintf(stderr, "SYNTAXERROR caller=%#llx tok=%d\n", (unsigned long long)read64(c, reg(c,4)), (int)reg(c,7));
    if (getenv("MINI_ERR_DEBUG") && c->rip == 0x4004440b)
        fprintf(stderr, "SYNERR caller=%#llx msg=%#llx col=%d\n", (unsigned long long)read64(c, reg(c,4)), (unsigned long long)reg(c,7), (int)read32(c,0x400c6010+8));
    if (c->img_fix_pending && c->img_entry && c->rip == c->img_entry) {
        if (c->img_ibase) interpose_copy_relocations(c, c->img_base, c->img_ibase);
        c->img_fix_pending = 0;
    }
    uint8_t op = fetch8(c, c->rip++);
    if (getenv("MINI_TRACE_ALL"))
        fprintf(stderr, "T %#llx op=%02x rdi=%#llx rsi=%#llx rbp=%#llx rax=%#llx rbx=%#llx r12=%#llx\n",
            (unsigned long long)c->rip, op, (unsigned long long)reg(c,7),
            (unsigned long long)reg(c,6), (unsigned long long)reg(c,5),
            (unsigned long long)reg(c,0), (unsigned long long)reg(c,3),
            (unsigned long long)reg(c,12));
    c->fs_prefix = 0;
    if (op == 0x64) { c->fs_prefix = 1; op = fetch8(c, c->rip++); }
    if (op == 0xf0) op = fetch8(c, c->rip++); /* lock prefix */

    int rex = 0;
    while ((op & 0xf0) == 0x40) {
        rex = op;
        op = fetch8(c, c->rip++);
    }

    if (op == 0x66) { /* common 16-bit operand forms */
        uint8_t p = fetch8(c, c->rip++);
        while (p == 0x66) p = fetch8(c, c->rip++); /* repeated operand-size prefix */
        if ((p & 0xf0) == 0x40) {
            rex = p;
            p = fetch8(c, c->rip++);
        }
        if ((p & 0xc7) == 0x05) { /* ALU ax, imm16: add/or/adc/sbb/and/sub/xor/cmp */
            uint16_t imm = read16(c, c->rip);
            c->rip += 2;
            uint16_t v = (uint16_t)reg(c, 0);
            uint16_t a = 0;
            int idx = (p >> 3) & 7;
            switch (idx) {
            case 0: a = (uint16_t)(v + imm); break;
            case 1: a = (uint16_t)(v | imm); break;
            case 2: a = (uint16_t)(v + imm + (c->cf ? 1 : 0)); break;
            case 3: a = (uint16_t)(v - imm - (c->cf ? 1 : 0)); break;
            case 4: a = (uint16_t)(v & imm); break;
            case 5: a = (uint16_t)(v - imm); break;
            case 6: a = (uint16_t)(v ^ imm); break;
            case 7: a = (uint16_t)(v - imm); break;
            }
            c->zf = (a == 0);
            c->sf = (a & 0x8000) != 0;
            if (idx == 0 || idx == 2 || idx == 5 || idx == 7) {
                c->cf = (idx == 5 || idx == 7) ? (v < imm) : (a < v);
                c->of = ((v ^ a) & (imm ^ a) & 0x8000) != 0;
            } else if (idx == 1 || idx == 4 || idx == 6) {
                c->cf = c->of = 0;
            }
            if (idx != 7) c->r[0] = (c->r[0] & ~0xffffULL) | a;
            return 0;
        }
        if (p == 0x89) { /* mov r/m16, r16 */
            operand o = decode_modrm(c, rex);
            uint16_t v = (uint16_t)reg(c, o.reg);
            if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffffULL) | v;
            else write16(c, o.addr, v);
            return 0;
        }
        if (p == 0x8b) { /* mov r16, r/m16 */
            operand o = decode_modrm(c, rex);
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            c->r[o.reg] = (c->r[o.reg] & ~0xffffULL) | v;
            return 0;
        }
        if (p == 0x83) { /* group 1, r/m16, imm8 sign-extended */
            operand o = decode_modrm_imm(c, rex, 1);
            uint16_t imm = (uint16_t)(int16_t)(int8_t)fetch8(c, c->rip++);
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            uint16_t a;
            switch (o.reg) {
            case 0: a = v + imm; break;
            case 1: a = v | imm; break;
            case 4: a = v & imm; break;
            case 5: a = v - imm; break;
            case 6: a = v ^ imm; break;
            case 7: a = v - imm;
                c->zf = (a == 0); c->cf = (v < imm);
                c->sf = ((int16_t)a < 0);
                c->of = (((v ^ imm) & (v ^ a)) >> 15) & 1;
                return 0;
            default: die("unsupported 66 83 group");
            }
            if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffffULL) | a;
            else write16(c, o.addr, a);
            return 0;
        }
        if (p == 0xf7) { /* group 3, 16-bit */
            operand o = decode_modrm(c, rex);
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            if (o.reg == 0 || o.reg == 1) {
                uint16_t imm = read16(c, c->rip); c->rip += 2;
                uint16_t r = v & imm;
                c->zf = (r == 0); c->sf = ((int16_t)r < 0); c->cf = c->of = 0;
            } else if (o.reg == 2) {
                v = (uint16_t)~v;
                if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffffULL) | v; else write16(c, o.addr, v);
            } else if (o.reg == 3) {
                uint16_t r = (uint16_t)(0 - v);
                c->zf = (r == 0); c->sf = ((int16_t)r < 0); c->cf = (v != 0);
                v = r;
                if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffffULL) | v; else write16(c, o.addr, v);
            } else die("unsupported 66 f7 group");
            return 0;
        }
        if (p == 0xc7) { /* mov r/m16, imm16 */
            operand o = decode_modrm_imm(c, rex, 2);
            uint16_t imm = read16(c, c->rip);
            c->rip += 2;
            if (o.reg != 0) die("unsupported 66 c7 group");
            if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffffULL) | imm;
            else write16(c, o.addr, imm);
            return 0;
        }
        if (p == 0x81) { /* group 1, r/m16, imm16 */
            operand o = decode_modrm_imm(c, rex, 2);
            uint16_t imm = read16(c, c->rip);
            c->rip += 2;
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            uint16_t a;
            switch (o.reg) {
            case 0: a = v + imm; break;
            case 1: a = v | imm; break;
            case 4: a = v & imm; break;
            case 5: a = v - imm; break;
            case 6: a = v ^ imm; break;
            case 7: a = v - imm;
                c->zf = (a == 0); c->cf = (v < imm);
                c->sf = ((int16_t)a < 0);
                c->of = (((v ^ imm) & (v ^ a)) >> 15) & 1;
                return 0;
            default: die("unsupported 66 81 group");
            }
            if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffffULL) | a;
            else write16(c, o.addr, a);
            return 0;
        }
        if (p == 0x3d) { /* cmp ax, imm16 */
            uint16_t imm = read16(c, c->rip);
            c->rip += 2;
            uint16_t a = (uint16_t)reg(c, 0);
            uint16_t r = a - imm;
            c->zf = (r == 0);
            c->cf = (a < imm);
            c->sf = ((int16_t)r < 0);
            c->of = (((a ^ imm) & (a ^ r)) >> 15) & 1;
            return 0;
        }
        if (p == 0x3b) { /* cmp ax, r/m16 */
            operand o = decode_modrm(c, rex);
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            uint16_t a = (uint16_t)reg(c, o.reg);
            uint16_t r = a - v;
            c->zf = (r == 0);
            c->cf = (a < v);
            c->sf = ((int16_t)r < 0);
            c->of = (((a ^ v) & (a ^ r)) >> 15) & 1;
            return 0;
        }
        if (p == 0xc1 || p == 0xd1) { /* shift r/m16, imm8 / 1 */
            operand o = decode_modrm_imm(c, rex, p == 0xc1 ? 1 : 0);
            uint8_t cnt = (p == 0xc1) ? fetch8(c, c->rip++) : 1;
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            switch (o.reg) {
            case 4: v = (uint16_t)(v << (cnt & 15)); break; /* shl */
            case 5: v = (uint16_t)(v >> (cnt & 15)); break; /* shr */
            case 7: v = (uint16_t)((int16_t)v >> (cnt & 15)); break; /* sar */
            case 0: { uint8_t n = cnt & 15; if (n) v = (uint16_t)((v << n) | (v >> (16 - n))); break; }
            case 1: { uint8_t n = cnt & 15; if (n) v = (uint16_t)((v >> n) | (v << (16 - n))); break; }
            default: die("unsupported 16-bit shift");
            }
            if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffffULL) | v;
            else write16(c, o.addr, v);
            return 0;
        }
        if (p == 0x2e || p == 0x3e || p == 0x26 || p == 0x36) { /* segment override + 0f 1f nop */
            uint8_t q = fetch8(c, c->rip++);
            if (q == 0x0f) {
                uint8_t m = fetch8(c, c->rip++);
                if (m == 0x1f) {
                    uint8_t mm = fetch8(c, c->rip++);
                    if ((mm & 0xc0) != 0xc0) {
                        if ((mm & 0x07) == 4) fetch8(c, c->rip++);
                        int mod = (mm >> 6) & 3;
                        if (mod == 1) c->rip++;
                        if (mod == 2) c->rip += 4;
                    }
                    return 0;
                }
                die("unsupported 66 segment 0f opcode");
            }
            die("unsupported 66 segment opcode");
        }
        if (p == 0x0f) { /* 66 0f SSE / multi-byte nop */
            uint8_t q = fetch8(c, c->rip++);
            if (q == 0xef || q == 0x57 || q == 0x54 || q == 0x56) {
                operand o = decode_modrm(c, rex);
                int kind = (q == 0xef) ? 0 : (q == 0x54) ? 1 : (q == 0x56) ? 2 : 0;
                sse_bin(c, o, kind);
                return 0;
            }
            if (q == 0x6f || q == 0x28) { /* movdqa / movapd load */
                operand o = decode_modrm(c, rex);
                uint8_t v[16];
                sse_src(c, o, v);
                memcpy(c->xmm[o.reg], v, 16);
                return 0;
            }
            if (q == 0x7f || q == 0x29) { /* movdqa / movapd store */
                operand o = decode_modrm(c, rex);
                if (o.is_reg) memcpy(c->xmm[o.rm], c->xmm[o.reg], 16);
                else write128(c, o.addr, c->xmm[o.reg]);
                return 0;
            }
            if (q == 0x60 || q == 0x61 || q == 0x62) { /* punpcklbw/lwd/ldq */
                operand o = decode_modrm(c, rex);
                uint8_t a[16], b[16], out[16];
                int w = (q == 0x60) ? 1 : (q == 0x61) ? 2 : 4;
                memcpy(a, c->xmm[o.reg], 16);
                sse_src(c, o, b);
                for (int i = 0; i < 16 / w; i++)
                    memcpy(out + (2 * i) * w, a + i * w, w);
                for (int i = 0; i < 16 / w; i++)
                    memcpy(out + (2 * i + 1) * w, b + i * w, w);
                memcpy(c->xmm[o.reg], out, 16);
                return 0;
            }
            if (q == 0x6c || q == 0x6d) { /* punpcklqdq / punpckhqdq */
                operand o = decode_modrm(c, rex);
                uint8_t b[16], a[16];
                memcpy(a, c->xmm[o.reg], 16);
                sse_src(c, o, b);
                if (q == 0x6c) {
                    memcpy(c->xmm[o.reg], a, 8);
                    memcpy(c->xmm[o.reg] + 8, b, 8);
                } else {
                    memcpy(c->xmm[o.reg], a + 8, 8);
                    memcpy(c->xmm[o.reg] + 8, b + 8, 8);
                }
                return 0;
            }
            if (q == 0x6e) { /* movq xmm, r/m64 */
                operand o = decode_modrm(c, rex);
                uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
                memset(c->xmm[o.reg], 0, 16);
                memcpy(c->xmm[o.reg], &v, 8);
                return 0;
            }
            if (q == 0x7e) { /* movq r/m64, xmm */
                operand o = decode_modrm(c, rex);
                uint64_t v;
                memcpy(&v, c->xmm[o.reg], 8);
                if (o.is_reg) set_reg(c, o.rm, v);
                else write64(c, o.addr, v);
                return 0;
            }
            if (q == 0x1f) {
                uint8_t m = fetch8(c, c->rip++);
                if ((m & 0xc0) != 0xc0) {
                    if ((m & 0x07) == 4) fetch8(c, c->rip++);
                    int mod = (m >> 6) & 3;
                    if (mod == 1) c->rip++;
                    if (mod == 2) c->rip += 4;
                }
                return 0;
            }
            die("unsupported 66 0f opcode");
        }
        if (p == 0x90) return 0; /* 66 90: two-byte nop */
        if (getenv("MINI_DEBUG"))
            fprintf(stderr, "mini: 66 %02x at %#llx\n", p, (unsigned long long)(c->rip - 2));
        die("unsupported 66 opcode");
    }

    if (op >= 0x90 && op <= 0x97) { /* xchg eax/rax, r; 0x90 is NOP without REX.B */
        if (op == 0x90 && !(rex & 1)) return 0;
        int r = (op & 7) | ((rex & 1) ? 8 : 0);
        uint64_t a = reg(c, 0), b = reg(c, r);
        if (rex & 8) { set_reg(c, 0, b); set_reg(c, r, a); }
        else {
            set_reg(c, 0, (uint32_t)b);
            set_reg(c, r, (uint32_t)a);
        }
        return 0;
    }
    if (op == 0xf3) {
        uint8_t a = fetch8(c, c->rip++);
        if (a == 0x0f) {
            uint8_t b = fetch8(c, c->rip++);
            if (b == 0x6f || b == 0x7f) { /* movdqu / movdqa store */
                operand o = decode_modrm(c, rex);
                if (b == 0x6f) {
                    if (o.is_reg) memcpy(c->xmm[o.reg], c->xmm[o.rm], 16);
                    else read128(c, o.addr, c->xmm[o.reg]);
                } else {
                    if (o.is_reg) memcpy(c->xmm[o.rm], c->xmm[o.reg], 16);
                    else write128(c, o.addr, c->xmm[o.reg]);
                }
                return 0;
            }
            uint8_t d = fetch8(c, c->rip++);
            if (b == 0x1e && (d == 0xfa || d == 0xfb)) return 0;
            if (getenv("MINI_DEBUG"))
                fprintf(stderr, "mini: f3 0f %02x %02x at %#llx\n", b, d,
                        (unsigned long long)c->rip);
        }
        if (a == 0xc3) { c->rip = pop(c); return 0; }
        if (a == 0x90) return 0;
        if (a == 0xa4) { /* rep movsb */
            while (reg(c, 1)) {
                write8(c, reg(c, 7), read8(c, reg(c, 6)));
                set_reg(c, 7, reg(c, 7) + 1);
                set_reg(c, 6, reg(c, 6) + 1);
                set_reg(c, 1, reg(c, 1) - 1);
            }
            return 0;
        }
        if (a == 0xa5) { /* rep movsd */
            while (reg(c, 1)) {
                write32(c, reg(c, 7), read32(c, reg(c, 6)));
                set_reg(c, 7, reg(c, 7) + 4);
                set_reg(c, 6, reg(c, 6) + 4);
                set_reg(c, 1, reg(c, 1) - 1);
            }
            return 0;
        }
        if (a == 0xaa) { /* rep stosb */
            while (reg(c, 1)) {
                write8(c, reg(c, 7), (uint8_t)reg(c, 0));
                set_reg(c, 7, reg(c, 7) + 1);
                set_reg(c, 1, reg(c, 1) - 1);
            }
            return 0;
        }
        if (a == 0x48) {
            uint8_t b = fetch8(c, c->rip++);
            if (b == 0xab) { /* rep stosq */
                while (reg(c, 1)) {
                    write64(c, reg(c, 7), reg(c, 0));
                    set_reg(c, 7, reg(c, 7) + 8);
                    set_reg(c, 1, reg(c, 1) - 1);
                }
                return 0;
            }
            if (b == 0xa5) { /* rep movsq */
                while (reg(c, 1)) {
                    write64(c, reg(c, 7), read64(c, reg(c, 6)));
                    set_reg(c, 7, reg(c, 7) + 8);
                    set_reg(c, 6, reg(c, 6) + 8);
                    set_reg(c, 1, reg(c, 1) - 1);
                }
                return 0;
            }
        }
        if (a == 0xab) { /* rep stosd */
            while (reg(c, 1)) {
                uint8_t *p = guest_ptr(c, reg(c, 7), 4);
                if (!p) die("stos outside guest memory");
                uint32_t v = (uint32_t)reg(c, 0);
                memcpy(p, &v, 4);
                set_reg(c, 7, reg(c, 7) + 4);
                set_reg(c, 1, reg(c, 1) - 1);
            }
            return 0;
        }
        if (getenv("MINI_DEBUG")) fprintf(stderr, "mini: f3 %02x at %#llx\n", a, (unsigned long long)c->rip);
        die("unsupported f3 prefix");
    }

    /* The complete ModRM and accumulator ALU families share width semantics. */
    if (op <= 0x3b && ((op & 7) == 1 || (op & 7) == 3)) {
        exec_alu_modrm(c, rex, op >> 3, (op & 2) != 0);
        return 0;
    }
    if (op <= 0x3a && ((op & 7) == 0 || (op & 7) == 2)) {
        exec_alu8_modrm(c, rex, op >> 3, (op & 2) != 0);
        return 0;
    }
    if (op <= 0x3d && ((op & 7) == 4 || (op & 7) == 5)) {
        exec_alu_accumulator(c, rex, op >> 3, (op & 7) == 4);
        return 0;
    }

    if (op >= 0xb0 && op <= 0xb7) { /* mov r8, imm8 (incl. high-byte forms) */
        uint8_t imm = fetch8(c, c->rip++);
        int r = op & 7;
        if (!rex && r >= 4) {
            uint64_t x = reg(c, r - 4);
            set_reg(c, r - 4, (x & ~0xff00ULL) | ((uint64_t)imm << 8));
        } else {
            r |= (rex & 1) ? 8 : 0;
            set_reg8(c, r, imm);
        }
        return 0;
    }
    if (op >= 0xb8 && op <= 0xbf) {
        int r = (op - 0xb8) | ((rex & 1) ? 8 : 0);
        if (rex & 8) {
            uint64_t imm = fetch64(c, c->rip);
            c->rip += 8;
            set_reg(c, r, imm);
        } else {
            uint32_t imm = fetch32(c, c->rip);
            c->rip += 4;
            set_reg(c, r, imm);
        }
        return 0;
    }

    if (op >= 0x50 && op <= 0x57) {
        push(c, reg(c, (op - 0x50) | ((rex & 1) ? 8 : 0)));
        return 0;
    }
    if (op >= 0x58 && op <= 0x5f) {
        int r = (op - 0x58) | ((rex & 1) ? 8 : 0);
        set_reg(c, r, pop(c));
        return 0;
    }

    if (op == 0x98) { /* cltq / cwde */
        set_reg(c, 0, (rex & 8) ? (uint64_t)(int64_t)(int32_t)reg(c, 0)
                                : (uint32_t)(int16_t)reg(c, 0));
        return 0;
    }
    if (op == 0x99) { /* cqo / cdq */
        if (rex & 8) set_reg(c, 2, (uint64_t)((int64_t)reg(c, 0) < 0 ? -1 : 0));
        else set_reg(c, 2, (uint32_t)((int32_t)reg(c, 0) < 0 ? -1 : 0));
        return 0;
    }

    if (op == 0x69 || op == 0x6b) { /* imul r, r/m, imm */
        operand o = decode_modrm_imm(c, rex, op == 0x69 ? 4 : 1);
        uint64_t a = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t imm = (op == 0x69)
            ? (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip)
            : (uint64_t)(int64_t)(int8_t)fetch8(c, c->rip);
        c->rip += (op == 0x69) ? 4 : 1;
        uint64_t r = a * imm;
        if (!(rex & 8)) r = (uint32_t)r;
        set_reg(c, o.reg, r);
        c->zf = (r == 0);
        c->sf = (rex & 8) ? ((int64_t)r < 0) : ((int32_t)r < 0);
        c->cf = c->of = 0;
        return 0;
    }

    if (op == 0x63) { /* movsxd r64, r/m32 */
        operand o = decode_modrm(c, rex);
        uint32_t v = o.is_reg ? (uint32_t)reg(c, o.rm) : read32(c, o.addr);
        set_reg(c, o.reg, (uint64_t)(int64_t)(int32_t)v);
        return 0;
    }

    if (op == 0x8d) {
        operand o = decode_modrm(c, rex);
        if (o.is_reg) die("lea with register operand");
        set_reg(c, o.reg, o.addr);
        return 0;
    }

    if (op == 0x08 || op == 0x0a) { /* or r/m8, r8 / or r8, r/m8 */
        operand o = decode_modrm(c, rex);
        uint8_t a = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        uint8_t b = (uint8_t)reg(c, o.reg);
        uint8_t v = a | b;
        c->zf = (v == 0);
        if (op == 0x08) {
            if (o.is_reg) set_reg8(c, o.rm, v);
            else write8(c, o.addr, v);
        } else {
            set_reg8(c, o.reg, v);
        }
        return 0;
    }
    if (op == 0x8b) {
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm)
                              : ((rex & 8) ? read64(c, o.addr) : read32(c, o.addr));
        if (!(rex & 8)) v = (uint32_t)v;
        set_reg(c, o.reg, v);
        return 0;
    }

    if (op == 0x89) {
        operand o = decode_modrm(c, rex);
        uint64_t v = reg(c, o.reg);
        if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
        else if (rex & 8) write64(c, o.addr, v);
        else write32(c, o.addr, (uint32_t)v);
        return 0;
    }

    if (op == 0xc7) { /* mov r/m, imm32; REX.W sign-extends imm32 */
        operand o = decode_modrm_imm(c, rex, 4);
        uint32_t imm = fetch32(c, c->rip);
        c->rip += 4;
        uint64_t v = (rex & 8) ? (uint64_t)(int64_t)(int32_t)imm : imm;
        if (o.is_reg) set_reg(c, o.rm, v);
        else if (rex & 8) write64(c, o.addr, v);
        else write32(c, o.addr, imm);
        return 0;
    }

    if (op == 0x19 || op == 0x1b) { /* sbb r/m, r / sbb r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t a = o.is_reg ? reg(c, o.rm) : (rex & 8 ? read64(c, o.addr) : read32(c, o.addr));
        uint64_t b = (op == 0x19)
            ? reg(c, o.reg)
            : (o.is_reg ? reg(c, o.rm) : (rex & 8 ? read64(c, o.addr) : read32(c, o.addr)));
        int dest = (op == 0x19) ? o.rm : o.reg;
        uint64_t r;
        int borrow = c->cf ? 1 : 0;
        if (rex & 8) {
            r = a - b - (uint64_t)borrow;
            c->cf = (a < b) || (borrow && a == b);
            c->zf = (r == 0);
            c->sf = ((int64_t)r < 0);
            c->of = (((a ^ b) & (a ^ r)) >> 63) & 1;
        } else {
            uint32_t aa = (uint32_t)a, bb = (uint32_t)b;
            uint32_t rr = aa - bb - (uint32_t)borrow;
            r = rr;
            c->cf = (aa < bb) || (borrow && aa == bb);
            c->zf = (rr == 0);
            c->sf = ((int32_t)rr < 0);
            c->of = (((aa ^ bb) & (aa ^ rr)) >> 31) & 1;
        }
        if (o.is_reg) set_reg(c, dest, r);
        else if (rex & 8) write64(c, o.addr, r);
        else write32(c, o.addr, (uint32_t)r);
        return 0;
    }

    if (op == 0x83 || op == 0x81) {
        operand o = decode_modrm_imm(c, rex, op == 0x83 ? 1 : 4);
        uint64_t imm;
        if (op == 0x83) {
            imm = (uint64_t)(int64_t)(int8_t)fetch8(c, c->rip++);
        } else {
            imm = (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip);
            c->rip += 4;
        }
        alu_mem(c, o.reg, &o, imm, rex & 8);
        return 0;
    }

    if (op == 0xa4) { /* movsb */
        uint8_t v = read8(c, reg(c, 6));
        uint8_t *p = guest_ptr(c, reg(c, 7), 1);
        if (!p) {
            fprintf(stderr, "movsb rdi=%#llx rsi=%#llx rdx=%#llx rip=%#llx\n",
                    (unsigned long long)reg(c,7), (unsigned long long)reg(c,6),
                    (unsigned long long)reg(c,2), (unsigned long long)(c->rip-1));
            die("movsb outside guest");
        }
        *p = v;
        set_reg(c, 6, reg(c, 6) + 1);
        set_reg(c, 7, reg(c, 7) + 1);
        return 0;
    }

    if (op == 0xa5) { /* movs */
        uint64_t v = (rex & 8) ? read64(c, reg(c, 6)) : read32(c, reg(c, 6));
        if (rex & 8) write64(c, reg(c, 7), v); else {
            uint8_t *p = guest_ptr(c, reg(c, 7), 4);
            if (!p) die("movs outside guest");
            memcpy(p, &v, 4);
        }
        uint64_t step = (rex & 8) ? 8 : 4;
        set_reg(c, 6, reg(c, 6) + step);
        set_reg(c, 7, reg(c, 7) + step);
        return 0;
    }

    if (op == 0xaa) { /* stosb */
        uint8_t *p = guest_ptr(c, reg(c, 7), 1);
        if (!p) die("stosb outside guest");
        *p = (uint8_t)reg(c, 0);
        set_reg(c, 7, reg(c, 7) + 1);
        return 0;
    }

    if (op == 0x09) { /* or r/m, r */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        v |= reg(c, o.reg);
        c->zf = (v == 0);
        c->cf = 0; c->of = 0;
        if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
        else write64(c, o.addr, v);
        return 0;
    }

    if (op == 0x0b) { /* or r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t r = reg(c, o.reg) | v;
        c->zf = (r == 0);
        c->cf = 0; c->of = 0;
        set_reg(c, o.reg, (rex & 8) ? r : (uint32_t)r);
        return 0;
    }

    if (op == 0x21 || op == 0x23) { /* and r/m, r / and r, r/m */
        operand o = decode_modrm(c, rex);
        if (op == 0x21) {
            uint64_t v = o.is_reg ? reg(c, o.rm) : ((rex & 8) ? read64(c, o.addr) : read32(c, o.addr));
            v &= reg(c, o.reg);
            c->zf = (v == 0); c->cf = 0;
            if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
            else if (rex & 8) write64(c, o.addr, v);
            else write32(c, o.addr, (uint32_t)v);
        } else {
            uint64_t v = o.is_reg ? reg(c, o.rm) : ((rex & 8) ? read64(c, o.addr) : read32(c, o.addr));
            v &= reg(c, o.reg);
            c->zf = (v == 0); c->cf = 0;
            set_reg(c, o.reg, (rex & 8) ? v : (uint32_t)v);
        }
        return 0;
    }

    if (op == 0x35 || op == 0x2d || op == 0x05 || op == 0x0d || op == 0x15 || op == 0x1d || op == 0x3d) {
        uint32_t imm = fetch32(c, c->rip); c->rip += 4;
        uint64_t v = (rex & 8) ? (uint64_t)(int64_t)(int32_t)imm : (uint64_t)imm;
        int aop = (op == 0x05) ? 0 : (op == 0x0d) ? 1 : (op == 0x15) ? 2 :
                  (op == 0x1d) ? 3 : (op == 0x2d) ? 5 : (op == 0x35) ? 6 : 7;
        alu64(c, aop, 0, v, rex & 8);
        return 0;
    }
    if (op == 0x25) { /* and eax/rax, imm32 */
        uint64_t v = reg(c, 0) & fetch32(c, c->rip);
        c->rip += 4;
        set_reg(c, 0, (rex & 8) ? v : (uint32_t)v);
        c->zf = (v == 0);
        c->cf = 0;
        return 0;
    }

    if (op == 0xc0 || op == 0xd0 || op == 0xd2) { /* shifts, byte */
        operand o = decode_modrm(c, rex);
        uint8_t v = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        unsigned n = (op == 0xd0) ? 1 : (op == 0xd2) ? (unsigned)(reg(c, 1) & 7) : fetch8(c, c->rip++);
        if (n == 0) return 0;
        switch (o.reg) {
        case 4: v = (uint8_t)(v << n); break;
        case 5: v = (uint8_t)(v >> n); break;
        case 7: v = (uint8_t)((int8_t)v >> n); break;
        case 0: if (n) v = (uint8_t)((v << n) | (v >> (8 - n))); break;
        case 1: if (n) v = (uint8_t)((v >> n) | (v << (8 - n))); break;
        default: die("unsupported byte shift");
        }
        if (o.is_reg) c->r[o.rm] = (c->r[o.rm] & ~0xffULL) | v;
        else write8(c, o.addr, v);
        c->zf = (v == 0);
        c->sf = ((int8_t)v < 0);
        return 0;
    }

    if (op == 0xc1 || op == 0xd1 || op == 0xd3) { /* shifts */
        operand o = decode_modrm_imm(c, rex, op == 0xc1 ? 1 : 0);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        unsigned n = (op == 0xd1) ? 1 : (op == 0xd3) ? (unsigned)(reg(c, 1) & 63) : fetch8(c, c->rip++);
        if (n == 0) return 0;
        switch (o.reg) {
        case 4: v <<= n; break;
        case 5: v >>= n; break;
        case 7: v = (uint64_t)((int64_t)v >> n); break;
        default: die("unsupported shift");
        }
        if (!(rex & 8)) v = (uint32_t)v;
        if (o.is_reg) set_reg(c, o.rm, v); else write64(c, o.addr, v);
        c->zf = (v == 0);
        c->sf = ((int64_t)v < 0);
        return 0;
    }

    if (op == 0xfe) { /* inc/dec r/m8; CF is preserved */
        operand o = decode_modrm(c, rex);
        if (o.reg > 1) die("unsupported FE group");
        uint8_t a = o.is_reg ? read_byte_reg(c, o.rm, rex) : read8(c, o.addr);
        int saved_cf = c->cf;
        uint8_t r = (uint8_t)alu_result(c, o.reg == 0 ? 0 : 5, a, 1, 8);
        c->cf = saved_cf;
        if (o.is_reg) write_byte_reg(c, o.rm, rex, r);
        else write8(c, o.addr, r);
        return 0;
    }

    if (op == 0xff) { /* group 5 */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        switch (o.reg) {
        case 0: /* inc */
            v++;
            if (!(rex & 8)) v = (uint32_t)v;
            c->zf = (v == 0);
            c->sf = (rex & 8) ? ((int64_t)v < 0) : ((int32_t)v < 0);
            c->of = (v == (uint64_t)1 << ((rex & 8) ? 63 : 31));
            if (o.is_reg) set_reg(c, o.rm, v);
            else if (rex & 8) write64(c, o.addr, v); else write32(c, o.addr, (uint32_t)v);
            return 0;
        case 1: /* dec */
            v--;
            if (!(rex & 8)) v = (uint32_t)v;
            c->zf = (v == 0);
            c->sf = (rex & 8) ? ((int64_t)v < 0) : ((int32_t)v < 0);
            c->of = (v == (((uint64_t)1 << ((rex & 8) ? 63 : 31)) - 1));
            if (o.is_reg) set_reg(c, o.rm, v);
            else if (rex & 8) write64(c, o.addr, v); else write32(c, o.addr, (uint32_t)v);
            return 0;
        case 2: /* call */
            push(c, c->rip);
            c->rip = v;
            return 0;
        case 4: /* jmp */
            c->rip = v;
            return 0;
        case 6: /* push */
            push(c, v);
            return 0;
        default: die("unsupported group5 op");
        }
    }

    if (op == 0xc6) { /* mov r/m8, imm8 */
        operand o = decode_modrm_imm(c, rex, 1);
        uint8_t imm = fetch8(c, c->rip++);
        if (o.is_reg) write_byte_reg(c, o.rm, rex, imm);
        else write8(c, o.addr, imm);
        return 0;
    }

    if (op == 0xf6) { /* group 3 byte */
        operand o = decode_modrm(c, rex);
        uint8_t v = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        switch (o.reg) {
        case 0: {
            uint8_t imm = fetch8(c, c->rip++);
            c->zf = ((v & imm) == 0);
            c->cf = 0;
            return 0;
        }
        case 2: v = (uint8_t)~v; break;
        case 3: v = (uint8_t)-v; c->zf = (v == 0); break;
        default: die("unsupported group3 byte op");
        }
        if (o.is_reg) set_reg(c, o.rm, v);
        else { uint8_t *p = guest_ptr(c, o.addr, 1); if (!p) die("f6 write outside"); *p = v; }
        return 0;
    }

    if (op == 0xf7) { /* group 3 */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        switch (o.reg) {
        case 0: { /* test r/m, imm32 */
            uint32_t imm = fetch32(c, c->rip);
            c->rip += 4;
            c->zf = ((v & imm) == 0);
            c->cf = 0;
            return 0;
        }
        case 2: /* not */
            v = ~v;
            if (!(rex & 8)) v = (uint32_t)v;
            break;
        case 3: { /* neg */
            uint64_t old = v;
            if (rex & 8) {
                v = 0ULL - old;
                c->cf = (old != 0);
                c->of = (old == 0x8000000000000000ULL);
            } else {
                uint32_t old32 = (uint32_t)v;
                v = 0U - old32;
                c->cf = (old32 != 0);
                c->of = (old32 == 0x80000000U);
            }
            c->zf = (v == 0);
            c->sf = (rex & 8) ? ((int64_t)v < 0) : ((int32_t)v < 0);
            break;
        }
        case 4: { /* mul r/m */
            if (rex & 8) {
                unsigned __int128 p = (unsigned __int128)reg(c, 0) * v;
                set_reg(c, 0, (uint64_t)p);
                set_reg(c, 2, (uint64_t)(p >> 64));
                c->cf = c->of = (p >> 64) != 0;
            } else {
                uint64_t p = (uint64_t)(uint32_t)reg(c, 0) * (uint32_t)v;
                set_reg(c, 0, (uint32_t)p);
                set_reg(c, 2, (uint32_t)(p >> 32));
                c->cf = c->of = (p >> 32) != 0;
            }
            return 0;
        }
        case 5: { /* imul r/m, one-operand */
            if (rex & 8) {
                __int128 p = (__int128)(int64_t)reg(c, 0) * (int64_t)v;
                set_reg(c, 0, (uint64_t)p);
                set_reg(c, 2, (uint64_t)(p >> 64));
                c->cf = c->of = (p != (__int128)(int64_t)(uint64_t)p);
            } else {
                int64_t p = (int64_t)(int32_t)reg(c, 0) * (int32_t)v;
                set_reg(c, 0, (uint32_t)p);
                set_reg(c, 2, (uint32_t)((uint64_t)p >> 32));
                c->cf = c->of = (p != (int64_t)(int32_t)p);
            }
            return 0;
        }
        case 6: { /* div r/m */
            if (v == 0) { set_reg(c, 0, (uint64_t)-EINVAL); break; }
            if (rex & 8) {
                unsigned __int128 n = ((unsigned __int128)reg(c, 2) << 64) | reg(c, 0);
                set_reg(c, 0, (uint64_t)(n / v));
                set_reg(c, 2, (uint64_t)(n % v));
            } else {
                uint64_t n = ((uint64_t)(uint32_t)reg(c, 2) << 32) | (uint32_t)reg(c, 0);
                set_reg(c, 0, (uint32_t)(n / (uint32_t)v));
                set_reg(c, 2, (uint32_t)(n % (uint32_t)v));
            }
            return 0;
        }
        case 7: { /* idiv r/m */
            if (v == 0) { set_reg(c, 0, (uint64_t)-EINVAL); break; }
            if (rex & 8) {
                __int128 n = ((__int128)(int64_t)reg(c, 2) << 64) | (int64_t)reg(c, 0);
                set_reg(c, 0, (uint64_t)(n / (int64_t)v));
                set_reg(c, 2, (uint64_t)(n % (int64_t)v));
            } else {
                int64_t n = (int64_t)(((uint64_t)(uint32_t)reg(c, 2) << 32) | (uint32_t)reg(c, 0));
                set_reg(c, 0, (uint32_t)(n / (int32_t)v));
                set_reg(c, 2, (uint32_t)(n % (int32_t)v));
            }
            return 0;
        }
        default: die("unsupported group3 op");
        }
        if (o.is_reg) set_reg(c, o.rm, v);
        else write64(c, o.addr, v);
        return 0;
    }

    if (op == 0x80) { /* group 1, byte immediate */
        operand o = decode_modrm_imm(c, rex, 1);
        uint8_t imm = fetch8(c, c->rip++);
        alu8_mem(c, o.reg, &o, imm, rex);
        return 0;
    }

    if (op == 0x3b) { /* cmp r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = reg(c, o.reg);
        uint64_t r = a - v;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = ((int64_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 63) & 1;
        return 0;
    }

    if (op == 0x3d) { /* cmp eax/rax, imm32 */
        uint64_t v = fetch32(c, c->rip);
        c->rip += 4;
        uint64_t a = reg(c, 0);
        uint64_t r = a - v;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = ((int64_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 63) & 1;
        return 0;
    }

    if (op == 0x03) { /* add r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = reg(c, o.reg) + v;
        set_reg(c, o.reg, (rex & 8) ? a : (uint32_t)a);
        c->zf = ((rex & 8) ? a : (uint32_t)a) == 0;
        c->cf = a < reg(c, o.reg);
        return 0;
    }

    if (op == 0x01) { /* add r/m, r */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = v + reg(c, o.reg);
        if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? a : (uint32_t)a);
        else write64(c, o.addr, a);
        return 0;
    }

    if (op == 0x29) { /* sub r/m, r */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = v - reg(c, o.reg);
        c->cf = v < reg(c, o.reg);
        c->zf = a == 0;
        if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? a : (uint32_t)a);
        else write64(c, o.addr, a);
        return 0;
    }

    if (op == 0x2b) { /* sub r, r/m */
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t a = reg(c, o.reg) - v;
        c->cf = reg(c, o.reg) < v;
        c->zf = a == 0;
        set_reg(c, o.reg, (rex & 8) ? a : (uint32_t)a);
        return 0;
    }

    if (op == 0x31) {
        operand o = decode_modrm(c, rex);
        uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        v ^= reg(c, o.reg);
        if (o.is_reg) {
            set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
        } else {
            write64(c, o.addr, v);
        }
        return 0;
    }

    if (op == 0x38) { /* cmp r/m8, r8 */
        operand o = decode_modrm(c, rex);
        uint8_t a = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        uint8_t v = (uint8_t)reg(c, o.reg);
        uint8_t r = a - v;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = ((int8_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 7) & 1;
        return 0;
    }
    if (op == 0x3a) { /* cmp r8, r/m8 */
        operand o = decode_modrm(c, rex);
        uint8_t v = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        uint8_t a = (uint8_t)reg(c, o.reg);
        uint8_t r = a - v;
        c->zf = (r == 0);
        c->cf = (a < v);
        c->sf = ((int8_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 7) & 1;
        return 0;
    }
    if (op == 0x3c) { /* cmp al, imm8 */
        uint8_t a = (uint8_t)reg(c, 0);
        uint8_t v = fetch8(c, c->rip++);
        uint8_t r = a - v;
        c->zf = (r == 0); c->cf = (a < v);
        c->sf = ((int8_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 7) & 1;
        return 0;
    }
    if (op == 0x3d) { /* cmp eax, imm32 */
        uint32_t a = (uint32_t)reg(c, 0);
        uint32_t v = fetch32(c, c->rip); c->rip += 4;
        uint32_t r = a - v;
        c->zf = (r == 0); c->cf = (a < v);
        c->sf = ((int32_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 31) & 1;
        return 0;
    }
    if (op == 0x39) {
        operand o = decode_modrm(c, rex);
        uint64_t a = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t v = reg(c, o.reg);
        uint64_t r = a - v;
        c->zf = (a == v);
        c->cf = (a < v);
        c->sf = ((int64_t)r < 0);
        c->of = (((a ^ v) & (a ^ r)) >> 63) & 1;
        return 0;
    }

    if (op == 0xa8) { /* test al, imm8 */
        uint8_t a = (uint8_t)reg(c, 0), v = fetch8(c, c->rip++);
        uint8_t r = a & v;
        c->zf = (r == 0);
        c->sf = ((int8_t)r < 0);
        c->cf = 0; c->of = 0;
        return 0;
    }

    if (op == 0xa9) { /* test rax/eax, imm32 */
        uint64_t v = fetch32(c, c->rip);
        c->rip += 4;
        uint64_t r = reg(c, 0) & v;
        if (!(rex & 8)) r = (uint32_t)r;
        c->zf = (r == 0);
        c->sf = ((int64_t)r < 0);
        c->cf = 0; c->of = 0;
        return 0;
    }

    if (op == 0x84) { /* test r/m8, r8 */
        operand o = decode_modrm(c, rex);
        uint8_t a = o.is_reg ? (uint8_t)reg(c, o.rm) : read8(c, o.addr);
        uint8_t r = a & (uint8_t)reg(c, o.reg);
        c->zf = (r == 0);
        c->sf = ((int8_t)r < 0);
        c->cf = 0;
        c->of = 0;
        return 0;
    }

    if (op == 0x86) { /* xchg r/m8, r8 */
        operand o = decode_modrm(c, rex);
        uint8_t v = read_byte_reg(c, o.reg, rex);
        uint8_t old = o.is_reg ? read_byte_reg(c, o.rm, rex) : read8(c, o.addr);
        if (o.is_reg) write_byte_reg(c, o.rm, rex, v);
        else write8(c, o.addr, v);
        write_byte_reg(c, o.reg, rex, old);
        return 0;
    }

    if (op == 0x87) { /* xchg r/m, r */
        operand o = decode_modrm(c, rex);
        uint64_t v = reg(c, o.reg);
        uint64_t old = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        if (o.is_reg) set_reg(c, o.rm, v);
        else write64(c, o.addr, v);
        set_reg(c, o.reg, (rex & 8) ? old : (uint32_t)old);
        return 0;
    }

    if (op == 0x88) { /* mov r/m8, r8 */
        operand o = decode_modrm(c, rex);
        uint8_t v = read_byte_reg(c, o.reg, rex);
        if (o.is_reg) write_byte_reg(c, o.rm, rex, v);
        else write8(c, o.addr, v);
        return 0;
    }

    if (op == 0x8a) { /* mov r8, r/m8 */
        operand o = decode_modrm(c, rex);
        write_byte_reg(c, o.reg, rex, o.is_reg ? read_byte_reg(c, o.rm, rex) : read8(c, o.addr));
        return 0;
    }

    if (op == 0x85) {
        operand o = decode_modrm(c, rex);
        uint64_t a = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
        uint64_t r = a & reg(c, o.reg);
        if (!(rex & 8)) r = (uint32_t)r;
        c->zf = (r == 0);
        c->sf = (rex & 8) ? ((int64_t)r < 0) : ((int32_t)r < 0);
        c->cf = 0;
        c->of = 0;
        return 0;
    }

    if (op == 0x6a) {
        push(c, (uint64_t)(int64_t)(int8_t)fetch8(c, c->rip++));
        return 0;
    }

    if (op == 0x68) {
        push(c, (uint64_t)(int64_t)(int32_t)fetch32(c, c->rip));
        c->rip += 4;
        return 0;
    }

    if (op == 0xe8) {
        int32_t rel = (int32_t)fetch32(c, c->rip);
        c->rip += 4;
        push(c, c->rip);
        c->rip += (uint64_t)(int64_t)rel;
        if (getenv("MINI_DEBUG") && (c->rip == 0x401b36 || c->rip == 0x401aa6 || c->rip == 0x401b87))
            fprintf(stderr, "call %#llx rdi=%#llx rsi=%#llx rdx=%#llx rcx=%#llx\n",
                (unsigned long long)c->rip, (unsigned long long)reg(c,7),
                (unsigned long long)reg(c,6), (unsigned long long)reg(c,2), (unsigned long long)reg(c,1));
        return 0;
    }
    if (op == 0xe9) {
        int32_t rel = (int32_t)fetch32(c, c->rip);
        c->rip += 4;
        c->rip += (uint64_t)(int64_t)rel;
        return 0;
    }
    if (op == 0xeb) {
        int8_t rel = (int8_t)fetch8(c, c->rip++);
        c->rip += (uint64_t)(int64_t)rel;
        return 0;
    }
    if (op == 0x70 || op == 0x71) { /* jo / jno */
        int8_t rel = (int8_t)fetch8(c, c->rip++);
        int take = op == 0x70 ? c->of : !c->of;
        if (take) c->rip += (uint64_t)(int64_t)rel;
        return 0;
    }
    if (op >= 0x78 && op <= 0x7f) { /* signed short jumps */
        uint64_t base = c->rip;
        uint8_t rb = fetch8(c, base);
        c->rip = base + 1;
        int8_t rel = (int8_t)rb;
        int take;
        switch (op) {
        case 0x78: take = c->sf; break;                     /* js */
        case 0x79: take = !c->sf; break;                    /* jns */
        case 0x7c: take = c->sf != c->of; break;            /* jl */
        case 0x7d: take = c->sf == c->of; break;            /* jge */
        case 0x7e: take = c->zf || (c->sf != c->of); break; /* jle */
        case 0x7f: take = !c->zf && (c->sf == c->of); break;/* jg */
        default: take = 0; break;
        }
        if (take) c->rip += (uint64_t)(int64_t)rel;
        return 0;
    }

    if (op >= 0x72 && op <= 0x77) {
        int8_t rel = (int8_t)fetch8(c, c->rip++);
        int take;
        switch (op) {
        case 0x72: take = c->cf; break;              /* jb */
        case 0x73: take = !c->cf; break;             /* jae */
        case 0x74: take = c->zf; break;              /* je */
        case 0x75: take = !c->zf; break;             /* jne */
        case 0x76: take = c->cf || c->zf; break;     /* jbe */
        case 0x77: take = !c->cf && !c->zf; break;   /* ja */
        default: take = 0; break;
        }
        if (take) c->rip += (uint64_t)(int64_t)rel;
        return 0;
    }

    if (op == 0xc3) {
        c->rip = pop(c);
        return 0;
    }

    if (op == 0x0f) {
        uint8_t op2 = fetch8(c, c->rip++);
        if (op2 >= 0xc8 && op2 <= 0xcf) { /* bswap r32/r64 */
            int rn = (op2 & 7);
            if (rex & 8) {
                uint64_t v = reg(c, rn);
                v = ((v & 0x00ff00ff00ff00ffULL) << 8) | ((v >> 8) & 0x00ff00ff00ff00ffULL);
                v = ((v & 0x0000ffff0000ffffULL) << 16) | ((v >> 16) & 0x0000ffff0000ffffULL);
                set_reg(c, rn, (v << 32) | (v >> 32));
            } else {
                uint32_t v = (uint32_t)reg(c, rn);
                v = ((v & 0x00ff00ffU) << 8) | ((v >> 8) & 0x00ff00ffU);
                set_reg(c, rn, (uint32_t)((v << 16) | (v >> 16)));
            }
            return 0;
        }
        if (op2 == 0xba) { /* bt/bts/btr/btc r/m, imm8 */
            operand o = decode_modrm_imm(c, rex, 1);
            uint8_t imm = fetch8(c, c->rip++);
            int bits = (rex & 8) ? 64 : 32;
            uint64_t v = o.is_reg ? reg(c, o.rm) : ((bits == 64) ? read64(c, o.addr) : read32(c, o.addr));
            uint64_t bit = imm & (bits - 1);
            c->cf = (v >> bit) & 1;
            if (o.reg == 5) v |= (1ULL << bit);
            else if (o.reg == 6) v &= ~(1ULL << bit);
            else if (o.reg == 7) v ^= (1ULL << bit);
            else if (o.reg != 4) die("unsupported 0f ba group");
            if (o.reg != 4) {
                if (o.is_reg) c->r[o.rm] = v;
                else if (bits == 64) write64(c, o.addr, v);
                else write32(c, o.addr, (uint32_t)v);
            }
            return 0;
        }
        if (op2 == 0xef || op2 == 0x57 || op2 == 0x54 || op2 == 0x56) {
            operand o = decode_modrm(c, rex);
            int kind = (op2 == 0xef) ? 0 : (op2 == 0x54) ? 1 : (op2 == 0x56) ? 2 : 0;
            sse_bin(c, o, kind);
            return 0;
        }
        if (op2 == 0x28 || op2 == 0x10) { /* movaps / movups load */
            operand o = decode_modrm(c, rex);
            uint8_t v[16];
            sse_src(c, o, v);
            memcpy(c->xmm[o.reg], v, 16);
            return 0;
        }
        if (op2 == 0x29 || op2 == 0x11) { /* movaps / movups store */
            operand o = decode_modrm(c, rex);
            if (o.is_reg) memcpy(c->xmm[o.rm], c->xmm[o.reg], 16);
            else write128(c, o.addr, c->xmm[o.reg]);
            return 0;
        }
        if (op2 == 0x6e) { /* movd xmm, r/m32 */
            operand o = decode_modrm(c, rex);
            uint32_t v = o.is_reg ? (uint32_t)reg(c, o.rm) : read32(c, o.addr);
            memset(c->xmm[o.reg], 0, 16);
            memcpy(c->xmm[o.reg], &v, 4);
            return 0;
        }
        if (op2 == 0x7e) { /* movd r/m32, xmm */
            operand o = decode_modrm(c, rex);
            uint32_t v;
            memcpy(&v, c->xmm[o.reg], 4);
            if (o.is_reg) set_reg(c, o.rm, v);
            else write32(c, o.addr, v);
            return 0;
        }
        if (op2 == 0x05) return mk_syscall(c);
        if (op2 == 0xa4 || op2 == 0xa5 || op2 == 0xac || op2 == 0xad) {
            /* shld/shrd r/m, r, imm8 or CL */
            operand o = decode_modrm_imm(c, rex,
                                         (op2 == 0xa4 || op2 == 0xac) ? 1 : 0);
            unsigned n = (op2 == 0xa4 || op2 == 0xac)
                ? fetch8(c, c->rip++) : (unsigned)reg(c, 1);
            int bits = (rex & 8) ? 64 : 32;
            n &= bits - 1;
            if (!n) return 0;
            uint64_t mask = bits == 64 ? UINT64_MAX : UINT32_MAX;
            uint64_t dst = read_int_operand(c, &o, bits);
            uint64_t src = reg(c, o.reg) & mask;
            uint64_t r;
            if (op2 == 0xa4 || op2 == 0xa5) {
                r = ((dst << n) | (src >> (bits - n))) & mask;
                c->cf = (dst >> (bits - n)) & 1;
            } else {
                r = ((dst >> n) | (src << (bits - n))) & mask;
                c->cf = (dst >> (n - 1)) & 1;
            }
            c->zf = r == 0;
            c->sf = (r >> (bits - 1)) & 1;
            write_int_operand(c, &o, bits, r);
            return 0;
        }
        if (op2 == 0xbc || op2 == 0xbd) { /* bsf / bsr */
            operand o = decode_modrm(c, rex);
            int bits = (rex & 8) ? 64 : 32;
            uint64_t v = read_int_operand(c, &o, bits);
            c->zf = (v == 0);
            if (v) {
                unsigned index = 0;
                if (op2 == 0xbc) {
                    while (((v >> index) & 1) == 0) index++;
                } else {
                    index = bits - 1;
                    while (((v >> index) & 1) == 0) index--;
                }
                set_reg(c, o.reg, index);
            }
            return 0;
        }
        if (op2 == 0xa3 || op2 == 0xb3 || op2 == 0xab || op2 == 0xbb) { /* bt/btr/bts/btc */
            operand o = decode_modrm(c, rex);
            uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
            int bits = (rex & 8) ? 64 : 32;
            uint64_t bit = reg(c, o.reg) & (bits - 1);
            c->cf = (v >> bit) & 1;
            if (op2 == 0xb3) v &= ~(1ULL << bit);
            if (op2 == 0xab) v |= (1ULL << bit);
            if (op2 == 0xbb) v ^= (1ULL << bit);
            if (op2 != 0xa3) {
                if (o.is_reg) set_reg(c, o.rm, (rex & 8) ? v : (uint32_t)v);
                else if (rex & 8) write64(c, o.addr, v); else write32(c, o.addr, (uint32_t)v);
            }
            return 0;
        }
        if (op2 >= 0x80 && op2 <= 0x8f) { /* near conditional jumps rel32 */
            int32_t rel = (int32_t)fetch32(c, c->rip);
            c->rip += 4;
            int take;
            switch (op2) {
            case 0x80: take = c->of; break;
            case 0x81: take = !c->of; break;
            case 0x82: take = c->cf; break;
            case 0x83: take = !c->cf; break;
            case 0x84: take = c->zf; break;
            case 0x85: take = !c->zf; break;
            case 0x86: take = c->cf || c->zf; break;
            case 0x87: take = !c->cf && !c->zf; break;
            case 0x88: take = c->sf; break;
            case 0x89: take = !c->sf; break;
            case 0x8c: take = c->sf != c->of; break;
            case 0x8d: take = c->sf == c->of; break;
            case 0x8e: take = c->zf || (c->sf != c->of); break;
            case 0x8f: take = !c->zf && (c->sf == c->of); break;
            default: take = 0; break;
            }
            if (take) c->rip += (uint64_t)(int64_t)rel;
            return 0;
        }
        if (op2 >= 0x90 && op2 <= 0x9f) { /* setcc */
            operand o = decode_modrm(c, rex);
            int v;
            switch (op2) {
            case 0x90: v = c->of; break;
            case 0x91: v = !c->of; break;
            case 0x92: v = c->cf; break;
            case 0x93: v = !c->cf; break;
            case 0x94: v = c->zf; break;
            case 0x95: v = !c->zf; break;
            case 0x96: v = c->cf || c->zf; break;
            case 0x97: v = !c->cf && !c->zf; break;
            case 0x9c: v = c->sf != c->of; break;
            case 0x9d: v = c->sf == c->of; break;
            case 0x9e: v = c->zf || (c->sf != c->of); break;
            case 0x9f: v = !c->zf && (c->sf == c->of); break;
            default: v = 0; break;
            }
            v = v ? 1 : 0;
            if (o.is_reg) write_byte_reg(c, o.rm, rex, (uint8_t)v);
            else write8(c, o.addr, (uint8_t)v);
            return 0;
        }
        if (op2 >= 0x40 && op2 <= 0x4f) { /* cmovcc */
            operand o = decode_modrm(c, rex);
            int take;
            switch (op2) {
            case 0x44: take = c->zf; break;
            case 0x45: take = !c->zf; break;
            case 0x42: take = c->cf; break;
            case 0x43: take = !c->cf; break;
            case 0x46: take = c->cf || c->zf; break;
            case 0x47: take = !c->cf && !c->zf; break;
            case 0x4c: take = c->sf != c->of; break;
            case 0x4d: take = c->sf == c->of; break;
            case 0x4e: take = c->zf || (c->sf != c->of); break;
            case 0x4f: take = !c->zf && (c->sf == c->of); break;
            default: take = 0; break;
            }
            if (take) {
                uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
                set_reg(c, o.reg, (rex & 8) ? v : (uint32_t)v);
            }
            return 0;
        }
        if (op2 == 0xaf) { /* imul r, r/m */
            operand o = decode_modrm(c, rex);
            uint64_t v = o.is_reg ? reg(c, o.rm) : read64(c, o.addr);
            uint64_t a = (uint64_t)((int64_t)reg(c, o.reg) * (int64_t)v);
            set_reg(c, o.reg, (rex & 8) ? a : (uint32_t)a);
            c->zf = (a == 0);
            c->sf = ((int64_t)a < 0);
            return 0;
        }
        if (op2 == 0xb1) { /* cmpxchg r/m, r */
            operand o = decode_modrm(c, rex);
            int bits = (rex & 8) ? 64 : 32;
            uint64_t src = reg(c, o.reg);
            uint64_t dst = read_int_operand(c, &o, bits);
            uint64_t acc = bits == 64 ? reg(c, 0) : (uint32_t)reg(c, 0);
            alu_result(c, 7, acc, dst, bits);
            if (dst == acc) {
                write_int_operand(c, &o, bits, src);
            } else {
                set_reg(c, 0, dst);
            }
            return 0;
        }
        if (op2 >= 0x82 && op2 <= 0x87) { /* near unsigned conditional */
            int32_t rel = (int32_t)fetch32(c, c->rip);
            c->rip += 4;
            int take;
            switch (op2) {
            case 0x82: take = c->cf; break;
            case 0x83: take = !c->cf; break;
            case 0x84: take = c->zf; break;
            case 0x85: take = !c->zf; break;
            case 0x86: take = c->cf || c->zf; break;
            case 0x87: take = !c->cf && !c->zf; break;
            default: take = 0; break;
            }
            if (take) c->rip += (uint64_t)(int64_t)rel;
            return 0;
        }
        if (op2 == 0xb6 || op2 == 0xbe) { /* movzx/movsx r, r/m8 */
            operand o = decode_modrm(c, rex);
            uint8_t v = o.is_reg ? read_byte_reg(c, o.rm, rex) : read8(c, o.addr);
            if (op2 == 0xb6) {
                set_reg(c, o.reg, v);
            } else if (rex & 8) {
                set_reg(c, o.reg, (uint64_t)(int64_t)(int8_t)v);
            } else {
                set_reg(c, o.reg, (uint32_t)(int32_t)(int8_t)v);
            }
            return 0;
        }
        if (op2 == 0xb7 || op2 == 0xbf) { /* movzx/movsx r, r/m16 */
            operand o = decode_modrm(c, rex);
            uint16_t v = o.is_reg ? (uint16_t)reg(c, o.rm) : read16(c, o.addr);
            if (op2 == 0xb7) {
                set_reg(c, o.reg, v);
            } else if (rex & 8) {
                set_reg(c, o.reg, (uint64_t)(int64_t)(int16_t)v);
            } else {
                set_reg(c, o.reg, (uint32_t)(int32_t)(int16_t)v);
            }
            return 0;
        }
        if (op2 == 0x1f) {
            uint8_t m = fetch8(c, c->rip++);
            if ((m & 0xc0) != 0xc0) {
                if ((m & 0x07) == 4) fetch8(c, c->rip++);
                int mod = (m >> 6) & 3;
                if (mod == 1) c->rip++;
                if (mod == 2) c->rip += 4;
            }
            return 0;
        }
        if (getenv("MINI_DEBUG")) fprintf(stderr, "mini: 0f %02x at %#llx\n", op2, (unsigned long long)(c->rip - 2));
        die("unsupported 0f opcode");
    }

    fprintf(stderr, "mini: unimplemented opcode %02x at %#llx\n", op, (unsigned long long)(c->rip - 1));
    return 127;
}

static uint64_t push_bytes(cpu *c, uint64_t top, const void *data, size_t len) {
    top -= len;
    uint8_t *p = guest_ptr(c, top, len);
    if (!p) die("string outside stack");
    memcpy(p, data, len);
    return top;
}

static uint64_t push_cstr(cpu *c, uint64_t top, const char *s) {
    return push_bytes(c, top, s, strlen(s) + 1);
}

static void build_stack(cpu *c, int argc, char **argv, char **envv, const Elf64_Ehdr *eh,
                        uint64_t entry, uint64_t phdr, uint64_t at_base) {
    int envc = 0;
    while (envv && envv[envc]) envc++;
    c->stack_size = 1 << 20;
    c->stack = mmap(NULL, c->stack_size, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (c->stack == MAP_FAILED) die("stack mmap failed");
    c->stack_base = 0x00007f0000000000ULL;   /* logical guest address, not host ptr */
    uint64_t top = c->stack_base + c->stack_size;

    uint64_t *argp = calloc((size_t)argc, sizeof(uint64_t));
    uint64_t *envp = calloc((size_t)(envc ? envc : 1), sizeof(uint64_t));
    if (!argp || !envp) die("oom");

    for (int i = 0; i < argc; i++) {
        top = push_cstr(c, top, argv[i]);
        argp[i] = top;
    }
    if (getenv("MINI_ARGV_DEBUG")) {
        for (int i = 0; i < argc; i++) {
            uint8_t *q = (uint8_t *)(uintptr_t)argp[i];
            fprintf(stderr, "ARGV[%d] %#llx [", i, (unsigned long long)argp[i]);
            for (int k = 0; k < 64; k++) fprintf(stderr, "%02x", q[k]);
            fprintf(stderr, "] \"");
            for (int k = 0; k < 64; k++) fputc(q[k] >= 32 && q[k] < 127 ? q[k] : '.', stderr);
            fprintf(stderr, "\"\n");
        }
    }
    for (int i = 0; i < envc; i++) {
        top = push_cstr(c, top, envv[i]);
        envp[i] = top;
    }
    top = push_cstr(c, top, "x86_64");
    uint64_t platform = top;
    top = push_cstr(c, top, argv[0]);
    uint64_t execfn = top;
    unsigned char random[16];
    for (int i = 0; i < 16; i++) random[i] = (unsigned char)(0x4d + i);
    top = push_bytes(c, top, random, sizeof(random));
    uint64_t random_ptr = top;

    uint64_t aux[40];
    int auxc = 0;
#define AUX(k, v) do { aux[auxc++] = (uint64_t)(k); aux[auxc++] = (uint64_t)(v); } while (0)
    AUX(AT_PHDR, phdr);
    AUX(AT_PHENT, sizeof(Elf64_Phdr));
    AUX(AT_PHNUM, eh->e_phnum);
    AUX(AT_PAGESZ, 4096);
    AUX(AT_BASE, at_base);
    AUX(AT_FLAGS, 0);
    AUX(AT_ENTRY, entry);
    AUX(AT_UID, getuid());
    AUX(AT_EUID, geteuid());
    AUX(AT_GID, getgid());
    AUX(AT_EGID, getegid());
    AUX(AT_SECURE, 0);
    AUX(AT_RANDOM, random_ptr);
    AUX(AT_EXECFN, execfn);
    AUX(AT_PLATFORM, platform);
    AUX(AT_HWCAP, 0);
    AUX(AT_CLKTCK, 100);
    AUX(AT_NULL, 0);
#undef AUX
    if (getenv("MINI_AUX")) {
        for (int i = 0; i < auxc; i += 2)
            fprintf(stderr, "AUX %llx = %llx\n",
                    (unsigned long long)aux[i], (unsigned long long)aux[i+1]);
    }

    size_t words = 1 + (size_t)argc + 1 + (size_t)envc + 1 + (size_t)auxc;
    uint64_t sp = (top - words * sizeof(uint64_t)) & ~(uint64_t)15;
    uint64_t *q = (uint64_t *)guest_ptr(c, sp, words * sizeof(uint64_t));
    if (!q) die("vector outside stack");
    *q++ = (uint64_t)argc;
    for (int i = 0; i < argc; i++) *q++ = argp[i];
    *q++ = 0;
    for (int i = 0; i < envc; i++) *q++ = envp[i];
    *q++ = 0;
    for (int i = 0; i < auxc; i++) *q++ = aux[i];

    set_reg(c, 4, sp);
    free(argp);
    free(envp);
}

/* Map one ELF image at a chosen base.  ET_EXEC uses base 0, ET_DYN uses a
 * non-zero base.  The interpreter gets its own VMA so guest_ptr can find it. */
static uint64_t elf_image(int fd, const Elf64_Ehdr *eh, const Elf64_Phdr *ph,
                          uint64_t map_base, cpu *c, int add_vma,
                          uint8_t **out_mem, uint64_t *out_span) {
    uint64_t lo = UINT64_MAX, hi = 0;
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        uint64_t a = ph[i].p_vaddr & ~0xfffULL;
        uint64_t b = (ph[i].p_vaddr + ph[i].p_memsz + 0xfff) & ~0xfffULL;
        if (a < lo) lo = a;
        if (b > hi) hi = b;
    }
    if (hi <= lo) die("no PT_LOAD");
    uint64_t span = hi - lo;
    uint64_t addr = map_base + lo;
    void *p = mmap(NULL, span, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { perror("mmap guest image"); _exit(127); }
    memset(p, 0, span);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_filesz) {
            ssize_t n = pread(fd, (uint8_t *)p + (ph[i].p_vaddr - lo),
                              ph[i].p_filesz, ph[i].p_offset);
            if (n != (ssize_t)ph[i].p_filesz) die("short segment");
        }
    }
    if (add_vma && c->nvma < 2048) {
        c->vmas[c->nvma].base = addr;
        c->vmas[c->nvma].size = span;
        c->vmas[c->nvma].host = p;
        c->vmas[c->nvma].shared = 0;
        c->vmas[c->nvma].prot = 7;
        c->nvma++;
    }
    *out_mem = p;
    *out_span = span;
    return addr;
}

/* ---- mk task layer: fork/exec/wait with cooperative scheduling ---- */

typedef struct task {
    cpu c;
    int pid, ppid;
    int state;          /* 0 ready, 1 blocked, 2 zombie */
    int status;
    int wait_pid;
    int retry_syscall;
    struct task *next;
} task;

static task *g_tasks;
static task *g_run;
static int g_last_pid = 1;

static void space_dispose(cpu *c) {
    for (int i = 0; i < c->nvma; i++)
        if (c->vmas[i].host) munmap(c->vmas[i].host, c->vmas[i].size);
    c->nvma = 0;
    if (c->mem) { munmap(c->mem, c->size); c->mem = NULL; }
    if (c->stack) { munmap(c->stack, c->stack_size); c->stack = NULL; }
    if (c->heap) { munmap(c->heap, c->heap_size); c->heap = NULL; }
}

/* map one ELF (plus its interpreter) into c and set up heap and initial stack */
static int space_load(cpu *c, const char *hostpath, int argc, char **argv, char **envp) {
    int fd = open(hostpath, O_RDONLY);
    if (fd < 0) return -errno;
    Elf64_Ehdr eh;
    if (pread(fd, &eh, sizeof(eh), 0) != (ssize_t)sizeof(eh)) { close(fd); return -ENOEXEC; }
    if (eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_machine != EM_X86_64) { close(fd); return -ENOEXEC; }
    if (eh.e_phnum == 0 || eh.e_phentsize != sizeof(Elf64_Phdr)) { close(fd); return -ENOEXEC; }
    Elf64_Phdr *ph = calloc(eh.e_phnum, sizeof(Elf64_Phdr));
    if (!ph) { close(fd); return -ENOMEM; }
    if (pread(fd, ph, eh.e_phnum * sizeof(Elf64_Phdr), eh.e_phoff) !=
        (ssize_t)(eh.e_phnum * sizeof(Elf64_Phdr))) { free(ph); close(fd); return -ENOEXEC; }

    c->map_top = 0x0000600000000000ULL;
    uint64_t map_base = (eh.e_type == ET_DYN) ? 0x40000000ULL : 0;
    uint8_t *main_mem = NULL;
    uint64_t main_span = 0;
    uint64_t main_addr = elf_image(fd, &eh, ph, map_base, c, 0, &main_mem, &main_span);
    c->mem = main_mem; c->base = main_addr; c->size = main_span;
    uint64_t main_entry = map_base + eh.e_entry;
    uint64_t at_phdr = main_addr + eh.e_phoff;
    uint64_t at_base = 0;
    uint64_t rip = main_entry;
    uint64_t interp_base = 0;

    const char *interp = NULL;
    for (int i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type != PT_INTERP) continue;
        char name[PATH_MAX];
        if (ph[i].p_filesz >= sizeof(name)) { free(ph); close(fd); return -ENOEXEC; }
        ssize_t n = pread(fd, name, ph[i].p_filesz, ph[i].p_offset);
        if (n != (ssize_t)ph[i].p_filesz) { free(ph); close(fd); return -ENOEXEC; }
        name[ph[i].p_filesz] = 0;
        interp = strdup(name);
        break;
    }
    if (interp) {
        char host[PATH_MAX];
        if (interp[0] == '/') snprintf(host, sizeof(host), "%s%s", c->root, interp);
        else snprintf(host, sizeof(host), "%s", interp);
        int ifd = open(host, O_RDONLY);
        if (ifd < 0) { int e = -errno; free((void *)interp); free(ph); close(fd); return e; }
        Elf64_Ehdr ie;
        if (pread(ifd, &ie, sizeof(ie), 0) != (ssize_t)sizeof(ie)) { close(ifd); free((void *)interp); free(ph); close(fd); return -ENOEXEC; }
        Elf64_Phdr *iph = calloc(ie.e_phnum, sizeof(Elf64_Phdr));
        if (!iph) { close(ifd); free((void *)interp); free(ph); close(fd); return -ENOMEM; }
        if (pread(ifd, iph, ie.e_phnum * sizeof(Elf64_Phdr), ie.e_phoff) !=
            (ssize_t)(ie.e_phnum * sizeof(Elf64_Phdr))) { free(iph); close(ifd); free((void *)interp); free(ph); close(fd); return -ENOEXEC; }
        interp_base = 0x70000000ULL;
        uint8_t *imem = NULL;
        uint64_t ispan = 0;
        elf_image(ifd, &ie, iph, interp_base, c, 1, &imem, &ispan);
        at_base = interp_base;
        rip = interp_base + ie.e_entry;
        close(ifd);
        free(iph);
        free((void *)interp);
    }
    close(fd);
    free(ph);

    c->img_entry = main_entry;
    c->img_base = map_base;
    c->img_ibase = interp_base;
    c->img_fix_pending = 1;

    c->heap_size = 256 << 20;   /* reserved lazily; guest brk can grow into it */
    c->heap_base = 0x10000000ULL;
    c->heap = mmap(NULL, c->heap_size, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (c->heap == MAP_FAILED) return -ENOMEM;
    c->heap_cur = c->heap_base;
    c->rip = rip;
    build_stack(c, argc, argv, envp, &eh, main_entry, at_phdr, at_base);
    return 0;
}

static task *task_of(cpu *c) {
    for (task *t = g_tasks; t; t = t->next)
        if (&t->c == c) return t;
    return NULL;
}

static void task_zombie(task *t, int status) {
    t->state = 2;
    t->status = status;
    /* A zombie keeps no descriptors: otherwise a dead child would hold the
     * pipe write end and the reader would never see EOF. */
    for (int i = 0; i < 16; i++) {
        if (t->c.fds[i] >= 0) { close(t->c.fds[i]); t->c.fds[i] = -1; }
    }
    space_dispose(&t->c);
    for (task *p = g_tasks; p; p = p->next)
        if (p->state == 1 && p->pid == t->ppid) { p->state = 0; p->retry_syscall = 1; }
}

static int space_clone(cpu *dst, cpu *src) {
    cpu saved = *src;
    *dst = *src;
    dst->mem = NULL; dst->stack = NULL; dst->heap = NULL;
    dst->nvma = 0;
    if (src->mem && src->size) {
        dst->mem = mmap(NULL, src->size, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (dst->mem == MAP_FAILED) { *dst = saved; return -ENOMEM; }
        memcpy(dst->mem, src->mem, src->size);
    }
    if (src->stack && src->stack_size) {
        dst->stack = mmap(NULL, src->stack_size, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (dst->stack == MAP_FAILED) { *dst = saved; return -ENOMEM; }
        memcpy(dst->stack, src->stack, src->stack_size);
    }
    if (src->heap && src->heap_size) {
        dst->heap = mmap(NULL, src->heap_size, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (dst->heap == MAP_FAILED) { *dst = saved; return -ENOMEM; }
        size_t used = (size_t)(src->heap_cur - src->heap_base);
        if (used > src->heap_size) used = src->heap_size;
        memcpy(dst->heap, src->heap, used);
    }
    for (int i = 0; i < src->nvma; i++) {
        guest_vma *v = &src->vmas[i];
        uint8_t *host = mmap(NULL, v->size, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (host == MAP_FAILED) return -ENOMEM;
        memcpy(host, v->host, v->size);
        dst->vmas[i] = *v;
        dst->vmas[i].host = host;
        dst->vmas[i].shared = 0;
    }
    dst->nvma = src->nvma;
    return 0;
}

int mk_task_fork(cpu *c) {
    task *parent = task_of(c);
    if (!parent) return -EINVAL;
    int n = 0;
    for (task *t = g_tasks; t; t = t->next) if (++n > 32) return -EAGAIN;
    task *t = calloc(1, sizeof(*t));
    if (!t) return -ENOMEM;
    if (space_clone(&t->c, c) != 0) { free(t); return -ENOMEM; }
    /* fork must give the child its own descriptor table: host fds copied by
     * number would otherwise be closed out from under the sibling. */
    for (int i = 0; i < 16; i++) {
        if (t->c.fds[i] < 0) continue;
        int nh = fcntl(t->c.fds[i], F_DUPFD_CLOEXEC, 0);
        if (nh >= 0) t->c.fds[i] = nh;
    }
    t->c.r[0] = 0;
    t->pid = ++g_last_pid;
    t->ppid = parent->pid;
    t->c.pid = t->pid;
    t->c.ppid = parent->pid;
    t->state = 0;
    t->next = g_tasks;
    g_tasks = t;
    c->r[0] = (uint64_t)t->pid;
    return 0;
}

int mk_task_exec(cpu *c, const char *hostpath, char **argv, char **envp) {
    task *t = task_of(c);
    if (!t) return -EINVAL;
    int argc = 0;
    while (argv && argv[argc]) argc++;
    /* Build the new image in a scratch cpu so a failed exec leaves the old
     * process untouched, exactly like Linux. */
    static cpu fresh;
    cpu saved = *c;
    memset(&fresh, 0, sizeof(fresh));
    memcpy(fresh.fds, c->fds, sizeof(c->fds));
    memcpy(fresh.fdpath, c->fdpath, sizeof(c->fdpath));
    snprintf(fresh.root, sizeof(fresh.root), "%s", c->root);
    snprintf(fresh.cwd, sizeof(fresh.cwd), "%s", c->cwd);
    fresh.pid = c->pid; fresh.ppid = c->ppid;
    int rc = space_load(&fresh, hostpath, argc, argv, envp);
    if (rc != 0) {
        if (fresh.mem) munmap(fresh.mem, fresh.size);
        if (fresh.stack) munmap(fresh.stack, fresh.stack_size);
        if (fresh.heap) munmap(fresh.heap, fresh.heap_size);
        for (int i = 0; i < fresh.nvma; i++) munmap(fresh.vmas[i].host, fresh.vmas[i].size);
        return rc;
    }
    space_dispose(c);
    *c = fresh;
    (void)saved;
    return 0;
}

int mk_task_wait(cpu *c, int pid, int *status) {
    task *parent = task_of(c);
    if (!parent) return -ECHILD;
    int found_any = 0;
    for (task *t = g_tasks; t; t = t->next) {
        if (t == parent || t->ppid != parent->pid) continue;
        found_any = 1;
        if (t->state != 2) continue;
        if (pid > 0 && t->pid != pid) continue;
        *status = t->status << 8;
        int rpid = t->pid;
        task **pp = &g_tasks;
        while (*pp && *pp != t) pp = &(*pp)->next;
        if (*pp) *pp = t->next;
        space_dispose(&t->c);
        free(t);
        return rpid;
    }
    if (!found_any) return -ECHILD;
    return 0;
}

int mk_task_block(cpu *c) {
    (void)c;
    return 2;
}

int mk_task_exit(cpu *c, int status) {
    task *t = task_of(c);
    if (t) task_zombie(t, status);
    return 1;
}

void mk_task_wake_all(void) {
    for (task *t = g_tasks; t; t = t->next)
        if (t->state == 1) { t->state = 0; t->retry_syscall = 1; }
}

int mk_task_should_retry(cpu *c) {
    task *t = task_of(c);
    return t && t->retry_syscall;
}

static task *sched_pick(void) {
    if (!g_tasks) return NULL;
    task *start = g_run ? g_run : g_tasks;
    task *t = start;
    for (;;) {
        if (t->state == 0) return t;
        t = t->next ? t->next : g_tasks;
        if (t == start) return NULL;
    }
}

static int sched_run(void) {
    int slices = 0;
    for (;;) {
        task *t = sched_pick();
        if (!t) {
            /* nothing runnable: give host I/O a chance, then retry */
            mk_task_wake_all();
            t = sched_pick();
            if (!t) {
                int alive = 0;
                for (task *q = g_tasks; q; q = q->next) if (q->state != 2) alive++;
                if (!alive) break;
                usleep(1000);
                continue;
            }
        }
        g_run = t;
        int rc = t->retry_syscall ? (t->retry_syscall = 0, mk_syscall(&t->c))
                                  : step(&t->c);
        if (rc == 0) {
            if (++slices >= 20000) { slices = 0; if (g_run->next) g_run = g_run->next; }
            continue;
        }
        if (rc == 1) { task_zombie(t, t->c.exit_code); continue; }
        if (rc == 2) { t->state = 1; continue; }
        t->c.exit_code = rc;
        task_zombie(t, rc);
    }
    return g_tasks ? g_tasks->status : 0;
}


/* Resolve a host-side path whose absolute symlink targets are re-rooted at the
 * guest root. The kernel does this for every execve; the first image needs it
 * too, since /bin/sh is usually a symlink. */
static int resolve_guest_host(const char *root, const char *in, char *out, size_t cap) {
    char rem[PATH_MAX], cur[PATH_MAX];
    snprintf(rem, sizeof(rem), "%s", in);
    snprintf(cur, sizeof(cur), "%s", root);
    size_t rl = strlen(root);
    int depth = 0;
    char *p = rem;
    while (*p) {
        char comp[NAME_MAX + 1];
        size_t n = 0;
        while (*p == '/') p++;
        if (!*p) break;
        while (*p && *p != '/') { if (n < NAME_MAX) comp[n++] = *p; p++; }
        comp[n] = 0;
        if (!strcmp(comp, ".")) continue;
        if (!strcmp(comp, "..")) {
            char *sl = strrchr(cur, '/');
            if (sl && (size_t)(sl - cur) >= rl && sl != cur) *sl = 0;
            continue;
        }
        char host[PATH_MAX];
        if (snprintf(host, sizeof(host), "%s/%s", cur, comp) >= (int)sizeof(host)) return -1;
        struct stat st;
        if (lstat(host, &st) != 0) {
            if (snprintf(out, cap, "%s", host) >= (int)cap) return -1;
            return 0;
        }
        if (S_ISLNK(st.st_mode)) {
            char tgt[PATH_MAX];
            ssize_t tl = readlink(host, tgt, sizeof(tgt) - 1);
            if (tl < 0) return -1;
            tgt[tl] = 0;
            if (++depth > 40) return -1;
            char rest[PATH_MAX];
            snprintf(rest, sizeof(rest), "%s", p);
            if (tgt[0] == '/') snprintf(cur, sizeof(cur), "%s", root);
            if (snprintf(rem, sizeof(rem), "%s%s", tgt, rest) >= (int)sizeof(rem)) return -1;
            p = rem;
            continue;
        }
        snprintf(cur, sizeof(cur), "%s", host);
    }
    if (snprintf(out, cap, "%s", cur) >= (int)cap) return -1;
    return 0;
}

static void load(const char *path, int argc, char **argv) {
    extern char **environ;
    task *t = calloc(1, sizeof(*t));
    if (!t) die("oom");
    cpu *c = &t->c;
    for (int i = 0; i < 16; i++) { c->fds[i] = -1; c->fdpath[i][0] = 0; }
    c->fds[0] = 0; c->fds[1] = 1; c->fds[2] = 2;
    const char *root = getenv("MOTOKO_GUEST_ROOT");
    snprintf(c->root, sizeof(c->root), "%s", root && *root ? root : "/tmp/motoko-guest-root");
    size_t root_len = strlen(c->root);
    if (root_len > 1 && c->root[root_len - 1] == '/') c->root[root_len - 1] = 0;
    char real_root[PATH_MAX];
    if (realpath(c->root, real_root) != NULL) snprintf(c->root, sizeof(c->root), "%s", real_root);
    {
        const char *cwd = getenv("MOTOKO_GUEST_CWD");
        snprintf(c->cwd, sizeof(c->cwd), "%s", cwd && cwd[0] == '/' ? cwd : "/");
    }
    t->pid = 1; t->ppid = 0; t->state = 0;
    c->umask = 022;
    c->pid = 1; c->ppid = 0;
    int rc = space_load(c, path, argc, argv, environ);
    if (rc != 0) { fprintf(stderr, "mk: cannot load %s (%d)\n", path, rc); _exit(127); }
    g_tasks = t;
    int st = sched_run();
    if (getenv("MINI_RING")) ring_dump();
    if (getenv("MOTOKO_KERNEL_VERBOSE"))
        fprintf(stderr, "mk: guest exited %d\n", st >> 8);
    _exit(st >> 8);
}

#ifndef MOTOKO_ENGINE_ONLY
int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: mini <static-x86_64-elf> [args...]\n");
        return 2;
    }
    /* argv[1] is a guest path: resolve it inside the guest root, so the shell
     * can be launched as "/bin/sh" without the caller knowing the host path. */
    const char *groot = getenv("MOTOKO_GUEST_ROOT");
    char hostpath[PATH_MAX];
    if (argv[1][0] == '/' && groot && *groot) {
        size_t rl = strlen(groot);
        while (rl > 1 && groot[rl - 1] == '/') rl--;
        snprintf(hostpath, sizeof(hostpath), "%.*s%s", (int)rl, groot, argv[1]);
    } else {
        snprintf(hostpath, sizeof(hostpath), "%s", argv[1]);
    }
    /* binfmt_script for the very first image: a "#!" file re-execs with its
     * interpreter, exactly as the kernel would for any later execve. */
    {
        char resolved[PATH_MAX];
        if (groot && *groot && argv[1][0] == '/' &&
            resolve_guest_host(groot, argv[1], resolved, sizeof(resolved)) == 0)
            snprintf(hostpath, sizeof(hostpath), "%s", resolved);
        int sfd = open(hostpath, O_RDONLY);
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
                char *sp = ip;
                while (*sp && *sp != ' ' && *sp != '\t') sp++;
                char opt[PATH_MAX];
                opt[0] = 0;
                if (*sp) {
                    *sp++ = 0;
                    while (*sp == ' ' || *sp == '\t') sp++;
                    snprintf(opt, sizeof(opt), "%s", sp);
                }
                static char *nav[80];
                static char ibuf[PATH_MAX];
                snprintf(ibuf, sizeof(ibuf), "%s", ip);
                int k = 0;
                nav[k++] = ibuf;
                if (opt[0]) nav[k++] = opt;
                nav[k++] = argv[1];
                for (int i = 2; i < argc && k < 78; i++) nav[k++] = argv[i];
                nav[k] = NULL;
                char ihost[PATH_MAX];
                if (ibuf[0] == '/' && groot && *groot) {
                    size_t rl = strlen(groot);
                    while (rl > 1 && groot[rl - 1] == '/') rl--;
                    snprintf(ihost, sizeof(ihost), "%.*s%s", (int)rl, groot, ibuf);
                } else {
                    snprintf(ihost, sizeof(ihost), "%s", ibuf);
                }
                load(ihost, k, nav);
            }
        }
    }
    load(hostpath, argc - 1, argv + 1);
    return 127;
}
#endif
