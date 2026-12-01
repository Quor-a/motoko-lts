/*
 * MoKernel (mmk) — a minimal, original user-space ELF cell runner.
 *
 * It does not replace the Android/Linux kernel and does not need root. It loads a
 * static ELF64 executable into this process, builds a Linux-shaped initial stack,
 * and jumps to its entry point on the real CPU. Dynamic/glibc binaries are routed
 * through `motoko compat glibc run` instead.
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
#include <sys/types.h>
#include <unistd.h>

extern void mmk_enter(void *sp, void *entry);

static void die(const char *msg) {
    fprintf(stderr, "mmk: %s\n", msg);
    _exit(127);
}

static long page_size(void) {
    long p = sysconf(_SC_PAGESIZE);
    return p > 0 ? p : 4096;
}

static void *xmap(void *addr, size_t len, int prot, int flags) {
    void *p = mmap(addr, len, prot, flags, -1, 0);
    if (p == MAP_FAILED) die("mmap failed");
    return p;
}

typedef struct {
    int fd;
    Elf64_Ehdr eh;
    Elf64_Phdr *ph;
    uintptr_t bias;
    uintptr_t entry;
    uintptr_t phdr;
    uintptr_t minv;
    uintptr_t maxv;
} image;

static void read_all(int fd, void *buf, size_t n, off_t off) {
    char *p = buf;
    while (n) {
        ssize_t r = pread(fd, p, n, off);
        if (r <= 0) die("short read");
        p += r; n -= (size_t)r; off += r;
    }
}


#ifndef DT_RELR
#define DT_RELR 36
#endif
#ifndef DT_RELRSZ
#define DT_RELRSZ 35
#endif
#define R_X86_64_RELATIVE 8
#define R_X86_64_IRELATIVE 37
#define R_AARCH64_RELATIVE 1027
#define R_AARCH64_IRELATIVE 1032

static void reloc_one(uintptr_t *loc, uintptr_t value) {
    *loc = value;
}

static void apply_rela(image *im, uintptr_t addr, size_t size) {
    Elf64_Rela *r = (Elf64_Rela *)addr;
    size_t n = size / sizeof(Elf64_Rela);
    for (size_t i = 0; i < n; i++) {
        uintptr_t at = im->bias + (uintptr_t)r[i].r_offset;
        uintptr_t type = (uintptr_t)ELF64_R_TYPE(r[i].r_info);
#if defined(__x86_64__)
        if (type == R_X86_64_RELATIVE) {
            reloc_one((uintptr_t *)at, im->bias + (uintptr_t)r[i].r_addend);
        } else if (type == R_X86_64_IRELATIVE) {
            uintptr_t (*resolve)(void) = (uintptr_t (*)(void))(im->bias + (uintptr_t)r[i].r_addend);
            reloc_one((uintptr_t *)at, resolve());
        }
#elif defined(__aarch64__)
        if (type == R_AARCH64_RELATIVE) {
            reloc_one((uintptr_t *)at, im->bias + (uintptr_t)r[i].r_addend);
        } else if (type == R_AARCH64_IRELATIVE) {
            uintptr_t (*resolve)(void) = (uintptr_t (*)(void))(im->bias + (uintptr_t)r[i].r_addend);
            reloc_one((uintptr_t *)at, resolve());
        }
#endif
    }
}

static void apply_relr(image *im, uintptr_t addr, size_t size) {
    uintptr_t *r = (uintptr_t *)addr;
    size_t n = size / sizeof(uintptr_t);
    uintptr_t where = 0;
    for (size_t i = 0; i < n; i++) {
        uintptr_t e = r[i];
        if ((e & 1) == 0) {
            where = im->bias + e;
            reloc_one((uintptr_t *)where, im->bias + *(uintptr_t *)where);
        } else {
            for (size_t b = 0; b < (sizeof(uintptr_t) * 8) - 1; b++) {
                if (e & ((uintptr_t)1 << (b + 1)))
                    reloc_one((uintptr_t *)(where + b * sizeof(uintptr_t)),
                              im->bias + *(uintptr_t *)(where + b * sizeof(uintptr_t)));
            }
            where += (sizeof(uintptr_t) * 8 - 1) * sizeof(uintptr_t);
        }
    }
}

static void apply_dynamic(image *im) {
    if (im->eh.e_type != ET_DYN) return;
    for (int i = 0; i < im->eh.e_phnum; i++) {
        Elf64_Phdr *p = &im->ph[i];
        if (p->p_type != PT_DYNAMIC) continue;
        Elf64_Dyn *d = (Elf64_Dyn *)(im->bias + p->p_vaddr);
        uintptr_t rela = 0, relasz = 0, relr = 0, relrsz = 0, jmprel = 0, pltrelsz = 0;
        for (; d->d_tag != DT_NULL; d++) {
            if (d->d_tag == DT_RELA) rela = im->bias + (uintptr_t)d->d_un.d_ptr;
            else if (d->d_tag == DT_RELASZ) relasz = (size_t)d->d_un.d_val;
            else if (d->d_tag == DT_RELR) relr = im->bias + (uintptr_t)d->d_un.d_ptr;
            else if (d->d_tag == DT_RELRSZ) relrsz = (size_t)d->d_un.d_val;
            else if (d->d_tag == DT_JMPREL) jmprel = im->bias + (uintptr_t)d->d_un.d_ptr;
            else if (d->d_tag == DT_PLTRELSZ) pltrelsz = (size_t)d->d_un.d_val;
        }
        if (getenv("MMK_DEBUG")) fprintf(stderr, "dyn: rela=%p sz=%zu jmprel=%p plt=%zu relr=%p rsz=%zu\n", (void*)rela, relasz, (void*)jmprel, pltrelsz, (void*)relr, relrsz);
        if (rela && relasz) apply_rela(im, rela, relasz);
        if (jmprel && pltrelsz) apply_rela(im, jmprel, pltrelsz);
        if (relr && relrsz) apply_relr(im, relr, relrsz);
    }
}

static void load_image(image *im) {
    long ps = page_size();
    uintptr_t lo = UINTPTR_MAX, hi = 0;
    for (int i = 0; i < im->eh.e_phnum; i++) {
        Elf64_Phdr *p = &im->ph[i];
        if (p->p_type != PT_LOAD) continue;
        uintptr_t a = p->p_vaddr & ~(uintptr_t)(ps - 1);
        uintptr_t b = (p->p_vaddr + p->p_memsz + ps - 1) & ~(uintptr_t)(ps - 1);
        if (a < lo) lo = a;
        if (b > hi) hi = b;
    }
    if (hi <= lo) die("ELF has no loadable segments");
    im->minv = lo; im->maxv = hi;
    size_t span = (size_t)(hi - lo);
    if (im->eh.e_type == ET_DYN) {
        void *hint = xmap(NULL, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE);
        im->bias = (uintptr_t)hint - lo;
    } else if (im->eh.e_type == ET_EXEC) {
        /* ET_EXEC is position-dependent; reserve the exact image range. */
        xmap((void *)lo, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE);
        im->bias = 0;
    } else {
        die("not an executable ELF");
    }
    for (int i = 0; i < im->eh.e_phnum; i++) {
        Elf64_Phdr *p = &im->ph[i];
        if (p->p_type == PT_INTERP) die("dynamic ELF: use 'motoko compat glibc run'");
        if (p->p_type != PT_LOAD) continue;
        uintptr_t start = im->bias + (p->p_vaddr & ~(uintptr_t)(ps - 1));
        size_t delta = (size_t)(p->p_vaddr & (ps - 1));
        size_t filesz = (size_t)p->p_filesz + delta;
        size_t memsz = (size_t)p->p_memsz + delta;
        void *m = xmap((void *)start, memsz, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED);
        if (p->p_filesz) read_all(im->fd, (char *)m + delta, (size_t)p->p_filesz, (off_t)p->p_offset);
        size_t data_end = delta + (size_t)p->p_filesz;
        if (memsz > data_end) memset((char *)m + data_end, 0, memsz - data_end);
        int prot = 0;
        if (p->p_flags & PF_R) prot |= PROT_READ;
        if (p->p_flags & PF_W) prot |= PROT_WRITE;
        if (p->p_flags & PF_X) prot |= PROT_EXEC;
        if (mprotect(m, memsz, prot) != 0) die("mprotect failed");
    }
    im->entry = im->bias + im->eh.e_entry;
    im->phdr = (im->eh.e_type == ET_EXEC ? im->minv : im->bias) + im->eh.e_phoff;
    apply_dynamic(im);
}

static uintptr_t put_str(uintptr_t sp, const char *s) {
    size_t n = strlen(s) + 1;
    sp -= n;
    memcpy((void *)sp, s, n);
    return sp;
}

static void run_image(image *im, int argc, char **argv) {
    long ps = page_size();
    size_t stack_sz = 1024 * 1024;
    char *stk = xmap(NULL, stack_sz, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS);
    uintptr_t top = ((uintptr_t)stk + stack_sz) & ~(uintptr_t)15;
    /* Strings live off-stack; only pointers/auxv are laid out on the stack. */
    #if defined(__x86_64__)
    const char *platform = "x86_64";
#else
    const char *platform = "aarch64";
#endif
    const char *execfn = argv[0];
    char *path_copy = strdup(argv[0]);
    char *platform_copy = strdup(platform);
    (void)path_copy; (void)platform_copy;

    int envc = 0;
    extern char **environ;
    while (environ && environ[envc]) envc++;
    int auxc = 0;
    uintptr_t auxp[64];
    #define AUX(k,v) do { auxp[auxc++] = (uintptr_t)(k); auxp[auxc++] = (uintptr_t)(v); } while (0)
    static unsigned char random_bytes[16];
    memset(random_bytes, 0x4d, sizeof(random_bytes));
    uintptr_t random = (uintptr_t)random_bytes;
    AUX(AT_PHDR, im->phdr);
    AUX(AT_PHENT, sizeof(Elf64_Phdr));
    AUX(AT_PHNUM, im->eh.e_phnum);
    AUX(AT_PAGESZ, ps);
    AUX(AT_BASE, 0);
    AUX(AT_FLAGS, 0);
    AUX(AT_ENTRY, im->entry);
    AUX(AT_UID, getuid());
    AUX(AT_EUID, geteuid());
    AUX(AT_GID, getgid());
    AUX(AT_EGID, getegid());
    AUX(AT_SECURE, 0);
    AUX(AT_RANDOM, random);
    AUX(AT_EXECFN, execfn);
    AUX(AT_PLATFORM, platform);
    AUX(AT_HWCAP, 0);
    AUX(AT_CLKTCK, 100);
    AUX(AT_NULL, 0);

    /* Make argc land on a 16-byte-aligned stack. */
    size_t slots = 1 + (size_t)argc + 1 + (size_t)envc + 1 + (size_t)auxc;
    uintptr_t sp = top - (slots * sizeof(uintptr_t));
    sp &= ~(uintptr_t)15;

    uintptr_t *q = (uintptr_t *)sp;
    *q++ = (uintptr_t)argc;
    for (int i = 0; i < argc; i++) *q++ = (uintptr_t)argv[i];
    *q++ = 0;
    for (int i = 0; i < envc; i++) *q++ = (uintptr_t)environ[i];
    *q++ = 0;
    for (int i = 0; i < auxc; i++) *q++ = auxp[i];
    /* The vectors may not fill the aligned area; remaining words stay below argc. */

    if (getenv("MMK_DEBUG")) {
        fprintf(stderr, "mmk: entry=%p sp=%p bias=%p phdr=%p slots=%zu auxc=%d random=%p\n",
                (void*)im->entry, (void*)sp, (void*)im->bias, (void*)im->phdr, slots, auxc, (void*)random);
        for (int i = 0; i < auxc; i += 2)
            fprintf(stderr, "  aux[%d] %lu = 0x%lx\n", i, (unsigned long)auxp[i], (unsigned long)auxp[i+1]);
        fprintf(stderr, "  stack argc=%lu argv0=%p env0=%p\n", (unsigned long)((uintptr_t*)sp)[0], (void*)((uintptr_t*)sp)[1], (void*)((uintptr_t*)sp)[2+argc]);
    }
    mmk_enter((void *)sp, (void *)im->entry);
    _exit(127);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "使用：mmk <静态 ELF64 程序> [参数...]\n");
        return 2;
    }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) { perror("mmk: open"); return 127; }
    image im; memset(&im, 0, sizeof(im)); im.fd = fd;
    read_all(fd, &im.eh, sizeof(im.eh), 0);
    if (im.eh.e_ident[EI_CLASS] != ELFCLASS64) die("not ELF64");
#if defined(__x86_64__)
    if (im.eh.e_machine != EM_X86_64) die("ELF is not x86_64");
#elif defined(__aarch64__)
    if (im.eh.e_machine != EM_AARCH64) die("ELF is not aarch64");
#else
    die("unsupported mmk architecture");
#endif
    if (im.eh.e_phentsize != sizeof(Elf64_Phdr) || im.eh.e_phnum == 0) die("bad program headers");
    im.ph = calloc(im.eh.e_phnum, sizeof(Elf64_Phdr));
    if (!im.ph) die("out of memory");
    read_all(fd, im.ph, (size_t)im.eh.e_phnum * sizeof(Elf64_Phdr), (off_t)im.eh.e_phoff);
    load_image(&im);
    run_image(&im, argc - 1, argv + 1);
    return 127;
}
