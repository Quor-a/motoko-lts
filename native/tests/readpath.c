#include <fcntl.h>
#include <unistd.h>
int main(int argc, char **argv) {
    char buf[256];
    int fd = open(argc > 1 ? argv[1] : "/hello.txt", O_RDONLY);
    if (fd < 0) { write(1, "DENIED\n", 7); return 2; }
    int n = read(fd, buf, sizeof(buf));
    if (n < 0) { write(1, "READFAIL\n", 9); return 3; }
    write(1, buf, (unsigned)n);
    return 0;
}
