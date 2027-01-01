#define DBG_TAG "app_control"
#ifndef HOST_TEST
    #include "mt_log.h"
#else
    #include "host_control_port.h"
    #define LOG_E(fmt, ...) fprintf(stderr, "[E][%s] " fmt "\n", DBG_TAG, ##__VA_ARGS__)
    #define LOG_W(fmt, ...) fprintf(stderr, "[W][%s] " fmt "\n", DBG_TAG, ##__VA_ARGS__)
    #define LOG_I(fmt, ...) ((void)0)
#endif

#include "app_manager.h"
#include "app_manager_control.h"
#include "app_manager_display.h"
#include "app_manager_keymap.h"
#include "app_manager_pm_internal.h"
#ifndef HOST_TEST
    #include "esp_timer.h"
    #if CONFIG_MAIN_PROJECT_TASK_AFFINITY_CPU0 || \
        CONFIG_MAIN_PROJECT_TASK_AFFINITY_CPU1
        #include "freertos/idf_additions.h"
    #endif
    #include "nv_storage.h"
#endif
#include <string.h>

static void _control_release_primitives(void);

app_manager_screen_ctrl_ops_t s_screen_ops;
static app_manager_input_ops_t s_input_ops;
app_manager_standby_ops_t s_standby_ops;
static atomic_bool s_standby_supported;
static uint32_t s_task_priority;
QueueHandle_t s_queue;
SemaphoreHandle_t s_call_lock;
SemaphoreHandle_t s_call_done;
SemaphoreHandle_t s_state_lock;
SemaphoreHandle_t s_volume_lock;
SemaphoreHandle_t s_task_ready;
SemaphoreHandle_t s_task_stopped;
static StaticQueue_t s_queue_storage;
static uint8_t s_queue_buffer[APP_CONTROL_QUEUE_DEPTH * sizeof(control_command_t)];
static StaticSemaphore_t s_call_lock_storage;
static StaticSemaphore_t s_call_done_storage;
static StaticSemaphore_t s_state_lock_storage;
static StaticSemaphore_t s_volume_lock_storage;
static StaticSemaphore_t s_task_ready_storage;
static StaticSemaphore_t s_task_stopped_storage;
TaskHandle_t s_task;
esp_err_t s_call_result;
app_manager_pm_state_t s_state;
int64_t s_last_activity_us;
int64_t s_screen_off_us;
int32_t s_dim_timeout_ms = APP_CONTROL_DEFAULT_DIM_MS;
int32_t s_off_timeout_ms = APP_CONTROL_DEFAULT_OFF_MS;
int32_t s_standby_timeout_ms = APP_CONTROL_DEFAULT_STANDBY_MS;
bool s_standby_now_requested;
uint8_t s_brightness = UINT8_MAX;
uint8_t s_requested_brightness;
bool s_applied_saver;
app_manager_haptic_output_t s_haptic_output;
atomic_uchar s_haptics;
app_manager_pm_callbacks_t s_pm_callbacks;
atomic_uchar s_motion_flags;
atomic_bool s_background_wake;
atomic_int s_lifecycle_state = CONTROL_UNINITIALIZED;
atomic_uint s_active_accesses;
atomic_bool s_wake_pending;
atomic_uint s_power_pending_events;
atomic_bool s_power_pending_wake;
atomic_uint s_standby_generation;
atomic_uint s_standby_bound_epoch;
atomic_uint s_standby_system_generation;
atomic_uint s_standby_commit_epoch;
atomic_uint s_standby_commit_generation;
atomic_bool s_standby_commit_pending;
atomic_bool s_standby_abort_pending;
atomic_uint s_power_input_pending;
atomic_bool s_touch_pending;
atomic_uint s_touch_pending_generation;
atomic_uint s_touch_generation;
atomic_bool s_touch_activity_enabled;
atomic_bool s_touch_restore_pending;
atomic_bool s_input_wake_required;
atomic_uint s_home_sequence_state;
atomic_bool s_home_inflight;
atomic_uint s_brightness_temp_value;
atomic_uint s_brightness_temp_generation;
atomic_bool s_brightness_temp_pending;
atomic_bool s_control_admitted;
static bool s_input_registered;
static atomic_flag s_deinit_busy = ATOMIC_FLAG_INIT;
bool s_power_wake_click_pending;
bool s_power_long_press_seen;
bool s_power_long_press_sleep_pending;
bool s_home_long_press_sleep_pending;
uint32_t s_home_worker_wake_generation;
atomic_uint s_home_click_state;
atomic_uint s_home_click_generation;
int64_t s_home_click_event_us;
int64_t s_home_click_deadline_us;
atomic_uint s_power_click_state;
int64_t s_power_click_event_us;
int64_t s_power_click_deadline_us;
atomic_flag s_home_click_fallback_lock = ATOMIC_FLAG_INIT;
app_manager_home_click_record_t
s_home_click_fallback[APP_MANAGER_HOME_CLICK_FALLBACK_DEPTH];
uint32_t s_home_click_fallback_head;
uint32_t s_home_click_fallback_count;
atomic_uint s_home_click_fallback_epoch;
uint32_t s_home_action_fifo[APP_MANAGER_HOME_ACTION_FIFO_DEPTH];
uint32_t s_home_action_head;
uint32_t s_home_action_count;

typedef struct control_brightness_request
{
    uint8_t brightness;
    bool persistent;
} control_brightness_request_t;

static bool _control_ready_access_begin(void)
{
    bool admitted = atomic_load(&s_lifecycle_state) == CONTROL_READY;
    if (admitted)
    {
        atomic_fetch_add(&s_active_accesses, 1U);
        admitted = atomic_load(&s_lifecycle_state) == CONTROL_READY;
        if (!admitted)
        {
            atomic_fetch_sub(&s_active_accesses, 1U);
        }
    }
    return admitted;
}

static esp_err_t _control_apply_brightness_on_ui(void *argument)
{
    const control_brightness_request_t *request = argument;
    return request->persistent ?
           s_screen_ops.set_brightness(request->brightness) :
           s_screen_ops.set_brightness_temp(request->brightness);
}

static esp_err_t _control_commit_display_on_ui(void *argument)
{
    (void)argument;
    return s_screen_ops.resume_commit();
}

esp_err_t app_manager_control_apply_brightness(uint8_t brightness,
        bool persistent)
{
    esp_err_t result = ESP_ERR_INVALID_STATE;
    const bool access_owned = _control_ready_access_begin();
    if (!access_owned || app_manager_display_is_sleeping())
    {
        goto exit;
    }
    const bool saving = s_pm_callbacks.saving && s_pm_callbacks.saving();
    const uint32_t span = UINT8_MAX - APP_MANAGER_SCREEN_BRIGHTNESS_MIN;
    const uint8_t cap = APP_MANAGER_SCREEN_BRIGHTNESS_MIN +
                        (span * APP_MANAGER_SAVER_BRIGHTNESS_PERCENT + 50U) / 100U;
    const control_brightness_request_t request =
    {
        .brightness = saving && brightness > cap ? cap : brightness,
        .persistent = persistent,
    };
    result = app_manager_ui_call(_control_apply_brightness_on_ui,
                                 (void *)&request, UINT32_MAX);
    if (result == ESP_OK)
    {
        s_requested_brightness = brightness;
        s_applied_saver = saving;
    }

exit:
    if (access_owned)
    {
        app_manager_control_access_end();
    }
    return result;
}

esp_err_t app_manager_control_commit_display(void)
{
    esp_err_t result = ESP_ERR_INVALID_STATE;
    const bool access_owned = _control_ready_access_begin();
    if (!access_owned || app_manager_display_is_sleeping())
    {
        goto exit;
    }
    result = app_manager_ui_call(_control_commit_display_on_ui,
                                 NULL, UINT32_MAX);

exit:
    if (access_owned)
    {
        app_manager_control_access_end();
    }
    return result;
}

bool app_manager_control_access_begin(void)
{
    bool admitted = atomic_load_explicit(&s_control_admitted,
                                         memory_order_acquire);
    if (admitted)
    {
        admitted = _control_ready_access_begin();
    }
    if (admitted)
    {
        admitted = atomic_load_explicit(&s_control_admitted,
                                        memory_order_acquire);
        if (!admitted)
        {
            app_manager_control_access_end();
        }
    }
    return admitted;
}

void app_manager_control_access_end(void)
{
    atomic_fetch_sub(&s_active_accesses, 1U);
}

static void _control_wait_for_accesses(void)
{
    while (atomic_load(&s_active_accesses) != 0U)
    {
#ifdef HOST_TEST
        usleep(1000);
#else
        vTaskDelay(1);
#endif
    }
}

static void _control_input_callback(app_manager_key_t key,
                                    app_manager_key_event_t event,
                                    void *user_data)
{
    (void)user_data;
    (void)app_manager_input_inject(key, event);
}

static bool _control_config_valid(const app_manager_config_t *config)
{
    if (config == NULL)
    {
        return false;
    }
    const bool standby_complete =
        config->standby_ops.request_standby != NULL &&
        config->standby_ops.cancel_standby != NULL;
    const bool standby_absent =
        config->standby_ops.request_standby == NULL &&
        config->standby_ops.cancel_standby == NULL &&
        config->standby_ops.is_standby_allowed == NULL;
    return config->screen_ops.suspend != NULL &&
           config->screen_ops.resume_prepare != NULL &&
           config->screen_ops.resume_commit != NULL &&
           config->screen_ops.is_suspended != NULL &&
           config->screen_ops.is_suspend_committed != NULL &&
           config->screen_ops.set_brightness != NULL &&
           config->screen_ops.set_brightness_temp != NULL &&
           config->input_ops.register_handler != NULL &&
           config->input_ops.unregister_handler != NULL &&
           (config->standby_supported ? standby_complete : standby_absent) &&
           config->control_task_priority > 0U &&
           config->control_task_priority < configMAX_PRIORITIES;
}

static bool _control_create_primitives(void)
{
    s_queue = xQueueCreateStatic(APP_CONTROL_QUEUE_DEPTH,
                                 sizeof(control_command_t), s_queue_buffer,
                                 &s_queue_storage);
    s_call_lock = xSemaphoreCreateMutexStatic(&s_call_lock_storage);
    s_call_done = xSemaphoreCreateBinaryStatic(&s_call_done_storage);
    s_state_lock = xSemaphoreCreateMutexStatic(&s_state_lock_storage);
    s_volume_lock = xSemaphoreCreateMutexStatic(&s_volume_lock_storage);
    s_task_ready = xSemaphoreCreateBinaryStatic(&s_task_ready_storage);
    s_task_stopped = xSemaphoreCreateBinaryStatic(&s_task_stopped_storage);
    return s_queue != NULL && s_call_lock != NULL && s_call_done != NULL &&
           s_state_lock != NULL && s_volume_lock != NULL &&
           s_task_ready != NULL && s_task_stopped != NULL;
}

static void _control_load_settings(void)
{
    uint8_t haptics;
    if (!s_haptic_output || nv_storage_get_u8(NVS_KEY_HAPTICS, &haptics) != ESP_OK ||
            haptics > (HAPTIC_ENABLED | HAPTIC_STRENGTH) || !(haptics & HAPTIC_STRENGTH))
    {
        haptics = HAPTIC_ENABLED | 2U;
    }
    atomic_store(&s_haptics, haptics);

    uint8_t motion;
    if (!s_pm_callbacks.take_motion || nv_storage_get_u8(NVS_KEY_MOTION, &motion) != ESP_OK ||
            motion > (MOTION_RAISE | MOTION_FLIP))
    {
        motion = MOTION_RAISE;
    }
    atomic_store(&s_motion_flags, motion);
    atomic_store(&s_background_wake, false);
    s_dim_timeout_ms = APP_CONTROL_DEFAULT_DIM_MS;
    s_off_timeout_ms = APP_CONTROL_DEFAULT_OFF_MS;
    s_standby_timeout_ms = APP_CONTROL_DEFAULT_STANDBY_MS;
    s_standby_now_requested = false;
    s_brightness = UINT8_MAX;
    uint32_t value;
    if (nv_storage_get_u8(NVS_KEY_BRIGHTNESS, &s_brightness) != ESP_OK)
    {
        s_brightness = UINT8_MAX;
    }
    if (nv_storage_get_u32(NVS_KEY_DIM_TIMEOUT, &value) == ESP_OK)
    {
        int32_t stored = (int32_t)value;
        if (stored >= 0)
        {
            s_dim_timeout_ms = stored;
        }
    }
    if (nv_storage_get_u32(NVS_KEY_OFF_TIMEOUT, &value) == ESP_OK)
    {
        int32_t stored = (int32_t)value;
        if (stored == -1 || stored >= s_dim_timeout_ms)
        {
            s_off_timeout_ms = stored;
        }
    }
    if (nv_storage_get_u32(NVS_KEY_STANDBY_TIMEOUT, &value) == ESP_OK)
    {
        int32_t stored = (int32_t)value;
        if (stored >= -1)
        {
            s_standby_timeout_ms = stored;
        }
    }
}

static void _control_reset_runtime_state(void)
{
    s_state = APP_MANAGER_PM_ACTIVE;
    s_last_activity_us = esp_timer_get_time();
    s_screen_off_us = 0;
    atomic_store(&s_active_accesses, 0U);
    atomic_store(&s_wake_pending, false);
    atomic_store(&s_power_pending_events, 0U);
    atomic_store(&s_power_pending_wake, false);
    atomic_store(&s_power_input_pending, 0U);
    atomic_store(&s_standby_generation, 0U);
    atomic_store(&s_standby_bound_epoch, 0U);
    atomic_store(&s_standby_system_generation, 0U);
    atomic_store(&s_standby_commit_epoch, 0U);
    atomic_store(&s_standby_commit_generation, 0U);
    atomic_store(&s_standby_commit_pending, false);
    atomic_store(&s_standby_abort_pending, false);
    atomic_store(&s_touch_pending, false);
    atomic_store(&s_touch_pending_generation, 1U);
    atomic_store(&s_touch_generation, 1U);
    atomic_store(&s_touch_activity_enabled, true);
    atomic_store(&s_touch_restore_pending, false);
    atomic_store(&s_input_wake_required, false);
    atomic_store(&s_home_sequence_state, 1U);
    atomic_store(&s_home_inflight, false);
    atomic_store(&s_home_click_state, APP_MANAGER_HOME_CLICK_IDLE);
    atomic_store(&s_home_click_generation, 0U);
    s_home_click_event_us = 0;
    s_home_click_deadline_us = 0;
    atomic_store(&s_power_click_state, APP_MANAGER_HOME_CLICK_IDLE);
    s_power_click_event_us = 0;
    s_power_click_deadline_us = 0;
    s_power_long_press_sleep_pending = false;
    s_home_long_press_sleep_pending = false;
    s_home_click_fallback_head = 0U;
    s_home_click_fallback_count = 0U;
    atomic_store(&s_home_click_fallback_epoch, 0U);
    memset(s_home_click_fallback, 0, sizeof(s_home_click_fallback));
    s_home_action_count = 0U;
    s_home_action_head = 0U;
    memset(s_home_action_fifo, 0, sizeof(s_home_action_fifo));
    atomic_store(&s_brightness_temp_value, UINT8_MAX);
    atomic_store(&s_brightness_temp_generation, 0U);
    atomic_store(&s_brightness_temp_pending, false);
    atomic_store(&s_control_admitted, false);
    s_input_registered = false;
    s_power_wake_click_pending = false;
    s_power_long_press_seen = false;
    s_home_worker_wake_generation = 0U;
}

static esp_err_t _control_start_task(void)
{
    if (xTaskCreatePinnedToCore(
                app_manager_control_task, "app_control",
                APP_CONTROL_TASK_STACK, NULL, s_task_priority, &s_task,
                CONFIG_MAIN_PROJECT_TASK_CORE_ID) != pdPASS)
    {
        return ESP_ERR_NO_MEM;
    }
#if CONFIG_MAIN_PROJECT_TASK_AFFINITY_CPU0 || \
    CONFIG_MAIN_PROJECT_TASK_AFFINITY_CPU1
    LOG_I("task affinity name=app_control core=%d",
          (int)xTaskGetCoreID(s_task));
#endif
    if (xSemaphoreTake(s_task_ready,
                       pdMS_TO_TICKS(APP_CONTROL_TASK_READY_MS)) != pdTRUE)
    {
        vTaskDelete(s_task);
        s_task = NULL;
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t app_manager_control_init(const app_manager_config_t *config)
{
    int state = atomic_load(&s_lifecycle_state);
    if (state == CONTROL_READY)
    {
        return ESP_OK;
    }
    int expected = CONTROL_UNINITIALIZED;
    if (!atomic_compare_exchange_strong(&s_lifecycle_state, &expected,
                                        CONTROL_INITIALIZING))
    {
        return ESP_ERR_INVALID_STATE;
    }
    atomic_store_explicit(&s_standby_supported, false, memory_order_release);
    if (!_control_config_valid(config))
    {
        atomic_store(&s_lifecycle_state, CONTROL_UNINITIALIZED);
        return ESP_ERR_INVALID_ARG;
    }
    s_screen_ops = config->screen_ops;
    s_input_ops = config->input_ops;
    s_standby_ops = config->standby_ops;
    s_task_priority = config->control_task_priority;
    if (!_control_create_primitives())
    {
        _control_release_primitives();
        atomic_store(&s_lifecycle_state, CONTROL_UNINITIALIZED);
        return ESP_ERR_NO_MEM;
    }

    s_haptic_output = config->haptic_output;
    s_pm_callbacks = config->pm_callbacks;
    _control_load_settings();
    app_manager_keymap_init(&config->key_action_ops, config->device_info.ai_key);
    app_manager_keymap_load();
    _control_reset_runtime_state();
    esp_err_t result = _control_start_task();
    if (result != ESP_OK)
    {
        _control_release_primitives();
        atomic_store(&s_lifecycle_state, CONTROL_UNINITIALIZED);
        return result;
    }
    atomic_store_explicit(&s_standby_supported, config->standby_supported,
                          memory_order_release);
    atomic_store(&s_lifecycle_state, CONTROL_READY);
    result = app_manager_control_apply_brightness(s_brightness, true);
    if (result != ESP_OK)
    {
        (void)app_manager_control_deinit();
    }
    return result;
}

esp_err_t app_manager_control_open_admission(void)
{
    esp_err_t result = ESP_ERR_INVALID_STATE;
    bool lock_owned = false;
    bool access_owned = _control_ready_access_begin();
    if (!access_owned)
    {
        goto exit;
    }
    xSemaphoreTake(s_call_lock, portMAX_DELAY);
    lock_owned = true;
    if (atomic_load(&s_lifecycle_state) != CONTROL_READY)
    {
        goto exit;
    }
    if (atomic_load_explicit(&s_control_admitted, memory_order_acquire))
    {
        result = ESP_OK;
        goto exit;
    }

    s_last_activity_us = esp_timer_get_time();
    result = s_input_ops.register_handler(_control_input_callback, NULL);
    if (result != ESP_OK)
    {
        goto exit;
    }
    s_input_registered = true;
    if (atomic_load(&s_lifecycle_state) != CONTROL_READY)
    {
        result = s_input_ops.unregister_handler();
        if (result == ESP_OK)
        {
            s_input_registered = false;
            result = ESP_ERR_INVALID_STATE;
        }
        goto exit;
    }
    atomic_store_explicit(&s_control_admitted, true, memory_order_release);

exit:
    if (lock_owned)
    {
        xSemaphoreGive(s_call_lock);
    }
    if (access_owned)
    {
        app_manager_control_access_end();
    }
    return result;
}

static esp_err_t _control_stop_task(void)
{
    esp_err_t result = ESP_OK;
    if (s_input_registered && s_input_ops.unregister_handler != NULL)
    {
        result = s_input_ops.unregister_handler();
        if (result != ESP_OK)
        {
            return result;
        }
        s_input_registered = false;
    }

    xSemaphoreTake(s_call_lock, portMAX_DELAY);
    (void)xSemaphoreTake(s_call_done, 0);
    (void)xSemaphoreTake(s_task_stopped, 0);
    control_command_t command =
    {
        .type = CONTROL_STOP,
        .synchronous = true,
    };
    if (xQueueSend(s_queue, &command, portMAX_DELAY) != pdTRUE)
    {
        result = ESP_ERR_NO_MEM;
    }
    else
    {
        (void)xSemaphoreTake(s_call_done, portMAX_DELAY);
        result = s_call_result;
        if (result == ESP_OK)
        {
            (void)xSemaphoreTake(s_task_stopped, portMAX_DELAY);
        }
    }
    xSemaphoreGive(s_call_lock);
    return result;
}

static void _control_release_primitives(void)
{
    if (s_task_stopped != NULL)
    {
        vSemaphoreDelete(s_task_stopped);
        s_task_stopped = NULL;
    }
    if (s_task_ready != NULL)
    {
        vSemaphoreDelete(s_task_ready);
        s_task_ready = NULL;
    }
    if (s_volume_lock != NULL)
    {
        vSemaphoreDelete(s_volume_lock);
        s_volume_lock = NULL;
    }
    if (s_state_lock != NULL)
    {
        vSemaphoreDelete(s_state_lock);
        s_state_lock = NULL;
    }
    if (s_call_done != NULL)
    {
        vSemaphoreDelete(s_call_done);
        s_call_done = NULL;
    }
    if (s_call_lock != NULL)
    {
        vSemaphoreDelete(s_call_lock);
        s_call_lock = NULL;
    }
    if (s_queue != NULL)
    {
        vQueueDelete(s_queue);
        s_queue = NULL;
    }
}

static void _control_clear_runtime(void)
{
    memset(&s_screen_ops, 0, sizeof(s_screen_ops));
    memset(&s_input_ops, 0, sizeof(s_input_ops));
    memset(&s_standby_ops, 0, sizeof(s_standby_ops));
    atomic_store_explicit(&s_standby_supported, false, memory_order_release);
    s_task_priority = 0U;
    atomic_store(&s_wake_pending, false);
    atomic_store(&s_power_pending_events, 0U);
    atomic_store(&s_power_pending_wake, false);
    atomic_store(&s_power_input_pending, 0U);
    atomic_store(&s_standby_generation, 0U);
    atomic_store(&s_standby_bound_epoch, 0U);
    atomic_store(&s_standby_system_generation, 0U);
    atomic_store(&s_standby_commit_epoch, 0U);
    atomic_store(&s_standby_commit_generation, 0U);
    atomic_store(&s_standby_commit_pending, false);
    atomic_store(&s_standby_abort_pending, false);
    atomic_store(&s_touch_pending, false);
    atomic_store(&s_touch_activity_enabled, false);
    atomic_store(&s_control_admitted, false);
    atomic_fetch_add(&s_touch_generation, 1U);
    _app_manager_control_clear_brightness_preview();
    app_manager_keymap_deinit();
    s_haptic_output = NULL;
    s_pm_callbacks = (app_manager_pm_callbacks_t)
    {
        0
    };
    s_power_wake_click_pending = false;
    s_power_long_press_seen = false;
    s_power_long_press_sleep_pending = false;
    s_home_long_press_sleep_pending = false;
    atomic_store(&s_lifecycle_state, CONTROL_UNINITIALIZED);
}

bool app_manager_pm_is_standby_supported(void)
{
    return atomic_load_explicit(&s_standby_supported, memory_order_acquire);
}

esp_err_t app_manager_control_deinit(void)
{
    esp_err_t result = ESP_ERR_INVALID_STATE;
    const bool cleanup_owned = !atomic_flag_test_and_set_explicit(
                                   &s_deinit_busy, memory_order_acquire);
    if (!cleanup_owned)
    {
        goto exit;
    }
    result = ESP_OK;
    int state = atomic_load(&s_lifecycle_state);
    if (state == CONTROL_UNINITIALIZED)
    {
        goto exit;
    }
    if (state == CONTROL_INITIALIZING)
    {
        result = ESP_ERR_INVALID_STATE;
        goto exit;
    }
    if (state == CONTROL_READY)
    {
        int expected = CONTROL_READY;
        if (!atomic_compare_exchange_strong(&s_lifecycle_state, &expected,
                                            CONTROL_DEINITIALIZING))
        {
            result = ESP_ERR_INVALID_STATE;
            goto exit;
        }
    }

    atomic_store_explicit(&s_control_admitted, false, memory_order_release);

    _control_wait_for_accesses();
    result = _control_stop_task();
    if (result != ESP_OK)
    {
        goto exit;
    }
    if (s_pm_callbacks.idle)
    {
        result = s_pm_callbacks.idle(APP_MANAGER_IDLE_EXIT);
        if (result != ESP_OK)
        {
            goto exit;
        }
    }
    _control_release_primitives();
    _control_clear_runtime();

exit:
    if (cleanup_owned)
    {
        atomic_flag_clear_explicit(&s_deinit_busy, memory_order_release);
    }
    return result;
}
