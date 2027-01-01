**English** | [简体中文](README_ZH.md)

# app_core

`app_core` is the core component of the App Manager: static App registry,
fixed-capacity navigation gateway, Page lifecycle and residence policy,
standalone Screen transition engine, Sys Layer edge back, unified UI
mailbox/dispatcher, and display and PM cooperation.

See the parent [../README.md](../README.md) for the full design, invariants and
acceptance boundary; this file only summarizes this module's own public API.

## Public API

Public header `include/app_manager.h` (which also aggregates
`app_manager_types.h`, `app_manager_ids.h` and `app_theme.h`):

- Lifecycle: `app_manager_init()` (full configuration lives in
  `app_manager_config.h`, used only by the assembly layer),
  `app_manager_deinit()`, `app_manager_is_initialized()`.
- Navigation: `app_manager_navigate()` (non-UI worker, waits for a stable
  foreground), `app_manager_navigate_async()` (any context, the completion
  executes exactly once on the UI worker).
- Queries: `app_manager_is_actived()`, `app_manager_get_active_app_id()`,
  `app_page_is_actived()`, `app_manager_is_page_present()`,
  `app_manager_is_all_closed()`, `app_manager_get_running_apps()`,
  `app_manager_get_recent_tasks()`, `app_manager_is_transitioning()`.
- System surfaces: `app_manager_control_center_show()` /
  `app_manager_control_center_hide()` /
  `app_manager_control_center_is_visible()` /
  `app_manager_control_center_set_enabled()` /
  `app_manager_control_center_is_enabled()`. The task switcher is driven by
  navigation system commands; its `show()` / `is_visible()` exist only in
  `src/app_manager_task_switcher.h`.
- `app_manager_level_editor_open_async()` opens the system volume or
  brightness editor over the current source. Back returns to that source.
- Edge back: `app_manager_back_gesture_set_enabled()` /
  `app_manager_back_gesture_is_enabled()`.
- Motor feedback: `app_manager_haptics_get()` /
  `app_manager_haptics_set()` / `app_manager_haptics_play()`; preferences
  default on at level 2 of 3, and get reports
  `ESP_ERR_NOT_SUPPORTED` without a motor.
- Motion: `app_manager_motion_get()` / `app_manager_motion_set()` for the
  independently stored wrist-wake (default on) and face-down (default off)
  preferences.
- Page context accessors: `app_manager_this_page_memory()` /
  `app_manager_this_page_userdata()` / `app_manager_this_page_screen()` /
  `app_manager_this_page_arguments()` /
  `app_manager_this_page_report_cleanup_error()`.
- Screen control: `app_manager_screen_suspend()` /
  `app_manager_screen_resume()` / `app_manager_screen_is_suspended()`,
  `app_manager_display_commit_initial()`, `app_manager_startup_commit()`,
  `app_manager_screen_set_brightness()` /
  `app_manager_screen_set_brightness_temp()` /
  `app_manager_screen_get_brightness()`,
  `app_manager_factory_reset_persisted_state()`.
- Input and PM: `app_manager_input_inject()`, plus the `app_manager_pm_*`
  requests, notifications including background wake, state,
  timeout/standby delays, the standby capability query and the standby
  commit hook. The control worker passes timed standby, manual standby or
  exit to `pm_callbacks.idle`. Display recovery waits for a successful exit.
- During screen suspension a Page can call `app_manager_this_page_require_retention()`
  from `ONPAUSE` to preserve volatile state. `app_manager_pm_can_deep_sleep()`
  requires a completed pause with no such request for that suspension.
- Optional `battery_ops` in `app_manager_config_t` reports committed foreground
  changes and supplies cached alerts and charging estimates. When the gauge
  profile is unmatched, the charging screen labels the percentage as
  approximate and hides the estimate. The active screen
  can display a non-modal reminder for up to four seconds. Tapping it opens
  `settings/battery`. The PM `saving` callback caps brightness at 40%, dimming
  at 10 seconds, screen-off at 20 seconds and standby after screen-off at
  5 seconds. Saved levels, shorter delays and disabled timers are preserved.
- Registry: `app_manager_builtin_discover()` /
  `app_manager_builtin_list_open()` / `app_manager_builtin_list_get_next()` /
  `app_manager_builtin_has_app()`; export macros
  `APP_MANAGER_APP_EXPORT` / `APP_MANAGER_APP_EXPORT_META` /
  `APP_MANAGER_APP_EXPORT_META_CARD`.
- UI and resources: `app_manager_ui_post()` / `app_manager_ui_call()` /
  `app_manager_get_ui_dispatch_fn()`, `app_manager_get_font()`,
  `app_manager_get_image()` and `app_manager_get_sized_image()`. The latter
  selects a native export by design size with a primary-image fallback.

`include/app_manager_types.h` defines the App/Page descriptor, route,
definition, Typed Blob, lifecycle messages and transition types;
`include/app_manager_ids.h` provides the stable App IDs;
`include/app_manager_display_diagnostics.h` is a development-only display
diagnostics API.

## Configuration and Dependencies

- `idf_component.yml`: `idf: ">=5.0"`, `espressif/esp_lvgl_adapter: "0.8.0~1"`.
- CMake: `REQUIRES app_theme bsp lvgl__lvgl esp_common`; `PRIV_REQUIRES espressif__esp_lvgl_adapter esp_lcd esp_driver_gpio mt_log nvs_flash nv_storage esp_timer freertos heap esp_mmap_assets mtfont`.
- Product capacity and behavior are determined by the `CONFIG_APP_MANAGER_*`
  symbols in `Kconfig`; the assembly is provided by `main` through
  `app_manager_config_t`.
- With `CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS` disabled, the resource count is
  zero and the adapter accepts no image bindings. Mapped fonts are also
  unavailable.
- With `CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS` enabled, the app core
  binds all seven theme roles from one mapped `font.mtf` via the MTFont
  component. The LVGL worker shares one PSRAM workspace and one cache across
  sizes. `CONFIG_APP_MANAGER_MTFONT_CACHE_SLOTS` defaults to 128 entries.
  `CONFIG_APP_MANAGER_MTFONT_CACHE_KIB` defaults to 128 KiB of A8 pixels
  including row padding. Metadata and allocator overhead are additional.
  A zero pixel budget uses LVGL's temporary draw buffer.
- The adapter detaches and resets the theme before releasing fonts. If a
  bitmap is still in use, the store and mapping survive until teardown retries.
- A non-NULL `font_sizes` array must contain exactly `APP_THEME_FONT_MAX`
  entries on every build.
- `linker.lf` retains the single `.app_manager_apps` App descriptor section.

## Product Policy and Display Port

Mosaico maps AI to logical HOME. Its default actions are the contextual
`HOME_DEFAULT` on a click, the task switcher on a double click and the
power menu on a long press. BOOT maps to logical POWER and defaults to a single click
to toggle the screen. The first click on either key after screen off only
wakes the display. Hardware POWER is excluded from bindings and injection.
The background-wake notification completes a standby cycle without
lighting the display. Mosaico supports standby.

The display port's `x_alignment` and `y_alignment` expand LVGL partial refresh
rectangles outward to horizontal and vertical pixel boundaries, clipped to the
screen. With TE enabled and a `wait_for_window` callback, partial refresh is
preserved and the port waits just before panel submission. With TE enabled and
a NULL callback, the adapter's full-frame path is used.

`app_manager_display_get_safe_inset()` turns the board's lit-area outline into
edge clearances for visible content and input bounds. It uses the largest
nominal corner radius plus its tolerance to keep a rectangular content area
inside the outline. These clearances are minimums that combine with existing
margins, not extra padding; an unrounded display returns zero. Backgrounds may
still cover the full display.

## Test Boundary

- `tests/host` (see its README) covers the registry, nav model, navigation
  gateway, lifecycle, mailbox, PM and adapter; presentation transitions are
  covered by `tests/integration`.
- On-device display, touch, DMA, power consumption and performance are covered
  by board acceptance only; host tests do not prove these.
