/**
 * @brief Warm Dark semantic colours shared by system surfaces and Apps.
 *
 * Keep the established macro names for source compatibility. The canvas and
 * scrim are black. Elevation uses warm tonal steps, while filled controls
 * use dark ink. Tints are opaque so they cost no extra blending.
 */

#ifndef __APP_THEME_COLORS_H__
#define __APP_THEME_COLORS_H__

/* Canvas and tonal surface ramp (lightness ascends with elevation). */
#define APP_THEME_COLOR_VOID        0x000000
#define APP_THEME_COLOR_PLUME       0x211F1D
#define APP_THEME_COLOR_SHEET       0x2C2926
#define APP_THEME_COLOR_PLUME_HI    0x393430
#define APP_THEME_COLOR_TRACK       0x534B45
#define APP_THEME_COLOR_SUNKEN      0x120F0D
#define APP_THEME_COLOR_HAIRLINE    0x49423B

/* Scrim behind modal surfaces; relies on opacity at the use site. */
#define APP_THEME_COLOR_SCRIM       0x000000 /**< Dimming layer = VOID with alpha. */

/* Ink ramp on VOID / PLUME. */
#define APP_THEME_COLOR_INK         0xF6EFE6
#define APP_THEME_COLOR_INK_SOFT    0xC9BEB4
#define APP_THEME_COLOR_INK_FAINT   0xABA197
#define APP_THEME_COLOR_ON_ACCENT   0x24160D

/* Accents — saturated, narrow set; hue alone must never carry meaning. */
#define APP_THEME_COLOR_AZURE       0xFFBA88
#define APP_THEME_COLOR_AMBER       0xF4CE78
#define APP_THEME_COLOR_MINT        0xA2D5AE
#define APP_THEME_COLOR_CORAL       0xFF9288
#define APP_THEME_COLOR_AZURE_HI    0xFFCCA3

/* Subtle selection and status backgrounds. */
#define APP_THEME_COLOR_AZURE_TINT  0x33241B
#define APP_THEME_COLOR_AMBER_TINT  0x332911
#define APP_THEME_COLOR_MINT_TINT   0x192A20
#define APP_THEME_COLOR_CORAL_TINT  0x361D1B

#endif /* __APP_THEME_COLORS_H__ */
