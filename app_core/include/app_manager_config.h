/**
 * @brief Application-manager configuration types.
 * @note Includes BSP types; only main and the app_manager internal adapter use
 *       this header. Apps do not include it.
 */

#ifndef __APP_MANAGER_CONFIG_H__
#define __APP_MANAGER_CONFIG_H__

#include "bsp_hal.h"
#include "app_manager_types.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Product mapping from a semantic image ID to one mmap asset. */
typedef struct app_manager_image_resource_config
{
    uint32_t semantic_id; /**< Nonzero product-owned stable image identity. */
    uint16_t asset_index; /**< Generated mmap asset index. */
    uint16_t width;       /**< Expected decoded width. */
    uint16_t height;      /**< Expected decoded height. */
    bool opaque;          /**< RGB565 background when true, otherwise RGB565A8. */
} app_manager_image_resource_config_t;

/** @brief Immutable dependencies copied during application-manager startup. */
typedef struct app_manager_config
{
    const bsp_display_port_t *disp_port;      /**< panel / panel_io / touch / width / height */
    const uint16_t           *font_sizes;     /**< Exactly APP_THEME_FONT_MAX entries in role order when non-NULL; NULL selects APP_THEME_FONT_SIZES. */
    size_t                    font_count;     /**< Must equal APP_THEME_FONT_MAX (7) when font_sizes is non-NULL. */
    char                      res_fs_letter;  /**< Resource-partition drive letter, for example 'F'. */
    uint16_t                  resource_file_count; /**< Generated mmap file count. */
    uint16_t                  resource_checksum; /**< Generated mmap checksum. */
    const app_manager_image_resource_config_t *image_resources; /**< Semantic image map. */
    size_t                    image_resource_count; /**< Semantic image map length. */
    app_manager_device_info_t device_info;    /**< Hardware labels shown by Settings. */
    app_manager_screen_ctrl_ops_t screen_ops; /**< Required; suspend/resume run on app-control, brightness and resume_commit on the UI worker. */
    app_manager_input_ops_t       input_ops;  /**< Required typed input bridge. */
    app_manager_standby_ops_t     standby_ops; /**< Optional system-PM bridge; complete when standby_supported is true, all NULL otherwise. */
    bool                      standby_supported; /**< True when the product supports CPU standby; false selects screen-off only. */
    app_manager_control_center_ops_t control_center_ops; /**< Optional; a NULL callback hides the tile or row it would serve. The volume row needs both get_volume and set_volume. */
    app_manager_key_action_ops_t key_action_ops; /**< Optional; audio callbacks enable volume and mute key actions. */
    app_manager_pm_callbacks_t pm_callbacks; /**< Optional display policy integration. */
    app_manager_battery_ops_t battery_ops; /**< Optional foreground and reminder bridge. */
    app_manager_haptic_output_t haptic_output; /**< Optional interaction and timer feedback. */
    app_manager_power_ops_t power_ops; /**< Optional system shutdown and restart bridge. */
    size_t                    max_resident_apps; /**< 0 selects APP_MANAGER_MAX_RESIDENT_APPS; larger values are rejected. */
    app_manager_resident_policy_t resident_policy; /**< Full-capacity behavior. */
    app_manager_transition_t  app_forward_transition; /**< Zero selects FADE, 220 ms. */
    app_manager_transition_t  app_back_transition; /**< Zero selects FADE, 220 ms. */
    app_manager_transition_t  page_forward_transition; /**< Zero selects PUSH_LEFT, 220 ms. */
    app_manager_transition_t  page_back_transition; /**< Zero selects PUSH_RIGHT, 220 ms. */
    uint32_t                  control_task_priority; /**< App-control worker priority; must be in [1, configMAX_PRIORITIES). */
} app_manager_config_t;

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_CONFIG_H__ */
