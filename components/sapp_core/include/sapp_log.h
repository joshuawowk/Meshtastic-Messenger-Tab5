/* The log ring: the last few kilobytes of log output, kept in RAM for the console's "log". */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void logring_init(void);
/* Copy out the newest `max_lines` lines (0 = all), oldest first. Returns bytes written. */
size_t logring_tail(char *out, size_t cap, int max_lines);

/* One watcher sees every log line as it is stored (colour codes removed, not
 * NUL-terminated, usually ending in '\n'). It runs on the logging task: it must be quick,
 * must not block and must not log. NULL removes it. */
typedef void (*sapp_log_watch_t)(const char *line, size_t len);
void sapp_log_watch(sapp_log_watch_t cb);

/* "panic, 2048 bytes kept" or "none"; true if a crash record is kept. */
bool crashlog_summary(char *out, size_t len);

#ifdef __cplusplus
}
#endif
