#include "app_manager_control_detail.h"

#include "app_manager.h"
#include "app_manager_back_gesture.h"
#include "app_manager_display.h"
#include "app_manager_control_center.h"
#include "app_manager_display_geometry.h"
#include "app_manager_keymap.h"
#include "app_manager_navigation.h"
#include "app_theme_colors.h"

#include <string.h>

#define DETAIL_VOLUME_PREVIEW_MS 60U
#define DETAIL_READBACK_MS 200U
#define DETAIL_IDLE_HINT "短拖微调 · 长拖快调"

typedef enum
{
    DETAIL_IDLE,
    DETAIL_PENDING,
    DETAIL_HORIZONTAL,
    DETAIL_VERTICAL
} detail_drag_t;

typedef struct control_detail
{
    app_control_detail_t task;
    const app_manager_control_center_ops_t *ops;
    lv_obj_t *root;
    lv_obj_t *value;
    lv_obj_t *hint;
    lv_obj_t *mute_notice;
    lv_obj_t *pad;
    lv_obj_t *bar;
    lv_obj_t *mode;
    lv_timer_t *timer;
    detail_drag_t drag;
    lv_point_t origin;
    lv_area_t area;
    uint32_t preview_at;
    uint32_t revision;
    uint8_t start;
    uint8_t displayed;
    /* Keep raw brightness so cancelling never rounds the previous hardware value. */
    uint8_t raw;
    uint8_t applied;
    bool available;
    bool waiting;
    bool muted;
} control_detail_t;

static control_detail_t s_detail;

/* A cancelled preview may outlive the sheet if the audio path went offline.
 * Keep only values, never a reference to the old widgets or bridge. */
static struct
{
    uint32_t revision;
    uint8_t original;
    uint8_t preview;
    uint8_t attempted;
    bool pending;
} s_volume_undo;

bool app_manager_control_center_has_detail(void)
{
    return s_detail.root != NULL;
}

static lv_obj_t *_detail_label(lv_obj_t *parent, const char *text,
                               app_theme_font_id_t font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, app_manager_get_font(font), 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, text);
    lv_obj_set_clickable(label, false);
    return label;
}

static lv_obj_t *_detail_button(lv_obj_t *parent, int32_t width, int32_t height)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button, width, height);
    lv_obj_set_scrollable(button, false);
    lv_obj_set_style_bg_color(button, lv_color_hex(APP_THEME_COLOR_PLUME), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(APP_THEME_COLOR_PLUME_HI), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(button, 20, 0);
    return button;
}

static void _detail_hint(const char *text, bool error)
{
    if (strcmp(lv_label_get_text(s_detail.hint), text) != 0)
    {
        lv_label_set_text(s_detail.hint, text);
        lv_obj_set_style_text_color(s_detail.hint, lv_color_hex(error ?
                APP_THEME_COLOR_CORAL : APP_THEME_COLOR_INK_SOFT), 0);
    }
}

static void _detail_back(lv_event_t *event)
{
    (void)event;
    if (app_manager_navigation_submit_system_op(APP_MANAGER_NAV_SYSTEM_BACK,
            NULL, NULL) != ESP_OK)
    {
        _detail_hint("系统繁忙，请重试", true);
    }
}

static uint8_t _detail_raw(uint8_t percent)
{
    if (s_detail.task == APP_CONTROL_DETAIL_VOLUME)
    {
        return percent;
    }
    const uint32_t span = UINT8_MAX - APP_MANAGER_SCREEN_BRIGHTNESS_MIN;
    return (uint8_t)(APP_MANAGER_SCREEN_BRIGHTNESS_MIN + (percent * span + 50U) / 100U);
}

static uint8_t _detail_percent(uint8_t raw)
{
    return s_detail.task == APP_CONTROL_DETAIL_VOLUME ? raw :
           app_manager_screen_brightness_percent(raw);
}

static void _detail_paint(uint8_t percent)
{
    if (s_detail.displayed != percent)
    {
        s_detail.displayed = percent;
        lv_label_set_text_fmt(s_detail.value, "%u%%", (unsigned)percent);
        lv_bar_set_value(s_detail.bar, percent, LV_ANIM_OFF);
    }
}

static bool _detail_preview(uint8_t raw)
{
    if (raw == s_detail.applied)
    {
        return true;
    }
    const esp_err_t result = s_detail.task == APP_CONTROL_DETAIL_VOLUME ?
                             app_manager_volume_edit(s_detail.ops, s_detail.revision, raw, false) :
                             app_manager_control_brightness_edit(s_detail.revision, raw, false);
    if (result == ESP_OK)
    {
        s_detail.applied = raw;
        s_detail.preview_at = lv_tick_get();
        return true;
    }
    return false;
}

static void _detail_save_undo(uint8_t attempted)
{
    s_volume_undo.revision = s_detail.revision;
    s_volume_undo.original = s_detail.raw;
    s_volume_undo.preview = s_detail.applied;
    s_volume_undo.attempted = attempted;
    s_volume_undo.pending = true;
}

bool app_manager_control_detail_recover_volume(const app_manager_control_center_ops_t *ops)
{
    if (ops == NULL)
    {
        s_volume_undo.pending = false;
    }
    if (!s_volume_undo.pending)
    {
        return true;
    }
    uint8_t current;
    uint32_t revision;
    if (app_manager_volume_read(ops, &current, &revision) != ESP_OK || current > 100U)
    {
        return false;
    }
    /* A rejected write can leave either the last preview or the attempted
     * level in the bridge. A subsequent user change always takes priority. */
    if (revision == s_volume_undo.revision && current != s_volume_undo.original &&
            (current == s_volume_undo.preview || current == s_volume_undo.attempted) &&
            app_manager_volume_edit(ops, revision, s_volume_undo.original, false) != ESP_OK)
    {
        return false;
    }
    s_volume_undo.pending = false;
    return true;
}

static void _detail_restore_preview(void)
{
    if (s_detail.drag == DETAIL_IDLE)
    {
        return;
    }
    s_detail.drag = DETAIL_IDLE;
    const bool restored = _detail_preview(s_detail.raw);
    if (!restored && s_detail.task == APP_CONTROL_DETAIL_VOLUME)
    {
        _detail_save_undo(s_detail.applied);
    }
    _detail_paint(_detail_percent(restored ? s_detail.raw : s_detail.applied));
    lv_label_set_text(s_detail.mode, "左右滑动");
    _detail_hint(restored ? "已取消 · 数值未变" : "恢复失败，请重试", !restored);
}

static void _detail_disable(const char *hint, bool error)
{
    s_detail.drag = DETAIL_IDLE;
    s_detail.available = false;
    s_detail.waiting = false;
    s_detail.displayed = UINT8_MAX;
    lv_label_set_text(s_detail.value, "--");
    lv_label_set_text(s_detail.mode, "左右滑动");
    lv_bar_set_value(s_detail.bar, 0, LV_ANIM_OFF);
    lv_obj_add_state(s_detail.pad, LV_STATE_DISABLED);
    _detail_hint(hint, error);
}

/* Audio readback includes our transient preview. PM readback is the last
 * committed value, and may lag a release while the storage worker runs. */
static bool _detail_sync(void)
{
    uint8_t current = 0U;
    const bool sound = s_detail.task == APP_CONTROL_DETAIL_VOLUME;
    bool external = false;
    if (sound)
    {
        uint32_t revision;
        if (!app_manager_control_detail_recover_volume(s_detail.ops) ||
                app_manager_volume_read(s_detail.ops, &current, &revision) != ESP_OK || current > 100U)
        {
            if (s_detail.drag != DETAIL_IDLE && s_detail.applied != s_detail.raw)
            {
                _detail_save_undo(s_detail.applied);
            }
            _detail_disable("音频不可用", true);
            return false;
        }
        external = revision != s_detail.revision;
        s_detail.revision = revision;
    }
    else
    {
        app_manager_brightness_t snapshot;
        if (app_manager_control_brightness_read(&snapshot) != ESP_OK)
        {
            _detail_disable("亮度不可用", true);
            return false;
        }
        external = snapshot.revision != s_detail.revision;
        if (snapshot.pending)
        {
            /* Only our own in-flight release is a valid base for a second drag. */
            if (!external && s_detail.waiting)
            {
                return true;
            }
            _detail_disable("正在同步亮度", false);
            return false;
        }
        s_detail.revision = snapshot.revision;
        current = snapshot.raw;
    }
    if (!external && s_detail.available && current == (sound ? s_detail.applied : s_detail.raw))
    {
        s_detail.waiting = false;
        return true;
    }

    /* An external change wins even if it arrives between PRESSING and RELEASED.
     * Do not restore the pre-drag value over the new setting. */
    const bool interrupted = s_detail.drag != DETAIL_IDLE;
    if (interrupted && !sound && !external)
    {
        (void)_detail_preview(current);
    }
    s_detail.drag = DETAIL_IDLE;
    s_detail.applied = current;
    s_detail.raw = current;
    s_detail.available = true;
    lv_obj_remove_state(s_detail.pad, LV_STATE_DISABLED);
    _detail_paint(_detail_percent(current));
    lv_label_set_text(s_detail.mode, "左右滑动");
    const bool failed = s_detail.waiting && !external;
    _detail_hint(failed ? "已同步设备亮度，请重试" :
                 (interrupted ? "数值已更新" : DETAIL_IDLE_HINT), failed);
    s_detail.waiting = false;
    return !interrupted;
}

void app_manager_control_detail_cancel(void)
{
    /* An input reset can arrive before the next timer tick or release. */
    if (s_detail.drag != DETAIL_IDLE && _detail_sync())
    {
        _detail_restore_preview();
    }
}

static void _detail_failed_volume(uint8_t attempted, const char *hint)
{
    /* Always read back a failed attempt, even the first move when applied
     * still equals the pre-drag level. Never queue a second flash write. */
    _detail_save_undo(attempted);
    s_detail.drag = DETAIL_IDLE;
    s_detail.available = false;
    if (_detail_sync())
    {
        _detail_hint(hint, true);
    }
}

static void _detail_settle(uint8_t percent)
{
    if (percent == s_detail.start)
    {
        _detail_restore_preview();
        if (s_detail.applied == s_detail.raw)
        {
            _detail_hint(DETAIL_IDLE_HINT, false);
        }
        return;
    }
    s_detail.drag = DETAIL_IDLE;
    const uint8_t raw = _detail_raw(percent);
    const bool sound = s_detail.task == APP_CONTROL_DETAIL_VOLUME;
    esp_err_t result;
    if (sound)
    {
        result = app_manager_volume_edit(s_detail.ops, s_detail.revision, raw, true);
    }
    else
    {
        result = app_manager_control_brightness_edit(s_detail.revision, raw, true);
    }
    lv_label_set_text(s_detail.mode, "左右滑动");
    if (result == ESP_OK)
    {
        s_detail.raw = raw;
        s_detail.applied = raw;
        s_detail.waiting = !sound;
        _detail_paint(percent);
        _detail_hint(DETAIL_IDLE_HINT, false);
        return;
    }
    if (sound)
    {
        _detail_failed_volume(raw, "提交失败，请重新调节");
        return;
    }
    (void)_detail_preview(s_detail.raw);
    s_detail.available = false;
    if (_detail_sync())
    {
        _detail_hint("提交失败，请重新调节", true);
    }
}

/* Normalized relative displacement, with a continuous change of slope at
 * one quarter of the pad. Rounded integer arithmetic avoids float drift. */
static int32_t _detail_delta(int32_t travel, int32_t width)
{
    if (4 * travel <= width)
    {
        return (travel * 24 + width / 2) / width;
    }
    return 6 + ((4 * travel - width) * 35 + width / 2) / width;
}

static void _detail_drag(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESS_LOST || code == LV_EVENT_CANCEL ||
            code == LV_EVENT_INDEV_RESET)
    {
        app_manager_control_detail_cancel();
        return;
    }
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING && code != LV_EVENT_RELEASED)
    {
        return;
    }
    lv_indev_t *indev = lv_event_get_indev(event);
    if (indev == NULL || !_detail_sync())
    {
        return;
    }
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    if (code == LV_EVENT_PRESSED)
    {
        if (s_detail.drag != DETAIL_IDLE)
        {
            return;
        }
        s_detail.origin = point;
        lv_obj_get_coords(s_detail.pad, &s_detail.area);
        s_detail.start = _detail_percent(s_detail.raw);
        s_detail.drag = DETAIL_PENDING;
        s_detail.preview_at = lv_tick_get() - DETAIL_VOLUME_PREVIEW_MS;
        _detail_hint("松手保留 · 移出取消", false);
        return;
    }
    if (s_detail.drag == DETAIL_IDLE)
    {
        return;
    }
    const int32_t dx = point.x - s_detail.origin.x;
    const int32_t dy = point.y - s_detail.origin.y;
    const int32_t x = dx < 0 ? -dx : dx;
    const int32_t y = dy < 0 ? -dy : dy;
    const lv_area_t area = s_detail.area;
    const int32_t width = area.x2 - area.x1 + 1;
    const int32_t gate = (width * 17 + 999) / 1000;
    if (s_detail.drag == DETAIL_PENDING && (x >= gate || y >= gate))
    {
        s_detail.drag = x * 100 > y * 115 ? DETAIL_HORIZONTAL : DETAIL_VERTICAL;
    }
    if (s_detail.drag == DETAIL_PENDING)
    {
        if (code == LV_EVENT_RELEASED)
        {
            s_detail.drag = DETAIL_IDLE;
            _detail_hint(DETAIL_IDLE_HINT, false);
        }
        return;
    }
    if (s_detail.drag != DETAIL_HORIZONTAL || point.x < area.x1 || point.x > area.x2 ||
            point.y < area.y1 || point.y > area.y2)
    {
        if (code == LV_EVENT_RELEASED)
        {
            _detail_restore_preview();
        }
        else
        {
            const bool restored = _detail_preview(s_detail.raw);
            _detail_paint(restored ? s_detail.start : _detail_percent(s_detail.applied));
            lv_label_set_text(s_detail.mode, "松手取消");
        }
        return;
    }
    const int32_t travel = x > gate ? x - gate : 0;
    const int32_t change = _detail_delta(travel, width);
    const int32_t value = s_detail.start + (dx < 0 ? -change : change);
    const uint8_t percent = value < 0 ? 0U : (value > 100 ? 100U : (uint8_t)value);
    if (code == LV_EVENT_RELEASED)
    {
        _detail_settle(percent);
        return;
    }
    const char *mode = 4 * travel <= width ? "微调" : "快速调节";
    if (strcmp(lv_label_get_text(s_detail.mode), mode) != 0)
    {
        lv_label_set_text(s_detail.mode, mode);
    }
    _detail_paint(percent);
    if (s_detail.task != APP_CONTROL_DETAIL_VOLUME ||
            lv_tick_get() - s_detail.preview_at >= DETAIL_VOLUME_PREVIEW_MS)
    {
        const uint8_t raw = percent == s_detail.start ? s_detail.raw : _detail_raw(percent);
        if (!_detail_preview(raw))
        {
            if (s_detail.task == APP_CONTROL_DETAIL_VOLUME)
            {
                _detail_failed_volume(raw, "预览失败，请重试");
                return;
            }
            _detail_restore_preview();
            _detail_hint("预览失败，请重试", true);
        }
    }
}

static void _detail_refresh_mute(void)
{
    bool muted = false;
    uint8_t level = 0U;
    if ((s_detail.ops->get_volume != NULL &&
            (s_detail.ops->get_volume(&level) != ESP_OK || level > 100U)) ||
            s_detail.ops->get_mute(&muted) != ESP_OK)
    {
        lv_obj_add_state(s_detail.pad, LV_STATE_DISABLED);
        lv_label_set_text(s_detail.value, "不可用");
        s_detail.available = false;
        return;
    }
    if (!s_detail.available || muted != s_detail.muted)
    {
        s_detail.available = true;
        s_detail.muted = muted;
        lv_obj_remove_state(s_detail.pad, LV_STATE_DISABLED);
        lv_label_set_text(s_detail.value, muted ? "已静音" : "未静音");
        lv_label_set_text(s_detail.mode, muted ? "取消静音" : "开启静音");
        _detail_hint("保持当前音量", false);
    }
}

static void _detail_poll(lv_timer_t *timer)
{
    (void)timer;
    if (s_detail.task == APP_CONTROL_DETAIL_MUTE)
    {
        _detail_refresh_mute();
    }
    else
    {
        (void)_detail_sync();
        if (s_detail.mute_notice != NULL)
        {
            bool muted = false;
            const bool show = s_detail.available && s_detail.ops->get_mute(&muted) == ESP_OK && muted;
            if (show != s_detail.muted)
            {
                s_detail.muted = show;
                lv_obj_set_hidden(s_detail.mute_notice, !show);
                lv_obj_align(s_detail.value, LV_ALIGN_TOP_MID, 0, LV_PCT(show ? 12 : 15));
            }
        }
    }
}

static void _detail_confirm(lv_event_t *event)
{
    (void)event;
    if (s_detail.task == APP_CONTROL_DETAIL_MUTE)
    {
        const bool muted = s_detail.muted;
        _detail_refresh_mute();
        if (!s_detail.available || muted != s_detail.muted)
        {
            return;
        }
        const esp_err_t result = s_detail.ops->set_mute(!muted);
        _detail_refresh_mute();
        if (result != ESP_OK)
        {
            _detail_hint("切换失败，请重试", true);
        }
        return;
    }
    const esp_err_t result = s_detail.task == APP_CONTROL_DETAIL_OFF ?
                             app_manager_pm_request_screen_off() :
                             app_manager_pm_request_standby();
    if (result == ESP_OK)
    {
        (void)app_manager_control_center_hide();
    }
    else
    {
        _detail_hint("请求失败，请重试", true);
    }
}

static void _detail_build_level(int32_t width, int32_t height)
{
    const int32_t edge = app_manager_back_gesture_edge_width();
    const int32_t inset = edge > 20 ? edge + 4 : 24;
    const int32_t pad_width = width - 2 * inset;
    s_detail.value = _detail_label(s_detail.root, "--", APP_THEME_FONT_DISPLAY, APP_THEME_COLOR_INK);
    lv_obj_align(s_detail.value, LV_ALIGN_TOP_MID, 0, LV_PCT(15));
    lv_obj_t *pad = _detail_button(s_detail.root, pad_width, height * 43 / 100);
    s_detail.pad = pad;
    lv_obj_set_style_radius(pad, 28, 0);
    lv_obj_set_pos(pad, inset, height * 43 / 100);
    if (s_detail.task == APP_CONTROL_DETAIL_VOLUME && s_detail.ops->get_mute != NULL)
    {
        s_detail.mute_notice = _detail_label(s_detail.root, "已静音 · 解除后生效",
                                             APP_THEME_FONT_SMALL, APP_THEME_COLOR_AMBER);
        lv_obj_align(s_detail.mute_notice, LV_ALIGN_TOP_MID, 0, height * 43 / 100 - 28);
        lv_obj_set_hidden(s_detail.mute_notice, true);
    }
    lv_obj_set_press_lock(pad, true);
    lv_obj_set_scroll_chain(pad, false);
    lv_obj_set_gesture_bubble(pad, false);
    lv_obj_set_style_border_color(pad, lv_color_hex(APP_THEME_COLOR_AZURE), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(pad, 2, LV_STATE_PRESSED);
    lv_obj_add_event_cb(pad, _detail_drag, LV_EVENT_ALL, NULL);
    s_detail.mode = _detail_label(pad, "左右滑动", APP_THEME_FONT_HEAD, APP_THEME_COLOR_INK);
    lv_obj_align(s_detail.mode, LV_ALIGN_CENTER, 0, -24);
    for (unsigned i = 0; i < 2U; ++i)
    {
        lv_obj_t *arrow = lv_label_create(pad);
        lv_label_set_text(arrow, i == 0 ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_font(arrow, LV_FONT_DEFAULT, 0);
        lv_obj_set_style_text_color(arrow, lv_color_hex(APP_THEME_COLOR_AZURE), 0);
        lv_obj_set_clickable(arrow, false);
        lv_obj_align(arrow, i == 0 ? LV_ALIGN_LEFT_MID : LV_ALIGN_RIGHT_MID, i == 0 ? 24 : -24, -24);
    }

    lv_obj_t *bar = lv_bar_create(pad);
    s_detail.bar = bar;
    lv_obj_remove_style_all(bar);
    lv_obj_set_clickable(bar, false);
    lv_obj_set_scrollable(bar, false);
    lv_obj_set_size(bar, pad_width - 48, 16);
    lv_obj_align(bar, LV_ALIGN_CENTER, 0, 28);
    lv_bar_set_range(bar, 0, 100);
    lv_obj_set_style_bg_color(bar, lv_color_hex(APP_THEME_COLOR_TRACK), 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(APP_THEME_COLOR_AZURE), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
}

static void _detail_build_action(int32_t width, int32_t height)
{
    const bool standby = s_detail.task == APP_CONTROL_DETAIL_STANDBY;
    s_detail.value = _detail_label(s_detail.root, standby ? "进入待机" : "关闭屏幕",
                                   APP_THEME_FONT_HUGE, APP_THEME_COLOR_INK);
    lv_obj_align(s_detail.value, LV_ALIGN_CENTER, 0, -24);
    lv_obj_t *button = _detail_button(s_detail.root, width - 64, 72);
    s_detail.pad = button;
    lv_obj_set_pos(button, 32, height - 156);
    lv_obj_set_press_lock(button, false);
    lv_obj_set_style_bg_color(button, lv_color_hex(APP_THEME_COLOR_AZURE), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(APP_THEME_COLOR_AZURE_HI), LV_STATE_PRESSED);
    lv_obj_add_event_cb(button, _detail_confirm, LV_EVENT_CLICKED, NULL);
    s_detail.mode = _detail_label(button, standby ? "立即待机" : "立即熄屏",
                                  APP_THEME_FONT_HEAD, APP_THEME_COLOR_ON_ACCENT);
    lv_obj_center(s_detail.mode);
    if (s_detail.task == APP_CONTROL_DETAIL_MUTE)
    {
        lv_label_set_text(s_detail.mode, "静音");
    }
}

esp_err_t app_manager_control_detail_show(lv_obj_t *parent,
        const app_manager_control_center_ops_t *ops, app_control_detail_t task,
        int32_t width, int32_t height)
{
    static const char *const titles[] = {"音量", "亮度", "静音", "熄屏", "待机"};
    if (parent == NULL || ops == NULL || (unsigned)task >= sizeof(titles) / sizeof(titles[0]))
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_detail.root != NULL ||
            (task == APP_CONTROL_DETAIL_VOLUME && (ops->get_volume == NULL || ops->set_volume == NULL)) ||
            (task == APP_CONTROL_DETAIL_MUTE && (ops->get_mute == NULL || ops->set_mute == NULL)))
    {
        return ESP_ERR_INVALID_STATE;
    }
    lv_obj_t *root = lv_obj_create(parent);
    if (root == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    s_detail.root = root;
    s_detail.task = task;
    s_detail.ops = ops;
    s_detail.displayed = UINT8_MAX;
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, width, height);
    app_manager_display_safe_inset_t safe;
    app_manager_display_get_safe_inset(&safe);
    lv_obj_set_style_pad_left(root, safe.left, 0);
    lv_obj_set_style_pad_right(root, safe.right, 0);
    lv_obj_set_style_pad_top(root, safe.top, 0);
    lv_obj_set_style_pad_bottom(root, safe.bottom, 0);
    const int32_t inner_width = width - safe.left - safe.right;
    const int32_t inner_height = height - safe.top - safe.bottom;
    lv_obj_set_scrollable(root, false);
    lv_obj_set_clickable(root, true);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(APP_THEME_COLOR_VOID), 0);
    const bool level = task == APP_CONTROL_DETAIL_VOLUME || task == APP_CONTROL_DETAIL_BRIGHTNESS;
    lv_obj_t *title = _detail_label(root, titles[task], APP_THEME_FONT_HEAD, APP_THEME_COLOR_INK);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 20, 15);
    lv_obj_t *back = _detail_button(root, 76, 52);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -16, 8);
    lv_obj_set_press_lock(back, false);
    lv_obj_add_event_cb(back, _detail_back, LV_EVENT_CLICKED, NULL);
    const bool immediate = level || task == APP_CONTROL_DETAIL_MUTE;
    lv_obj_center(_detail_label(back, immediate ? "完成" : "取消",
                                APP_THEME_FONT_BODY, APP_THEME_COLOR_AZURE));
    s_detail.hint = _detail_label(root, "", APP_THEME_FONT_SMALL, APP_THEME_COLOR_INK_SOFT);
    lv_obj_align(s_detail.hint, LV_ALIGN_BOTTOM_MID, 0, 0 - (height * 7 / 100 - 12));
    if (level)
    {
        _detail_build_level(inner_width, inner_height);
    }
    else
    {
        _detail_build_action(inner_width, inner_height);
    }
    if (task != APP_CONTROL_DETAIL_OFF && task != APP_CONTROL_DETAIL_STANDBY)
    {
        _detail_poll(NULL);
        s_detail.timer = lv_timer_create(_detail_poll, DETAIL_READBACK_MS, NULL);
        if (s_detail.timer == NULL)
        {
            app_manager_control_detail_close();
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

void app_manager_control_detail_close(void)
{
    if (s_detail.root == NULL)
    {
        return;
    }
    if (s_detail.timer != NULL)
    {
        lv_timer_delete(s_detail.timer);
    }
    app_manager_control_detail_cancel();
    lv_obj_delete(s_detail.root);
    memset(&s_detail, 0, sizeof(s_detail));
}
