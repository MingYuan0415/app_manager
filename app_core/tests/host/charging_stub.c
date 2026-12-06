/** @brief Host stub of the system charging surface for UI-free test targets. */
#include "app_manager_charging.h"

esp_err_t app_manager_charging_init(void)
{
    return ESP_OK;
}

esp_err_t app_manager_charging_deinit(void)
{
    return ESP_OK;
}

void app_manager_charging_screen_suspend(void)
{
}

bool app_manager_charging_handle_key(app_manager_key_t key,
                                     app_manager_key_event_t event)
{
    (void)key;
    (void)event;
    return false;
}
