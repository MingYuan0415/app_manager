#ifndef __APP_MANAGER_CONTROL_DETAIL_H__
#define __APP_MANAGER_CONTROL_DETAIL_H__

#include "app_manager_types.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Single tasks hosted by the system surface on the UI worker. */
typedef enum
{
    APP_CONTROL_DETAIL_VOLUME,
    APP_CONTROL_DETAIL_BRIGHTNESS,
    APP_CONTROL_DETAIL_MUTE,
    APP_CONTROL_DETAIL_OFF,
    APP_CONTROL_DETAIL_STANDBY
} app_control_detail_t;

/**
 * @brief Cover the source with one adjustment or confirmation.
 * @param parent is the control center's full-screen root.
 * @param ops remains valid for the lifetime of the system surface.
 * @param task selects the parameter or action.
 * @param width is the logical panel width.
 * @param height is the logical panel height.
 * @return ESP_OK when mounted, otherwise a state or allocation error.
 */
esp_err_t app_manager_control_detail_show(lv_obj_t *parent,
        const app_manager_control_center_ops_t *ops, app_control_detail_t task,
        int32_t width, int32_t height);

/** @brief Restore a pending preview if the input device resets. */
void app_manager_control_detail_cancel(void);

/**
 * @brief Restore a cancelled audio preview after service recovery.
 * @param ops supplies the current bridge, or NULL to discard on teardown.
 * @return True when no further polling is necessary.
 */
bool app_manager_control_detail_recover_volume(const app_manager_control_center_ops_t *ops);

/** @brief Cancel any unfinished adjustment and remove the detail. */
void app_manager_control_detail_close(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_CONTROL_DETAIL_H__ */
