/* mkdir/create/rename/unlink/rmdir gate. */
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    if (mkdir("/newdir", 0755) != 0) { write(2, "mkdir failed\n", 13); return 2; }
    int fd = open("/newdir/f", O_CREAT | O_WRONLY, 0644);
    if (fd < 0) { write(2, "create failed\n", 14); return 3; }
    write(fd, "x", 1);
    close(fd);
    if (rename("/newdir/f", "/newdir/g") != 0) { write(2, "rename failed\n", 14); return 4; }
    if (access("/newdir/g", F_OK) != 0) { write(2, "access failed\n", 14); return 5; }
    if (unlink("/newdir/g") != 0) { write(2, "unlink failed\n", 14); return 6; }
    if (rmdir("/newdir") != 0) { write(2, "rmdir failed\n", 13); return 7; }
    write(1, "fsops ok\n", 9);
    return 0;
}
