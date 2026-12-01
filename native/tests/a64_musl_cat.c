/* Static AArch64 musl open/read/write path gate. */
#include <fcntl.h>
#include <unistd.h>

int main(void) {
    char buf[64];
    int fd = open("/hello.txt", O_RDONLY);
    if (fd < 0) return 2;
    int n = read(fd, buf, sizeof(buf));
    if (n <= 0) return 3;
    write(1, buf, (unsigned)n);
    close(fd);
    return 0;
}
