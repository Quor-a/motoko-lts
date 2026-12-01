/*
 * MoKernel M0: an original, same-architecture user-space syscall kernel.
 *
 * This is intentionally not a VM: the guest ELF executes on the host CPU, and
 * the kernel intercepts its syscalls with ptrace. File I/O is resolved through
 * a private guest root; other calls are currently passed through. It is a
 * bring-up gate, not yet a security boundary or a replacement for Android's
 * kernel.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef PTRACE_O_TRACESYSGOOD
#define PTRACE_O_TRACESYSGOOD 1
#endif

#define MAX_OPEN 32
#define GUEST_FD_BASE 100

typedef struct {
    int used;
    int gfd;
    int hfd;
    char guest_path[PATH_MAX];
} open_file;

static open_file files[MAX_OPEN];
static char guest_root[PATH_MAX];
static char guest_cwd[PATH_MAX] = "/";

static void die(const char *msg) {
    fprintf(stderr, "mkernel: %s\n", msg);
    _exit(127);
}

static int child_mem(pid_t pid, uint64_t addr, void *buf, size_t len, int write) {
    uint8_t *p = buf;
    while (len) {
        uintptr_t aligned = (uintptr_t)addr & ~(uintptr_t)7;
        size_t off = (size_t)((uintptr_t)addr - aligned);
        errno = 0;
        long word = ptrace(PTRACE_PEEKDATA, pid, (void *)aligned, 0);
        if (errno != 0) return -1;
        size_t n = 8 - off;
        if (n > len) n = len;
        if (write) {
            memcpy((uint8_t *)&word + off, p, n);
            if (ptrace(PTRACE_POKEDATA, pid, (void *)aligned, (void *)word) != 0) return -1;
        } else {
            memcpy(p, (uint8_t *)&word + off, n);
        }
        p += n; addr += n; len -= n;
    }
    return 0;
}

static int child_str(pid_t pid, uint64_t addr, char *out, size_t cap) {
    if (!addr || cap == 0) return -1;
    for (size_t i = 0; i < cap; i++) {
        if (child_mem(pid, addr + i, &out[i], 1, 0) != 0) {
            if (getenv("MK_TRACE")) fprintf(stderr, "  child_str fail at %llx: %s\n", (unsigned long long)(addr + i), strerror(errno));
            return -1;
        }
        if (out[i] == '\0') return 0;
    }
    out[cap - 1] = '\0';
    return -1;
}

static void normalize_guest(const char *in, char *out, size_t cap) {
    char tmp[PATH_MAX];
    size_t used = 0;
    if (!in || !*in) in = ".";
    if (in[0] != '/') {
        snprintf(tmp, sizeof(tmp), "%s/%s", guest_cwd, in);
    } else {
        snprintf(tmp, sizeof(tmp), "%s", in);
    }
    out[0] = '/'; used = 1;
    const char *p = tmp;
    while (*p) {
        while (*p == '/') p++;
        const char *q = p;
        while (*q && *q != '/') q++;
        size_t n = (size_t)(q - p);
        if (n == 0) break;
        if (n == 1 && p[0] == '.') { p = q; continue; }
        if (n == 2 && p[0] == '.' && p[1] == '.') {
            if (used > 1) {
                if (out[used - 1] == '/') used--;
                while (used > 1 && out[used - 1] != '/') used--;
            }
            p = q; continue;
        }
        if (used > 1) out[used++] = '/';
        if (used + n >= cap) break;
        memcpy(out + used, p, n); used += n;
        p = q;
    }
    out[used] = '\0';
}

static int guest_to_host(const char *guest, char *host, size_t cap) {
    char norm[PATH_MAX], candidate[PATH_MAX], resolved[PATH_MAX];
    char root[PATH_MAX];
    if (realpath(guest_root, root) == NULL) return -EACCES;
    normalize_guest(guest, norm, sizeof(norm));
    if (strcmp(norm, "/") == 0) snprintf(candidate, sizeof(candidate), "%s", root);
    else snprintf(candidate, sizeof(candidate), "%s%s", root, norm);
    if (realpath(candidate, resolved) == NULL) {
        /* O_CREAT targets may not exist yet: validate the parent. */
        char parent[PATH_MAX];
        snprintf(parent, sizeof(parent), "%s", candidate);
        char *slash = strrchr(parent, '/');
        if (!slash) return -EACCES;
        *slash = '\0';
        if (realpath(parent, resolved) == NULL) return -EACCES;
        snprintf(host, cap, "%s", candidate);
        return 0;
    }
    if (strncmp(resolved, root, strlen(root)) != 0) return -EACCES;
    if (resolved[strlen(root)] != '\0' && resolved[strlen(root)] != '/') return -EACCES;
    snprintf(host, cap, "%s", candidate);
    return 0;
}

static open_file *find_gfd(int gfd) {
    for (int i = 0; i < MAX_OPEN; i++) if (files[i].used && files[i].gfd == gfd) return &files[i];
    return NULL;
}

static int alloc_gfd(int hfd, const char *path) {
    for (int i = 0; i < MAX_OPEN; i++) {
        if (!files[i].used) {
            files[i].used = 1;
            files[i].gfd = GUEST_FD_BASE + i;
            files[i].hfd = hfd;
            snprintf(files[i].guest_path, sizeof(files[i].guest_path), "%s", path);
            return files[i].gfd;
        }
    }
    return -EMFILE;
}

static int guest_open(pid_t pid, uint64_t dirfd, uint64_t path_addr, uint64_t flags, uint64_t mode) {
    char guest[PATH_MAX], host[PATH_MAX];
    if (child_str(pid, path_addr, guest, sizeof(guest)) != 0) return -EFAULT;
    if (guest[0] != '/') {
        if ((int)dirfd == AT_FDCWD) {
            char joined[PATH_MAX];
            snprintf(joined, sizeof(joined), "%s/%s", guest_cwd, guest);
            snprintf(guest, sizeof(guest), "%s", joined);
        } else {
            open_file *of = find_gfd((int)dirfd);
            if (!of) return -EBADF;
            char joined[PATH_MAX];
            snprintf(joined, sizeof(joined), "%s/%s", of->guest_path, guest);
            snprintf(guest, sizeof(guest), "%s", joined);
        }
    }
    int e = guest_to_host(guest, host, sizeof(host));
    if (getenv("MK_TRACE")) fprintf(stderr, "  open guest=%s host=%s e=%d root=%s\n", guest, host, e, guest_root);
    if (e) return e;
    int hfd = open(host, (int)flags, (mode_t)mode);
    if (hfd < 0) return -errno;
    int gfd = alloc_gfd(hfd, guest);
    if (gfd < 0) { close(hfd); return gfd; }
    return gfd;
}

static long do_syscall(pid_t pid, struct user_regs_struct *r) {
    if (getenv("MK_TRACE"))
        fprintf(stderr, "[sys %llu] %llx %llx %llx %llx %llx %llx\n",
                (unsigned long long)r->orig_rax, (unsigned long long)r->rdi,
                (unsigned long long)r->rsi, (unsigned long long)r->rdx,
                (unsigned long long)r->r10, (unsigned long long)r->r8,
                (unsigned long long)r->r9);
    switch (r->orig_rax) {
    case 0: { /* read */
        int gfd = (int)r->rdi;
        open_file *of = find_gfd(gfd);
        int hfd = of ? of->hfd : gfd;
        if (hfd < 0) return -EBADF;
        uint8_t *buf = malloc((size_t)r->rdx);
        if (!buf) return -ENOMEM;
        ssize_t n = read(hfd, buf, (size_t)r->rdx);
        long ret = n < 0 ? -errno : (long)n;
        if (n > 0 && child_mem(pid, r->rsi, buf, (size_t)n, 1) != 0) ret = -EFAULT;
        free(buf);
        return ret;
    }
    case 1: { /* write */
        int gfd = (int)r->rdi;
        open_file *of = find_gfd(gfd);
        int hfd = of ? of->hfd : gfd;
        if (hfd < 0) return -EBADF;
        uint8_t *buf = malloc((size_t)r->rdx);
        if (!buf) return -ENOMEM;
        if (child_mem(pid, r->rsi, buf, (size_t)r->rdx, 0) != 0) { free(buf); return -EFAULT; }
        ssize_t n = write(hfd, buf, (size_t)r->rdx);
        long ret = n < 0 ? -errno : (long)n;
        free(buf);
        return ret;
    }
    case 3: { /* close */
        int gfd = (int)r->rdi;
        open_file *of = find_gfd(gfd);
        if (!of) return -EBADF;
        int hfd = of->hfd;
        of->used = 0;
        int e = close(hfd);
        return e < 0 ? -errno : 0;
    }
    case 257: return guest_open(pid, r->rdi, r->rsi, r->rdx, r->r10); /* openat */
    case 2: return guest_open(pid, AT_FDCWD, r->rdi, r->rsi, r->rdx);      /* open */
    case 5: { /* fstat */
        int gfd = (int)r->rdi;
        open_file *of = find_gfd(gfd);
        int hfd = of ? of->hfd : gfd;
        struct stat st;
        if (fstat(hfd, &st) != 0) return -errno;
        if (child_mem(pid, r->rsi, &st, sizeof(st), 1) != 0) return -EFAULT;
        return 0;
    }
    case 79: { /* getcwd */
        if (child_mem(pid, r->rdi, guest_cwd, strlen(guest_cwd) + 1, 1) != 0) return -EFAULT;
        return (long)strlen(guest_cwd);
    }
    case 80: { /* chdir */
        char guest[PATH_MAX];
        if (child_str(pid, r->rdi, guest, sizeof(guest)) != 0) return -EFAULT;
        normalize_guest(guest, guest_cwd, sizeof(guest_cwd));
        return 0;
    }
    default:
        return -1; /* pass through */
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <guest-elf> [args...]\n", argv[0]);
        return 2;
    }
    const char *root = getenv("MOTOKO_GUEST_ROOT");
    snprintf(guest_root, sizeof(guest_root), "%s", root && *root ? root : "/tmp/motoko-guest-root");
    char resolved_root[PATH_MAX];
    if (realpath(guest_root, resolved_root) == NULL) die("guest root missing");
    snprintf(guest_root, sizeof(guest_root), "%s", resolved_root);

    pid_t pid = fork();
    if (pid < 0) die("fork failed");
    if (pid == 0) {
        if (ptrace(PTRACE_TRACEME, 0, 0, 0) != 0) _exit(126);
        execv(argv[1], &argv[1]);
        _exit(127);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) die("wait failed");
    if (!WIFSTOPPED(status)) die("child did not stop");
    if (ptrace(PTRACE_SETOPTIONS, pid, 0, PTRACE_O_TRACESYSGOOD) != 0) die("setoptions failed");

    int entering = 1;
    int pending = 0;
    long pending_result = 0;
    for (;;) {
        if (ptrace(PTRACE_SYSCALL, pid, 0, 0) != 0) die("ptrace syscall failed");
        if (waitpid(pid, &status, 0) < 0) die("wait failed");
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
        if (!WIFSTOPPED(status)) continue;
        int sig = WSTOPSIG(status);
        if (sig != (SIGTRAP | 0x80)) continue;

        struct user_regs_struct regs;
        if (ptrace(PTRACE_GETREGS, pid, 0, &regs) != 0) die("getregs failed");
        if (entering) {
            pending_result = do_syscall(pid, &regs);
            pending = pending_result != -1;
            if (pending) {
                regs.orig_rax = (uint64_t)-1;
                if (ptrace(PTRACE_SETREGS, pid, 0, &regs) != 0) die("setregs failed");
            }
            entering = 0;
        } else {
            if (pending) {
                regs.rax = (uint64_t)pending_result;
                if (ptrace(PTRACE_SETREGS, pid, 0, &regs) != 0) die("setregs failed");
            }
            entering = 1;
            pending = 0;
        }
    }
}
