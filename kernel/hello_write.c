#include <unistd.h>
#include <stdio.h>
int main(void) {
    char b[128];
    int n = snprintf(b, sizeof b, "MoKernel write ok: uid=%d euid=%d\n", (int)getuid(), (int)geteuid());
    write(1, b, n);
    _exit(0);
}
