/* statx smoke: size/mode from the 256-byte statx buffer. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(void) {
    uint8_t sb[256];
    long r = syscall(332, AT_FDCWD, "/hello.txt", 0, 0x7ff, sb);
    if (r < 0) { write(2, "statx failed\n", 13); return 2; }
    uint64_t size;
    uint16_t mode;
    memcpy(&size, sb + 40, 8);
    memcpy(&mode, sb + 28, 2);
    if (size != strlen("hello from guest rootfs\n")) { write(2, "size bad\n", 9); return 3; }
    if ((mode & S_IFMT) != S_IFREG) { write(2, "mode bad\n", 9); return 4; }

    if (syscall(332, AT_FDCWD, "/outside/passwd", 0, 0x7ff, sb) >= 0) {
        write(2, "statx escape\n", 13); return 5;
    }
    write(1, "statx ok\n", 9);
    return 0;
}
