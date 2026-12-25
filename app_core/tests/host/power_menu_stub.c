#include "app_manager_power_menu.h"

void app_manager_power_menu_init(const app_manager_power_ops_t *ops, lv_indev_t *touch)
{
    (void)ops;
    (void)touch;
}

void app_manager_power_menu_deinit(void)
{
}

esp_err_t app_manager_power_menu_show(void)
{
    return ESP_OK;
}

bool app_manager_power_menu_is_visible(void)
{
    return false;
}

bool app_manager_power_menu_handle_key(app_manager_key_t key, app_manager_key_event_t event)
{
    (void)key;
    (void)event;
    return false;
}
