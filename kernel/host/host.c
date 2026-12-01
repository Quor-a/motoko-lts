#define _GNU_SOURCE
#include "host.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

static const mk_host_ops *g_ops;

void mk_host_set_ops(const mk_host_ops *ops) { g_ops = ops; }

static int libc_info(char *out, size_t cap) {
    struct utsname u;
    if (uname(&u) < 0) return -errno;
    int n = snprintf(out, cap,
                     "sysname=%s\nnodename=%s\nrelease=%s\nmachine=%s\nuid=%d\n",
                     u.sysname, u.nodename, u.release, u.machine, (int)getuid());
    if (n < 0) return -EIO;
    if ((size_t)n >= cap) return -EMSGSIZE;
    return n;
}

static int libc_clock(char *out, size_t cap) {
    struct timespec rt, mono;
    if (clock_gettime(CLOCK_REALTIME, &rt) < 0) return -errno;
    if (clock_gettime(CLOCK_MONOTONIC, &mono) < 0) return -errno;
    int n = snprintf(out, cap, "realtime_ns=%lld\nmonotonic_ns=%lld\n",
                     (long long)rt.tv_sec * 1000000000LL + rt.tv_nsec,
                     (long long)mono.tv_sec * 1000000000LL + mono.tv_nsec);
    if (n < 0) return -EIO;
    if ((size_t)n >= cap) return -EMSGSIZE;
    return n;
}

static int libc_random(const char *request, char *out, size_t cap) {
    long want = 32;
    if (request && *request) {
        char *end = NULL;
        want = strtol(request, &end, 10);
        if (end == request || want <= 0) return -EINVAL;
    }
    if (want > 64) want = 64;
    if ((size_t)want * 2 + 1 > cap) return -EMSGSIZE;
    unsigned char bytes[64];
#if defined(__ANDROID__)
    long got = syscall(__NR_getrandom, bytes, (size_t)want, 0);
    if (got < 0) return -errno;
#else
    ssize_t got = getrandom(bytes, (size_t)want, 0);
    if (got < 0) return -errno;
#endif
    for (ssize_t i = 0; i < got; i++) {
        out[i * 2] = (char)('0' + ((bytes[i] >> 4) & 15));
        out[i * 2 + 1] = (char)('0' + (bytes[i] & 15));
        if (out[i * 2] > '9') out[i * 2] = (char)(out[i * 2] - '0' - 10 + 'a');
        if (out[i * 2 + 1] > '9') out[i * 2 + 1] = (char)(out[i * 2 + 1] - '0' - 10 + 'a');
    }
    out[got * 2] = '\n';
    out[got * 2 + 1] = 0;
    return (int)(got * 2 + 1);
}

static int libc_call(void *ctx, int op, const char *request, char *out, size_t cap) {
    (void)ctx;
    if (!out || cap == 0) return -EINVAL;
    switch (op) {
        case MK_HOST_INFO: return libc_info(out, cap);
        case MK_HOST_CLOCK: return libc_clock(out, cap);
        case MK_HOST_RANDOM: return libc_random(request, out, cap);
        case MK_HOST_ANDROID: return -ENOSYS;
        default: return -EINVAL;
    }
}

int mk_host_call(int op, const char *request, char *out, size_t cap) {
    if (g_ops && g_ops->call) return g_ops->call(g_ops->ctx, op, request, out, cap);
    return libc_call(NULL, op, request, out, cap);
}
