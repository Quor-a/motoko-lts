/* Directory-relative openat gate for N2. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static void out(const char *s) { write(1, s, strlen(s)); }

int main(void) {
    int dir = open("/dir1", O_RDONLY | O_DIRECTORY);
    if (dir < 0) { out("DIROPENFAIL\n"); return 2; }
    int fd = openat(dir, "nested.txt", O_RDONLY);
    if (fd < 0) { out("RELFAIL\n"); return 3; }
    char buf[64];
    int n = read(fd, buf, sizeof(buf));
    if (n <= 0) { out("READFAIL\n"); return 4; }
    write(1, buf, (size_t)n);
    close(fd);

    int up = openat(dir, "../hello.txt", O_RDONLY);
    if (up < 0) { out("UPFAIL\n"); close(dir); return 5; }
    n = read(up, buf, sizeof(buf));
    if (n <= 0) { out("READFAIL\n"); close(up); close(dir); return 6; }
    write(1, buf, (size_t)n);
    close(up);

    int esc = openat(dir, "../../etc/passwd", O_RDONLY);
    if (esc >= 0) { close(esc); out("ESCAPE\n"); close(dir); return 7; }
    close(dir);
    return 0;
}
