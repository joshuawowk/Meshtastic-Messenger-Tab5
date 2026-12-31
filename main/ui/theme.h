/*
 * Meshtastic Messenger — UI design tokens.
 *
 * The dark design system carried forward from the established Tab5-Meshtastic
 * design (PRD §8). 1280x720 landscape. Keep all palette/type/metric constants
 * here so screens stay consistent and the system is tweakable in one place.
 */
#pragma once

/* ---- Palette (hex 0xRRGGBB) ---- */
#define C_BG       0x0C0F0E  /* base background                         */
#define C_CHROME   0x0A0D0C  /* rail / status bar / composer            */
#define C_SURF     0x1C2320  /* surface / key / off-bar / border        */
#define C_SURF2    0x161C19  /* surface alt (cards / inputs)            */
#define C_PANEL    0x0F1412  /* overlay panel                           */
#define C_GREEN    0x58D98A  /* accent green                            */
#define C_INK      0x07120C  /* green ink (text on green)               */
#define C_AMBER    0xF2C14E  /* warn                                    */
#define C_RED      0xEC6A5A  /* error                                   */
#define C_HI       0xE9EFEC  /* text high                               */
#define C_MID      0x93A09A  /* text mid                                */
#define C_DIM      0x8A94A3  /* text dim (was 5E6A64: 3.4:1 on BG; now the launcher's MUTED, 5.2:1 or more on every surface) */
#define C_HAIRLINE 0x2C352F  /* hairline                                */

/* ---- Launcher tokens, for the screens Sentinel added (the Return button, the Connection chooser, the local
 * radio status, the "DIRECT to you" line). Values are from sentinel-components' sapp_gfx/include/gfx_theme.h
 * (v0.26.0). This app does not link sapp_gfx (it keeps its own UI), so the few tokens it needs are copied here
 * under the same names; if sapp_gfx is ever linked, delete this block. The upstream screens keep the C_* palette
 * above (the fork rule: UI guide, "Forks"). ---- */
#ifndef GFX_C_TEXT
#define GFX_C_CARD_HI   0x242B36  /* buttons, raised rows        */
#define GFX_C_LINE      0x2C3440  /* pressed button              */
#define GFX_C_EDGE      0x6B7686  /* an edge that must show: 3.5:1 or more on every surface */
#define GFX_C_TEXT      0xE8ECF1
#define GFX_C_MUTED     0x8A94A3
#define GFX_C_ACCENT    0xF5A524  /* amber: the selected choice  */
#define GFX_C_ACCENT_PR 0xD98E12  /* pressed amber               */
#define GFX_C_ACCENT_FG 0x1A1204  /* text on amber               */
#define GFX_C_WARN      0xFFD166  /* status: warning             */
#define GFX_F_SM  (&lv_font_montserrat_16)
#define GFX_F_MD  (&lv_font_montserrat_20)
#define GFX_BTN_H      56
#define GFX_CHIP_H     48
#define GFX_BTN_PAD_X  26
#define GFX_CHIP_PAD_X 18
#define GFX_RADIUS     12
#define GFX_RADIUS_CHIP 10
#endif

/* ---- Type scale (Montserrat; weights 600-800 on device) ---- */
#define FONT_TITLE &lv_font_montserrat_28  /* 26 title  */
#define FONT_BADGE &lv_font_montserrat_22  /* badge     */
#define FONT_ROW   &lv_font_montserrat_18  /* row/body  */
#define FONT_BODY  &lv_font_montserrat_16  /* message   */
#define FONT_META  &lv_font_montserrat_14  /* 13 meta   */

/* ---- Metrics (8px grid) ---- */
#define M_RAIL_W   88   /* side rail width            */
#define M_RAIL_BTN 64   /* rail button                */
#define M_STATUS_H 56   /* status bar height          */
#define M_ROW_H    58   /* list row height            */
#define M_TOUCH    48   /* minimum touch target       */
#define M_RAD_S    9    /* small radius               */
#define M_RAD_M    12   /* medium radius              */
#define M_RAD_L    14   /* large radius               */
#define M_RAD_PILL 7    /* pill radius                */
