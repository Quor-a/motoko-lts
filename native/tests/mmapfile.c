/* Private file mmap gate: no COW/writeback, just a read-only view. */
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

int main(void) {
    int fd = open("/hello.txt", O_RDONLY);
    if (fd < 0) { write(2, "open failed\n", 12); return 2; }
    char *p = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (p == MAP_FAILED) { write(2, "mmap failed\n", 12); return 3; }
    write(1, p, strlen(p));
    munmap(p, 4096);
    return 0;
}
