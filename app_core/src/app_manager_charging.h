#ifndef __APP_MANAGER_CHARGING_H__
#define __APP_MANAGER_CHARGING_H__

#include "app_manager_types.h"
#include "esp_err.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Semantic image ID owned by the app-manager theme. */
#define APP_MANAGER_CHARGING_IMAGE_ID 0x57D0U

/**
 * @brief Create the system charging surface state.
 *
 * The overlay itself is created lazily on the first valid charging snapshot.
 *
 * @return ESP_OK on success, otherwise an ESP-IDF error.
 * @note Call only from the LVGL worker after presentation initialization.
 */
esp_err_t app_manager_charging_init(const app_manager_battery_ops_t *ops);

/**
 * @brief Delete the charging surface and reset its state.
 *
 * @return ESP_OK on success, otherwise an ESP-IDF error.
 * @note Call only from the LVGL worker. Idempotent.
 */
esp_err_t app_manager_charging_deinit(void);

/**
 * @brief Hide the charging surface for Screen suspend without resetting the
 *        once-per-charging-session latch.
 *
 * @note Call only from the LVGL worker.
 */
void app_manager_charging_screen_suspend(void);

/**
 * @brief Restore a charging session surface after an aborted screen sleep.
 *
 * Unlike a normal wake, an aborted sleep never committed the screen-off
 * transaction, so the visible session is re-created without waiting for a new
 * charging rising edge.
 *
 * @note Call only from the LVGL worker.
 */
void app_manager_charging_screen_resume(void);

/**
 * @brief Report whether the charging overlay is currently visible.
 * @return true while the opaque charging surface is shown.
 */
bool app_manager_charging_is_visible(void);

/**
 * @brief Report whether a charging session should be restored after an
 *        aborted screen sleep.
 *
 * True for a visible surface or a show that is still queued; false when the
 * session was dismissed or ended. This reports logical intent, not whether
 * the LVGL surface currently exists.
 *
 * @return true when aborting sleep must restore the charging surface.
 */
bool app_manager_charging_should_restore(void);

/**
 * @brief Consume physical key events while the charging surface owns input.
 *
 * A DOWN starts ownership and dismisses the surface; the complete DOWN, UP and
 * CLICK sequence is consumed, and a long press consumes its trailing UP as
 * well. Events outside an owned sequence return false.
 *
 * @param key is the logical key.
 * @param event is the logical key event.
 * @return true when the event belongs to the charging surface.
 */
bool app_manager_charging_handle_key(app_manager_key_t key,
                                     app_manager_key_event_t event);

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_CHARGING_H__ */
