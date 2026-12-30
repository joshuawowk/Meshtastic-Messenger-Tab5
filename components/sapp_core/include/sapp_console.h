/*
 * Line console shared by every app. The protocol is Sentinel Bootloader's, so the same
 * host tools work: a command is one line; replies are lines starting with "@ " (data),
 * "@ok " (done) or "@err " (failed); binary data comes as "@data <base64>" lines.
 *
 * Commands run one at a time on the console task. A reply goes to the transport the
 * command came from: USB-Serial-JTAG, a TinyUSB CDC port, or a network connection.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*console_fn_t)(int argc, char **argv);
void console_register(const char *name, const char *help, console_fn_t fn);

void console_ok(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void console_err(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void console_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void console_send_blob(const uint8_t *data, size_t len);

/*
 * A transport: where command lines come from and replies go. write() may be called from
 * any task and must not block for long (drop data if nobody is listening).
 */
typedef struct console_tp {
    const char *name;
    void (*write)(struct console_tp *tp, const char *data, size_t len);
    void *ctx;
    bool logs;          /* also receives the log as it is written */
    bool authed;        /* may run commands (network transports start unauthenticated) */
    uint32_t lines;     /* command lines received so far */
    uint32_t commands;  /* of which named a registered command (a modem probe's "AT" does not) */
    /* private */
    char line[512];
    size_t len;
    struct console_tp *next;
} console_tp_t;

void console_tp_add(console_tp_t *tp);
void console_tp_remove(console_tp_t *tp);
/* Bytes received on a transport; complete lines are queued for the console task. */
void console_tp_input(console_tp_t *tp, const char *data, size_t len);
/* The transport of the command now running (NULL outside a command). */
console_tp_t *console_current(void);

/* Send log text to every transport with logs=true except `skip` (called by the log hook). */
void console_broadcast_log(const char *text, size_t len, const console_tp_t *skip);

/*
 * A transport with authed == false may only run the command "auth"; whoever registers that
 * command (the network console) sets console_current()->authed on success.
 */

/* A log line for USB-Serial-JTAG (from the log hook), sent in one piece; false while the port's
 * driver is not installed yet. */
bool console_usj_log(const char *s, size_t n);

/* Start the console task and the USB-Serial-JTAG transport. Called by sapp_init(). */
void console_start(void);
/* The USB-Serial-JTAG transport, to tell it apart in console_current(). */
console_tp_t *console_usj(void);

#ifdef __cplusplus
}
#endif
