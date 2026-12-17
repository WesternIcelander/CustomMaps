// Host test for src/playlists.c: reads a Playlists folder and prints each playlist's title, image and songs.
// Build with -DCM_PLAYLISTS_DIR='"<dir>"'.
#include <stdarg.h>
#include <stdio.h>

#include "playlists.h"

void log_line(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

int main(void)
{
    Library lib = {0};
    playlists_scan(&lib, NULL, "test");
    for (int i = 0; i < lib.playlist_count; i++) {
        const Playlist *p = &lib.playlists[i];
        printf("%-45s %-35s image %6zu %s songs %3d first %s\n", p->path, p->title, p->image_len,
               p->image ? (p->image[0] == 0x89 ? "png" : "jpg") : "-", p->song_count,
               p->song_count ? p->songs[0] : "-");
    }
    playlists_free(&lib);
    return 0;
}
