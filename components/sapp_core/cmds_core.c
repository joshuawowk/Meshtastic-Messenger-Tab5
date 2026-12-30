#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "sapp.h"
#include "sapp_console.h"
#include "sapp_log.h"
#include "sapp_settings.h"

/* info: what is running and how it is doing */
static void cmd_info(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const esp_app_desc_t *d = esp_app_get_description();
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_BASE);
    console_line("app %s project %s version %s idf %s", sapp_info()->name, d->project_name, d->version, d->idf_ver);
    console_line("built %s %s", d->date, d->time);
    console_line("chip esp32p4 v%d.%d cores %d mac %02x:%02x:%02x:%02x:%02x:%02x", chip.revision / 100,
                 chip.revision % 100, chip.cores, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    console_line("mode %s reset %s", sapp_under_sentinel() ? "sentinel" : "standalone", sapp_reset_reason_str());
    console_line("usb_c %s", sapp_usb_c_is_otg() ? "otg" : "console");
    console_line("heap_internal %u min %u largest_dma %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    console_line("heap_psram %u min %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    char crash[48];
    crashlog_summary(crash, sizeof(crash));
    console_line("last_crash %s", crash);
    console_line("uptime_ms %lld", (long long)(esp_timer_get_time() / 1000));
    console_ok("info");
}

/* launcher: back to Sentinel's launcher */
static void cmd_launcher(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    console_ok("launcher");
    vTaskDelay(pdMS_TO_TICKS(100));     /* let the reply out */
    sapp_return_to_launcher();
}

static void cmd_restart(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    console_ok("restart");
    vTaskDelay(pdMS_TO_TICKS(100));
    sapp_restart();
}

/* logs on|off: stream the log to this connection as it is written */
static void cmd_logs(int argc, char **argv)
{
    console_tp_t *tp = console_current();
    if (argc > 1 && tp) {
        tp->logs = !strcmp(argv[1], "on");
    }
    console_ok("logs %s", tp && tp->logs ? "on" : "off");
}

static void cfg_print(const char *key, const char *val, void *arg)
{
    (void)arg;
    console_line("%s %s", key, cfg_is_secret(key) ? (val[0] ? "<set>" : "<empty>") : val);
}

/*
 * cfg              list settings (secrets as <set>)
 * cfg KEY          one setting
 * cfg KEY VALUE    set it ("" for empty)
 * cfg -d KEY       remove it
 */
static void cmd_cfg(int argc, char **argv)
{
    if (argc == 1) {
        cfg_foreach(cfg_print, NULL);
        console_ok("cfg");
        return;
    }
    if (argc == 3 && !strcmp(argv[1], "-d")) {
        esp_err_t e = cfg_erase(argv[2]);
        if (e == ESP_OK) {
            console_ok("cfg %s removed", argv[2]);
        } else {
            console_err("cfg %s: %s", argv[2], esp_err_to_name(e));
        }
        return;
    }
    if (argc == 2) {
        char val[128];
        if (!cfg_get_str(argv[1], val, sizeof(val))) {
            console_err("cfg %s not set", argv[1]);
        } else {
            console_ok("cfg %s %s", argv[1], cfg_is_secret(argv[1]) ? "<set>" : val);
        }
        return;
    }
    esp_err_t e = cfg_set_str(argv[1], argv[2]);
    if (e == ESP_OK) {
        console_ok("cfg %s set", argv[1]);
    } else {
        console_err("cfg %s: %s", argv[1], esp_err_to_name(e));
    }
}

/* tasks: stack headroom of every task */
static void cmd_tasks(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t *st = malloc(sizeof(TaskStatus_t) * (n + 4));
    if (!st) {
        console_err("no memory");
        return;
    }
    n = uxTaskGetSystemState(st, n + 4, NULL);
    for (UBaseType_t i = 0; i < n; i++) {
        console_line("%-16s prio %2u stack_free %5u", st[i].pcTaskName, (unsigned)st[i].uxCurrentPriority,
                     (unsigned)st[i].usStackHighWaterMark);
    }
    free(st);
    console_ok("tasks %u", (unsigned)n);
}

void sapp_auth_register_cmds(void);
void crashlog_register_cmds(void);

void cmds_core_register(void)
{
    sapp_auth_register_cmds();
    crashlog_register_cmds();
    console_register("info", "info: app, chip, memory, uptime", cmd_info);
    console_register("launcher", "launcher: return to Sentinel", cmd_launcher);
    console_register("restart", "restart: restart this app", cmd_restart);
    console_register("logs", "logs on|off: stream the log to this connection", cmd_logs);
    console_register("cfg", "cfg [KEY [VALUE]] | cfg -d KEY: settings", cmd_cfg);
    console_register("tasks", "tasks: stack headroom per task", cmd_tasks);
}
