/* Minimal static-musl directory walker for the N2 VFS gate.
 * Deliberately avoids stdio formatting: printf pulls in SSE paths that are
 * outside this interpreter slice. */
#define _GNU_SOURCE
#include <dirent.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void out(const char *s) {
    size_t n = strlen(s);
    if (n) write(1, s, n);
}

static int list(const char *path) {
    DIR *d = opendir(path);
    if (!d) {
        out("OPENDIRFAIL\n");
        return 2;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char full[PATH_MAX];
        size_t n = strlen(path);
        if (n + 1 + strlen(e->d_name) >= sizeof(full)) continue;
        memcpy(full, path, n);
        full[n] = '/';
        memcpy(full + n + 1, e->d_name, strlen(e->d_name) + 1);
        struct stat st;
        if (lstat(full, &st) != 0) {
            out(e->d_name);
            out(" STATFAIL\n");
            closedir(d);
            return 3;
        }
        out(e->d_name);
        out(S_ISDIR(st.st_mode) ? " dir\n" : " file\n");
    }
    closedir(d);
    return 0;
}

int main(int argc, char **argv) {
    return list(argc > 1 ? argv[1] : "/");
}
