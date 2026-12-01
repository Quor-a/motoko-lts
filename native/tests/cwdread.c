/* chdir/getcwd/relative open/readlink gate. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static void out(const char *s) { write(1, s, strlen(s)); }

int main(void) {
    if (chdir("/dir1") != 0) { out("CHDIRFAIL\n"); return 2; }
    char cwd[128];
    if (getcwd(cwd, sizeof(cwd)) == NULL) { out("GETCWDFAIL\n"); return 3; }
    out(cwd); out("\n");

    int fd = open("nested.txt", O_RDONLY);
    if (fd < 0) { out("RELFAIL\n"); return 4; }
    char buf[64];
    int n = read(fd, buf, sizeof(buf));
    if (n <= 0) { out("READFAIL\n"); return 5; }
    write(1, buf, (size_t)n);
    close(fd);

    if (chdir("..") != 0) { out("UPDIRFAIL\n"); return 8; }
    if (getcwd(cwd, sizeof(cwd)) == NULL) { out("GETCWDFAIL\n"); return 9; }
    out(cwd); out("\n");
    if (chdir("/dir1") != 0) { out("CHDIRFAIL\n"); return 10; }

    char link[64];
    int ln = readlink("/alias", link, sizeof(link));
    if (ln <= 0) { out("LINKFAIL\n"); return 6; }
    out(link); out("\n");

    if (readlink("/outside", link, sizeof(link)) >= 0) { out("ESCAPE\n"); return 7; }
    return 0;
}
