#include "host_control_port.h"
#include "app_manager.h"
#include "app_manager_config.h"
#include "app_manager_charging.h"
#include "../../src/app_manager_control.h"
#include "../../src/app_manager_display.h"
#include "../../src/app_manager_keymap.h"
#include "../../src/app_manager_power_menu.h"
#include "../../src/app_manager_navigation.h"
#include "../../src/app_manager_pm_internal.h"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CONTROL_TEST_WAIT_MS (5000)

static int64_t _monotonic_ms(void);
static int64_t _wait_deadline_ms(void);

atomic_llong g_host_time_us;

static atomic_int s_adapter_pause_count;
static atomic_int s_adapter_resume_count;
static atomic_int s_display_refresh_count;
static atomic_int s_touch_enable_count;
static atomic_int s_screen_suspend_count;
static atomic_int s_screen_resume_count;
static atomic_int s_screen_commit_count;
static atomic_int s_brightness_restore_count;
static atomic_int s_standby_request_count;
static atomic_int s_standby_cancel_count;
static atomic_bool s_standby_allowed;
static atomic_int s_idle_request;
static atomic_bool s_block_idle_exit;
static atomic_int s_idle_exit_failures;
static atomic_int s_standby_cancel_result;
static bool s_charging_key_owned;
static atomic_int s_ui_post_count;
static atomic_int s_run_home_count;
static atomic_int s_home_nav_recents_count;
static atomic_int s_control_center_nav_count;
static atomic_int s_back_nav_count;
static atomic_int s_fake_volume;
static atomic_uint s_volume_writes;
static atomic_bool s_fake_muted;
static atomic_bool s_fail_ui_post;
static atomic_bool s_defer_home_completion;
static atomic_int s_deferred_home_count;
static app_manager_nav_completion_cb_t s_deferred_home_completion;
static void *s_deferred_home_context;
static atomic_bool s_block_failed_ui_post;
static atomic_bool s_failed_ui_post_entered;
static atomic_bool s_screen_suspended;
static atomic_bool s_adapter_sleeping;
static atomic_bool s_fail_lifecycle_pause;
static atomic_bool s_fail_adapter_pause;
static atomic_bool s_fail_adapter_recover;
static atomic_bool s_fail_display_refresh;
static atomic_bool s_fail_touch_enable;
static atomic_bool s_fail_screen_suspend;
static atomic_bool s_fail_screen_resume;
static atomic_bool s_fail_screen_commit;
static atomic_bool s_fail_brightness_restore;
static atomic_bool s_fail_next_brightness_commit;
static atomic_bool s_partial_fail_screen_suspend;
static atomic_bool s_partial_fail_screen_resume;
static atomic_bool s_block_screen_suspend;
static atomic_bool s_fail_nv_write;
static atomic_bool s_block_brightness_write;
static atomic_int s_brightness_write_count;
static atomic_int s_temp_brightness;
static atomic_int s_hardware_brightness;
static atomic_bool s_trace_transition;
static atomic_int s_transition_sequence;
static atomic_int s_adapter_pause_step;
static atomic_int s_adapter_resume_step;
static atomic_int s_display_refresh_step;
static atomic_int s_screen_suspend_step;
static atomic_int s_screen_resume_step;
static atomic_int s_screen_commit_step;
static atomic_int s_brightness_restore_step;
static atomic_int s_touch_enable_step;
static bool s_nv_brightness_valid;
static uint8_t s_nv_brightness;
static atomic_uchar s_nv_haptics;
static atomic_uchar s_nv_motion = UINT8_MAX;
static atomic_bool s_flip_detected;
static atomic_bool s_raise_detected;
static atomic_int s_haptic_count;
static atomic_int s_last_strength;
static bool s_nv_off_timeout_valid;
static uint32_t s_nv_off_timeout;
static bool s_nv_standby_timeout_valid;
static uint32_t s_nv_standby_timeout;
static app_manager_input_cb_t s_input_callback;
static void *s_input_user_data;
static atomic_bool s_interleaved_touch_result;
static atomic_bool s_inject_activity_on_suspended_query;
static atomic_int s_injected_activity_count;
static atomic_bool s_fail_input_register;
static atomic_bool s_block_input_register;
static atomic_bool s_input_register_entered;
static atomic_bool s_block_input_unregister;
static atomic_bool s_input_unregister_entered;
static _Thread_local bool s_in_ui_call;
static bool s_startup_touch_enabled;
static atomic_bool s_logical_touch_enabled;

static void _trace_transition(atomic_int *step)
{
    if (atomic_load(&s_trace_transition))
    {
        atomic_store(step, atomic_fetch_add(&s_transition_sequence, 1) + 1);
    }
}

static void *_interleaved_touch_notify(void *arg)
{
    (void)arg;
    atomic_store(&s_interleaved_touch_result,
                 app_manager_control_notify_touch_activity_from_isr());
    return NULL;
}

typedef struct control_thread_result
{
    esp_err_t result;
} control_thread_result_t;

static void *_open_admission_thread(void *arg)
{
    control_thread_result_t *thread = arg;
    thread->result = app_manager_control_open_admission();
    return NULL;
}

static void *_control_deinit_thread(void *arg)
{
    control_thread_result_t *thread = arg;
    thread->result = app_manager_control_deinit();
    return NULL;
}

esp_err_t app_manager_display_sleep_prepare(void)
{
    if (atomic_load(&s_adapter_sleeping))
    {
        return ESP_OK;
    }
    if (atomic_load(&s_fail_lifecycle_pause))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_logical_touch_enabled, false);
    _trace_transition(&s_adapter_pause_step);
    atomic_fetch_add(&s_adapter_pause_count, 1);
    if (atomic_load(&s_fail_adapter_pause))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_adapter_sleeping, true);
    return ESP_OK;
}

void app_manager_display_sleep_commit(void)
{
}

void app_manager_display_sleep_abort(void)
{
}

esp_err_t app_manager_display_sleep_recover(void)
{
    if (!atomic_load(&s_adapter_sleeping))
    {
        return ESP_OK;
    }
    _trace_transition(&s_adapter_resume_step);
    atomic_fetch_add(&s_adapter_resume_count, 1);
    if (atomic_load(&s_fail_adapter_recover))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_adapter_sleeping, false);
    return ESP_OK;
}

esp_err_t app_manager_display_refresh_and_enable_touch(void)
{
    _trace_transition(&s_display_refresh_step);
    atomic_fetch_add(&s_display_refresh_count, 1);
    if (atomic_load(&s_fail_display_refresh))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_logical_touch_enabled, true);
    return ESP_OK;
}

esp_err_t app_manager_display_refresh_without_touch(void)
{
    _trace_transition(&s_display_refresh_step);
    atomic_fetch_add(&s_display_refresh_count, 1);
    assert(!atomic_load(&s_logical_touch_enabled));
    return atomic_load(&s_fail_display_refresh) ? ESP_FAIL : ESP_OK;
}

esp_err_t app_manager_display_enable_touch(void)
{
    _trace_transition(&s_touch_enable_step);
    atomic_fetch_add(&s_touch_enable_count, 1);
    assert(!atomic_load(&s_adapter_sleeping));
    assert(!atomic_load(&s_screen_suspended));
    if (atomic_load(&s_fail_touch_enable))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_logical_touch_enabled, true);
    return ESP_OK;
}

esp_err_t app_manager_display_enable_startup_touch(void)
{
    s_startup_touch_enabled = true;
    atomic_store(&s_logical_touch_enabled, true);
    return ESP_OK;
}

esp_err_t app_manager_display_disable_startup_touch(void)
{
    s_startup_touch_enabled = false;
    atomic_store(&s_logical_touch_enabled, false);
    return ESP_OK;
}

bool app_manager_display_is_sleeping(void)
{
    return atomic_load(&s_adapter_sleeping);
}

esp_err_t nv_storage_get_u8(const char *key, uint8_t *value)
{
    if (strcmp(key, "motion") == 0 && atomic_load(&s_nv_motion) != UINT8_MAX)
    {
        *value = atomic_load(&s_nv_motion);
        return ESP_OK;
    }
    if (strcmp(key, "haptics") == 0 && atomic_load(&s_nv_haptics))
    {
        *value = atomic_load(&s_nv_haptics);
        return ESP_OK;
    }
    if (strcmp(key, "brightness") != 0 || !s_nv_brightness_valid)
    {
        return ESP_ERR_NOT_FOUND;
    }
    *value = s_nv_brightness;
    return ESP_OK;
}

esp_err_t nv_storage_set_u8(const char *key, uint8_t value)
{
    if (strcmp(key, "motion") == 0)
    {
        atomic_store(&s_nv_motion, value);
        return ESP_OK;
    }
    if (strcmp(key, "haptics") == 0)
    {
        atomic_store(&s_nv_haptics, value);
        return ESP_OK;
    }
    if (strcmp(key, "brightness") != 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    atomic_fetch_add(&s_brightness_write_count, 1);
    while (atomic_load(&s_block_brightness_write))
    {
        usleep(1000);
    }
    if (atomic_load(&s_fail_nv_write))
    {
        return ESP_FAIL;
    }
    s_nv_brightness = value;
    s_nv_brightness_valid = true;
    return ESP_OK;
}

esp_err_t nv_storage_get_u32(const char *key, uint32_t *value)
{
    if (strcmp(key, "pm_dim_to") == 0)
    {
        return ESP_ERR_NOT_FOUND;
    }
    if (strcmp(key, "pm_timeout") == 0 && s_nv_off_timeout_valid)
    {
        *value = s_nv_off_timeout;
        return ESP_OK;
    }
    if (strcmp(key, "pm_stby_dly") == 0 && s_nv_standby_timeout_valid)
    {
        *value = s_nv_standby_timeout;
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t nv_storage_set_u32(const char *key, uint32_t value)
{
    if (atomic_load(&s_fail_nv_write))
    {
        return ESP_FAIL;
    }
    if (strcmp(key, "pm_timeout") == 0)
    {
        s_nv_off_timeout = value;
        s_nv_off_timeout_valid = true;
        return ESP_OK;
    }
    if (strcmp(key, "pm_stby_dly") == 0)
    {
        s_nv_standby_timeout = value;
        s_nv_standby_timeout_valid = true;
        return ESP_OK;
    }
    return ESP_ERR_INVALID_ARG;
}

/* Publish the saved shortcut blob to the test thread after copying it. */
static atomic_bool s_nv_keymap_valid;
static uint8_t s_nv_keymap[16];
static size_t s_nv_keymap_size;

esp_err_t nv_storage_set_blob(const char *key, const void *data, size_t len)
{
    if (strcmp(key, "keymap") != 0 || len > sizeof(s_nv_keymap))
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (atomic_load(&s_fail_nv_write))
    {
        return ESP_FAIL;
    }
    memcpy(s_nv_keymap, data, len);
    s_nv_keymap_size = len;
    s_nv_keymap_valid = true;
    return ESP_OK;
}

esp_err_t nv_storage_get_blob(const char *key, void *out, size_t *size)
{
    if (strcmp(key, "keymap") != 0 || !s_nv_keymap_valid)
    {
        return ESP_ERR_NOT_FOUND;
    }
    if (size == NULL || out == NULL || *size < s_nv_keymap_size)
    {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(out, s_nv_keymap, s_nv_keymap_size);
    *size = s_nv_keymap_size;
    return ESP_OK;
}

esp_err_t app_manager_ui_post(void (*callback)(void *), void *arg)
{
    atomic_fetch_add(&s_ui_post_count, 1);
    if (atomic_load(&s_fail_ui_post))
    {
        atomic_store(&s_failed_ui_post_entered, true);
        while (atomic_load(&s_block_failed_ui_post))
        {
            usleep(1000);
        }
        return ESP_ERR_NO_MEM;
    }
    callback(arg);
    return ESP_OK;
}

bool app_manager_is_initialized(void)
{
    return true;
}

bool app_manager_charging_handle_key(app_manager_key_t key,
                                     app_manager_key_event_t event)
{
    (void)key;
    (void)event;
    return s_charging_key_owned;
}

esp_err_t app_manager_ui_call(app_manager_ui_call_fn callback, void *arg,
                              uint32_t timeout_ms)
{
    assert(callback != NULL);
    assert(timeout_ms == UINT32_MAX);
    assert(!s_in_ui_call);
    assert(!atomic_load(&s_adapter_sleeping));
    s_in_ui_call = true;
    const esp_err_t result = callback(arg);
    s_in_ui_call = false;
    return result;
}

esp_err_t app_manager_navigate_async(
    const app_manager_nav_request_t *request,
    app_manager_nav_completion_cb_t completion, void *context)
{
    atomic_fetch_add(&s_ui_post_count, 1);
    if (atomic_load(&s_fail_ui_post))
    {
        atomic_store(&s_failed_ui_post_entered, true);
        while (atomic_load(&s_block_failed_ui_post))
        {
            usleep(1000);
        }
        return ESP_ERR_NO_MEM;
    }
    assert(request != NULL);
    if (request->operation == APP_MANAGER_NAV_OP_BACK)
    {
        atomic_fetch_add(&s_back_nav_count, 1);
        if (completion != NULL)
        {
            completion(ESP_OK, context);
        }
        return ESP_OK;
    }
    assert(request->operation == APP_MANAGER_NAV_OP_OPEN_PAGE);
    assert(request->app_id != NULL);
    assert(strcmp(request->app_id, APP_MANAGER_ID_HOME) == 0);
    assert(request->page_id != NULL);
    assert(strcmp(request->page_id, APP_MANAGER_ID_HOME_ROOT) == 0);
    atomic_fetch_add(&s_run_home_count, 1);
    if (atomic_load(&s_defer_home_completion))
    {
        s_deferred_home_completion = completion;
        s_deferred_home_context = context;
        atomic_fetch_add(&s_deferred_home_count, 1);
        return ESP_OK;
    }
    if (completion != NULL)
    {
        completion(ESP_OK, context);
    }
    return ESP_OK;
}

static atomic_int s_power_menu_count;

esp_err_t app_manager_navigation_submit_system_op(
    app_manager_nav_system_op_t op, app_manager_nav_completion_cb_t completion,
    void *context)
{
    atomic_fetch_add(&s_ui_post_count, 1);
    if (atomic_load(&s_fail_ui_post))
    {
        atomic_store(&s_failed_ui_post_entered, true);
        while (atomic_load(&s_block_failed_ui_post))
        {
            usleep(1000);
        }
        return ESP_ERR_NO_MEM;
    }
    if (op == APP_MANAGER_NAV_SYSTEM_POWER_MENU_SHOW)
    {
        atomic_fetch_add(&s_power_menu_count, 1);
    }
    else if (op == APP_MANAGER_NAV_SYSTEM_CONTROL_CENTER_SHOW)
    {
        atomic_fetch_add(&s_control_center_nav_count, 1);
    }
    else if (op == APP_MANAGER_NAV_SYSTEM_BACK)
    {
        atomic_fetch_add(&s_back_nav_count, 1);
    }
    else
    {
        assert(op == APP_MANAGER_NAV_SYSTEM_TASK_SWITCHER_SHOW);
        atomic_fetch_add(&s_home_nav_recents_count, 1);
    }
    if (atomic_load(&s_defer_home_completion))
    {
        s_deferred_home_completion = completion;
        s_deferred_home_context = context;
        atomic_fetch_add(&s_deferred_home_count, 1);
        return ESP_OK;
    }
    if (completion != NULL)
    {
        completion(ESP_OK, context);
    }
    return ESP_OK;
}

static esp_err_t _screen_suspend(void)
{
    _trace_transition(&s_screen_suspend_step);
    atomic_fetch_add(&s_screen_suspend_count, 1);
    if (atomic_load(&s_fail_screen_suspend))
    {
        return ESP_FAIL;
    }
    while (atomic_load(&s_block_screen_suspend))
    {
        usleep(1000);
    }
    atomic_store(&s_screen_suspended, true);
    return atomic_load(&s_partial_fail_screen_suspend) ? ESP_FAIL : ESP_OK;
}

static esp_err_t _screen_resume_prepare(void)
{
    _trace_transition(&s_screen_resume_step);
    atomic_fetch_add(&s_screen_resume_count, 1);
    if (atomic_load(&s_fail_screen_resume))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_screen_suspended, true);
    return ESP_OK;
}

static esp_err_t _screen_resume_commit(void)
{
    assert(s_in_ui_call);
    assert(!atomic_load(&s_logical_touch_enabled));
    _trace_transition(&s_screen_commit_step);
    atomic_fetch_add(&s_screen_commit_count, 1);
    if (atomic_load(&s_fail_screen_commit) ||
            atomic_load(&s_partial_fail_screen_resume))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_screen_suspended, false);
    return ESP_OK;
}

static bool _screen_is_suspended(void)
{
    if (atomic_exchange(&s_inject_activity_on_suspended_query, false))
    {
        assert(app_manager_pm_notify_user_activity() == ESP_OK);
        atomic_fetch_add(&s_injected_activity_count, 1);
    }
    return atomic_load(&s_screen_suspended);
}

static bool _screen_is_suspend_committed(void)
{
    return atomic_load(&s_screen_suspended);
}

static esp_err_t _screen_set_brightness(uint8_t brightness)
{
    assert(s_in_ui_call);
    _trace_transition(&s_brightness_restore_step);
    atomic_fetch_add(&s_brightness_restore_count, 1);
    if (atomic_exchange(&s_fail_next_brightness_commit, false))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_hardware_brightness, brightness);
    atomic_store(&s_temp_brightness, brightness);
    return atomic_load(&s_fail_brightness_restore) ? ESP_FAIL : ESP_OK;
}

static esp_err_t _screen_set_brightness_temp(uint8_t brightness)
{
    assert(s_in_ui_call);
    _trace_transition(&s_brightness_restore_step);
    atomic_fetch_add(&s_brightness_restore_count, 1);
    atomic_store(&s_temp_brightness, brightness);
    return atomic_load(&s_fail_brightness_restore) ? ESP_FAIL : ESP_OK;
}

static esp_err_t _input_register(app_manager_input_cb_t callback, void *user_data)
{
    assert(s_startup_touch_enabled);
    atomic_store(&s_input_register_entered, true);
    while (atomic_load(&s_block_input_register))
    {
        usleep(1000);
    }
    if (atomic_load(&s_fail_input_register))
    {
        atomic_store(&s_input_register_entered, false);
        return ESP_FAIL;
    }
    s_input_callback = callback;
    s_input_user_data = user_data;
    atomic_store(&s_input_register_entered, false);
    return ESP_OK;
}

static esp_err_t _input_unregister(void)
{
    atomic_store(&s_input_unregister_entered, true);
    while (atomic_load(&s_block_input_unregister))
    {
        usleep(1000);
    }
    s_input_callback = NULL;
    s_input_user_data = NULL;
    atomic_store(&s_input_unregister_entered, false);
    return ESP_OK;
}

static esp_err_t _idle(app_manager_idle_request_t request)
{
    atomic_store(&s_idle_request, request);
    if (request == APP_MANAGER_IDLE_EXIT && atomic_load(&s_block_idle_exit))
    {
        atomic_fetch_add(&s_idle_exit_failures, 1);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t _standby_request(void)
{
    atomic_fetch_add(&s_standby_request_count, 1);
    return ESP_OK;
}

static esp_err_t _standby_cancel(void)
{
    atomic_fetch_add(&s_standby_cancel_count, 1);
    return (esp_err_t)atomic_load(&s_standby_cancel_result);
}

static bool _standby_is_allowed(void)
{
    return atomic_load(&s_standby_allowed);
}


static void _home_click_fallback_clear(void)
{
    while (atomic_flag_test_and_set_explicit(
                &s_home_click_fallback_lock, memory_order_acquire))
    {
    }
    s_home_click_fallback_head = 0U;
    s_home_click_fallback_count = 0U;
    memset(s_home_click_fallback, 0, sizeof(s_home_click_fallback));
    atomic_flag_clear_explicit(&s_home_click_fallback_lock,
                               memory_order_release);
}

static void _home_click_fallback_push(uint32_t generation, int64_t event_us)
{
    while (atomic_flag_test_and_set_explicit(
                &s_home_click_fallback_lock, memory_order_acquire))
    {
    }
    assert(s_home_click_fallback_count <
           APP_MANAGER_HOME_CLICK_FALLBACK_DEPTH);
    const uint32_t tail =
        (s_home_click_fallback_head + s_home_click_fallback_count) %
        APP_MANAGER_HOME_CLICK_FALLBACK_DEPTH;
    s_home_click_fallback[tail].generation = generation;
    s_home_click_fallback[tail].event_us = event_us;
    s_home_click_fallback[tail].epoch =
        atomic_load_explicit(&s_home_click_fallback_epoch,
                             memory_order_relaxed);
    s_home_click_fallback_count++;
    atomic_flag_clear_explicit(&s_home_click_fallback_lock,
                               memory_order_release);
}

static uint32_t _home_click_fallback_count(void)
{
    uint32_t count = 0U;
    while (atomic_flag_test_and_set_explicit(
                &s_home_click_fallback_lock, memory_order_acquire))
    {
    }
    count = s_home_click_fallback_count;
    atomic_flag_clear_explicit(&s_home_click_fallback_lock,
                               memory_order_release);
    return count;
}

static esp_err_t _fake_get_volume(uint8_t *percent)
{
    *percent = (uint8_t)s_fake_volume;
    return ESP_OK;
}

static esp_err_t _fake_set_volume_persisted(uint8_t percent)
{
    s_fake_volume = percent;
    ++s_volume_writes;
    return ESP_OK;
}

static esp_err_t _fake_get_mute(bool *muted)
{
    *muted = s_fake_muted;
    return ESP_OK;
}

static esp_err_t _fake_set_mute(bool muted)
{
    s_fake_muted = muted;
    return ESP_OK;
}

static void _wait_for_keymap_saved(void)
{
    for (int i = 0; i < CONTROL_TEST_WAIT_MS && !s_nv_keymap_valid; i++)
    {
        usleep(1000);
    }
    assert(s_nv_keymap_valid);
}

static void _power_click_active(void)
{
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
}

static void _set_time_ms(int64_t milliseconds)
{
    atomic_store(&g_host_time_us, milliseconds * 1000);
}

/* Emit a complete active HOME press so each CLICK belongs to its own
 * sequence generation, matching the physical BSP event stream. */
static void _complete_deferred_home(void)
{
    assert(atomic_load(&s_deferred_home_count) == 1);
    app_manager_nav_completion_cb_t completion =
        s_deferred_home_completion;
    void *context = s_deferred_home_context;
    s_deferred_home_completion = NULL;
    s_deferred_home_context = NULL;
    atomic_store(&s_deferred_home_count, 0);
    assert(completion != NULL);
    completion(ESP_OK, context);
}

static void _wait_for_deferred_home(void)
{
    const int64_t deadline = _wait_deadline_ms();
    while (atomic_load(&s_deferred_home_count) == 0 &&
            _monotonic_ms() < deadline)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_deferred_home_count) == 1);
}

static void _home_click_active(void)
{
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
}

static int64_t _monotonic_ms(void)
{
    struct timespec value;
    assert(clock_gettime(CLOCK_MONOTONIC, &value) == 0);
    return (int64_t)value.tv_sec * 1000LL + value.tv_nsec / 1000000LL;
}

static int64_t _wait_deadline_ms(void)
{
    return _monotonic_ms() + CONTROL_TEST_WAIT_MS;
}

static void _wait_for_state_at(app_manager_pm_state_t expected, int line)
{
    const int64_t deadline = _wait_deadline_ms();
    while (app_manager_pm_get_state() != expected &&
            _monotonic_ms() < deadline)
    {
        usleep(1000);
    }
    if (app_manager_pm_get_state() != expected)
    {
        fprintf(stderr, "line %d: state=%d expected=%d\n", line,
                (int)app_manager_pm_get_state(), (int)expected);
        if (expected == APP_MANAGER_PM_ACTIVE)
        {
            fprintf(stderr, "resume=%d home=%d recents=%d wake=%d\n",
                    atomic_load(&s_screen_resume_count),
                    atomic_load(&s_run_home_count),
                    atomic_load(&s_home_nav_recents_count),
                    atomic_load(&s_wake_pending));
        }
        abort();
    }
}

#define wait_for_state(expected) _wait_for_state_at((expected), __LINE__)

static void _wait_for_count(atomic_int *counter, int expected)
{
    const int64_t deadline = _wait_deadline_ms();
    while (atomic_load(counter) < expected && _monotonic_ms() < deadline)
    {
        usleep(1000);
    }
    assert(atomic_load(counter) >= expected);
}

static app_manager_brightness_t _wait_for_brightness(uint8_t expected)
{
    app_manager_brightness_t state;
    const int64_t deadline = _wait_deadline_ms();
    while (true)
    {
        assert(app_manager_control_brightness_read(&state) == ESP_OK);
        if (!state.pending)
        {
            break;
        }
        assert(_monotonic_ms() < deadline);
        usleep(1000);
    }
    assert(state.raw == expected);
    assert(app_manager_screen_get_brightness() == expected);
    assert(s_nv_brightness_valid && s_nv_brightness == expected);
    assert(atomic_load(&s_hardware_brightness) == expected);
    assert(atomic_load(&s_temp_brightness) == expected);
    return state;
}

static void test_brightness_editor_conflicts(void)
{
    app_manager_key_action_t previous;
    assert(app_manager_keymap_set_local(
               APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_DOUBLE,
               APP_MANAGER_KEY_ACTION_BRIGHTNESS_DOWN, &previous));
    app_manager_brightness_t before = _wait_for_brightness(137);
    int writes = atomic_load(&s_brightness_write_count);

    /* While storage is blocked, neither a release nor a cancel from the
     * previous drag may overwrite a public setter or a hardware key. */
    for (int key = 0; key < 2; ++key)
    {
        assert(app_manager_control_brightness_edit(before.revision, 88, false) == ESP_OK);
        atomic_store(&s_block_brightness_write, true);
        if (key)
        {
            assert(app_manager_input_inject(APP_MANAGER_KEY_HOME,
                                            APP_MANAGER_KEY_EVENT_DOUBLE_CLICK) == ESP_OK);
        }
        else
        {
            assert(app_manager_screen_set_brightness(255) == ESP_OK);
        }
        _wait_for_count(&s_brightness_write_count, ++writes);
        app_manager_brightness_t busy;
        assert(app_manager_control_brightness_read(&busy) == ESP_OK);
        assert(busy.pending && busy.revision != before.revision && busy.raw == before.raw);
        assert(app_manager_control_brightness_edit(before.revision, before.raw, false) ==
               ESP_ERR_INVALID_STATE);
        assert(app_manager_control_brightness_edit(before.revision, 88, true) ==
               ESP_ERR_INVALID_STATE);
        atomic_store(&s_block_brightness_write, false);
        before = _wait_for_brightness(key ? 231 : 255);
        assert(before.revision == busy.revision);
    }

    /* A key already in the queue runs before the next accepted drag. Its
     * revision must invalidate both the queued release and the last preview. */
    atomic_store(&s_block_brightness_write, true);
    assert(app_manager_control_brightness_edit(before.revision, 161, true) == ESP_OK);
    _wait_for_count(&s_brightness_write_count, ++writes);
    assert(app_manager_input_inject(APP_MANAGER_KEY_HOME,
                                    APP_MANAGER_KEY_EVENT_DOUBLE_CLICK) == ESP_OK);
    assert(app_manager_control_brightness_edit(before.revision, 99, true) == ESP_OK);
    assert(app_manager_control_brightness_edit(before.revision, 90, false) == ESP_OK);
    atomic_store(&s_block_brightness_write, false);
    const app_manager_brightness_t settled = _wait_for_brightness(137);
    assert(settled.revision != before.revision);
    assert(!atomic_load(&s_brightness_temp_pending));
    assert(atomic_load(&s_brightness_write_count) == writes + 1);
    app_manager_keymap_revert_local(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_DOUBLE,
                                    APP_MANAGER_KEY_ACTION_BRIGHTNESS_DOWN, previous);
}

static void test_brightness_preview_rollback(void)
{
    const app_manager_brightness_t saved = _wait_for_brightness(128);
    const int writes = atomic_load(&s_brightness_write_count);
    assert(app_manager_control_brightness_edit(saved.revision, 200, false) == ESP_OK);
    _wait_for_count(&s_temp_brightness, 200);
    atomic_store(&s_fail_next_brightness_commit, true);
    assert(app_manager_control_brightness_edit(saved.revision, 200, true) == ESP_OK);
    (void)_wait_for_brightness(saved.raw);
    assert(atomic_load(&s_brightness_write_count) == writes);
}

static void _wait_for_flag_clear(atomic_bool *flag)
{
    const int64_t deadline = _wait_deadline_ms();
    while (atomic_load(flag) && _monotonic_ms() < deadline)
    {
        usleep(1000);
    }
    assert(!atomic_load(flag));
}

static void _wait_for_suspended(bool expected)
{
    const int64_t deadline = _wait_deadline_ms();
    while (atomic_load(&s_screen_suspended) != expected &&
            _monotonic_ms() < deadline)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_screen_suspended) == expected);
}

static void _reset_transition_trace(void)
{
    atomic_store(&s_transition_sequence, 0);
    atomic_store(&s_adapter_pause_step, 0);
    atomic_store(&s_adapter_resume_step, 0);
    atomic_store(&s_display_refresh_step, 0);
    atomic_store(&s_screen_suspend_step, 0);
    atomic_store(&s_screen_resume_step, 0);
    atomic_store(&s_screen_commit_step, 0);
    atomic_store(&s_brightness_restore_step, 0);
    atomic_store(&s_touch_enable_step, 0);
    atomic_store(&s_trace_transition, true);
}

static void _assert_suspend_transition_order(void)
{
    atomic_store(&s_trace_transition, false);
    assert(atomic_load(&s_transition_sequence) == 2);
    assert(atomic_load(&s_adapter_pause_step) == 1);
    assert(atomic_load(&s_screen_suspend_step) == 2);
}

static void _assert_resume_transition_order(void)
{
    atomic_store(&s_trace_transition, false);
    assert(atomic_load(&s_transition_sequence) == 6);
    assert(atomic_load(&s_screen_resume_step) == 1);
    assert(atomic_load(&s_adapter_resume_step) == 2);
    assert(atomic_load(&s_display_refresh_step) == 3);
    assert(atomic_load(&s_brightness_restore_step) == 4);
    assert(atomic_load(&s_screen_commit_step) == 5);
    assert(atomic_load(&s_touch_enable_step) == 6);
}

static void _reset_mocks(void)
{
    atomic_store(&g_host_time_us, 0);
    atomic_store(&g_host_task_switcher_visible, false);
    atomic_store(&g_host_control_center_visible, false);
    atomic_store(&g_host_lifecycle_exclusive, false);
    atomic_store(&s_adapter_pause_count, 0);
    atomic_store(&s_adapter_resume_count, 0);
    atomic_store(&s_display_refresh_count, 0);
    atomic_store(&s_touch_enable_count, 0);
    atomic_store(&s_screen_suspend_count, 0);
    atomic_store(&s_screen_resume_count, 0);
    atomic_store(&s_screen_commit_count, 0);
    atomic_store(&s_brightness_restore_count, 0);
    atomic_store(&s_standby_request_count, 0);
    atomic_store(&s_standby_cancel_count, 0);
    atomic_store(&s_standby_allowed, true);
    atomic_store(&s_standby_cancel_result, ESP_OK);
    atomic_store(&s_ui_post_count, 0);
    atomic_store(&s_run_home_count, 0);
    atomic_store(&s_home_nav_recents_count, 0);
    atomic_store(&s_control_center_nav_count, 0);
    atomic_store(&s_back_nav_count, 0);
    s_fake_volume = 50;
    s_fake_muted = false;
    atomic_store(&s_defer_home_completion, false);
    atomic_store(&s_deferred_home_count, 0);
    s_deferred_home_completion = NULL;
    s_deferred_home_context = NULL;
    atomic_store(&s_home_click_state, APP_MANAGER_HOME_CLICK_IDLE);
    atomic_store(&s_home_click_generation, 0U);
    s_home_click_deadline_us = 0;
    _home_click_fallback_clear();
    atomic_store(&s_screen_suspended, false);
    atomic_store(&s_adapter_sleeping, false);
    atomic_store(&s_fail_lifecycle_pause, false);
    atomic_store(&s_fail_adapter_pause, false);
    atomic_store(&s_fail_adapter_recover, false);
    atomic_store(&s_fail_display_refresh, false);
    atomic_store(&s_fail_touch_enable, false);
    atomic_store(&s_fail_screen_suspend, false);
    atomic_store(&s_fail_screen_resume, false);
    atomic_store(&s_fail_screen_commit, false);
    atomic_store(&s_fail_brightness_restore, false);
    atomic_store(&s_fail_next_brightness_commit, false);
    atomic_store(&s_partial_fail_screen_suspend, false);
    atomic_store(&s_partial_fail_screen_resume, false);
    atomic_store(&s_block_screen_suspend, false);
    atomic_store(&s_fail_ui_post, false);
    atomic_store(&s_block_failed_ui_post, false);
    atomic_store(&s_failed_ui_post_entered, false);
    atomic_store(&s_fail_nv_write, false);
    atomic_store(&s_block_brightness_write, false);
    atomic_store(&s_brightness_write_count, 0);
    atomic_store(&s_temp_brightness, 255);
    atomic_store(&s_hardware_brightness, 255);
    atomic_store(&s_trace_transition, false);
    s_nv_brightness_valid = false;
    s_nv_off_timeout_valid = false;
    s_nv_standby_timeout_valid = false;
    s_nv_keymap_valid = false;
    s_nv_keymap_size = 0U;
    atomic_store(&s_power_click_state, APP_MANAGER_HOME_CLICK_IDLE);
    s_power_click_event_us = 0;
    s_power_click_deadline_us = 0;
    s_input_callback = NULL;
    s_input_user_data = NULL;
    atomic_store(&s_interleaved_touch_result, true);
    atomic_store(&s_fail_input_register, false);
    atomic_store(&s_block_input_register, false);
    atomic_store(&s_input_register_entered, false);
    atomic_store(&s_block_input_unregister, false);
    atomic_store(&s_input_unregister_entered, false);
    s_startup_touch_enabled = false;
    atomic_store(&s_logical_touch_enabled, false);
    s_charging_key_owned = false;
}

static bool _take_motion(bool screen_off)
{
    return screen_off ? atomic_exchange(&s_raise_detected, false) :
           atomic_exchange(&s_flip_detected, false);
}

static void _haptic(app_manager_haptic_t effect, uint8_t strength)
{
    if (effect != APP_MANAGER_HAPTIC_STOP)
    {
        atomic_store(&s_last_strength, strength);
        atomic_fetch_add(&s_haptic_count, 1);
    }
}

static atomic_bool s_battery_saver;

static bool _battery_saver_on(void)
{
    return atomic_load(&s_battery_saver);
}

static void _wait_temp_brightness(int expected)
{
    for (int i = 0; i < 500 &&
            atomic_load(&s_temp_brightness) != expected; ++i)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_temp_brightness) == expected);
}

static void _test_battery_saver(const app_manager_config_t *base)
{
    _reset_mocks();
    app_manager_config_t config = *base;
    config.pm_callbacks.saving = _battery_saver_on;
    atomic_store(&s_battery_saver, true);
    assert(app_manager_control_init(&config) == ESP_OK);
    assert(app_manager_startup_commit() == ESP_OK);
    _wait_temp_brightness(112);
    assert(app_manager_screen_get_brightness() == 255);
    assert(!s_nv_brightness_valid);

    assert(app_manager_screen_set_brightness(200) == ESP_OK);
    for (int i = 0; i < 500 &&
            app_manager_screen_get_brightness() != 200; ++i)
    {
        usleep(1000);
    }
    assert(s_nv_brightness == 200 && app_manager_screen_get_brightness() == 200);
    _wait_temp_brightness(112);
    assert(app_manager_screen_set_brightness_temp(32) == ESP_OK);
    _wait_temp_brightness(32);
    assert(app_manager_screen_set_brightness_temp(200) == ESP_OK);
    _wait_temp_brightness(112);
    atomic_store(&s_battery_saver, false);
    _wait_temp_brightness(200);

    atomic_store(&s_battery_saver, true);
    _set_time_ms(0);
    _wait_temp_brightness(112);
    _set_time_ms(10001);
    wait_for_state(APP_MANAGER_PM_DIM);
    _set_time_ms(20001);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    assert(app_manager_pm_set_standby_delay_ms(-1) == ESP_OK);
    const int standby_before = atomic_load(&s_standby_request_count);
    _set_time_ms(80001);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_standby_request_count) == standby_before);
    assert(app_manager_pm_set_timeout_ms(-1) == ESP_OK);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    _set_time_ms(140001);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);

    _wait_temp_brightness(112);
    atomic_store(&s_battery_saver, false);
    _wait_temp_brightness(200);
    assert(app_manager_control_deinit() == ESP_OK);
}

int main(void)
{
    _reset_mocks();
    const app_manager_config_t config =
    {
        .screen_ops = {
            .suspend = _screen_suspend,
            .resume_prepare = _screen_resume_prepare,
            .resume_commit = _screen_resume_commit,
            .is_suspended = _screen_is_suspended,
            .is_suspend_committed = _screen_is_suspend_committed,
            .set_brightness = _screen_set_brightness,
            .set_brightness_temp = _screen_set_brightness_temp,
        },
        .input_ops = {
            .register_handler = _input_register,
            .unregister_handler = _input_unregister,
        },
        .standby_ops = {
            .request_standby = _standby_request,
            .cancel_standby = _standby_cancel,
            .is_standby_allowed = _standby_is_allowed,
        },
        .pm_callbacks.idle = _idle,
        .standby_supported = true,
        .control_task_priority = 5U,
    };

    assert(app_manager_control_init(&config) == ESP_OK);
    assert(s_input_callback == NULL);
    assert(app_manager_pm_notify_user_activity() == ESP_ERR_INVALID_STATE);
    _set_time_ms(60000);
    usleep(150000);
    assert(atomic_load(&s_screen_suspend_count) == 0);
    _set_time_ms(0);
    assert(app_manager_startup_commit() == ESP_OK);
    assert(s_input_callback != NULL);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(app_manager_screen_get_brightness() == 255);

    /* The charging surface's key ownership is checked before PM command
     * admission: an owned POWER click must not reach the screen-off policy. */
    s_charging_key_owned = true;
    assert(app_manager_input_inject(APP_MANAGER_KEY_POWER,
                                    APP_MANAGER_KEY_EVENT_CLICK) == ESP_OK);
    usleep(100000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    s_charging_key_owned = false;

    app_manager_pm_hold_display(120000U);
    _set_time_ms(60000);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(app_manager_pm_get_timeout_ms() == 30000);

    _set_time_ms(1000);
    app_manager_pm_hold_display(APP_MANAGER_PM_HOLD_UNTIL_RELEASE);
    _set_time_ms(1000 + (int64_t)UINT32_MAX + 1 + 60000);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(app_manager_pm_get_timeout_ms() == 30000);
    app_manager_pm_hold_display(0U);

    const int64_t wrap_base_ms = (int64_t)UINT32_MAX - 15000;
    _set_time_ms(wrap_base_ms);
    /* now + duration lands on reserved UINT32_MAX and carries to deadline 1. */
    app_manager_pm_hold_display(15000U);
    _set_time_ms(wrap_base_ms + 10000);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    _set_time_ms(wrap_base_ms + 26000);
    wait_for_state(APP_MANAGER_PM_DIM);
    assert(app_manager_pm_get_timeout_ms() == 30000);

    _set_time_ms(0);
    app_manager_pm_hold_display(0U);
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    _reset_transition_trace();
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    _assert_suspend_transition_order();

    _reset_transition_trace();
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    _assert_resume_transition_order();

    _set_time_ms(15001);
    wait_for_state(APP_MANAGER_PM_DIM);
    assert(atomic_load(&s_temp_brightness) == 76);
    assert(app_manager_screen_get_brightness() == 255);

    int suspend_before_failure = atomic_load(&s_screen_suspend_count);
    atomic_store(&s_fail_screen_suspend, true);
    _set_time_ms(30001);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_screen_suspend_count) == suspend_before_failure + 1);
    assert(atomic_load(&s_adapter_pause_count) > 0);
    assert(atomic_load(&s_adapter_resume_count) > 0);

    atomic_store(&s_fail_screen_suspend, false);
    _set_time_ms(45002);
    wait_for_state(APP_MANAGER_PM_DIM);
    _set_time_ms(60002);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_screen_suspended));
    const int sleeping_brightness_calls =
        atomic_load(&s_brightness_restore_count);
    const int sleeping_hardware_brightness =
        atomic_load(&s_hardware_brightness);
    const int sleeping_temp_brightness = atomic_load(&s_temp_brightness);
    assert(app_manager_screen_set_brightness(200) == ESP_OK);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            app_manager_screen_get_brightness() != 200; ++i)
    {
        usleep(1000);
    }
    assert(app_manager_screen_get_brightness() == 200);
    assert(app_manager_screen_set_brightness_temp(33) == ESP_OK);
    usleep(150000);
    assert(atomic_load(&s_hardware_brightness) ==
           sleeping_hardware_brightness);
    assert(atomic_load(&s_temp_brightness) == sleeping_temp_brightness);
    assert(atomic_load(&s_brightness_restore_count) ==
           sleeping_brightness_calls);
    int screen_suspend_before_standby = atomic_load(&s_screen_suspend_count);
    int screen_resume_before_standby = atomic_load(&s_screen_resume_count);
    int standby_before = atomic_load(&s_standby_request_count);
    _set_time_ms(65000);
    usleep(120000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_standby_request_count) == standby_before);
    const uint32_t standby_generation_before_gate =
        app_manager_control_standby_generation_for_test();
    atomic_store(&s_standby_allowed, false);
    _set_time_ms(65002);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_standby_request_count) == standby_before);
    assert(app_manager_control_standby_generation_for_test() ==
           standby_generation_before_gate);
    atomic_store(&s_standby_allowed, true);
    wait_for_state(APP_MANAGER_PM_STANDBY_PREPARING);
    assert(atomic_load(&s_idle_request) == APP_MANAGER_IDLE_TIMED);
    assert(app_manager_screen_is_suspended());
    const uint32_t standby_epoch =
        app_manager_control_standby_generation_for_test();
    const uint32_t first_system_generation = standby_epoch + 1000U;
    assert(first_system_generation != 0U);
    assert(first_system_generation != standby_epoch);
    assert(!app_manager_pm_standby_commit_guard(0U, NULL));
    assert(app_manager_pm_standby_commit_guard(first_system_generation, NULL));
    app_manager_pm_standby_commit_callback(first_system_generation + 1U, NULL);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_STANDBY_PREPARING);
    app_manager_pm_standby_commit_callback(first_system_generation, NULL);
    wait_for_state(APP_MANAGER_PM_STANDBY);
    assert(atomic_load(&s_screen_suspend_count) == screen_suspend_before_standby);
    assert(atomic_load(&s_screen_resume_count) == screen_resume_before_standby);

    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_standby_cancel_count) == 1);
    assert(!atomic_load(&s_screen_suspended));
    assert(atomic_load(&s_temp_brightness) == 200);

    assert(app_manager_screen_set_brightness(128) == ESP_OK);
    test_brightness_preview_rollback();
    atomic_store(&s_fail_nv_write, true);
    assert(app_manager_screen_set_brightness(100) == ESP_OK);
    (void)_wait_for_brightness(128);
    atomic_store(&s_fail_nv_write, false);

    for (int i = 0; i < 64; i++)
    {
        assert(app_manager_screen_set_brightness_temp((uint8_t)(i + 1)) ==
               ESP_OK);
    }
    assert(app_manager_screen_set_brightness(137) == ESP_OK);
    test_brightness_editor_conflicts();

    assert(app_manager_pm_set_timeout_ms(10000) == ESP_ERR_INVALID_ARG);
    assert(app_manager_pm_set_timeout_ms(-2) == ESP_ERR_INVALID_ARG);
    assert(app_manager_pm_set_timeout_ms(45000) == ESP_OK);
    assert(app_manager_pm_get_timeout_ms() == 45000);
    assert(app_manager_pm_set_standby_delay_ms(-2) == ESP_ERR_INVALID_ARG);
    assert(app_manager_pm_set_standby_delay_ms(-1) == ESP_OK);
    assert(app_manager_pm_get_standby_delay_ms() == -1);

    /* A single HOME click waits for the double-click window, then opens the
     * home root page. */
    const int home_posts_before_click = atomic_load(&s_ui_post_count);
    const int home_navs_before_click = atomic_load(&s_run_home_count);
    _home_click_active();
    usleep(50000);
    assert(atomic_load(&s_ui_post_count) == home_posts_before_click);
    assert(atomic_load(&s_run_home_count) == home_navs_before_click);
    _set_time_ms(65400);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_ui_post_count) == home_posts_before_click; i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_ui_post_count) == home_posts_before_click + 1);
    assert(atomic_load(&s_run_home_count) == home_navs_before_click + 1);
    assert(atomic_load(&s_home_nav_recents_count) == 0);

    /* A second click inside the window opens recent tasks instead and no
     * further navigation follows after the window expires. */
    const int recents_before_double = atomic_load(&s_home_nav_recents_count);
    _home_click_active();
    usleep(20000);
    _set_time_ms(65480);
    _home_click_active();
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_home_nav_recents_count) == recents_before_double;
            i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_double + 1);
    assert(atomic_load(&s_run_home_count) == home_navs_before_click + 1);
    _set_time_ms(70000);
    usleep(250000);
    assert(atomic_load(&s_run_home_count) == home_navs_before_click + 1);

    /* Window boundary: a second click 349 ms after the first is a double;
     * a second click 351 ms after the first is an expired single followed
     * by a fresh single window. */
    const int recents_before_boundary = atomic_load(&s_home_nav_recents_count);
    const int home_navs_before_boundary = atomic_load(&s_run_home_count);
    _home_click_active();
    usleep(20000);
    _set_time_ms(70349);
    _home_click_active();
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_home_nav_recents_count) == recents_before_boundary;
            i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_boundary + 1);
    assert(atomic_load(&s_run_home_count) == home_navs_before_boundary);

    const int home_navs_after_boundary = atomic_load(&s_run_home_count);
    _home_click_active();
    usleep(20000);
    _set_time_ms(70700);
    _home_click_active();
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_run_home_count) < home_navs_after_boundary + 1; i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_run_home_count) == home_navs_after_boundary + 1);
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_boundary + 1);
    /* The expired click resolves the first single; the fresh second click
     * arms its own window and resolves to the home root page on expiry. */
    _set_time_ms(73000);
    usleep(250000);
    assert(atomic_load(&s_run_home_count) == home_navs_after_boundary + 2);

    /* An open system surface consumes a single HOME click as a close
     * request instead of navigating the app underneath. The task switcher
     * sits above the control center, so it takes precedence. */
    atomic_store(&g_host_control_center_visible, true);
    const int home_before_cc = atomic_load(&s_run_home_count);
    const int cc_before = atomic_load(&s_control_center_nav_count);
    const int recents_before_cc = atomic_load(&s_home_nav_recents_count);
    _home_click_active();
    usleep(20000);
    _set_time_ms(73400);
    _wait_for_count(&s_control_center_nav_count, cc_before + 1);
    assert(atomic_load(&s_run_home_count) == home_before_cc);
    assert(atomic_load(&s_home_nav_recents_count) == recents_before_cc);

    atomic_store(&g_host_task_switcher_visible, true);
    const int home_before_switcher = atomic_load(&s_run_home_count);
    const int cc_before_switcher = atomic_load(&s_control_center_nav_count);
    const int recents_before_switcher = atomic_load(&s_home_nav_recents_count);
    _home_click_active();
    usleep(20000);
    _set_time_ms(73800);
    _wait_for_count(&s_home_nav_recents_count, recents_before_switcher + 1);
    assert(atomic_load(&s_run_home_count) == home_before_switcher);
    assert(atomic_load(&s_control_center_nav_count) == cc_before_switcher);
    atomic_store(&g_host_control_center_visible, false);
    atomic_store(&g_host_task_switcher_visible, false);
    usleep(250000);
    assert(atomic_load(&s_run_home_count) == home_before_switcher);
    assert(atomic_load(&s_control_center_nav_count) == cc_before_switcher);
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_switcher + 1);

    /* An active HOME click submitted while the control queue is saturated is
     * preserved by the producer fallback and navigates exactly once after the
     * worker drains it. The worker is deterministically blocked in a failed
     * dispatch so the queue stays full when the second click is injected. */
    atomic_store(&s_fail_ui_post, true);
    atomic_store(&s_block_failed_ui_post, true);
    atomic_store(&s_failed_ui_post_entered, false);
    const int home_before_saturated_click = atomic_load(&s_run_home_count);
    _home_click_active();
    usleep(20000);
    _set_time_ms(74500);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            !atomic_load(&s_failed_ui_post_entered); i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_failed_ui_post_entered));
    for (int i = 0; i < APP_CONTROL_QUEUE_DEPTH; i++)
    {
        assert(app_manager_screen_set_brightness((uint8_t)(i + 1)) ==
               ESP_OK);
    }
    _home_click_active();
    usleep(20000);
    assert(_home_click_fallback_count() == 1U);
    assert(atomic_load(&s_run_home_count) == home_before_saturated_click);
    atomic_store(&s_fail_ui_post, false);
    atomic_store(&s_block_failed_ui_post, false);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_run_home_count) == home_before_saturated_click; i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_run_home_count) ==
           home_before_saturated_click + 1);
    _set_time_ms(75000);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_run_home_count) == home_before_saturated_click + 1;
            i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_run_home_count) ==
           home_before_saturated_click + 2);
    assert(_home_click_fallback_count() == 0U);
    usleep(250000);
    assert(atomic_load(&s_run_home_count) ==
           home_before_saturated_click + 2);

    /* While a navigation completion is deferred (inflight), resolved actions
     * queue up; two queued singles followed by a double replace the last
     * single so no accepted click is dropped. */
    atomic_store(&s_defer_home_completion, true);
    const int home_before_fifo = atomic_load(&s_run_home_count);
    const int recents_before_fifo = atomic_load(&s_home_nav_recents_count);
    _home_click_active();
    usleep(20000);
    _set_time_ms(76000);
    _wait_for_deferred_home();
    assert(atomic_load(&s_run_home_count) == home_before_fifo + 1);
    _home_click_active();
    usleep(20000);
    _set_time_ms(76400);
    usleep(100000);
    _home_click_active();
    usleep(20000);
    _set_time_ms(76800);
    usleep(100000);
    _home_click_active();
    _home_click_active();
    usleep(50000);
    /* Complete the deferred first navigation; everything queued behind it
     * then dispatches synchronously. */
    atomic_store(&s_defer_home_completion, false);
    _complete_deferred_home();
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_home_nav_recents_count) == recents_before_fifo; i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_fifo + 1);
    assert(atomic_load(&s_run_home_count) == home_before_fifo + 2);
    usleep(250000);
    assert(atomic_load(&s_run_home_count) == home_before_fifo + 2);
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_fifo + 1);

    /* A stale fallback record drained after a newer click must not pair
     * into a double across the 350 ms boundary. */
    _home_click_fallback_push(9001U, 75000000);
    const int recents_before_oob = atomic_load(&s_home_nav_recents_count);
    const int home_navs_before_oob = atomic_load(&s_run_home_count);
    _set_time_ms(75349);
    _home_click_active();
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_home_nav_recents_count) == recents_before_oob; i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_oob + 1);
    assert(atomic_load(&s_run_home_count) == home_navs_before_oob);
    _set_time_ms(78000);
    usleep(250000);
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_oob + 1);

    /* 351 ms apart: the stale first press resolves to the root page and the
     * newer press keeps its own window, which resolves on expiry. */
    _home_click_fallback_push(9002U, 75000000);
    const int home_navs_after_oob = atomic_load(&s_run_home_count);
    const int recents_after_oob = atomic_load(&s_home_nav_recents_count);
    _set_time_ms(78351);
    _home_click_active();
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_run_home_count) < home_navs_after_oob + 1; i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_run_home_count) == home_navs_after_oob + 1);
    assert(atomic_load(&s_home_nav_recents_count) == recents_after_oob);
    _set_time_ms(79000);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_run_home_count) < home_navs_after_oob + 2; i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_run_home_count) == home_navs_after_oob + 2);
    assert(atomic_load(&s_home_nav_recents_count) == recents_after_oob);

    /* A burst of clicks during saturation is bounded by the fallback depth;
     * every accepted click is resolved after recovery and the overflow click
     * is rejected. */
    atomic_store(&s_fail_ui_post, true);
    atomic_store(&s_block_failed_ui_post, true);
    atomic_store(&s_failed_ui_post_entered, false);
    const int home_before_burst = atomic_load(&s_run_home_count);
    const int recents_before_burst = atomic_load(&s_home_nav_recents_count);
    _home_click_active();
    usleep(20000);
    _set_time_ms(79400);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            !atomic_load(&s_failed_ui_post_entered); i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_failed_ui_post_entered));
    for (int i = 0; i < APP_CONTROL_QUEUE_DEPTH; i++)
    {
        assert(app_manager_screen_set_brightness((uint8_t)(i + 1)) ==
               ESP_OK);
    }
    for (int i = 0; i < APP_MANAGER_HOME_CLICK_FALLBACK_DEPTH; i++)
    {
        _home_click_active();
    }
    usleep(20000);
    assert(_home_click_fallback_count() ==
           APP_MANAGER_HOME_CLICK_FALLBACK_DEPTH);
    _home_click_active();
    usleep(20000);
    assert(_home_click_fallback_count() ==
           APP_MANAGER_HOME_CLICK_FALLBACK_DEPTH);
    atomic_store(&s_fail_ui_post, false);
    atomic_store(&s_block_failed_ui_post, false);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_run_home_count) < home_before_burst + 2; i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_run_home_count) == home_before_burst + 1);
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_burst + 1);
    assert(_home_click_fallback_count() == 0U);
    _set_time_ms(81000);
    usleep(250000);
    assert(atomic_load(&s_run_home_count) == home_before_burst + 1);
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_burst + 1);

    /* A HOME sequence that started while the display was off only wakes the
     * display; its trailing CLICK never navigates. */
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    const int home_before_wake = atomic_load(&s_run_home_count);
    const int home_posts_before_wake = atomic_load(&s_ui_post_count);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    _wait_for_flag_clear(&s_wake_pending);
    assert(atomic_load(&s_run_home_count) == home_before_wake);
    assert(atomic_load(&s_ui_post_count) == home_posts_before_wake);

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    _wait_for_flag_clear(&s_wake_pending);
    assert(atomic_load(&s_run_home_count) == home_before_wake);
    assert(atomic_load(&s_ui_post_count) == home_posts_before_wake);

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_LONG_PRESS,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);

    /* A click whose dispatch fails is retried once admission recovers. The
     * expired first click resolves to the home root action; the double
     * injected while the worker is blocked resolves to one recents action. */
    atomic_store(&s_fail_ui_post, true);
    atomic_store(&s_block_failed_ui_post, true);
    const int home_before_backpressure = atomic_load(&s_run_home_count);
    const int recents_before_backpressure =
        atomic_load(&s_home_nav_recents_count);
    _home_click_active();
    usleep(20000);
    _set_time_ms(81400);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            !atomic_load(&s_failed_ui_post_entered); i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_failed_ui_post_entered));
    _home_click_active();
    _home_click_active();
    assert(atomic_load(&s_run_home_count) == home_before_backpressure);
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_backpressure);
    atomic_store(&s_fail_ui_post, false);
    atomic_store(&s_block_failed_ui_post, false);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_run_home_count) < home_before_backpressure + 1;
            i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_run_home_count) == home_before_backpressure + 1);
    _wait_for_count(&s_home_nav_recents_count,
                    recents_before_backpressure + 1);
    usleep(250000);
    assert(atomic_load(&s_run_home_count) == home_before_backpressure + 1);
    assert(atomic_load(&s_home_nav_recents_count) ==
           recents_before_backpressure + 1);

    /* A physical PWR click must survive a saturated control queue. Keep the
     * control task blocked in its UI handoff, fill all 16 command slots with
     * ordinary commands, then release it and verify the coalesced fallback
     * still turns the screen off. */
    atomic_store(&s_fail_ui_post, true);
    atomic_store(&s_block_failed_ui_post, true);
    atomic_store(&s_failed_ui_post_entered, false);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    usleep(20000);
    _set_time_ms(81800);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            !atomic_load(&s_failed_ui_post_entered); i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_failed_ui_post_entered));
    for (int i = 0; i < APP_CONTROL_QUEUE_DEPTH; i++)
    {
        assert(app_manager_screen_set_brightness((uint8_t)(32 + i)) ==
               ESP_OK);
    }
    assert(app_manager_input_inject(APP_MANAGER_KEY_POWER,
                                    APP_MANAGER_KEY_EVENT_CLICK) ==
           ESP_ERR_NO_MEM);
    atomic_store(&s_fail_ui_post, false);
    atomic_store(&s_block_failed_ui_post, false);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_screen_suspended));
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    atomic_store(&s_block_screen_suspend, true);
    const int blocked_home_suspend = atomic_load(&s_screen_suspend_count) + 1;
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_screen_suspend_count, blocked_home_suspend);
    assert(atomic_load(&s_input_wake_required));
    for (int i = 0; i < APP_CONTROL_QUEUE_DEPTH; i++)
    {
        assert(app_manager_screen_resume() == ESP_OK);
    }
    const int home_before_full_queue_wake = atomic_load(&s_run_home_count);
    assert(app_manager_input_inject(APP_MANAGER_KEY_HOME,
                                    APP_MANAGER_KEY_EVENT_CLICK) == ESP_OK);
    atomic_store(&s_block_screen_suspend, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    _wait_for_flag_clear(&s_wake_pending);
    assert(atomic_load(&s_run_home_count) == home_before_full_queue_wake);

    int suspend_before_power = atomic_load(&s_screen_suspend_count);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int suspend_after_power = atomic_load(&s_screen_suspend_count);
    assert(suspend_after_power == suspend_before_power + 1);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    usleep(100000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_screen_suspend_count) == suspend_after_power);

    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int failed_down_resume = atomic_load(&s_screen_resume_count) + 1;
    atomic_store(&s_fail_screen_resume, true);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    _wait_for_count(&s_screen_resume_count, failed_down_resume);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    atomic_store(&s_fail_screen_resume, false);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    int suspend_before_recovered_click = atomic_load(&s_screen_suspend_count);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    usleep(100000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_screen_suspend_count) == suspend_before_recovered_click);

    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    int suspend_before_orphan_click = atomic_load(&s_screen_suspend_count);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    usleep(100000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_screen_suspend_count) == suspend_before_orphan_click);

    atomic_store(&s_block_screen_suspend, true);
    int ordered_suspend = atomic_load(&s_screen_suspend_count) + 1;
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_screen_suspend_count, ordered_suspend);
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    atomic_store(&s_block_screen_suspend, false);
    _wait_for_count(&s_screen_suspend_count, ordered_suspend + 1);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_screen_suspended));
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    atomic_store(&s_block_screen_suspend, true);
    int failed_order_suspend = atomic_load(&s_screen_suspend_count) + 1;
    int failed_order_resume = atomic_load(&s_screen_resume_count) + 1;
    const int recovered_touch = atomic_load(&s_touch_enable_count) + 1;
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_screen_suspend_count, failed_order_suspend);
    atomic_store(&s_fail_screen_resume, true);
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    atomic_store(&s_block_screen_suspend, false);
    _wait_for_count(&s_screen_resume_count, failed_order_resume);
    _wait_for_count(&s_screen_suspend_count, failed_order_suspend + 1);
    atomic_store(&s_fail_screen_resume, false);
    /* The failed wake also suspends the panel during rollback. Observe
     * the successful retry before checking the subsequent off command. */
    _wait_for_count(&s_touch_enable_count, recovered_touch);
    _wait_for_suspended(true);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_screen_suspended));
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    atomic_store(&s_block_screen_suspend, true);
    int interleaved_suspend = atomic_load(&s_screen_suspend_count) + 1;
    int interleaved_resume = atomic_load(&s_screen_resume_count) + 2;
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_screen_suspend_count, interleaved_suspend);
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    atomic_store(&s_block_screen_suspend, false);
    _wait_for_count(&s_screen_suspend_count, interleaved_suspend + 1);
    _wait_for_count(&s_screen_resume_count, interleaved_resume);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(!atomic_load(&s_screen_suspended));

    assert(app_manager_pm_set_timeout_ms(-1) == ESP_OK);
    assert(app_manager_pm_set_standby_delay_ms(1000) == ESP_OK);

    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int standby_before_interleaved_wake =
        atomic_load(&s_standby_request_count);
    atomic_store(&s_inject_activity_on_suspended_query, true);
    _set_time_ms(36003);
    _wait_for_count(&s_injected_activity_count, 1);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_standby_request_count) ==
           standby_before_interleaved_wake);

    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    const int standby_before_abort = atomic_load(&s_standby_request_count);
    _set_time_ms(37004);
    _wait_for_count(&s_standby_request_count, standby_before_abort + 1);
    wait_for_state(APP_MANAGER_PM_STANDBY_PREPARING);
    const uint32_t aborted_system_generation = first_system_generation + 1U;
    assert(app_manager_input_inject(APP_MANAGER_KEY_POWER,
                                    APP_MANAGER_KEY_EVENT_DOWN) == ESP_OK);
    assert(!app_manager_pm_standby_commit_guard(aborted_system_generation,
            NULL));
    app_manager_pm_standby_commit_callback(aborted_system_generation, NULL);
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    _set_time_ms(38005);
    wait_for_state(APP_MANAGER_PM_STANDBY_PREPARING);
    const int home_before_standby_wake = atomic_load(&s_run_home_count);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    assert(!app_manager_pm_standby_commit_guard(
               aborted_system_generation + 1U, NULL));
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    _wait_for_flag_clear(&s_wake_pending);
    assert(atomic_load(&s_run_home_count) == home_before_standby_wake);

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    _set_time_ms(39006);
    wait_for_state(APP_MANAGER_PM_STANDBY_PREPARING);
    app_manager_pm_standby_commit_callback(first_system_generation, NULL);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_STANDBY_PREPARING);
    const uint32_t second_standby_epoch =
        app_manager_control_standby_generation_for_test();
    const uint32_t second_system_generation = first_system_generation + 2000U;
    assert(second_system_generation != second_standby_epoch);
    assert(app_manager_pm_standby_commit_guard(second_system_generation, NULL));
    app_manager_pm_standby_commit_callback(second_system_generation, NULL);
    wait_for_state(APP_MANAGER_PM_STANDBY);
    const int before_background_resume = atomic_load(&s_screen_resume_count);
    const int before_background_cancel = atomic_load(&s_standby_cancel_count);
    atomic_store(&s_standby_cancel_result, ESP_ERR_TIMEOUT);
    assert(app_manager_pm_notify_background_wake() == ESP_OK);
    _wait_for_count(&s_standby_cancel_count, before_background_cancel + 1);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_STANDBY);
    atomic_store(&s_standby_cancel_result, ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_screen_suspended));
    assert(atomic_load(&s_screen_resume_count) == before_background_resume);
    assert(app_manager_pm_request_standby() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_STANDBY_PREPARING);
    assert(atomic_load(&s_idle_request) == APP_MANAGER_IDLE_MANUAL);
    assert(app_manager_pm_standby_commit_guard(second_system_generation + 1, NULL));
    app_manager_pm_standby_commit_callback(second_system_generation + 1, NULL);
    wait_for_state(APP_MANAGER_PM_STANDBY);
    const int before_user_wake_resume = atomic_load(&s_screen_resume_count);
    const int before_user_wake_cancel = atomic_load(&s_standby_cancel_count);
    atomic_store(&s_standby_cancel_result, ESP_ERR_INVALID_STATE);
    assert(app_manager_pm_notify_user_activity_from_isr());
    _wait_for_count(&s_standby_cancel_count, before_user_wake_cancel + 2);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_STANDBY);
    assert(atomic_load(&s_screen_resume_count) == before_user_wake_resume);
    atomic_store(&s_standby_cancel_result, ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_screen_resume_count) == before_user_wake_resume + 1);

    /* A key wake must wait for the CPU frequency lock before display DMA resumes. */
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    const int before_idle_exit = atomic_load(&s_screen_resume_count);
    atomic_store(&s_block_idle_exit, true);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    _wait_for_count(&s_idle_exit_failures, 2);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_screen_resume_count) == before_idle_exit);
    atomic_store(&s_block_idle_exit, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_screen_resume_count) == before_idle_exit + 1);

    atomic_store(&s_block_screen_suspend, true);
    int blocked_suspend_before = atomic_load(&s_screen_suspend_count);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_screen_suspend_count, blocked_suspend_before + 1);
    assert(atomic_load(&s_screen_suspend_count) == blocked_suspend_before + 1);
    for (int i = 0; i < 16; i++)
    {
        assert(app_manager_screen_resume() == ESP_OK);
    }
    assert(app_manager_screen_resume() == ESP_ERR_NO_MEM);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    int blocked_resume_before = atomic_load(&s_screen_resume_count);
    atomic_store(&s_block_screen_suspend, false);
    _wait_for_count(&s_screen_resume_count, blocked_resume_before + 1);
    assert(atomic_load(&s_screen_resume_count) == blocked_resume_before + 1);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(!atomic_load(&s_screen_suspended));

    atomic_store(&s_fail_adapter_pause, true);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    usleep(100000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    atomic_store(&s_fail_adapter_pause, false);

    int partial_suspend_count = atomic_load(&s_screen_suspend_count) + 1;
    int partial_suspend_rollback = atomic_load(&s_screen_resume_count) + 1;
    atomic_store(&s_partial_fail_screen_suspend, true);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_screen_suspend_count, partial_suspend_count);
    _wait_for_count(&s_screen_resume_count, partial_suspend_rollback);
    usleep(20000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(!atomic_load(&s_screen_suspended));
    atomic_store(&s_partial_fail_screen_suspend, false);

    atomic_store(&s_partial_fail_screen_suspend, true);
    atomic_store(&s_fail_screen_resume, true);
    int failed_active_rollback = atomic_load(&s_screen_resume_count) + 1;
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_screen_resume_count, failed_active_rollback);
    /* The resume counter moves when the failed rollback starts; PM publishes
     * SCREEN_OFF only after the rollback suspend completes, so wait for the
     * state rather than racing the worker. */
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_screen_suspended));
    atomic_store(&s_partial_fail_screen_suspend, false);
    atomic_store(&s_fail_screen_resume, false);
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    atomic_store(&s_partial_fail_screen_resume, true);
    int partial_resume_count = atomic_load(&s_screen_resume_count) + 1;
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    _wait_for_count(&s_screen_resume_count, partial_resume_count);
    _wait_for_suspended(true);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    atomic_store(&s_partial_fail_screen_resume, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    atomic_store(&s_partial_fail_screen_resume, true);
    atomic_store(&s_fail_screen_suspend, true);
    assert(app_manager_pm_notify_user_activity() == ESP_OK);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_screen_suspended));
    atomic_store(&s_partial_fail_screen_resume, false);
    atomic_store(&s_fail_screen_suspend, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(!atomic_load(&s_screen_suspended));

    /* ACTIVE + adapter-sleeping + gate-closed must normalize on generic wake. */
    int failed_suspend_resume = atomic_load(&s_screen_resume_count) + 1;
    atomic_store(&s_fail_screen_suspend, true);
    atomic_store(&s_fail_screen_resume, true);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_screen_resume_count, failed_suspend_resume);
    usleep(20000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(!atomic_load(&s_screen_suspended));
    assert(atomic_load(&s_adapter_sleeping));
    assert(!app_manager_control_notify_touch_activity_from_isr());
    int normalized_recover = atomic_load(&s_adapter_resume_count) + 1;
    atomic_store(&s_fail_screen_suspend, false);
    atomic_store(&s_fail_screen_resume, false);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    _wait_for_count(&s_adapter_resume_count, normalized_recover);
    assert(!atomic_load(&s_adapter_sleeping));
    assert(!atomic_load(&s_screen_suspended));
    assert(app_manager_control_notify_touch_activity_from_isr());

    /* Every wake phase failure keeps PM OFF and rolls back to adapter sleep. */
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int failed_recover = atomic_load(&s_adapter_resume_count) + 1;
    int recover_rollback_suspend = atomic_load(&s_screen_suspend_count) + 1;
    atomic_store(&s_fail_adapter_recover, true);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    _wait_for_count(&s_adapter_resume_count, failed_recover);
    _wait_for_count(&s_screen_suspend_count, recover_rollback_suspend);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_adapter_sleeping));
    atomic_store(&s_fail_adapter_recover, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int failed_refresh = atomic_load(&s_display_refresh_count) + 1;
    int refresh_rollback_suspend = atomic_load(&s_screen_suspend_count) + 1;
    atomic_store(&s_fail_display_refresh, true);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    _wait_for_count(&s_display_refresh_count, failed_refresh);
    _wait_for_count(&s_screen_suspend_count, refresh_rollback_suspend);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_adapter_sleeping));
    atomic_store(&s_fail_display_refresh, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int failed_touch_enable = atomic_load(&s_touch_enable_count) + 1;
    int touch_enable_rollback_suspend =
        atomic_load(&s_screen_suspend_count) + 1;
    atomic_store(&s_fail_touch_enable, true);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    _wait_for_count(&s_touch_enable_count, failed_touch_enable);
    _wait_for_count(&s_screen_suspend_count, touch_enable_rollback_suspend);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_adapter_sleeping));
    assert(!atomic_load(&s_logical_touch_enabled));
    atomic_store(&s_fail_touch_enable, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_logical_touch_enabled));

    /* A failed lifecycle PAUSE after RESUME must not pause the adapter or rail. */
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int adapter_before_failed_pause = atomic_load(&s_adapter_pause_count);
    int suspend_before_failed_adapter_rollback =
        atomic_load(&s_screen_suspend_count);
    int prepare_before_failed_adapter_rollback =
        atomic_load(&s_screen_resume_count);
    int refresh_before_failed_adapter_rollback =
        atomic_load(&s_display_refresh_count) + 1;
    atomic_store(&s_fail_display_refresh, true);
    atomic_store(&s_fail_lifecycle_pause, true);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    _wait_for_count(&s_display_refresh_count,
                    refresh_before_failed_adapter_rollback);
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(!atomic_load(&s_adapter_sleeping));
    assert(atomic_load(&s_adapter_pause_count) ==
           adapter_before_failed_pause);
    assert(atomic_load(&s_screen_suspend_count) ==
           suspend_before_failed_adapter_rollback);
    assert(atomic_load(&s_screen_resume_count) ==
           prepare_before_failed_adapter_rollback + 1);
    assert(!app_manager_control_notify_touch_activity_from_isr());
    atomic_store(&s_fail_display_refresh, false);
    atomic_store(&s_fail_lifecycle_pause, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(app_manager_control_notify_touch_activity_from_isr());

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int failed_brightness = atomic_load(&s_brightness_restore_count) + 1;
    int brightness_rollback_suspend = atomic_load(&s_screen_suspend_count);
    adapter_before_failed_pause = atomic_load(&s_adapter_pause_count);
    atomic_store(&s_fail_brightness_restore, true);
    atomic_store(&s_fail_lifecycle_pause, true);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    _wait_for_count(&s_brightness_restore_count, failed_brightness);
    usleep(20000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(!atomic_load(&s_adapter_sleeping));
    assert(atomic_load(&s_adapter_pause_count) ==
           adapter_before_failed_pause);
    assert(atomic_load(&s_screen_suspend_count) ==
           brightness_rollback_suspend);
    assert(!app_manager_control_notify_touch_activity_from_isr());
    atomic_store(&s_fail_brightness_restore, false);
    atomic_store(&s_fail_lifecycle_pause, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(app_manager_control_notify_touch_activity_from_isr());

    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int failed_commit = atomic_load(&s_screen_commit_count) + 1;
    int commit_rollback_suspend = atomic_load(&s_screen_suspend_count);
    adapter_before_failed_pause = atomic_load(&s_adapter_pause_count);
    atomic_store(&s_fail_screen_commit, true);
    atomic_store(&s_fail_lifecycle_pause, true);
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    _wait_for_count(&s_screen_commit_count, failed_commit);
    usleep(20000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(!atomic_load(&s_adapter_sleeping));
    assert(atomic_load(&s_adapter_pause_count) ==
           adapter_before_failed_pause);
    assert(atomic_load(&s_screen_suspend_count) == commit_rollback_suspend);
    assert(!app_manager_control_notify_touch_activity_from_isr());
    atomic_store(&s_fail_screen_commit, false);
    atomic_store(&s_fail_lifecycle_pause, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(app_manager_control_notify_touch_activity_from_isr());

    /* Typed touch activity can undim, but can neither wake OFF nor survive a gate epoch. */
    uint32_t stale_touch_generation =
        app_manager_control_touch_generation_for_test();
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int resume_before_off_touch = atomic_load(&s_screen_resume_count);
    assert(!app_manager_control_notify_touch_activity_from_isr());
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    assert(atomic_load(&s_screen_resume_count) == resume_before_off_touch);

    app_manager_control_touch_snapshot_pause_for_test(true);
    pthread_t stale_isr_thread;
    assert(pthread_create(&stale_isr_thread, NULL,
                          _interleaved_touch_notify, NULL) == 0);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            !app_manager_control_touch_snapshot_reached_for_test(); i++)
    {
        usleep(1000);
    }
    assert(app_manager_control_touch_snapshot_reached_for_test());
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(app_manager_control_touch_generation_for_test() !=
           stale_touch_generation);

    assert(app_manager_pm_set_timeout_ms(45000) == ESP_OK);
    _set_time_ms(54007);
    wait_for_state(APP_MANAGER_PM_DIM);
    int resume_before_dim_touch = atomic_load(&s_screen_resume_count);
    app_manager_control_touch_snapshot_pause_for_test(false);
    assert(pthread_join(stale_isr_thread, NULL) == 0);
    assert(!atomic_load(&s_interleaved_touch_result));
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_DIM);
    assert(app_manager_control_notify_touch_generation_for_test(
               stale_touch_generation));
    usleep(150000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_DIM);
    assert(app_manager_control_notify_touch_activity_from_isr());
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(atomic_load(&s_screen_resume_count) == resume_before_dim_touch);

    /* Failed UI touch restore keeps the gate closed until a generic wake retries it. */
    int failed_sleep_prepare = atomic_load(&s_adapter_pause_count) + 1;
    atomic_store(&s_fail_adapter_pause, true);
    atomic_store(&s_fail_display_refresh, true);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_adapter_pause_count, failed_sleep_prepare);
    usleep(20000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    assert(!atomic_load(&s_screen_suspended));
    assert(!app_manager_control_notify_touch_activity_from_isr());
    int failed_touch_restore = atomic_load(&s_display_refresh_count) + 1;
    assert(app_manager_pm_notify_system_wake() == ESP_OK);
    _wait_for_count(&s_display_refresh_count, failed_touch_restore);
    assert(!app_manager_control_notify_touch_activity_from_isr());
    int successful_touch_restore = atomic_load(&s_display_refresh_count) + 1;
    atomic_store(&s_fail_adapter_pause, false);
    atomic_store(&s_fail_display_refresh, false);
    _wait_for_count(&s_display_refresh_count, successful_touch_restore);
    assert(app_manager_control_notify_touch_activity_from_isr());

    /* A delayed DOWN from a completed wake sequence must not suppress the
     * next independent ACTIVE sequence. */
    atomic_store(&s_block_screen_suspend, true);
    const int delayed_home_suspend = atomic_load(&s_screen_suspend_count) + 1;
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    _wait_for_count(&s_screen_suspend_count, delayed_home_suspend);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    atomic_store(&s_block_screen_suspend, false);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    _wait_for_flag_clear(&s_wake_pending);
    assert(!_app_manager_control_home_wake_is_pending());

    const int home_before_active_sequence = atomic_load(&s_run_home_count);
    const int home_posts_before_active_sequence = atomic_load(&s_ui_post_count);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_CLICK,
                     s_input_user_data);
    usleep(20000);
    _set_time_ms(54500);
    _wait_for_count(&s_run_home_count, home_before_active_sequence + 1);
    assert(atomic_load(&s_ui_post_count) ==
           home_posts_before_active_sequence + 1);

    assert(app_manager_input_inject((app_manager_key_t)99,
                                    APP_MANAGER_KEY_EVENT_CLICK) == ESP_ERR_INVALID_ARG);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    int resume_before_deinit = atomic_load(&s_screen_resume_count);
    int adapter_resume_before_deinit = atomic_load(&s_adapter_resume_count);
    int refresh_before_deinit = atomic_load(&s_display_refresh_count);
    int brightness_before_deinit = atomic_load(&s_brightness_restore_count);
    int commit_before_deinit = atomic_load(&s_screen_commit_count);
    atomic_store(&s_fail_screen_resume, true);
    assert(app_manager_control_deinit() == ESP_FAIL);
    assert(atomic_load(&s_screen_suspended));
    assert(atomic_load(&s_adapter_sleeping));
    assert(atomic_load(&s_adapter_resume_count) ==
           adapter_resume_before_deinit);
    assert(app_manager_pm_notify_user_activity() == ESP_ERR_INVALID_STATE);

    const int resume_during_failed_stop =
        atomic_load(&s_screen_resume_count);
    const int adapter_during_failed_stop =
        atomic_load(&s_adapter_resume_count);
    const int refresh_during_failed_stop =
        atomic_load(&s_display_refresh_count);
    const int commit_during_failed_stop = atomic_load(&s_screen_commit_count);
    const int brightness_during_failed_stop =
        atomic_load(&s_brightness_restore_count);
    const int suspend_during_failed_stop =
        atomic_load(&s_screen_suspend_count);
    const int home_during_failed_stop = atomic_load(&s_run_home_count);
    const uint32_t power_click =
        POWER_PENDING_EVENT(APP_MANAGER_KEY_EVENT_CLICK);
    atomic_store(&s_wake_pending, true);
    atomic_store(&s_power_pending_events, power_click);
    atomic_store(&s_power_pending_wake, true);
    atomic_store(&s_power_input_pending, power_click);
    atomic_store(&s_touch_restore_pending, true);
    atomic_store(&s_touch_pending_generation,
                 atomic_load(&s_touch_generation));
    atomic_store(&s_touch_pending, true);
    atomic_store(&s_brightness_temp_pending, true);
    atomic_store(&s_standby_commit_pending, true);
    atomic_store(&s_home_sequence_state, HOME_SEQUENCE_WAKE_MASK | 9U);
    _home_click_fallback_push(9U, 9000000);
    const control_command_t queued_resume = {.type = CONTROL_RESUME};
    assert(xQueueSend(s_queue, &queued_resume, 0) == pdTRUE);
    usleep(250000);
    assert(atomic_load(&s_screen_resume_count) == resume_during_failed_stop);
    assert(atomic_load(&s_adapter_resume_count) == adapter_during_failed_stop);
    assert(atomic_load(&s_display_refresh_count) == refresh_during_failed_stop);
    assert(atomic_load(&s_screen_commit_count) == commit_during_failed_stop);
    assert(atomic_load(&s_brightness_restore_count) ==
           brightness_during_failed_stop);
    assert(atomic_load(&s_screen_suspend_count) == suspend_during_failed_stop);
    assert(atomic_load(&s_run_home_count) == home_during_failed_stop);
    assert(!atomic_load(&s_wake_pending));
    assert(atomic_load(&s_power_pending_events) == 0U);
    assert(!atomic_load(&s_power_pending_wake));
    assert(atomic_load(&s_power_input_pending) == 0U);
    assert(!atomic_load(&s_touch_restore_pending));
    assert(!atomic_load(&s_touch_pending));
    assert(!atomic_load(&s_brightness_temp_pending));
    assert(!atomic_load(&s_standby_commit_pending));
    assert(atomic_load(&s_home_sequence_state) == 1U);
    assert(atomic_load(&s_home_click_state) == APP_MANAGER_HOME_CLICK_IDLE);
    assert(atomic_load(&s_home_click_generation) == 0U);
    assert(_home_click_fallback_count() == 0U);

    atomic_store(&s_fail_screen_resume, false);
    assert(app_manager_control_deinit() == ESP_OK);
    assert(atomic_load(&s_screen_resume_count) == resume_before_deinit + 2);
    assert(atomic_load(&s_adapter_resume_count) ==
           adapter_resume_before_deinit + 1);
    assert(atomic_load(&s_display_refresh_count) == refresh_before_deinit);
    assert(atomic_load(&s_brightness_restore_count) == brightness_before_deinit);
    assert(atomic_load(&s_screen_commit_count) == commit_before_deinit);
    assert(atomic_load(&s_screen_suspended));
    assert(!atomic_load(&s_adapter_sleeping));
    assert(app_manager_pm_notify_user_activity() == ESP_ERR_INVALID_STATE);

    /* Shutdown rebuilds only the layers required by each partial state. */
    assert(app_manager_control_init(&config) == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    atomic_store(&s_screen_suspended, true);
    atomic_store(&s_adapter_sleeping, false);
    int mismatch_resume_count = atomic_load(&s_screen_resume_count) + 1;
    int mismatch_adapter_count = atomic_load(&s_adapter_resume_count);
    refresh_before_deinit = atomic_load(&s_display_refresh_count);
    brightness_before_deinit = atomic_load(&s_brightness_restore_count);
    commit_before_deinit = atomic_load(&s_screen_commit_count);
    assert(app_manager_control_deinit() == ESP_OK);
    assert(atomic_load(&s_screen_resume_count) == mismatch_resume_count);
    assert(atomic_load(&s_adapter_resume_count) == mismatch_adapter_count);
    assert(atomic_load(&s_display_refresh_count) == refresh_before_deinit);
    assert(atomic_load(&s_brightness_restore_count) == brightness_before_deinit);
    assert(atomic_load(&s_screen_commit_count) == commit_before_deinit);
    assert(atomic_load(&s_screen_suspended));

    assert(app_manager_control_init(&config) == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    atomic_store(&s_screen_suspended, false);
    atomic_store(&s_adapter_sleeping, true);
    mismatch_resume_count = atomic_load(&s_screen_resume_count);
    mismatch_adapter_count = atomic_load(&s_adapter_resume_count) + 1;
    refresh_before_deinit = atomic_load(&s_display_refresh_count);
    brightness_before_deinit = atomic_load(&s_brightness_restore_count);
    commit_before_deinit = atomic_load(&s_screen_commit_count);
    assert(app_manager_control_deinit() == ESP_OK);
    assert(atomic_load(&s_screen_resume_count) == mismatch_resume_count);
    assert(atomic_load(&s_adapter_resume_count) == mismatch_adapter_count);
    assert(atomic_load(&s_display_refresh_count) == refresh_before_deinit);
    assert(atomic_load(&s_brightness_restore_count) == brightness_before_deinit);
    assert(atomic_load(&s_screen_commit_count) == commit_before_deinit);
    assert(!atomic_load(&s_screen_suspended));
    assert(!atomic_load(&s_adapter_sleeping));

    assert(app_manager_control_init(&config) == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    atomic_store(&s_screen_suspended, false);
    atomic_store(&s_adapter_sleeping, false);
    mismatch_resume_count = atomic_load(&s_screen_resume_count);
    mismatch_adapter_count = atomic_load(&s_adapter_resume_count);
    refresh_before_deinit = atomic_load(&s_display_refresh_count);
    brightness_before_deinit = atomic_load(&s_brightness_restore_count);
    commit_before_deinit = atomic_load(&s_screen_commit_count);
    assert(app_manager_control_deinit() == ESP_OK);
    assert(atomic_load(&s_screen_resume_count) == mismatch_resume_count);
    assert(atomic_load(&s_adapter_resume_count) == mismatch_adapter_count);
    assert(atomic_load(&s_display_refresh_count) == refresh_before_deinit);
    assert(atomic_load(&s_brightness_restore_count) == brightness_before_deinit);
    assert(atomic_load(&s_screen_commit_count) == commit_before_deinit);

    atomic_store(&s_fail_brightness_restore, true);
    assert(app_manager_control_init(&config) == ESP_FAIL);
    assert(s_input_callback == NULL);
    assert(app_manager_control_open_admission() == ESP_ERR_INVALID_STATE);
    atomic_store(&s_fail_brightness_restore, false);
    assert(app_manager_control_init(&config) == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    assert(app_manager_control_deinit() == ESP_OK);

    assert(app_manager_control_init(&config) == ESP_OK);
    atomic_store(&s_fail_input_register, true);
    assert(app_manager_startup_commit() == ESP_FAIL);
    assert(!s_startup_touch_enabled);
    assert(s_input_callback == NULL);
    atomic_store(&s_fail_input_register, false);
    assert(app_manager_control_deinit() == ESP_OK);

    assert(app_manager_control_init(&config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    atomic_store(&s_input_register_entered, false);
    atomic_store(&s_block_input_register, true);
    control_thread_result_t open_thread = {.result = ESP_FAIL};
    pthread_t opener;
    assert(pthread_create(&opener, NULL, _open_admission_thread,
                          &open_thread) == 0);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            !atomic_load(&s_input_register_entered); ++i)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_input_register_entered));

    control_thread_result_t deinit_thread = {.result = ESP_FAIL};
    pthread_t deinitializer;
    assert(pthread_create(&deinitializer, NULL, _control_deinit_thread,
                          &deinit_thread) == 0);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_lifecycle_state) != CONTROL_DEINITIALIZING; ++i)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_lifecycle_state) == CONTROL_DEINITIALIZING);
    atomic_store(&s_block_input_register, false);
    assert(pthread_join(opener, NULL) == 0);
    assert(pthread_join(deinitializer, NULL) == 0);
    assert(open_thread.result == ESP_ERR_INVALID_STATE);
    assert(deinit_thread.result == ESP_OK);
    assert(s_input_callback == NULL);
    assert(!atomic_load(&s_control_admitted));

    assert(app_manager_control_init(&config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    atomic_store(&s_input_unregister_entered, false);
    atomic_store(&s_block_input_unregister, true);
    control_thread_result_t first_deinit = {.result = ESP_FAIL};
    pthread_t first_deinitializer;
    assert(pthread_create(&first_deinitializer, NULL,
                          _control_deinit_thread, &first_deinit) == 0);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            !atomic_load(&s_input_unregister_entered); ++i)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_input_unregister_entered));
    assert(app_manager_control_deinit() == ESP_ERR_INVALID_STATE);
    atomic_store(&s_block_input_unregister, false);
    assert(pthread_join(first_deinitializer, NULL) == 0);
    assert(first_deinit.result == ESP_OK);
    assert(s_input_callback == NULL);

    /* A failed control initialization must not leave a stale capability bit. */
    host_semaphore_test_reset();
    host_semaphore_fail_create_on(1U);
    assert(app_manager_control_init(&config) == ESP_ERR_NO_MEM);
    assert(!app_manager_pm_is_standby_supported());
    host_semaphore_test_reset();

    app_manager_config_t invalid_standby = config;
    memset(&invalid_standby.standby_ops, 0, sizeof(invalid_standby.standby_ops));
    invalid_standby.standby_supported = true;
    assert(app_manager_control_init(&invalid_standby) == ESP_ERR_INVALID_ARG);
    assert(!app_manager_pm_is_standby_supported());

    /* A board without standby must reject the capability at the API boundary
     * while keeping the screen-off path fully functional. */
    s_nv_standby_timeout = 1000U;
    s_nv_standby_timeout_valid = true;
    app_manager_config_t no_standby = config;
    memset(&no_standby.standby_ops, 0, sizeof(no_standby.standby_ops));
    no_standby.standby_supported = false;
    assert(app_manager_control_init(&no_standby) == ESP_OK);
    assert(!app_manager_pm_is_standby_supported());
    assert(app_manager_pm_get_standby_delay_ms() == -1);
    assert(app_manager_pm_set_standby_delay_ms(5000) ==
           ESP_ERR_NOT_SUPPORTED);
    assert(app_manager_pm_set_standby_delay_ms(-1) == ESP_OK);
    assert(app_manager_pm_set_standby_delay_ms_async(5000) ==
           ESP_ERR_NOT_SUPPORTED);
    assert(app_manager_pm_set_standby_delay_ms_async(-1) == ESP_OK);
    assert(app_manager_pm_request_standby() == ESP_ERR_NOT_SUPPORTED);
    assert(app_manager_control_open_admission() == ESP_OK);
    const int unsupported_standby_before =
        atomic_load(&s_standby_request_count);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    usleep(150000);
    assert(atomic_load(&s_standby_request_count) ==
           unsupported_standby_before);
    assert(app_manager_control_deinit() == ESP_OK);
    assert(!app_manager_pm_is_standby_supported());

    /* Configurable key bindings: defaults, persistence and gesture mapping. */
    _set_time_ms(0);
    s_nv_keymap_valid = false;
    s_nv_keymap_size = 0U;
    atomic_store(&s_fail_nv_write, false);
    atomic_store(&s_screen_suspended, false);
    atomic_store(&s_adapter_sleeping, false);
    atomic_store(&s_fail_screen_resume, false);
    atomic_store(&s_block_screen_suspend, false);
    app_manager_config_t key_config = no_standby;
    key_config.key_action_ops =
        (app_manager_key_action_ops_t)
    {
        .get_volume = _fake_get_volume,
        .set_volume_persisted = _fake_set_volume_persisted,
        .get_mute = _fake_get_mute,
        .set_mute = _fake_set_mute,
    };
    app_manager_config_t no_audio_config = key_config;
    memset(&no_audio_config.key_action_ops, 0,
           sizeof(no_audio_config.key_action_ops));

    assert(app_manager_control_init(&no_audio_config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    assert(!app_manager_key_action_is_supported(
               APP_MANAGER_KEY_ACTION_VOLUME_UP));
    assert(!app_manager_key_action_is_supported(
               APP_MANAGER_KEY_ACTION_MUTE_TOGGLE));
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_SINGLE,
               APP_MANAGER_KEY_ACTION_VOLUME_UP) == ESP_ERR_NOT_SUPPORTED);
    app_manager_key_action_t bound = APP_MANAGER_KEY_ACTION_NONE;
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_HOME_DEFAULT);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_DOUBLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_TASK_SWITCHER);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_LONG,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_NONE);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_POWER,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_SCREEN_TOGGLE);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_POWER,
                                       APP_MANAGER_KEY_GESTURE_DOUBLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_NONE);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_POWER,
                                       APP_MANAGER_KEY_GESTURE_LONG,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_POWER_MENU);
    for (int sequence = 1; sequence <= 2; ++sequence)
    {
        if (sequence == 2)
        {
            _power_click_active();
            wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
        }
        s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_DOWN, s_input_user_data);
        s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_LONG_PRESS, s_input_user_data);
        s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_UP, s_input_user_data);
        _wait_for_count(&s_power_menu_count, sequence);
        wait_for_state(APP_MANAGER_PM_ACTIVE);
    }
    assert(app_manager_control_deinit() == ESP_OK);

    assert(app_manager_control_init(&key_config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    assert(app_manager_key_action_is_supported(
               APP_MANAGER_KEY_ACTION_VOLUME_UP));
    assert(app_manager_key_action_is_supported(
               APP_MANAGER_KEY_ACTION_MUTE_TOGGLE));
    s_nv_keymap_valid = false;
    s_nv_keymap_size = 0U;
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_SINGLE,
               APP_MANAGER_KEY_ACTION_BRIGHTNESS_DOWN) == ESP_OK);
    _wait_for_keymap_saved();
    assert(s_nv_keymap[0] == APP_MANAGER_KEYMAP_BLOB_VERSION);
    assert(s_nv_keymap[1] == APP_MANAGER_KEY_ACTION_BRIGHTNESS_DOWN);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_BRIGHTNESS_DOWN);

    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_SINGLE,
               APP_MANAGER_KEY_ACTION_HOME_DEFAULT) == ESP_OK);
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_SINGLE,
               APP_MANAGER_KEY_ACTION_BRIGHTNESS_UP) == ESP_OK);
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_DOUBLE,
               APP_MANAGER_KEY_ACTION_CONTROL_CENTER) == ESP_OK);
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_LONG,
               APP_MANAGER_KEY_ACTION_MUTE_TOGGLE) == ESP_OK);
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_LONG,
               APP_MANAGER_KEY_ACTION_SCREEN_TOGGLE) == ESP_OK);

    const int brightness_before =
        atomic_load(&s_hardware_brightness);
    const int center_before = atomic_load(&s_control_center_nav_count);
    _set_time_ms(1000);
    _power_click_active();
    usleep(50000);
    assert(atomic_load(&s_hardware_brightness) == brightness_before);
    assert(atomic_load(&s_control_center_nav_count) == center_before);
    _set_time_ms(1360);
    for (int i = 0; i < CONTROL_TEST_WAIT_MS &&
            atomic_load(&s_hardware_brightness) == brightness_before; i++)
    {
        usleep(1000);
    }
    assert(atomic_load(&s_hardware_brightness) != brightness_before);
    assert(atomic_load(&s_control_center_nav_count) == center_before);

    const int brightness_before_double =
        atomic_load(&s_hardware_brightness);
    _set_time_ms(2000);
    _power_click_active();
    usleep(20000);
    _set_time_ms(2100);
    _power_click_active();
    usleep(50000);
    assert(atomic_load(&s_control_center_nav_count) == center_before + 1);
    assert(atomic_load(&s_hardware_brightness) == brightness_before_double);

    const bool muted_before = s_fake_muted;
    _set_time_ms(3000);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_LONG_PRESS,
                     s_input_user_data);
    usleep(50000);
    assert(s_fake_muted == !muted_before);

    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_LONG,
               APP_MANAGER_KEY_ACTION_VOLUME_UP) == ESP_OK);
    const int volume_before = s_fake_volume;
    _set_time_ms(4000);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_LONG_PRESS,
                     s_input_user_data);
    usleep(50000);
    assert(s_fake_volume == (volume_before > 90 ? 100 : volume_before + 10));

    /* A key at either limit cannot turn a transient preview into a boot setting.
     * A pair of real key steps back to the same value revokes the old edit. */
    const app_manager_control_center_ops_t editor =
    {
        .get_volume = _fake_get_volume,
        .set_volume = _fake_set_volume_persisted,
        .set_volume_persisted = _fake_set_volume_persisted,
    };
    uint8_t percent;
    uint32_t revision;
    const unsigned writes = s_volume_writes;
    s_fake_volume = 100;
    assert(app_manager_keymap_apply_audio(APP_MANAGER_KEY_ACTION_VOLUME_UP) == ESP_OK);
    s_fake_volume = 0;
    assert(app_manager_keymap_apply_audio(APP_MANAGER_KEY_ACTION_VOLUME_DOWN) == ESP_OK);
    assert(s_volume_writes == writes);
    s_fake_volume = 65;
    assert(app_manager_volume_read(&editor, &percent, &revision) == ESP_OK && percent == 65U);
    assert(app_manager_keymap_apply_audio(APP_MANAGER_KEY_ACTION_VOLUME_UP) == ESP_OK);
    assert(app_manager_keymap_apply_audio(APP_MANAGER_KEY_ACTION_VOLUME_DOWN) == ESP_OK);
    assert(s_fake_volume == 65 && s_volume_writes == writes + 2U);
    assert(app_manager_volume_edit(&editor, revision, 60U, false) == ESP_ERR_INVALID_STATE);
    assert(app_manager_volume_edit(&editor, revision, 78U, true) == ESP_ERR_INVALID_STATE);
    assert(s_fake_volume == 65 && s_volume_writes == writes + 2U);

    /* Long press bound to SCREEN_TOGGLE sleeps the panel; the next power
     * gesture only wakes and never runs the bound single-click action. */
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_LONG,
               APP_MANAGER_KEY_ACTION_SCREEN_TOGGLE) == ESP_OK);
    _set_time_ms(5000);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_LONG_PRESS,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    /* The release of the same long press must not wake the panel. */
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    usleep(50000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    const uint8_t brightness_before_wake =
        app_manager_screen_get_brightness();
    _set_time_ms(5500);
    _power_click_active();
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(app_manager_screen_get_brightness() == brightness_before_wake);

    /* The same long-press/release rule applies to HOME. */
    _set_time_ms(5600);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_LONG_PRESS,
                     s_input_user_data);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_UP,
                     s_input_user_data);
    usleep(50000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_SCREEN_OFF);
    _set_time_ms(5700);
    _home_click_active();
    wait_for_state(APP_MANAGER_PM_ACTIVE);

    /* A long press that started while asleep wakes only and never runs the
     * bound long-press action. */
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    _set_time_ms(5800);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_DOWN,
                     s_input_user_data);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_LONG_PRESS,
                     s_input_user_data);
    usleep(100000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);

    /* Pressing two different keys inside one window never pairs into a
     * double click. */
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_DOUBLE,
               APP_MANAGER_KEY_ACTION_BACK) == ESP_OK);
    const int back_before = atomic_load(&s_back_nav_count);
    const int center_before_cross = atomic_load(&s_control_center_nav_count);
    _set_time_ms(6000);
    _home_click_active();
    usleep(20000);
    _set_time_ms(6100);
    _power_click_active();
    usleep(50000);
    assert(atomic_load(&s_back_nav_count) == back_before);
    assert(atomic_load(&s_control_center_nav_count) == center_before_cross);
    _set_time_ms(6600);
    _home_click_active();
    usleep(20000);
    _set_time_ms(6700);
    _home_click_active();
    usleep(50000);
    assert(atomic_load(&s_back_nav_count) == back_before + 1);

    /* Long-press and direct double-click dispatch obey the exclusive flow. */
    atomic_store(&g_host_lifecycle_exclusive, true);
    const int center_before_exclusive =
        atomic_load(&s_control_center_nav_count);
    _set_time_ms(7000);
    s_input_callback(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_LONG_PRESS,
                     s_input_user_data);
    usleep(50000);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    s_input_callback(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_DOUBLE_CLICK,
                     s_input_user_data);
    usleep(50000);
    assert(atomic_load(&s_control_center_nav_count) ==
           center_before_exclusive);
    atomic_store(&g_host_lifecycle_exclusive, false);

    /* Persisted bindings survive a reinitialization; an invalid blob falls
     * back to defaults. */
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_SINGLE,
               APP_MANAGER_KEY_ACTION_BRIGHTNESS_DOWN) == ESP_OK);
    usleep(50000);
    assert(app_manager_control_deinit() == ESP_OK);
    assert(app_manager_control_init(&key_config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_BRIGHTNESS_DOWN);
    assert(app_manager_control_deinit() == ESP_OK);

    s_nv_keymap_valid = true;
    s_nv_keymap_size = APP_MANAGER_KEYMAP_BLOB_SIZE;
    s_nv_keymap[0] = APP_MANAGER_KEYMAP_BLOB_VERSION + 1U;
    assert(app_manager_control_init(&key_config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_HOME_DEFAULT);
    assert(app_manager_key_binding_reset_defaults() == ESP_OK);
    assert(app_manager_control_deinit() == ESP_OK);

    /* A persisted audio action is coerced to NONE when the build has no
     * audio callbacks, and loads unchanged when the callbacks exist. */
    memset(s_nv_keymap, 0, sizeof(s_nv_keymap));
    s_nv_keymap_valid = true;
    s_nv_keymap_size = APP_MANAGER_KEYMAP_BLOB_SIZE;
    s_nv_keymap[0] = APP_MANAGER_KEYMAP_BLOB_VERSION;
    s_nv_keymap[1U + (size_t)APP_MANAGER_KEY_POWER *
                APP_MANAGER_KEY_GESTURE_COUNT +
                APP_MANAGER_KEY_GESTURE_SINGLE] =
                    APP_MANAGER_KEY_ACTION_VOLUME_UP;
    assert(app_manager_control_init(&no_audio_config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_POWER,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_NONE);
    assert(app_manager_control_deinit() == ESP_OK);

    assert(app_manager_control_init(&key_config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_POWER,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_VOLUME_UP);
    assert(app_manager_control_deinit() == ESP_OK);

    /* v1 migration maps only POWER long NONE to POWER_MENU. */
    const size_t power_long_offset = 1U + (size_t)APP_MANAGER_KEY_POWER *
                                     APP_MANAGER_KEY_GESTURE_COUNT + APP_MANAGER_KEY_GESTURE_LONG;
    memset(s_nv_keymap, 0, sizeof(s_nv_keymap));
    s_nv_keymap_valid = true;
    s_nv_keymap_size = APP_MANAGER_KEYMAP_BLOB_SIZE;
    s_nv_keymap[0] = 1U;
    s_nv_keymap[1] = APP_MANAGER_KEY_ACTION_BRIGHTNESS_DOWN;
    s_nv_keymap[power_long_offset] = APP_MANAGER_KEY_ACTION_NONE;
    app_manager_keymap_load();
    assert(app_manager_keymap_get(APP_MANAGER_KEY_POWER,
                                  APP_MANAGER_KEY_GESTURE_LONG) ==
           APP_MANAGER_KEY_ACTION_POWER_MENU);
    assert(app_manager_keymap_get(APP_MANAGER_KEY_HOME,
                                  APP_MANAGER_KEY_GESTURE_SINGLE) ==
           APP_MANAGER_KEY_ACTION_BRIGHTNESS_DOWN);
    assert(s_nv_keymap_size == APP_MANAGER_KEYMAP_BLOB_SIZE);
    assert(s_nv_keymap[0] == APP_MANAGER_KEYMAP_BLOB_VERSION);
    assert(s_nv_keymap[power_long_offset] ==
           APP_MANAGER_KEY_ACTION_POWER_MENU);

    s_nv_keymap[0] = 1U;
    s_nv_keymap[power_long_offset] = APP_MANAGER_KEY_ACTION_BACK;
    app_manager_keymap_load();
    assert(app_manager_keymap_get(APP_MANAGER_KEY_POWER,
                                  APP_MANAGER_KEY_GESTURE_LONG) ==
           APP_MANAGER_KEY_ACTION_BACK);

    /* Corrupt v1 action bytes fall back to defaults without saving. */
    s_nv_keymap[0] = 1U;
    s_nv_keymap[2] = (uint8_t)APP_MANAGER_KEY_ACTION_COUNT;
    app_manager_keymap_load();
    assert(app_manager_keymap_get(APP_MANAGER_KEY_HOME,
                                  APP_MANAGER_KEY_GESTURE_SINGLE) ==
           APP_MANAGER_KEY_ACTION_HOME_DEFAULT);
    assert(app_manager_keymap_get(APP_MANAGER_KEY_POWER,
                                  APP_MANAGER_KEY_GESTURE_LONG) ==
           APP_MANAGER_KEY_ACTION_POWER_MENU);
    assert(s_nv_keymap[0] == 1U);

    /* Explicit v2 NONE is preserved rather than re-migrated. */
    memset(s_nv_keymap, 0, sizeof(s_nv_keymap));
    s_nv_keymap[0] = 2U;
    app_manager_keymap_load();
    assert(app_manager_keymap_get(APP_MANAGER_KEY_POWER,
                                  APP_MANAGER_KEY_GESTURE_LONG) ==
           APP_MANAGER_KEY_ACTION_NONE);
    app_manager_keymap_reset_defaults_local();

    /* Mosaico maps AI to HOME and BOOT to logical POWER. */
    s_nv_keymap_valid = false;
    s_nv_keymap_size = 0U;
    app_manager_config_t ai_config = key_config;
    ai_config.device_info.ai_key = true;
    ai_config.haptic_output = _haptic;
    ai_config.pm_callbacks.take_motion = _take_motion;
    assert(app_manager_control_init(&ai_config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    bool haptics, raise, flip;
    uint8_t strength;
    assert(app_manager_motion_get(&raise, &flip) == ESP_OK && raise && !flip);
    assert(app_manager_motion_set(false, true) == ESP_OK);
    assert(app_manager_haptics_get(&haptics, &strength) == ESP_OK && haptics && strength == 2);
    assert(app_manager_haptics_set(true, 4) == ESP_ERR_INVALID_ARG);
    assert(app_manager_haptics_set(true, 3) == ESP_OK);
    assert(atomic_load(&s_haptic_count) == 1 && atomic_load(&s_last_strength) == 3);
    assert(app_manager_haptics_set(false, 3) == ESP_OK);
    app_manager_haptics_play(APP_MANAGER_HAPTIC_ALERT);
    assert(atomic_load(&s_haptic_count) == 1);
    /* Power preparation drains writes admitted by the UI before teardown. */
    const uint32_t sequence = app_manager_control_prepare_power();
    for (unsigned attempt = 0; attempt < 500 && !app_manager_control_power_ready(sequence); ++attempt)
    {
        usleep(1000);
    }
    assert(app_manager_control_power_ready(sequence));
    assert(app_manager_control_deinit() == ESP_OK);
    assert(app_manager_control_init(&ai_config) == ESP_OK);
    assert(app_manager_display_enable_startup_touch() == ESP_OK);
    assert(app_manager_control_open_admission() == ESP_OK);
    assert(app_manager_haptics_get(&haptics, &strength) == ESP_OK && !haptics && strength == 3);
    assert(app_manager_haptics_set(true, strength) == ESP_OK);
    assert(app_manager_motion_get(&raise, &flip) == ESP_OK && !raise && flip);
    assert(app_manager_motion_set(true, true) == ESP_OK);
    app_manager_pm_hold_display(APP_MANAGER_PM_HOLD_UNTIL_RELEASE);
    atomic_store(&s_flip_detected, true);
    _wait_for_flag_clear(&s_flip_detected);
    assert(app_manager_pm_get_state() == APP_MANAGER_PM_ACTIVE);
    app_manager_pm_hold_display(0);
    atomic_store(&s_flip_detected, true);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    atomic_store(&s_raise_detected, true);
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_HOME_DEFAULT);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_DOUBLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_TASK_SWITCHER);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_LONG,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_POWER_MENU);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_POWER,
                                       APP_MANAGER_KEY_GESTURE_SINGLE, &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_SCREEN_TOGGLE);
    assert(app_manager_keymap_get(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_DOUBLE) ==
           APP_MANAGER_KEY_ACTION_NONE);
    assert(app_manager_keymap_get(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_LONG) ==
           APP_MANAGER_KEY_ACTION_NONE);

    /* A wake-only click does not run a rebound action; resetting restores the
     * AI defaults. */
    assert(app_manager_key_binding_set(
               APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_SINGLE,
               APP_MANAGER_KEY_ACTION_BACK) == ESP_OK);
    _wait_for_keymap_saved();
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_BACK);
    _set_time_ms(0);
    assert(app_manager_pm_request_screen_off() == ESP_OK);
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    const int back_before_ai_wake = atomic_load(&s_back_nav_count);
    _set_time_ms(100);
    _home_click_active();
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    usleep(50000);
    assert(atomic_load(&s_back_nav_count) == back_before_ai_wake);
    assert(atomic_load(&s_haptic_count) == 2);
    assert(app_manager_key_binding_reset_defaults() == ESP_OK);
    usleep(50000);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_HOME_DEFAULT);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_DOUBLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_TASK_SWITCHER);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_HOME,
                                       APP_MANAGER_KEY_GESTURE_LONG,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_POWER_MENU);
    assert(app_manager_key_binding_get(APP_MANAGER_KEY_POWER,
                                       APP_MANAGER_KEY_GESTURE_SINGLE,
                                       &bound) == ESP_OK);
    assert(bound == APP_MANAGER_KEY_ACTION_SCREEN_TOGGLE);
    _power_click_active();
    wait_for_state(APP_MANAGER_PM_SCREEN_OFF);
    _power_click_active();
    wait_for_state(APP_MANAGER_PM_ACTIVE);
    assert(app_manager_control_deinit() == ESP_OK);

    /* Upgrade an AI-only profile, then explicitly disable BOOT across restart. */
    memset(s_nv_keymap, 0, sizeof(s_nv_keymap));
    s_nv_keymap[0] = 2U;
    s_nv_keymap[1] = APP_MANAGER_KEY_ACTION_BACK;
    s_nv_keymap_size = APP_MANAGER_KEYMAP_BLOB_SIZE;
    s_nv_keymap_valid = true;
    assert(app_manager_control_init(&ai_config) == ESP_OK);
    assert(s_nv_keymap[0] == APP_MANAGER_KEYMAP_BLOB_VERSION);
    assert(app_manager_keymap_get(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_GESTURE_SINGLE) ==
           APP_MANAGER_KEY_ACTION_BACK);
    assert(app_manager_keymap_get(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_SINGLE) ==
           APP_MANAGER_KEY_ACTION_SCREEN_TOGGLE);
    assert(app_manager_control_open_admission() == ESP_OK);
    s_nv_keymap_valid = false;
    assert(app_manager_key_binding_set(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_SINGLE,
                                       APP_MANAGER_KEY_ACTION_NONE) == ESP_OK);
    _wait_for_keymap_saved();
    assert(app_manager_control_deinit() == ESP_OK);
    assert(app_manager_control_init(&ai_config) == ESP_OK);
    assert(app_manager_keymap_get(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_GESTURE_SINGLE) ==
           APP_MANAGER_KEY_ACTION_NONE);
    assert(app_manager_control_deinit() == ESP_OK);
    _test_battery_saver(&config);

    puts("app-control production-core tests passed");
    return 0;
}
