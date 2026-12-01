/* MAP_SHARED file mapping + msync gate. */
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

int main(void) {
    int fd = open("/shared.txt", O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) { write(2, "create failed\n", 14); return 2; }
    write(fd, "AAAA", 4);
    close(fd);

    fd = open("/shared.txt", O_RDWR);
    if (fd < 0) { write(2, "open failed\n", 12); return 3; }
    char *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) { write(2, "mmap failed\n", 12); return 4; }
    p[0] = 'B';
    if (msync(p, 4096, MS_SYNC) != 0) { write(2, "msync failed\n", 13); return 5; }
    munmap(p, 4096);

    fd = open("/shared.txt", O_RDONLY);
    if (fd < 0) { write(2, "reopen failed\n", 14); return 6; }
    char b[8] = {0};
    if (read(fd, b, 4) != 4) { write(2, "read failed\n", 12); return 7; }
    close(fd);
    if (memcmp(b, "BAAA", 4) != 0) { write(2, "shared bad\n", 11); return 8; }
    unlink("/shared.txt");
    write(1, "sharedmap ok\n", 13);
    return 0;
}
