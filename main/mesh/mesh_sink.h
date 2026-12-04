// FromRadio sink: decode one FromRadio protobuf and publish it into app_state (used by the local radio transport).
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Feed one raw FromRadio protobuf (what the BLE transport reads from the FromRadio characteristic). Uses the same
 * decoder (mesh_proto) and the same app_state publishers as ble_transport.cpp's handle_event. Any task may call it. */
void mesh_sink_feed(const uint8_t* data, size_t len);
/* Our own node number as the sink learned it from MyNodeInfo (0 before that). */
uint32_t mesh_sink_my_num(void);
#ifdef __cplusplus
}
#endif
