/* Minimal static cat: open/read/write through the guest path layer. */
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc != 2) { write(2, "usage: cat FILE\n", 16); return 2; }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) { write(2, "cat: open failed\n", 17); return 3; }
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (write(1, buf, (size_t)n) != n) { close(fd); return 4; }
    }
    close(fd);
    return n < 0 ? 5 : 0;
}
