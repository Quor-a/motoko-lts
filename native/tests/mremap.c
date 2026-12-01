/* Anonymous mremap with MAYMOVE. */
#define _GNU_SOURCE
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

int main(void) {
    char *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { write(2, "mmap failed\n", 12); return 2; }
    p[0] = 'A';
    p = mremap(p, 4096, 8192, MREMAP_MAYMOVE);
    if (p == MAP_FAILED) { write(2, "mremap failed\n", 14); return 3; }
    if (p[0] != 'A') { write(2, "copy bad\n", 9); return 4; }
    p[4096] = 'B';
    munmap(p, 8192);
    write(1, "mremap ok\n", 10);
    return 0;
}
