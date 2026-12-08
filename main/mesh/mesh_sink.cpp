// FromRadio sink for the local radio transport; mirrors the event handling of ble_transport.cpp (without BLE state).
// SPDX-License-Identifier: GPL-3.0-only
#include "mesh_sink.h"

#include "app_state.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mesh_proto.h"

static const char* TAG = "mesh_sink";
static uint32_t s_my_num = 0;

uint32_t mesh_sink_my_num(void) { return s_my_num; }

void mesh_sink_feed(const uint8_t* data, size_t len)
{
    if (!data || len == 0 || len > 0xFFFF) return;
    mesh_event_t ev;
    mesh_decode_fromradio(data, (uint16_t)len, &ev);
    int64_t t = esp_timer_get_time();
    switch (ev.kind) {
    case MESH_EV_DECODE_FAIL:
        ESP_LOGW(TAG, "FromRadio decode failed (%u bytes)", (unsigned)len);
        break;
    case MESH_EV_MY_INFO:
        s_my_num = ev.u.my_num;
        app_state_set_myinfo(s_my_num, nullptr, nullptr);
        break;
    case MESH_EV_NODE_INFO: {
        const mesh_node_t* n = &ev.u.node;
        app_state_upsert_node(n->num, n->long_name, n->short_name, n->snr, n->hops, n->hops_valid, n->has_user, t);
        if (n->has_position) app_state_set_node_position(n->num, &n->position, t);
        if (n->has_metrics) app_state_set_node_metrics(n->num, &n->metrics, t);
        if (n->num == s_my_num && n->has_user) app_state_set_myinfo(n->num, n->long_name, n->short_name);
        break;
    }
    case MESH_EV_TEXT:
        app_state_add_message(ev.u.text.from, ev.u.text.to, ev.u.text.text, ev.u.text.from == s_my_num, t);
        break;
    case MESH_EV_POSITION:
        app_state_set_node_position(ev.u.position.from, &ev.u.position.pos, t);
        break;
    case MESH_EV_TELEMETRY:
        app_state_set_node_metrics(ev.u.telemetry.from, &ev.u.telemetry.metrics, t);
        break;
    default:
        break;
    }
}
