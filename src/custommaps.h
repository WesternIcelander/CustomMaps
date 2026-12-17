#pragma once
// CustomMaps' interface for other GoldHEN plugins. All of it is optional: CustomMaps works without any other plugin,
// and a plugin using it should keep working when CustomMaps isn't loaded (custommaps_find returns NULL then).
//
// The functions are exports of custommaps.prx. Another plugin finds them by name with custommaps_find below
// (sceKernelDlsym on the loaded module). Plugins load in plugins.ini order, so call it once the game runs (or retry
// later) rather than in plugin_load if your plugin may load first. All functions are safe to call from any thread.
//
// Reload: write any content to /data/beatsaber/custommaps/reload. CustomMaps deletes it within a second, rescans
// /data/beatsaber/CustomLevels and updates the Custom Levels list.

#include <stddef.h>
#include <string.h>
#include <orbis/libkernel.h>

// Registers a capability: something a map can require in its difficulty's _requirements, named exactly as on PC
// (SongCore Collections.RegisterCapability), e.g. "Chroma". A difficulty that requires a capability nobody
// registered asks before it plays ("Play anyway" / "Cancel"). Returns 0 on success.
int custommaps_register_capability(const char *name);
typedef int (*custommaps_register_capability_fn)(const char *name);

// The off-grid check: notes and bombs (and arc/chain heads) outside the 4x3 grid crash the PS4 game while the level
// loads, so CustomMaps refuses to start such a difficulty (Noodle Extensions / Mapping Extensions maps). A plugin that
// handles those maps turns the check off with enabled = 0. Returns the previous setting (1 = on, the default).
int custommaps_set_off_grid_check(int enabled);
typedef int (*custommaps_set_off_grid_check_fn)(int enabled);

// A raw 3-argument PS4 syscall: the result, or -1 if the kernel reported an error.
static inline long custommaps_syscall3(long number, long a, long b, long c)
{
    long result;
    unsigned char failed;
    __asm__ volatile("syscall; setc %1" : "=a"(result), "=q"(failed) : "a"(number), "D"(a), "S"(b), "d"(c)
                     : "rcx", "r8", "r9", "r10", "r11", "memory", "cc");
    return failed ? -1 : result;
}

// Address of a CustomMaps export (e.g. "custommaps_set_off_grid_check"), or NULL if custommaps.prx isn't loaded.
// sceKernelGetModuleList only lists the game's own modules, so this asks the kernel for all of them
// (dynlib_get_list, syscall 592), which includes the plugins GoldHEN loaded.
static inline void *custommaps_find(const char *symbol)
{
    OrbisKernelModule modules[512];
    size_t count = 0;
    if (custommaps_syscall3(592, (long)modules, (long)(sizeof(modules) / sizeof(modules[0])), (long)&count) != 0)
        return NULL;
    for (size_t i = 0; i < count && i < sizeof(modules) / sizeof(modules[0]); i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(modules[i], &info) != 0 || strcmp(info.name, "custommaps.prx") != 0)
            continue;
        void *address = NULL;
        return sceKernelDlsym((int32_t)modules[i], symbol, &address) == 0 ? address : NULL;
    }
    return NULL;
}
