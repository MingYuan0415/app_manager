/**
 * @brief Complete public API of the application manager.
 * @note Include app_manager_types.h, app_manager_ids.h, and app_theme.h; do not
 *       include config.h. Both apps and main may include this header.
 */

#ifndef __APP_MANAGER_H__
#define __APP_MANAGER_H__

#include "app_manager_types.h"
#include "app_manager_ids.h"
#include "app_manager_image.h"
#include "app_theme.h"   /* app_theme_font_id_t */
/* struct app_manager_config is forward-declared in app_manager_types.h */

#ifdef __cplusplus
extern "C" {
#endif

/* ── Initialization and runtime ── */

/**
 * @brief Initialize the application manager.
 * @param cfg points to the configuration; its complete type is in
 *            app_manager_config.h and is needed only by main.
 * @return ESP_OK on success.
 */
esp_err_t app_manager_init(const struct app_manager_config *cfg);
/**
 * @brief Return the hardware identity supplied at initialization.
 *
 * The struct is copied, but its string fields remain caller-owned and must stay
 * valid for the application-manager lifetime.
 *
 * @return Device info while initialized; NULL before initialization, during
 *         initialization/deinitialization, and after deinit.
 */
const app_manager_device_info_t *app_manager_get_device_info(void);

/**
 * @brief Read the saved haptic preference. Both outputs are optional.
 * @return ESP_OK when supported or ESP_ERR_NOT_SUPPORTED without a motor.
 */
esp_err_t app_manager_haptics_get(bool *enabled, uint8_t *strength);

/**
 * @brief Save the switch and intensity together and preview once when enabled.
 * @param enabled Enable interaction and timer feedback.
 * @param strength One for light, two for medium, three for strong.
 * @return ESP_OK on admission or an error for invalid or unavailable settings.
 */
esp_err_t app_manager_haptics_set(bool enabled, uint8_t strength);

/** @brief Request a feedback effect subject to the saved master switch. */
void app_manager_haptics_play(app_manager_haptic_t effect);

/**
 * @brief Stop the application manager and release every owned resource.
 * @return ESP_OK when released, otherwise a retryable cleanup error.
 */
esp_err_t app_manager_deinit(void);
/**
 * @brief Report whether the application manager is initialized.
 * @return true when ready; false otherwise.
 */
bool      app_manager_is_initialized(void);

/**
 * @brief Execute one navigation request and wait for a stable presentation.
 *
 * @note This API rejects calls from the UI worker. A queued request is
 *       cancelled when timeout expires before execution. Once execution has
 *       started, it reaches a stable state before returning ESP_ERR_TIMEOUT.
 *
 * @param request is copied into the fixed command pool.
 * @param timeout_ms is the wait limit, or UINT32_MAX for no limit.
 * @return Final navigation result, timeout, or an admission error.
 */
esp_err_t app_manager_navigate(const app_manager_nav_request_t *request,
                               uint32_t timeout_ms);

/**
 * @brief Queue one navigation request without blocking the caller.
 *
 * @note completion runs exactly once on the UI worker after admission succeeds.
 *       EXIT_SELF is accepted only inside a lifecycle callback; its owner ID
 *       is captured before the callback returns.
 *
 * @param request is copied into the fixed command pool.
 * @param completion receives the final result, or NULL to ignore it.
 * @param context is passed unchanged to completion.
 * @return ESP_OK when admitted, otherwise an admission error.
 */
esp_err_t app_manager_navigate_async(const app_manager_nav_request_t *request,
                                     app_manager_nav_completion_cb_t completion,
                                     void *context);

/* ── Queries ── */

/**
 * @brief Report whether an application is active.
 * @param app_id identifies the application to query.
 * @return true when active; false otherwise or while the screen is paused.
 */
bool        app_manager_is_actived(const char *app_id);
/**
 * @brief Return the active application identifier.
 * @return Stable active identifier, or NULL when none is active or the screen
 *         is paused.
 */
const char *app_manager_get_active_app_id(void);
/**
 * @brief Report whether a page is active in an application.
 * @param app_id identifies the application.
 * @param pg_id identifies the page.
 * @return true when active; false otherwise or while the screen is paused.
 */
bool        app_page_is_actived(const char *app_id, const char *pg_id);
/**
 * @brief Report whether a page exists in an application.
 * @param app_id identifies the application.
 * @param pg_id identifies the page.
 * @return true when present; false when absent or topology queries are paused.
 * @note A false result during screen PAUSING/PAUSED does not mean the retained
 *       page instance was destroyed.
 */
bool        app_manager_is_page_present(const char *app_id, const char *pg_id);
/**
 * @brief Report whether every application is closed.
 * @return true when no application is running, including in the retained
 *         screen-PAUSED snapshot; false otherwise or during teardown.
 */
bool        app_manager_is_all_closed(void);
/**
 * @brief Return the number of running applications.
 * @return Current running-application count. While screen-PAUSED, returns the
 *         retained count captured after ONPAUSE; returns 0 during teardown.
 */
uint32_t    app_manager_get_running_apps(void);
/**
 * @brief Copy the most-recently-used background task snapshot.
 *
 * Tasks are ordered from most recently used to oldest and exclude pinned and
 * hidden applications. Records contain application metadata
 * only and do not retain screen pixels.
 *
 * @param tasks receives up to capacity copied task records.
 * @param capacity is the number of app_manager_recent_task_t slots in tasks.
 * @param count receives the number of tasks copied.
 * @return ESP_OK when the snapshot was produced, otherwise an argument or
 *         admission error. While a transition is in progress or the screen is
 *         paused, the snapshot conservatively reports zero tasks.
 */
esp_err_t   app_manager_get_recent_tasks(app_manager_recent_task_t *tasks,
        size_t capacity, size_t *count);
/**
 * @brief Copy the retained Page stack of one running application.
 *
 * Page IDs are ordered from stack bottom to current and include retained background
 * Pages, not only the current route. The call is intended for diagnostics and
 * acceptance; it must not be used to infer that a committed navigation failed.
 *
 * @param app_id identifies the application.
 * @param stack receives the copied IDs and flags.
 * @return ESP_OK when the stack is available, ESP_ERR_NOT_FOUND when the App is
 *         absent, or an argument/admission error.
 */
esp_err_t app_manager_get_page_stack(const char *app_id,
                                     app_manager_page_stack_t *stack);
/**
 * @brief Report whether a screen transition is currently in progress.
 * @return true while a transition, recovery, or presentation animation is
 *         pending; topology queries expose conservative state until it ends.
 */
bool        app_manager_is_transitioning(void);

/**
 * @brief Enable or disable the global edge-back gesture policy.
 *
 * @note The policy defaults to enabled after app_manager_init(). Disabling it
 *       cancels pointer tracking that has not submitted BACK, but does not
 *       revoke a navigation command already admitted by the gateway.
 *
 * @param enabled selects whether stable pages may expose edge-back capture.
 * @return ESP_OK when applied or retained for the next Screen resume,
 *         otherwise an admission or UI-dispatch error.
 */
esp_err_t app_manager_back_gesture_set_enabled(bool enabled);

/**
 * @brief Return the global edge-back gesture policy.
 * @return true when enabled; false before init, after deinit, or when disabled.
 * @note This does not report whether the current page has a back target.
 */
bool app_manager_back_gesture_is_enabled(void);

/**
 * @brief Open a single full-screen adjustment over the current page or overview.
 * @param level selects speaker volume or display brightness.
 * @return ESP_OK on queue admission, otherwise an argument or admission error.
 * @note Back returns to the source. Only a changed, completed drag commits.
 */
esp_err_t app_manager_level_editor_open_async(app_manager_level_t level);

/** @brief Height of the top-center pull start zone. Taps pass through to the page. */
#define APP_MANAGER_CONTROL_CENTER_BAND_HEIGHT 24

/**
 * @brief Open or close the system control-center surface.
 * @return ESP_OK when the surface reached the intended state, otherwise an
 *         ESP-IDF error.
 * @note Call only from the LVGL worker.
 * @note The surface slides in over 140 ms; closing an open surface plays the
 *       reverse transition.
 */
esp_err_t app_manager_control_center_show(void);
/**
 * @brief Hide the system control-center surface without the slide-out.
 * @return ESP_OK when released or already hidden.
 * @note Call only from the LVGL worker.
 */
esp_err_t app_manager_control_center_hide(void);
/**
 * @brief Report whether the control-center surface is visible.
 * @return true while the surface slides in or rests on screen; false while it
 *         slides out, before init, after deinit, or when hidden.
 * @note Safe from any task.
 */
bool app_manager_control_center_is_visible(void);
/**
 * @brief Enable or disable the top pull-down entry to the control center.
 * @param enabled selects whether a top-edge page pull may open the surface.
 * @return ESP_OK when applied.
 * @note Safe from any task; the change is marshalled to the LVGL worker, or
 *       retained for the next init when the worker is unavailable.
 */
esp_err_t app_manager_control_center_set_enabled(bool enabled);
/**
 * @brief Report the control-center top pull-down policy.
 * @return true when enabled; false before init, after deinit, or when disabled.
 * @note Safe from any task.
 */
bool app_manager_control_center_is_enabled(void);

/**
 * @brief Feed one power snapshot to the system charging surface.
 *
 * The surface is a Sys Layer interface owned by App Manager. The first valid
 * charging snapshot after initialization is treated as a rising edge even if
 * the device booted while already charging. Repeated charging snapshots update
 * the displayed percentage without showing the surface again after dismissal.
 * A falling edge resets the once-per-session latch.
 *
 * @param info is copied; info->valid false is ignored and the last valid
 *             charging state remains latched (fail-static).
 * @return ESP_OK when applied, otherwise an ESP-IDF error.
 * @note Safe from any task; the call does not block on LVGL.
 */
esp_err_t app_manager_charging_update(const app_manager_charging_info_t *info);

/* ── Page-private memory (used inside a handler) ── */

/**
 * @brief Return private memory for the page handling the current callback.
 * @return Page-private memory, or NULL when unavailable.
 */
void     *app_manager_this_page_memory(void);
/**
 * @brief Return user data for the page handling the current callback.
 * @return Current page user data, or NULL.
 */
void     *app_manager_this_page_userdata(void);
/**
 * @brief Return the LVGL screen owned by the callback page.
 * @return Page screen while mounted, or NULL outside a mounted lifecycle.
 */
lv_obj_t *app_manager_this_page_screen(void);

/**
 * @brief Bind the page's optional back button during mount.
 * @param button Page-owned control that lives until unmount.
 * @note The manager exposes this control when edge back is disabled or
 *       during exclusive setup. It owns only the button's visibility.
 */
void app_manager_this_page_bind_back(lv_obj_t *button);
/**
 * @brief Return the latest copied navigation arguments for the callback page.
 * @return Immutable typed blob, or NULL when no arguments were supplied.
 */
const app_manager_typed_blob_t *app_manager_this_page_arguments(void);
/**
 * @brief Report a retryable resource-release error from page teardown.
 *
 * @note Call this only from APP_MANAGER_MSG_ONPAUSE or
 *       APP_MANAGER_MSG_ONSTOP. The lifecycle keeps the page slot and retries
 *       the transition on the next navigation or manager-cleanup request.
 *
 * @param error is the non-ESP_OK teardown error to preserve.
 */
void      app_manager_this_page_report_cleanup_error(esp_err_t error);

/* ── Screen ctrl ops ── */

/**
 * @brief Queue a screen-off request to application control.
 * @return ESP_OK when accepted, not when hardware completion is confirmed.
 */
esp_err_t app_manager_screen_suspend(void);
/**
 * @brief Queue a screen-resume request.
 * @return ESP_OK when accepted, not when hardware completion is confirmed.
 */
esp_err_t app_manager_screen_resume(void);
/**
 * @brief Report the logical screen-suspend state.
 * @return true while logically suspended; false otherwise.
 */
bool     app_manager_screen_is_suspended(void);
/**
 * @brief Report whether display-sleep preparation has closed navigation admission.
 *
 * Pages can use this during ONPAUSE to distinguish a screen-suspend pause from
 * a navigation pause and avoid blocking sleep on an interactive confirmation.
 *
 * @return true while the display-sleep navigation gate is closed.
 */
bool app_manager_navigation_is_suspend_gate_closed(void);
/**
 * @brief Keep volatile Page state across this screen suspension.
 * @note Call during ONPAUSE on the UI worker when an edit could not be saved.
 */
void app_manager_this_page_require_retention(void);
/** @brief True only after screen pause completes with no retention request. */
bool app_manager_pm_can_deep_sleep(void);
/**
 * @brief Fence the initial active screen, then enable the panel and touch IRQ.
 * @return ESP_OK when the first visible frame commits, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_display_commit_initial(void);
/**
 * @brief Admit physical input and start inactivity timing after first display.
 * @note Call only after the initial frame and panel-enable transactions commit.
 * @return ESP_OK when admitted, otherwise an ESP-IDF error.
 * @warning Call from the startup task, not the UI worker.
 */
esp_err_t app_manager_startup_commit(void);
/**
 * @brief Queue a hardware update followed by persistence on app-control.
 * @param brightness is the normal display brightness.
 * @return ESP_OK when accepted, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_screen_set_brightness(uint8_t brightness);
/**
 * @brief Queue temporary brightness without changing the persisted value.
 * @param brightness is the temporary display brightness.
 * @return ESP_OK when accepted, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_screen_set_brightness_temp(uint8_t brightness);
/**
 * @brief Return the current screen brightness.
 * @return Current persisted normal brightness.
 */
uint8_t   app_manager_screen_get_brightness(void);

/** @brief Lowest usable panel level when adjusting screen brightness. */
#define APP_MANAGER_SCREEN_BRIGHTNESS_MIN 16

/** @brief Temporary limits on the user's brightness scale and enabled idle timers. */
#define APP_MANAGER_SAVER_BRIGHTNESS_PERCENT 40U
#define APP_MANAGER_SAVER_DIM_MS 10000
#define APP_MANAGER_SAVER_OFF_MS 20000
#define APP_MANAGER_SAVER_STANDBY_MS 5000

/**
 * @brief Map the usable panel range to the shared brightness scale.
 * @param raw is the hardware brightness level.
 * @return Brightness in percent, with the safe floor reported as zero.
 */
static inline uint8_t app_manager_screen_brightness_percent(uint8_t raw)
{
    if (raw <= APP_MANAGER_SCREEN_BRIGHTNESS_MIN)
    {
        return 0U;
    }
    const uint32_t span = UINT8_MAX - APP_MANAGER_SCREEN_BRIGHTNESS_MIN;
    return (uint8_t)(((raw - APP_MANAGER_SCREEN_BRIGHTNESS_MIN) * 100U + span / 2U) / span);
}

/**
 * @brief Delete every App Manager setting persisted in NVS.
 *
 * This idempotent factory-reset operation is valid after nv_storage_init()
 * and before App Manager initialization.
 *
 * @return ESP_OK when all settings are absent, otherwise an NVS error.
 */
esp_err_t app_manager_factory_reset_persisted_state(void);

/* ── Keys (input_cb_t / input_ops_t are defined in app_manager_types.h) ── */

/**
 * @brief Inject a typed key event into the application-control task.
 * @param key identifies the logical key.
 * @param event identifies the logical key transition.
 * @return ESP_OK when accepted, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_input_inject(app_manager_key_t key,
                                   app_manager_key_event_t event);

/**
 * @brief Read the action bound to one key gesture.
 * @param key is the logical key.
 * @param gesture is the gesture slot.
 * @param action receives the configured action.
 * @return ESP_OK on success, otherwise an argument error.
 */
esp_err_t app_manager_key_binding_get(app_manager_key_t key,
                                      app_manager_key_gesture_t gesture,
                                      app_manager_key_action_t *action);
/**
 * @brief Bind one action to a key gesture and persist it asynchronously.
 *
 * The binding takes effect immediately; the store runs on the app-control
 * task. Safe from the UI worker.
 *
 * @param key is the logical key.
 * @param gesture is the gesture slot.
 * @param action is the desired action; unsupported actions are rejected.
 * @return ESP_OK when accepted, ESP_ERR_NOT_SUPPORTED for an unavailable
 *         action, or an argument/queue error.
 */
esp_err_t app_manager_key_binding_set(app_manager_key_t key,
                                      app_manager_key_gesture_t gesture,
                                      app_manager_key_action_t action);
/**
 * @brief Restore both keys to their default bindings and persist them.
 * @return ESP_OK when accepted, otherwise an argument/queue error.
 */
esp_err_t app_manager_key_binding_reset_defaults(void);
/**
 * @brief Report whether an action can currently be bound.
 * @param action is the action to test.
 * @return true when the action is valid and its dependencies are installed.
 */
bool app_manager_key_action_is_supported(app_manager_key_action_t action);

/* ── PM ── */

/**
 * @brief Queue a screen-off request.
 * @return ESP_OK when the control queue accepts it, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_pm_request_screen_off(void);
/**
 * @brief Queue an immediate screen-off followed by standby.
 *
 * Reuses the normal suspend path and then enters standby as soon as the panel
 * is off, without waiting for the configured standby delay. Any user activity
 * or wake cancels the latched intent.
 *
 * @return ESP_OK when the control queue accepts it; ESP_ERR_NOT_SUPPORTED when
 *         the product has no standby capability; otherwise an ESP-IDF error.
 */
esp_err_t app_manager_pm_request_standby(void);
/**
 * @brief Report whether this product supports CPU standby.
 *
 * A board that only supports screen-off returns false. Callers must not expose
 * standby controls in that case; requesting standby returns
 * ESP_ERR_NOT_SUPPORTED.
 *
 * @return true when a complete standby bridge is installed; false otherwise.
 */
bool      app_manager_pm_is_standby_supported(void);
/**
 * @brief Notify application PM of task-context user activity.
 * @return ESP_OK when accepted, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_pm_notify_user_activity(void);

/** @brief Special duration for app_manager_pm_hold_display() that holds until explicitly released. */
#define APP_MANAGER_PM_HOLD_UNTIL_RELEASE UINT32_MAX

/**
 * @brief Postpone automatic dim/off for the foreground page without changing user settings.
 * @param duration_ms Positive hold duration in milliseconds, zero to release the hold,
 *        or APP_MANAGER_PM_HOLD_UNTIL_RELEASE to hold until an explicit zero release.
 */
void app_manager_pm_hold_display(uint32_t duration_ms);
/**
 * @brief Notify application PM of ISR-context user activity.
 * @return true when latched; false while application control is unavailable.
 */
bool      app_manager_pm_notify_user_activity_from_isr(void);
/**
 * @brief Notify application PM that system sleep has ended.
 * @return ESP_OK when accepted, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_pm_notify_system_wake(void);

/** @brief Complete a standby cycle without lighting the display. */
esp_err_t app_manager_pm_notify_background_wake(void);

/** @brief Read wrist-wake and face-down preferences. Both outputs are optional. */
esp_err_t app_manager_motion_get(bool *raise, bool *flip);

/** @brief Apply both gesture preferences and queue their combined storage write. */
esp_err_t app_manager_motion_set(bool raise, bool flip);
/**
 * @brief Return the current application PM state.
 * @return Current logical PM state.
 */
app_manager_pm_state_t app_manager_pm_get_state(void);
/**
 * @brief Validate a system-PM generation at the sleep-commit boundary.
 * @param generation identifies the system-PM request.
 * @param context is unused.
 * @return true when sleep may commit; false when wake intent won the race.
 */
bool     app_manager_pm_standby_commit_guard(uint32_t generation,
        void *context);
/**
 * @brief Latch a committed standby generation without blocking.
 * @param generation identifies the committed system-PM request.
 * @param context is unused.
 */
void     app_manager_pm_standby_commit_callback(uint32_t generation,
        void *context);
/**
 * @brief Check wake intent after input pause and before sleep commit.
 * @return true when standby preparation remains valid; false otherwise.
 */
bool     app_manager_pm_standby_prepare_guard(void);
/**
 * @brief Return the screen-off inactivity timeout in milliseconds.
 * @return Configured timeout, or -1 when disabled.
 */
int32_t  app_manager_pm_get_timeout_ms(void);
/**
 * @brief Set and persist the screen-off inactivity timeout.
 * @param timeout_ms is -1 to disable or a valid timeout in milliseconds.
 * @return ESP_OK when persisted; ESP_ERR_INVALID_ARG when a non-negative
 *         timeout is shorter than the active-to-dim timeout; otherwise an
 *         ESP-IDF error. Must not run on the UI worker (returns
 *         ESP_ERR_INVALID_STATE); UI callers use the async variant.
 */
esp_err_t app_manager_pm_set_timeout_ms(int32_t timeout_ms);
/**
 * @brief Enqueue a screen-off timeout change; persistence runs on the app-control task.
 * @param timeout_ms is -1 to disable or a valid timeout in milliseconds.
 * @return ESP_OK when queued (completion is observed via the getter),
 *         ESP_ERR_INVALID_ARG or ESP_ERR_INVALID_STATE/ESP_ERR_NO_MEM when rejected.
 *         Safe from the UI worker, unlike the synchronous setter.
 */
esp_err_t app_manager_pm_set_timeout_ms_async(int32_t timeout_ms);
/**
 * @brief Return the screen-off to standby delay in milliseconds.
 * @return Configured delay; -1 when disabled or when the product does not
 *         support standby.
 */
int32_t  app_manager_pm_get_standby_delay_ms(void);
/**
 * @brief Set and persist the screen-off to standby delay.
 * @param timeout_ms is -1 to disable or a valid delay in milliseconds.
 * @return ESP_OK when persisted; on a product without standby, ESP_OK for -1
 *         (idempotent disable) and ESP_ERR_NOT_SUPPORTED for a non-negative
 *         delay; otherwise an ESP-IDF error.
 *         Must not run on the UI worker (returns ESP_ERR_INVALID_STATE);
 *         UI callers use the async variant.
 */
esp_err_t app_manager_pm_set_standby_delay_ms(int32_t timeout_ms);
/**
 * @brief Enqueue a standby delay change; persistence runs on the app-control task.
 * @param timeout_ms is -1 to disable or a valid delay in milliseconds.
 * @return ESP_OK when queued (completion is observed via the getter); on a
 *         product without standby, ESP_OK for -1 without queueing and
 *         ESP_ERR_NOT_SUPPORTED for a non-negative delay;
 *         ESP_ERR_INVALID_ARG or ESP_ERR_INVALID_STATE/ESP_ERR_NO_MEM when
 *         rejected. Safe from the UI worker, unlike the synchronous setter.
 */
esp_err_t app_manager_pm_set_standby_delay_ms_async(int32_t timeout_ms);

/* ── Builtin registry discovery ── */

/**
 * @brief Discover application descriptors exported through the linker section.
 * @return Number of discovered application descriptors, or zero when invalid.
 */
int      app_manager_builtin_discover(void);
/**
 * @brief Report whether an application is present in the validated registry.
 * @param app_id is the stable application identifier.
 * @return true when the App is linked and registered; false otherwise.
 */
bool     app_manager_builtin_has_app(const char *app_id);
/**
 * @brief Open builtin descriptor iteration.
 * @return First descriptor, or NULL when none exists.
 */
const app_manager_app_desc_t *app_manager_builtin_list_open(void);
/**
 * @brief Return the descriptor after prev.
 * @param prev is the previously returned descriptor.
 * @return Next descriptor, or NULL at the end or for an invalid iterator.
 */
const app_manager_app_desc_t *app_manager_builtin_list_get_next(
    const app_manager_app_desc_t *prev);

/* ── UI dispatcher (ui_dispatch_fn is defined in app_manager_types.h) ── */

/**
 * @brief Queue a non-blocking callback on the LVGL worker.
 * @param cb is the callback to enqueue.
 * @param arg is the opaque callback argument.
 * @return ESP_OK when queued, otherwise an admission error.
 */
esp_err_t app_manager_ui_post(void (*cb)(void *), void *arg);
/**
 * @brief Run a callback on the LVGL worker and wait for its result.
 *
 * A callback still queued at timeout is cancelled. If it has started, this call
 * waits for it to finish before returning ESP_ERR_TIMEOUT, so arg may be released
 * as soon as this function returns. When called from the LVGL worker, cb runs
 * inline and timeout_ms is ignored.
 *
 * @param cb is the fallible callback to execute.
 * @param arg is the opaque callback argument.
 * @param timeout_ms is the wait limit or UINT32_MAX.
 * @return Callback result, ESP_ERR_TIMEOUT, or an admission error.
 */
esp_err_t app_manager_ui_call(app_manager_ui_call_fn cb, void *arg,
                              uint32_t timeout_ms);
/**
 * @brief Return the UI dispatch entry used by the event bus.
 * @param out_fn receives the non-blocking UI dispatcher.
 * @return ESP_OK when available, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_get_ui_dispatch_fn(app_manager_ui_dispatch_fn *out_fn);

/* ── Fonts ── */

/**
 * @brief Return a loaded application-theme font.
 * @param id selects the theme font role.
 * @return Loaded font, or NULL when unavailable.
 */
const lv_font_t *app_manager_get_font(app_theme_font_id_t id);

/* ── Static registry export macros ── */

/**
 * @brief Export one builtin application descriptor.
 * @param n is the descriptor symbol suffix and the descriptor name field.
 * @param icon_id is the semantic icon ID, or zero for no icon.
 * @param nm is the localized display name, or NULL to use n.
 * @param aid is the stable application identifier.
 * @param root_id identifies the application's static root page.
 * @param app_flags is a bitwise app_manager_app_flag_t value.
 * @param routes is the application's static page-route array.
 */
#define APP_MANAGER_APP_EXPORT(n, icon_value, nm, aid, root_id, app_flags, routes) \
    __attribute__((section(".app_manager_apps"), used, aligned(sizeof(void *)))) \
    static const app_manager_app_desc_t _app_manager_app_##n = \
    { \
        .name = #n, \
        .icon_id = (icon_value), \
        .id = (aid), \
        .root_page_id = (root_id), \
        .page_routes = (routes), \
        .page_route_count = sizeof(routes) / sizeof((routes)[0]), \
        .flags = (app_flags), \
        .display_name = (nm), \
    }

/**
 * @brief Export an application with launcher ordering and subtitle metadata.
 * @param order is the stable product launcher order; zero means unspecified.
 * @param subtitle is optional text shown below the display name.
 */
#define APP_MANAGER_APP_EXPORT_META(n, icon_value, nm, aid, root_id, app_flags, routes, order, subtitle) \
    __attribute__((section(".app_manager_apps"), used, aligned(sizeof(void *)))) \
    static const app_manager_app_desc_t _app_manager_app_##n = \
    { \
        .name = #n, \
        .icon_id = (icon_value), \
        .id = (aid), \
        .root_page_id = (root_id), \
        .page_routes = (routes), \
        .page_route_count = sizeof(routes) / sizeof((routes)[0]), \
        .flags = (app_flags), \
        .display_name = (nm), \
        .launcher_order = (order), \
        .launcher_subtitle = (subtitle), \
    }

/**
 * @brief Export an application with launcher metadata and a control card.
 * @param control_card is the static app_manager_control_center_card_ops_t.
 */
#define APP_MANAGER_APP_EXPORT_META_CARD(n, icon_value, nm, aid, root_id, app_flags, routes, order, subtitle, control_card) \
    __attribute__((section(".app_manager_apps"), used, aligned(sizeof(void *)))) \
    static const app_manager_app_desc_t _app_manager_app_##n = \
    { \
        .name = #n, \
        .icon_id = (icon_value), \
        .id = (aid), \
        .root_page_id = (root_id), \
        .page_routes = (routes), \
        .page_route_count = sizeof(routes) / sizeof((routes)[0]), \
        .flags = (app_flags), \
        .display_name = (nm), \
        .launcher_order = (order), \
        .launcher_subtitle = (subtitle), \
        .control_center_card = (control_card), \
    }

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_H__ */
