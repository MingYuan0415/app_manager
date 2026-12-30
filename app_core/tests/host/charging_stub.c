/** @brief Host stub of the system charging surface for UI-free test targets. */
#include "app_manager_charging.h"

bool host_charging_visible;
bool host_charging_should_restore;
unsigned host_charging_show_count;
unsigned host_charging_suspend_count;
esp_err_t host_charging_init_result;
bool host_charging_initialized;

extern void host_surface_record(char tag);

esp_err_t app_manager_charging_init(const app_manager_battery_ops_t *ops)
{
    (void)ops;
    if (host_charging_init_result != ESP_OK)
    {
        return host_charging_init_result;
    }
    host_charging_initialized = true;
    return ESP_OK;
}

esp_err_t app_manager_charging_deinit(void)
{
    host_charging_initialized = false;
    return ESP_OK;
}

void app_manager_charging_screen_suspend(void)
{
    host_charging_suspend_count++;
    host_charging_visible = false;
    host_charging_should_restore = false;
}

void app_manager_charging_screen_resume(void)
{
    host_charging_show_count++;
    host_charging_visible = true;
    host_charging_should_restore = true;
    host_surface_record('G');
}

bool app_manager_charging_is_visible(void)
{
    return host_charging_visible;
}

bool app_manager_charging_should_restore(void)
{
    return host_charging_should_restore;
}

bool app_manager_charging_handle_key(app_manager_key_t key,
                                     app_manager_key_event_t event)
{
    (void)key;
    (void)event;
    return false;
}
