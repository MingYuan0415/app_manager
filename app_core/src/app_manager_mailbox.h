/**
 * @brief Application-manager mailbox dispatcher — internal header.
 * @note A fixed pool of CONFIG_APP_MANAGER_MAILBOX_CAPACITY command structs, a
 *       FreeRTOS queue, and an LVGL timer that drains it periodically. Provides
 *       asynchronous and synchronous paths plus reentrancy detection. Used only
 *       inside app_core.
 */

#ifndef __APP_MANAGER_MAILBOX_H__
#define __APP_MANAGER_MAILBOX_H__

#include "esp_err.h"
#include "app_manager_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Initialization ── */

/**
 * @brief Initialize the mailbox dispatcher.
 * @return ESP_OK on success.
 */
esp_err_t app_manager_mailbox_init(void);
/**
 * @brief Stop mailbox admission, drain callbacks, and release resources.
 * @return ESP_OK when released, otherwise a retryable cleanup error.
 */
esp_err_t app_manager_mailbox_deinit(void);
/**
 * @brief Report whether the caller is the LVGL mailbox worker.
 * @return true when called from the worker, otherwise false.
 */
bool app_manager_mailbox_is_worker(void);
/**
 * @brief Execute a cleanup callback during mailbox shutdown.
 * @note Admission remains closed after the first call. A failed callback may
 *       be retried while the mailbox resources remain initialized.
 * @param cb is the callback to execute on the worker.
 * @param arg is the opaque callback argument.
 * @return Callback result or an admission error.
 */
esp_err_t app_manager_mailbox_shutdown_call(app_manager_ui_call_fn cb, void *arg);

/* ── Asynchronous commands ── */

/**
 * @brief Post an asynchronous callback; returns after enqueueing without
 *        waiting for execution.
 * @param cb is the callback to enqueue.
 * @param arg is the opaque callback argument.
 * @return ESP_OK when queued, otherwise an admission error.
 */
esp_err_t app_manager_mailbox_post(void (*cb)(void *), void *arg);

/* ── Synchronous commands ── */

/**
 * @brief Post a synchronous callback; blocks until it finishes and returns its
 *        result.
 * @param cb is the callback to execute.
 * @param arg is the opaque callback argument.
 * @param timeout_ms is the wait limit, or UINT32_MAX for an unbounded wait.
 * @return Callback result, timeout, or an admission error.
 *
 * @note When the caller is the LVGL worker, cb runs inline without queueing
 *       (reentrancy protection). Otherwise the callback is queued and the
 *       caller waits on done_sem until the worker returns result.
 */
esp_err_t app_manager_mailbox_call(app_manager_ui_call_fn cb, void *arg,
                                   uint32_t timeout_ms);

/* ── UI dispatcher export ── */

/**
 * @brief Get the UI dispatch function pointer for event_bus registration.
 * @param out_fn receives the function pointer.
 * @return ESP_OK when available, otherwise an ESP-IDF error.
 *
 * The returned function calls app_manager_mailbox_post and returns
 * ESP_ERR_NO_MEM when the mailbox is full.
 */
esp_err_t app_manager_get_ui_dispatch_fn(app_manager_ui_dispatch_fn *out_fn);

#ifdef HOST_TEST
/**
 * @brief Pause or resume the host mailbox timer.
 * @param paused is true to pause timer delivery.
 */
void app_manager_mailbox_host_timer_pause(bool paused);
/** @brief Execute one host mailbox timer step. */
void app_manager_mailbox_host_timer_step(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_MAILBOX_H__ */
