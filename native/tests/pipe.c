/* dup/pipe fd plumbing gate. */
#include <string.h>
#include <unistd.h>

int main(void) {
    int p[2];
    if (pipe(p) != 0) { write(2, "pipe failed\n", 12); return 2; }
    if (write(p[1], "pipe ok\n", 8) != 8) { write(2, "write failed\n", 13); return 3; }
    char buf[32];
    int n = read(p[0], buf, sizeof(buf));
    if (n != 8) { write(2, "read failed\n", 12); return 4; }
    write(1, buf, (size_t)n);
    int d = dup(p[0]);
    if (d < 0) { write(2, "dup failed\n", 11); return 5; }
    close(d);
    close(p[0]); close(p[1]);
    return 0;
}
