#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_manager.h"
#include "app_manager_back_gesture.h"
#include "app_manager_builtin.h"
#include "app_manager_config.h"
#include "app_manager_control.h"
#include "app_manager_display.h"
#include "app_manager_display_diagnostics_priv.h"
#include "app_manager_lifecycle.h"
#include "app_manager_mailbox.h"
#include "app_manager_navigation.h"
#include "app_manager_presentation.h"
#include "esp_lv_adapter.h"
#include "esp_heap_caps.h"
#include "esp_mmap_assets.h"
#include "mtfont_lvgl.h"

#include <stdlib.h>

#ifndef EXPECTED_COLOR_FORMAT
    #define EXPECTED_COLOR_FORMAT LV_COLOR_FORMAT_RGB565
#endif

struct _lv_display_t
{
    int marker;
};

struct _lv_indev_t
{
    int marker;
};

struct _lv_obj_t
{
    int marker;
};

struct mmap_assets_t
{
    int marker;
};

typedef enum
{
    MOCK_THEME_INIT = 0,
    MOCK_ADAPTER_INIT,
    MOCK_REGISTER_DISPLAY,
    MOCK_SET_AREA_ROUNDER,
    MOCK_REGISTER_TOUCH,
    MOCK_GPIO_INTR_DISABLE,
    MOCK_UI_CALL,
    MOCK_GET_ACTIVE_SCREEN,
    MOCK_ADAPTER_PAUSE,
    MOCK_IO_FENCE,
    MOCK_ADAPTER_RESUME,
    MOCK_MMAP_NEW,
    MOCK_MMAP_FILE_COUNT,
    MOCK_FS_MOUNT,
    MOCK_FONT_OPEN,
    MOCK_FONT_INIT,
    MOCK_FONT_BIND,
    MOCK_FONT_CLEAR,
    MOCK_THEME_SET_FONT,
    MOCK_THEME_LVGL_ATTACH,
    MOCK_THEME_LVGL_DETACH,
    MOCK_ADAPTER_START,
    MOCK_MAILBOX_INIT,
    MOCK_REGISTRY_VALIDATE,
    MOCK_PRESENTATION_INIT,
    MOCK_LIFECYCLE_CONFIGURE,
    MOCK_LIFECYCLE_INIT,
    MOCK_NAVIGATION_INIT,
    MOCK_GESTURE_INIT,
    MOCK_LIFECYCLE_PAUSE,
    MOCK_LIFECYCLE_ACCESS_WAIT,
    MOCK_LIFECYCLE_RESUME,
    MOCK_CONTROL_INIT,
    MOCK_CONTROL_DEINIT,
    MOCK_GESTURE_SHUTDOWN,
    MOCK_NAVIGATION_DEINIT,
    MOCK_LIFECYCLE_SHUTDOWN_BEGIN,
    MOCK_LIFECYCLE_SHUTDOWN,
    MOCK_LIFECYCLE_DEINIT,
    MOCK_GESTURE_DEINIT,
    MOCK_PRESENTATION_DEINIT,
    MOCK_MAILBOX_DEINIT,
    MOCK_ADAPTER_LOCK,
    MOCK_ADAPTER_DEINIT,
    MOCK_MMAP_DEL,
    MOCK_THEME_DEINIT,
    MOCK_OP_COUNT,
    MOCK_OP_NONE = -1,
} mock_op_t;

typedef struct live_resources
{
    int theme;
    int theme_lvgl;
    int adapter;
    int display;
    int touch;
    int fs;
    int fonts;
    int started;
    int mmap;
    int mailbox;
    int registry;
    int presentation;
    int lifecycle;
    int navigation;
    int gesture;
    int control;
} live_resources_t;

typedef struct failure_injection
{
    mock_op_t op;
    unsigned occurrence;
    unsigned seen;
    esp_err_t result;
} failure_injection_t;

typedef enum
{
    EVENT_TOUCH_DISABLE = 1,
    EVENT_TOUCH_ENABLE,
    EVENT_TOUCH_RESET,
    EVENT_LIFECYCLE_PAUSE,
    EVENT_ADAPTER_PAUSE,
    EVENT_IO_FENCE,
    EVENT_ADAPTER_RESUME,
    EVENT_LIFECYCLE_RESUME,
    EVENT_GET_ACTIVE_SCREEN,
    EVENT_INVALIDATE,
    EVENT_REFRESH,
    EVENT_TOUCH_NOTIFY,
    EVENT_CONTROL_DEINIT,
    EVENT_DISPLAY_COMMIT,
    EVENT_LIFECYCLE_SHUTDOWN,
    EVENT_LIFECYCLE_DEINIT,
    EVENT_MAILBOX_DEINIT,
    EVENT_THEME_DEINIT,
    EVENT_ADAPTER_DEINIT,
} adapter_event_t;

static live_resources_t s_live;
static failure_injection_t s_failure;
static unsigned s_calls[MOCK_OP_COUNT];
static bool s_order_error;
static bool s_contract_error;
static bool s_state_observation_error;
static bool s_ui_worker;
static bool s_adapter_paused;
static bool s_paused_fence_complete;
static bool s_lifecycle_paused;
static bool s_lifecycle_access_drained;
static bool s_lifecycle_admission_closed;
static bool s_gesture_accepting;
static bool s_gesture_suspended;
static char s_expected_drive_letter;
static unsigned s_lvgl_lock_depth;
static unsigned s_mmap_del_failures_remaining;
static unsigned s_checks;
static unsigned s_failures;
static esp_lv_adapter_touch_callbacks_t s_touch_callbacks;
static adapter_event_t s_events[32];
static size_t s_event_count;
static unsigned s_touch_notifications;
static esp_err_t s_draw_bitmap_result;
static unsigned s_panel_draw_calls;
static unsigned s_te_wait_calls;
static unsigned s_fence_calls;
static unsigned s_display_commit_calls;
static unsigned s_draw_callback_registrations;
static unsigned s_area_rounder_registrations;
static void (*s_area_rounder_cb)(lv_area_t *area, void *user_data);
static void *s_area_rounder_user_data;
static unsigned s_initial_touch_disable_calls;
static unsigned s_gpio_disable_calls;
static esp_lv_adapter_draw_bitmap_callbacks_t s_draw_callbacks;
static esp_lcd_panel_handle_t s_registered_panel;
static esp_lv_adapter_tear_avoid_mode_t s_registered_tear_mode;
static bool s_touch_enabled;

extern bool host_charging_visible;
extern bool host_charging_should_restore;
extern unsigned host_charging_show_count;
extern unsigned host_charging_suspend_count;
extern esp_err_t host_charging_init_result;
extern bool host_charging_initialized;
extern bool host_control_center_visible;
extern unsigned host_control_center_show_count;
extern unsigned host_control_center_suspend_count;
extern unsigned host_control_center_resume_count;
extern esp_err_t host_control_center_init_result;
extern bool host_control_center_initialized;
extern bool host_task_switcher_visible;
extern unsigned host_task_switcher_show_count;
extern unsigned host_task_switcher_suspend_count;
extern esp_err_t host_task_switcher_init_result;
extern bool host_task_switcher_initialized;
extern char host_surface_order[8];
extern unsigned host_surface_order_count;
static bool s_touch_gpio_irq_enabled;
static bool s_touch_enabled_at_display_commit;
static bool s_touch_irq_enabled_at_display_commit;
static bool s_adapter_deinit_keeps_initialized;
static unsigned s_color_format_calls;
static lv_color_format_t s_color_format;
#if CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS
    static bool s_diagnostics_ready;
    static bool s_draw_during_display_registration;
    static bool s_flush_is_last;
    static unsigned s_flush_is_last_calls;
    static unsigned s_diagnostics_record_calls;
    static lv_display_t *s_diagnostics_record_display;
    static bool s_diagnostics_record_final_flush;
    static uint32_t s_diagnostics_record_pixel_count;
    static esp_err_t s_diagnostics_record_result;
    static int64_t s_diagnostics_time_us;
#endif

static struct _lv_display_t s_display_handle;
static struct _lv_indev_t s_touch_handle;
static struct _lv_obj_t s_screen_handle;
static const uint8_t s_font_bytes[] = {0x4D, 0x54, 0x46, 0x31};
static struct mmap_assets_t s_assets_handle;
static int s_fs_handle;
typedef struct mock_image_file
{
    lv_image_header_t header;
    uint8_t pixels[18];
} mock_image_file_t;

static mock_image_file_t s_mock_image_file;
static const uint8_t *s_mock_asset_memory;
static int s_mock_asset_size;
static esp_err_t _panel_draw_bitmap(esp_lcd_panel_t *panel,
                                    int x_start, int y_start,
                                    int x_end, int y_end,
                                    const void *color_data);
static esp_lcd_panel_t s_panel =
{
    .draw_bitmap = _panel_draw_bitmap,
};
static int s_panel_io;
static esp_lcd_touch_t s_touch =
{
    .config = {.int_gpio_num = 12},
};

#define CHECK(condition) _test_check((condition), #condition, __LINE__)

static void _test_check(bool condition, const char *expression, int line)
{
    s_checks++;
    if (!condition)
    {
        s_failures++;
        fprintf(stderr, "line %d: CHECK(%s) failed\n", line, expression);
    }
}

static bool _mock_should_fail(mock_op_t op)
{
    s_calls[op]++;
    if (s_failure.op != op)
    {
        return false;
    }
    s_failure.seen++;
    return s_failure.seen == s_failure.occurrence;
}

static void _mock_observe_initializing_or_deinitializing(void)
{
    if (app_manager_is_initialized())
    {
        s_state_observation_error = true;
    }
}

static void _mock_inject(mock_op_t op, unsigned occurrence)
{
    s_failure.op = op;
    s_failure.occurrence = occurrence;
    s_failure.seen = 0;
    s_failure.result = ESP_FAIL;
}

static void _mock_clear_injection(void)
{
    s_failure.op = MOCK_OP_NONE;
    s_failure.occurrence = 0;
    s_failure.seen = 0;
    s_failure.result = ESP_FAIL;
}

static bool _mock_resources_are_zero(void)
{
    static const live_resources_t zero;
    return memcmp(&s_live, &zero, sizeof(s_live)) == 0;
}

static void _mock_reset(void)
{
    memset(&s_live, 0, sizeof(s_live));
    memset(s_calls, 0, sizeof(s_calls));
    _mock_clear_injection();
    s_order_error = false;
    s_contract_error = false;
    s_state_observation_error = false;
    s_ui_worker = false;
    s_adapter_paused = false;
    s_paused_fence_complete = false;
    s_lifecycle_paused = false;
    s_lifecycle_access_drained = false;
    s_lifecycle_admission_closed = false;
    s_gesture_accepting = false;
    s_gesture_suspended = true;
    s_expected_drive_letter = 'F';
    s_lvgl_lock_depth = 0;
    s_mmap_del_failures_remaining = 0;
    memset(&s_touch_callbacks, 0, sizeof(s_touch_callbacks));
    memset(s_events, 0, sizeof(s_events));
    s_event_count = 0;
    s_touch_notifications = 0;
    s_draw_bitmap_result = ESP_OK;
    s_panel_draw_calls = 0;
    s_te_wait_calls = 0;
    s_fence_calls = 0;
    s_display_commit_calls = 0;
    s_draw_callback_registrations = 0;
    s_area_rounder_registrations = 0;
    s_area_rounder_cb = NULL;
    s_area_rounder_user_data = NULL;
    s_initial_touch_disable_calls = 0;
    s_gpio_disable_calls = 0;
    memset(&s_draw_callbacks, 0, sizeof(s_draw_callbacks));
    s_registered_panel = NULL;
    s_registered_tear_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_DEFAULT;
    s_touch_enabled = false;
    host_charging_visible = false;
    host_charging_should_restore = false;
    host_charging_show_count = 0U;
    host_charging_suspend_count = 0U;
    host_charging_init_result = ESP_OK;
    host_charging_initialized = false;
    host_control_center_visible = false;
    host_control_center_show_count = 0U;
    host_control_center_suspend_count = 0U;
    host_control_center_resume_count = 0U;
    host_control_center_init_result = ESP_OK;
    host_control_center_initialized = false;
    host_task_switcher_visible = false;
    host_task_switcher_show_count = 0U;
    host_task_switcher_suspend_count = 0U;
    host_task_switcher_init_result = ESP_OK;
    host_task_switcher_initialized = false;
    host_surface_order_count = 0U;
    s_touch_gpio_irq_enabled = false;
    s_touch_enabled_at_display_commit = false;
    s_touch_irq_enabled_at_display_commit = false;
    s_adapter_deinit_keeps_initialized = false;
    s_color_format_calls = 0;
    s_color_format = LV_COLOR_FORMAT_UNKNOWN;
    s_mock_image_file = (mock_image_file_t)
    {
        .header =
        {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_RGB565A8,
            .w = 2U,
            .h = 2U,
            .stride = 4U,
        },
    };
    s_mock_asset_memory = (const uint8_t *)&s_mock_image_file;
    s_mock_asset_size = (int)sizeof(lv_image_header_t) + 12;
#if CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS
    s_diagnostics_ready = false;
    s_draw_during_display_registration = false;
    s_flush_is_last = true;
    s_flush_is_last_calls = 0U;
    s_diagnostics_record_calls = 0U;
    s_diagnostics_record_display = NULL;
    s_diagnostics_record_final_flush = false;
    s_diagnostics_record_pixel_count = 0U;
    s_diagnostics_record_result = ESP_OK;
    s_diagnostics_time_us = 0;
#endif
}

static void _record_event(adapter_event_t event)
{
    if (s_event_count >= sizeof(s_events) / sizeof(s_events[0]))
    {
        s_contract_error = true;
        return;
    }
    s_events[s_event_count++] = event;
}

static esp_err_t _screen_suspend(void)
{
    return ESP_OK;
}

static esp_err_t _screen_resume_prepare(void)
{
    return ESP_OK;
}

static esp_err_t _screen_resume_commit(void)
{
    return ESP_OK;
}

static bool _screen_is_suspended(void)
{
    return false;
}

static bool _screen_is_suspend_committed(void)
{
    return false;
}

static esp_err_t _screen_set_brightness(uint8_t brightness)
{
    (void)brightness;
    return ESP_OK;
}

static esp_err_t _input_register(app_manager_input_cb_t callback, void *user_data)
{
    (void)callback;
    (void)user_data;
    return ESP_OK;
}

static esp_err_t _input_unregister(void)
{
    return ESP_OK;
}

static esp_err_t _standby_request(void)
{
    return ESP_OK;
}

static bsp_display_port_t s_display_port =
{
    .width = 368,
    .height = 448,
    .panel = &s_panel,
    .panel_io = &s_panel_io,
    .touch = &s_touch,
    .transport = {
        .kind = BSP_DISPLAY_TRANSPORT_QSPI,
        .clock_hz = 40000000U,
        .max_transfer_lines = 10U,
        .dma_max_full_lines = 44U,
        .transaction_queue_depth = 2U,
        .data_lines = 4U,
        .bits_per_pixel = 16U,
        .psram_dma_direct = false,
    },
    .te = {
        .enabled = true,
        .gpio_num = 13,
        .intr_type = 1,
    },
};

static esp_err_t _key_get_volume(uint8_t *percent)
{
    if (percent != NULL)
    {
        *percent = 0U;
    }
    return ESP_OK;
}

static esp_err_t _key_set_volume(uint8_t percent)
{
    (void)percent;
    return ESP_OK;
}

static esp_err_t _key_get_mute(bool *muted)
{
    if (muted != NULL)
    {
        *muted = false;
    }
    return ESP_OK;
}

static esp_err_t _key_set_mute(bool muted)
{
    (void)muted;
    return ESP_OK;
}

static esp_err_t _key_set_mute_alt(bool muted)
{
    (void)muted;
    return ESP_OK;
}

static esp_err_t _pm_idle(app_manager_idle_request_t request)
{
    (void)request;
    return ESP_OK;
}

static app_manager_config_t _make_config(void)
{
    app_manager_config_t config =
    {
        .disp_port = &s_display_port,
        .font_sizes = NULL,
        .font_count = 0,
        .res_fs_letter = 'F',
        .resource_file_count = 2U,
        .resource_checksum = 0x4303U,
        .screen_ops = {
            .suspend = _screen_suspend,
            .resume_prepare = _screen_resume_prepare,
            .resume_commit = _screen_resume_commit,
            .is_suspended = _screen_is_suspended,
            .is_suspend_committed = _screen_is_suspend_committed,
            .set_brightness = _screen_set_brightness,
            .set_brightness_temp = _screen_set_brightness,
        },
        .input_ops = {
            .register_handler = _input_register,
            .unregister_handler = _input_unregister,
        },
        .standby_ops = {
            .request_standby = _standby_request,
            .cancel_standby = _standby_request,
        },
        .standby_supported = true,
        .key_action_ops = {
            .get_volume = _key_get_volume,
            .set_volume_persisted = _key_set_volume,
            .get_mute = _key_get_mute,
            .set_mute = _key_set_mute,
        },
        .control_task_priority = 5U,
    };
    return config;
}

esp_err_t app_theme_init(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (_mock_should_fail(MOCK_THEME_INIT))
    {
        return s_failure.result;
    }
    if (s_live.theme != 0)
    {
        s_contract_error = true;
    }
    s_live.theme = 1;
    return ESP_OK;
}

void app_theme_deinit(void)
{
    _mock_observe_initializing_or_deinitializing();
    s_calls[MOCK_THEME_DEINIT]++;
    _record_event(EVENT_THEME_DEINIT);
    if (s_live.mailbox != 0 || s_live.registry != 0 ||
            s_live.presentation != 0 || s_live.lifecycle != 0 ||
            s_live.navigation != 0 || s_live.control != 0)
    {
        s_order_error = true;
    }
    if (s_live.adapter != 0 &&
            (!s_adapter_paused ||
             (s_live.display != 0 && !s_paused_fence_complete)))
    {
        s_order_error = true;
    }
    s_live.theme = 0;
}

esp_err_t app_theme_set_font(app_theme_font_id_t id, const lv_font_t *font)
{
    _mock_observe_initializing_or_deinitializing();
    static const uint16_t sizes[] = APP_THEME_FONT_SIZES;
    if (id < APP_THEME_FONT_BODY || id >= APP_THEME_FONT_MAX || font == NULL ||
            (int)id != s_live.fonts || font->px != sizes[id])
    {
        s_contract_error = true;
    }
    s_live.fonts++;
    return _mock_should_fail(MOCK_THEME_SET_FONT) ? s_failure.result : ESP_OK;
}

esp_err_t app_theme_lvgl_attach(lv_display_t *display)
{
    _mock_observe_initializing_or_deinitializing();
    if (display != &s_display_handle || s_live.display == 0 ||
            s_live.theme == 0 || s_live.theme_lvgl != 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_THEME_LVGL_ATTACH))
    {
        return s_failure.result;
    }
    s_live.theme_lvgl = 1;
    return ESP_OK;
}

void app_theme_lvgl_detach(void)
{
    _mock_observe_initializing_or_deinitializing();
    s_calls[MOCK_THEME_LVGL_DETACH]++;
    s_live.theme_lvgl = 0;
}

esp_err_t esp_lv_adapter_init(const esp_lv_adapter_config_t *config)
{
    _mock_observe_initializing_or_deinitializing();
    if (config == NULL || !config->stack_in_psram ||
            config->task_core_id !=
            CONFIG_APP_MANAGER_LVGL_WORKER_CORE_ID ||
            config->task_stack_size !=
            CONFIG_APP_MANAGER_LVGL_WORKER_STACK_SIZE)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_ADAPTER_INIT))
    {
        return s_failure.result;
    }
    s_live.adapter = 1;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel,
                                    int x_start, int y_start,
                                    int x_end, int y_end,
                                    const void *color_data)
{
    if (panel == NULL || panel->draw_bitmap == NULL)
    {
        s_contract_error = true;
        return ESP_ERR_INVALID_ARG;
    }
    return panel->draw_bitmap(panel, x_start, y_start,
                              x_end, y_end, color_data);
}

static esp_err_t _panel_draw_bitmap(esp_lcd_panel_t *panel,
                                    int x_start, int y_start,
                                    int x_end, int y_end,
                                    const void *color_data)
{
    (void)color_data;
    if (panel != &s_panel)
    {
        s_contract_error = true;
    }
    if (s_display_port.te.enabled && s_display_port.te.wait_for_window != NULL)
    {
        CHECK(s_te_wait_calls == s_panel_draw_calls + 1U);
        CHECK(x_start == 4 && x_end == 20 && y_start == 6 && y_end == 14);
    }
    s_panel_draw_calls++;
    return s_draw_bitmap_result;
}

esp_err_t gpio_intr_disable(gpio_num_t gpio_num)
{
    if (gpio_num != s_touch.config.int_gpio_num ||
            !s_touch_gpio_irq_enabled)
    {
        s_contract_error = true;
    }
    s_gpio_disable_calls++;
    if (_mock_should_fail(MOCK_GPIO_INTR_DISABLE))
    {
        return s_failure.result;
    }
    s_touch_gpio_irq_enabled = false;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t io,
                                    int lcd_cmd,
                                    const void *param,
                                    size_t param_size)
{
    if (io != &s_panel_io || lcd_cmd != -1 || param != NULL ||
            param_size != 0 || (!s_ui_worker && !s_adapter_paused))
    {
        s_contract_error = true;
    }
    _record_event(EVENT_IO_FENCE);
    s_fence_calls++;
    if (_mock_should_fail(MOCK_IO_FENCE))
    {
        return s_failure.result;
    }
    if (s_adapter_paused)
    {
        s_paused_fence_complete = true;
    }
    return ESP_OK;
}

esp_err_t esp_lv_adapter_set_draw_bitmap_callbacks(
    lv_display_t *display,
    const esp_lv_adapter_draw_bitmap_callbacks_t *callbacks,
    void *user_ctx)
{
    (void)user_ctx;
    if (display != &s_display_handle || callbacks == NULL ||
            callbacks->custom_draw_bitmap == NULL ||
            s_registered_tear_mode != ESP_LV_ADAPTER_TEAR_AVOID_MODE_DEFAULT)
    {
        s_contract_error = true;
    }
    if (callbacks != NULL)
    {
        s_draw_callbacks = *callbacks;
    }
    s_draw_callback_registrations++;
    return ESP_OK;
}

lv_display_t *esp_lv_adapter_register_display(
    const esp_lv_adapter_display_config_t *config)
{
    _mock_observe_initializing_or_deinitializing();
    const bool adapter_te = s_display_port.te.enabled &&
                            s_display_port.te.wait_for_window == NULL;
    const bool te_config_valid = adapter_te ?
                                 config != NULL &&
                                 config->tear_avoid_mode ==
                                 ESP_LV_ADAPTER_TEAR_AVOID_MODE_TE_SYNC &&
                                 config->te_sync.gpio_num ==
                                 s_display_port.te.gpio_num &&
                                 config->te_sync.time_tvdl_ms ==
                                 ESP_LV_ADAPTER_TE_TVDL_DEFAULT_MS &&
                                 config->te_sync.time_tvdh_ms ==
                                 ESP_LV_ADAPTER_TE_TVDH_DEFAULT_MS &&
                                 config->te_sync.bus_freq_hz ==
                                 s_display_port.transport.clock_hz &&
                                 config->te_sync.data_lines ==
                                 s_display_port.transport.data_lines &&
                                 config->te_sync.bits_per_pixel ==
                                 s_display_port.transport.bits_per_pixel &&
                                 config->te_sync.intr_type ==
                                 s_display_port.te.intr_type &&
                                 config->te_sync.refresh_window_percent ==
                                 ESP_LV_ADAPTER_TE_WINDOW_PERCENT_DEFAULT :
                                 config != NULL &&
                                 config->tear_avoid_mode ==
                                 ESP_LV_ADAPTER_TEAR_AVOID_MODE_DEFAULT &&
                                 config->te_sync.gpio_num == -1;
    const bool panel_valid = config != NULL &&
                             (adapter_te ?
                              config->panel != NULL &&
                              config->panel != s_display_port.panel &&
                              config->panel->draw_bitmap != NULL :
                              config->panel == s_display_port.panel);
    const unsigned expected_height = s_display_port.te.enabled ? s_display_port.height :
                                     CONFIG_APP_MANAGER_LVGL_PARTIAL_BUFFER_HEIGHT;
    const bool profile_valid = config != NULL &&
                               config->profile.buffer_height == expected_height &&
                               config->profile.require_double_buffer == !adapter_te;
    if (config == NULL || !panel_valid ||
            config->panel_io != s_display_port.panel_io ||
            config->profile.hor_res != s_display_port.width ||
            config->profile.ver_res != s_display_port.height ||
            !config->profile.use_psram ||
#if CONFIG_APP_MANAGER_LVGL_PPA_ACCEL
            !config->profile.enable_ppa_accel ||
#else
            config->profile.enable_ppa_accel ||
#endif
            !profile_valid ||
            !te_config_valid)
    {
        s_contract_error = true;
    }
    if (config != NULL)
    {
        s_registered_panel = config->panel;
        s_registered_tear_mode = config->tear_avoid_mode;
    }
#if CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS
    if (s_draw_during_display_registration && config != NULL &&
            s_display_port.te.enabled &&
            esp_lcd_panel_draw_bitmap(config->panel, 0, 0, 16, 8, NULL) !=
            ESP_OK)
    {
        s_contract_error = true;
    }
#endif
    if (_mock_should_fail(MOCK_REGISTER_DISPLAY))
    {
        return NULL;
    }
    s_color_format_calls = 0;
    s_color_format = LV_COLOR_FORMAT_UNKNOWN;
    s_live.display = 1;
    return &s_display_handle;
}

esp_err_t esp_lv_adapter_set_area_rounder_cb(
    lv_display_t *disp,
    void (*rounder_cb)(lv_area_t *area, void *user_data),
    void *user_data)
{
    _mock_observe_initializing_or_deinitializing();
    if (disp != &s_display_handle || rounder_cb == NULL ||
            s_live.display == 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_SET_AREA_ROUNDER))
    {
        return s_failure.result;
    }
    s_area_rounder_cb = rounder_cb;
    s_area_rounder_user_data = user_data;
    s_area_rounder_registrations++;
    return ESP_OK;
}

lv_indev_t *esp_lv_adapter_register_touch(
    const esp_lv_adapter_touch_config_t *config)
{
    _mock_observe_initializing_or_deinitializing();
    if (config == NULL || config->disp != &s_display_handle ||
            config->handle != s_display_port.touch ||
            config->callbacks.on_interrupt == NULL ||
            s_color_format_calls != 1U ||
            s_color_format != EXPECTED_COLOR_FORMAT)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_REGISTER_TOUCH))
    {
        return NULL;
    }
    s_touch_callbacks = config->callbacks;
    s_live.touch = 1;
    s_touch_enabled = true;
    s_touch_gpio_irq_enabled =
        s_touch.config.int_gpio_num != GPIO_NUM_NC;
    return &s_touch_handle;
}

void lv_display_set_color_format(lv_display_t *display,
                                 lv_color_format_t color_format)
{
    if (display != &s_display_handle || s_live.display == 0 ||
            color_format != EXPECTED_COLOR_FORMAT)
    {
        s_contract_error = true;
    }
    s_color_format_calls++;
    s_color_format = color_format;
}

#if CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS
bool lv_display_flush_is_last(lv_display_t *display)
{
    if (display != &s_display_handle || s_live.display == 0)
    {
        s_contract_error = true;
    }
    s_flush_is_last_calls++;
    return s_flush_is_last;
}

int64_t esp_timer_get_time(void)
{
    s_diagnostics_time_us += 100;
    return s_diagnostics_time_us;
}

esp_err_t app_manager_display_diagnostics_start(lv_display_t *display)
{
    if (display != &s_display_handle || s_live.display == 0 ||
            s_diagnostics_ready)
    {
        s_contract_error = true;
        return ESP_ERR_INVALID_STATE;
    }
    s_diagnostics_ready = true;
    return ESP_OK;
}

esp_err_t app_manager_display_diagnostics_stop(void)
{
    s_diagnostics_ready = false;
    return ESP_OK;
}

void app_manager_display_diagnostics_record_submit(lv_display_t *display,
        bool final_flush, uint32_t pixel_count, uint32_t wait_us,
        esp_err_t result)
{
    (void)wait_us;
    if (!s_diagnostics_ready)
    {
        return;
    }
    s_diagnostics_record_calls++;
    s_diagnostics_record_display = display;
    s_diagnostics_record_final_flush = final_flush;
    s_diagnostics_record_pixel_count = pixel_count;
    s_diagnostics_record_result = result;
}
#endif

esp_err_t esp_lv_adapter_pause(int32_t timeout_ms)
{
    if (s_live.adapter == 0 || s_ui_worker || timeout_ms != -1 ||
            (s_lifecycle_paused && !s_lifecycle_access_drained))
    {
        s_contract_error = true;
    }
    _record_event(EVENT_ADAPTER_PAUSE);
    if (_mock_should_fail(MOCK_ADAPTER_PAUSE))
    {
        return s_failure.result;
    }
    s_adapter_paused = true;
    s_paused_fence_complete = false;
    return ESP_OK;
}

esp_err_t esp_lv_adapter_resume(void)
{
    if (s_live.adapter == 0 || s_ui_worker || !s_adapter_paused)
    {
        s_contract_error = true;
    }
    _record_event(EVENT_ADAPTER_RESUME);
    if (_mock_should_fail(MOCK_ADAPTER_RESUME))
    {
        return s_failure.result;
    }
    s_adapter_paused = false;
    s_paused_fence_complete = false;
    return ESP_OK;
}

lv_obj_t *lv_display_get_screen_active(lv_display_t *display)
{
    if (!s_ui_worker || display != &s_display_handle)
    {
        s_contract_error = true;
    }
    _record_event(EVENT_GET_ACTIVE_SCREEN);
    if (_mock_should_fail(MOCK_GET_ACTIVE_SCREEN))
    {
        return NULL;
    }
    return &s_screen_handle;
}

void lv_obj_invalidate(lv_obj_t *obj)
{
    if (!s_ui_worker || obj != &s_screen_handle)
    {
        s_contract_error = true;
    }
    _record_event(EVENT_INVALIDATE);
}

void lv_refr_now(lv_display_t *display)
{
    if (!s_ui_worker || display != &s_display_handle)
    {
        s_contract_error = true;
    }
    _record_event(EVENT_REFRESH);
    if (s_registered_tear_mode == ESP_LV_ADAPTER_TEAR_AVOID_MODE_TE_SYNC)
    {
        (void)esp_lcd_panel_draw_bitmap(s_registered_panel,
                                        0, 0, 16, 8, NULL);
    }
    else if (s_draw_callbacks.custom_draw_bitmap != NULL)
    {
        (void)s_draw_callbacks.custom_draw_bitmap(display, s_registered_panel,
                4, 6, 20, 14, NULL, NULL);
    }
}

void lv_indev_enable(lv_indev_t *indev, bool enable)
{
    const bool initial_disable = !s_ui_worker &&
                                 s_lvgl_lock_depth == 1 &&
                                 s_live.gesture == 0 && !enable;
    if ((!s_ui_worker && !initial_disable) || indev != &s_touch_handle)
    {
        s_contract_error = true;
    }
    if (!initial_disable &&
            ((enable && s_gesture_suspended) ||
             (!enable && !s_gesture_suspended)))
    {
        s_order_error = true;
    }
    s_touch_enabled = enable;
    if (initial_disable)
    {
        s_initial_touch_disable_calls++;
    }
    else
    {
        _record_event(enable ? EVENT_TOUCH_ENABLE : EVENT_TOUCH_DISABLE);
    }
}

void lv_indev_reset(lv_indev_t *indev, lv_obj_t *obj)
{
    const bool initial_reset = !s_ui_worker &&
                               s_lvgl_lock_depth == 1 &&
                               s_live.gesture == 0;
    if ((!s_ui_worker && !initial_reset) ||
            indev != &s_touch_handle || obj != NULL)
    {
        s_contract_error = true;
    }
    if (!initial_reset)
    {
        _record_event(EVENT_TOUCH_RESET);
    }
}

bool esp_lv_adapter_touch_notify_interrupt(lv_indev_t *touch)
{
    if (!s_ui_worker || touch != &s_touch_handle)
    {
        s_contract_error = true;
    }
    _record_event(EVENT_TOUCH_NOTIFY);
    return true;
}

esp_err_t mmap_assets_new(const mmap_assets_config_t *config,
                          mmap_assets_handle_t *ret_item)
{
    _mock_observe_initializing_or_deinitializing();
    if (config == NULL || ret_item == NULL ||
            strcmp(config->partition_label, "res") != 0 ||
            config->max_files != 2 || config->checksum != 0x4303U ||
            config->flags.mmap_enable == 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_MMAP_NEW))
    {
        return s_failure.result;
    }
    s_live.mmap = 1;
    *ret_item = &s_assets_handle;
    return ESP_OK;
}

void *heap_caps_calloc(size_t count, size_t size, uint32_t caps)
{
    if (caps != (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))
    {
        s_contract_error = true;
    }
    return calloc(count, size);
}

void heap_caps_free(void *memory)
{
    free(memory);
}

int mmap_assets_get_stored_files(mmap_assets_handle_t handle)
{
    _mock_observe_initializing_or_deinitializing();
    if (handle != &s_assets_handle || s_live.mmap == 0)
    {
        s_contract_error = true;
    }
    return _mock_should_fail(MOCK_MMAP_FILE_COUNT) ? 0 : 2;
}

const char *mmap_assets_get_name(mmap_assets_handle_t handle, int index)
{
    if (handle != &s_assets_handle || s_live.mmap == 0 || index < 0 || index > 1)
    {
        s_contract_error = true;
        return NULL;
    }
    return index == 0 ? "image.bin" : "font.mtf";
}

const uint8_t *mmap_assets_get_mem(mmap_assets_handle_t handle, int index)
{
    if (handle != &s_assets_handle || s_live.mmap == 0 || index < 0 || index > 1)
    {
        s_contract_error = true;
    }
    return index == 0 ? s_mock_asset_memory : s_font_bytes;
}

int mmap_assets_get_size(mmap_assets_handle_t handle, int index)
{
    if (handle != &s_assets_handle || s_live.mmap == 0 || index < 0 || index > 1)
    {
        s_contract_error = true;
    }
    return index == 0 ? s_mock_asset_size : (int)sizeof(s_font_bytes);
}

esp_err_t esp_lv_adapter_fs_mount(const fs_cfg_t *config,
                                  esp_lv_fs_handle_t *ret_handle)
{
    _mock_observe_initializing_or_deinitializing();
    if (config == NULL || ret_handle == NULL ||
            config->fs_letter != s_expected_drive_letter ||
            config->fs_nums != 2 || config->fs_assets != &s_assets_handle)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_FS_MOUNT))
    {
        return s_failure.result;
    }
    s_live.fs = 1;
    *ret_handle = &s_fs_handle;
    return ESP_OK;
}

mtfont_status_t mtfont_open(mtfont_face_t *face, const void *bytes, size_t length)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_live.fs == 0 || bytes != s_font_bytes || length != sizeof(s_font_bytes))
    {
        s_contract_error = true;
    }
    face->bytes = bytes;
    return _mock_should_fail(MOCK_FONT_OPEN) ? MTFONT_INVALID : MTFONT_OK;
}

bool mtfont_lv_init(mtfont_lv_context_t *ctx, const mtfont_lv_config_t *config)
{
    _mock_observe_initializing_or_deinitializing();
    if (config->face->bytes != s_font_bytes || config->slots == NULL ||
            config->slot_count == 0 || config->pixel_budget == 0)
    {
        s_contract_error = true;
    }
    ctx->config = *config;
    return !_mock_should_fail(MOCK_FONT_INIT);
}

bool mtfont_lv_bind(mtfont_lv_font_t *font, mtfont_lv_context_t *ctx,
                    unsigned px)
{
    _mock_observe_initializing_or_deinitializing();
    if (ctx->config.face->bytes != s_font_bytes || s_live.fonts != 0)
    {
        s_contract_error = true;
    }
    font->font.px = px;
    return !_mock_should_fail(MOCK_FONT_BIND);
}

bool mtfont_lv_clear(mtfont_lv_context_t *ctx)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_live.fonts <= 0 || ctx->config.face->bytes != s_font_bytes ||
            s_live.adapter == 0 || s_live.fs == 0 ||
            s_live.theme != 0 ||
            s_live.control != 0 || s_live.navigation != 0 ||
            s_live.lifecycle != 0 || s_live.presentation != 0 ||
            s_live.registry != 0 ||
            s_live.mailbox != 0 || s_lvgl_lock_depth != 1 ||
            !s_adapter_paused || !s_paused_fence_complete)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_FONT_CLEAR))
    {
        return false;
    }
    s_live.fonts = 0;
    return true;
}

esp_err_t esp_lv_adapter_start(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_live.theme_lvgl == 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_ADAPTER_START))
    {
        return s_failure.result;
    }
    s_live.started = 1;
    return ESP_OK;
}

esp_err_t app_manager_mailbox_init(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (_mock_should_fail(MOCK_MAILBOX_INIT))
    {
        return s_failure.result;
    }
    s_live.mailbox = 1;
    return ESP_OK;
}

esp_err_t app_manager_builtin_registry_validate(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_live.mailbox == 0 ||
            s_live.registry != 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_REGISTRY_VALIDATE))
    {
        return s_failure.result;
    }
    s_live.registry = 1;
    return ESP_OK;
}

void app_manager_builtin_registry_reset(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_live.lifecycle != 0 || s_live.presentation != 0 ||
            s_live.navigation != 0 || s_live.gesture != 0)
    {
        s_contract_error = true;
    }
    s_live.registry = 0;
}

esp_err_t app_manager_presentation_init(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (!s_ui_worker || s_live.registry == 0 || s_live.presentation != 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_PRESENTATION_INIT))
    {
        return s_failure.result;
    }
    s_live.presentation = 1;
    return ESP_OK;
}

esp_err_t app_manager_presentation_deinit(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (!s_ui_worker || s_live.lifecycle != 0 || s_live.navigation != 0 ||
            s_live.gesture != 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_PRESENTATION_DEINIT))
    {
        return s_failure.result;
    }
    s_live.presentation = 0;
    return ESP_OK;
}

esp_err_t app_manager_lifecycle_configure(
    size_t max_resident_apps, app_manager_resident_policy_t policy,
    const app_manager_transition_t *app_forward,
    const app_manager_transition_t *app_back,
    const app_manager_transition_t *page_forward,
    const app_manager_transition_t *page_back,
    void (*foreground)(const char *app_id))
{
    _mock_observe_initializing_or_deinitializing();
    if (foreground != NULL || max_resident_apps != 0U || policy != APP_MANAGER_RESIDENT_REJECT ||
            app_forward == NULL || app_back == NULL ||
            page_forward == NULL || page_back == NULL ||
            s_live.registry == 0 || s_live.presentation == 0 ||
            s_live.lifecycle != 0)
    {
        s_contract_error = true;
    }
    return _mock_should_fail(MOCK_LIFECYCLE_CONFIGURE) ?
           s_failure.result : ESP_OK;
}

esp_err_t app_manager_lifecycle_init(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_live.registry == 0 || s_live.presentation == 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_LIFECYCLE_INIT))
    {
        return s_failure.result;
    }
    s_live.lifecycle = 1;
    s_lifecycle_admission_closed = false;
    return ESP_OK;
}

esp_err_t app_manager_navigation_init(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_live.lifecycle == 0 || s_live.presentation == 0 ||
            s_live.navigation != 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_NAVIGATION_INIT))
    {
        return s_failure.result;
    }
    s_live.navigation = 1;
    return ESP_OK;
}

esp_err_t app_manager_navigation_suspend_begin(void)
{
    return ESP_OK;
}

esp_err_t app_manager_navigation_suspend_end(void)
{
    return ESP_OK;
}

esp_err_t app_manager_navigation_deinit(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_ui_worker || s_live.control != 0 || s_live.lifecycle == 0 ||
            (s_live.gesture != 0 && s_gesture_accepting))
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_NAVIGATION_DEINIT))
    {
        return s_failure.result;
    }
    s_live.navigation = 0;
    return ESP_OK;
}

esp_err_t app_manager_back_gesture_init(lv_display_t *display,
                                        lv_indev_t *touch)
{
    _mock_observe_initializing_or_deinitializing();
    if (!s_ui_worker || display != &s_display_handle ||
            touch != &s_touch_handle || s_live.navigation == 0 ||
            s_live.lifecycle == 0 || s_live.presentation == 0 ||
            s_live.gesture != 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_GESTURE_INIT))
    {
        return s_failure.result;
    }
    s_live.gesture = 1;
    s_gesture_accepting = true;
    s_gesture_suspended = false;
    return ESP_OK;
}

esp_err_t app_manager_back_gesture_shutdown_begin(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_ui_worker || s_live.gesture == 0 || s_live.control != 0 ||
            (s_gesture_accepting && s_live.navigation == 0))
    {
        s_contract_error = true;
    }
    s_gesture_accepting = false;
    s_gesture_suspended = true;
    return _mock_should_fail(MOCK_GESTURE_SHUTDOWN) ?
           s_failure.result : ESP_OK;
}

esp_err_t app_manager_back_gesture_deinit(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (!s_ui_worker || s_live.gesture == 0 || s_gesture_accepting ||
            s_live.navigation != 0 || s_live.lifecycle != 0 ||
            s_live.presentation == 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_GESTURE_DEINIT))
    {
        return s_failure.result;
    }
    s_live.gesture = 0;
    return ESP_OK;
}

void app_manager_back_gesture_screen_suspend(void)
{
    if (!s_ui_worker || s_live.gesture == 0)
    {
        s_contract_error = true;
        return;
    }
    s_gesture_suspended = true;
}

void app_manager_back_gesture_screen_resume(void)
{
    if (!s_ui_worker || s_live.gesture == 0)
    {
        s_contract_error = true;
        return;
    }
    s_gesture_suspended = false;
}

esp_err_t app_manager_control_init(const app_manager_config_t *config)
{
    _mock_observe_initializing_or_deinitializing();
    if (config == NULL || s_live.navigation == 0 || s_live.gesture == 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_CONTROL_INIT))
    {
        /* The adapter marks control cleanup-ready before calling this port. */
        s_live.control = 1;
        return s_failure.result;
    }
    s_live.control = 1;
    return ESP_OK;
}

esp_err_t app_manager_control_commit_display(void)
{
    if (s_live.control == 0)
    {
        return ESP_ERR_INVALID_STATE;
    }
    ++s_display_commit_calls;
    s_touch_enabled_at_display_commit = s_touch_enabled;
    s_touch_irq_enabled_at_display_commit = s_touch_gpio_irq_enabled;
    s_touch_gpio_irq_enabled = true;
    _record_event(EVENT_DISPLAY_COMMIT);
    return ESP_OK;
}

esp_err_t app_manager_control_deinit(void)
{
    _mock_observe_initializing_or_deinitializing();
    _record_event(EVENT_CONTROL_DEINIT);
    if (_mock_should_fail(MOCK_CONTROL_DEINIT))
    {
        return s_failure.result;
    }
    if (app_manager_display_is_sleeping())
    {
        esp_err_t result = app_manager_display_sleep_prepare();
        if (result != ESP_OK)
        {
            return result;
        }
        result = app_manager_display_sleep_recover();
        if (result != ESP_OK)
        {
            return result;
        }
    }
    s_live.control = 0;
    return ESP_OK;
}

esp_err_t app_manager_lifecycle_screen_pause(void)
{
    if (!s_ui_worker || s_live.lifecycle == 0 ||
            s_lifecycle_admission_closed)
    {
        s_contract_error = true;
        return ESP_ERR_INVALID_STATE;
    }
    if (s_lifecycle_paused)
    {
        return ESP_OK;
    }
    _record_event(EVENT_LIFECYCLE_PAUSE);
    if (_mock_should_fail(MOCK_LIFECYCLE_PAUSE))
    {
        return s_failure.result;
    }
    s_lifecycle_paused = true;
    s_lifecycle_access_drained = false;
    return ESP_OK;
}

esp_err_t app_manager_lifecycle_screen_access_wait(void)
{
    if (s_ui_worker || s_live.lifecycle == 0 || !s_lifecycle_paused ||
            s_adapter_paused)
    {
        s_contract_error = true;
        return ESP_ERR_INVALID_STATE;
    }
    if (_mock_should_fail(MOCK_LIFECYCLE_ACCESS_WAIT))
    {
        return s_failure.result;
    }
    s_lifecycle_access_drained = true;
    return ESP_OK;
}

esp_err_t app_manager_lifecycle_shutdown_begin_and_wait(void)
{
    if (s_ui_worker || s_live.lifecycle == 0 || s_live.control != 0)
    {
        s_contract_error = true;
        return ESP_ERR_INVALID_STATE;
    }
    if (_mock_should_fail(MOCK_LIFECYCLE_SHUTDOWN_BEGIN))
    {
        return s_failure.result;
    }
    s_lifecycle_admission_closed = true;
    return ESP_OK;
}

esp_err_t app_manager_lifecycle_screen_resume(void)
{
    if (!s_ui_worker || s_live.lifecycle == 0 ||
            s_lifecycle_admission_closed)
    {
        s_contract_error = true;
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_lifecycle_paused)
    {
        return ESP_OK;
    }
    s_lifecycle_paused = false;
    s_lifecycle_access_drained = false;
    _record_event(EVENT_LIFECYCLE_RESUME);
    return _mock_should_fail(MOCK_LIFECYCLE_RESUME) ?
           s_failure.result : ESP_OK;
}

esp_err_t app_manager_lifecycle_deinit(void)
{
    _mock_observe_initializing_or_deinitializing();
    _record_event(EVENT_LIFECYCLE_DEINIT);
    if (s_live.control != 0 || s_live.navigation != 0 || !s_ui_worker)
    {
        s_order_error = true;
    }
    if (_mock_should_fail(MOCK_LIFECYCLE_DEINIT))
    {
        return s_failure.result;
    }
    s_lifecycle_paused = false;
    s_lifecycle_access_drained = false;
    s_lifecycle_admission_closed = false;
    s_live.lifecycle = 0;
    return ESP_OK;
}

void app_manager_lifecycle_force_deinit(void)
{
    (void)app_manager_lifecycle_deinit();
}

esp_err_t app_manager_mailbox_shutdown_call(app_manager_ui_call_fn callback,
        void *arg)
{

    _mock_observe_initializing_or_deinitializing();
    _record_event(EVENT_LIFECYCLE_SHUTDOWN);
    if (_mock_should_fail(MOCK_LIFECYCLE_SHUTDOWN))
    {
        return s_failure.result;
    }
    if (callback == NULL || s_live.mailbox == 0 ||
            s_live.navigation != 0 ||
            (s_live.gesture != 0 && s_gesture_accepting) ||
            s_live.control != 0 || s_adapter_paused ||
            (!s_lifecycle_admission_closed && s_live.lifecycle != 0))
    {
        s_contract_error = true;
        return ESP_FAIL;
    }
    s_ui_worker = true;
    esp_err_t result = callback(arg);
    s_ui_worker = false;
    return result;
}

esp_err_t app_manager_mailbox_deinit(void)
{
    _mock_observe_initializing_or_deinitializing();
    _record_event(EVENT_MAILBOX_DEINIT);
    if (s_live.control != 0 || s_live.navigation != 0 ||
            s_live.lifecycle != 0 || s_live.presentation != 0 ||
            s_live.gesture != 0 || s_live.registry != 0)
    {
        s_order_error = true;
    }
    if (s_adapter_paused)
    {
        s_order_error = true;
    }
    if (_mock_should_fail(MOCK_MAILBOX_DEINIT))
    {
        return s_failure.result;
    }
    s_live.mailbox = 0;
    return ESP_OK;
}

bool app_manager_mailbox_is_worker(void)
{
    return s_ui_worker;
}

esp_err_t app_manager_ui_call(app_manager_ui_call_fn callback, void *arg,
                              uint32_t timeout_ms)
{
    if (callback == NULL || timeout_ms != UINT32_MAX || s_ui_worker)
    {
        s_contract_error = true;
        return ESP_FAIL;
    }
    if (_mock_should_fail(MOCK_UI_CALL))
    {
        return s_failure.result;
    }
    s_ui_worker = true;
    esp_err_t result = callback(arg);
    s_ui_worker = false;
    return result;
}

esp_err_t esp_lv_adapter_lock(int32_t timeout_ms)
{
    _mock_observe_initializing_or_deinitializing();
    if (timeout_ms != -1 || s_live.adapter == 0)
    {
        s_contract_error = true;
    }
    if (_mock_should_fail(MOCK_ADAPTER_LOCK))
    {
        return s_failure.result;
    }
    s_lvgl_lock_depth++;
    return ESP_OK;
}

void esp_lv_adapter_unlock(void)
{
    _mock_observe_initializing_or_deinitializing();
    if (s_lvgl_lock_depth != 1)
    {
        s_contract_error = true;
        return;
    }
    s_lvgl_lock_depth--;
}

esp_err_t esp_lv_adapter_deinit(void)
{
    _mock_observe_initializing_or_deinitializing();
    _record_event(EVENT_ADAPTER_DEINIT);
    if (s_live.control != 0 || s_live.navigation != 0 ||
            s_live.lifecycle != 0 || s_live.presentation != 0 ||
            s_live.gesture != 0 || s_live.registry != 0 ||
            s_live.mailbox != 0 || s_live.fonts != 0 ||
            s_lvgl_lock_depth != 0 || !s_adapter_paused ||
            (s_live.display != 0 && !s_paused_fence_complete))
    {
        s_order_error = true;
    }
    const bool fail = _mock_should_fail(MOCK_ADAPTER_DEINIT);
    if (fail && s_adapter_deinit_keeps_initialized)
    {
        return s_failure.result;
    }
    s_live.started = 0;
    s_live.fs = 0;
    s_live.touch = 0;
    s_live.display = 0;
    s_live.adapter = 0;
    s_touch_enabled = false;
    s_touch_gpio_irq_enabled = false;
    s_adapter_paused = false;
    s_paused_fence_complete = false;
    return fail ? s_failure.result : ESP_OK;
}

bool esp_lv_adapter_is_initialized(void)
{
    return s_live.adapter != 0;
}

esp_err_t mmap_assets_del(mmap_assets_handle_t handle)
{
    _mock_observe_initializing_or_deinitializing();
    if (handle != &s_assets_handle || s_live.mmap == 0)
    {
        s_contract_error = true;
    }
    if (s_live.adapter != 0 && s_live.fs != 0)
    {
        s_order_error = true;
    }
    s_calls[MOCK_MMAP_DEL]++;
    if (s_mmap_del_failures_remaining != 0)
    {
        s_mmap_del_failures_remaining--;
        return ESP_FAIL;
    }
    if (s_failure.op == MOCK_MMAP_DEL)
    {
        s_failure.seen++;
        if (s_failure.seen == s_failure.occurrence)
        {
            return s_failure.result;
        }
    }
    s_live.mmap = 0;
    return ESP_OK;
}

bool app_manager_control_notify_touch_activity_from_isr(void)
{
    s_touch_notifications++;
    return true;
}

static void _check_clean_state(void)
{
    CHECK(!app_manager_is_initialized());
    CHECK(app_manager_get_device_info() == NULL);
    CHECK(_mock_resources_are_zero());
    CHECK(!s_order_error);
    CHECK(!s_contract_error);
    CHECK(!s_state_observation_error);
    CHECK(!s_adapter_paused);
    CHECK(!s_paused_fence_complete);
    CHECK(!s_lifecycle_paused);
    CHECK(!s_lifecycle_access_drained);
    CHECK(!s_lifecycle_admission_closed);
    CHECK(!s_gesture_accepting);
    CHECK(s_gesture_suspended);
    CHECK(!host_charging_initialized);
    CHECK(!host_control_center_initialized);
    CHECK(!host_task_switcher_initialized);
    CHECK(!s_touch_enabled);
    CHECK(!s_touch_gpio_irq_enabled);
#if CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS
    CHECK(!s_diagnostics_ready);
#endif
}

static void _init_then_deinit_successfully(void)
{
    app_manager_config_t config = _make_config();
    unsigned font_init_calls = s_calls[MOCK_FONT_INIT];
    unsigned bind_calls = s_calls[MOCK_FONT_BIND];
    unsigned theme_attach_calls = s_calls[MOCK_THEME_LVGL_ATTACH];
    unsigned theme_detach_calls = s_calls[MOCK_THEME_LVGL_DETACH];
    unsigned ui_calls = s_calls[MOCK_UI_CALL];
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_is_initialized());
    const app_manager_device_info_t *device_info =
        app_manager_get_device_info();
    CHECK(device_info != NULL);
    CHECK(device_info->panel == config.device_info.panel);
    CHECK(device_info->platform == config.device_info.platform);
    CHECK(s_live.fonts == APP_THEME_FONT_MAX);
    CHECK(s_calls[MOCK_FONT_INIT] - font_init_calls == 1U);
    CHECK(s_calls[MOCK_FONT_BIND] - bind_calls == APP_THEME_FONT_MAX);
    CHECK(s_calls[MOCK_THEME_LVGL_ATTACH] == theme_attach_calls + 1U);
    CHECK(s_calls[MOCK_UI_CALL] == ui_calls + 1U);
    CHECK(host_charging_initialized);
    CHECK(host_task_switcher_initialized);
    CHECK(host_control_center_initialized);
    CHECK(!s_order_error);
    CHECK(!s_contract_error);
    CHECK(!s_state_observation_error);
    CHECK(app_manager_deinit() == ESP_OK);
    CHECK(s_calls[MOCK_THEME_LVGL_DETACH] == theme_detach_calls + 1U);
    _check_clean_state();
}

static void _test_invalid_config_and_ready_state(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(!app_manager_is_initialized());
    CHECK(app_manager_init(NULL) == ESP_ERR_INVALID_ARG);

    const bsp_display_port_t *valid_port = config.disp_port;
    config.disp_port = NULL;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    config.disp_port = valid_port;

    bsp_display_port_t bad_port = *valid_port;
    config.disp_port = &bad_port;
    bad_port.panel = NULL;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    bad_port = *valid_port;
    bad_port.panel_io = NULL;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    bad_port = *valid_port;
    bad_port.touch = NULL;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    bad_port = *valid_port;
    bad_port.transport.kind = BSP_DISPLAY_TRANSPORT_UNKNOWN;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    bad_port = *valid_port;
    bad_port.transport.dma_max_full_lines = 0U;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    bad_port = *valid_port;
    bad_port.transport.max_transfer_lines = 45U;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    bad_port = *valid_port;
    bad_port.transport.bits_per_pixel = 24U;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    bad_port = *valid_port;
    bad_port.te.gpio_num = -1;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    CHECK(s_calls[MOCK_THEME_INIT] == 0);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    config.res_fs_letter = 0;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    _check_clean_state();

    _mock_reset();
    static const uint16_t short_fonts[APP_THEME_FONT_MAX - 1U] =
    {
        24U, 20U, 30U, 36U, 56U, 64U,
    };
    config = _make_config();
    config.font_sizes = short_fonts;
    config.font_count = APP_THEME_FONT_MAX - 1U;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    _check_clean_state();

    _mock_reset();
    static const uint16_t configured_fonts[APP_THEME_FONT_MAX] =
        APP_THEME_FONT_SIZES;
    config = _make_config();
    config.font_sizes = configured_fonts;
    config.font_count = APP_THEME_FONT_MAX;
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_is_initialized());
    unsigned init_calls = s_calls[MOCK_THEME_INIT];
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_calls[MOCK_THEME_INIT] == init_calls);
    ++config.control_task_priority;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_STATE);
    --config.control_task_priority;
    config.key_action_ops.set_mute = _key_set_mute_alt;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_STATE);
    config.key_action_ops.set_mute = _key_set_mute;
    config.control_center_ops.get_mute = _key_get_mute;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_STATE);
    config.control_center_ops.get_mute = NULL;
    config.pm_callbacks.idle = _pm_idle;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_STATE);
    config.pm_callbacks.idle = NULL;
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_resource_drive_letter_is_forwarded(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    config.res_fs_letter = 'R';
    s_expected_drive_letter = 'R';

    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_semantic_image_resources(void)
{
    static const app_manager_image_resource_config_t image =
    {
        .semantic_id = 0x1001U,
        .asset_index = 0U,
        .width = 2U,
        .height = 2U,
    };
    const lv_image_dsc_t *descriptor = NULL;

    _mock_reset();
    CHECK(app_manager_get_image(image.semantic_id, &descriptor) ==
          ESP_ERR_INVALID_STATE);
    app_manager_config_t config = _make_config();
    config.image_resources = &image;
    config.image_resource_count = 1U;
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_get_image(0U, &descriptor) == ESP_ERR_INVALID_ARG);
    CHECK(app_manager_get_image(image.semantic_id, NULL) ==
          ESP_ERR_INVALID_ARG);
    CHECK(app_manager_get_image(0xFFFFU, &descriptor) == ESP_ERR_NOT_FOUND);
    CHECK(app_manager_get_image(image.semantic_id, &descriptor) == ESP_OK);
    CHECK(descriptor != NULL);
    CHECK(descriptor->header.magic == LV_IMAGE_HEADER_MAGIC);
    CHECK(descriptor->header.cf == LV_COLOR_FORMAT_RGB565A8);
    CHECK(descriptor->header.w == image.width);
    CHECK(descriptor->header.h == image.height);
    CHECK(descriptor->data == s_mock_asset_memory + sizeof(lv_image_header_t));
    CHECK(descriptor->data_size == 12U);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();

    /* Native opaque backgrounds omit the independent A8 plane. The binding
     * and the BIN header must still agree before exposing the mmap pointer. */
    app_manager_image_resource_config_t background = image;
    background.opaque = true;
    _mock_reset();
    config = _make_config();
    config.image_resources = &background;
    config.image_resource_count = 1U;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    _check_clean_state();

    _mock_reset();
    s_mock_image_file.header.cf = LV_COLOR_FORMAT_RGB565;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_SIZE);
    _check_clean_state();

    _mock_reset();
    s_mock_image_file.header.cf = LV_COLOR_FORMAT_RGB565;
    s_mock_asset_size = (int)sizeof(lv_image_header_t) + 8;
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_get_image(image.semantic_id, &descriptor) == ESP_OK);
    CHECK(descriptor->header.cf == LV_COLOR_FORMAT_RGB565);
    CHECK(descriptor->data == s_mock_asset_memory + sizeof(lv_image_header_t));
    CHECK(descriptor->data_size == 8U);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    config.image_resources = &image;
    config.image_resource_count = 1U;
    s_mock_image_file.header.magic = 0U;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    config.image_resources = &image;
    config.image_resource_count = 1U;
    s_mock_image_file.header.w = 3U;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    config.image_resources = &image;
    config.image_resource_count = 1U;
    s_mock_asset_size = (int)sizeof(lv_image_header_t);
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_SIZE);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    config.image_resources = &image;
    config.image_resource_count = 1U;
    s_mock_asset_size = (int)sizeof(lv_image_header_t) + 11;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_SIZE);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    config.image_resources = &image;
    config.image_resource_count = 1U;
    s_mock_asset_size = (int)sizeof(lv_image_header_t) + 13;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_SIZE);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    config.image_resources = &image;
    config.image_resource_count = 1U;
    s_mock_image_file.header.stride = 5U;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    config.image_resources = &image;
    config.image_resource_count = 1U;
    s_mock_image_file.header.flags = LV_IMAGE_FLAGS_COMPRESSED;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    config.image_resources = &image;
    config.image_resource_count = 1U;
    s_mock_image_file.header.stride = 6U;
    s_mock_asset_size = (int)sizeof(lv_image_header_t) +
                        (int)sizeof(s_mock_image_file.pixels);
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_get_image(image.semantic_id, &descriptor) == ESP_OK);
    CHECK(descriptor->header.stride == 6U);
    CHECK(descriptor->data_size == sizeof(s_mock_image_file.pixels));
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();

    _mock_reset();
    app_manager_image_resource_config_t images[] = {image, image, image};
    images[0].semantic_id = UINT32_MAX;
    images[1].semantic_id = 1U;
    config = _make_config();
    config.image_resources = images;
    config.image_resource_count = sizeof(images) / sizeof(images[0]);
    CHECK(app_manager_init(&config) == ESP_OK);

    const lv_image_dsc_t *first = NULL;
    const lv_image_dsc_t *middle = NULL;
    const lv_image_dsc_t *last = NULL;
    CHECK(app_manager_get_image(1U, &first) == ESP_OK);
    CHECK(app_manager_get_image(image.semantic_id, &middle) == ESP_OK);
    CHECK(app_manager_get_image(UINT32_MAX, &last) == ESP_OK);
    CHECK(first != NULL && middle != NULL && last != NULL);
    CHECK(first != middle && first != last && middle != last);
    CHECK(app_manager_get_image(0x1000U, &descriptor) == ESP_ERR_NOT_FOUND);
    CHECK(app_manager_get_image(image.semantic_id, &descriptor) == ESP_OK);
    CHECK(descriptor == middle);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();

    _mock_reset();
    images[2].semantic_id = images[0].semantic_id;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_ARG);
    _check_clean_state();
}

static void _test_disabled_te_uses_default_mode(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    const bsp_display_port_t saved_port = s_display_port;
#if CONFIG_IDF_TARGET_ESP32P4
    s_display_port.width = 320;
    s_display_port.height = 480;
    s_display_port.transport.kind = BSP_DISPLAY_TRANSPORT_SPI;
    s_display_port.transport.clock_hz = 80000000U;
    s_display_port.transport.data_lines = 1U;
    s_display_port.transport.max_transfer_lines = 20U;
    s_display_port.transport.dma_max_full_lines = 20U;
#elif CONFIG_IDF_TARGET_ESP32S31
    s_display_port.width = 480;
    s_display_port.height = 480;
    s_display_port.transport.kind = BSP_DISPLAY_TRANSPORT_QSPI;
    s_display_port.transport.clock_hz = 48000000U;
    s_display_port.transport.data_lines = 4U;
    s_display_port.transport.max_transfer_lines = 30U;
    s_display_port.transport.dma_max_full_lines = 30U;
    s_display_port.transport.transaction_queue_depth = 15U;
    s_display_port.transport.psram_dma_direct = true;
    s_display_port.transport.x_alignment = 4U;
    s_display_port.transport.y_alignment = 2U;
#endif
    s_display_port.te.enabled = false;

    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_registered_panel == &s_panel);
    CHECK(s_registered_tear_mode ==
          ESP_LV_ADAPTER_TEAR_AVOID_MODE_DEFAULT);
    CHECK(s_color_format_calls == 1U);
    CHECK(s_color_format == EXPECTED_COLOR_FORMAT);
    CHECK(s_draw_callback_registrations == 1U);
#if CONFIG_IDF_TARGET_ESP32S31
    CHECK(s_area_rounder_cb != NULL);
    lv_area_t area = {.x1 = 475, .y1 = 479, .x2 = 500, .y2 = 479};
    s_area_rounder_cb(&area, s_area_rounder_user_data);
    CHECK(area.x1 == 472);
    CHECK(area.x2 == 479);
    CHECK(area.y1 == 478);
    CHECK(area.y2 == 479);
#endif
    s_draw_bitmap_result = ESP_FAIL;
    CHECK(app_manager_display_commit_initial() == ESP_FAIL);
    CHECK(s_panel_draw_calls == 1U);
    CHECK(s_display_commit_calls == 0U);
    s_draw_bitmap_result = ESP_OK;
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
    s_display_port = saved_port;
}

static void _test_te_profile_uses_proxy_and_disables_startup_touch(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();

    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_registered_panel != NULL);
    CHECK(s_registered_panel != &s_panel);
    CHECK(s_registered_tear_mode ==
          ESP_LV_ADAPTER_TEAR_AVOID_MODE_TE_SYNC);
    CHECK(s_color_format_calls == 1U);
    CHECK(s_color_format == EXPECTED_COLOR_FORMAT);
    CHECK(s_draw_callback_registrations == 0U);
    CHECK(s_initial_touch_disable_calls == 1U);
    CHECK(s_gpio_disable_calls == 1U);
    CHECK(!s_touch_enabled);
    CHECK(!s_touch_gpio_irq_enabled);

    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _wait_for_window(uint16_t width, uint16_t y_start, uint16_t y_end)
{
    CHECK(s_ui_worker && width == 16U && y_start == 6U && y_end == 14U);
    ++s_te_wait_calls;
}

static void _test_board_managed_te_waits_before_draw(void)
{
    const bsp_display_port_t saved_port = s_display_port;
    _mock_reset();
    s_display_port.te.wait_for_window = _wait_for_window;
    app_manager_config_t config = _make_config();

    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_registered_panel == &s_panel);
    CHECK(s_registered_tear_mode ==
          ESP_LV_ADAPTER_TEAR_AVOID_MODE_DEFAULT);
    CHECK(s_draw_callbacks.custom_draw_bitmap != NULL);
    CHECK(s_draw_callback_registrations == 1U);

    s_draw_bitmap_result = ESP_FAIL;
    CHECK(app_manager_display_commit_initial() == ESP_FAIL);
    CHECK(s_te_wait_calls == 1U);
    CHECK(s_panel_draw_calls == 1U);
    CHECK(s_display_commit_calls == 0U);
    CHECK(!s_touch_enabled);
    CHECK(app_manager_display_enable_startup_touch() ==
          ESP_ERR_INVALID_STATE);

    s_draw_bitmap_result = ESP_OK;
    CHECK(app_manager_display_commit_initial() == ESP_OK);
    CHECK(s_te_wait_calls == 2U);
    CHECK(s_panel_draw_calls == 2U);
    CHECK(app_manager_init(&config) == ESP_OK);
    s_display_port.te.wait_for_window = NULL;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_STATE);
    s_display_port.te.wait_for_window = _wait_for_window;
    CHECK(s_display_commit_calls == 1U);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();

    _mock_reset();
    s_display_port.te.enabled = false;
    config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_registered_panel == &s_panel);
    CHECK(app_manager_display_commit_initial() == ESP_OK);
    CHECK(s_te_wait_calls == 0U);
    CHECK(s_panel_draw_calls == 1U);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
    s_display_port = saved_port;
}

static void _test_te_register_failure_clears_proxy_after_deinit(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    _mock_inject(MOCK_REGISTER_DISPLAY, 1);

    CHECK(app_manager_init(&config) == ESP_FAIL);
    esp_lcd_panel_handle_t proxy = s_registered_panel;
    CHECK(proxy != NULL && proxy != &s_panel);
    CHECK(esp_lcd_panel_draw_bitmap(proxy, 0, 0, 16, 8, NULL) ==
          ESP_ERR_INVALID_STATE);
    _check_clean_state();
}

static void _test_x_alignment_zero_skips_area_rounder(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(s_display_port.transport.x_alignment == 0U);

    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_calls[MOCK_SET_AREA_ROUNDER] == 0U);
    CHECK(s_area_rounder_registrations == 0U);
    CHECK(s_area_rounder_cb == NULL);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_x_alignment_registers_area_rounder(void)
{
    _mock_reset();
    bsp_display_port_t aligned_port = s_display_port;
    aligned_port.transport.x_alignment = 4U;
    app_manager_config_t config = _make_config();
    config.disp_port = &aligned_port;
    const int32_t right_edge = (int32_t)aligned_port.width - 1;

    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_calls[MOCK_SET_AREA_ROUNDER] == 1U);
    CHECK(s_area_rounder_registrations == 1U);
    CHECK(s_area_rounder_cb != NULL);
    CHECK(s_area_rounder_user_data != NULL);
    CHECK(s_color_format_calls == 1U);

    lv_area_t area = {.x1 = 5, .y1 = 10, .x2 = 18, .y2 = 20};
    s_area_rounder_cb(&area, s_area_rounder_user_data);
    CHECK(area.x1 == 4);
    CHECK(area.x2 == 19);
    CHECK(area.y1 == 10);
    CHECK(area.y2 == 20);

    area = (lv_area_t)
    {
        .x1 = -3, .y1 = 7, .x2 = 10, .y2 = 30
    };
    s_area_rounder_cb(&area, s_area_rounder_user_data);
    CHECK(area.x1 == 0);
    CHECK(area.x2 == 11);
    CHECK(area.y1 == 7);
    CHECK(area.y2 == 30);

    area = (lv_area_t)
    {
        .x1 = 361, .y1 = 3, .x2 = 400, .y2 = 40
    };
    s_area_rounder_cb(&area, s_area_rounder_user_data);
    CHECK(area.x1 == 360);
    CHECK(area.x2 == right_edge);
    CHECK(area.y1 == 3);
    CHECK(area.y2 == 40);

    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_mosaico_partial_areas(void)
{
    _mock_reset();
    const bsp_display_port_t saved_port = s_display_port;
    s_display_port.width = 480;
    s_display_port.height = 480;
    s_display_port.te.wait_for_window = _wait_for_window;
    s_display_port.transport.x_alignment = 4U;
    s_display_port.transport.y_alignment = 2U;
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_area_rounder_cb != NULL && s_area_rounder_user_data != NULL);

    /* Inclusive bounds, including successive 32x32 bubble positions. */
    const lv_area_t cases[][2] =
    {
        {{5, 3, 10, 8}, {4, 2, 11, 9}},
        {{479, 479, 479, 479}, {476, 478, 479, 479}},
        {{-3, -5, 10, 8}, {0, 0, 11, 9}},
        {{5, 3, 36, 34}, {4, 2, 39, 35}},
        {{38, 35, 69, 66}, {36, 34, 71, 67}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        lv_area_t area = cases[i][0];
        const lv_area_t expected = cases[i][1];
        for (int pass = 0; pass < 2; ++pass)
        {
            s_area_rounder_cb(&area, s_area_rounder_user_data);
            CHECK(area.x1 == expected.x1 && area.x2 == expected.x2);
            CHECK(area.y1 == expected.y1 && area.y2 == expected.y2);
        }
    }

    s_display_port.transport.y_alignment = 4U;
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_STATE);
    s_display_port.transport.y_alignment = 2U;
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_area_rounder_registrations == 1U);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
    s_display_port = saved_port;
}

static void _test_y_alignment_cases(void)
{
    _mock_reset();
    const bsp_display_port_t saved_port = s_display_port;
    s_display_port.te.enabled = false;
    s_display_port.transport.x_alignment = 0U;
    s_display_port.transport.y_alignment = 2U;
    app_manager_config_t config = _make_config();

    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_calls[MOCK_SET_AREA_ROUNDER] == 1U);
    CHECK(s_area_rounder_cb != NULL);
    lv_area_t area = {.x1 = 5, .y1 = 3, .x2 = 10, .y2 = 8};
    s_area_rounder_cb(&area, s_area_rounder_user_data);
    CHECK(area.x1 == 5 && area.y1 == 2 && area.x2 == 10 && area.y2 == 9);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();

    _mock_reset();
    s_display_port.transport.y_alignment = 1U;
    config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_calls[MOCK_SET_AREA_ROUNDER] == 0U);
    CHECK(s_area_rounder_registrations == 0U);
    CHECK(s_area_rounder_cb == NULL);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
    s_display_port = saved_port;
}

static void _test_area_rounder_failure_unwinds(void)
{
    _mock_reset();
    bsp_display_port_t aligned_port = s_display_port;
    aligned_port.transport.x_alignment = 4U;
    app_manager_config_t config = _make_config();
    config.disp_port = &aligned_port;
    _mock_inject(MOCK_SET_AREA_ROUNDER, 1U);

    CHECK(app_manager_init(&config) == ESP_FAIL);
    CHECK(s_failure.seen == 1U);
    CHECK(s_calls[MOCK_SET_AREA_ROUNDER] == 1U);
    CHECK(s_area_rounder_registrations == 0U);
    CHECK(s_area_rounder_cb == NULL);
    CHECK(s_color_format_calls == 0U);
    _check_clean_state();

    _mock_clear_injection();
    _init_then_deinit_successfully();
}

#if CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS
static void _test_diagnostics_bitmap_display_contract(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    s_draw_during_display_registration = true;

    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_panel_draw_calls == 1U);
    CHECK(s_flush_is_last_calls == 0U);
    CHECK(s_diagnostics_record_calls == 0U);
    CHECK(app_manager_display_commit_initial() == ESP_OK);
    CHECK(s_flush_is_last_calls == 1U);
    CHECK(s_diagnostics_record_calls == 1U);
    CHECK(s_diagnostics_record_display == &s_display_handle);
    CHECK(s_diagnostics_record_final_flush);
    CHECK(s_diagnostics_record_pixel_count == 128U);
    CHECK(s_diagnostics_record_result == ESP_OK);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();

    _mock_reset();
    config = _make_config();
    s_display_port.te.enabled = false;
    s_flush_is_last = false;
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_display_commit_initial() == ESP_OK);
    CHECK(s_flush_is_last_calls == 1U);
    CHECK(s_diagnostics_record_calls == 1U);
    CHECK(s_diagnostics_record_display == &s_display_handle);
    CHECK(!s_diagnostics_record_final_flush);
    CHECK(s_diagnostics_record_pixel_count == 128U);
    CHECK(s_diagnostics_record_result == ESP_OK);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
    s_display_port.te.enabled = true;
}
#endif

static void _test_polling_touch_skips_gpio_disable(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    s_touch.config.int_gpio_num = GPIO_NUM_NC;

    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_gpio_disable_calls == 0U);
    CHECK(!s_touch_enabled);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
    s_touch.config.int_gpio_num = 12;
}

typedef struct init_failure_case
{
    mock_op_t op;
    unsigned occurrence;
    const char *name;
} init_failure_case_t;

static void _test_each_init_failure_rolls_back(void)
{
    static const init_failure_case_t cases[] =
    {
        {MOCK_THEME_INIT, 1, "theme"},
        {MOCK_ADAPTER_INIT, 1, "adapter"},
        {MOCK_REGISTER_DISPLAY, 1, "display"},
        {MOCK_REGISTER_TOUCH, 1, "touch"},
        {MOCK_GPIO_INTR_DISABLE, 1, "touch GPIO"},
        {MOCK_ADAPTER_LOCK, 1, "initial touch lock"},
        {MOCK_MMAP_NEW, 1, "mmap"},
        {MOCK_MMAP_FILE_COUNT, 1, "empty assets"},
        {MOCK_FS_MOUNT, 1, "filesystem"},
        {MOCK_FONT_OPEN, 1, "font open"},
        {MOCK_FONT_INIT, 1, "font init"},
        {MOCK_FONT_BIND, 4, "font bind"},
        {MOCK_THEME_SET_FONT, 4, "theme font"},
        {MOCK_THEME_LVGL_ATTACH, 1, "theme lvgl attach"},
        {MOCK_ADAPTER_START, 1, "adapter start"},
        {MOCK_MAILBOX_INIT, 1, "mailbox"},
        {MOCK_REGISTRY_VALIDATE, 1, "registry"},
        {MOCK_UI_CALL, 1, "ui call"},
        {MOCK_PRESENTATION_INIT, 1, "presentation"},
        {MOCK_LIFECYCLE_CONFIGURE, 1, "lifecycle config"},
        {MOCK_LIFECYCLE_INIT, 1, "lifecycle"},
        {MOCK_NAVIGATION_INIT, 1, "navigation"},
        {MOCK_GESTURE_INIT, 1, "back gesture"},
        {MOCK_CONTROL_INIT, 1, "control"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        (void)cases[i].name;
        _mock_reset();
        app_manager_config_t config = _make_config();
        _mock_inject(cases[i].op, cases[i].occurrence);
        CHECK(app_manager_init(&config) != ESP_OK);
        CHECK(s_failure.seen == cases[i].occurrence);
        _check_clean_state();

        _mock_clear_injection();
        _init_then_deinit_successfully();
    }
}

static void _test_service_init_failures_roll_back(void)
{
    esp_err_t *const init_results[] =
    {
        &host_charging_init_result,
        &host_task_switcher_init_result,
        &host_control_center_init_result,
    };

    for (size_t i = 0; i < sizeof(init_results) / sizeof(init_results[0]); i++)
    {
        _mock_reset();
        app_manager_config_t config = _make_config();
        *init_results[i] = ESP_ERR_NO_MEM;
        CHECK(app_manager_init(&config) == ESP_ERR_NO_MEM);
        _check_clean_state();

        *init_results[i] = ESP_OK;
        _init_then_deinit_successfully();
    }
}

static void _test_cleanup_failure_is_retryable(mock_op_t cleanup_op)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_is_initialized());
    const unsigned cleanup_calls = s_calls[cleanup_op];

    _mock_inject(cleanup_op, 1);
    const esp_err_t expected = cleanup_op == MOCK_FONT_CLEAR ?
                               ESP_ERR_INVALID_STATE : ESP_FAIL;
    CHECK(app_manager_deinit() == expected);
    if (cleanup_op == MOCK_FONT_CLEAR)
    {
        CHECK(s_live.fonts == APP_THEME_FONT_MAX);
        CHECK(s_live.mmap == 1 && s_live.adapter == 1 && s_live.theme == 0);
    }
    CHECK(!app_manager_is_initialized());

    CHECK(!_mock_resources_are_zero());
    CHECK(!s_order_error);
    CHECK(!s_contract_error);
    CHECK(!s_state_observation_error);

    _mock_clear_injection();
    CHECK(app_manager_deinit() == ESP_OK);
    CHECK(s_calls[cleanup_op] == cleanup_calls + 2U);
    _check_clean_state();

    _mock_reset();
    _init_then_deinit_successfully();
}

static void _test_all_cleanup_failures_are_retryable(void)
{
    static const mock_op_t cases[] =
    {
        MOCK_CONTROL_DEINIT,
        MOCK_GESTURE_SHUTDOWN,
        MOCK_NAVIGATION_DEINIT,
        MOCK_LIFECYCLE_SHUTDOWN,
        MOCK_LIFECYCLE_DEINIT,
        MOCK_GESTURE_DEINIT,
        MOCK_PRESENTATION_DEINIT,
        MOCK_MAILBOX_DEINIT,
        MOCK_ADAPTER_LOCK,
        MOCK_FONT_CLEAR,
        MOCK_ADAPTER_PAUSE,
        MOCK_IO_FENCE,
        MOCK_MMAP_DEL,
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        _test_cleanup_failure_is_retryable(cases[i]);
    }
}

static void _test_adapter_deinit_error_reconciles_ownership(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);

    _mock_inject(MOCK_ADAPTER_DEINIT, 1);
    CHECK(app_manager_deinit() == ESP_FAIL);
    CHECK(!app_manager_is_initialized());
    CHECK(s_live.adapter == 0);
    CHECK(s_live.display == 0);
    CHECK(s_live.mmap == 1);
    CHECK(s_calls[MOCK_ADAPTER_DEINIT] == 1);
    CHECK(!s_order_error);
    CHECK(!s_contract_error);

    _mock_clear_injection();
    CHECK(app_manager_deinit() == ESP_OK);
    CHECK(s_calls[MOCK_ADAPTER_DEINIT] == 1);
    _check_clean_state();
}

static void _test_init_rollback_cleanup_failure_is_retryable(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    _mock_inject(MOCK_FS_MOUNT, 1);
    s_mmap_del_failures_remaining = 2;

    CHECK(app_manager_init(&config) == ESP_FAIL);
    CHECK(!app_manager_is_initialized());
    CHECK(s_live.mmap == 1);
    CHECK(s_calls[MOCK_MMAP_DEL] == 2);
    CHECK(app_manager_init(&config) == ESP_ERR_INVALID_STATE);
    CHECK(!s_order_error);
    CHECK(!s_contract_error);
    CHECK(!s_state_observation_error);

    _mock_clear_injection();
    CHECK(app_manager_deinit() == ESP_OK);
    CHECK(s_calls[MOCK_MMAP_DEL] == 3);
    _check_clean_state();

    _mock_reset();
    _init_then_deinit_successfully();
}

static void _test_ui_worker_cannot_deinitialize(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_is_initialized());

    unsigned control_cleanup_calls = s_calls[MOCK_CONTROL_DEINIT];
    s_ui_worker = true;
    CHECK(app_manager_deinit() == ESP_ERR_INVALID_STATE);
    s_ui_worker = false;
    CHECK(app_manager_is_initialized());
    CHECK(s_calls[MOCK_CONTROL_DEINIT] == control_cleanup_calls);
    CHECK(!_mock_resources_are_zero());

    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_display_sleep_recovery_transaction(void)
{
    static const adapter_event_t expected[] =
    {
        EVENT_TOUCH_DISABLE,
        EVENT_TOUCH_RESET,
        EVENT_LIFECYCLE_PAUSE,
        EVENT_ADAPTER_PAUSE,
        EVENT_IO_FENCE,
        EVENT_ADAPTER_RESUME,
        EVENT_LIFECYCLE_RESUME,
        EVENT_GET_ACTIVE_SCREEN,
        EVENT_INVALIDATE,
        EVENT_REFRESH,
        EVENT_IO_FENCE,
        EVENT_TOUCH_RESET,
        EVENT_TOUCH_NOTIFY,
        EVENT_TOUCH_ENABLE,
    };

    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(s_touch_callbacks.on_interrupt != NULL);

    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(s_calls[MOCK_ADAPTER_PAUSE] == 1);
    CHECK(s_calls[MOCK_LIFECYCLE_ACCESS_WAIT] == 1);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    CHECK(s_calls[MOCK_ADAPTER_RESUME] == 1);
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_OK);
    CHECK(s_event_count == sizeof(expected) / sizeof(expected[0]));
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++)
    {
        CHECK(s_events[i] == expected[i]);
    }
    CHECK(s_fence_calls == 2);
    s_touch_callbacks.on_interrupt(NULL, s_touch_callbacks.user_ctx);
    CHECK(s_touch_notifications == 1);
    CHECK(!s_contract_error);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_aborted_sleep_restores_visible_surfaces(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);

    host_control_center_visible = true;
    host_task_switcher_visible = true;
    /* Logical visibility, not the LVGL surface flag, drives the snapshot. */
    host_charging_visible = false;
    host_charging_should_restore = true;

    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(!host_control_center_visible);
    CHECK(!host_task_switcher_visible);
    CHECK(!host_charging_visible);
    CHECK(!host_charging_should_restore);

    app_manager_display_sleep_abort();
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    CHECK(app_manager_display_refresh_without_touch() == ESP_OK);
    CHECK(host_control_center_visible);
    CHECK(host_task_switcher_visible);
    CHECK(host_charging_visible);
    CHECK(host_charging_should_restore);
    CHECK(host_surface_order_count == 3U);
    CHECK(host_surface_order[0] == 'C');
    CHECK(host_surface_order[1] == 'S');
    CHECK(host_surface_order[2] == 'G');
    CHECK(!s_touch_enabled);

    CHECK(app_manager_display_enable_touch() == ESP_OK);
    CHECK(host_control_center_visible);
    CHECK(host_task_switcher_visible);
    CHECK(host_charging_visible);
    CHECK(host_charging_should_restore);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_fence_failure_preserves_abort_restore(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    host_control_center_visible = true;

    _mock_inject(MOCK_IO_FENCE, 1);
    CHECK(app_manager_display_sleep_prepare() == ESP_FAIL);
    CHECK(!host_control_center_visible);

    _mock_clear_injection();
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    CHECK(app_manager_display_refresh_without_touch() == ESP_OK);
    CHECK(host_control_center_visible);
    CHECK(host_control_center_show_count == 1U);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_abort_snapshot_is_not_overwritten(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);

    host_control_center_visible = true;
    host_task_switcher_visible = true;
    host_charging_visible = false;
    host_charging_should_restore = true;
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    app_manager_display_sleep_abort();
    CHECK(app_manager_display_sleep_recover() == ESP_OK);

    /* The first snapshot is still pending. A second prepare while the
     * surfaces are hidden must not replace it with false flags. */
    host_surface_order_count = 0U;
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    app_manager_display_sleep_abort();
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    CHECK(app_manager_display_refresh_without_touch() == ESP_OK);
    CHECK(host_control_center_visible);
    CHECK(host_task_switcher_visible);
    CHECK(host_charging_visible);
    CHECK(host_charging_should_restore);
    CHECK(host_surface_order_count == 3U);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_initial_display_commit_fences_before_panel_enable(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);

    CHECK(app_manager_display_commit_initial() == ESP_OK);
    CHECK(s_fence_calls == 1U);
    CHECK(s_display_commit_calls == 1U);
    CHECK(!s_touch_enabled_at_display_commit);
    CHECK(!s_touch_irq_enabled_at_display_commit);
    CHECK(!s_touch_enabled);
    CHECK(s_touch_gpio_irq_enabled);
    CHECK(s_events[s_event_count - 1U] == EVENT_DISPLAY_COMMIT);
    CHECK(s_events[s_event_count - 2U] == EVENT_IO_FENCE);
    bool touch_disabled_before_fence = false;
    bool touch_disable_seen = false;
    for (size_t index = 0U; index < s_event_count; ++index)
    {
        if (s_events[index] == EVENT_TOUCH_DISABLE)
        {
            touch_disable_seen = true;
        }
        else if (s_events[index] == EVENT_IO_FENCE)
        {
            touch_disabled_before_fence = touch_disable_seen;
            break;
        }
    }
    CHECK(touch_disabled_before_fence);
    s_event_count = 0;
    CHECK(app_manager_display_enable_startup_touch() == ESP_OK);
    CHECK(s_event_count == 3U);
    CHECK(s_events[0] == EVENT_TOUCH_RESET);
    CHECK(s_events[1] == EVENT_TOUCH_NOTIFY);
    CHECK(s_events[2] == EVENT_TOUCH_ENABLE);
    CHECK(s_touch_enabled);
    CHECK(s_touch_gpio_irq_enabled);
    s_event_count = 0;
    CHECK(app_manager_display_disable_startup_touch() == ESP_OK);
    CHECK(s_event_count == 2U);
    CHECK(s_events[0] == EVENT_TOUCH_DISABLE);
    CHECK(s_events[1] == EVENT_TOUCH_RESET);
    CHECK(!s_contract_error);

    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_initial_te_draw_no_mem_blocks_commit(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);

    s_draw_bitmap_result = ESP_ERR_NO_MEM;
    _mock_inject(MOCK_IO_FENCE, 1);
    CHECK(app_manager_display_commit_initial() == ESP_ERR_NO_MEM);
    CHECK(s_panel_draw_calls == 1U);
    CHECK(s_fence_calls == 1U);
    CHECK(s_display_commit_calls == 0U);
    CHECK(!s_touch_enabled);
    CHECK(!s_touch_gpio_irq_enabled);
    CHECK(app_manager_display_enable_startup_touch() ==
          ESP_ERR_INVALID_STATE);

    _mock_clear_injection();
    s_draw_bitmap_result = ESP_OK;
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_refresh_without_touch_requires_explicit_enable(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);

    CHECK(app_manager_display_refresh_without_touch() == ESP_OK);
    CHECK(!s_touch_enabled);
    CHECK(app_manager_display_enable_touch() == ESP_OK);
    CHECK(s_touch_enabled);

    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_panel_proxy_delegate_lifetime(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    esp_lcd_panel_handle_t proxy = s_registered_panel;
    CHECK(proxy != NULL && proxy != &s_panel);

    s_adapter_deinit_keeps_initialized = true;
    _mock_inject(MOCK_ADAPTER_DEINIT, 1);
    CHECK(app_manager_deinit() == ESP_FAIL);
    CHECK(s_live.adapter == 1);
    const unsigned draw_calls = s_panel_draw_calls;
    CHECK(esp_lcd_panel_draw_bitmap(proxy, 0, 0, 16, 8, NULL) == ESP_OK);
    CHECK(s_panel_draw_calls == draw_calls + 1U);

    s_adapter_deinit_keeps_initialized = false;
    _mock_clear_injection();
    CHECK(app_manager_deinit() == ESP_OK);
    CHECK(esp_lcd_panel_draw_bitmap(proxy, 0, 0, 16, 8, NULL) ==
          ESP_ERR_INVALID_STATE);
    _check_clean_state();
}

static void _test_display_port_is_copied(void)
{
    _mock_reset();
    bsp_display_port_t local_port = s_display_port;
    app_manager_config_t config = _make_config();
    config.disp_port = &local_port;

    CHECK(app_manager_init(&config) == ESP_OK);
    memset(&local_port, 0, sizeof(local_port));
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_OK);
    CHECK(!s_contract_error);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_display_refresh_fence_failure(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    _mock_inject(MOCK_IO_FENCE, 1);
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_FAIL);
    CHECK(s_fence_calls == 2);
    CHECK(s_event_count == 11);
    CHECK(s_events[10] == EVENT_IO_FENCE);
    _mock_clear_injection();
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_display_refresh_draw_failure(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    s_draw_bitmap_result = ESP_FAIL;
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_FAIL);
    CHECK(s_fence_calls == 2);
    CHECK(s_event_count == 11);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_display_refresh_requires_active_screen(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);

    s_event_count = 0;
    const unsigned fence_calls = s_fence_calls;
    const unsigned panel_draw_calls = s_panel_draw_calls;
    _mock_inject(MOCK_GET_ACTIVE_SCREEN, 1);
    CHECK(app_manager_display_refresh_and_enable_touch() ==
          ESP_ERR_INVALID_STATE);
    CHECK(s_event_count == 2);
    CHECK(s_events[0] == EVENT_LIFECYCLE_RESUME);
    CHECK(s_events[1] == EVENT_GET_ACTIVE_SCREEN);
    CHECK(s_fence_calls == fence_calls);
    CHECK(s_panel_draw_calls == panel_draw_calls);

    _mock_clear_injection();
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_OK);
    CHECK(s_events[s_event_count - 1U] == EVENT_TOUCH_ENABLE);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_display_sleep_failures_are_retryable(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);

    _mock_inject(MOCK_UI_CALL, 1);
    CHECK(app_manager_display_sleep_prepare() == ESP_FAIL);
    CHECK(s_calls[MOCK_ADAPTER_PAUSE] == 0);
    CHECK(s_event_count == 0);

    _mock_clear_injection();
    _mock_inject(MOCK_LIFECYCLE_PAUSE, 1);
    CHECK(app_manager_display_sleep_prepare() == ESP_FAIL);
    CHECK(s_calls[MOCK_ADAPTER_PAUSE] == 0);
    CHECK(s_event_count == 3);
    CHECK(s_events[0] == EVENT_TOUCH_DISABLE);
    CHECK(s_events[1] == EVENT_TOUCH_RESET);
    CHECK(s_events[2] == EVENT_LIFECYCLE_PAUSE);
    CHECK(!s_lifecycle_paused);

    _mock_clear_injection();
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_OK);
    CHECK(s_event_count == 10);
    CHECK(s_events[9] == EVENT_TOUCH_ENABLE);

    s_event_count = 0;
    _mock_inject(MOCK_ADAPTER_PAUSE, 1);
    CHECK(app_manager_display_sleep_prepare() == ESP_FAIL);
    CHECK(s_event_count == 12);
    CHECK(s_events[0] == EVENT_TOUCH_DISABLE);
    CHECK(s_events[1] == EVENT_TOUCH_RESET);
    CHECK(s_events[2] == EVENT_LIFECYCLE_PAUSE);
    CHECK(s_events[3] == EVENT_ADAPTER_PAUSE);
    CHECK(s_events[4] == EVENT_LIFECYCLE_RESUME);
    CHECK(s_events[5] == EVENT_GET_ACTIVE_SCREEN);
    CHECK(s_events[6] == EVENT_INVALIDATE);
    CHECK(s_events[7] == EVENT_REFRESH);
    CHECK(s_events[8] == EVENT_IO_FENCE);
    CHECK(s_events[9] == EVENT_TOUCH_RESET);
    CHECK(s_events[10] == EVENT_TOUCH_NOTIFY);
    CHECK(s_events[11] == EVENT_TOUCH_ENABLE);
    CHECK(!s_lifecycle_paused);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    CHECK(s_calls[MOCK_ADAPTER_RESUME] == 0);

    s_event_count = 0;
    _mock_clear_injection();
    _mock_inject(MOCK_IO_FENCE, 1);
    CHECK(app_manager_display_sleep_prepare() == ESP_FAIL);
    CHECK(s_events[2] == EVENT_LIFECYCLE_PAUSE);
    CHECK(s_events[3] == EVENT_ADAPTER_PAUSE);
    CHECK(s_events[4] == EVENT_IO_FENCE);
    CHECK(s_event_count == 5);
    CHECK(app_manager_display_is_sleeping());
    CHECK(s_lifecycle_paused);

    _mock_clear_injection();
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(s_events[5] == EVENT_IO_FENCE);
    _mock_inject(MOCK_ADAPTER_RESUME, 1);
    CHECK(app_manager_display_sleep_recover() == ESP_FAIL);
    CHECK(app_manager_display_is_sleeping());
    CHECK(app_manager_display_refresh_and_enable_touch() ==
          ESP_ERR_INVALID_STATE);
    _mock_clear_injection();
    CHECK(app_manager_display_sleep_recover() == ESP_OK);

    _mock_inject(MOCK_LIFECYCLE_RESUME, 1);
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_FAIL);
    CHECK(!s_lifecycle_paused);
    CHECK(s_events[s_event_count - 1U] == EVENT_LIFECYCLE_RESUME);

    _mock_clear_injection();
    _mock_inject(MOCK_UI_CALL, 1);
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_FAIL);
    _mock_clear_injection();
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_OK);
    CHECK(!s_contract_error);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_resumed_pause_failure_keeps_touch_disabled(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_sleep_recover() == ESP_OK);
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_OK);

    const unsigned pause_calls = s_calls[MOCK_ADAPTER_PAUSE];
    s_event_count = 0;
    _mock_inject(MOCK_LIFECYCLE_PAUSE, 1);
    CHECK(app_manager_display_sleep_prepare() == ESP_FAIL);
    CHECK(s_calls[MOCK_ADAPTER_PAUSE] == pause_calls);
    CHECK(s_event_count == 3);
    CHECK(s_events[0] == EVENT_TOUCH_DISABLE);
    CHECK(s_events[1] == EVENT_TOUCH_RESET);
    CHECK(s_events[2] == EVENT_LIFECYCLE_PAUSE);

    _mock_clear_injection();
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_OK);
    CHECK(s_events[s_event_count - 1U] == EVENT_TOUCH_ENABLE);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_pause_and_restore_double_failure(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);

    _mock_inject(MOCK_ADAPTER_PAUSE, 1);
    s_draw_bitmap_result = ESP_FAIL;
    CHECK(app_manager_display_sleep_prepare() == ESP_FAIL);
    CHECK(!app_manager_display_is_sleeping());
    CHECK(!s_lifecycle_paused);
    CHECK(s_event_count == 9);
    CHECK(s_events[8] == EVENT_IO_FENCE);

    _mock_clear_injection();
    s_draw_bitmap_result = ESP_OK;
    CHECK(app_manager_display_refresh_and_enable_touch() == ESP_OK);
    CHECK(s_events[s_event_count - 1U] == EVENT_TOUCH_ENABLE);
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_deinit_while_display_is_paused(void)
{
    static const adapter_event_t expected[] =
    {
        EVENT_CONTROL_DEINIT,
        EVENT_ADAPTER_RESUME,
        EVENT_LIFECYCLE_SHUTDOWN,
        EVENT_LIFECYCLE_DEINIT,
        EVENT_MAILBOX_DEINIT,
        EVENT_ADAPTER_PAUSE,
        EVENT_IO_FENCE,
        EVENT_THEME_DEINIT,
        EVENT_ADAPTER_DEINIT,
    };

    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_is_sleeping());

    const unsigned pause_calls = s_calls[MOCK_ADAPTER_PAUSE];
    const unsigned resume_calls = s_calls[MOCK_ADAPTER_RESUME];
    const unsigned panel_draw_calls = s_panel_draw_calls;
    const unsigned fence_calls = s_fence_calls;
    s_event_count = 0;
    CHECK(app_manager_deinit() == ESP_OK);
    CHECK(s_calls[MOCK_ADAPTER_PAUSE] == pause_calls + 1U);
    CHECK(s_calls[MOCK_ADAPTER_RESUME] == resume_calls + 1U);
    CHECK(s_panel_draw_calls == panel_draw_calls);
    CHECK(s_fence_calls == fence_calls + 1U);
    CHECK(s_event_count == sizeof(expected) / sizeof(expected[0]));
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++)
    {
        CHECK(s_events[i] == expected[i]);
    }
    _check_clean_state();
}

static void _test_paused_deinit_control_failure_is_retryable(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);
    CHECK(app_manager_display_sleep_prepare() == ESP_OK);
    CHECK(app_manager_display_is_sleeping());

    _mock_inject(MOCK_CONTROL_DEINIT, 1);
    CHECK(app_manager_deinit() == ESP_FAIL);
    CHECK(app_manager_display_is_sleeping());
    CHECK(s_live.mailbox == 1);
    CHECK(s_calls[MOCK_LIFECYCLE_SHUTDOWN] == 0);
    CHECK(!s_order_error);
    CHECK(!s_contract_error);

    _mock_clear_injection();
    CHECK(app_manager_deinit() == ESP_OK);
    _check_clean_state();
}

static void _test_paused_deinit_retries_incomplete_fence(void)
{
    _mock_reset();
    app_manager_config_t config = _make_config();
    CHECK(app_manager_init(&config) == ESP_OK);

    _mock_inject(MOCK_IO_FENCE, 1);
    CHECK(app_manager_display_sleep_prepare() == ESP_FAIL);
    CHECK(app_manager_display_is_sleeping());
    CHECK(s_lifecycle_paused);
    const unsigned fence_calls = s_fence_calls;

    _mock_clear_injection();
    CHECK(app_manager_deinit() == ESP_OK);
    CHECK(s_fence_calls == fence_calls + 2U);
    _check_clean_state();
}

int main(void)
{
    _test_invalid_config_and_ready_state();
    _test_resource_drive_letter_is_forwarded();
    _test_semantic_image_resources();
    _test_disabled_te_uses_default_mode();
    _test_te_profile_uses_proxy_and_disables_startup_touch();
    _test_board_managed_te_waits_before_draw();
    _test_te_register_failure_clears_proxy_after_deinit();
    _test_x_alignment_zero_skips_area_rounder();
    _test_x_alignment_registers_area_rounder();
    _test_mosaico_partial_areas();
    _test_y_alignment_cases();
    _test_area_rounder_failure_unwinds();
#if CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS
    _test_diagnostics_bitmap_display_contract();
#endif
    _test_polling_touch_skips_gpio_disable();
    _test_each_init_failure_rolls_back();
    _test_service_init_failures_roll_back();
    _test_all_cleanup_failures_are_retryable();
    _test_adapter_deinit_error_reconciles_ownership();
    _test_init_rollback_cleanup_failure_is_retryable();
    _test_ui_worker_cannot_deinitialize();
    _test_display_port_is_copied();
    _test_initial_display_commit_fences_before_panel_enable();
    _test_initial_te_draw_no_mem_blocks_commit();
    _test_refresh_without_touch_requires_explicit_enable();
    _test_panel_proxy_delegate_lifetime();
    _test_display_sleep_recovery_transaction();
    _test_aborted_sleep_restores_visible_surfaces();
    _test_fence_failure_preserves_abort_restore();
    _test_abort_snapshot_is_not_overwritten();
    _test_display_refresh_fence_failure();
    _test_display_refresh_draw_failure();
    _test_display_refresh_requires_active_screen();
    _test_display_sleep_failures_are_retryable();
    _test_resumed_pause_failure_keeps_touch_disabled();
    _test_pause_and_restore_double_failure();
    _test_deinit_while_display_is_paused();
    _test_paused_deinit_control_failure_is_retryable();
    _test_paused_deinit_retries_incomplete_fence();

    if (s_failures != 0)
    {
        fprintf(stderr, "adapter tests failed: %u/%u checks\n",
                s_failures, s_checks);
        return 1;
    }
    printf("adapter tests passed: %u checks\n", s_checks);
    return 0;
}
