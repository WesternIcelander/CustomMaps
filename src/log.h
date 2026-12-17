#pragma once

// Log lines go to /data/beatsaber/custommaps.log (truncated at plugin load; read over FTP).
// Every line is tagged [CM]. Call log_open() once before logging.
void log_open(void);
void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#define LOG(fmt, ...) log_line("[CM] " fmt "\n", ##__VA_ARGS__)

#if CM_DEBUG
#define LOGD(fmt, ...) log_line("[CM][dbg] " fmt "\n", ##__VA_ARGS__)
#else
#define LOGD(fmt, ...) ((void)0)
#endif

void notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
