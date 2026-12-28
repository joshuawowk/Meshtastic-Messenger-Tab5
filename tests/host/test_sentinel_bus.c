/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Joshua Wowk
 *
 * Host test of sentinel_bus.h: the DMA masters all stop before the first wait and are reset only after the last one; and
 * a dead bus resets the chip once, whatever the RTC memory holds, never in a loop. As sentinel-components'
 * tests/host/test_bus_quiet.c.
 */
#include <stdio.h>
#include <string.h>
#define SENTINEL_BUS_HOST_TEST
#include "sentinel_bus.h"

static int s_failed;
#define CHECK(c) do { if (!(c)) { s_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static char s_steps[200];
static int s_us, s_idle_at[3];
static bool s_on[3];

static void step(char what, int i)
{
    size_t n = strlen(s_steps);
    s_steps[n] = what;
    s_steps[n + 1] = (char)('0' + i);
    s_steps[n + 2] = 0;
}
void esp_rom_delay_us(uint32_t us) { s_us += (int)us; }

#define MASTER(i) \
    static bool on##i(void) { return s_on[i]; } \
    static void stop##i(void) { CHECK(s_us == 0); step('s', i); } \
    static bool idle##i(void) { return s_us >= s_idle_at[i]; } \
    static void reset##i(void) { step('r', i); }
MASTER(0) MASTER(1) MASTER(2)
static const bus_master_t M[] = {{on0, stop0, idle0, reset0}, {on1, stop1, idle1, reset1}, {on2, stop2, idle2, reset2}};

static uint32_t quiet(int a, int b, int c)      /* idle after so many us; -1: no clock */
{
    int at[3] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        s_on[i] = at[i] >= 0;
        s_idle_at[i] = at[i];
    }
    s_us = 0;
    s_steps[0] = 0;
    return bus_quiet_run(M, 3);
}

static uint32_t s_why;
static bus_start_t start(bus_heal_t *s, bool alive, bool after, uint32_t why)
{
    s_why = why;                /* what ESP-IDF says, unless the step knows better */
    bus_start_t r = bus_heal_step(s, alive, after, &s_why);
    if (r == BUS_RESET) {
        bus_heal_why(s, why);
    }
    return r;
}

int main(void)
{
    CHECK(quiet(0, 0, 0) == 0 && s_us == 0 && !strcmp(s_steps, "s0s1s2r0r1r2"));
    CHECK(quiet(5, 90, 40) == 0 && s_us == 90 && !strcmp(s_steps, "s0s1s2r0r1r2"));
    CHECK(quiet(-1, 7, -1) == 0 && s_us == 7 && !strcmp(s_steps, "s1r1"));      /* no register of the others is touched */
    CHECK(quiet(-1, -1, -1) == 0 && s_us == 0 && !s_steps[0]);
    /* One that never comes to rest is reset all the same, after the limit, and reported. */
    CHECK(quiet(3, 1000000, 4) == 2 && s_us == BUS_IDLE_US && !strcmp(s_steps, "s0s1s2r0r1r2"));

    enum { SW = 3, PANIC = 4, WDT = 7 };
    bus_heal_t s;
    memset(&s, 0xA5, sizeof(s));                /* power-on */
    CHECK(start(&s, true, false, SW) == BUS_GOOD && s_why == SW);
    /* Dead after a panic: one reset. The start after it says "panic", not "watchdog"; the one after that is like any. */
    CHECK(start(&s, false, false, PANIC) == BUS_RESET);
    CHECK(start(&s, true, true, WDT) == BUS_HEALED && s_why == PANIC);
    CHECK(start(&s, true, true, WDT) == BUS_GOOD && s_why == WDT);
    /* Dead still after the reset: the app goes on without, and the next start may try again, once. */
    CHECK(start(&s, false, false, SW) == BUS_RESET);
    CHECK(start(&s, false, true, WDT) == BUS_STUCK && s_why == SW);
    CHECK(start(&s, false, false, SW) == BUS_RESET);
    CHECK(start(&s, false, true, WDT) == BUS_STUCK);
    /* The reset never came back to this app (switched off, another app started): that count is no reason to give up. */
    CHECK(start(&s, false, false, SW) == BUS_RESET);
    CHECK(start(&s, false, false, SW) == BUS_RESET);
    /* A real watchdog reset with a dead bus gets its reset too. */
    CHECK(start(&s, true, true, WDT) == BUS_HEALED);
    CHECK(start(&s, false, true, WDT) == BUS_RESET && start(&s, true, true, WDT) == BUS_HEALED && s_why == WDT);
    /* Random memory and a damaged count begin at none. */
    for (uint32_t i = 0; i < 1000; i++) {
        uint32_t r = i * 0x9E3779B1u;
        s = (bus_heal_t){r, r ^ 0x55, r >> 3, r << 7};
        CHECK(start(&s, false, true, SW) == BUS_RESET);
    }
    CHECK(start(&s, false, true, WDT) == BUS_STUCK && s_why == SW);
    CHECK(start(&s, false, true, WDT) == BUS_RESET);
    s.tries ^= 2;
    CHECK(start(&s, false, true, SW) == BUS_RESET);
    /* Never two resets in a row without a start in between that goes on. */
    int row = 0;
    for (int i = 0; i < 10; i++) {
        row = start(&s, false, true, WDT) == BUS_RESET ? row + 1 : 0;
        CHECK(row <= 1);
    }
    printf("sentinel_bus: %s\n", s_failed ? "FAILED" : "ok");
    return s_failed != 0;
}
