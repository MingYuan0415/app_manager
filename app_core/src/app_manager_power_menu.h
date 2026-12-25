#ifndef __APP_MANAGER_POWER_MENU_H__
#define __APP_MANAGER_POWER_MENU_H__

#include "app_manager_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Queue a marker behind settings writes. Zero indicates rejected admission. */
uint32_t app_manager_control_prepare_power(void);
/** @brief Check whether app-control has drained writes preceding a power request. */
bool app_manager_control_power_ready(uint32_t sequence);

/** @brief Copy the runtime hooks on the UI worker before input admission. */
void app_manager_power_menu_init(const app_manager_power_ops_t *ops, lv_indev_t *touch);
/** @brief Release timers and the system layer before display teardown. */
void app_manager_power_menu_deinit(void);
/** @brief Open the menu on the UI worker through the navigation gateway. */
esp_err_t app_manager_power_menu_show(void);
/** @brief Report ownership of the display and physical keys. */
bool app_manager_power_menu_is_visible(void);
/** @brief Observe physical key edges and consume input while the menu is open. */
bool app_manager_power_menu_handle_key(app_manager_key_t key, app_manager_key_event_t event);

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_POWER_MENU_H__ */
