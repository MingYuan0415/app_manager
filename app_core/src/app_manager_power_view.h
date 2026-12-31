/**
 * @brief Stateless LVGL rendering helpers for the system power menu.
 */

#ifndef __APP_MANAGER_POWER_VIEW_H__
#define __APP_MANAGER_POWER_VIEW_H__

#include <stdbool.h>
#include "lvgl.h"
#include "app_manager_types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    POWER_VIEW_OFF,
    POWER_VIEW_RESTART,
    POWER_VIEW_CANCEL,
    POWER_VIEW_BACK,
    POWER_VIEW_CONFIRM,
    POWER_VIEW_RETRY,
};

/**
 * @brief Render the main power choices.
 * @param parent full-screen container owned and cleared by the caller.
 * @param can_off whether power-off is currently allowed.
 * @param held_key pressed key or APP_MANAGER_KEY_COUNT after release.
 * @param callback receives LV_EVENT_CLICKED with user_data (uintptr_t) action.
 */
void app_manager_power_view_choices(lv_obj_t *parent, bool can_off, app_manager_key_t held_key,
                                    lv_event_cb_t callback);

/**
 * @brief Render the power-off or restart confirmation view.
 * @param parent full-screen container owned and cleared by the caller.
 * @param restart true for restart, false for power off.
 * @param recording whether an active recording will be stopped and saved.
 * @param callback receives LV_EVENT_CLICKED with user_data (uintptr_t) action.
 */
void app_manager_power_view_confirm(lv_obj_t *parent, bool restart,
                                    bool recording, lv_event_cb_t callback);

/**
 * @brief Render a centered status or error message.
 * @param parent full-screen container owned and cleared by the caller.
 * @param message UTF-8 message text to display.
 * @param callback if non-NULL, adds Retry/Back buttons; otherwise message only.
 */
void app_manager_power_view_message(lv_obj_t *parent, const char *message,
                                    lv_event_cb_t callback);

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_POWER_VIEW_H__ */
