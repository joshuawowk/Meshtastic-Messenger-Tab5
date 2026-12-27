/*
 * Meshtastic Messenger — launcher detection and return. See launcher.h.
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include "launcher.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "sentinel_leave.h"

static const char* TAG = "launcher";

launcher_kind_t launcher_kind(void)
{
    static int s_kind = -1;
    if (s_kind < 0) {
        const esp_partition_t* run = esp_ota_get_running_partition();
        const esp_partition_t* factory =
            esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
        if (!run || run->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) s_kind = LAUNCHER_NONE;
        else if (!factory) s_kind = LAUNCHER_SENTINEL;
        else s_kind = LAUNCHER_OTHER;
        ESP_LOGI(TAG, "running from %s: %s", run ? run->label : "?",
                 s_kind == LAUNCHER_NONE ? "flashed on its own"
                 : s_kind == LAUNCHER_SENTINEL ? "started by Sentinel" : "started by a launcher");
    }
    return (launcher_kind_t)s_kind;
}

const char* launcher_name(void)
{
    switch (launcher_kind()) {
    case LAUNCHER_SENTINEL: return "Sentinel";
    case LAUNCHER_OTHER: return "Launcher";
    default: return nullptr;
    }
}

void launcher_return(void)
{
    if (launcher_kind() == LAUNCHER_NONE) return;
    const esp_partition_t* otadata =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
    if (otadata) {
        esp_err_t err = esp_partition_erase_range(otadata, 0, otadata->size);
        if (err != ESP_OK) ESP_LOGE(TAG, "erase otadata: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "returning to %s", launcher_name());
    sentinel_leave();
}
