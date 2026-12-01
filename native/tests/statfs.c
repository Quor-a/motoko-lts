/* statfs and fstatfs buffer gate. */
#include <fcntl.h>
#include <sys/statfs.h>
#include <unistd.h>

int main(void) {
    struct statfs s;
    if (statfs("/hello.txt", &s) != 0) { write(2, "statfs failed\n", 14); return 2; }
    if (s.f_bsize == 0 || s.f_namelen == 0) { write(2, "statfs zero\n", 12); return 3; }
    int fd = open("/hello.txt", O_RDONLY);
    if (fd < 0) { write(2, "open failed\n", 12); return 4; }
    struct statfs f;
    if (fstatfs(fd, &f) != 0) { write(2, "fstatfs failed\n", 15); return 5; }
    close(fd);
    if (f.f_type != s.f_type) { write(2, "statfs mismatch\n", 16); return 6; }
    write(1, "statfs ok\n", 10);
    return 0;
}
