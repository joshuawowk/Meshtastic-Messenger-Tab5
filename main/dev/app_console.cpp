// See app_console.h. The reply formats are the ones sentinelctl.py reads. Nothing here prints a message
// text, a key or a node name; `shot` pictures whatever is on the screen.
// SPDX-License-Identifier: GPL-3.0-only
#include "app_console.h"

#include <cstdlib>
#include <cstring>

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "lvgl_port.h"

#include "app_state.h"
#include "keypad.h"
#include "local_transport.h"
#include "sapp.h"
#include "sapp_console.h"
#include "settings.h"
#include "ui_shell.h"

namespace {

constexpr uint32_t LOCK_MS = 2000;

bool lock_ui()
{
    if (lvgl_port_lock(LOCK_MS)) return true;
    console_err("the UI is busy");
    return false;
}

/* ---- shot: LVGL's render of the screen, run-length encoded RGB565: (count - 1) u16 LE, pixel u16 LE ---- */

size_t rle16(const uint16_t* px, size_t n, uint8_t* out, size_t cap)
{
    size_t o = 0, i = 0;
    while (i < n) {
        uint16_t c = px[i];
        size_t run = 1;
        while (i + run < n && px[i + run] == c && run < 65536) run++;
        if (o + 4 > cap) return 0;
        out[o++] = (uint8_t)(run - 1);
        out[o++] = (uint8_t)((run - 1) >> 8);
        out[o++] = (uint8_t)c;
        out[o++] = (uint8_t)(c >> 8);
        i += run;
    }
    return o;
}

void cmd_shot(int, char**)
{
    if (!lock_ui()) return;
    const int w = lv_display_get_horizontal_resolution(nullptr);
    const int h = lv_display_get_vertical_resolution(nullptr);
    const uint32_t stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
    const size_t bytes = (size_t)stride * h;
    const size_t cap = (size_t)w * h * 4 / 3 + 64;
    void* pix = heap_caps_aligned_alloc(128, bytes, MALLOC_CAP_SPIRAM);
    uint8_t* enc = (uint8_t*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    lv_draw_buf_t db;
    bool ok = pix && enc && stride == (uint32_t)w * 2 &&
              lv_draw_buf_init(&db, w, h, LV_COLOR_FORMAT_RGB565, stride, pix, bytes) == LV_RESULT_OK &&
              lv_snapshot_take_to_draw_buf(lv_screen_active(), LV_COLOR_FORMAT_RGB565, &db) == LV_RESULT_OK;
    lvgl_port_unlock();
    size_t len = ok ? rle16((const uint16_t*)pix, (size_t)w * h, enc, cap) : 0;
    if (len) {
        console_line("image ui %d %d rle16 %u 0", w, h, (unsigned)len);
        console_send_blob(enc, len);
        console_ok("shot");
    } else {
        console_err("shot failed");
    }
    heap_caps_free(pix);
    heap_caps_free(enc);
}

/* ---- tap: a second pointer input device that plays one touch ---- */

struct {   /* LVGL lock held for every access */
    int32_t x, y;
    uint32_t ms, since;
    bool active, seen;
} s_tap;

void tap_read(lv_indev_t*, lv_indev_data_t* data)
{
    data->point.x = s_tap.x;
    data->point.y = s_tap.y;
    data->state = LV_INDEV_STATE_RELEASED;
    if (!s_tap.active) return;
    if (!s_tap.seen) {              /* pressed for at least one read, however short the tap */
        s_tap.seen = true;
        s_tap.since = lv_tick_get();
    } else if (lv_tick_elaps(s_tap.since) >= s_tap.ms) {
        s_tap.active = false;
        return;
    }
    data->state = LV_INDEV_STATE_PRESSED;
}

void cmd_tap(int argc, char** argv)
{
    if (argc < 3) {
        console_err("usage: tap <x> <y> [ms]");
        return;
    }
    int ms = argc > 3 ? atoi(argv[3]) : 80;
    if (ms < 1 || ms > 5000) ms = 80;
    if (!lock_ui()) return;
    s_tap = {atoi(argv[1]), atoi(argv[2]), (uint32_t)ms, 0, true, false};
    lvgl_port_unlock();
    for (int waited = 0; waited < ms + 1000; waited += 20) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (!lock_ui()) return;
        bool active = s_tap.active;
        lvgl_port_unlock();
        if (!active) {
            console_ok("tap");
            return;
        }
    }
    console_err("tap not taken");
}

/* ---- kbd: keys as the Tab5 Keyboard would send them ---- */

bool attach_keyboard()   /* also without the keyboard; does nothing when it is already there */
{
    if (!lock_ui()) return false;
    lv_indev_t* k = keypad_create(ui_kbd_attach(), ui_kbd_filter);
    lvgl_port_unlock();
    if (!k) console_err("no keypad");
    return k != nullptr;
}

void press(uint8_t modifier, uint8_t usage)
{
    keypad_feed(modifier, usage);
    keypad_feed(0, 0);
    vTaskDelay(pdMS_TO_TICKS(80));   /* the queue holds 32: let LVGL read this one */
}

void cmd_kbd(int argc, char** argv)
{
    if (argc > 2 && !strcmp(argv[1], "key")) {
        if (!attach_keyboard()) return;
        uint8_t code = (uint8_t)strtol(argv[2], nullptr, 0);
        press(argc > 3 ? (uint8_t)strtol(argv[3], nullptr, 0) : 0, code);
        console_ok("kbd key 0x%02x", code);
        return;
    }
    if (argc > 2 && !strcmp(argv[1], "type")) {
        if (!attach_keyboard()) return;
        int n = 0;
        for (const char* p = argv[2]; *p; p++) {
            for (int i = 0; i < 2 * 0x35; i++) {   /* usages 0x04-0x38, without and with Shift */
                uint8_t mod = i < 0x35 ? 0 : 0x02, code = 0x04 + i % 0x35;
                if (keypad_translate(mod, code) == (uint32_t)(unsigned char)*p) {
                    press(mod, code);
                    n++;
                    break;
                }
            }
        }
        console_ok("kbd typed %d", n);
        return;
    }
    if (argc > 1) {
        console_err("usage: kbd [key <code> [mod] | type <text>]");
        return;
    }
    if (!lock_ui()) return;
    int controls = ui_kbd_controls();
    lvgl_port_unlock();
    console_ok("kbd focus %d controls", controls);
}

void cmd_meshtastic(int, char**)
{
    static app_snapshot_t s;   /* console task only; too big to count on its stack */
    app_state_snapshot(&s);
    if (!lock_ui()) return;
    uint32_t bubbles = ui_chat_bubbles();
    lvgl_port_unlock();
    const bool local = settings_get_transport() == TRANSPORT_LOCAL;
    console_line("transport %s", local ? "local" : "ble");
    console_line("linked %d conn_state %d", conn_is_linked(s.state), (int)s.state);
    if (local) console_line("local_radio %d identity_key %d", (int)local_transport_state(), local_transport_identity());
    console_line("nodes %lu messages %lu bubbles %lu", (unsigned long)s.node_count,
                 (unsigned long)app_state_msg_total(), (unsigned long)bubbles);
    console_ok("meshtastic");
}

}  // namespace

void app_console_start(void)
{
    static const sapp_info_t info = {"Meshtastic Messenger", "meshtastic"};
    if (lvgl_port_lock(LOCK_MS)) {
        lv_indev_t* tap = lv_indev_create();
        if (tap) {
            lv_indev_set_type(tap, LV_INDEV_TYPE_POINTER);
            lv_indev_set_read_cb(tap, tap_read);
        }
        lvgl_port_unlock();
    }
    sapp_init(&info);
    console_register("shot", "shot: the screen (for sentinelctl.py shot)", cmd_shot);
    console_register("tap", "tap <x> <y> [ms]: inject a touch", cmd_tap);
    console_register("kbd", "kbd [key <code> [mod] | type <text>]: the focus group, or inject keys", cmd_kbd);
    console_register("meshtastic", "meshtastic: radio and message counts (no texts, keys or names)", cmd_meshtastic);
}
