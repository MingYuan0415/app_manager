#include "app_manager_power_view.h"
#include "app_manager.h"
#include "app_theme_colors.h"

#include <stdint.h>

static lv_obj_t *_power_view_box(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_scrollable(box, false);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, flow);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    return box;
}

static lv_obj_t *_power_view_stage(lv_obj_t *parent)
{
    lv_obj_t *stage = _power_view_box(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(stage, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_row(stage, 20, 0);
    return stage;
}

static lv_obj_t *_power_view_label(lv_obj_t *parent, const char *text,
                                   app_theme_font_id_t font_id, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    const lv_font_t *font = app_manager_get_font(font_id);
    if (font)
    {
        lv_obj_set_style_text_font(label, font, 0);
    }
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    return label;
}

static lv_obj_t *_power_view_button(lv_obj_t *parent, const char *text,
                                    uint32_t bg, uint32_t fg, int32_t height,
                                    int action, lv_event_cb_t callback)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_80, LV_STATE_PRESSED);
    lv_obj_set_size(btn, LV_PCT(70), height);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
    lv_obj_set_clickable(btn, callback != NULL);
    if (callback)
    {
        lv_obj_add_event_cb(btn, callback, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)action);
    }
    if (text)
    {
        lv_obj_center(_power_view_label(btn, text, APP_THEME_FONT_BODY, fg));
    }
    return btn;
}

static void _power_view_icon(lv_obj_t *parent, bool restart, uint32_t color)
{
    lv_obj_t *button = _power_view_button(parent, NULL, APP_THEME_COLOR_PLUME,
                                          color, 96, 0, NULL);
    lv_obj_set_size(button, 96, 96);
    lv_obj_t *ring = lv_arc_create(button);
    lv_obj_remove_style_all(ring);
    lv_obj_set_clickable(ring, false);
    lv_obj_set_size(ring, 40, 40);
    lv_obj_center(ring);
    lv_arc_set_bg_angles(ring, 0, restart ? 298 : 286);
    lv_arc_set_rotation(ring, restart ? 18 : 307);
    lv_obj_set_style_arc_width(ring, 4, 0);
    lv_obj_set_style_arc_color(ring, lv_color_hex(color), 0);
    lv_obj_set_style_arc_rounded(ring, true, 0);
    lv_obj_set_style_arc_opa(ring, LV_OPA_TRANSP, LV_PART_INDICATOR);

    if (restart)
    {
        static const lv_point_precise_t arrow[] = {{0, 10}, {11, 10}, {11, 0}};
        lv_obj_t *line = lv_line_create(button);
        lv_line_set_points(line, arrow, 3);
        lv_obj_set_style_line_width(line, 4, 0);
        lv_obj_set_style_line_color(line, lv_color_hex(color), 0);
        lv_obj_set_clickable(line, false);
        lv_obj_set_pos(line, 52, 27);
    }
    else
    {
        lv_obj_t *stem = lv_obj_create(button);
        lv_obj_remove_style_all(stem);
        lv_obj_set_clickable(stem, false);
        lv_obj_set_scrollable(stem, false);
        lv_obj_set_size(stem, 4, 22);
        lv_obj_set_style_radius(stem, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(stem, lv_color_hex(color), 0);
        lv_obj_set_style_bg_opa(stem, LV_OPA_COVER, 0);
        lv_obj_set_pos(stem, 46, 25);
    }
}

void app_manager_power_view_choices(lv_obj_t *parent, bool can_off, app_manager_key_t held_key,
                                    lv_event_cb_t callback)
{
    lv_obj_t *stage = _power_view_stage(parent);
    _power_view_label(stage, "电源菜单", APP_THEME_FONT_HEAD,
                      APP_THEME_COLOR_INK);

    lv_obj_t *row = _power_view_box(stage, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_top(row, 14, 0);
    lv_obj_set_style_pad_column(row, 28, 0);
    const bool held = held_key != APP_MANAGER_KEY_COUNT;
    const char *names[2] = {"关机", "重启"};
    const uint32_t colors[2] = {APP_THEME_COLOR_CORAL, APP_THEME_COLOR_AZURE};
    for (int i = 0; i < 2; ++i)
    {
        lv_obj_t *col = _power_view_box(row, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(col, 10, 0);
        const bool enabled = !held && (i == 1 || can_off);
        _power_view_icon(col, i == 1, enabled ? colors[i] : APP_THEME_COLOR_INK_FAINT);
        _power_view_label(col, names[i], APP_THEME_FONT_BODY,
                          enabled ? APP_THEME_COLOR_INK : APP_THEME_COLOR_INK_FAINT);
        lv_obj_set_clickable(col, enabled);
        if (enabled)
        {
            lv_obj_set_style_opa(col, LV_OPA_80, LV_STATE_PRESSED);
            lv_obj_add_event_cb(col, callback, LV_EVENT_CLICKED,
                                (void *)(uintptr_t)(i == 0 ? POWER_VIEW_OFF : POWER_VIEW_RESTART));
        }
    }

    /* Reserve a fixed line so releasing the key never moves the targets. */
    const app_manager_device_info_t *device = app_manager_get_device_info();
    const char *release;
    if (device && device->ai_key)
    {
        release = held_key == APP_MANAGER_KEY_HOME ? "请松开 AI 键" : "请松开 BOOT 键";
    }
    else
    {
        release = held_key == APP_MANAGER_KEY_HOME ? "请松开主页键" : "请松开电源键";
    }
    const char *hint = held ? release : (can_off ? "" : "关机不可用");
    lv_obj_t *hint_label = _power_view_label(stage, hint, APP_THEME_FONT_SMALL,
        held ? APP_THEME_COLOR_AMBER : APP_THEME_COLOR_INK_FAINT);
    lv_obj_set_height(hint_label, 26);
    _power_view_button(stage, "取消", APP_THEME_COLOR_PLUME,
                       APP_THEME_COLOR_INK, 56, POWER_VIEW_CANCEL, callback);
}

void app_manager_power_view_confirm(lv_obj_t *parent, bool restart,
                                    bool recording, lv_event_cb_t callback)
{
    lv_obj_t *stage = _power_view_stage(parent);
    uint32_t accent = restart ? APP_THEME_COLOR_AZURE : APP_THEME_COLOR_CORAL;
    _power_view_icon(stage, restart, accent);
    _power_view_label(stage, restart ? "确认重启？" : "确认关机？",
                      APP_THEME_FONT_HEAD, APP_THEME_COLOR_INK);
    if (recording)
    {
        _power_view_label(stage, "当前录音将保存并结束", APP_THEME_FONT_SMALL,
                          APP_THEME_COLOR_INK_SOFT);
    }
    _power_view_button(stage, restart ? "重启" : "关机",
                       accent, APP_THEME_COLOR_ON_ACCENT,
                       56, POWER_VIEW_CONFIRM, callback);
    _power_view_button(stage, "返回", APP_THEME_COLOR_PLUME,
                       APP_THEME_COLOR_INK, 56, POWER_VIEW_BACK, callback);
}

void app_manager_power_view_message(lv_obj_t *parent, const char *message,
                                    lv_event_cb_t callback)
{
    lv_obj_t *stage = _power_view_stage(parent);
    lv_obj_t *label = _power_view_label(stage, message ? message : "",
                                        APP_THEME_FONT_BODY,
                                        APP_THEME_COLOR_INK);
    lv_obj_set_width(label, LV_PCT(86));
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    if (callback)
    {
        _power_view_button(stage, "重试", APP_THEME_COLOR_AZURE,
                           APP_THEME_COLOR_ON_ACCENT, 56, POWER_VIEW_RETRY,
                           callback);
        _power_view_button(stage, "返回", APP_THEME_COLOR_PLUME,
                           APP_THEME_COLOR_INK, 56, POWER_VIEW_BACK, callback);
    }
}
