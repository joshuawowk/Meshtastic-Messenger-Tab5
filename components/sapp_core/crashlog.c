/*
 * Log capture and crash evidence (after Sentinel Bootloader's crashlog.c).
 *
 *   - Every log line goes into a 24 KiB ring in PSRAM (console "log [n]") and to console
 *     transports that asked for the log ("logs on").
 *   - The last ~2 KiB are mirrored into an RTC_NOINIT block that survives a panic or a
 *     watchdog reset. IDF 5.4.1 has no panic callback, so the block is kept valid after
 *     every line; in addition esp_panic_handler is wrapped (linker --wrap) to append the
 *     panic reason, PC, RA and fault address before the reset.
 *   - At start a block left by a crash is kept (console "crashlog").
 *
 * Sentinel's launch marker lives in LP_STORE registers, not in RTC RAM, so this block
 * cannot disturb it. The launcher keeps its own crash block in the same format at
 * possibly the same addresses; the owner tag (a hash of the project name) keeps each side
 * from taking the other's crash for its own (sentinel-bootloader PR #40).
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "nvs.h"
#include "riscv/rvruntime-frames.h"
#include "sapp.h"
#include "sapp_console.h"
#include "sapp_log.h"
#include "sentinel_log.h"
#include "sentinel_bus.h"

static const char *TAG = "crashlog";

#define RING_BYTES (24 * 1024)
/* On the stack of whatever task logs, some of which are small (the event loop task):
 * keep it modest, and do not format a second time for the console. */
#define LOG_LINE_MAX 256

static RTC_NOINIT_ATTR sn_cl_block_t s_live;
static RTC_NOINIT_ATTR sn_cl_block_t s_kept;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static sn_ring_t s_ring;
static __thread int s_depth;
static volatile sapp_log_watch_t s_watch;
static bool s_crashed_now;      /* this start follows a crash */    /* a transport that logs while writing must not recurse */

/* Drop colour codes and control characters so a stored line is plain text. */
static uint32_t clean(char *s, uint32_t n)
{
    uint32_t o = 0;
    for (uint32_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0x1B) {
            if (i + 1 < n && s[i + 1] == '[') {
                i += 2;
                while (i < n && !((unsigned char)s[i] >= 0x40 && (unsigned char)s[i] <= 0x7E)) {
                    i++;
                }
            }
            continue;
        }
        if (c == '\r') {
            continue;
        }
        s[o++] = (c < 0x20 && c != '\n' && c != '\t') ? '?' : (char)c;
    }
    return o;
}

static int log_hook(const char *fmt, va_list ap)
{
    char buf[LOG_LINE_MAX];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n > 0) {
        /* The console gets the same text (cut at LOG_LINE_MAX), colour codes included, as
         * one write once its driver is up (stdout before that). */
        size_t out = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
        if ((size_t)n >= sizeof(buf)) {
            buf[out - 1] = '\n';
        }
        /* CRLF, as stdout gave a terminal before (the ring below drops the CR again). */
        bool crlf = out && buf[out - 1] == '\n' && out < sizeof(buf);
        if (crlf) {
            buf[out - 1] = '\r';
            buf[out] = '\n';
        }
        if (!console_usj_log(buf, out + crlf)) {
            fwrite(buf, 1, out + crlf, stdout);
        }
        if (crlf) {
            buf[out - 1] = '\n';
        }
        uint32_t len = (uint32_t)n < sizeof(buf) ? (uint32_t)n : (uint32_t)sizeof(buf) - 1;
        len = clean(buf, len);
        if ((uint32_t)n >= sizeof(buf) && len && buf[len - 1] != '\n') {
            buf[len - 1] = '\n';
        }
        portENTER_CRITICAL_SAFE(&s_mux);
        sn_ring_put(&s_ring, buf, len);
        sn_cl_append(&s_live, buf, len);
        portEXIT_CRITICAL_SAFE(&s_mux);
        if (s_depth == 0) {
            s_depth++;
            console_broadcast_log(buf, len, console_usj());
            sapp_log_watch_t w = s_watch;
            if (w) {
                w(buf, len);
            }
            s_depth--;
        }
    }
    return n;
}

void sapp_log_watch(sapp_log_watch_t cb)
{
    s_watch = cb;
}

/* ------------------------------------------------------------- panic */

void __real_esp_panic_handler(panic_info_t *info);

static void append_hex(char *b, size_t *o, size_t cap, const char *label, uint32_t v)
{
    static const char H[] = "0123456789abcdef";
    for (const char *p = label; *p && *o < cap; p++) {
        b[(*o)++] = *p;
    }
    for (int s = 28; s >= 0 && *o < cap; s -= 4) {
        b[(*o)++] = H[(v >> s) & 15];
    }
}

/* Runs in the panic context: no allocation, no locks, no printf. */
void __wrap_esp_panic_handler(panic_info_t *info)
{
    char b[200];
    size_t o = 0, cap = sizeof(b) - 2;
    TaskHandle_t cur = xTaskGetCurrentTaskHandleForCore(info->core);
    const char *task = cur ? pcTaskGetName(cur) : "?";
    const char *parts[] = {"PANIC in ", task ? task : "?", ": ", info->reason ? info->reason : "?", " / ",
                           info->description ? info->description : "", NULL};
    for (int i = 0; parts[i]; i++) {
        for (const char *p = parts[i]; *p && o < cap; p++) {
            b[o++] = *p;
        }
    }
    const RvExcFrame *f = info->frame;
    if (f) {
        append_hex(b, &o, cap, " pc ", (uint32_t)f->mepc);
        append_hex(b, &o, cap, " ra ", (uint32_t)f->ra);
        append_hex(b, &o, cap, " sp ", (uint32_t)f->sp);
        append_hex(b, &o, cap, " mtval ", (uint32_t)f->mtval);
    }
    b[o++] = '\n';
    sn_cl_append(&s_live, b, (uint32_t)o);
    /*
     * No frame pointers on RISC-V, so no real backtrace here: list the words on the stack
     * that look like code addresses (flash text or IRAM). Most are return addresses of the
     * callers; tools/addr2line them against the ELF.
     */
    const uint32_t *sp = f ? (const uint32_t *)f->sp : NULL;
    if (sp && (uint32_t)sp >= 0x4FF00000u && (uint32_t)sp < 0x4FFC0000u - 1024) {
        o = 0;
        const char *lbl = "stack code:";
        for (const char *p = lbl; *p; p++) {
            b[o++] = *p;
        }
        int found = 0;
        for (int i = 0; i < 256 && found < 18; i++) {
            uint32_t w = sp[i];
            if ((w >= 0x40000000u && w < 0x44000000u) || (w >= 0x4FF00000u && w < 0x4FFC0000u && (w & 1) == 0 &&
                                                           w < 0x4FF40000u)) {
                append_hex(b, &o, cap, " ", w);
                found++;
            }
        }
        b[o++] = '\n';
        sn_cl_append(&s_live, b, (uint32_t)o);
    }
    if (g_panic_abort && g_panic_abort_details) {
        o = 0;
        for (const char *p = g_panic_abort_details; *p && o < cap; p++) {
            b[o++] = *p;
        }
        b[o++] = '\n';
        sn_cl_append(&s_live, b, (uint32_t)o);
    }
    /* No DMA may run on into the restart, nor be cut off in the middle of a transfer (sentinel_bus.c). Then the USB
     * controllers go off, and USB-C is the console again. */
    sentinel_bus_quiet_panic();
    sapp_usb_hw_reset();
    __real_esp_panic_handler(info);
}

/* ------------------------------------------------------------- start */

static const char *reason_name(uint32_t r)
{
    switch (r) {
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    default: return "reset";
    }
}

void logring_init(void)
{
    if (s_ring.cap) {
        return;
    }
    esp_reset_reason_t why = esp_reset_reason();
    bool crashed = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT;
    s_crashed_now = crashed;
    /* Owner tag: the launcher and other firmware may leave blocks at the same addresses. */
    sn_cl_boot_t what = sn_cl_boot(&s_live, &s_kept, crashed, (uint32_t)why,
                                   sn_cl_owner(esp_app_get_description()->project_name));
    uint8_t *mem = heap_caps_calloc(1, RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (mem) {
        sn_ring_init(&s_ring, mem, RING_BYTES);
    }
    esp_log_set_vprintf(log_hook);
    ESP_LOGI(TAG, "crash record: %s", what == SN_CL_NEW ? "new" : what == SN_CL_OLD ? "kept from an earlier crash" : "none");
}

size_t logring_tail(char *out, size_t cap, int max_lines)
{
    if (!s_ring.cap || cap == 0) {
        if (cap) {
            out[0] = 0;
        }
        return 0;
    }
    uint8_t *snap = heap_caps_malloc(RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!snap) {
        out[0] = 0;
        return 0;
    }
    sn_ring_t view = {snap, s_ring.cap, 0, 0, 0};
    portENTER_CRITICAL_SAFE(&s_mux);
    memcpy(snap, s_ring.buf, RING_BYTES);
    view.head = s_ring.head;
    view.total = s_ring.total;
    portEXIT_CRITICAL_SAFE(&s_mux);
    uint32_t n = sn_ring_tail_lines(&view, max_lines > 0 ? (uint32_t)max_lines : UINT32_MAX, out, (uint32_t)cap);
    heap_caps_free(snap);
    return n;
}

/*
 * The RTC block does not outlive Sentinel's launcher (it uses the same memory), and after
 * three crashes in a row the launcher is what runs next. So the first start after a crash -
 * still this app - copies the record into NVS, where it stays until "crashlog clear".
 */
static sn_cl_block_t *s_nvs_copy;       /* loaded from NVS when RTC has nothing */

void crashlog_persist(void)
{
    nvs_handle_t h;
    if (nvs_open("sapp_crash", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (s_crashed_now && sn_cl_valid(&s_kept)) {
        nvs_set_blob(h, "rec", &s_kept, sizeof(s_kept));
        nvs_commit(h);
    } else if (!sn_cl_valid(&s_kept)) {
        size_t n = sizeof(sn_cl_block_t);
        sn_cl_block_t *b = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (b && nvs_get_blob(h, "rec", b, &n) == ESP_OK && n == sizeof(*b) && sn_cl_valid(b)) {
            s_nvs_copy = b;
        } else {
            heap_caps_free(b);
        }
    }
    nvs_close(h);
}

static const sn_cl_block_t *kept_record(void)
{
    return sn_cl_valid(&s_kept) ? &s_kept : s_nvs_copy;
}

bool crashlog_summary(char *out, size_t len)
{
    const sn_cl_block_t *k = kept_record();
    if (!k) {
        snprintf(out, len, "none");
        return false;
    }
    snprintf(out, len, "%s, %u bytes kept%s", reason_name(k->h.reason), (unsigned)k->h.length,
             k == s_nvs_copy ? " (from flash)" : "");
    return true;
}

/* ------------------------------------------------------------- commands */

static void print_lines(char *text)
{
    for (char *p = text; *p;) {
        char *e = strchr(p, '\n');
        if (e) {
            *e = 0;
        }
        console_line("| %s", p);
        if (!e) {
            break;
        }
        p = e + 1;
    }
}

/* crashlog [clear]: the last crash and the log lines before it */
static void cmd_crashlog(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "clear")) {
        sn_cl_invalidate(&s_kept);
        heap_caps_free(s_nvs_copy);
        s_nvs_copy = NULL;
        nvs_handle_t h;
        if (nvs_open("sapp_crash", NVS_READWRITE, &h) == ESP_OK) {
            nvs_erase_key(h, "rec");
            nvs_commit(h);
            nvs_close(h);
        }
        console_ok("cleared");
        return;
    }
    const sn_cl_block_t *k = kept_record();
    if (!k) {
        console_ok("no crash kept");
        return;
    }
    static char text[SN_CL_DATA + 1];
    sn_cl_text(k, text, sizeof(text));
    console_line("crash reason %s bytes %u%s", reason_name(k->h.reason), (unsigned)k->h.length,
                 k == s_nvs_copy ? " (from flash)" : "");
    print_lines(text);
    console_ok("crashlog");
}

/* log [N]: the newest N lines of the log (default 40) */
static void cmd_log(int argc, char **argv)
{
    int want = argc > 1 ? atoi(argv[1]) : 40;
    if (want < 1 || want > 1000) {
        console_err("usage: log [1-1000]");
        return;
    }
    char *text = heap_caps_malloc(RING_BYTES + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!text) {
        console_err("no memory");
        return;
    }
    size_t n = logring_tail(text, RING_BYTES + 1, want);
    print_lines(text);
    console_ok("log %u bytes", (unsigned)n);
    heap_caps_free(text);
}

/* crash <panic|abort|twdt>: fail on purpose, to test the evidence path (hidden) */
static void cmd_crash(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    if (strcmp(mode, "panic") && strcmp(mode, "abort") && strcmp(mode, "twdt")) {
        console_err("usage: crash <panic|abort|twdt>");
        return;
    }
    ESP_LOGW(TAG, "crash test requested: %s", mode);
    console_ok("crashing: %s", mode);
    vTaskDelay(pdMS_TO_TICKS(200));
    if (!strcmp(mode, "abort")) {
        abort();
    } else if (!strcmp(mode, "twdt")) {
        esp_task_wdt_add(NULL);
        for (;;) {
        }
    }
    __builtin_trap();
}

void crashlog_register_cmds(void)
{
    console_register("log", "log [N]: newest N log lines (default 40)", cmd_log);
    console_register("crashlog", "crashlog [clear]: the last crash and the log before it", cmd_crashlog);
    console_register("crash", "crash <panic|abort|twdt>: crash on purpose (tests)", cmd_crash);
}
