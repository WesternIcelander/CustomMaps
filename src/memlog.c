// Memory log (see memlog.h). Only reads; changes nothing in the game.
#include "memlog.h"

#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>

#include "bridge/il2cpp_bridge.h"
#include "log.h"

#define MEMLOG_PERIOD_S 20

#define RVA_PROFILER_MONO_USED       0x02E7F000 // Profiler.GetMonoUsedSizeLong()
#define RVA_PROFILER_TOTAL_ALLOCATED 0x02E7F050 // Profiler.GetTotalAllocatedMemoryLong()
#define RVA_PROFILER_TOTAL_RESERVED  0x02E7F0A0 // Profiler.GetTotalReservedMemoryLong()
#define RVA_RESOURCES_FIND_ALL       0x02E5AED0 // Resources.FindObjectsOfTypeAll(Type)

static struct {
    int tried, ok;
    const MethodInfo *mono_used, *allocated, *reserved, *find_all;
    void *types[3]; // Texture2D, Sprite, AudioClip (System.Type objects)
} M;

static const char *const NAMES[3] = {"Texture2D", "Sprite", "AudioClip"};
static uint64_t g_next_us;
static uint64_t g_last_frame_us, g_longest_frame_us; // longest gap between two frames since the last line
static int g_hitches;                                // frames over HITCH_MS since the last line
#define HITCH_MS 50

static int resolve(void)
{
    if (M.tried)
        return M.ok;
    M.tried = 1;
    M.mono_used = bridge_find_method_rva(NULL, "UnityEngine.Profiling", "Profiler", RVA_PROFILER_MONO_USED);
    M.allocated = bridge_find_method_rva(NULL, "UnityEngine.Profiling", "Profiler", RVA_PROFILER_TOTAL_ALLOCATED);
    M.reserved = bridge_find_method_rva(NULL, "UnityEngine.Profiling", "Profiler", RVA_PROFILER_TOTAL_RESERVED);
    M.find_all = bridge_find_method_rva(NULL, "UnityEngine", "Resources", RVA_RESOURCES_FIND_ALL);
    M.ok = M.mono_used && M.allocated && M.reserved && M.find_all;
    for (int i = 0; i < 3; i++) {
        Il2CppClass *k = bridge_find_class(NULL, "UnityEngine", NAMES[i]);
        M.types[i] = k ? bridge_type_object(k) : NULL;
        if (M.types[i])
            il2cpp.gchandle_new(M.types[i], false); // kept for good
        M.ok = M.ok && M.types[i];
    }
    if (!M.ok)
        LOG("memlog: methods missing, no memory log");
    return M.ok;
}

static long long mb_of(const MethodInfo *m)
{
    char err[256] = "";
    Il2CppObject *r = bridge_invoke(m, NULL, NULL, err, sizeof(err));
    return r && !err[0] ? *(int64_t *)il2cpp.object_unbox(r) / (1024 * 1024) : -1;
}

void memlog_tick(void)
{
    uint64_t t = sceKernelGetProcessTime();
    if (g_last_frame_us) {
        uint64_t gap = t - g_last_frame_us;
        if (gap > g_longest_frame_us)
            g_longest_frame_us = gap;
        g_hitches += gap > HITCH_MS * 1000ull;
    }
    g_last_frame_us = t;
    if (t < g_next_us)
        return;
    g_next_us = t + MEMLOG_PERIOD_S * 1000000ull;
    if (!resolve())
        return;
    int counts[3];
    for (int i = 0; i < 3; i++) {
        char err[256] = "";
        void *args[1] = {M.types[i]};
        Il2CppArray *all = (Il2CppArray *)bridge_invoke(M.find_all, NULL, args, err, sizeof(err));
        counts[i] = all && !err[0] ? (int)il2cpp.array_length(all) : -1;
    }
    LOG("memlog: Unity allocated %lld MB, reserved %lld MB, managed %lld MB; %d Texture2D, %d Sprite, %d AudioClip; "
        "longest frame %u ms, %d over %d ms",
        mb_of(M.allocated), mb_of(M.reserved), mb_of(M.mono_used), counts[0], counts[1], counts[2],
        (unsigned)(g_longest_frame_us / 1000), g_hitches, HITCH_MS);
    g_longest_frame_us = 0;
    g_hitches = 0;
    g_last_frame_us = sceKernelGetProcessTime(); // the counting above took time too
}
