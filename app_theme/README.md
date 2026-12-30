**English** | [简体中文](README_ZH.md)

# app_theme

`app_theme` supplies seven semantic font roles and the Warm Dark palette to
system surfaces, standard shared components and the LVGL fallback on both
AMOLED and IPS displays. Independent App views may define app-local colors,
backgrounds and artwork.

See the parent [../README.md](../README.md) for the full design; this file only
summarizes this module's own public API.

## Public API

`include/app_theme.h`:

- `app_theme_init()` / `app_theme_deinit()`: reset or release the font table.
- `app_theme_lvgl_attach()` / `app_theme_lvgl_detach()`: attach or release the
  single project LVGL theme after the display exists and fonts are loaded. The
  display must outlive the detach call; a second display is rejected while the
  first one is attached.
- `app_theme_set_font()` / `app_theme_get_font()`: set or get the loaded font by
  `app_theme_font_id_t` role (BODY / SMALL / HEAD / BIGL / HUGE / TITLE /
  DISPLAY).
- `APP_THEME_FONT_SIZES`: the default size table `{24, 20, 30, 36, 56, 64, 96}`:
  BODY 24 (row titles, buttons), SMALL 20 (captions, units), HEAD 30 (card
  values, panel titles), BIGL 36 (page titles), HUGE 56 (timer/result digits),
  TITLE 64 (weather temperature, clock), DISPLAY 96 (home clock).

`include/app_theme_colors.h` defines the black canvas (`VOID`), the warm
surface sequence (`PLUME`, `SHEET`, `PLUME_HI` and `TRACK`), the recessed
surface (`SUNKEN`) and dividers (`HAIRLINE`). `INK`, `INK_SOFT` and `INK_FAINT`
form the text scale. Bright primary controls use dark `ON_ACCENT` content.

The stable names `AZURE` and `AZURE_HI` identify apricot actions and their
pressed fill. `AMBER`, `MINT` and `CORAL` identify caution, success and danger.
The opaque `*_TINT` variants supply selected and status backgrounds.

## Configuration and Dependencies

- `idf_component.yml`: `idf: ">=5.0"`; the root project pins `lvgl/lvgl` 9.6
  in the per-target `dependencies.lock.<target>`, and the local theme copy
  checks the version at compile time.
- CMake: `REQUIRES lvgl__lvgl`.
- `resource_manifest.cmake` registers [MicroTech Sans SC](assets/font.mtf) and
  the charging icon (`0x57D0`, `assets/charging.svg`). The icon uses a 96-unit
  design box with `FIT`, yielding 96 × 96 px on S3 and 83 × 83 px on P4.
- The seven theme roles share one MTF2 pack derived from Noto Sans SC 2.04
  at weight 400. Its [coverage](font-ranges.txt) spans 28,123 Unicode code
  points. The host encoder fits quadratic curves and adjusts grid coordinates
  for the 27,558 Han characters only. Other characters keep their quantized
  outlines. The pack embeds the [copyright notice and OFL 1.1](font-OFL.txt).
  [Third-party notices](THIRD_PARTY_NOTICES.md) identify the source and changes.
- Built-in LVGL themes are disabled in `sdkconfig.defaults`. `src/app_theme_lvgl.c`
  compiles the project-owned `src/lv_theme_default_local.inc` copy of the pinned
  LVGL 9.6 default theme with a theme-only widget mask, so widget Kconfig options
  remain enabled while unused widget classes are dropped by `--gc-sections`.
  The local copy is pinned to LVGL 9.6 and is checked at compile time.
- `src/lv_theme_default_local.inc` is derived from LVGL's MIT-licensed default
  theme; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the upstream
  notice.

## Rebuilding the font

Only font maintainers need the [MTFont host tools](https://github.com/MingYuan0415/mtfont).
Run these commands from the MTFont checkout with `SOURCE` set to the original
variable font and `THEME` set to the absolute path of this component.

```sh
python -m mtfont build "$SOURCE" --weight 400 --grid 320 \
  --fit-ranges U+3400-U+4DBF,U+4E00-U+9FFF \
  --ranges "$(cat "$THEME/font-ranges.txt")" --notice "$THEME/font-OFL.txt" \
  -o "$THEME/assets/font.mtf"
python -m mtfont verify "$THEME/assets/font.mtf"
```

## Test Boundary

- This component has no `tests/host`; font loading and color presentation are
  covered by the App Manager host/cross-layer tests and board display
  acceptance. The App Manager adapter host test also covers LVGL theme
  attach/detach ordering and rollback.
