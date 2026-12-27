#ifndef __APP_MANAGER_CONTROL_CENTER_H__
#define __APP_MANAGER_CONTROL_CENTER_H__

#include "app_manager_types.h"

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create the System Layer control-center surface.
 * @param display is the presentation display.
 * @param touch is the pointer device used by the pull band.
 * @return ESP_OK when created, otherwise an ESP-IDF error.
 * @note Call only from the LVGL worker after the presentation initializes.
 */
esp_err_t app_manager_control_center_init(void *display, void *touch);

/**
 * @brief Copy the product control-center ops used by the visible surface.
 * @param ops is the immutable ops table, or NULL to hide every bridge tile.
 * @note Call before app_manager_control_center_init().
 */
void app_manager_control_center_set_ops(
    const app_manager_control_center_ops_t *ops);

/**
 * @brief Delete the control-center surface.
 * @return ESP_OK when released, otherwise an ESP-IDF error.
 * @note Call only from the LVGL worker.
 */
esp_err_t app_manager_control_center_deinit(void);

/** @brief Create one passive system glyph with a symbol fallback. */
lv_obj_t *app_manager_control_icon(lv_obj_t *parent, uint32_t image_id, int32_t size,
                                   const char *fallback);

/**
 * @brief Open the control center, or close it when already visible.
 * @return ESP_OK when the surface reached the intended state.
 * @note Call only from the LVGL worker through a navigation system command.
 * @note The surface slides in over 140 ms; a visible surface closes with the
 *       reverse transition, and a surface still sliding out re-opens instead.
 */
esp_err_t app_manager_control_center_show(void);

/**
 * @brief Present one adjustment on the UI worker.
 * @param level selects the system parameter.
 * @return ESP_OK when the editor is visible, otherwise a state or allocation error.
 */
esp_err_t app_manager_control_center_edit(app_manager_level_t level);

/** @brief Check on the UI worker whether a detail covers the overview or app. */
bool app_manager_control_center_has_detail(void);

/** @brief Pop one system detail or dismiss the overview on the UI worker. */
esp_err_t app_manager_control_center_back(void);

/**
 * @brief Hide the control center immediately, without the slide-out.
 * @note Call only from the LVGL worker.
 */
esp_err_t app_manager_control_center_hide(void);

/**
 * @brief Hide the control center synchronously before a navigation executes.
 * @note Call only from the LVGL worker. The hide is immediate: a running
 *        slide-out is cancelled so the next page never sees the surface.
 */
void app_manager_control_center_navigation_begin(void);

/**
 * @brief Report whether the control-center surface is currently visible.
 * @return true while the surface slides in or rests on screen; false while it
 *         slides out, before init, and after deinit.
 */
bool app_manager_control_center_is_visible(void);

/**
 * @brief Resolve the stable App ID attached to a controller-created card host.
 * @param host is a card host created by the control center, or any other object.
 * @return the host's backing App ID, or NULL for objects the controller does not
 *         own as a mounted card.
 * @note Internal test-observability API; call only from the LVGL worker.
 */
const char *app_manager_control_center_card_identity(const lv_obj_t *host);

/**
 * @brief Stop the pull band and hide the surface for display sleep.
 * @note The hide is immediate and cancels any running transition.
 */
void app_manager_control_center_screen_suspend(void);

/**
 * @brief Feed the shared touch reader's raw sample before LVGL dispatch.
 * @param first starts a fresh press sequence.
 * @param pressed is the current pointer state.
 * @param point is the display coordinate of the sample.
 */
void app_manager_control_center_pull_sample(bool first, bool pressed, const lv_point_t *point);

/** @brief Drop stale top-edge input on display resume or navigation. */
void app_manager_control_center_screen_resume(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_CONTROL_CENTER_H__ */
