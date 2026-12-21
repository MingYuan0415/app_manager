#ifndef __APP_MANAGER_BACK_GESTURE_H__
#define __APP_MANAGER_BACK_GESTURE_H__

#include "lvgl.h"

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the pass-through back-gesture gate and its indicators.
 * @param display owns the System Layer used by the gesture.
 * @param touch is the pointer input device associated with display.
 * @return ESP_OK when initialized, otherwise an ESP-IDF error.
 * @note Call only from the UI worker after navigation is initialized. The
 *       controller wraps the input device read callback and restores it on
 *       deinit; it never installs a clickable edge overlay.
 */
esp_err_t app_manager_back_gesture_init(lv_display_t *display,
                                        lv_indev_t *touch);

/**
 * @brief Stop gesture API admission and cancel an uncommitted pointer sequence.
 * @return ESP_OK when tracking is cancelled, otherwise a dispatch error.
 * @note Call outside the UI worker before navigation teardown.
 */
esp_err_t app_manager_back_gesture_shutdown_begin(void);

/**
 * @brief Delete every System Layer object owned by the gesture controller.
 * @return ESP_OK when released or already deinitialized.
 * @note Call only from the UI worker after navigation commands are drained.
 */
esp_err_t app_manager_back_gesture_deinit(void);

/**
 * @brief Cancel pointer tracking before any navigation command executes.
 * @note A gesture BACK already admitted to navigation remains authoritative.
 */
void app_manager_back_gesture_navigation_begin(void);

/**
 * @brief Refresh effective capture after a navigation reaches stable state.
 */
void app_manager_back_gesture_navigation_settled(void);

/**
 * @brief Cancel tracking and hide the pass-through gate before touch input is
 * disabled.
 */
void app_manager_back_gesture_screen_suspend(void);

/**
 * @brief Drop stale touch state and refresh the gate before touch input is
 * enabled again.
 */
void app_manager_back_gesture_screen_resume(void);

/**
 * @brief Return the computed horizontal edge gesture-start width.
 * @return Edge width in pixels, or 0 before gesture initialization.
 * @note Call only from the UI worker.
 */
int32_t app_manager_back_gesture_edge_width(void);

/**
 * @brief Report whether a modal sheet covers the active display.
 * @return true when a flagged modal barrier is hit-tested on the display.
 * @note Call only from the UI worker.
 */
bool app_manager_back_gesture_modal_sheet_active(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_BACK_GESTURE_H__ */
