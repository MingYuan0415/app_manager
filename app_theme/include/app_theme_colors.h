/**
 * @brief  Emissive AMOLED colour language — the single source of raw colour
 *         values for the panel UI shell and every application page.
 *
 * Current palette: Aurora Violet (v2). The SH8601A is self-emissive: #000000
 * turns pixels fully off, so the canvas is VOID and hierarchy is expressed with
 * sparse light (tonal surface steps, tinted selection, brighter press states)
 * instead of shadows or blur. Keep average picture level low; spend luminance
 * only on information. Static chrome must not hold large near-white areas
 * (differential ageing).
 *
 * Ratios are WCAG contrast on the noted background; body ink stays below
 * pure white to limit bloom halos around glyph edges. Tints are accents
 * pre-mixed at ~16 % over VOID so selection fills never need alpha blending.
 */

#ifndef __APP_THEME_COLORS_H__
#define __APP_THEME_COLORS_H__

/* Canvas and tonal surface ramp (lightness ascends with elevation). */
#define APP_THEME_COLOR_VOID        0x000000 /**< Screen; pixels off. */
#define APP_THEME_COLOR_PLUME       0x1E1B2E /**< L1 card / grouped list. */
#define APP_THEME_COLOR_SHEET       0x221F34 /**< Modal sheet; above PLUME. */
#define APP_THEME_COLOR_PLUME_HI    0x2C2740 /**< L2 pressed / secondary fill. */
#define APP_THEME_COLOR_TRACK       0x36304D /**< L3 ring/slider/switch track; icon well. */
#define APP_THEME_COLOR_SUNKEN      0x0F0D17 /**< Reserved deep recess. */
#define APP_THEME_COLOR_HAIRLINE    0x2E2844 /**< 1 px dividers, inert glyph. */

/* Scrim behind modal surfaces; relies on opacity at the use site. */
#define APP_THEME_COLOR_SCRIM       0x000000 /**< Dimming layer = VOID with alpha. */

/* Ink ramp on VOID / PLUME. */
#define APP_THEME_COLOR_INK         0xEDEAF6 /**< Primary text; 17.7:1 / 14.1:1. */
#define APP_THEME_COLOR_INK_SOFT    0xB0AAC2 /**< Secondary text; 9.4:1 / 7.5:1. */
#define APP_THEME_COLOR_INK_FAINT   0x8E86A3 /**< Tertiary labels, units; 6.1:1 / 4.9:1; 4.1:1 on PLUME_HI. */
#define APP_THEME_COLOR_ON_ACCENT   0x0D081A /**< Text/glyph on accents; 7.2:1 on AZURE. */

/* Accents — saturated, narrow set; hue alone must never carry meaning. */
#define APP_THEME_COLOR_AZURE       0xA78BFA /**< Primary accent (violet); 7.7:1. */
#define APP_THEME_COLOR_AMBER       0xFFC857 /**< Time, pending, solar; 13.7:1. */
#define APP_THEME_COLOR_MINT        0x5EEAD4 /**< Success, level OK; 14.2:1. */
#define APP_THEME_COLOR_CORAL       0xFF7A9C /**< Destructive, fault; 8.5:1. */
#define APP_THEME_COLOR_AZURE_HI    0xC4B5FD /**< Pressed primary fill; lightens. */

/* Accent tints (accent at ~16 % over VOID) for selected / badge fills. */
#define APP_THEME_COLOR_AZURE_TINT  0x1B1628 /**< Selected chip, today cell. */
#define APP_THEME_COLOR_AMBER_TINT  0x29200E /**< Pending / advisory pill. */
#define APP_THEME_COLOR_MINT_TINT   0x0F2522 /**< Success pill. */
#define APP_THEME_COLOR_CORAL_TINT  0x291419 /**< Fault / destructive pill. */

#endif /* __APP_THEME_COLORS_H__ */
