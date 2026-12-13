#define DBG_TAG "app_control_center"

#ifndef HOST_TEST
    #include "mt_log.h"
    #include "freertos/FreeRTOS.h"
    #include "freertos/task.h"
    #include "esp_attr.h"
#else
    #include <stdio.h>
    #define LOG_W(fmt, ...) fprintf(stderr, "[W][%s] " fmt "\n", DBG_TAG, ##__VA_ARGS__)
#endif

#include "app_manager.h"
#include "app_manager_back_gesture.h"
#include "app_manager_control_center.h"
#include "app_manager_lifecycle.h"
#include "app_manager_mailbox.h"
#include "app_manager_navigation.h"
#include "app_manager_task_switcher.h"
#include "app_theme_colors.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* The band is invisible: its height *is* the grab affordance, and a press must
 * start inside it. 20 px was about half a fingertip, so pulls beginning on the
 * bezel missed the band and scrolled the page instead. Keep both top corners
 * clear of the band so page back/menu controls and top-right page actions
 * receive their full hit area. */
#define CC_BAND_HEIGHT            52
/* A 52 px page control plus margin on either side. Keep in sync with the page
 * header/action controls in layers/apps/common/src/app_ui.c. */
#define CC_BAND_CONTROL_RESERVE_PX 76
#define CC_BAND_TRIGGER_PX   48
#define CC_CONTENT_INSET     8
#define CC_DISMISS_STRIP_H   52
#define CC_HEADER_HEIGHT     52
#define CC_ROW_GAP           8
#define CC_LEVEL_ROW_HEIGHT  84
#define CC_LEVEL_TRACK_H     16
#define CC_TILE_HEIGHT       76
#define CC_ACTION_HEIGHT     56
#define CC_CONTROL_HEIGHT    (CC_HEADER_HEIGHT + CC_TILE_HEIGHT + 2 * CC_LEVEL_ROW_HEIGHT + \
                              CC_ACTION_HEIGHT + 4 * CC_ROW_GAP)
#define CC_VALUE_LABEL_W     80
#define CC_POLL_MS           1000U
#define CC_CARD_MOUNT_RETRY_LIMIT 3U
/* The panel never goes fully dark: 16 is the safe brightness floor the old
 * raw 16..255 slider encoded. The UI now exposes 0..100 % like the speaker. */
#define CC_BRIGHTNESS_FLOOR  16
/* Applying the speaker level is a synchronous codec control transfer (one I2C
 * register write, ~0.3 ms at the 100 kHz bus the codec opens with) taken under
 * the audio service lock, so a drag that crosses 100 steps would otherwise hold
 * that lock 100 times inside render callbacks. 60 ms keeps the audible change
 * continuous while capping the rate; the label still updates on every step.
 * Nothing in this path persists: storage is written once per drag through
 * set_volume_persisted, matching how brightness keeps its NVS write on release. */
#define CC_VOLUME_APPLY_MS   60U
#define CC_SCRIM_OPA         225
#define CC_CARD_SLOT_MAX     APP_MANAGER_CONTROL_CENTER_CARD_MAX
#define CC_DISMISS_DRAG_PX   48
#define CC_BOTTOM_SWIPE_PX   48

/* The surface transition follows the pull direction: the card slides down from
 * above while the scrim fades in. Keep the duration in the same short motion
 * class as the task switcher while leaving each surface's budget independent. */
#define CC_ANIM_MS           140
#define CC_ANIM_PROGRESS_MAX 100

/* Where the surface sits in its transition. Input is accepted only while
 * settled, and HIDDEN is the only state that arms the pull band. */
typedef enum
{
    CC_STATE_HIDDEN = 0,
    CC_STATE_ENTERING,
    CC_STATE_VISIBLE,
    CC_STATE_LEAVING
} cc_state_t;

typedef struct cc_radio
{
    lv_obj_t *button;
    lv_obj_t *icon;
    lv_obj_t *label;
    bool long_press_fired;
} cc_radio_t;

typedef struct cc_card_slot
{
    const app_manager_control_center_card_ops_t *ops;
    const char *app_id;
    lv_obj_t *host;
    void *state;
    bool mounted;
    uint8_t mount_failures;
    uint32_t retry_at;
} cc_card_slot_t;

typedef struct cc_card_candidate
{
    const app_manager_control_center_card_ops_t *ops;
    const char *app_id;
    uint16_t order;
} cc_card_candidate_t;

typedef struct app_manager_control_center
{
    bool initialized;
    cc_state_t state;
    bool built;
    bool policy_enabled;
    int32_t width;
    int32_t height;
    int32_t press_y;
    bool band_armed;
    lv_indev_t *touch;
    app_manager_control_center_ops_t ops;
    lv_obj_t *band;
    lv_obj_t *root;
    lv_obj_t *sheet;
    lv_obj_t *panel;
    lv_obj_t *activity_label;
    lv_obj_t *card_section;
    lv_obj_t *cards;
    /* Full-screen transition barrier. It lives above the panel so child
     * buttons cannot receive a press while the surface is moving. */
    lv_obj_t *input_shield;
    lv_point_t page_press;
    bool page_started_at_bottom;
    lv_point_t strip_press;
    int32_t progress;
    bool strip_dragging;
    cc_card_slot_t card_slots[CC_CARD_SLOT_MAX];
    size_t active_card_count;
    size_t mounted_card_count;
    lv_obj_t *clock_label;
    lv_obj_t *date_label;
    lv_obj_t *brightness_slider;
    lv_obj_t *brightness_label;
    bool brightness_dragging;
    uint32_t brightness_commit_at;
    lv_obj_t *volume_slider;
    lv_obj_t *volume_label;
    bool volume_dragging;
    uint8_t volume_applied;
    /* Tick of the last accepted set_volume during a drag; CC_VOLUME_APPLY_MS
     * gates the next one. */
    uint32_t volume_apply_at;
    /* Last level handed to the service during this drag and whether it was
     * refused, so a release does not resend a level that just failed. */
    uint8_t volume_attempted;
    bool volume_attempt_failed;
    /* Level already written to storage, so a release that lands on the same
     * value does not write the codec and the key a second time. */
    uint8_t volume_persisted;
    bool volume_persisted_valid;
    bool dismiss_latched;
    lv_obj_t *mute_label;
    cc_radio_t wifi;
    cc_radio_t bluetooth;
    lv_timer_t *poll_timer;
} app_manager_control_center_t;

static app_manager_control_center_t s_cc;
/* Cross-task snapshots. s_cc itself is UI-worker-only; these mirror the
 * fields that public getters read from arbitrary tasks. */
static atomic_bool s_policy_published;
static atomic_bool s_visible_published;
static atomic_bool s_cc_published;
static atomic_bool s_preinit_policy_configured;
static atomic_bool s_preinit_policy_enabled;

#ifdef HOST_TEST
    /* Test observability belongs to the integration LVGL fake. Firmware and the
    * simulator resolve the same controller-owned host metadata below. */
    extern void host_lv_set_object_identity(lv_obj_t *object, const char *identity);
#endif

static void _cc_refresh_band(void);
static void _cc_refresh_values(void);
static void _cc_sync_cards(void);
static void _cc_clear_cards(void);
static void _cc_touch_event(lv_event_t *event);
static void _cc_dismiss_strip_event(lv_event_t *event);
static void _cc_open_completed(lv_anim_t *animation);
static void _cc_reset_gesture(void);

static void _cc_set_state(cc_state_t state)
{
    s_cc.state = state;
    atomic_store_explicit(&s_visible_published,
                          state == CC_STATE_ENTERING ||
                          state == CC_STATE_VISIBLE,
                          memory_order_release);
    /* A sibling above the panel is required: LVGL still searches clickable
     * card descendants when their container is press-locked. The shield owns
     * no action and only exists while the surface is moving. */
    if (s_cc.input_shield != NULL)
    {
        const bool blocking = state == CC_STATE_ENTERING ||
                              state == CC_STATE_LEAVING;
        lv_obj_set_hidden(s_cc.input_shield, !blocking);
        lv_obj_set_clickable(s_cc.input_shield, blocking);
        lv_obj_set_press_lock(s_cc.input_shield, blocking);
    }
}

/* Public visibility: the surface counts as visible while it slides in and while
 * it is settled. A leaving surface reads as hidden so callers and the pull band
 * see the close before the slide-out finishes. */
static bool _cc_surface_visible(void)
{
    return s_cc.state == CC_STATE_ENTERING || s_cc.state == CC_STATE_VISIBLE;
}

static lv_obj_t *_cc_icon(lv_obj_t *parent, uint32_t image_id, int32_t size,
                          const char *fallback)
{
    const lv_image_dsc_t *dsc = NULL;
    if (image_id != 0U && app_manager_get_image(image_id, &dsc) == ESP_OK && dsc != NULL)
    {
        lv_obj_t *image = lv_image_create(parent);
        if (image != NULL)
        {
            lv_obj_set_size(image, size, size);
            /* An lv_image is clickable by default: left as the press target it
             * would swallow the tile/row gesture and long-press would never
             * reach the owner. */
            lv_obj_set_clickable(image, false);
            lv_image_set_src(image, dsc);
            return image;
        }
    }
    lv_obj_t *symbol = lv_label_create(parent);
    if (symbol != NULL)
    {
        lv_obj_set_style_text_font(symbol, LV_FONT_DEFAULT, 0);
        lv_label_set_text(symbol,
                          fallback != NULL ? fallback : LV_SYMBOL_IMAGE);
    }
    return symbol;
}

static void _cc_icon_color(lv_obj_t *icon, uint32_t color)
{
    if (icon == NULL)
    {
        return;
    }
    lv_obj_set_style_text_color(icon, lv_color_hex(color), 0);
    lv_obj_set_style_image_recolor(icon, lv_color_hex(color), 0);
    lv_obj_set_style_image_recolor_opa(icon, LV_OPA_COVER, 0);
}

/* One progress value drives both halves of the transition: the card travels
 * between the off-screen start and the screen origin while the scrim crosses
 * the same 0..100 range, so the two never drift apart. */
static void _cc_anim_apply(int32_t progress)
{
    if (progress < 0)
    {
        progress = 0;
    }
    else if (progress > CC_ANIM_PROGRESS_MAX)
    {
        progress = CC_ANIM_PROGRESS_MAX;
    }
    s_cc.progress = progress;
    if (s_cc.sheet != NULL)
    {
        lv_obj_set_style_translate_y(s_cc.sheet, s_cc.height *
                                     (progress - CC_ANIM_PROGRESS_MAX) / CC_ANIM_PROGRESS_MAX, 0);
    }
    if (s_cc.root != NULL)
    {
        lv_obj_set_style_bg_opa(s_cc.root,
                                (lv_opa_t)(CC_SCRIM_OPA * progress /
                                           CC_ANIM_PROGRESS_MAX), 0);
    }
}

static void _cc_anim_exec(void *variable, int32_t value)
{
    (void)variable;
    _cc_anim_apply(value);
}

static void _cc_anim_stop(void)
{
    if (s_cc.root != NULL)
    {
        lv_anim_delete(s_cc.root, NULL);
    }
}

static void _cc_anim_start(int32_t from, int32_t to,
                           lv_anim_path_cb_t path,
                           lv_anim_completed_cb_t completed)
{
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, s_cc.root);
    lv_anim_set_exec_cb(&animation, _cc_anim_exec);
    lv_anim_set_values(&animation, from, to);
    lv_anim_set_duration(&animation, CC_ANIM_MS);
    lv_anim_set_path_cb(&animation, path);
    lv_anim_set_early_apply(&animation, true);
    if (completed != NULL)
    {
        lv_anim_set_completed_cb(&animation, completed);
    }
    (void)lv_anim_start(&animation);
}

static void _cc_finish_close(void)
{
    _cc_reset_gesture();
    s_cc.brightness_dragging = false;
    s_cc.volume_dragging = false;
    _cc_clear_cards();
    if (s_cc.panel != NULL)
    {
        lv_obj_set_hidden(s_cc.panel, true);
    }
    if (s_cc.root != NULL)
    {
        lv_obj_set_hidden(s_cc.root, true);
    }
    _cc_anim_apply(CC_ANIM_PROGRESS_MAX);
    _cc_set_state(CC_STATE_HIDDEN);
    if (s_cc.poll_timer != NULL)
    {
        lv_timer_pause(s_cc.poll_timer);
    }
    _cc_refresh_band();
}

static void _cc_reset_gesture(void)
{
    s_cc.page_started_at_bottom = false;
    s_cc.strip_dragging = false;
    s_cc.dismiss_latched = false;
}

static void _cc_close_now(void)
{
    _cc_anim_stop();
    _cc_finish_close();
}

static void _cc_close_completed(lv_anim_t *animation)
{
    (void)animation;
    if (s_cc.state == CC_STATE_LEAVING)
    {
        _cc_finish_close();
    }
}

/* User-gesture close. The surface stops reading as visible before the first
 * frame so the pull band and is_visible() see the close immediately, then the
 * card slides back out. */
static void _cc_close_animated(void)
{
    if (s_cc.root == NULL)
    {
        return;
    }
    if (s_cc.state == CC_STATE_ENTERING)
    {
        _cc_close_now();
        return;
    }
    if (s_cc.state != CC_STATE_VISIBLE)
    {
        return;
    }
    if (s_cc.panel == NULL)
    {
        _cc_close_now();
        return;
    }
    _cc_anim_stop();
    _cc_set_state(CC_STATE_LEAVING);
    _cc_refresh_band();
    _cc_anim_start(s_cc.progress, 0, lv_anim_path_ease_in,
                   _cc_close_completed);
}

static bool _cc_panel_contains(lv_obj_t *object)
{
    while (object != NULL)
    {
        if (object == s_cc.panel)
        {
            return true;
        }
        object = lv_obj_get_parent(object);
    }
    return false;
}

/* Input-device callbacks are needed because provider cards can contain
 * arbitrary descendants and event bubbling is not enabled across third-party
 * trees. At the hard bottom LVGL has no scroll object to report, so PRESSED
 * and RELEASED are the only reliable signal for one more upward swipe. */
static void _cc_touch_event(lv_event_t *event)
{
    lv_indev_t *indev = s_cc.touch;
    if (indev == NULL)
    {
        return;
    }
    const lv_event_code_t code = lv_event_get_code(event);
    if ((code == LV_EVENT_SHORT_CLICKED || code == LV_EVENT_CLICKED) &&
            s_cc.dismiss_latched)
    {
        /* The dismissal was recognized on RELEASED. Consume the synthetic
         * click produced by the same gesture so no card action can fire. */
        lv_indev_stop_processing(indev);
        return;
    }
    if (code == LV_EVENT_INDEV_RESET)
    {
        _cc_reset_gesture();
        return;
    }
    if (s_cc.state != CC_STATE_VISIBLE || s_cc.panel == NULL)
    {
        return;
    }
    if (code == LV_EVENT_PRESSED)
    {
        lv_obj_t *active = lv_indev_get_active_obj();
        s_cc.dismiss_latched = false;
        s_cc.page_started_at_bottom = _cc_panel_contains(active) &&
                                      lv_obj_get_scroll_bottom(s_cc.panel) <= 0;
        lv_indev_get_point(indev, &s_cc.page_press);
        return;
    }
    if (code != LV_EVENT_RELEASED || !s_cc.page_started_at_bottom)
    {
        return;
    }

    s_cc.page_started_at_bottom = false;
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    const int32_t upward = s_cc.page_press.y - point.y;
    const int32_t sideways = s_cc.page_press.x - point.x;
    /* A page that starts at its end has no normal scroll left. A second
     * deliberate upward gesture is the dismissal signal; ordinary scrolling
     * and a gesture that merely reaches the end started above it. */
    if (lv_indev_get_scroll_obj(indev) != NULL || s_cc.brightness_dragging ||
            s_cc.volume_dragging || upward < CC_BOTTOM_SWIPE_PX ||
            upward <= sideways || upward <= -sideways)
    {
        return;
    }
    s_cc.dismiss_latched = true;
    /* Let the widget receive RELEASED so LVGL clears LV_STATE_PRESSED. The
     * following CLICKED event is consumed above while dismiss_latched is set. */
    _cc_close_animated();
}

static void _cc_activity_text(void)
{
    if (s_cc.mounted_card_count == 0U)
    {
        lv_obj_set_hidden(s_cc.activity_label, true);
        return;
    }
    lv_obj_set_hidden(s_cc.activity_label, false);
    if (lv_obj_get_scroll_y(s_cc.panel) > 0)
    {
        lv_label_set_text(s_cc.activity_label, "返回控制中心");
    }
    else
    {
        lv_label_set_text_fmt(s_cc.activity_label, "活动卡片 · %u",
                              (unsigned)s_cc.mounted_card_count);
    }
}

static void _cc_scroll_end(lv_event_t *event)
{
    (void)event;
    _cc_activity_text();
}

static void _cc_dismiss_strip_event(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if (s_cc.state != CC_STATE_VISIBLE)
    {
        return;
    }
    if (code == LV_EVENT_CLICKED)
    {
        if (s_cc.mounted_card_count == 0U)
        {
            _cc_close_animated();
        }
        else
        {
            const int32_t dest = lv_obj_get_scroll_y(s_cc.panel) > 0 ? 0 :
                                 lv_obj_get_y(s_cc.card_section);
            lv_obj_scroll_to_y(s_cc.panel, dest, LV_ANIM_OFF);
            _cc_activity_text();
        }
        return;
    }
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING &&
            code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST)
    {
        return;
    }
    lv_point_t point;
    const lv_indev_t *indev = lv_event_get_indev(event);
    if (indev == NULL)
    {
        indev = s_cc.touch;
    }
    if (indev == NULL)
    {
        return;
    }
    lv_indev_get_point(indev, &point);
    if (code == LV_EVENT_PRESSED)
    {
        s_cc.strip_press = point;
        s_cc.strip_dragging = true;
        return;
    }
    if (!s_cc.strip_dragging)
    {
        return;
    }
    const int32_t moved = s_cc.strip_press.y - point.y;
    if (code == LV_EVENT_PRESSING)
    {
        _cc_anim_apply(CC_ANIM_PROGRESS_MAX - moved * CC_ANIM_PROGRESS_MAX / s_cc.height);
        return;
    }
    s_cc.strip_dragging = false;
    const int32_t sideways = point.x - s_cc.strip_press.x;
    if (code == LV_EVENT_RELEASED && moved >= CC_DISMISS_DRAG_PX)
    {
        _cc_close_animated();
    }
    else if (moved >= 10 || moved <= -10 || sideways >= 10 || sideways <= -10 ||
             code == LV_EVENT_PRESS_LOST)
    {
        _cc_set_state(CC_STATE_ENTERING);
        _cc_anim_start(s_cc.progress, CC_ANIM_PROGRESS_MAX, lv_anim_path_ease_out,
                       _cc_open_completed);
    }
    else
    {
        _cc_anim_apply(CC_ANIM_PROGRESS_MAX);
    }
}

static void _cc_sheet_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
            lv_event_get_target(event) != lv_event_get_current_target(event) ||
            s_cc.state != CC_STATE_VISIBLE)
    {
        return;
    }
    _cc_close_animated();
}

static void _cc_screen_off_event(lv_event_t *event)
{
    (void)event;
    if (s_cc.state != CC_STATE_VISIBLE)
    {
        return;
    }
    _cc_close_now();
    if (app_manager_pm_request_screen_off() != ESP_OK)
    {
        LOG_W("screen-off request rejected");
    }
}

static void _cc_standby_event(lv_event_t *event)
{
    (void)event;
    if (s_cc.state != CC_STATE_VISIBLE)
    {
        return;
    }
    _cc_close_now();
    if (app_manager_pm_request_standby() != ESP_OK)
    {
        LOG_W("standby request rejected");
    }
}

/* The usable panel range is CC_BRIGHTNESS_FLOOR..255, so 0 % is the safe
 * floor and 100 % is full output; mapping over the usable span keeps a
 * release-and-reopen round trip stable instead of showing 6 % at the floor. */
static uint8_t _cc_brightness_percent(uint8_t raw)
{
    if (raw <= CC_BRIGHTNESS_FLOOR)
    {
        return 0U;
    }
    const uint32_t span = 255U - CC_BRIGHTNESS_FLOOR;
    return (uint8_t)(((uint32_t)(raw - CC_BRIGHTNESS_FLOOR) * 100U +
                      span / 2U) / span);
}

static uint8_t _cc_brightness_raw(int32_t percent)
{
    if (percent < 0)
    {
        percent = 0;
    }
    else if (percent > 100)
    {
        percent = 100;
    }
    const int32_t span = 255 - CC_BRIGHTNESS_FLOOR;
    return (uint8_t)(CC_BRIGHTNESS_FLOOR + (percent * span + 50) / 100);
}

static void _cc_set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0)
    {
        lv_label_set_text(label, text);
    }
}

/* Brightness previews through the temporary setter while the finger moves and
 * commits once on release, mirroring the speaker row. Both rows now share the
 * same 0..100 % scale and the same value-label position; the raw hardware
 * floor is applied only in _cc_brightness_raw(). */
static void _cc_brightness_event(lv_event_t *event)
{
    if (s_cc.brightness_slider == NULL || s_cc.state != CC_STATE_VISIBLE)
    {
        return;
    }
    const lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST)
    {
        if (!s_cc.brightness_dragging)
        {
            return;
        }
        s_cc.brightness_dragging = false;
        const int32_t percent =
            lv_slider_get_value(s_cc.brightness_slider);
        if (app_manager_screen_set_brightness(
                    _cc_brightness_raw(percent)) != ESP_OK)
        {
            LOG_W("brightness commit rejected");
            return;
        }
        s_cc.brightness_commit_at = lv_tick_get();
        return;
    }
    if (code != LV_EVENT_VALUE_CHANGED)
    {
        return;
    }
    s_cc.brightness_dragging = true;
    const int32_t percent = lv_slider_get_value(s_cc.brightness_slider);
    lv_label_set_text_fmt(s_cc.brightness_label, "%d%%", (int)percent);
    if (app_manager_screen_set_brightness_temp(
                _cc_brightness_raw(percent)) != ESP_OK)
    {
        LOG_W("brightness preview rejected");
    }
}

/* Send the level to the service. The label already shows it, so a rejected
 * request keeps the knob where the user put it and leaves volume_applied stale;
 * the next poll then re-syncs the row from the service instead of the label
 * claiming a level that never applied. */
static void _cc_volume_apply(uint8_t percent)
{
    if (percent == s_cc.volume_applied)
    {
        return;
    }
    const esp_err_t result = s_cc.ops.set_volume(percent);
    s_cc.volume_attempted = percent;
    s_cc.volume_attempt_failed = result != ESP_OK;
    if (result == ESP_OK)
    {
        s_cc.volume_applied = percent;
    }
    /* Stamp every attempt, refused or not, so a failing service is not retried
     * on every knob step. volume_applied stays stale on failure, which is what
     * lets the poll recover the row. */
    s_cc.volume_apply_at = lv_tick_get();
}

static void _cc_volume_settle(uint8_t percent)
{
    if (s_cc.volume_attempt_failed && percent == s_cc.volume_attempted)
    {
        return;
    }
    if (s_cc.ops.set_volume_persisted == NULL ||
            (s_cc.volume_persisted_valid && percent == s_cc.volume_persisted))
    {
        _cc_volume_apply(percent);
        return;
    }
    if (s_cc.ops.set_volume_persisted(percent) == ESP_OK)
    {
        s_cc.volume_applied = percent;
        s_cc.volume_persisted = percent;
        s_cc.volume_persisted_valid = true;
    }
}

/* The speaker level is applied as the knob moves: unlike brightness there is
 * no preview API, and the audible change is the only feedback beyond the value
 * label. The value label therefore tracks every step, while the codec write is
 * rate-limited to CC_VOLUME_APPLY_MS and always forced on release. */
static void _cc_volume_event(lv_event_t *event)
{
    if (s_cc.volume_slider == NULL || s_cc.state != CC_STATE_VISIBLE)
    {
        return;
    }
    const lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST)
    {
        if (s_cc.volume_dragging)
        {
            s_cc.volume_dragging = false;
            _cc_volume_settle((uint8_t)lv_slider_get_value(s_cc.volume_slider));
        }
        return;
    }
    if (code != LV_EVENT_VALUE_CHANGED ||
            lv_obj_has_state(s_cc.volume_slider, LV_STATE_DISABLED))
    {
        return;
    }
    if (!s_cc.volume_dragging)
    {
        s_cc.volume_attempt_failed = false;
    }
    s_cc.volume_dragging = true;
    const uint8_t percent = (uint8_t)lv_slider_get_value(s_cc.volume_slider);
    lv_label_set_text_fmt(s_cc.volume_label, "%u%%", (unsigned)percent);
    if (lv_tick_get() - s_cc.volume_apply_at >= CC_VOLUME_APPLY_MS)
    {
        _cc_volume_apply(percent);
    }
}

/* Long-press destination for one control. The request uses the ordinary
 * navigation gateway, whose execution hides the control center before the
 * Settings page is prepared, so the surface is never left under it. */
static void _cc_open_settings(const char *page_id)
{
    if (page_id == NULL)
    {
        return;
    }
    const app_manager_nav_request_t request =
    {
        .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
        .app_id = APP_MANAGER_ID_SETTINGS,
        .page_id = page_id,
        .transition =
        {
            .effect = APP_MANAGER_TRANSITION_DEFAULT,
        },
    };
    const esp_err_t result = app_manager_navigate_async(&request, NULL, NULL);
    if (result != ESP_OK)
    {
        LOG_W("settings page admission failed: %s",
              esp_err_to_name(result));
    }
}

/* The brightness row is normally owned by the drag. Reading it back on the
 * poll keeps it honest after another owner changes the panel level, and gives
 * the open path a single conversion from raw hardware units to percent. */
static void _cc_refresh_brightness(void)
{
    if (s_cc.brightness_dragging || lv_tick_get() - s_cc.brightness_commit_at < CC_POLL_MS)
    {
        return;
    }
    const uint8_t raw = app_manager_screen_get_brightness();
    const int32_t percent = (int32_t)_cc_brightness_percent(raw);
    if (lv_slider_get_value(s_cc.brightness_slider) != percent ||
            lv_label_get_text(s_cc.brightness_label)[0] == '\0')
    {
        lv_slider_set_value(s_cc.brightness_slider, percent, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_cc.brightness_label, "%d%%", (int)percent);
    }
}

/* The speaker row mirrors the service: a rejected or externally changed level
 * (another owner, an error path) is picked up on the next poll. A drag in
 * progress owns the knob, so the poll must not fight it. */
static void _cc_refresh_volume(void)
{
    if (s_cc.volume_slider == NULL || s_cc.volume_dragging)
    {
        return;
    }
    uint8_t percent = 0U;
    if (s_cc.ops.get_volume(&percent) != ESP_OK)
    {
        /* No audio path (board without a codec, service still starting):
         * grey the control rather than let a drag pretend to work. */
        lv_obj_add_state(s_cc.volume_slider, LV_STATE_DISABLED);
        lv_slider_set_value(s_cc.volume_slider, 0, LV_ANIM_OFF);
        _cc_set_text(s_cc.volume_label, "--");
        return;
    }
    const bool was_disabled = lv_obj_has_state(s_cc.volume_slider, LV_STATE_DISABLED);
    lv_obj_remove_state(s_cc.volume_slider, LV_STATE_DISABLED);
    if (percent > 100U)
    {
        percent = 100U;
    }
    s_cc.volume_applied = percent;
    /* A refused request leaves the knob where the finger put it, so the row
     * would otherwise show a level the codec never took. Compare against the
     * knob, not against the cached value, or a rejection between two drags
     * stays invisible. */
    if (was_disabled || lv_slider_get_value(s_cc.volume_slider) != (int32_t)percent ||
            lv_label_get_text(s_cc.volume_label)[0] == '\0')
    {
        lv_slider_set_value(s_cc.volume_slider, (int32_t)percent,
                            LV_ANIM_OFF);
        lv_label_set_text_fmt(s_cc.volume_label, "%u%%", (unsigned)percent);
    }
}

static void _cc_refresh_mute(void)
{
    if (s_cc.mute_label == NULL)
    {
        return;
    }
    lv_obj_t *button = lv_obj_get_parent(s_cc.mute_label);
    bool muted = false;
    if ((s_cc.volume_slider != NULL && lv_obj_has_state(s_cc.volume_slider, LV_STATE_DISABLED)) ||
            s_cc.ops.get_mute(&muted) != ESP_OK)
    {
        lv_obj_add_state(button, LV_STATE_DISABLED);
        lv_obj_remove_state(button, LV_STATE_CHECKED);
        _cc_set_text(s_cc.mute_label, "不可用");
        return;
    }
    lv_obj_remove_state(button, LV_STATE_DISABLED);
    if (muted)
    {
        lv_obj_add_state(button, LV_STATE_CHECKED);
    }
    else
    {
        lv_obj_remove_state(button, LV_STATE_CHECKED);
    }
    _cc_set_text(s_cc.mute_label, muted ? "已静音" : "静音");
}

static void _cc_mute_event(lv_event_t *event)
{
    (void)event;
    if (s_cc.state != CC_STATE_VISIBLE)
    {
        return;
    }
    bool muted = false;
    if (s_cc.ops.get_mute(&muted) == ESP_OK && s_cc.ops.set_mute(!muted) != ESP_OK)
    {
        lv_label_set_text(s_cc.mute_label, "失败");
        return;
    }
    _cc_refresh_mute();
}

static bool _cc_radio_busy(const cc_radio_t *radio)
{
    return radio == &s_cc.bluetooth && s_cc.ops.get_bluetooth_transitioning != NULL &&
           s_cc.ops.get_bluetooth_transitioning();
}

static esp_err_t _cc_read_radio(const cc_radio_t *radio, app_manager_radio_state_t *state,
                                const char **ssid)
{
    return radio == &s_cc.wifi ? s_cc.ops.get_wifi(state, ssid) : s_cc.ops.get_bluetooth(state);
}

static void _cc_refresh_radio(cc_radio_t *radio)
{
    if (radio->button == NULL)
    {
        return;
    }
    const bool busy = _cc_radio_busy(radio);
    app_manager_radio_state_t state = APP_MANAGER_RADIO_OFF;
    const char *ssid = NULL;
    if (busy || _cc_read_radio(radio, &state, &ssid) != ESP_OK)
    {
        lv_obj_add_state(radio->button, LV_STATE_DISABLED);
        _cc_icon_color(radio->icon, busy ? APP_THEME_COLOR_AMBER : APP_THEME_COLOR_INK_SOFT);
        lv_obj_set_style_text_color(radio->label, lv_color_hex(APP_THEME_COLOR_INK_SOFT), 0);
        _cc_set_text(radio->label, busy ? "切换中" : "不可用");
        return;
    }
    lv_obj_remove_state(radio->button, LV_STATE_DISABLED);
    const bool enabled = state != APP_MANAGER_RADIO_OFF;
    const char *description = "已关闭";
    if (state == APP_MANAGER_RADIO_CONNECTED)
    {
        description = ssid != NULL && ssid[0] != '\0' ? ssid : "已连接";
    }
    else if (enabled)
    {
        description = radio == &s_cc.wifi ? "未连接" : "已开启";
    }
    _cc_icon_color(radio->icon, enabled ? APP_THEME_COLOR_AZURE : APP_THEME_COLOR_INK_SOFT);
    lv_obj_set_style_text_color(radio->label, lv_color_hex(state == APP_MANAGER_RADIO_CONNECTED ?
            APP_THEME_COLOR_AZURE : APP_THEME_COLOR_INK_SOFT), 0);
    _cc_set_text(radio->label, description);
}

static void _cc_radio_event(lv_event_t *event)
{
    cc_radio_t *radio = lv_event_get_user_data(event);
    if (s_cc.state != CC_STATE_VISIBLE)
    {
        return;
    }
    const lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED)
    {
        radio->long_press_fired = false;
    }
    else if (code == LV_EVENT_LONG_PRESSED)
    {
        radio->long_press_fired = true;
        _cc_open_settings(radio == &s_cc.wifi ? APP_MANAGER_ID_SETTINGS_WIFI :
                          APP_MANAGER_ID_SETTINGS_BLUETOOTH);
    }
    else if (code == LV_EVENT_CLICKED && !radio->long_press_fired && !_cc_radio_busy(radio))
    {
        app_manager_radio_state_t state;
        if (_cc_read_radio(radio, &state, NULL) == ESP_OK)
        {
            const bool enable = state == APP_MANAGER_RADIO_OFF;
            const esp_err_t result = radio == &s_cc.wifi ? s_cc.ops.set_wifi(enable) :
                                     s_cc.ops.set_bluetooth(enable);
            if (result != ESP_OK)
            {
                lv_label_set_text(radio->label, "未切换");
                return;
            }
        }
        _cc_refresh_radio(radio);
    }
}

static void _cc_row_long_press(lv_event_t *event)
{
    if (s_cc.state == CC_STATE_VISIBLE && lv_event_get_target(event) ==
            lv_event_get_current_target(event))
    {
        _cc_open_settings(lv_event_get_user_data(event));
    }
}

static void _cc_refresh_values(void)
{
    const char *time_text = NULL;
    const char *date_text = NULL;
    const bool synced = s_cc.ops.get_clock != NULL &&
                        s_cc.ops.get_clock(&time_text, &date_text) == ESP_OK &&
                        time_text != NULL && date_text != NULL;
    _cc_set_text(s_cc.clock_label, synced ? time_text : "控制中心");
    _cc_set_text(s_cc.date_label, synced ? date_text : "时间未同步");
    _cc_refresh_radio(&s_cc.wifi);
    _cc_refresh_radio(&s_cc.bluetooth);
    _cc_refresh_brightness();
    _cc_refresh_volume();
    _cc_refresh_mute();
}

static void _cc_poll_cb(lv_timer_t *timer)
{
    (void)timer;
    if (_cc_surface_visible())
    {
        _cc_refresh_values();
        _cc_sync_cards();
    }
}

static size_t _cc_collect_active_cards(cc_card_candidate_t *active)
{
    size_t count = 0U;
    for (const app_manager_app_desc_t *app = app_manager_builtin_list_open();
            app != NULL;
            app = app_manager_builtin_list_get_next(app))
    {
        const app_manager_control_center_card_ops_t *card =
            app->control_center_card;
        if (card == NULL || !card->is_active())
        {
            continue;
        }
        if (count >= CC_CARD_SLOT_MAX)
        {
            /* Registry validation normally makes this unreachable; keep the
             * local array bounded if an unvalidated descriptor set reaches us. */
            LOG_W("control center card slot limit reached");
            break;
        }
        size_t insert = count;
        while (insert > 0U && active[insert - 1U].order > app->launcher_order)
        {
            active[insert] = active[insert - 1U];
            --insert;
        }
        active[insert].ops = card;
        active[insert].app_id = app->id;
        active[insert].order = app->launcher_order;
        ++count;
    }
    return count;
}

static bool _cc_cards_match(const cc_card_candidate_t *active, size_t count)
{
    if (count != s_cc.active_card_count)
    {
        return false;
    }
    for (size_t index = 0U; index < count; ++index)
    {
        if (s_cc.card_slots[index].ops != active[index].ops ||
                s_cc.card_slots[index].app_id != active[index].app_id)
        {
            return false;
        }
    }
    return true;
}

static void _cc_update_card_section(void)
{
    if (!s_cc.built)
    {
        return;
    }
    const bool has_cards = s_cc.mounted_card_count != 0U;
    lv_obj_set_hidden(s_cc.card_section, !has_cards);
    if (!has_cards)
    {
        lv_obj_scroll_to_y(s_cc.panel, 0, LV_ANIM_OFF);
    }
    lv_obj_set_scroll_dir(s_cc.panel, has_cards ? LV_DIR_VER : LV_DIR_NONE);
    lv_obj_set_scrollable(s_cc.panel, has_cards);
    _cc_activity_text();
}

/* Delete the card trees before asking providers to release their state. */
static void _cc_clear_cards(void)
{
    if (s_cc.cards != NULL && lv_obj_is_valid(s_cc.cards))
    {
        lv_obj_clean(s_cc.cards);
    }
    for (size_t index = 0U; index < s_cc.active_card_count; ++index)
    {
        cc_card_slot_t *slot = &s_cc.card_slots[index];
        if (slot->mounted && slot->ops != NULL && slot->ops->unmount != NULL)
        {
            slot->ops->unmount(slot->state);
        }
    }
    memset(s_cc.card_slots, 0, sizeof(s_cc.card_slots));
    s_cc.active_card_count = 0U;
    s_cc.mounted_card_count = 0U;
}

static void _cc_refresh_cards(void)
{
    for (size_t index = 0U; index < s_cc.active_card_count; ++index)
    {
        cc_card_slot_t *slot = &s_cc.card_slots[index];
        if (slot->mounted && slot->ops != NULL)
        {
            slot->ops->refresh(slot->state);
        }
    }
}

static void _cc_schedule_card_retry(cc_card_slot_t *slot)
{
    if (slot->mount_failures < UINT8_MAX)
    {
        ++slot->mount_failures;
    }
    slot->retry_at = slot->mount_failures <= CC_CARD_MOUNT_RETRY_LIMIT ?
                     lv_tick_get() + CC_POLL_MS : 0U;
}

/* Mount one slot without disturbing cards that are already healthy. The host
 * is inserted at the slot's launcher-order position so a successful retry does
 * not jump behind later providers. */
static bool _cc_mount_card_slot(cc_card_slot_t *slot, size_t slot_index)
{
    if (slot->ops == NULL || slot->mounted)
    {
        return false;
    }
    lv_obj_t *host = lv_obj_create(s_cc.cards);
    if (host == NULL)
    {
        _cc_schedule_card_retry(slot);
        return false;
    }
    lv_obj_remove_style_all(host);
    lv_obj_set_width(host, LV_PCT(100));
    lv_obj_set_height(host, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(host, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(host, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(host, 0, 0);
    lv_obj_set_scrollable(host, false);
    lv_obj_set_scroll_chain(host, true);
    /* The full-screen transition shield, not this host, owns temporary input
     * rejection. Keeping the host interactive makes a card mounted during the
     * first open usable as soon as the entry animation settles. */
    lv_obj_set_clickable(host, true);
    /* Controller-owned host metadata. Provider children may use user_data for
     * their own semantics; only this host is interpreted as a card identity. */
    lv_obj_set_user_data(host, (void *)slot->app_id);
#ifdef HOST_TEST
    host_lv_set_object_identity(host, slot->app_id);
#endif

    void *state = NULL;
    const esp_err_t result = slot->ops->mount(host, &state);
    if (result != ESP_OK)
    {
        /* The contract requires the host tree to be gone before unmount(). */
        lv_obj_delete(host);
        if (state != NULL)
        {
            slot->ops->unmount(state);
        }
        _cc_schedule_card_retry(slot);
        return false;
    }

    size_t child_index = 0U;
    for (size_t index = 0U; index < slot_index; ++index)
    {
        if (s_cc.card_slots[index].mounted)
        {
            ++child_index;
        }
    }
    lv_obj_move_to_index(host, (int32_t)child_index);
    slot->host = host;
    slot->state = state;
    slot->mounted = true;
    slot->mount_failures = 0U;
    slot->retry_at = 0U;
    ++s_cc.mounted_card_count;
    return true;
}

static void _cc_retry_cards(void)
{
    bool changed = false;
    const uint32_t now = lv_tick_get();
    for (size_t index = 0U; index < s_cc.active_card_count; ++index)
    {
        cc_card_slot_t *slot = &s_cc.card_slots[index];
        if (slot->mounted || slot->retry_at == 0U ||
                (int32_t)(now - slot->retry_at) < 0)
        {
            continue;
        }
        changed = _cc_mount_card_slot(slot, index) || changed;
    }
    if (changed)
    {
        _cc_update_card_section();
        _cc_refresh_cards();
    }
}

/* Rebuild only when the set of active providers changes. A provider that is
 * already mounted keeps its objects and receives refresh() in place. Failed
 * providers remain in the slot table and get a bounded delayed retry. */
static void _cc_sync_cards(void)
{
    if (!s_cc.built || s_cc.cards == NULL ||
            !lv_obj_is_valid(s_cc.cards))
    {
        return;
    }
    cc_card_candidate_t active[CC_CARD_SLOT_MAX];
    const size_t active_count = _cc_collect_active_cards(active);
    if (_cc_cards_match(active, active_count))
    {
        _cc_refresh_cards();
        _cc_retry_cards();
        return;
    }

    _cc_clear_cards();
    for (size_t index = 0U; index < active_count; ++index)
    {
        /* Keep failed providers in the slot table. Their host is gone, but the
         * active provider set remains stable and healthy cards are not rebuilt
         * around them. */
        cc_card_slot_t *slot = &s_cc.card_slots[s_cc.active_card_count++];
        slot->ops = active[index].ops;
        slot->app_id = active[index].app_id;
        (void)_cc_mount_card_slot(slot, index);
    }
    _cc_update_card_section();
    _cc_refresh_cards();
}

static lv_obj_t *_cc_box(lv_obj_t *parent, int32_t height, bool horizontal)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_PCT(100), height);
    lv_obj_set_clickable(box, false);
    lv_obj_set_scrollable(box, false);
    lv_obj_set_flex_flow(box, horizontal ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(box, CC_ROW_GAP, 0);
    return box;
}

static lv_obj_t *_cc_label(lv_obj_t *parent, app_theme_font_id_t font, uint32_t color,
                           const char *text)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, app_manager_get_font(font), 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *_cc_button(lv_obj_t *parent)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
    lv_obj_set_press_lock(button, false);
    lv_obj_set_scrollable(button, false);
    lv_obj_set_style_radius(button, 20, 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(APP_THEME_COLOR_PLUME), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(APP_THEME_COLOR_PLUME_HI), LV_STATE_PRESSED);
    return button;
}

static void _cc_tile(lv_obj_t *parent, cc_radio_t *radio, const char *title,
                     uint32_t image_id, const char *fallback)
{
    lv_obj_t *button = _cc_button(parent);
    radio->button = button;
    lv_obj_set_flex_flow(button, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(button, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(button, 16, 0);
    lv_obj_set_style_pad_row(button, 4, 0);
    lv_obj_add_event_cb(button, _cc_radio_event, LV_EVENT_ALL, radio);

    lv_obj_t *heading = _cc_box(button, LV_SIZE_CONTENT, true);
    radio->icon = _cc_icon(heading, image_id, 24, fallback);
    _cc_label(heading, APP_THEME_FONT_BODY, APP_THEME_COLOR_INK, title);
    radio->label = _cc_label(button, APP_THEME_FONT_SMALL, APP_THEME_COLOR_INK_SOFT, "");
    lv_obj_set_width(radio->label, LV_PCT(100));
    lv_obj_set_height(radio->label, lv_font_get_line_height(app_manager_get_font(APP_THEME_FONT_SMALL)));
    lv_label_set_long_mode(radio->label, LV_LABEL_LONG_DOT);
}

static void _cc_build_radios(lv_obj_t *page)
{
    const bool wifi = s_cc.ops.get_wifi != NULL && s_cc.ops.set_wifi != NULL;
    const bool bluetooth = s_cc.ops.get_bluetooth != NULL && s_cc.ops.set_bluetooth != NULL;
    if (!wifi && !bluetooth)
    {
        return;
    }
    lv_obj_t *row = _cc_box(page, CC_TILE_HEIGHT, true);
    if (wifi)
    {
        _cc_tile(row, &s_cc.wifi, "Wi-Fi", APP_MANAGER_IMAGE_UI_WIFI, LV_SYMBOL_WIFI);
    }
    if (bluetooth)
    {
        _cc_tile(row, &s_cc.bluetooth, "蓝牙", APP_MANAGER_IMAGE_UI_BLUETOOTH, LV_SYMBOL_BLUETOOTH);
    }
}

static lv_obj_t *_cc_track(lv_obj_t *parent, uint32_t accent, lv_event_cb_t callback)
{
    lv_obj_t *slider = lv_slider_create(parent);
    lv_obj_remove_style_all(slider);
    lv_obj_set_size(slider, LV_PCT(100), CC_LEVEL_TRACK_H);
    lv_obj_set_ext_click_area(slider, 18);
    lv_slider_set_range(slider, 0, 100);
    lv_obj_set_style_bg_color(slider, lv_color_hex(APP_THEME_COLOR_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_hex(accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_hex(APP_THEME_COLOR_INK), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, 4, LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, 8, LV_PART_KNOB | LV_STATE_PRESSED);
    lv_obj_set_style_border_color(slider, lv_color_hex(APP_THEME_COLOR_VOID), LV_PART_KNOB);
    lv_obj_set_style_border_width(slider, 3, LV_PART_KNOB);
    lv_obj_set_style_bg_color(slider, lv_color_hex(APP_THEME_COLOR_INK_FAINT),
                              LV_PART_INDICATOR | LV_STATE_DISABLED);
    lv_obj_add_event_cb(slider, callback, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(slider, callback, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(slider, callback, LV_EVENT_PRESS_LOST, NULL);
    return slider;
}

static void _cc_level_row(lv_obj_t *page, bool sound)
{
    const uint32_t accent = sound ? APP_THEME_COLOR_AZURE : APP_THEME_COLOR_AMBER;
    lv_obj_t *row = _cc_box(page, CC_LEVEL_ROW_HEIGHT, false);
    lv_obj_set_style_pad_hor(row, 16, 0);
    lv_obj_set_style_pad_row(row, 8, 0);
    lv_obj_set_style_radius(row, 20, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(row, lv_color_hex(APP_THEME_COLOR_PLUME), LV_STATE_PRESSED);
    lv_obj_set_clickable(row, true);
    lv_obj_set_press_lock(row, false);
    lv_obj_add_event_cb(row, _cc_row_long_press, LV_EVENT_LONG_PRESSED,
                        (void *)(sound ? APP_MANAGER_ID_SETTINGS_SOUND : APP_MANAGER_ID_SETTINGS_DISPLAY));
    lv_obj_t *header = _cc_box(row, 44, true);
    lv_obj_t *icon = _cc_icon(header, sound ? APP_MANAGER_IMAGE_UI_VOLUME :
                              APP_MANAGER_IMAGE_UI_BRIGHTNESS, 26,
                              sound ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_IMAGE);
    _cc_icon_color(icon, accent);
    lv_obj_t *title = _cc_label(header, APP_THEME_FONT_BODY, APP_THEME_COLOR_INK,
                                sound ? "音量" : "亮度");
    lv_obj_set_flex_grow(title, 1);
    lv_obj_t *value = _cc_label(header, APP_THEME_FONT_HEAD, APP_THEME_COLOR_INK, "");
    lv_obj_set_width(value, CC_VALUE_LABEL_W);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    if (sound)
    {
        s_cc.volume_label = value;
        s_cc.volume_slider = _cc_track(row, accent, _cc_volume_event);
    }
    else
    {
        s_cc.brightness_label = value;
        s_cc.brightness_slider = _cc_track(row, accent, _cc_brightness_event);
    }
}

static lv_obj_t *_cc_action(lv_obj_t *parent, const char *title, uint32_t image_id,
                            const char *fallback, lv_event_cb_t callback)
{
    lv_obj_t *button = _cc_button(parent);
    lv_obj_set_flex_flow(button, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(button, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(button, 4, 0);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    _cc_icon_color(_cc_icon(button, image_id, 22, fallback), APP_THEME_COLOR_INK_SOFT);
    return _cc_label(button, APP_THEME_FONT_SMALL, APP_THEME_COLOR_INK, title);
}

static void _cc_build_actions(lv_obj_t *page)
{
    lv_obj_t *row = _cc_box(page, CC_ACTION_HEIGHT, true);
    if (s_cc.ops.get_mute != NULL && s_cc.ops.set_mute != NULL)
    {
        s_cc.mute_label = _cc_action(row, "静音", 0, LV_SYMBOL_MUTE, _cc_mute_event);
        lv_obj_t *mute = lv_obj_get_parent(s_cc.mute_label);
        lv_obj_set_style_bg_color(mute, lv_color_hex(APP_THEME_COLOR_AZURE_TINT), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(mute, lv_color_hex(APP_THEME_COLOR_AZURE), LV_STATE_CHECKED);
        lv_obj_set_style_border_width(mute, 1, LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(mute, lv_color_hex(APP_THEME_COLOR_PLUME_HI),
                                  LV_STATE_CHECKED | LV_STATE_PRESSED);
    }
    _cc_action(row, "熄屏", APP_MANAGER_IMAGE_UI_POWER, LV_SYMBOL_POWER, _cc_screen_off_event);
    if (app_manager_pm_is_standby_supported())
    {
        _cc_action(row, "待机", APP_MANAGER_IMAGE_UI_STANDBY, LV_SYMBOL_PAUSE, _cc_standby_event);
    }
}

static void _cc_build_page(void)
{
    const int32_t height = s_cc.height - CC_CONTENT_INSET - CC_DISMISS_STRIP_H;
    lv_obj_t *panel = lv_obj_create(s_cc.sheet);
    s_cc.panel = panel;
    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, CC_CONTENT_INSET, CC_CONTENT_INSET);
    lv_obj_set_size(panel, s_cc.width - 2 * CC_CONTENT_INSET, height);
    lv_obj_set_scroll_elastic(panel, false);
    lv_obj_set_scroll_chain(panel, false);
    lv_obj_add_event_cb(panel, _cc_scroll_end, LV_EVENT_SCROLL_END, NULL);

    lv_obj_t *page = _cc_box(panel, LV_SIZE_CONTENT, false);
    const bool tall = height - CC_CONTROL_HEIGHT >= 32;
    lv_obj_set_style_pad_hor(page, 8, 0);
    lv_obj_set_style_pad_ver(page, tall ? 8 : 0, 0);
    lv_obj_set_style_pad_row(page, tall ? 12 : CC_ROW_GAP, 0);
    lv_obj_t *header = _cc_box(page, CC_HEADER_HEIGHT, true);
    lv_obj_set_style_pad_hor(header, 8, 0);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    s_cc.clock_label = _cc_label(header, APP_THEME_FONT_BIGL, APP_THEME_COLOR_INK, "");
    s_cc.date_label = _cc_label(header, APP_THEME_FONT_SMALL, APP_THEME_COLOR_INK_SOFT, "");
    _cc_build_radios(page);
    _cc_level_row(page, false);
    if (s_cc.ops.get_volume != NULL && s_cc.ops.set_volume != NULL)
    {
        _cc_level_row(page, true);
    }
    _cc_build_actions(page);
    s_cc.card_section = _cc_box(page, LV_SIZE_CONTENT, false);
    lv_obj_set_style_pad_ver(s_cc.card_section, 8, 0);
    lv_obj_set_hidden(s_cc.card_section, true);
    s_cc.cards = _cc_box(s_cc.card_section, LV_SIZE_CONTENT, false);
    lv_obj_set_style_pad_row(s_cc.cards, 12, 0);
}

static void _cc_build_strip(void)
{
    lv_obj_t *strip = _cc_box(s_cc.sheet, CC_DISMISS_STRIP_H, false);
    lv_obj_set_pos(strip, 0, s_cc.height - CC_DISMISS_STRIP_H);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(strip, 8, 0);
    lv_obj_set_clickable(strip, true);
    lv_obj_set_press_lock(strip, true);
    lv_obj_set_scroll_chain(strip, false);
    lv_obj_set_style_bg_color(strip, lv_color_hex(APP_THEME_COLOR_PLUME), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(strip, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(strip, _cc_dismiss_strip_event, LV_EVENT_ALL, NULL);
    s_cc.activity_label = _cc_label(strip, APP_THEME_FONT_SMALL, APP_THEME_COLOR_AZURE, "");
    lv_obj_t *grip = lv_obj_create(strip);
    lv_obj_remove_style_all(grip);
    lv_obj_set_size(grip, 48, 4);
    lv_obj_set_style_radius(grip, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(grip, lv_color_hex(APP_THEME_COLOR_INK_FAINT), 0);
    lv_obj_set_style_bg_opa(grip, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(grip, false);
    lv_obj_set_clickable(grip, false);
}

static void _cc_build(void)
{
    s_cc.sheet = lv_obj_create(s_cc.root);
    lv_obj_remove_style_all(s_cc.sheet);
    lv_obj_set_size(s_cc.sheet, s_cc.width, s_cc.height);
    lv_obj_set_style_bg_color(s_cc.sheet, lv_color_hex(APP_THEME_COLOR_VOID), 0);
    lv_obj_set_style_bg_opa(s_cc.sheet, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(s_cc.sheet, false);
    lv_obj_set_press_lock(s_cc.sheet, false);
    lv_obj_add_event_cb(s_cc.sheet, _cc_sheet_event, LV_EVENT_CLICKED, NULL);
    _cc_build_page();
    _cc_build_strip();

    s_cc.input_shield = lv_obj_create(s_cc.root);
    lv_obj_remove_style_all(s_cc.input_shield);
    lv_obj_set_size(s_cc.input_shield, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(s_cc.input_shield, false);
    lv_obj_set_hidden(s_cc.input_shield, true);
}

static void _cc_open_completed(lv_anim_t *animation)
{
    (void)animation;
    if (s_cc.state == CC_STATE_ENTERING)
    {
        _cc_set_state(CC_STATE_VISIBLE);
    }
}

/* Pull-down entry: the surface is on screen and interactive only after the
 * slide-in settles, which keeps a stray tap from hitting a radio tile while the
 * card is still moving. */
static void _cc_open(void)
{
    if (!s_cc.built)
    {
        _cc_build();
        s_cc.built = true;
    }
    if (s_cc.poll_timer != NULL)
    {
        lv_timer_resume(s_cc.poll_timer);
    }
    _cc_reset_gesture();
    s_cc.brightness_dragging = false;
    s_cc.volume_dragging = false;
    s_cc.volume_attempt_failed = false;
    /* The stored level is unknown after a fresh open, so the first settle must
     * always be written rather than assumed. */
    s_cc.volume_persisted_valid = false;
    /* A stale window from the previous session must not swallow the first
     * step of the first drag after reopening. */
    s_cc.volume_apply_at = lv_tick_get() - CC_VOLUME_APPLY_MS;
    _cc_refresh_values();
    _cc_sync_cards();
    _cc_anim_stop();
    _cc_anim_apply(0);
    if (s_cc.panel != NULL)
    {
        lv_obj_set_hidden(s_cc.panel, false);
        lv_obj_scroll_to_y(s_cc.panel, 0, LV_ANIM_OFF);
        _cc_update_card_section();
    }
    lv_obj_set_hidden(s_cc.root, false);
    _cc_set_state(CC_STATE_ENTERING);
    _cc_refresh_band();
    _cc_anim_start(0, CC_ANIM_PROGRESS_MAX, lv_anim_path_ease_out,
                   _cc_open_completed);
}

static bool _cc_band_ready(void)
{
    return s_cc.initialized && s_cc.policy_enabled &&
           s_cc.state == CC_STATE_HIDDEN &&
           !app_manager_is_transitioning() &&
           app_manager_lifecycle_screen_mutation_allowed();
}

static bool _cc_band_accepting_input(void)
{
    /* The band stays clickable behind an opaque system surface so a stale
     * hidden/clickable flag cannot outlive that surface. Input ownership is
     * decided here, when the press actually arrives. */
    return _cc_band_ready() &&
           !app_manager_task_switcher_is_visible();
}

static void _cc_refresh_band(void)
{
    if (s_cc.band == NULL)
    {
        return;
    }
    const bool ready = _cc_band_ready();
    lv_obj_set_hidden(s_cc.band, !ready);
    lv_obj_set_clickable(s_cc.band, ready);
}

static void _cc_band_event(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    lv_indev_t *indev = lv_event_get_indev(event);
    if (code == LV_EVENT_PRESSED)
    {
        if (!_cc_band_accepting_input())
        {
            s_cc.band_armed = false;
            return;
        }
        lv_point_t point;
        lv_indev_get_point(indev, &point);
        s_cc.press_y = point.y;
        s_cc.band_armed = false;
    }
    else if (code == LV_EVENT_PRESSING)
    {
        lv_point_t point;
        lv_indev_get_point(indev, &point);
        s_cc.band_armed = (point.y - s_cc.press_y) >= CC_BAND_TRIGGER_PX;
    }
    else if (code == LV_EVENT_RELEASED)
    {
        if (s_cc.band_armed)
        {
            s_cc.band_armed = false;
            if (_cc_band_accepting_input())
            {
                (void)app_manager_navigation_submit_system_op(
                    APP_MANAGER_NAV_SYSTEM_CONTROL_CENTER_SHOW, NULL, NULL);
            }
        }
    }
    else if (code == LV_EVENT_PRESS_LOST || code == LV_EVENT_INDEV_RESET)
    {
        s_cc.band_armed = false;
    }
}

void app_manager_control_center_set_ops(
    const app_manager_control_center_ops_t *ops)
{
    if (ops != NULL)
    {
        s_cc.ops = *ops;
    }
    else
    {
        memset(&s_cc.ops, 0, sizeof(s_cc.ops));
    }
}

static lv_obj_t *_cc_create_band(lv_obj_t *system_layer)
{
    lv_obj_t *band = lv_obj_create(system_layer);
    if (band == NULL)
    {
        return NULL;
    }
    lv_obj_remove_style_all(band);
    const int32_t edge_width = app_manager_back_gesture_edge_width();
    const int32_t left_inset = edge_width > CC_BAND_CONTROL_RESERVE_PX ?
                               edge_width : CC_BAND_CONTROL_RESERVE_PX;
    const int32_t band_width = s_cc.width - left_inset -
                               CC_BAND_CONTROL_RESERVE_PX;
    if (band_width <= 0)
    {
        lv_obj_delete(band);
        return NULL;
    }
    lv_obj_set_pos(band, left_inset, 0);
    lv_obj_set_size(band, band_width, CC_BAND_HEIGHT);
    lv_obj_set_press_lock(band, true);
    lv_obj_set_ignore_layout(band, true);
    lv_obj_set_floating(band, true);
    lv_obj_set_hidden(band, true);
    lv_obj_set_clickable(band, false);
    lv_obj_set_scrollable(band, false);
    lv_obj_set_scroll_elastic(band, false);
    lv_obj_set_scroll_momentum(band, false);
    lv_obj_set_scroll_chain(band, false);
    lv_obj_set_event_bubble(band, false);
    lv_obj_set_gesture_bubble(band, false);
    if (lv_obj_add_event_cb(band, _cc_band_event, LV_EVENT_ALL, NULL) == NULL)
    {
        lv_obj_delete(band);
        return NULL;
    }
    return band;
}

esp_err_t app_manager_control_center_init(void *display, void *touch)
{
    if (s_cc.initialized)
    {
        return ESP_OK;
    }
#ifndef HOST_TEST
    if (!app_manager_mailbox_is_worker())
    {
        return ESP_ERR_INVALID_STATE;
    }
#endif
    if (display == NULL || touch == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    lv_display_t *disp = (lv_display_t *)display;
    lv_obj_t *system_layer = lv_display_get_layer_sys(disp);
    if (system_layer == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    const bool saved_enabled =
        atomic_load_explicit(&s_preinit_policy_configured,
                             memory_order_acquire) ?
        atomic_load_explicit(&s_preinit_policy_enabled,
                             memory_order_acquire) : true;
    app_manager_control_center_ops_t saved_ops = s_cc.ops;
    memset(&s_cc, 0, sizeof(s_cc));
    s_cc.ops = saved_ops;
    s_cc.policy_enabled = saved_enabled;
    atomic_store_explicit(&s_policy_published, saved_enabled,
                          memory_order_release);
    s_cc.touch = touch;
    s_cc.brightness_commit_at = lv_tick_get() - CC_POLL_MS;
    s_cc.width = lv_display_get_horizontal_resolution(disp);
    s_cc.height = lv_display_get_vertical_resolution(disp);
    if (s_cc.width <= 0 || s_cc.height <= 0)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (lv_indev_add_event_cb((lv_indev_t *)touch, _cc_touch_event,
                              LV_EVENT_ALL, NULL) == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    s_cc.band = _cc_create_band(system_layer);
    if (s_cc.band == NULL)
    {
        lv_indev_remove_event_cb_with_user_data((lv_indev_t *)touch,
                                                _cc_touch_event, NULL);
        return ESP_ERR_NO_MEM;
    }

    s_cc.root = lv_obj_create(system_layer);
    if (s_cc.root == NULL)
    {
        lv_obj_delete(s_cc.band);
        s_cc.band = NULL;
        lv_indev_remove_event_cb_with_user_data((lv_indev_t *)touch,
                                                _cc_touch_event, NULL);
        return ESP_ERR_NO_MEM;
    }
    lv_obj_remove_style_all(s_cc.root);
    lv_obj_set_size(s_cc.root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_ignore_layout(s_cc.root, true);
    lv_obj_set_floating(s_cc.root, true);
    lv_obj_set_hidden(s_cc.root, true);
    lv_obj_set_style_bg_color(s_cc.root, lv_color_hex(APP_THEME_COLOR_SCRIM), 0);
    lv_obj_set_style_bg_opa(s_cc.root, CC_SCRIM_OPA, 0);
    lv_obj_set_scrollable(s_cc.root, false);

    /* Contents are built lazily on first show: app_manager_get_image() only
     * resolves after app_manager_init() reaches APP_ADAPTER_READY. */
    s_cc.poll_timer = lv_timer_create(_cc_poll_cb, CC_POLL_MS, NULL);
    s_cc.initialized = true;
    if (s_cc.poll_timer != NULL)
    {
        lv_timer_pause(s_cc.poll_timer);
    }
    atomic_store_explicit(&s_cc_published, true, memory_order_release);
    _cc_refresh_band();
    return ESP_OK;
}

esp_err_t app_manager_control_center_deinit(void)
{
    if (!s_cc.initialized)
    {
        return ESP_OK;
    }
    if (s_cc.touch != NULL)
    {
        lv_indev_remove_event_cb_with_user_data((lv_indev_t *)s_cc.touch,
                                                _cc_touch_event, NULL);
    }
    if (s_cc.poll_timer != NULL)
    {
        lv_timer_delete(s_cc.poll_timer);
        s_cc.poll_timer = NULL;
    }
    _cc_anim_stop();
    _cc_clear_cards();
    if (s_cc.root != NULL && lv_obj_is_valid(s_cc.root))
    {
        lv_obj_delete(s_cc.root);
    }
    if (s_cc.band != NULL && lv_obj_is_valid(s_cc.band))
    {
        lv_obj_delete(s_cc.band);
    }
    app_manager_control_center_ops_t ops = s_cc.ops;
    atomic_store_explicit(&s_cc_published, false, memory_order_release);
    atomic_store_explicit(&s_policy_published, false, memory_order_release);
    atomic_store_explicit(&s_visible_published, false, memory_order_release);
    memset(&s_cc, 0, sizeof(s_cc));
    s_cc.ops = ops;
    atomic_store_explicit(&s_preinit_policy_configured, false,
                          memory_order_release);
    return ESP_OK;
}

esp_err_t app_manager_control_center_show(void)
{
    if (!s_cc.initialized || s_cc.root == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (_cc_surface_visible())
    {
        _cc_close_animated();
        return ESP_OK;
    }
    /* Also covers a re-open while the slide-out is still running: the entry
     * resets progress from the top and cancels the pending close. */
    _cc_open();
    return ESP_OK;
}

esp_err_t app_manager_control_center_hide(void)
{
    if (!s_cc.initialized)
    {
        return ESP_OK;
    }
    _cc_close_now();
    return ESP_OK;
}

void app_manager_control_center_navigation_begin(void)
{
    if (!s_cc.initialized)
    {
        return;
    }
    s_cc.band_armed = false;
    _cc_close_now();
}

bool app_manager_control_center_is_visible(void)
{
    return atomic_load_explicit(&s_cc_published, memory_order_acquire) &&
           atomic_load_explicit(&s_visible_published, memory_order_acquire);
}

const char *app_manager_control_center_card_identity(const lv_obj_t *host)
{
    if (host == NULL)
    {
        return NULL;
    }
    for (size_t index = 0U; index < s_cc.active_card_count; ++index)
    {
        const cc_card_slot_t *slot = &s_cc.card_slots[index];
        if (slot->mounted && slot->host == host)
        {
            return slot->app_id;
        }
    }
    return NULL;
}

void app_manager_control_center_screen_suspend(void)
{
    if (!s_cc.initialized || !app_manager_mailbox_is_worker())
    {
        return;
    }
    _cc_close_now();
}

void app_manager_control_center_screen_resume(void)
{
    _cc_refresh_band();
}

static esp_err_t _cc_set_enabled_on_ui(void *context)
{
    if (!s_cc.initialized || context == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    const bool enabled = *(const bool *)context;
    s_cc.policy_enabled = enabled;
    atomic_store_explicit(&s_policy_published, enabled, memory_order_release);
    if (!enabled)
    {
        _cc_close_now();
    }
    _cc_refresh_band();
    return ESP_OK;
}

esp_err_t app_manager_control_center_set_enabled(bool enabled)
{
    if (app_manager_mailbox_is_worker())
    {
        if (!s_cc.initialized)
        {
            atomic_store(&s_preinit_policy_enabled, enabled);
            atomic_store(&s_preinit_policy_configured, true);
            return ESP_OK;
        }
        return _cc_set_enabled_on_ui(&enabled);
    }
    const esp_err_t result = app_manager_ui_call(_cc_set_enabled_on_ui,
        &enabled, UINT32_MAX);
    if (result == ESP_ERR_INVALID_STATE)
    {
        /* Before init or during teardown: retain for the next init. */
        atomic_store(&s_preinit_policy_enabled, enabled);
        atomic_store(&s_preinit_policy_configured, true);
        return ESP_OK;
    }
    return result;
}

bool app_manager_control_center_is_enabled(void)
{
    return atomic_load_explicit(&s_cc_published, memory_order_acquire) &&
           atomic_load_explicit(&s_policy_published, memory_order_acquire);
}
