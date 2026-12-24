#ifndef __APP_MANAGER_DISPLAY_H__
#define __APP_MANAGER_DISPLAY_H__

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/** @brief Committed brightness and ownership observed together by the editor. */
typedef struct app_manager_brightness
{
    uint32_t revision; /**< Changes when a key or another client takes ownership. */
    uint8_t raw;       /**< Last successfully stored panel level. */
    bool pending;      /**< The worker has not finished all accepted writes. */
} app_manager_brightness_t;

/** @brief Read the current brightness and revision under the PM state lock. */
esp_err_t app_manager_control_brightness_read(app_manager_brightness_t *snapshot);

/** @brief Preview or commit a level only while the editor's revision is current. */
esp_err_t app_manager_control_brightness_edit(uint32_t revision, uint8_t raw, bool commit);

/**
 * @brief Pause the foreground page, disable touch, and fence LVGL rendering.
 * @return ESP_OK when prepared, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_display_sleep_prepare(void);

/**
 * @brief Resume LVGL after the existing panel hardware has been rebuilt.
 * @note The foreground page remains paused until a refresh operation resumes it.
 * @return ESP_OK when recovered, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_display_sleep_recover(void);

/**
 * @brief Resume the foreground page, redraw it, then enable the touch device.
 * @return ESP_OK when refreshed, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_display_refresh_and_enable_touch(void);

/**
 * @brief Resume the foreground page and redraw while touch remains disabled.
 * @return ESP_OK when refreshed, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_display_refresh_without_touch(void);

/**
 * @brief Enable LVGL touch after the physical display commit succeeds.
 * @return ESP_OK when enabled, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_display_enable_touch(void);

/**
 * @brief Enable LVGL touch after the initial visible frame has committed.
 * @return ESP_OK when enabled, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_display_enable_startup_touch(void);

/**
 * @brief Disable LVGL touch after a startup-admission rollback.
 * @return ESP_OK when disabled, otherwise an ESP-IDF error.
 */
esp_err_t app_manager_display_disable_startup_touch(void);

/**
 * @brief Report whether the LVGL worker is paused for display sleep.
 * @return true while the display is sleeping; false otherwise.
 */
bool app_manager_display_is_sleeping(void);

/**
 * @brief Commit a screen sleep transaction after the panel is off.
 *
 * Drops the pre-sleep surface snapshot so a later wake starts from the normal
 * resumed UI instead of restoring closed system surfaces.
 */
void app_manager_display_sleep_commit(void);

/**
 * @brief Mark a screen sleep transaction as aborted.
 *
 * The next successful refresh restores the control center, task switcher and
 * charging surface that were visible before the failed suspend, in that order,
 * after its no-touch tail has closed input-owned surfaces. The snapshot is
 * consumed by that refresh.
 */
void app_manager_display_sleep_abort(void);

#endif /* __APP_MANAGER_DISPLAY_H__ */
