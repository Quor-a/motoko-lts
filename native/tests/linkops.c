/* symlink/link + readlink and open-through-link gate. */
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int read_one(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    char b[64];
    int n = read(fd, b, sizeof(b));
    close(fd);
    return n > 0 ? 0 : -1;
}

int main(void) {
    char linkbuf[64];
    if (symlink("hello.txt", "/alias2") != 0) { write(2, "symlink failed\n", 15); return 2; }
    int n = readlink("/alias2", linkbuf, sizeof(linkbuf));
    if (n != 9 || strcmp(linkbuf, "hello.txt") != 0) { write(2, "readlink bad\n", 13); return 3; }
    if (read_one("/alias2") != 0) { write(2, "open rel link bad\n", 18); return 4; }

    if (symlink("/hello.txt", "/absalias") != 0) { write(2, "abs symlink failed\n", 19); return 5; }
    n = readlink("/absalias", linkbuf, sizeof(linkbuf));
    if (n != 10 || strcmp(linkbuf, "/hello.txt") != 0) { write(2, "abs readlink bad\n", 17); return 6; }
    if (read_one("/absalias") != 0) { write(2, "open abs link bad\n", 18); return 7; }

    if (link("/hello.txt", "/hard") != 0) { write(2, "link failed\n", 12); return 8; }
    if (read_one("/hard") != 0) { write(2, "open hard bad\n", 14); return 9; }

    unlink("/alias2"); unlink("/absalias"); unlink("/hard");
    write(1, "linkops ok\n", 11);
    return 0;
}
