#include "app_manager_power_menu.h"
#include "app_manager.h"
#include "app_manager_power_view.h"
#include "app_manager_charging.h"
#include "app_manager_control_center.h"
#include "app_manager_lifecycle.h"
#include "app_manager_task_switcher.h"
#include "app_theme_colors.h"

#include <stdatomic.h>

#define POWER_MENU_FADE_MS 160U
#define POWER_PREPARE_MS 10000U

typedef enum power_menu_state
{
    MENU_CHOICES,
    MENU_CONFIRM,
    MENU_PREPARING,
    MENU_EXECUTING,
    MENU_RESTORE,
    MENU_ERROR,
    MENU_DONE,
    MENU_CLOSING,
} power_menu_state_t;

static app_manager_power_ops_t s_ops;
static lv_indev_t *s_touch;
static uint32_t s_sequence;
static lv_obj_t *s_root;
static lv_timer_t *s_poll;
static power_menu_state_t s_state;
static app_manager_power_action_t s_action;
static app_manager_key_t s_held_key;
static bool s_saving;
static uint32_t s_transition_tick;
static atomic_bool s_visible;
static atomic_uint s_keys_down;
static atomic_bool s_cancel;
static atomic_bool s_key_owned[APP_MANAGER_KEY_COUNT];

static void _power_menu_event(lv_event_t *event);

bool app_manager_power_menu_is_visible(void)
{
    return atomic_load(&s_visible);
}

bool app_manager_power_menu_handle_key(app_manager_key_t key, app_manager_key_event_t event)
{
    const bool visible = atomic_load(&s_visible);
    const unsigned bit = 1U << key;
    if (event == APP_MANAGER_KEY_EVENT_DOWN)
    {
        atomic_fetch_or(&s_keys_down, bit);
        atomic_store(&s_key_owned[key], visible);
    }
    else if (event == APP_MANAGER_KEY_EVENT_UP)
    {
        atomic_fetch_and(&s_keys_down, ~bit);
    }
    /* A key pressed during the exit fade still owns its trailing click. */
    const bool owned = atomic_load(&s_key_owned[key]);
    if (event == APP_MANAGER_KEY_EVENT_CLICK || event == APP_MANAGER_KEY_EVENT_LONG_PRESS)
    {
        atomic_store(&s_key_owned[key], false);
    }
    if (visible && event == APP_MANAGER_KEY_EVENT_CLICK)
    {
        atomic_store(&s_cancel, true);
    }
    return visible || owned;
}

static void _power_menu_delete(void)
{
    if (s_poll != NULL)
    {
        lv_timer_delete(s_poll);
        s_poll = NULL;
    }
    if (s_root != NULL)
    {
        lv_obj_delete(s_root);
        s_root = NULL;
    }
    atomic_store(&s_visible, false);
}

void app_manager_power_menu_init(const app_manager_power_ops_t *ops, lv_indev_t *touch)
{
    s_ops = *ops;
    s_touch = touch;
}

void app_manager_power_menu_deinit(void)
{
    _power_menu_delete();
    atomic_store(&s_keys_down, 0U);
    atomic_store(&s_key_owned[APP_MANAGER_KEY_HOME], false);
    atomic_store(&s_key_owned[APP_MANAGER_KEY_POWER], false);
    s_touch = NULL;
    s_ops = (app_manager_power_ops_t)
    {
        0
    };
}

static void _power_menu_close(void)
{
    s_state = MENU_CLOSING;
    s_transition_tick = lv_tick_get();
    lv_obj_fade_out(s_root, POWER_MENU_FADE_MS, 0);
}

static void _power_menu_choices(void)
{
    s_state = MENU_CHOICES;
    /* The opening key may already be up by the time navigation runs. */
    const unsigned down = atomic_load(&s_keys_down);
    s_held_key = APP_MANAGER_KEY_COUNT;
    for (unsigned key = 0; key < APP_MANAGER_KEY_COUNT; ++key)
    {
        if (down & (1U << key))
        {
            s_held_key = (app_manager_key_t)key;
            break;
        }
    }
    lv_obj_clean(s_root);
    app_manager_power_view_choices(s_root, s_ops.can_power_off != NULL && s_ops.can_power_off(),
                                   s_held_key, _power_menu_event);
}

static void _power_menu_error(const char *message)
{
    s_state = MENU_ERROR;
    lv_obj_clean(s_root);
    app_manager_power_view_message(s_root, message, _power_menu_event);
}

static void _power_menu_progress(bool saving)
{
    s_saving = saving;
    const char *message = s_action == APP_MANAGER_POWER_OFF ? "正在关机…" : "正在重启…";
    lv_obj_clean(s_root);
    app_manager_power_view_message(s_root, saving ? "正在保存录音…" : message, NULL);
}

static void _power_menu_finish(app_manager_power_status_t status)
{
    if (app_manager_lifecycle_screen_resume() != ESP_OK)
    {
        _power_menu_error("页面恢复失败，请重试");
        s_state = MENU_RESTORE;
        return;
    }
    switch (status)
    {
    case APP_MANAGER_POWER_SIMULATED:
        s_state = MENU_DONE;
        s_transition_tick = lv_tick_get();
        lv_obj_clean(s_root);
        app_manager_power_view_message(s_root, s_action == APP_MANAGER_POWER_OFF ?
                                       "已模拟关机" : "已模拟重启", NULL);
        break;
    case APP_MANAGER_POWER_BUSY:
        _power_menu_error("系统正忙，请稍后重试");
        break;
    case APP_MANAGER_POWER_SAVE_FAILED:
        _power_menu_error("录音保存失败");
        break;
    default:
        _power_menu_error(s_action == APP_MANAGER_POWER_OFF ? "关机失败" : "重启失败");
        break;
    }
}

static void _power_menu_execute(void)
{
    /* Leave the display-sleep gate open. Editors must be allowed to veto
     * power-off if their normal pause cannot save the current draft. */
    s_transition_tick = lv_tick_get();
    if (app_manager_lifecycle_screen_pause() != ESP_OK)
    {
        if (app_manager_lifecycle_screen_resume() != ESP_OK)
        {
            _power_menu_error("页面恢复失败，请重试");
            s_state = MENU_RESTORE;
            return;
        }
        _power_menu_error("请先完成当前操作");
        return;
    }
    s_sequence = app_manager_control_prepare_power();
    if (s_sequence == 0U)
    {
        _power_menu_finish(APP_MANAGER_POWER_BUSY);
        return;
    }
    s_state = MENU_PREPARING;
    _power_menu_progress(s_ops.is_recording != NULL && s_ops.is_recording());
}

static void _power_menu_event(lv_event_t *event)
{
    if (s_state == MENU_CLOSING || s_state == MENU_PREPARING ||
            s_state == MENU_EXECUTING || atomic_load(&s_keys_down))
    {
        return;
    }
    if (s_state == MENU_RESTORE)
    {
        if (app_manager_lifecycle_screen_resume() == ESP_OK)
        {
            _power_menu_choices();
        }
        return;
    }
    const int choice = (int)(uintptr_t)lv_event_get_user_data(event);
    switch (choice)
    {
    case POWER_VIEW_CANCEL:
        _power_menu_close();
        break;
    case POWER_VIEW_BACK:
        _power_menu_choices();
        break;
    case POWER_VIEW_OFF:
    case POWER_VIEW_RESTART:
    case POWER_VIEW_RETRY:
        if (choice != POWER_VIEW_RETRY)
        {
            s_action = choice == POWER_VIEW_OFF ? APP_MANAGER_POWER_OFF : APP_MANAGER_POWER_RESTART;
        }
        s_state = MENU_CONFIRM;
        lv_obj_clean(s_root);
        app_manager_power_view_confirm(s_root, s_action == APP_MANAGER_POWER_RESTART,
                                       s_ops.is_recording != NULL && s_ops.is_recording(),
                                       _power_menu_event);
        break;
    case POWER_VIEW_CONFIRM:
        _power_menu_execute();
        break;
    }
}

static void _power_menu_poll(lv_timer_t *timer)
{
    (void)timer;
    const bool cancel = atomic_exchange(&s_cancel, false);
    if (s_state == MENU_CLOSING)
    {
        if ((lv_tick_get() - s_transition_tick) >= POWER_MENU_FADE_MS)
        {
            _power_menu_delete();
        }
        return;
    }
    if (s_state == MENU_RESTORE)
    {
        return;
    }
    if (s_state == MENU_PREPARING)
    {
        const uint32_t elapsed = lv_tick_get() - s_transition_tick;
        if (elapsed >= POWER_PREPARE_MS)
        {
            _power_menu_finish(APP_MANAGER_POWER_BUSY);
        }
        else if (app_manager_control_power_ready(s_sequence))
        {
            s_state = MENU_EXECUTING;
            if (s_ops.request(s_action, POWER_PREPARE_MS - elapsed) != ESP_OK)
            {
                _power_menu_finish(APP_MANAGER_POWER_BUSY);
            }
        }
        return;
    }
    if (s_state == MENU_EXECUTING)
    {
        const app_manager_power_status_t status = s_ops.status();
        if (status != APP_MANAGER_POWER_EXECUTING && status != APP_MANAGER_POWER_SAVING)
        {
            _power_menu_finish(status);
        }
        else if (s_saving != (status == APP_MANAGER_POWER_SAVING))
        {
            _power_menu_progress(status == APP_MANAGER_POWER_SAVING);
        }
        return;
    }
    if (cancel || (s_state == MENU_DONE && (lv_tick_get() - s_transition_tick) >= 900U))
    {
        _power_menu_close();
    }
    else if (s_state == MENU_CHOICES && s_held_key != APP_MANAGER_KEY_COUNT &&
             !(atomic_load(&s_keys_down) & (1U << s_held_key)))
    {
        _power_menu_choices();
    }
}

esp_err_t app_manager_power_menu_show(void)
{
    if (s_root != NULL || app_manager_lifecycle_exclusive() ||
            s_ops.request == NULL || s_ops.status == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    s_root = lv_obj_create(lv_display_get_layer_sys(lv_display_get_default()));
    s_poll = lv_timer_create(_power_menu_poll, 33U, NULL);
    if (s_root == NULL || s_poll == NULL)
    {
        _power_menu_delete();
        return ESP_ERR_NO_MEM;
    }
    atomic_store(&s_cancel, false);
    atomic_store(&s_visible, true);
    if (s_touch != NULL)
    {
        lv_indev_reset(s_touch, NULL);
        lv_indev_wait_release(s_touch);
    }
    app_manager_charging_screen_suspend();
    app_manager_task_switcher_navigation_begin();
    app_manager_control_center_navigation_begin();
    lv_obj_remove_style_all(s_root);
    lv_obj_set_size(s_root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_floating(s_root, true);
    lv_obj_set_scrollable(s_root, false);
    lv_obj_set_clickable(s_root, true);
    lv_obj_set_user_flag(s_root, 1U, true);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(APP_THEME_COLOR_VOID), 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    _power_menu_choices();
    lv_obj_fade_in(s_root, POWER_MENU_FADE_MS, 0);
    return ESP_OK;
}
