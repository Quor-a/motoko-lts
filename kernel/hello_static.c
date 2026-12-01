#include <stdio.h>
#include <unistd.h>
int main(void) {
    printf("MoKernel cell ok: uid=%d euid=%d\n", (int)getuid(), (int)geteuid());
    return 0;
}
