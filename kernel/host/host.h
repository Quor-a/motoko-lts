#ifndef MOTOKO_HOST_H
#define MOTOKO_HOST_H

#include <stddef.h>

/* The host boundary is deliberately small and C-only.
 *
 * A guest may ask the host for information the kernel should not invent:
 * wall-clock time, entropy, and Android framework state.  The default
 * libc provider is enough for build-host tests; an Android embedder
 * registers a JNI-backed provider with mk_host_set_ops().
 *
 * No operation accepts a host path.  Host state is returned as text, not
 * as a file descriptor or a host pointer.
 */

enum mk_host_op {
    MK_HOST_INFO = 0,       /* key=value\n: sysname, release, machine, uid */
    MK_HOST_CLOCK = 1,      /* realtime_ns=... monotonic_ns=... */
    MK_HOST_RANDOM = 2,     /* request: byte count, response: hex */
    MK_HOST_ANDROID = 3,    /* request: action[:query], response: text */
};

/* Return the number of bytes written to out (>= 0), or a negative errno.
 * Implementations must never write outside [out, out+cap). */
typedef int (*mk_host_call_fn)(void *ctx, int op, const char *request,
                               char *out, size_t cap);

typedef struct mk_host_ops {
    mk_host_call_fn call;
    void *ctx;
} mk_host_ops;

/* Install an embedder provider.  Passing NULL restores the libc provider.
 * The provider remains owned by the caller and must outlive its use. */
void mk_host_set_ops(const mk_host_ops *ops);

/* Dispatch one host request.  Thread-safe only if the installed provider is. */
int mk_host_call(int op, const char *request, char *out, size_t cap);

#endif
