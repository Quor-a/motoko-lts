/*
 * mmtrace — development-only syscall tracer for mmk guest programs.
 *
 * This is not part of the Motoko runtime and is not installed in the rootfs.
 * It runs `mmk <guest>` under ptrace so we can inventory the syscalls a static
 * guest actually reaches before designing the user-space syscall layer.
 *
 * Linux x86_64 only. Android's app process may deny ptrace; this tool is for
 * the build host.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/types.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *sys_name(unsigned long n) {
    switch (n) {
    case 0: return "read";
    case 1: return "write";
    case 2: return "open";
    case 3: return "close";
    case 5: return "fstat";
    case 9: return "mmap";
    case 10: return "mprotect";
    case 11: return "munmap";
    case 12: return "brk";
    case 16: return "ioctl";
    case 17: return "pread64";
    case 21: return "access";
    case 24: return "sched_yield";
    case 39: return "getpid";
    case 56: return "clone";
    case 57: return "fork";
    case 58: return "vfork";
    case 59: return "execve";
    case 60: return "exit";
    case 61: return "wait4";
    case 62: return "kill";
    case 63: return "uname";
    case 72: return "fcntl";
    case 80: return "chdir";
    case 89: return "readlink";
    case 102: return "getuid";
    case 107: return "geteuid";
    case 108: return "getgid";
    case 109: return "getegid";
    case 158: return "arch_prctl";
    case 186: return "gettid";
    case 202: return "futex";
    case 218: return "set_tid_address";
    case 231: return "exit_group";
    case 257: return "openat";
    case 262: return "newfstatat";
    case 273: return "set_robust_list";
    case 302: return "prlimit64";
    case 318: return "getrandom";
    case 322: return "execveat";
    case 334: return "rseq";
    default: return NULL;
    }
}

static void print_syscall(pid_t pid, int entering) {
    struct user_regs_struct r;
    if (ptrace(PTRACE_GETREGS, pid, NULL, &r) != 0) return;
    if (entering) {
        const char *name = sys_name(r.orig_rax);
        fprintf(stderr, "[%d] %s(%llu) a0=%#llx a1=%#llx a2=%#llx\n",
                pid, name ? name : "syscall", (unsigned long long)r.orig_rax,
                (unsigned long long)r.rdi, (unsigned long long)r.rsi,
                (unsigned long long)r.rdx);
    } else {
        fprintf(stderr, "[%d]   -> %lld\n", pid, (long long)r.rax);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: mmtrace <guest-elf> [args...]\n");
        return 2;
    }
    pid_t child = fork();
    if (child < 0) { perror("fork"); return 127; }
    if (child == 0) {
        if (ptrace(PTRACE_TRACEME, 0, NULL, NULL) != 0) {
            perror("PTRACE_TRACEME");
            _exit(127);
        }
        char **args = calloc((size_t)argc + 1, sizeof(char *));
        if (!args) _exit(127);
        args[0] = (char *)"./mmk";
        for (int i = 1; i < argc; i++) args[i] = argv[i];
        execv("./mmk", args);
        perror("execv ./mmk");
        _exit(127);
    }

    int status;
    if (waitpid(child, &status, 0) != child || !WIFSTOPPED(status)) {
        fprintf(stderr, "child did not stop for ptrace\n");
        return 127;
    }
    ptrace(PTRACE_SETOPTIONS, child, NULL,
           (void *)(PTRACE_O_TRACESYSGOOD | PTRACE_O_EXITKILL |
                    PTRACE_O_TRACEFORK | PTRACE_O_TRACEVFORK | PTRACE_O_TRACECLONE));
    ptrace(PTRACE_SYSCALL, child, NULL, NULL);

    int entering = 1;
    while (1) {
        pid_t p = waitpid(-1, &status, 0);
        if (p < 0) {
            if (errno == EINTR) continue;
            perror("waitpid");
            return 127;
        }
        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            if (p == child) {
                if (WIFEXITED(status)) return WEXITSTATUS(status);
                return 128 + WTERMSIG(status);
            }
            continue;
        }
        if (!WIFSTOPPED(status)) continue;
        int sig = WSTOPSIG(status);
        if (sig == (SIGTRAP | 0x80)) {
            print_syscall(p, entering);
            entering = !entering;
        } else if (sig == SIGTRAP) {
            /* fork/clone/exec events: keep tracing the new task. */
        } else {
            /* Forward real signals to the guest by default. */
            ptrace(PTRACE_SYSCALL, p, NULL, (void *)(long)sig);
            continue;
        }
        ptrace(PTRACE_SYSCALL, p, NULL, NULL);
    }
}
