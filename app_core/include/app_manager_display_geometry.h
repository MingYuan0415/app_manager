#ifndef __APP_MANAGER_DISPLAY_GEOMETRY_H__
#define __APP_MANAGER_DISPLAY_GEOMETRY_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Minimum content distance from each edge of the lit display area. */
typedef struct app_manager_display_safe_inset
{
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} app_manager_display_safe_inset_t;

/**
 * @brief Return the content inset required by the physical display outline.
 *
 * The result keeps all content and input targets inside the lit area. It uses
 * the largest nominal corner radius plus the panel tolerance, so an unrounded
 * display returns zero insets. Insets are physical clearance, not a preference
 * to add to existing page padding.
 *
 * @param inset Receives the minimum clearance in pixels for each edge.
 */
void app_manager_display_get_safe_inset(app_manager_display_safe_inset_t *inset);

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_DISPLAY_GEOMETRY_H__ */
