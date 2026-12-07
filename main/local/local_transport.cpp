// Local radio transport implementation. See local_transport.h.
// SPDX-License-Identifier: GPL-3.0-only
#include "local_transport.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app_state.h"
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
char s_status[64] = "";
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

/* Load the private key from NVS, or make a new one and store it. Returns true when `priv` is usable. */
bool load_or_make_key(nvs_handle_t h, uint8_t priv[32])
{
    size_t len = 32;
    if (h && nvs_get_blob(h, "priv", priv, &len) == ESP_OK && len == 32) {
        uint8_t pub[32];
        uint8_t copy[32];
        memcpy(copy, priv, 32);
        if (mt_node_make_keypair(copy, priv, pub) == 0) return true; /* validates the stored key */
    }
    for (int tries = 0; tries < 8; tries++) {
        uint8_t seed[32], pub[32];
        esp_fill_random(seed, sizeof(seed));
        if (mt_node_make_keypair(seed, priv, pub) == 0) {
            memset(seed, 0, sizeof(seed));
            if (h) {
                nvs_set_blob(h, "priv", priv, 32);
                nvs_commit(h);
            }
            return true;
        }
    }
    return false;
}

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
    cfg.has_private_key = load_or_make_key(h, cfg.private_key);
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
    char st[64];
    snprintf(st, sizeof(st), "Local LoRa: %s", mt_radio_chip_name(mt_radio_chip(s_radio)));
    set_status(LOCAL_READY, st, CONN_READY, "READY");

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

void local_transport_status_text(char* out, unsigned cap)
{
    if (!out || cap == 0) return;
    snprintf(out, cap, "%s", s_state == LOCAL_OFF ? "Local radio is not running" : s_status);
}
