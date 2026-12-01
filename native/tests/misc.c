/* access/getrandom/clock_gettime/time smoke for static musl. */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>

int main(void) {
    if (access("/hello.txt", R_OK) != 0) { write(2, "access ok failed\n", 17); return 2; }
    if (access("/outside/passwd", R_OK) == 0) { write(2, "access escape\n", 14); return 3; }
    char rnd[8] = {0};
    if (getrandom(rnd, sizeof(rnd), 0) != (ssize_t)sizeof(rnd)) { write(2, "random failed\n", 14); return 4; }
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) { write(2, "clock failed\n", 13); return 5; }
    if (time(NULL) <= 0) { write(2, "time failed\n", 12); return 6; }
    write(1, "misc ok\n", 8);
    return 0;
}
