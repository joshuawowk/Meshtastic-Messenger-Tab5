#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "sapp_settings.h"

#define NS "sapp"

static nvs_handle_t s_nvs;
static SemaphoreHandle_t s_lock;

esp_err_t cfg_init(void)
{
    if (s_nvs) {
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateMutex();
    return nvs_open(NS, NVS_READWRITE, &s_nvs);
}

bool cfg_is_secret(const char *key)
{
    size_t n = strlen(key);
    static const char *const sfx[] = {"_pass", "_pw", "_token", "_key"};
    for (size_t i = 0; i < sizeof(sfx) / sizeof(sfx[0]); i++) {
        size_t m = strlen(sfx[i]);
        if (n >= m && !strcmp(key + n - m, sfx[i])) {
            return true;
        }
    }
    return false;
}

bool cfg_get_str(const char *key, char *out, size_t len)
{
    if (len) {
        out[0] = 0;
    }
    if (!s_nvs) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t n = len;
    esp_err_t e = nvs_get_str(s_nvs, key, out, &n);
    xSemaphoreGive(s_lock);
    if (e != ESP_OK && len) {
        out[0] = 0;
    }
    return e == ESP_OK;
}

int32_t cfg_get_int(const char *key, int32_t def)
{
    char buf[16];
    if (!cfg_get_str(key, buf, sizeof(buf)) || !buf[0]) {
        return def;
    }
    char *end;
    long v = strtol(buf, &end, 0);
    return *end ? def : (int32_t)v;
}

esp_err_t cfg_set_str(const char *key, const char *val)
{
    if (!s_nvs) {
        return ESP_ERR_INVALID_STATE;
    }
    if (strlen(key) > NVS_KEY_NAME_MAX_SIZE - 1) {
        return ESP_ERR_INVALID_ARG;     /* NVS would refuse it */
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t e = nvs_set_str(s_nvs, key, val);
    if (e == ESP_OK) {
        e = nvs_commit(s_nvs);
    }
    xSemaphoreGive(s_lock);
    return e;
}

esp_err_t cfg_set_int(const char *key, int32_t val)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "%ld", (long)val);
    return cfg_set_str(key, buf);
}

esp_err_t cfg_erase(const char *key)
{
    if (!s_nvs) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t e = nvs_erase_key(s_nvs, key);
    if (e == ESP_OK) {
        e = nvs_commit(s_nvs);
    }
    xSemaphoreGive(s_lock);
    return e;
}

void cfg_foreach(cfg_iter_fn_t fn, void *arg)
{
    nvs_iterator_t it = NULL;
    if (nvs_entry_find(NVS_DEFAULT_PART_NAME, NS, NVS_TYPE_STR, &it) != ESP_OK) {
        return;
    }
    do {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        char val[128];
        cfg_get_str(info.key, val, sizeof(val));
        fn(info.key, val, arg);
    } while (nvs_entry_next(&it) == ESP_OK);
    nvs_release_iterator(it);
}
