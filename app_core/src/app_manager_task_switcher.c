#define DBG_TAG "task_switcher"
#include "mt_log.h"

#include "app_manager.h"
#include "app_manager_control_center.h"
#include "app_manager_display_geometry.h"
#include "app_manager_lifecycle.h"
#include "app_manager_lifecycle_internal.h"
#include "app_manager_memory.h"
#include "app_manager_navigation.h"
#include "app_manager_task_switcher.h"
#include "app_theme_colors.h"

#ifndef HOST_TEST
    #include "app_manager_mailbox.h"
#endif

#include "esp_heap_caps.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define TS_HEADER_HEIGHT      56
#define TS_FOOTER_HEIGHT      64
#define TS_MARGIN             16
#define TS_GAP                8
#define TS_ICON_SIZE          52
#define TS_BUTTON_SIZE        52
#define TS_DRAG_SLOP          10
#define TS_SWIPE_CLOSE        64
#define TS_CONFIRM_MS         3000U
#define TS_MEMORY_WARN_PCT    85

typedef enum switcher_state
{
    TS_HIDDEN,
    TS_VISIBLE,
    TS_SWITCHING,
    TS_CLOSING,
    TS_CLEARING,
} switcher_state_t;

typedef struct switcher_meter
{
    lv_obj_t *bar;
    lv_obj_t *value;
    bool warning;
} switcher_meter_t;

typedef struct switcher_row
{
    const app_manager_recent_task_t *task;
    lv_obj_t *status;
} switcher_row_t;

typedef struct switcher_press
{
    lv_obj_t *target;
    lv_point_t start;
    bool moved;
    bool vertical;
    bool swipe;
    bool confirming;
} switcher_press_t;

typedef struct task_switcher
{
    switcher_state_t state;
    lv_obj_t *root;
    lv_obj_t *viewport;
    lv_obj_t *back_label;
    lv_obj_t *title;
    lv_obj_t *count;
    lv_obj_t *clear;
    lv_obj_t *clear_icon;
    lv_obj_t *clear_label;
    lv_obj_t *list;
    lv_obj_t *launcher;
    lv_obj_t *shield;
    lv_obj_t *progress;
    switcher_meter_t ram;
    switcher_meter_t psram;
    lv_timer_t *memory_timer;
    lv_timer_t *confirm_timer;
    lv_timer_t *action_timer;
    uint32_t confirm_start;
    switcher_press_t press;
    const char *pending_id;
    app_manager_recent_task_t tasks[APP_MANAGER_MAX_RECENT_TASKS];
    switcher_row_t rows[APP_MANAGER_MAX_RECENT_TASKS];
    size_t task_count;
} task_switcher_t;

static APP_MANAGER_EXT_BSS task_switcher_t s_switcher;
static atomic_bool s_visible_published;

static void _switcher_event(lv_event_t *event);

static void _switcher_passive(lv_obj_t *object)
{
    lv_obj_set_clickable(object, false);
    lv_obj_set_click_focusable(object, false);
    lv_obj_set_scrollable(object, false);
}

static void _switcher_fill(lv_obj_t *object, uint32_t color)
{
    lv_obj_set_style_bg_color(object, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, 0);
}

static lv_obj_t *_switcher_box(lv_obj_t *parent, int32_t height, lv_flex_flow_t flow)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    _switcher_passive(box);
    lv_obj_set_size(box, LV_PCT(100), height);
    lv_obj_set_flex_flow(box, flow);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return box;
}

static void _switcher_text(lv_obj_t *label, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, text);
}

static lv_obj_t *_switcher_label(lv_obj_t *parent, int32_t width, const lv_font_t *font,
                                 uint32_t color, const char *text)
{
    lv_obj_t *label = lv_label_create(parent);
    _switcher_passive(label);
    lv_obj_set_size(label, width, LV_SIZE_CONTENT);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    _switcher_text(label, font, color, text);
    return label;
}

static lv_obj_t *_switcher_button(lv_obj_t *parent, int32_t width, switcher_row_t *row)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button, width, TS_BUTTON_SIZE);
    lv_obj_set_scrollable(button, false);
    lv_obj_set_press_lock(button, false);
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    _switcher_fill(button, APP_THEME_COLOR_PLUME);
    lv_obj_set_style_bg_color(button, lv_color_hex(APP_THEME_COLOR_PLUME_HI), LV_STATE_PRESSED);
    lv_obj_add_event_cb(button, _switcher_event, LV_EVENT_ALL, row);
    return button;
}

static void _switcher_meter(lv_obj_t *parent, switcher_meter_t *meter, const char *name)
{
    lv_obj_t *line = _switcher_box(parent, LV_SIZE_CONTENT, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(line, TS_GAP, 0);
    const lv_font_t *font = app_manager_get_font(APP_THEME_FONT_SMALL);
    _switcher_label(line, 72, font, APP_THEME_COLOR_INK_SOFT, name);
    meter->bar = lv_bar_create(line);
    lv_obj_remove_style_all(meter->bar);
    _switcher_passive(meter->bar);
    lv_obj_set_size(meter->bar, 0, 6);
    lv_obj_set_flex_grow(meter->bar, 1);
    _switcher_fill(meter->bar, APP_THEME_COLOR_TRACK);
    lv_obj_set_style_radius(meter->bar, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_radius(meter->bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(meter->bar, lv_color_hex(APP_THEME_COLOR_AZURE), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(meter->bar, LV_OPA_COVER, LV_PART_INDICATOR);
    meter->value = _switcher_label(line, LV_SIZE_CONTENT, font, APP_THEME_COLOR_INK_SOFT, "--");
    lv_obj_set_style_min_width(meter->value, 124, 0);
    lv_obj_set_style_text_align(meter->value, LV_TEXT_ALIGN_RIGHT, 0);
}

static void _switcher_update_meter(switcher_meter_t *meter, size_t total, size_t available,
                                   bool megabytes)
{
    const size_t used = total > available ? total - available : 0U;
    const unsigned percent = total ? (unsigned)((uint64_t)used * 100U / total) : 0U;
    char text[40] = "--";
    if (total && megabytes)
    {
        const unsigned used_tenths = (unsigned)((uint64_t)used * 10U / 1048576U);
        const unsigned total_tenths = (unsigned)((uint64_t)total * 10U / 1048576U);
        snprintf(text, sizeof(text), "%u.%u/%u.%u MB", used_tenths / 10, used_tenths % 10,
                 total_tenths / 10, total_tenths % 10);
    }
    else if (total)
    {
        snprintf(text, sizeof(text), "%u/%u KB", (unsigned)(used / 1024U), (unsigned)(total / 1024U));
    }
    if (strcmp(text, lv_label_get_text(meter->value)) != 0)
    {
        lv_label_set_text(meter->value, text);
    }
    lv_bar_set_value(meter->bar, percent, LV_ANIM_OFF);
    const bool warning = percent >= TS_MEMORY_WARN_PCT;
    if (meter->warning != warning)
    {
        meter->warning = warning;
        const uint32_t color = warning ? APP_THEME_COLOR_AMBER : APP_THEME_COLOR_AZURE;
        lv_obj_set_style_bg_color(meter->bar, lv_color_hex(color), LV_PART_INDICATOR);
    }
}

static void _switcher_update_memory(lv_timer_t *timer)
{
    (void)timer;
    const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint32_t external = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    const size_t psram = heap_caps_get_total_size(external);
    size_t ram = heap_caps_get_total_size(internal);
#if CONFIG_SPIRAM
    if (psram && ram > CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL)
    {
        ram -= CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL;
    }
#endif
    _switcher_update_meter(&s_switcher.ram, ram, heap_caps_get_free_size(internal), false);
    lv_obj_set_hidden(lv_obj_get_parent(s_switcher.psram.bar), psram == 0U);
    if (psram)
    {
        _switcher_update_meter(&s_switcher.psram, psram, heap_caps_get_free_size(external), true);
    }
}

static void _switcher_build_header(void)
{
    lv_obj_t *header = _switcher_box(s_switcher.viewport, TS_HEADER_HEIGHT, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(header, TS_GAP, 0);
    s_switcher.title = _switcher_label(header, LV_SIZE_CONTENT, app_manager_get_font(APP_THEME_FONT_HEAD),
                                       APP_THEME_COLOR_INK, "最近任务");
    s_switcher.count = _switcher_label(header, 0, app_manager_get_font(APP_THEME_FONT_SMALL),
                                       APP_THEME_COLOR_AZURE, "");
    lv_obj_set_flex_grow(s_switcher.count, 1);
    s_switcher.clear = _switcher_button(header, TS_BUTTON_SIZE, NULL);
    s_switcher.clear_label = _switcher_label(s_switcher.clear, LV_SIZE_CONTENT,
        app_manager_get_font(APP_THEME_FONT_SMALL), APP_THEME_COLOR_CORAL, "确认清除");
    lv_obj_center(s_switcher.clear_label);
    s_switcher.clear_icon = app_manager_control_icon(s_switcher.clear,
        APP_MANAGER_IMAGE_UI_TRASH, 28, LV_SYMBOL_TRASH);
    lv_obj_center(s_switcher.clear_icon);
    lv_obj_t *done = _switcher_button(header, 68, NULL);
    s_switcher.back_label = _switcher_label(done, LV_SIZE_CONTENT, app_manager_get_font(APP_THEME_FONT_SMALL),
                                            APP_THEME_COLOR_AZURE, "完成");
    lv_obj_center(s_switcher.back_label);
}

static void _switcher_header(bool confirm)
{
    lv_label_set_text(s_switcher.back_label, confirm ? "取消" : "完成");
    lv_obj_set_hidden(s_switcher.clear_icon, confirm);
    lv_obj_set_hidden(s_switcher.clear_label, !confirm);
    lv_obj_set_hidden(s_switcher.title, confirm);
    lv_obj_set_style_text_align(s_switcher.count, confirm ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT, 0);
    if (s_switcher.task_count == 0U)
    {
        lv_label_set_text(s_switcher.count, "");
    }
    else
    {
        lv_label_set_text_fmt(s_switcher.count, confirm ? "%u 个任务" : "%u",
                              (unsigned)s_switcher.task_count);
    }
    lv_obj_set_hidden(s_switcher.clear, s_switcher.task_count == 0U);
    lv_obj_set_width(s_switcher.clear, confirm ? 104 : TS_BUTTON_SIZE);
    _switcher_fill(s_switcher.clear, confirm ? APP_THEME_COLOR_CORAL_TINT : APP_THEME_COLOR_PLUME);
}

static void _switcher_cancel_confirm(lv_timer_t *timer)
{
    (void)timer;
    if (s_switcher.confirm_timer != NULL)
    {
        lv_timer_delete(s_switcher.confirm_timer);
        s_switcher.confirm_timer = NULL;
        _switcher_header(false);
    }
}

static void _switcher_icon(lv_obj_t *parent, uint32_t icon_id)
{
    const lv_image_dsc_t *source = NULL;
    if (icon_id && app_manager_get_image(icon_id, &source) == ESP_OK && source != NULL)
    {
        lv_obj_t *image = lv_image_create(parent);
        _switcher_passive(image);
        lv_image_set_src(image, source);
        lv_obj_set_size(image, TS_ICON_SIZE, TS_ICON_SIZE);
        return;
    }
    lv_obj_t *fallback = _switcher_label(parent, TS_ICON_SIZE, LV_FONT_DEFAULT,
                                         APP_THEME_COLOR_INK_SOFT, LV_SYMBOL_IMAGE);
    lv_obj_set_style_text_align(fallback, LV_TEXT_ALIGN_CENTER, 0);
}

static void _switcher_status(const switcher_row_t *row, const char *warning)
{
    const app_manager_recent_task_t *task = row->task;
    const char *text = task->active ? "前台运行" : "后台运行";
    uint32_t color = task->active ? APP_THEME_COLOR_AZURE_HI : APP_THEME_COLOR_INK_SOFT;
    if (task->cleanup_pending)
    {
        text = "清理待重试";
        color = APP_THEME_COLOR_AMBER;
    }
    if (warning != NULL)
    {
        text = warning;
        color = APP_THEME_COLOR_CORAL;
    }
    _switcher_text(row->status, app_manager_get_font(APP_THEME_FONT_SMALL), color, text);
}

static void _switcher_add_row(size_t index, bool compact)
{
    const app_manager_recent_task_t *task = &s_switcher.tasks[index];
    switcher_row_t *row = &s_switcher.rows[index];
    row->task = task;
    lv_obj_t *button = _switcher_button(s_switcher.list, LV_PCT(100), row);
    lv_obj_set_press_lock(button, true);
    lv_obj_set_height(button, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(button, 20, 0);
    lv_obj_set_style_pad_hor(button, 12, 0);
    lv_obj_set_style_pad_ver(button, compact ? TS_GAP : 12, 0);
    lv_obj_set_style_pad_column(button, 12, 0);
    lv_obj_set_flex_flow(button, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(button, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (task->active)
    {
        _switcher_fill(button, APP_THEME_COLOR_AZURE_TINT);
    }
    _switcher_icon(button, task->icon_id);
    lv_obj_t *text = _switcher_box(button, LV_SIZE_CONTENT, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(text, 0);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_style_pad_row(text, compact ? 0 : 4, 0);
    _switcher_label(text, LV_PCT(100), app_manager_get_font(compact ? APP_THEME_FONT_BODY : APP_THEME_FONT_HEAD),
                    APP_THEME_COLOR_INK, task->display_name ? task->display_name : task->app_id);
    row->status = _switcher_label(text, LV_PCT(100), app_manager_get_font(APP_THEME_FONT_SMALL),
                                  APP_THEME_COLOR_INK_SOFT, "");
    _switcher_status(row, NULL);
    lv_obj_t *close = _switcher_button(button, TS_BUTTON_SIZE, row);
    _switcher_fill(close, APP_THEME_COLOR_PLUME_HI);
    lv_obj_set_style_bg_color(close, lv_color_hex(APP_THEME_COLOR_TRACK), LV_STATE_PRESSED);
    lv_obj_center(app_manager_control_icon(close, APP_MANAGER_IMAGE_UI_CLOSE, 28, LV_SYMBOL_CLOSE));
}

static void _switcher_empty(void)
{
    lv_obj_t *list = s_switcher.list;
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(list, 16, 0);
    _switcher_label(list, LV_SIZE_CONTENT, app_manager_get_font(APP_THEME_FONT_HEAD),
                    APP_THEME_COLOR_INK, "暂无最近任务");
    if (app_manager_builtin_has_app(APP_MANAGER_ID_MENU))
    {
        s_switcher.launcher = _switcher_button(list, 144, NULL);
        _switcher_fill(s_switcher.launcher, APP_THEME_COLOR_AZURE_TINT);
        lv_obj_center(_switcher_label(s_switcher.launcher, LV_SIZE_CONTENT,
                                      app_manager_get_font(APP_THEME_FONT_BODY),
                                      APP_THEME_COLOR_AZURE_HI, "全部应用"));
    }
}

static void _switcher_reset_list(void)
{
    lv_timer_pause(s_switcher.action_timer);
    s_switcher.pending_id = NULL;
    s_switcher.press = (switcher_press_t)
    {
        0
    };
    _switcher_cancel_confirm(NULL);
    s_switcher.launcher = NULL;
    s_switcher.task_count = 0;
    lv_obj_clean(s_switcher.list);
}

static void _switcher_rebuild(int32_t scroll)
{
    _switcher_reset_list();
    s_switcher.state = TS_VISIBLE;
    lv_obj_set_hidden(s_switcher.shield, true);
    app_manager_lifecycle_request_t request =
    {
        .tasks = s_switcher.tasks,
        .task_capacity = APP_MANAGER_MAX_RECENT_TASKS,
    };
    app_manager_lifecycle_recent_tasks_call(&request);
    s_switcher.task_count = request.tasks_filled;
    lv_label_set_text(s_switcher.title, "最近任务");
    _switcher_header(false);
    lv_obj_t *list = s_switcher.list;
    lv_obj_set_flex_grow(list, s_switcher.task_count == 0 ? 1 : 0);
    if (s_switcher.task_count == 0)
    {
        _switcher_empty();
    }
    else
    {
        lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        const bool compact = s_switcher.task_count >= 4U;
        lv_obj_set_style_pad_row(list, compact ? TS_GAP : 12, 0);
        for (size_t index = 0; index < s_switcher.task_count; ++index)
        {
            _switcher_add_row(index, compact);
        }
    }
    _switcher_update_memory(NULL);
    lv_obj_t *viewport = s_switcher.viewport;
    lv_obj_update_layout(viewport);
    lv_obj_scroll_to_y(viewport, scroll, LV_ANIM_OFF);
    const bool overflow = lv_obj_get_scroll_y(viewport) + lv_obj_get_scroll_bottom(viewport) > 0;
    lv_obj_set_scroll_dir(viewport, overflow ? LV_DIR_VER : LV_DIR_NONE);
    lv_obj_set_scrollable(viewport, overflow);
}

static void _switcher_hide(void)
{
    if (s_switcher.state == TS_HIDDEN)
    {
        return;
    }
    s_switcher.state = TS_HIDDEN;
    atomic_store_explicit(&s_visible_published, false, memory_order_release);
    lv_timer_pause(s_switcher.memory_timer);
    lv_obj_set_hidden(s_switcher.root, true);
    _switcher_reset_list();
}

static void _switcher_error(const char *app_id, const char *message)
{
    for (size_t index = 0; index < s_switcher.task_count; ++index)
    {
        if (s_switcher.tasks[index].app_id == app_id)
        {
            _switcher_status(&s_switcher.rows[index], message);
            return;
        }
    }
    lv_label_set_text(s_switcher.title, message);
}

static void _switcher_run_complete(esp_err_t result, void *context)
{
    if (result == ESP_OK)
    {
        return;
    }
    LOG_W("task switch failed: %s", esp_err_to_name(result));
    if (s_switcher.state == TS_SWITCHING)
    {
        s_switcher.state = TS_VISIBLE;
    }
    if (s_switcher.state == TS_HIDDEN && app_manager_task_switcher_show() != ESP_OK)
    {
        return;
    }
    _switcher_error(context, "切换失败");
}

static void _switcher_queue(switcher_state_t state, const char *app_id)
{
    s_switcher.state = state;
    s_switcher.pending_id = app_id;
    lv_timer_ready(s_switcher.action_timer);
    lv_timer_resume(s_switcher.action_timer);
}

static void _switcher_exit_complete(esp_err_t result, void *context)
{
    if (s_switcher.state != TS_CLOSING)
    {
        return;
    }
    _switcher_rebuild(lv_obj_get_scroll_y(s_switcher.viewport));
    if (result != ESP_OK)
    {
        _switcher_error(context, "关闭失败");
    }
}

void app_manager_task_switcher_clear_all_finished(esp_err_t result)
{
    if (result == ESP_OK)
    {
        _switcher_hide();
    }
    else if (s_switcher.state == TS_CLEARING)
    {
        _switcher_rebuild(lv_obj_get_scroll_y(s_switcher.viewport));
        _switcher_error(NULL, "清除失败");
    }
}

static void _switcher_clear(void)
{
    if (s_switcher.confirm_timer == NULL)
    {
        s_switcher.confirm_start = lv_tick_get();
        s_switcher.confirm_timer = lv_timer_create(_switcher_cancel_confirm, TS_CONFIRM_MS, NULL);
        if (s_switcher.confirm_timer != NULL)
        {
            _switcher_header(true);
        }
        return;
    }
    _switcher_cancel_confirm(NULL);
    if (lv_tick_get() - s_switcher.confirm_start >= TS_CONFIRM_MS)
    {
        return;
    }
    _switcher_queue(TS_CLEARING, NULL);
}

static void _switcher_dispatch(lv_timer_t *timer)
{
    lv_timer_pause(timer);
    const char *app_id = s_switcher.pending_id;
    s_switcher.pending_id = NULL;
    if (s_switcher.state == TS_SWITCHING && app_id == NULL)
    {
        _switcher_hide();
        return;
    }
    if (s_switcher.state == TS_CLEARING || s_switcher.state == TS_CLOSING)
    {
        lv_label_set_text(s_switcher.progress, s_switcher.state == TS_CLOSING ? "正在关闭…" : "正在清除…");
        lv_obj_set_hidden(s_switcher.shield, false);
    }
    if (s_switcher.state == TS_CLEARING)
    {
        esp_err_t result = app_manager_navigation_submit_system_op(
                               APP_MANAGER_NAV_SYSTEM_TASK_SWITCHER_CLEAR_ALL, NULL, NULL);
        if (result != ESP_OK)
        {
            app_manager_task_switcher_clear_all_finished(result);
        }
        return;
    }
    const app_manager_nav_request_t request =
    {
        .operation = s_switcher.state == TS_CLOSING ? APP_MANAGER_NAV_OP_EXIT : APP_MANAGER_NAV_OP_RUN,
        .app_id = app_id,
    };
    void *context = (void *)app_id;
    if (s_switcher.state == TS_CLOSING)
    {
        esp_err_t result = app_manager_navigation_submit_switcher_exit(&request,
            _switcher_exit_complete, context);
        if (result != ESP_OK)
        {
            _switcher_exit_complete(result, context);
        }
        return;
    }
    esp_err_t result = app_manager_navigate_async(&request, _switcher_run_complete, context);
    if (result != ESP_OK)
    {
        _switcher_run_complete(result, context);
    }
}

static void _switcher_track(lv_obj_t *target, switcher_row_t *row, lv_event_code_t code)
{
    switcher_press_t *press = &s_switcher.press;
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL || press->target != target)
    {
        return;
    }
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    const int32_t left = press->start.x - point.x;
    const int32_t dy = point.y - press->start.y;
    if (left * left + dy * dy > TS_DRAG_SLOP * TS_DRAG_SLOP)
    {
        press->moved = true;
    }
    if (row == NULL || lv_obj_get_parent(target) != s_switcher.list || press->confirming)
    {
        return;
    }
    if (lv_indev_get_scroll_obj(indev) != NULL || (press->moved && dy * dy > left * left) ||
            dy > TS_SWIPE_CLOSE / 2 || dy < -TS_SWIPE_CLOSE / 2)
    {
        press->vertical = true;
    }
    const bool swipe = !press->vertical && left >= TS_SWIPE_CLOSE && code != LV_EVENT_PRESS_LOST;
    if (press->swipe != swipe)
    {
        press->swipe = swipe;
        _switcher_status(row, swipe ? "松开关闭" : NULL);
    }
    if (code == LV_EVENT_RELEASED && swipe)
    {
        _switcher_queue(TS_CLOSING, row->task->app_id);
    }
}

static void _switcher_click(lv_obj_t *target, const switcher_row_t *row)
{
    if (target == s_switcher.clear)
    {
        _switcher_clear();
    }
    else if (s_switcher.confirm_timer != NULL)
    {
        _switcher_cancel_confirm(NULL);
    }
    else if (row != NULL)
    {
        const bool close = lv_obj_get_parent(target) != s_switcher.list;
        _switcher_queue(close ? TS_CLOSING : TS_SWITCHING,
                        row->task->active && !close ? NULL : row->task->app_id);
    }
    else
    {
        _switcher_queue(TS_SWITCHING, target == s_switcher.launcher ? APP_MANAGER_ID_MENU : NULL);
    }
}

static void _switcher_event(lv_event_t *event)
{
    lv_obj_t *target = lv_event_get_target(event);
    if (target != lv_event_get_current_target(event) || s_switcher.state != TS_VISIBLE)
    {
        return;
    }
    switcher_row_t *row = lv_event_get_user_data(event);
    lv_event_code_t code = lv_event_get_code(event);
    switcher_press_t *press = &s_switcher.press;
    switch (code)
    {
    case LV_EVENT_PRESSED:
        *press = (switcher_press_t)
        {
            .target = target,
            .confirming = s_switcher.confirm_timer != NULL,
        };
        if (lv_indev_active() != NULL)
        {
            lv_indev_get_point(lv_indev_active(), &press->start);
        }
        break;
    case LV_EVENT_PRESSING:
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        _switcher_track(target, row, code);
        break;
    case LV_EVENT_CLICKED:
        if (lv_indev_active() == NULL || (press->target == target && !press->moved &&
                                          press->confirming == (s_switcher.confirm_timer != NULL)))
        {
            _switcher_click(target, row);
        }
        break;
    default:
        break;
    }
}

static void _switcher_build_surface(void)
{
    lv_obj_t *root = s_switcher.root;
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_floating(root, true);
    lv_obj_set_clickable(root, true);
    lv_obj_set_scrollable(root, false);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    _switcher_fill(root, APP_THEME_COLOR_VOID);
    lv_obj_add_event_cb(root, _switcher_event, LV_EVENT_ALL, NULL);

    lv_obj_t *viewport = _switcher_box(root, 0, LV_FLEX_FLOW_COLUMN);
    s_switcher.viewport = viewport;
    lv_obj_set_flex_grow(viewport, 1);
    app_manager_display_safe_inset_t safe;
    app_manager_display_get_safe_inset(&safe);
    const int32_t horizontal = TS_MARGIN > safe.left ? TS_MARGIN : safe.left;
    const int32_t vertical = TS_GAP > safe.top ? TS_GAP : safe.top;
    lv_obj_set_style_pad_hor(viewport, horizontal, 0);
    lv_obj_set_style_pad_ver(viewport, vertical, 0);
    lv_obj_set_clickable(viewport, true);
    lv_obj_set_scroll_elastic(viewport, false);
    lv_obj_set_scroll_momentum(viewport, false);
    lv_obj_set_scrollbar_mode(viewport, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_color(viewport, lv_color_hex(APP_THEME_COLOR_INK_FAINT), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(viewport, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(viewport, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(viewport, 4, LV_PART_SCROLLBAR);
    lv_obj_add_event_cb(viewport, _switcher_event, LV_EVENT_ALL, NULL);

    lv_obj_set_style_pad_row(viewport, TS_GAP, 0);
    _switcher_build_header();
    s_switcher.list = _switcher_box(viewport, LV_SIZE_CONTENT, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *footer = _switcher_box(viewport, TS_FOOTER_HEIGHT, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_bottom(footer, 8, 0);
    lv_obj_set_flex_align(footer, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    _switcher_meter(footer, &s_switcher.ram, "RAM");
    _switcher_meter(footer, &s_switcher.psram, "PSRAM");

    s_switcher.shield = lv_obj_create(root);
    lv_obj_remove_style_all(s_switcher.shield);
    lv_obj_set_size(s_switcher.shield, LV_PCT(100), LV_PCT(100));
    lv_obj_set_floating(s_switcher.shield, true);
    lv_obj_set_hidden(s_switcher.shield, true);
    lv_obj_set_scrollable(s_switcher.shield, false);
    lv_obj_set_clickable(s_switcher.shield, true);
    lv_obj_set_style_bg_color(s_switcher.shield, lv_color_hex(APP_THEME_COLOR_VOID), 0);
    lv_obj_set_style_bg_opa(s_switcher.shield, LV_OPA_60, 0);
    s_switcher.progress = _switcher_label(s_switcher.shield, LV_SIZE_CONTENT,
                                          app_manager_get_font(APP_THEME_FONT_BODY), APP_THEME_COLOR_INK, "");
    _switcher_fill(s_switcher.progress, APP_THEME_COLOR_SHEET);
    lv_obj_set_style_pad_all(s_switcher.progress, 16, 0);
    lv_obj_set_style_radius(s_switcher.progress, 20, 0);
    lv_obj_center(s_switcher.progress);
}

esp_err_t app_manager_task_switcher_init(void *display)
{
    if (s_switcher.root != NULL)
    {
        return ESP_OK;
    }
#ifndef HOST_TEST
    if (!app_manager_mailbox_is_worker())
    {
        return ESP_ERR_INVALID_STATE;
    }
#endif
    if (display == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    lv_obj_t *system_layer = lv_display_get_layer_sys(display);
    const int32_t height = lv_display_get_vertical_resolution(display);
    if (system_layer == NULL || lv_display_get_horizontal_resolution(display) <= 0 || height <= 0)
    {
        return ESP_ERR_INVALID_STATE;
    }
    s_switcher.root = lv_obj_create(system_layer);
    if (s_switcher.root == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_hidden(s_switcher.root, true);
    s_switcher.memory_timer = lv_timer_create(_switcher_update_memory, 1000U, NULL);
    s_switcher.action_timer = lv_timer_create(_switcher_dispatch, 0, NULL);
    if (s_switcher.memory_timer == NULL || s_switcher.action_timer == NULL)
    {
        app_manager_task_switcher_deinit();
        return ESP_ERR_NO_MEM;
    }
    lv_timer_pause(s_switcher.memory_timer);
    lv_timer_pause(s_switcher.action_timer);
    return ESP_OK;
}

esp_err_t app_manager_task_switcher_deinit(void)
{
    _switcher_hide();
    if (s_switcher.action_timer != NULL)
    {
        lv_timer_delete(s_switcher.action_timer);
    }
    if (s_switcher.memory_timer != NULL)
    {
        lv_timer_delete(s_switcher.memory_timer);
    }
    if (s_switcher.root != NULL)
    {
        lv_obj_delete(s_switcher.root);
    }
    memset(&s_switcher, 0, sizeof(s_switcher));
    return ESP_OK;
}

esp_err_t app_manager_task_switcher_show(void)
{
    if (s_switcher.root == NULL || app_manager_lifecycle_exclusive())
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_switcher.state != TS_HIDDEN)
    {
        _switcher_hide();
        return ESP_OK;
    }
    if (s_switcher.list == NULL)
    {
        _switcher_build_surface();
    }
    lv_obj_move_to_index(s_switcher.root, -1);
    lv_obj_set_hidden(s_switcher.root, false);
    _switcher_rebuild(0);
    lv_timer_resume(s_switcher.memory_timer);
    atomic_store_explicit(&s_visible_published, true, memory_order_release);
    return ESP_OK;
}

void app_manager_task_switcher_navigation_begin(void)
{
    _switcher_hide();
}

bool app_manager_task_switcher_is_visible(void)
{
    return atomic_load_explicit(&s_visible_published, memory_order_acquire);
}

void app_manager_task_switcher_screen_suspend(void)
{
    _switcher_hide();
}
