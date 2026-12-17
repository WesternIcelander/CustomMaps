#include "scan.h"

#include <stdio.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "log.h"

#define O_RDONLY_    0x0000
#define O_DIRECTORY_ 0x20000
#define DT_DIR_      4

// FreeBSD dirent, as sceKernelGetdents returns it.
typedef struct {
    uint32_t d_fileno;
    uint16_t d_reclen;
    uint8_t d_type;
    uint8_t d_namlen;
    char d_name[256];
} KDirent;

static int file_exists(const char *path)
{
    OrbisKernelStat st;
    return sceKernelStat(path, &st) == 0;
}

void scan_log_native(const char *dir)
{
    int fd = sceKernelOpen(dir, O_RDONLY_ | O_DIRECTORY_, 0);
    if (fd < 0) {
        LOG("scan: can't open %s (0x%x)", dir, fd);
        return;
    }
    char buf[4096];
    int folders = 0, with_info = 0, n;
    while ((n = sceKernelGetdents(fd, buf, sizeof(buf))) > 0) {
        for (int off = 0; off < n;) {
            KDirent *d = (KDirent *)(buf + off);
            if (d->d_reclen == 0)
                break;
            off += d->d_reclen;
            if (d->d_fileno == 0 || d->d_type != DT_DIR_ || strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
                continue;
            char path[600];
            snprintf(path, sizeof(path), "%s/%s/Info.dat", dir, d->d_name);
            int info = file_exists(path);
            if (!info) {
                snprintf(path, sizeof(path), "%s/%s/info.dat", dir, d->d_name);
                info = file_exists(path);
            }
            folders++;
            with_info += info;
            LOG("scan: %s%s", d->d_name, info ? "" : "  (no Info.dat)");
        }
    }
    sceKernelClose(fd);
    LOG("scan: %d folders in %s, %d with Info.dat", folders, dir, with_info);
}
