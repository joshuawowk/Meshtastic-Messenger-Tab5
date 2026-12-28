#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "sapp.h"
#include "sapp_settings.h"

/*
 * Settings from the SD card: /sdcard/sentinel/<app id>.ini, KEY=VALUE per line, the same
 * format as Sentinel's config.ini (blank lines and lines starting with # or ; are ignored,
 * a value may be "quoted"). Read once: afterwards the file is renamed to <id>.ini.done and
 * every secret value in it (keys ending in _pass, _pw, _token, _key) is overwritten with
 * spaces, so a password does not stay on the card. Values are never logged.
 */
static const char *TAG = "sdcfg";

static bool valid_key(const char *k)
{
    size_t n = strlen(k);
    if (n == 0 || n > 15) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!(islower((unsigned char)k[i]) || isdigit((unsigned char)k[i]) || k[i] == '_')) {
            return false;
        }
    }
    return true;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) {
        s++;
    }
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) {
        *--e = 0;
    }
    return s;
}

int sapp_sdcfg_import(const char *mount)
{
    char path[96], done[104];
    snprintf(path, sizeof(path), "%s/sentinel/%s.ini", mount, sapp_info()->id);
    FILE *f = fopen(path, "r+");
    if (!f) {
        return 0;
    }
    int imported = 0, lineno = 0;
    char line[256];
    long pos = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        long next = ftell(f);
        char *p = trim(line);
        char *eq = strchr(p, '=');
        if (*p && *p != '#' && *p != ';' && eq) {
            *eq = 0;
            char *key = trim(p), *val = trim(eq + 1);
            for (char *k = key; *k; k++) {
                *k = (char)tolower((unsigned char)*k);
            }
            size_t vl = strlen(val);
            if (vl >= 2 && val[0] == '"' && val[vl - 1] == '"') {
                val[vl - 1] = 0;
                val++;
            }
            if (!valid_key(key)) {
                ESP_LOGW(TAG, "%s line %d: not a setting name, skipped", path, lineno);
            } else if (cfg_set_str(key, val) == ESP_OK) {
                imported++;
                ESP_LOGI(TAG, "imported %s", key);
                if (cfg_is_secret(key)) {
                    /* Blank the value in place: from after '=' to the end of the line. */
                    long vstart = pos + (long)(eq + 1 - line);
                    long vend = next;
                    fseek(f, vstart, SEEK_SET);
                    for (long i = vstart; i < vend - 1; i++) {
                        fputc(' ', f);
                    }
                    fflush(f);
                    fseek(f, next, SEEK_SET);
                }
            }
        }
        pos = next;
    }
    fclose(f);
    snprintf(done, sizeof(done), "%s.done", path);
    remove(done);
    rename(path, done);
    ESP_LOGI(TAG, "%d settings from %s", imported, path);
    return imported;
}
