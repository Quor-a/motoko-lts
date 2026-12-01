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

    int esc = openat(dir, "../hello.txt", O_RDONLY);
    if (esc >= 0) { close(esc); out("ESCAPE\n"); return 5; }
    close(dir);
    return 0;
}
