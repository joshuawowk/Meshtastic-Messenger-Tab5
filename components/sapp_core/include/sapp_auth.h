/*
 * The app password, for everything that reaches the app over the network (web interface,
 * network console). Setting "admin_pass". If it is not set, a random one is made on first
 * use and shown on the Tab5's screen; there is no default password.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

void sapp_auth_password(char *out, size_t len);
bool sapp_auth_check(const char *password);
esp_err_t sapp_auth_set(const char *password);
/* Called after every successful sapp_auth_set() (console or app), e.g. to drop connections
 * that logged in with the old password. One callback; NULL removes it. */
void sapp_auth_on_change(void (*cb)(void));
/* Fill `out` with `nbytes` random bytes as lower-case hex (2 * nbytes + 1 chars). */
void sapp_random_hex(char *out, size_t nbytes);

#ifdef __cplusplus
}
#endif
