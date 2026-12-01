/* openat2 with a minimal open_how; static-musl gate. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

struct open_how { uint64_t flags, mode, resolve; };

int main(void) {
    struct open_how how = { .flags = O_RDONLY, .mode = 0, .resolve = 0 };
    long fd = syscall(437, AT_FDCWD, "/hello.txt", &how, sizeof(how));
    if (fd < 0) { write(2, "openat2 failed\n", 15); return 2; }
    char buf[64];
    ssize_t n = read((int)fd, buf, sizeof(buf));
    if (n <= 0) { write(2, "read failed\n", 12); return 3; }
    write(1, buf, (size_t)n);
    close((int)fd);

    struct open_how bad = { .flags = O_RDONLY, .resolve = 0x40 }; /* unknown bit */
    if (syscall(437, AT_FDCWD, "/hello.txt", &bad, sizeof(bad)) >= 0) {
        write(2, "resolve accepted\n", 17); return 4;
    }
    return 0;
}
