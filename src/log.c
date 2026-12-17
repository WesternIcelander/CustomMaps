#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <orbis/libkernel.h>

// Neither printf (GoldHEN TTYRedirect = 0) nor sceKernelDebugOutText reaches the GoldHEN
// klog server on a retail console, so the file is the primary log. Read it over FTP.
#define LOG_DIR  "/data/beatsaber"
#define LOG_PATH LOG_DIR "/custommaps.log"

#define O_WRONLY_ 0x0001
#define O_APPEND_ 0x0008
#define O_CREAT_  0x0200
#define O_TRUNC_  0x0400

static int g_log_fd = -1;

void log_open(void)
{
    sceKernelMkdir(LOG_DIR, 0777);
    g_log_fd = sceKernelOpen(LOG_PATH, O_WRONLY_ | O_CREAT_ | O_TRUNC_ | O_APPEND_, 0666);
}

void log_line(const char *fmt, ...)
{
    char buf[512];
    uint64_t us = sceKernelGetProcessTime();
    int n = snprintf(buf, sizeof(buf), "%5lu.%03lu ", (unsigned long)(us / 1000000),
                     (unsigned long)(us / 1000 % 1000));
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf + n, sizeof(buf) - n, fmt, args);
    va_end(args);

    if (g_log_fd >= 0)
        sceKernelWrite(g_log_fd, buf, strlen(buf));
    // Pass as an argument, never as the format, in case buf contains '%'.
    sceKernelDebugOutText(0, "%s", buf + n);
}

void notify(const char *fmt, ...)
{
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    va_list args;
    va_start(args, fmt);
    vsnprintf(req.message, sizeof(req.message), fmt, args);
    va_end(args);
    req.type = NotificationRequest;
    req.useIconImageUri = 1;
    req.targetId = -1;
    strcpy(req.iconUri, "cxml://psnotification/tex_icon_system");
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}
