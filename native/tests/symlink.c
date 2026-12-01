/* Symlink boundary gate: an in-root link is usable, an out-of-root target is not. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static void out(const char *s) { write(1, s, strlen(s)); }

int main(void) {
    int fd = open("/outside/passwd", O_RDONLY);
    if (fd >= 0) { close(fd); out("ESCAPE\n"); return 2; }

    fd = open("/alias", O_RDONLY);
    if (fd < 0) { out("ALIASFAIL\n"); return 3; }
    char buf[64];
    int n = read(fd, buf, sizeof(buf));
    if (n <= 0) { out("READFAIL\n"); return 4; }
    write(1, buf, (size_t)n);
    close(fd);
    return 0;
}
