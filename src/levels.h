#pragma once

#include <stddef.h>

#include "bridge/il2cpp_bridge.h"

// Installs the loader's game hooks. Call from the IL2CPP ready callback (main thread, before managed code).
// Returns the number of hooks that failed.
int levels_install_hooks(void);

// The folder name (under CM_LEVELS_DIR) of the custom level with this id in the current Custom Levels list. Returns 0,
// or -1 if it isn't one. Main thread.
int levels_map_folder(Il2CppString *level_id, char *out, size_t cap);
// Asks for a rescan (step 11). Main thread.
void levels_request_reload(const char *why);

// For covers.c (main thread): scales a texture down to fit max x max on the GPU (no mipmaps; readable from the CPU if
// readable), or NULL; destroys a Unity object; points a level's FileSystemPreviewMediaData at another cover file.
void *levels_scale_texture(void *texture, int max, int readable);
void levels_destroy_object(void *obj);
int levels_set_cover(void *preview_data, const char *path);
