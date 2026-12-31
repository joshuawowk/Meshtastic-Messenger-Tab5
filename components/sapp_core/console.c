#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sapp_console.h"

#define MAX_CMDS 64
#define LINE_MAX_LEN 512
#define QUEUE_LEN 4

static struct {
    const char *name, *help;
    console_fn_t fn;
} s_cmds[MAX_CMDS];
static int s_ncmds;

typedef struct {
    console_tp_t *tp;
    char line[LINE_MAX_LEN];
} pending_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_tp_lock;     /* the transport list */
static console_tp_t *s_tps;
static console_tp_t *volatile s_cur;    /* transport of the running command */
static console_tp_t s_usj;
static bool s_started;

void console_register(const char *name, const char *help, console_fn_t fn)
{
    for (int i = 0; i < s_ncmds; i++) {
        if (!strcmp(s_cmds[i].name, name)) {
            s_cmds[i].help = help;      /* a later registration replaces an earlier one */
            s_cmds[i].fn = fn;
            return;
        }
    }
    if (s_ncmds < MAX_CMDS) {
        s_cmds[s_ncmds].name = name;
        s_cmds[s_ncmds].help = help;
        s_cmds[s_ncmds].fn = fn;
        s_ncmds++;
    }
}

console_tp_t *console_current(void)
{
    return s_cur;
}

console_tp_t *console_usj(void)
{
    return &s_usj;
}

static void out(const char *s, size_t n)
{
    console_tp_t *tp = s_cur ? s_cur : &s_usj;
    if (tp->write) {
        tp->write(tp, s, n);
    }
}

static void vline(const char *prefix, const char *fmt, va_list ap)
{
    /* Start on a fresh line: a log message from another task may be half printed,
     * and a reply glued to its tail would not be recognised by the host. */
    char buf[400];
    int n = snprintf(buf, sizeof(buf), "\n%s", prefix);
    n += vsnprintf(buf + n, sizeof(buf) - (size_t)n - 2, fmt, ap);
    if (n > (int)sizeof(buf) - 2) {
        n = sizeof(buf) - 2;
    }
    buf[n++] = '\n';
    out(buf, (size_t)n);
}

void console_ok(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vline("@ok ", fmt, ap);
    va_end(ap);
}

void console_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vline("@err ", fmt, ap);
    va_end(ap);
}

void console_line(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vline("@ ", fmt, ap);
    va_end(ap);
}

void console_send_blob(const uint8_t *data, size_t len)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char line[7 + 4 * 300 + 2];
    size_t pos = 0;
    while (pos < len) {
        size_t chunk = len - pos > 900 ? 900 : len - pos;       /* 900 bytes -> 1200 chars */
        size_t o = 7;
        memcpy(line, "\n@data ", 7);
        for (size_t i = 0; i < chunk; i += 3) {
            uint32_t v = (uint32_t)data[pos + i] << 16;
            if (i + 1 < chunk) {
                v |= (uint32_t)data[pos + i + 1] << 8;
            }
            if (i + 2 < chunk) {
                v |= data[pos + i + 2];
            }
            line[o++] = T[(v >> 18) & 63];
            line[o++] = T[(v >> 12) & 63];
            line[o++] = i + 1 < chunk ? T[(v >> 6) & 63] : '=';
            line[o++] = i + 2 < chunk ? T[v & 63] : '=';
        }
        line[o++] = '\n';
        out(line, o);
        pos += chunk;
    }
}

/* ------------------------------------------------------------ transports */

void console_tp_add(console_tp_t *tp)
{
    tp->len = 0;
    xSemaphoreTake(s_tp_lock, portMAX_DELAY);
    tp->next = s_tps;
    s_tps = tp;
    xSemaphoreGive(s_tp_lock);
}

static bool tp_registered(const console_tp_t *tp)
{
    for (console_tp_t *t = s_tps; t; t = t->next) {
        if (t == tp) {
            return true;
        }
    }
    return false;
}

void console_tp_remove(console_tp_t *tp)
{
    xSemaphoreTake(s_tp_lock, portMAX_DELAY);
    for (console_tp_t **pp = &s_tps; *pp; pp = &(*pp)->next) {
        if (*pp == tp) {
            *pp = tp->next;
            break;
        }
    }
    xSemaphoreGive(s_tp_lock);
    /* A command from it may be running: its replies would go to freed memory. Lines it
     * still has queued are dropped by the console task (it is no longer registered). */
    while (s_cur == tp) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void console_tp_input(console_tp_t *tp, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        if (c == '\r' || c == '\n') {
            if (tp->len == 0) {
                continue;
            }
            if (tp->len >= sizeof(tp->line)) {
                tp->len = 0;            /* overlong: drop it */
                continue;
            }
            pending_t *p = heap_caps_malloc(sizeof(*p), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!p) {
                p = malloc(sizeof(*p));
            }
            tp->lines++;
            if (p) {
                p->tp = tp;
                memcpy(p->line, tp->line, tp->len);
                p->line[tp->len] = 0;
                if (xQueueSend(s_queue, &p, pdMS_TO_TICKS(1000)) != pdTRUE) {
                    free(p);
                }
            }
            tp->len = 0;
        } else if (tp->len < sizeof(tp->line)) {
            tp->line[tp->len++] = c;
        } else {
            tp->len = sizeof(tp->line);     /* remember it is overlong */
        }
    }
}

void console_broadcast_log(const char *text, size_t len, const console_tp_t *skip)
{
    if (!s_tp_lock || xSemaphoreTake(s_tp_lock, 0) != pdTRUE) {
        return;                 /* never wait in the log path */
    }
    for (console_tp_t *t = s_tps; t; t = t->next) {
        if (t != skip && t->logs && t->authed && t->write) {
            t->write(t, text, len);
        }
    }
    xSemaphoreGive(s_tp_lock);
}

/* ------------------------------------------------------------ dispatch */

static void cmd_help(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (int i = 0; i < s_ncmds; i++) {
        console_line("%s", s_cmds[i].help);
    }
    console_ok("%d commands", s_ncmds);
}

static void dispatch(console_tp_t *tp, char *line)
{
    char *argv[16];
    int argc = 0;
    char *p = line;
    while (*p && argc < 16) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (!*p) {
            break;
        }
        if (*p == '"') {
            /* "quoted argument" keeps its spaces; \" and \\ inside it are literal */
            char *dst = ++p;
            argv[argc++] = dst;
            while (*p && *p != '"') {
                if (*p == '\\' && (p[1] == '"' || p[1] == '\\')) {
                    p++;
                }
                *dst++ = *p++;
            }
            if (*p) {
                p++;
            }
            *dst = 0;
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') {
                p++;
            }
            if (*p) {
                *p++ = 0;
            }
        }
    }
    if (argc == 0) {
        return;
    }
    if (!tp->authed && strcmp(argv[0], "auth") != 0) {
        console_err("auth required");
        return;
    }
    for (int i = 0; i < s_ncmds; i++) {
        if (!strcmp(s_cmds[i].name, argv[0])) {
            tp->commands++;
            s_cmds[i].fn(argc, argv);
            return;
        }
    }
    console_err("unknown command '%s' (try help)", argv[0]);
}

static void console_task(void *arg)
{
    (void)arg;
    while (1) {
        pending_t *p;
        if (xQueueReceive(s_queue, &p, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        xSemaphoreTake(s_tp_lock, portMAX_DELAY);
        bool live = tp_registered(p->tp);
        if (live) {
            s_cur = p->tp;      /* set under the lock: remove() then waits for the command */
        }
        xSemaphoreGive(s_tp_lock);
        if (live) {
            dispatch(p->tp, p->line);
            s_cur = NULL;
        }
        free(p);
    }
}

/* ------------------------------------------------------------ USB-Serial-JTAG */

static void usj_write(console_tp_t *tp, const char *s, size_t n)
{
    (void)tp;
    if (!usb_serial_jtag_is_connected()) {
        return;                 /* no host, or USB-C belongs to the OTG controller */
    }
    while (n) {
        int w = usb_serial_jtag_write_bytes(s, n, pdMS_TO_TICKS(200));
        if (w <= 0) {
            return;             /* nobody is reading; drop instead of blocking */
        }
        s += w;
        n -= (size_t)w;
    }
}

/*
 * Log lines for USB-Serial-JTAG, from the log hook. Each line goes to the driver in one piece
 * (one ring-buffer send), like the console's replies, so a log line from another task can
 * never land inside a reply or a screenshot's @data line. Lines are dropped rather than waited
 * for when nobody reads the port: after one write times out, the next ones do not wait until
 * one goes through. False before the driver is installed (the caller then uses stdout).
 */
static volatile bool s_usj_ready, s_usj_stalled;

bool console_usj_log(const char *s, size_t n)
{
    if (!s_usj_ready) {
        return false;
    }
    if (n && usb_serial_jtag_is_connected()) {
        int w = usb_serial_jtag_write_bytes(s, n, s_usj_stalled ? 0 : pdMS_TO_TICKS(20));
        s_usj_stalled = w <= 0;
    }
    return true;
}

static void usj_task(void *arg)
{
    (void)arg;
    char buf[128];
    while (1) {
        int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(100));
        if (n > 0) {
            console_tp_input(&s_usj, buf, (size_t)n);
        }
    }
}

void console_start(void)
{
    if (s_started) {
        return;
    }
    s_started = true;
    s_tp_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(QUEUE_LEN, sizeof(pending_t *));
    console_register("help", "help: list commands", cmd_help);

    usb_serial_jtag_driver_config_t cfg = {.rx_buffer_size = 1024, .tx_buffer_size = 4096};
    if (usb_serial_jtag_driver_install(&cfg) == ESP_OK) {
        /* Everything goes through the driver from here on: stdout too (printf), so nothing
         * writes the port's FIFO behind the driver's back, and log lines through
         * console_usj_log() in one piece. */
        usb_serial_jtag_vfs_use_driver();
        s_usj_ready = true;
    }
    s_usj.name = "usb-jtag";
    s_usj.write = usj_write;
    s_usj.authed = true;        /* physical access */
    s_usj.logs = false;         /* the log already reaches it through stdout */
    console_tp_add(&s_usj);

    xTaskCreate(console_task, "console", 8192, NULL, 3, NULL);
    xTaskCreate(usj_task, "con-usj", 4096, NULL, 3, NULL);
}
