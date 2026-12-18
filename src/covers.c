// Big map covers (see covers.h). A copy is made with Unity: UnityWebRequestTexture decodes the file off the main thread
// (not readable, no mipmaps), levels_scale_texture scales it down on the GPU, EncodeToJPG writes the copy. One copy at
// a time, so at most one full-size cover is in memory, and none while a level runs.
#include "covers.h"

#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge/il2cpp_bridge.h"
#include "fsys.h"
#include "gameplay.h"
#include "levels.h"
#include "log.h"

#define RVA_GET_TEXTURE      0x031E81B0 // UnityWebRequestTexture.GetTexture(string uri, bool nonReadable)
#define RVA_SEND_WEB_REQUEST 0x031E6910 // UnityWebRequest.SendWebRequest()
#define RVA_IS_DONE          0x031E7530 // UnityWebRequest.get_isDone
#define RVA_RESULT           0x031E7260 // UnityWebRequest.get_result
#define RVA_DISPOSE          0x031E66D0 // UnityWebRequest.Dispose()
#define RVA_GET_CONTENT      0x031E8110 // DownloadHandlerTexture.GetContent(UnityWebRequest)
#define RVA_ENCODE_TO_JPG    0x02EA1190 // ImageConversion.EncodeToJPG(Texture2D, int quality)
#define RESULT_SUCCESS       1          // UnityWebRequest.Result.Success
#define JPG_QUALITY          90

typedef struct {
    uint32_t preview; // gchandle of the level's FileSystemPreviewMediaData
    char path[600];   // the cover
    char copy[256];   // the scaled copy to make
} Job;

static Job *g_jobs;
static int g_job_count, g_job_cap, g_next;
static uint32_t g_request; // gchandle of the running UnityWebRequest, 0 if none
static int g_made, g_failed;
static uint64_t g_started_us;

static struct {
    int tried, ok;
    const MethodInfo *get_texture, *send, *is_done, *result, *dispose, *get_content, *encode;
} U;

static int resolve(void)
{
    if (U.tried)
        return U.ok;
    U.tried = 1;
    U.get_texture = bridge_find_method_rva(NULL, "UnityEngine.Networking", "UnityWebRequestTexture", RVA_GET_TEXTURE);
    U.send = bridge_find_method_rva(NULL, "UnityEngine.Networking", "UnityWebRequest", RVA_SEND_WEB_REQUEST);
    U.is_done = bridge_find_method_rva(NULL, "UnityEngine.Networking", "UnityWebRequest", RVA_IS_DONE);
    U.result = bridge_find_method_rva(NULL, "UnityEngine.Networking", "UnityWebRequest", RVA_RESULT);
    U.dispose = bridge_find_method_rva(NULL, "UnityEngine.Networking", "UnityWebRequest", RVA_DISPOSE);
    U.get_content = bridge_find_method_rva(NULL, "UnityEngine.Networking", "DownloadHandlerTexture", RVA_GET_CONTENT);
    U.encode = bridge_find_method_rva(NULL, "UnityEngine", "ImageConversion", RVA_ENCODE_TO_JPG);
    U.ok = U.get_texture && U.send && U.is_done && U.result && U.dispose && U.get_content && U.encode;
    LOG("covers: methods %s", U.ok ? "found" : "missing: big covers stay replaced by the default cover");
    return U.ok;
}

static Il2CppObject *call(const char *what, const MethodInfo *m, void *obj, void **args)
{
    char err[512] = "";
    Il2CppObject *r = bridge_invoke(m, obj, args, err, sizeof(err));
    if (err[0]) {
        LOG("covers: %s threw: %.300s", what, err);
        return NULL;
    }
    return r;
}

static int unbox_int(Il2CppObject *o) { return o ? *(int32_t *)il2cpp.object_unbox(o) : -1; }
static int unbox_bool(Il2CppObject *o) { return o ? *(uint8_t *)il2cpp.object_unbox(o) : 0; }

// Width and height from the first n bytes of a PNG or JPEG, or 0.
static int parse_size(const unsigned char *b, int n, int *w, int *h)
{
    *w = *h = 0;
    if (n >= 24 && memcmp(b, "\x89PNG", 4) == 0) {
        *w = b[16] << 24 | b[17] << 16 | b[18] << 8 | b[19];
        *h = b[20] << 24 | b[21] << 16 | b[22] << 8 | b[23];
    } else if (n >= 4 && b[0] == 0xFF && b[1] == 0xD8) {
        for (int i = 2; i + 9 < n;) {
            if (b[i] != 0xFF) {
                i++;
                continue;
            }
            int m = b[i + 1];
            if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7) || m == 0xFF) {
                i += m == 0xFF ? 1 : 2;
                continue;
            }
            int len = b[i + 2] << 8 | b[i + 3];
            if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                *h = b[i + 5] << 8 | b[i + 6];
                *w = b[i + 7] << 8 | b[i + 8];
                break;
            }
            i += 2 + len;
        }
    }
    return *w > 0 && *h > 0;
}

// Width and height of an image file: from its first 2 KB, or its first 64 KB for a JPEG with a big header (EXIF).
static int image_size(const char *path, int *w, int *h)
{
    unsigned char small[2048];
    int n = fs_read_head(path, small, sizeof(small));
    if (n > 0 && parse_size(small, n, w, h))
        return 1;
    if (n < (int)sizeof(small))
        return 0;
    enum { HEAD = 64 * 1024 };
    unsigned char *b = malloc(HEAD);
    n = b ? fs_read_head(path, b, HEAD) : -1;
    int ok = n > 0 && parse_size(b, n, w, h);
    free(b);
    return ok;
}

int covers_choose(const char *path, const char *hash, char *out, size_t cap)
{
    int w, h;
    snprintf(out, cap, "%s", path);
    if (image_size(path, &w, &h) && w <= COVER_CACHE_MAX && h <= COVER_CACHE_MAX)
        return 0;
    // Too big, or a size the header doesn't tell (then a copy is made too, to be safe).
    long size = 0;
    long long mtime = 0;
    fs_stat(path, &size, &mtime);
    snprintf(out, cap, "%s/%s_%lx_%llx.jpg", CM_COVER_CACHE_DIR, hash, (unsigned long)size,
             (unsigned long long)(mtime / 1000000000LL));
    return fs_is_file(out) ? 0 : 1;
}

void covers_queue(void *preview_data, const char *path, const char *copy)
{
    if (!preview_data)
        return;
    if (g_job_count == g_job_cap) {
        int cap = g_job_cap ? g_job_cap * 2 : 64;
        Job *jobs = realloc(g_jobs, sizeof(Job) * (size_t)cap);
        if (!jobs)
            return;
        g_jobs = jobs;
        g_job_cap = cap;
    }
    Job *j = &g_jobs[g_job_count++];
    j->preview = il2cpp.gchandle_new(preview_data, false);
    snprintf(j->path, sizeof(j->path), "%s", path);
    snprintf(j->copy, sizeof(j->copy), "%s", copy);
    if (g_job_count == 1)
        g_started_us = sceKernelGetProcessTime();
}

// The file:// URI of an absolute path, escaped as levels.c does it for the game.
static Il2CppString *file_uri(const char *path)
{
    char uri[1800];
    size_t o = snprintf(uri, sizeof(uri), "file://");
    for (const unsigned char *p = (const unsigned char *)path; *p && o + 4 < sizeof(uri); p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/-_.~", *p))
            uri[o++] = (char)*p;
        else
            o += snprintf(uri + o, sizeof(uri) - o, "%%%02X", *p);
    }
    uri[o] = 0;
    return il2cpp.string_new(uri);
}

static void finish_job(Job *j, int ok)
{
    void *preview = il2cpp.gchandle_get_target(j->preview);
    if (ok && preview && levels_set_cover(preview, j->copy) != 0)
        ok = 0;
    il2cpp.gchandle_free(j->preview);
    j->preview = 0;
    ok ? g_made++ : g_failed++;
    if (g_next == g_job_count) {
        LOG("covers: %d scaled copies made (%d failed) in %u s", g_made, g_failed,
            (unsigned)((sceKernelGetProcessTime() - g_started_us) / 1000000));
        g_next = g_job_count = 0;
    }
}

// The request finished: scale the texture down, write the copy.
static int write_copy(Job *j, void *request)
{
    if (unbox_int(call("UnityWebRequest.result", U.result, request, NULL)) != RESULT_SUCCESS) {
        LOG("covers: %s can't be decoded", j->path);
        return 0;
    }
    void *args[1] = {request};
    void *texture = call("DownloadHandlerTexture.GetContent", U.get_content, NULL, args);
    if (!texture)
        return 0;
    uint32_t texture_root = il2cpp.gchandle_new(texture, false);
    void *small = levels_scale_texture(texture, COVER_CACHE_MAX, 1);
    levels_destroy_object(texture); // the full-size cover, at once
    il2cpp.gchandle_free(texture_root);
    if (!small)
        return 0;
    uint32_t small_root = il2cpp.gchandle_new(small, false);
    int32_t quality = JPG_QUALITY;
    void *encode_args[2] = {small, &quality};
    Il2CppArray *jpg = (Il2CppArray *)call("ImageConversion.EncodeToJPG", U.encode, NULL, encode_args);
    int ok = 0;
    if (jpg) {
        char tmp[300];
        snprintf(tmp, sizeof(tmp), "%s.tmp", j->copy);
        ok = fs_write_file(tmp, bridge_array_data(jpg), (size_t)il2cpp.array_length(jpg)) == 0 &&
             sceKernelRename(tmp, j->copy) == 0;
        if (!ok)
            fs_remove(tmp);
    }
    levels_destroy_object(small);
    il2cpp.gchandle_free(small_root);
    return ok;
}

// Removes copies of other sizes: the files directly in CM_COVER_ROOT_DIR (the 512 px copies of 500357f) and folders
// other than this size's.
static void remove_old(const char *name, int is_dir, void *ctx)
{
    (void)ctx;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", CM_COVER_ROOT_DIR, name);
    if (!is_dir)
        fs_remove(path);
    else if (strcmp(path, CM_COVER_CACHE_DIR) != 0)
        fs_remove_tree(path);
}

void covers_tick(void)
{
    static int cleaned;
    if (!cleaned) {
        cleaned = 1;
        int n = fs_list_entries(CM_COVER_ROOT_DIR, remove_old, NULL);
        if (n > 1)
            LOG("covers: removed old copies (other sizes) from %s", CM_COVER_ROOT_DIR);
    }
    if (g_next >= g_job_count || gameplay_level_running() || !resolve())
        return;
    Job *j = &g_jobs[g_next];
    if (!g_request) {
        if (fs_is_file(j->copy)) { // made for another map with the same cover, or by an earlier run
            g_next++;
            finish_job(j, 1);
            return;
        }
        uint8_t non_readable = 1;
        void *args[2] = {file_uri(j->path), &non_readable};
        void *request = call("UnityWebRequestTexture.GetTexture", U.get_texture, NULL, args);
        if (!request || !call("UnityWebRequest.SendWebRequest", U.send, request, NULL)) {
            g_next++;
            finish_job(j, 0);
            return;
        }
        g_request = il2cpp.gchandle_new(request, false);
        return;
    }
    void *request = il2cpp.gchandle_get_target(g_request);
    if (request && !unbox_bool(call("UnityWebRequest.isDone", U.is_done, request, NULL)))
        return;
    int ok = request && write_copy(j, request);
    if (request)
        call("UnityWebRequest.Dispose", U.dispose, request, NULL);
    il2cpp.gchandle_free(g_request);
    g_request = 0;
    g_next++;
    finish_job(j, ok);
}
