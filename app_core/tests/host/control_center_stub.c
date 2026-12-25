/** @brief Host stub of the system control center for UI-free test targets. */
#include "app_manager_control_center.h"

#include <stdbool.h>

unsigned host_control_center_show_count;
unsigned host_control_center_navigation_begin_count;
unsigned host_control_center_suspend_count;
unsigned host_control_center_resume_count;
bool host_control_center_visible;
char host_surface_order[8];
unsigned host_surface_order_count;
esp_err_t host_control_center_show_result;
esp_err_t host_control_center_init_result;
bool host_control_center_initialized;

void host_surface_record(char tag)
{
    if (host_surface_order_count < sizeof(host_surface_order))
    {
        host_surface_order[host_surface_order_count++] = tag;
    }
}

esp_err_t app_manager_control_center_init(void *display, void *touch)
{
    (void)display;
    (void)touch;
    if (host_control_center_init_result != ESP_OK)
    {
        return host_control_center_init_result;
    }
    host_control_center_initialized = true;
    return ESP_OK;
}

void app_manager_control_center_set_ops(
    const app_manager_control_center_ops_t *ops)
{
    (void)ops;
}

esp_err_t app_manager_control_center_deinit(void)
{
    host_control_center_initialized = false;
    return ESP_OK;
}

esp_err_t app_manager_control_center_show(void)
{
    host_control_center_show_count++;
    host_control_center_visible = true;
    host_surface_record('C');
    return host_control_center_show_result;
}

esp_err_t app_manager_control_center_edit(app_manager_level_t level)
{
    (void)level;
    return ESP_OK;
}

bool app_manager_control_center_has_detail(void)
{
    return false;
}

esp_err_t app_manager_control_center_back(void)
{
    return app_manager_control_center_hide();
}

esp_err_t app_manager_control_center_hide(void)
{
    host_control_center_visible = false;
    return ESP_OK;
}

void app_manager_control_center_navigation_begin(void)
{
    host_control_center_navigation_begin_count++;
}

bool app_manager_control_center_is_visible(void)
{
    return host_control_center_visible;
}

void app_manager_control_center_screen_suspend(void)
{
    host_control_center_suspend_count++;
    host_control_center_visible = false;
}

void app_manager_control_center_screen_resume(void)
{
    host_control_center_resume_count++;
}

esp_err_t app_manager_control_center_set_enabled(bool enabled)
{
    (void)enabled;
    return ESP_OK;
}

bool app_manager_control_center_is_enabled(void)
{
    return false;
}