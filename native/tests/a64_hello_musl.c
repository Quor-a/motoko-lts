/* Minimal static AArch64 musl startup gate. */
#include <unistd.h>

int main(void) {
    write(1, "aarch64 musl hello\n", 19);
    return 0;
}
