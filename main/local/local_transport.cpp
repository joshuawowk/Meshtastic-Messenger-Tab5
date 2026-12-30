// Local radio transport implementation. See local_transport.h.
// SPDX-License-Identifier: GPL-3.0-only
#include "local_transport.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app_state.h"
#include "bootloader_random.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mesh_proto.h"
#include "mesh_sink.h"
#include "mt_node.h"
#include "mt_radio.h"
#include "nvs.h"
#include "identity_key.h"

static const char* TAG = "local";
static const char* NS = "mtlocal"; // NVS namespace: "priv" (32-byte X25519 key), optional "lname" / "sname"

namespace {

constexpr uint32_t kDbCapacity = 100;
constexpr uint32_t kHistoryCapacity = 128;
constexpr int kTextQueue = 4;
constexpr size_t kTextMax = MT_NODE_MAX_TEXT + 1;
constexpr uint32_t kTxTimeoutMs = 8000;
constexpr uint32_t kMaxWaitMs = 100;

struct TextMsg { char text[kTextMax]; };

volatile local_state_t s_state = LOCAL_OFF;
char s_status[128] = "";
QueueHandle_t s_text_q = nullptr;
mt_radio_t* s_radio = nullptr;
mt_node_t* s_node = nullptr;

void set_status(local_state_t st, const char* text, conn_state_t conn, const char* stage)
{
    s_state = st;
    snprintf(s_status, sizeof(s_status), "%s", text);
    app_state_set_conn(conn, stage);
}

uint32_t node_random(void*) { return esp_random(); }

void to_phone(void*, const uint8_t* data, size_t len) { mesh_sink_feed(data, len); }

uint32_t now_ms() { return (uint32_t)(esp_timer_get_time() / 1000); }

idkey_result_t s_identity = IDKEY_LOADED;

/* The identity key's store (identity_key.h). ctx: the open NVS handle, 0 when NVS could not be opened. */
idkey_io_t key_read(void* ctx, uint8_t key[32])
{
    nvs_handle_t h = *(nvs_handle_t*)ctx;
    if (!h) return IDKEY_IO_ERROR;
    size_t len = 32;
    esp_err_t e = nvs_get_blob(h, "priv", key, &len);
    if (e == ESP_OK) return len == 32 ? IDKEY_IO_OK : IDKEY_IO_DAMAGED;
    if (e == ESP_ERR_NVS_NOT_FOUND) return IDKEY_IO_NOT_FOUND;
    if (e == ESP_ERR_NVS_INVALID_LENGTH) return IDKEY_IO_DAMAGED;
    ESP_LOGE(TAG, "read identity key: %s", esp_err_to_name(e));
    return IDKEY_IO_ERROR;
}

bool key_write(void* ctx, const uint8_t key[32])
{
    nvs_handle_t h = *(nvs_handle_t*)ctx;
    if (!h) return false;
    esp_err_t e = nvs_set_blob(h, "priv", key, 32);
    if (e == ESP_OK) e = nvs_commit(h);
    if (e != ESP_OK) ESP_LOGE(TAG, "store identity key: %s", esp_err_to_name(e));
    return e == ESP_OK;
}

bool key_usable(uint8_t key[32])
{
    uint8_t copy[32], pub[32];
    memcpy(copy, key, 32);
    bool ok = mt_node_make_keypair(copy, key, pub) == 0;
    memset(copy, 0, sizeof(copy));
    return ok;
}

/* The ESP32-P4 has no radio, so once the app runs, ESP-IDF calls the output of esp_random() truly random only while
 * an entropy source is on. This one takes the ADC. With ESP-IDF 5.4.4, which this app builds with,
 * bootloader_random_disable() takes back only four analog settings: the ADC's clocks and timer stay on. The app uses no
 * ADC (the Tab5's battery monitor is on I2C); code that adds one has to set it up itself. */
void rng_on(void*) { bootloader_random_enable(); }
void rng_wait(void*, unsigned ms) { vTaskDelay(pdMS_TO_TICKS(ms) + 1); } // + 1: the first tick is partial
void rng_fill(void*, void* out, size_t len) { esp_fill_random(out, len); }
void rng_off(void*) { bootloader_random_disable(); }
constexpr idkey_rng_t kKeyRng = {rng_on, rng_wait, rng_fill, rng_off};

/* Runs only when identity_key_load() finds no usable key. */
bool key_make(uint8_t key[32])
{
    struct { int64_t uptime_us; int64_t unix_s; uint8_t mac[8]; } other = {};
    other.uptime_us = esp_timer_get_time();
    other.unix_s = time(nullptr);
    esp_efuse_mac_get_default(other.mac);
    for (int tries = 0; tries < 8; tries++) {
        uint8_t seed[32], pub[32];
        identity_key_seed(&kKeyRng, nullptr, &other, sizeof(other), seed);
        bool ok = mt_node_make_keypair(seed, key, pub) == 0;
        memset(seed, 0, sizeof(seed));
        if (ok) return true;
    }
    return false;
}

constexpr idkey_ops_t kKeyOps = {key_read, key_write, key_usable, key_make};

void send_want_config(uint32_t id)
{
    uint8_t buf[16];
    size_t n = mesh_encode_want_config(id, buf, sizeof(buf));
    if (n) mt_node_to_radio(s_node, now_ms(), buf, n);
}

/* Transmit everything that is due. Listens first (channel activity) and backs off a little when the channel is busy. */
void flush_tx()
{
    uint8_t frame[255];
    size_t len;
    while (mt_node_poll_tx(s_node, now_ms(), frame, sizeof(frame), &len)) {
        for (int i = 0; i < 3 && mt_radio_channel_busy(s_radio) == 1; i++) vTaskDelay(pdMS_TO_TICKS(30 + (esp_random() % 120)));
        int64_t t0 = esp_timer_get_time();
        int rc = mt_radio_transmit(s_radio, frame, len, kTxTimeoutMs);
        uint32_t air = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        if (rc != MT_RADIO_OK) ESP_LOGW(TAG, "transmit failed: %d (radiolib %d)", rc, mt_radio_last_error(s_radio));
        mt_node_tx_done(s_node, air);
    }
}

void radio_task(void*)
{
    set_status(LOCAL_STARTING, "Starting the LoRa module...", CONN_CONNECTING, "LORA START");

    int err = 0;
    s_radio = mt_radio_open(nullptr, &err); // opened on this task: the radio interrupt wakes it
    if (!s_radio) {
        if (err == MT_RADIO_ERR_NOT_FOUND)
            set_status(LOCAL_NO_MODULE, "No LoRa module found on the Stamp pads", CONN_ERROR, "NO LORA");
        else
            set_status(LOCAL_ERROR, "LoRa module found but it would not start", CONN_ERROR, "LORA ERROR");
        vTaskDelete(nullptr);
        return;
    }

    mt_node_config_t cfg;
    mt_node_config_defaults(&cfg);
    esp_efuse_mac_get_default(cfg.mac);
    cfg.tx_power_dbm = 22;
    nvs_handle_t h = 0;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) h = 0;
    s_identity = identity_key_load(&kKeyOps, &h, cfg.private_key);
    cfg.has_private_key = identity_key_usable(s_identity);
    if (h) {
        size_t l = sizeof(cfg.long_name);
        if (nvs_get_str(h, "lname", cfg.long_name, &l) != ESP_OK) cfg.long_name[0] = 0;
        l = sizeof(cfg.short_name);
        if (nvs_get_str(h, "sname", cfg.short_name, &l) != ESP_OK) cfg.short_name[0] = 0;
        nvs_close(h);
    }
    cfg.db = (mt_nodedb_entry_t*)heap_caps_calloc(kDbCapacity, sizeof(mt_nodedb_entry_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    cfg.db_capacity = cfg.db ? kDbCapacity : 0;
    cfg.history = (mt_dedup_entry_t*)heap_caps_calloc(kHistoryCapacity, sizeof(mt_dedup_entry_t), MALLOC_CAP_8BIT);
    cfg.history_capacity = kHistoryCapacity;
    cfg.random32 = node_random;
    cfg.to_phone = to_phone;
    s_node = cfg.history ? mt_node_create(&cfg) : nullptr;
    memset(cfg.private_key, 0, sizeof(cfg.private_key));
    if (!s_node || mt_radio_configure(s_radio, mt_node_radio_plan(s_node)) != MT_RADIO_OK ||
        mt_radio_start_receive(s_radio) != MT_RADIO_OK) {
        set_status(LOCAL_ERROR, "Could not start the local node", CONN_ERROR, "LORA ERROR");
        mt_radio_close(s_radio);
        s_radio = nullptr;
        vTaskDelete(nullptr);
        return;
    }

    const mt_radio_plan_t* plan = mt_node_radio_plan(s_node);
    ESP_LOGI(TAG, "node !%08x on %s, %.3f MHz BW%u SF%u CR4/%u", (unsigned)mt_node_num(s_node),
             mt_radio_chip_name(mt_radio_chip(s_radio)), plan->freq_hz / 1e6, (unsigned)plan->bw_hz, plan->sf, plan->cr);
    mt_node_start(s_node, now_ms());
    send_want_config(1); /* publishes MyNodeInfo, our NodeInfo, the channel, and (none yet) other nodes */
    char st[128];
    const char* notice = identity_key_notice(s_identity);
    snprintf(st, sizeof(st), "Local LoRa: %s%s%s", mt_radio_chip_name(mt_radio_chip(s_radio)), notice ? "\n" : "",
             notice ? notice : "");
    set_status(LOCAL_READY, st, CONN_READY, identity_key_stage(s_identity));

    uint8_t frame[255];
    for (;;) {
        uint32_t wake = mt_node_next_wake_ms(s_node, now_ms());
        mt_radio_wait(s_radio, wake < kMaxWaitMs ? wake : kMaxWaitMs);

        size_t len;
        float snr;
        int rssi;
        while (mt_radio_read_frame(s_radio, frame, sizeof(frame), &len, &snr, &rssi) == 1)
            mt_node_rx(s_node, now_ms(), frame, len, snr, rssi);

        TextMsg m;
        while (xQueueReceive(s_text_q, &m, 0) == pdTRUE) {
            int rc = mt_node_send_text(s_node, now_ms(), MT_BROADCAST, m.text, strlen(m.text), false, nullptr);
            if (rc != MT_NODE_OK) ESP_LOGW(TAG, "send_text: %d", rc);
        }

        time_t t = time(nullptr);
        if (t > 1700000000) mt_node_set_unix_time(s_node, now_ms(), (uint32_t)t);
        mt_node_tick(s_node, now_ms());
        flush_tx();
    }
}

} // namespace

void local_transport_start(void)
{
    if (s_text_q) return;
    s_text_q = xQueueCreate(kTextQueue, sizeof(TextMsg));
    if (!s_text_q) { ESP_LOGE(TAG, "queue alloc failed"); return; }
    if (xTaskCreate(radio_task, "local_radio", 12288, nullptr, 5, nullptr) != pdPASS) ESP_LOGE(TAG, "task create failed");
}

void local_transport_send_text(const char* text)
{
    if (!text || !text[0] || s_state != LOCAL_READY || !s_text_q) return;
    TextMsg m;
    snprintf(m.text, sizeof(m.text), "%s", text);
    if (xQueueSend(s_text_q, &m, 0) != pdTRUE) { ESP_LOGW(TAG, "text queue full; dropped"); return; }
    app_state_add_message(mesh_sink_my_num(), MESH_BROADCAST, m.text, true, esp_timer_get_time()); /* local echo, as the BLE transport does */
}

local_state_t local_transport_state(void) { return s_state; }

int local_transport_identity(void) { return (int)s_identity; }

void local_transport_status_text(char* out, unsigned cap)
{
    if (!out || cap == 0) return;
    snprintf(out, cap, "%s", s_state == LOCAL_OFF ? "Local radio is not running" : s_status);
}
