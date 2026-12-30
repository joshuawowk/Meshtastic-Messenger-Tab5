// Local radio transport: runs a Meshtastic node on the Tab5's own LoRa module (mt_radio + mt_node), on its own task.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LOCAL_OFF = 0,
    LOCAL_STARTING,
    LOCAL_READY,
    LOCAL_NO_MODULE, /* no LoRa module answered on the Stamp pads */
    LOCAL_ERROR
} local_state_t;

/* Start the radio task (probe, load identity, run). Call once from app_main when the transport setting is "local".
 * Publishes connection state and everything the node reports into app_state. */
void local_transport_start(void);

/* Broadcast a text on the primary channel and echo it into the message log. Safe from the LVGL task (queues it). */
void local_transport_send_text(const char* text);

local_state_t local_transport_state(void);
/* What became of the identity key (identity_key.h, idkey_result_t); meaningful once the radio is ready. */
int local_transport_identity(void);
/* One line for the Radio screen, e.g. "No LoRa module found on the Stamp pads". Copies into out. */
void local_transport_status_text(char* out, unsigned cap);

#ifdef __cplusplus
}
#endif
