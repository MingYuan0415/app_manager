#define DBG_TAG "app_charging"
#include "mt_log.h"

#include "app_manager_power_menu.h"
#include "app_manager_back_gesture.h"
#include "app_manager_control_center.h"
#include "app_manager_lifecycle.h"
#include "app_manager_task_switcher.h"
#include "app_manager.h"
#include "app_manager_charging.h"
#include "app_manager_display_geometry.h"
#include "app_manager_mailbox.h"
#include "app_theme_colors.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* A single short opacity transition is enough to make the surface appear; the
 * resolved panel profile is micro motion with a 150 ms budget. */
#define CHARGING_FADE_MS       120U
#define CHARGING_ICON_SIZE     96
#define CHARGING_CONTENT_GAP   12

typedef struct app_manager_charging_state
{
    atomic_bool initialized;
    atomic_bool visible;
    atomic_bool last_charging;
    atomic_bool session_shown;
    atomic_bool refresh_pending;
    atomic_bool resume_pending;
    atomic_bool show_inflight;
    atomic_bool dismiss_inflight;
    atomic_bool dismiss_post_failed;
    atomic_uint generation;
    atomic_uint dismiss_generation;
    atomic_int percent;
    /* Index 0 is HOME, index 1 is POWER. */
    atomic_bool key_owned[2];
    atomic_bool key_long[2];

    /* LVGL worker only. */
    lv_obj_t *overlay;
    lv_obj_t *container;
    lv_obj_t *percent_label;
    lv_obj_t *estimate;
    app_manager_battery_ops_t ops;
    lv_timer_t *notice_timer;
    lv_obj_t *notice;
    app_manager_battery_alert_t notice_kind;
    uint16_t full_minutes;
    bool approximate;
    uint32_t notice_at;
} app_manager_charging_state_t;

static app_manager_charging_state_t s_charging;

static void _charging_touch_event(lv_event_t *event);

/* Clears the falling-edge dismiss bookkeeping. A dismiss command already
 * queued for an older generation becomes stale through the generation bump
 * that accompanies each clear. */
static void _charging_clear_dismiss_latch(void)
{
    atomic_store_explicit(&s_charging.dismiss_inflight, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.dismiss_generation, 0U,
                          memory_order_release);
    atomic_store_explicit(&s_charging.dismiss_post_failed, false,
                          memory_order_release);
}

static void _charging_set_label_text(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (current == NULL || strcmp(current, text) != 0)
    {
        lv_label_set_text(label, text);
    }
}

static void _charging_close_notice(void)
{
    if (s_charging.notice)
    {
        lv_obj_delete(s_charging.notice);
        s_charging.notice = NULL;
    }
}

static void _charging_open_battery(lv_event_t *event)
{
    (void)event;
    const app_manager_nav_request_t request =
    {
        .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
        .app_id = APP_MANAGER_ID_SETTINGS,
        .page_id = APP_MANAGER_ID_SETTINGS_BATTERY,
        .transition = {.effect = APP_MANAGER_TRANSITION_DEFAULT},
    };
    if (app_manager_navigate_async(&request, NULL, NULL) == ESP_OK)
    {
        _charging_close_notice();
    }
}

static void _charging_update_percent(void);

/* A reminder is a short, non-modal target on an already active screen.
 * The policy retains an unshown alert until the underlying condition clears. */
static void _charging_notice_tick(lv_timer_t *timer)
{
    (void)timer;
    if (app_manager_pm_get_state() != APP_MANAGER_PM_ACTIVE)
    {
        _charging_close_notice();
        return;
    }
    const app_manager_battery_view_t view = s_charging.ops.peek();
    if (s_charging.overlay)
    {
        if (view.full_minutes != s_charging.full_minutes || view.approximate != s_charging.approximate)
        {
            s_charging.full_minutes = view.full_minutes;
            s_charging.approximate = view.approximate;
            _charging_update_percent();
        }
        return;
    }
    if (!s_charging.notice && view.alert == APP_MANAGER_BATTERY_NONE)
    {
        return;
    }
    if (app_manager_power_menu_is_visible() || app_manager_control_center_is_visible() ||
            app_manager_task_switcher_is_visible() || app_manager_lifecycle_exclusive() ||
            app_manager_back_gesture_modal_sheet_active())
    {
        _charging_close_notice();
        return;
    }
    if (s_charging.notice)
    {
        if (view.condition == s_charging.notice_kind && lv_tick_elaps(s_charging.notice_at) < 4000U)
        {
            return;
        }
        _charging_close_notice();
    }
    const int8_t percent = view.percent;
    const app_manager_battery_alert_t alert = view.alert;
    if (alert == APP_MANAGER_BATTERY_NONE || percent < 0)
    {
        return;
    }
    lv_display_t *display = lv_display_get_default();
    lv_obj_t *layer = display ? lv_display_get_layer_sys(display) : NULL;
    lv_obj_t *notice = layer ? lv_obj_create(layer) : NULL;
    if (!notice)
    {
        return;
    }
    lv_obj_remove_style_all(notice);
    app_manager_display_safe_inset_t safe;
    app_manager_display_get_safe_inset(&safe);
    const int32_t side = safe.left > 16 ? safe.left : 16;
    const int32_t top = safe.top > 2 ? safe.top : 2;
    lv_obj_set_size(notice, lv_display_get_horizontal_resolution(display) - 2 * side, 76);
    lv_obj_align(notice, LV_ALIGN_TOP_MID, 0, top);
    lv_obj_set_scrollable(notice, false);
    lv_obj_set_clickable(notice, true);
    lv_obj_set_style_radius(notice, 24, 0);
    lv_obj_set_style_bg_color(notice, lv_color_hex(APP_THEME_COLOR_SHEET), 0);
    lv_obj_set_style_bg_color(notice, lv_color_hex(APP_THEME_COLOR_PLUME_HI), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(notice, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(notice, _charging_open_battery, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(notice);
    if (!label)
    {
        lv_obj_delete(notice);
        return;
    }
    const bool full = alert == APP_MANAGER_BATTERY_FULL;
    const bool critical = alert == APP_MANAGER_BATTERY_CRITICAL;
    const uint32_t color = full ? APP_THEME_COLOR_MINT :
                           critical ? APP_THEME_COLOR_CORAL : APP_THEME_COLOR_AMBER;
    lv_obj_set_clickable(label, false);
    lv_obj_set_style_text_font(label, app_manager_get_font(APP_THEME_FONT_BODY), 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text_fmt(label, "%s  %d%%   查看", full ? "已充满" : critical ? "请充电" : "电量低", percent);
    lv_obj_center(label);
    s_charging.notice = notice;
    s_charging.notice_kind = alert;
    s_charging.notice_at = lv_tick_get();
    s_charging.ops.shown(alert);
}

static void _charging_update_percent(void)
{
    if (s_charging.percent_label == NULL)
    {
        return;
    }

    const unsigned minutes = s_charging.full_minutes;
    char caption[64] = "";
    if (s_charging.approximate)
    {
        snprintf(caption, sizeof(caption), "电量仅供参考");
    }
    else if (minutes)
    {
        if (minutes >= 1440)
        {
            snprintf(caption, sizeof(caption), "约 %u 天 %u 小时充满", minutes / 1440, minutes / 60 % 24);
        }
        else if (minutes >= 60)
        {
            snprintf(caption, sizeof(caption), "约 %u 小时 %u 分钟充满", minutes / 60, minutes % 60);
        }
        else
        {
            snprintf(caption, sizeof(caption), "约 %u 分钟充满", minutes);
        }
    }
    lv_obj_set_hidden(s_charging.estimate, !caption[0]);
    _charging_set_label_text(s_charging.estimate, caption);
    const int percent = atomic_load_explicit(&s_charging.percent,
        memory_order_acquire);
    if (percent < 0 || percent > 100)
    {
        _charging_set_label_text(s_charging.percent_label, "--");
        return;
    }

    char text[16];
    (void)snprintf(text, sizeof(text), "%d%%", percent);
    _charging_set_label_text(s_charging.percent_label, text);
}

static void _charging_fade_exec(void *object, int32_t progress)
{
    lv_obj_set_style_opa((lv_obj_t *)object,
                         (lv_opa_t)((progress * LV_OPA_COVER) / 100), 0);
}

static void _charging_start_fade_in(void)
{
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, s_charging.container);
    lv_anim_set_values(&animation, 0, 100);
    lv_anim_set_duration(&animation, CHARGING_FADE_MS);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&animation, _charging_fade_exec);
    if (lv_anim_start(&animation) == NULL)
    {
        _charging_fade_exec(s_charging.container, 100);
    }
}

static lv_obj_t *_charging_create_icon(lv_obj_t *parent)
{
    const lv_image_dsc_t *image = NULL;
    if (app_manager_get_image(APP_MANAGER_CHARGING_IMAGE_ID, &image) ==
            ESP_OK && image != NULL)
    {
        lv_obj_t *icon = lv_image_create(parent);
        if (icon == NULL)
        {
            return NULL;
        }
        lv_obj_set_size(icon, CHARGING_ICON_SIZE, CHARGING_ICON_SIZE);
        lv_image_set_src(icon, image);
        lv_obj_set_style_image_recolor(icon,
                                       lv_color_hex(APP_THEME_COLOR_AZURE), 0);
        lv_obj_set_style_image_recolor_opa(icon, LV_OPA_COVER, 0);
        lv_obj_set_clickable(icon, false);
        lv_obj_set_scrollable(icon, false);
        return icon;
    }

    /* The host test image table is empty and a product may omit the resource;
     * keep a visible fallback instead of leaving an empty icon slot. */
    lv_obj_t *symbol = lv_label_create(parent);
    if (symbol == NULL)
    {
        return NULL;
    }
    lv_obj_set_size(symbol, CHARGING_ICON_SIZE, CHARGING_ICON_SIZE);
    lv_obj_set_style_pad_all(symbol, 0, 0);
    const int32_t line_height = lv_font_get_line_height(LV_FONT_DEFAULT);
    lv_obj_set_style_pad_top(symbol,
                             line_height < CHARGING_ICON_SIZE ?
                             (CHARGING_ICON_SIZE - line_height) / 2 : 0, 0);
    lv_obj_set_style_text_align(symbol, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(symbol, LV_FONT_DEFAULT, 0);
    lv_obj_set_style_text_color(symbol,
                                lv_color_hex(APP_THEME_COLOR_AZURE), 0);
    lv_obj_set_clickable(symbol, false);
    lv_obj_set_scrollable(symbol, false);
    lv_label_set_text(symbol, LV_SYMBOL_CHARGE);
    return symbol;
}

static lv_obj_t *_charging_create_overlay(void)
{
    lv_display_t *display = lv_display_get_default();
    if (display == NULL)
    {
        return NULL;
    }
    lv_obj_t *system_layer = lv_display_get_layer_sys(display);
    if (system_layer == NULL)
    {
        return NULL;
    }

    lv_obj_t *overlay = lv_obj_create(system_layer);
    if (overlay == NULL)
    {
        return NULL;
    }
    lv_obj_remove_style_all(overlay);
    lv_obj_set_size(overlay, lv_display_get_horizontal_resolution(display),
                    lv_display_get_vertical_resolution(display));
    lv_obj_center(overlay);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(APP_THEME_COLOR_VOID), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(overlay, 0, 0);
    lv_obj_set_style_pad_all(overlay, 0, 0);
    lv_obj_set_clickable(overlay, true);
    lv_obj_set_press_lock(overlay, true);
    lv_obj_set_scrollable(overlay, false);
    lv_obj_set_scroll_dir(overlay, LV_DIR_NONE);
    lv_obj_set_event_bubble(overlay, false);
    lv_obj_set_gesture_bubble(overlay, false);
    /* The back-gesture read gate searches this user flag on the Sys Layer. */
    lv_obj_set_user_flag(overlay, 1U, true);
    lv_obj_add_event_cb(overlay, _charging_touch_event, LV_EVENT_PRESSED, NULL);
    lv_obj_move_to_index(overlay, -1);

    lv_obj_t *container = lv_obj_create(overlay);
    if (container == NULL)
    {
        lv_obj_delete(overlay);
        return NULL;
    }
    lv_obj_remove_style_all(container);
    lv_obj_set_size(container, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_center(container);
    lv_obj_set_flex_flow(container, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(container, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(container, CHARGING_CONTENT_GAP, 0);
    lv_obj_set_clickable(container, false);
    lv_obj_set_scrollable(container, false);
    lv_obj_set_event_bubble(container, false);
    lv_obj_set_gesture_bubble(container, false);

    lv_obj_t *icon = _charging_create_icon(container);
    if (icon == NULL)
    {
        lv_obj_delete(overlay);
        return NULL;
    }

    lv_obj_t *percent = lv_label_create(container);
    if (percent == NULL)
    {
        lv_obj_delete(overlay);
        return NULL;
    }
    lv_obj_set_size(percent, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_label_set_long_mode(percent, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(percent, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(percent, lv_color_hex(APP_THEME_COLOR_INK), 0);
    lv_obj_set_style_text_font(percent,
                               app_manager_get_font(APP_THEME_FONT_HUGE), 0);
    lv_obj_set_clickable(percent, false);
    _charging_set_label_text(percent, "--");

    lv_obj_t *caption = lv_label_create(container);
    if (caption == NULL)
    {
        lv_obj_delete(overlay);
        return NULL;
    }
    lv_obj_set_size(caption, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_label_set_long_mode(caption, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(caption,
                                lv_color_hex(APP_THEME_COLOR_INK_SOFT), 0);
    lv_obj_set_style_text_font(caption,
                               app_manager_get_font(APP_THEME_FONT_SMALL), 0);
    lv_obj_set_clickable(caption, false);
    _charging_set_label_text(caption, "充电中");

    lv_obj_t *estimate = lv_label_create(container);
    if (!estimate)
    {
        lv_obj_delete(overlay);
        return NULL;
    }
    lv_obj_set_style_text_color(estimate, lv_color_hex(APP_THEME_COLOR_INK_SOFT), 0);
    lv_obj_set_style_text_font(estimate, app_manager_get_font(APP_THEME_FONT_SMALL), 0);
    lv_obj_set_clickable(estimate, false);
    lv_obj_set_hidden(estimate, true);

    s_charging.overlay = overlay;
    s_charging.container = container;
    s_charging.percent_label = percent;
    s_charging.estimate = estimate;
    if (s_charging.ops.peek)
    {
        const app_manager_battery_view_t view = s_charging.ops.peek();
        s_charging.full_minutes = view.full_minutes;
        s_charging.approximate = view.approximate;
    }
    return overlay;
}

static void _charging_hide(void)
{
    if (s_charging.overlay != NULL)
    {
        lv_anim_delete(s_charging.container, NULL);
        lv_anim_delete(s_charging.overlay, NULL);
        lv_obj_delete(s_charging.overlay);
        s_charging.overlay = NULL;
        s_charging.container = NULL;
        s_charging.percent_label = NULL;
        s_charging.estimate = NULL;
    }
    atomic_store_explicit(&s_charging.visible, false, memory_order_release);
    atomic_store_explicit(&s_charging.refresh_pending, false,
                          memory_order_release);
}

static void _charging_touch_event(lv_event_t *event)
{
    if (event != NULL && lv_event_get_code(event) == LV_EVENT_PRESSED)
    {
        _charging_hide();
    }
}

static void _charging_show(void *user_data)
{
    const uint32_t generation = (uint32_t)(uintptr_t)user_data;
    /* A newer show may already be queued for a later generation. Only clear
     * the preference that belongs to this callback. */
    if (generation == atomic_load_explicit(&s_charging.generation,
                                           memory_order_acquire))
    {
        atomic_store_explicit(&s_charging.show_inflight, false,
                              memory_order_release);
    }
    if (!atomic_load_explicit(&s_charging.initialized, memory_order_acquire) ||
            generation != atomic_load_explicit(&s_charging.generation,
                    memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.last_charging,
                                  memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.session_shown,
                                  memory_order_acquire) ||
            atomic_load_explicit(&s_charging.resume_pending,
                                 memory_order_acquire))
    {
        return;
    }
    if (app_manager_power_menu_is_visible())
    {
        return;
    }
    if (s_charging.overlay != NULL)
    {
        /* A rapid unplug/replug can leave the old dismiss queued while the
         * new rising edge arrives first. Reuse the live surface and refresh
         * it instead of discarding the new state. */
        _charging_update_percent();
        lv_obj_move_to_index(s_charging.overlay, -1);
        return;
    }
    _charging_close_notice();
    if (_charging_create_overlay() == NULL)
    {
        LOG_W("charging overlay allocation failed");
        atomic_store_explicit(&s_charging.session_shown, false,
                              memory_order_release);
        atomic_store_explicit(&s_charging.last_charging, false,
                              memory_order_release);
        return;
    }
    /* Charging may have ended while the tree was being built. */
    if (generation != atomic_load_explicit(&s_charging.generation,
                                           memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.initialized,
                                  memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.last_charging,
                                  memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.session_shown,
                                  memory_order_acquire))
    {
        _charging_hide();
        return;
    }
    _charging_update_percent();
    atomic_store_explicit(&s_charging.visible, true, memory_order_release);
    lv_obj_set_style_opa(s_charging.container, LV_OPA_TRANSP, 0);
    _charging_start_fade_in();
    /* A falling edge can land after the pre-publish check and before the
     * visible store. Validate again after publishing so a stale show cannot
     * outlive its charging session. */
    if (generation != atomic_load_explicit(&s_charging.generation,
                                           memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.initialized,
                                  memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.last_charging,
                                  memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.session_shown,
                                  memory_order_acquire))
    {
        _charging_hide();
    }
}

static void _charging_dismiss_generation(void *user_data)
{
    const uint32_t generation = (uint32_t)(uintptr_t)user_data;
    if (generation != atomic_load_explicit(&s_charging.generation,
                                           memory_order_acquire))
    {
        /* This dismiss is obsolete. If it is still the registered one, clear
         * the latch so a later not-charging snapshot can retry with the
         * current generation. */
        if (atomic_load_explicit(&s_charging.dismiss_generation,
                                 memory_order_acquire) == generation)
        {
            _charging_clear_dismiss_latch();
        }
        return;
    }
    _charging_hide();
    _charging_clear_dismiss_latch();
}

static void _charging_refresh(void *user_data)
{
    (void)user_data;
    atomic_store_explicit(&s_charging.refresh_pending, false,
                          memory_order_release);
    if (s_charging.overlay != NULL)
    {
        _charging_update_percent();
    }
}

static esp_err_t _charging_post_show(uint32_t generation)
{
    if (app_manager_mailbox_is_worker())
    {
        _charging_show((void *)(uintptr_t)generation);
        return ESP_OK;
    }
    atomic_store_explicit(&s_charging.show_inflight, true,
                          memory_order_release);
    const esp_err_t result = app_manager_ui_post(_charging_show,
        (void *)(uintptr_t)generation);
    if (result != ESP_OK)
    {
        atomic_store_explicit(&s_charging.show_inflight, false,
                              memory_order_release);
    }
    return result;
}

static esp_err_t _charging_post_dismiss(uint32_t generation)
{
    if (app_manager_mailbox_is_worker())
    {
        _charging_dismiss_generation((void *)(uintptr_t)generation);
        return ESP_OK;
    }
    return app_manager_ui_post(_charging_dismiss_generation,
                               (void *)(uintptr_t)generation);
}

static int _charging_key_index(app_manager_key_t key)
{
    switch (key)
    {
    case APP_MANAGER_KEY_HOME:
        return 0;
    case APP_MANAGER_KEY_POWER:
        return 1;
    default:
        return -1;
    }
}

esp_err_t app_manager_charging_init(const app_manager_battery_ops_t *ops)
{
    if (!app_manager_mailbox_is_worker())
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (atomic_load_explicit(&s_charging.initialized, memory_order_acquire))
    {
        return ESP_ERR_INVALID_STATE;
    }

    s_charging.ops = ops ? *ops : (app_manager_battery_ops_t)
    {
        0
    };
    if (s_charging.ops.peek && s_charging.ops.shown)
    {
        s_charging.notice_timer = lv_timer_create(_charging_notice_tick, 500, NULL);
    }
    s_charging.full_minutes = 0;
    s_charging.approximate = false;
    s_charging.overlay = NULL;
    s_charging.container = NULL;
    s_charging.percent_label = NULL;

    atomic_store_explicit(&s_charging.visible, false, memory_order_release);
    atomic_store_explicit(&s_charging.last_charging, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.session_shown, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.refresh_pending, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.resume_pending, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.show_inflight, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.dismiss_inflight, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.dismiss_post_failed, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.generation, 0U, memory_order_release);
    atomic_store_explicit(&s_charging.dismiss_generation, 0U,
                          memory_order_release);
    atomic_store_explicit(&s_charging.percent, -1, memory_order_release);
    for (size_t index = 0U;
            index < sizeof(s_charging.key_owned) /
            sizeof(s_charging.key_owned[0]); ++index)
    {
        atomic_store_explicit(&s_charging.key_owned[index], false,
                              memory_order_release);
        atomic_store_explicit(&s_charging.key_long[index], false,
                              memory_order_release);
    }
    atomic_store_explicit(&s_charging.initialized, true, memory_order_release);
    return ESP_OK;
}

esp_err_t app_manager_charging_deinit(void)
{
    if (!app_manager_mailbox_is_worker())
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (!atomic_load_explicit(&s_charging.initialized, memory_order_acquire))
    {
        return ESP_OK;
    }

    if (s_charging.notice_timer)
    {
        lv_timer_delete(s_charging.notice_timer);
        s_charging.notice_timer = NULL;
    }
    _charging_close_notice();
    atomic_store_explicit(&s_charging.initialized, false, memory_order_release);
    (void)atomic_fetch_add_explicit(&s_charging.generation, 1U,
                                    memory_order_acq_rel);
    atomic_store_explicit(&s_charging.show_inflight, false,
                          memory_order_release);
    _charging_clear_dismiss_latch();
    _charging_hide();
    for (size_t index = 0U;
            index < sizeof(s_charging.key_owned) /
            sizeof(s_charging.key_owned[0]); ++index)
    {
        atomic_store_explicit(&s_charging.key_owned[index], false,
                              memory_order_release);
        atomic_store_explicit(&s_charging.key_long[index], false,
                              memory_order_release);
    }
    atomic_store_explicit(&s_charging.last_charging, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.session_shown, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.resume_pending, false,
                          memory_order_release);
    atomic_store_explicit(&s_charging.percent, -1, memory_order_release);
    return ESP_OK;
}

void app_manager_charging_screen_suspend(void)
{
    if (!app_manager_mailbox_is_worker() ||
            !atomic_load_explicit(&s_charging.initialized, memory_order_acquire))
    {
        return;
    }
    _charging_close_notice();
    /* Cancel a queued show as well: the session latch stays set, so a normal
     * wake does not replay the overlay. An aborted sleep explicitly restores
     * it through app_manager_charging_screen_resume(). */
    atomic_store_explicit(&s_charging.resume_pending, false,
                          memory_order_release);
    (void)atomic_fetch_add_explicit(&s_charging.generation, 1U,
                                    memory_order_acq_rel);
    atomic_store_explicit(&s_charging.show_inflight, false,
                          memory_order_release);
    _charging_clear_dismiss_latch();
    _charging_hide();
}

void app_manager_charging_screen_resume(void)
{
    if (!app_manager_mailbox_is_worker() ||
            !atomic_load_explicit(&s_charging.initialized, memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.last_charging,
                                  memory_order_acquire) ||
            !atomic_load_explicit(&s_charging.session_shown,
                                  memory_order_acquire))
    {
        return;
    }
    const uint32_t generation = atomic_load_explicit(
                                    &s_charging.generation,
                                    memory_order_acquire);
    _charging_show((void *)(uintptr_t)generation);
}

bool app_manager_charging_is_visible(void)
{
    return atomic_load_explicit(&s_charging.initialized, memory_order_acquire) &&
           atomic_load_explicit(&s_charging.visible, memory_order_acquire);
}

bool app_manager_charging_should_restore(void)
{
    return atomic_load_explicit(&s_charging.initialized, memory_order_acquire) &&
           atomic_load_explicit(&s_charging.last_charging,
                                memory_order_acquire) &&
           atomic_load_explicit(&s_charging.session_shown,
                                memory_order_acquire) &&
           !atomic_load_explicit(&s_charging.dismiss_inflight,
                                 memory_order_acquire) &&
           (atomic_load_explicit(&s_charging.visible, memory_order_acquire) ||
            atomic_load_explicit(&s_charging.show_inflight,
                                 memory_order_acquire));
}

bool app_manager_charging_handle_key(app_manager_key_t key,
                                     app_manager_key_event_t event)
{
    const int index = _charging_key_index(key);
    if (index < 0 || !atomic_load_explicit(&s_charging.initialized,
                                           memory_order_acquire))
    {
        return false;
    }

    /* An interrupted press ends with UP and no CLICK. Each new DOWN
     * must evaluate the current surface, even if that CLICK was pending. */
    if (event == APP_MANAGER_KEY_EVENT_DOWN)
    {
        atomic_store_explicit(&s_charging.key_owned[index], false, memory_order_release);
        atomic_store_explicit(&s_charging.key_long[index], false, memory_order_release);
    }
    bool owned = atomic_load_explicit(&s_charging.key_owned[index],
                                      memory_order_acquire);
    if (!owned)
    {
        const bool visible = atomic_load_explicit(&s_charging.visible,
            memory_order_acquire);
        if (!visible ||
                (event != APP_MANAGER_KEY_EVENT_DOWN &&
                 event != APP_MANAGER_KEY_EVENT_CLICK &&
                 event != APP_MANAGER_KEY_EVENT_LONG_PRESS))
        {
            return false;
        }

        atomic_store_explicit(&s_charging.key_owned[index], true,
                              memory_order_release);
        atomic_store_explicit(&s_charging.key_long[index],
                              event == APP_MANAGER_KEY_EVENT_LONG_PRESS,
                              memory_order_release);
        const uint32_t generation = atomic_load_explicit(
                                        &s_charging.generation,
                                        memory_order_acquire);
        if (_charging_post_dismiss(generation) != ESP_OK)
        {
            LOG_W("charging key dismiss post failed");
        }
        return true;
    }

    if (event == APP_MANAGER_KEY_EVENT_LONG_PRESS)
    {
        atomic_store_explicit(&s_charging.key_long[index], true,
                              memory_order_release);
        return true;
    }
    if (event == APP_MANAGER_KEY_EVENT_UP)
    {
        /* A long press has no CLICK; release ends its ownership. A short press
         * keeps the latch through the following CLICK event. */
        if (atomic_load_explicit(&s_charging.key_long[index],
                                 memory_order_acquire))
        {
            atomic_store_explicit(&s_charging.key_owned[index], false,
                                  memory_order_release);
            atomic_store_explicit(&s_charging.key_long[index], false,
                                  memory_order_release);
        }
        return true;
    }
    if (event == APP_MANAGER_KEY_EVENT_CLICK)
    {
        atomic_store_explicit(&s_charging.key_owned[index], false,
                              memory_order_release);
        atomic_store_explicit(&s_charging.key_long[index], false,
                              memory_order_release);
        return true;
    }
    return true;
}

esp_err_t app_manager_charging_update(const app_manager_charging_info_t *info)
{
    if (info == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!info->valid)
    {
        /* Keep the last valid charging state visible rather than briefly
         * hiding the surface on a transient PMU sample failure. */
        return ESP_OK;
    }
    if (!atomic_load_explicit(&s_charging.initialized, memory_order_acquire))
    {
        return ESP_ERR_INVALID_STATE;
    }

    int percent = info->battery_percent;
    if (percent > 100)
    {
        percent = 100;
    }
    else if (percent < 0)
    {
        percent = -1;
    }
    atomic_store_explicit(&s_charging.percent, percent, memory_order_release);

    const bool charging = info->is_charging;
    const bool was_charging = atomic_exchange_explicit(
                                  &s_charging.last_charging, charging,
                                  memory_order_acq_rel);

    if (!charging)
    {
        atomic_store_explicit(&s_charging.resume_pending, false,
                              memory_order_release);
        if (was_charging)
        {
            atomic_store_explicit(&s_charging.session_shown, false,
                                  memory_order_release);
        }
        const bool visible = atomic_load_explicit(&s_charging.visible,
            memory_order_acquire);
        const bool inflight = atomic_load_explicit(
                                  &s_charging.dismiss_inflight,
                                  memory_order_acquire);
        if (!was_charging && !visible && !inflight)
        {
            return ESP_OK;
        }
        if (inflight && !was_charging)
        {
            const uint32_t generation = atomic_load_explicit(
                                            &s_charging.dismiss_generation,
                                            memory_order_acquire);
            if (generation == 0U)
            {
                return ESP_OK;
            }
            /* A dismiss that already entered the mailbox owns this falling
             * edge; only a failed post needs another attempt. Re-posting an
             * accepted dismiss duplicates it behind a paused UI worker until
             * the mailbox fills and every snapshot fails. */
            if (!atomic_load_explicit(&s_charging.dismiss_post_failed,
                                      memory_order_acquire))
            {
                return ESP_OK;
            }
            const esp_err_t retry_result =
                _charging_post_dismiss(generation);
            atomic_store_explicit(&s_charging.dismiss_post_failed,
                                  retry_result != ESP_OK,
                                  memory_order_release);
            if (retry_result != ESP_OK)
            {
                LOG_W("charging dismiss retry failed");
            }
            return retry_result;
        }
        if (inflight)
        {
            /* A new falling edge supersedes the previous dismiss. */
            _charging_clear_dismiss_latch();
        }
        const uint32_t generation = atomic_fetch_add_explicit(
                                        &s_charging.generation, 1U,
                                        memory_order_acq_rel) + 1U;
        if (!visible)
        {
            /* A touch dismiss or screen suspend already removed the surface,
             * and the generation bump cancels any queued show. Posting here
             * would leave a dismiss latch that no UI worker can consume while
             * the display sleeps, so every power snapshot would retry it. */
            _charging_clear_dismiss_latch();
            return ESP_OK;
        }
        atomic_store_explicit(&s_charging.dismiss_generation, generation,
                              memory_order_release);
        atomic_store_explicit(&s_charging.dismiss_inflight, true,
                              memory_order_release);
        const esp_err_t result = _charging_post_dismiss(generation);
        atomic_store_explicit(&s_charging.dismiss_post_failed,
                              result != ESP_OK, memory_order_release);
        if (result != ESP_OK)
        {
            /* Keep the registered generation so the next charging snapshot
             * can retry the dismiss without waiting for another edge. */
            LOG_W("charging dismiss post failed");
        }
        return result;
    }

    if (atomic_load_explicit(&s_charging.resume_pending,
                             memory_order_acquire))
    {
        const bool screen_suspended = app_manager_screen_is_suspended();
        const esp_err_t resume_result = app_manager_screen_resume();
        if (resume_result == ESP_OK || !screen_suspended)
        {
            atomic_store_explicit(&s_charging.resume_pending, false,
                                  memory_order_release);
            atomic_store_explicit(&s_charging.session_shown, true,
                                  memory_order_release);
            _charging_clear_dismiss_latch();
            const uint32_t generation = atomic_load_explicit(
                                            &s_charging.generation,
                                            memory_order_acquire);
            const esp_err_t post_result = _charging_post_show(generation);
            if (post_result != ESP_OK)
            {
                atomic_store_explicit(&s_charging.session_shown, false,
                                      memory_order_release);
                atomic_store_explicit(&s_charging.last_charging, false,
                                      memory_order_release);
            }
            if (resume_result != ESP_OK &&
                    resume_result != ESP_ERR_INVALID_STATE)
            {
                LOG_W("charging screen resume retry failed: %s",
                      esp_err_to_name(resume_result));
            }
            return post_result;
        }
        if (resume_result != ESP_OK &&
                resume_result != ESP_ERR_INVALID_STATE)
        {
            LOG_W("charging screen resume still pending: %s",
                  esp_err_to_name(resume_result));
        }
        return ESP_OK;
    }

    if (!was_charging)
    {
        if (atomic_load_explicit(&s_charging.session_shown,
                                 memory_order_acquire))
        {
            return ESP_OK;
        }
        atomic_store_explicit(&s_charging.session_shown, true,
                              memory_order_release);
        _charging_clear_dismiss_latch();
        const uint32_t generation = atomic_fetch_add_explicit(
                                        &s_charging.generation, 1U,
                                        memory_order_acq_rel) + 1U;
        const bool screen_suspended = app_manager_screen_is_suspended();
        const esp_err_t resume_result = app_manager_screen_resume();
        if (resume_result != ESP_OK && screen_suspended)
        {
            atomic_store_explicit(&s_charging.resume_pending, true,
                                  memory_order_release);
            if (resume_result != ESP_ERR_INVALID_STATE)
            {
                LOG_W("charging screen resume deferred: %s",
                      esp_err_to_name(resume_result));
            }
            return ESP_OK;
        }
        const esp_err_t post_result = _charging_post_show(generation);
        if (post_result != ESP_OK)
        {
            atomic_store_explicit(&s_charging.session_shown, false,
                                  memory_order_release);
            atomic_store_explicit(&s_charging.last_charging, false,
                                  memory_order_release);
        }
        if (resume_result != ESP_OK &&
                resume_result != ESP_ERR_INVALID_STATE)
        {
            LOG_W("charging screen resume failed: %s",
                  esp_err_to_name(resume_result));
        }
        return post_result;
    }

    if (atomic_load_explicit(&s_charging.visible, memory_order_acquire) &&
            !atomic_exchange_explicit(&s_charging.refresh_pending, true,
                                      memory_order_acq_rel))
    {
        if (app_manager_mailbox_is_worker())
        {
            _charging_refresh(NULL);
        }
        else
        {
            const esp_err_t result = app_manager_ui_post(_charging_refresh,
                NULL);
            if (result != ESP_OK)
            {
                atomic_store_explicit(&s_charging.refresh_pending, false,
                                      memory_order_release);
                return result;
            }
        }
    }
    return ESP_OK;
}
