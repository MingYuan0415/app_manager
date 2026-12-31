#include "app_manager_display_geometry.h"

#include "bsp_hal.h"

#include <math.h>
#include <string.h>

static int32_t _inset_px(double distance_um, uint32_t active_um, uint16_t resolution)
{
    if (distance_um <= 0.0 || active_um == 0 || resolution == 0)
    {
        return 0;
    }
    const double pixels = distance_um * (double)resolution / (double)active_um;
    return (int32_t)ceil(pixels - 1e-9);
}

void app_manager_display_get_safe_inset(app_manager_display_safe_inset_t *inset)
{
    if (inset == NULL)
    {
        return;
    }
    memset(inset, 0, sizeof(*inset));

    const bsp_display_metrics_t metrics = bsp_display_get_metrics();
    const bsp_display_outline_t *outline = &metrics.outline;
    uint32_t radius_um = 0;
    for (size_t corner = 0; corner < BSP_DISPLAY_CORNER_COUNT; ++corner)
    {
        if (outline->corner_radius_um[corner] > radius_um)
        {
            radius_um = outline->corner_radius_um[corner];
        }
    }
    if (radius_um == 0 || outline->active_width_um == 0 || outline->active_height_um == 0)
    {
        return;
    }

    /* Equal physical insets meet the corner arc at 45 degrees. Include
     * tolerance in the clearance and use the nominal outline for rendering. */
    const double maximum_radius_um = (double)(radius_um + outline->corner_radius_tolerance_um);
    const double distance_um = maximum_radius_um * (1.0 - 1.0 / sqrt(2.0));
    const int32_t horizontal = _inset_px(distance_um, outline->active_width_um, metrics.width);
    const int32_t vertical = _inset_px(distance_um, outline->active_height_um, metrics.height);
    inset->left = horizontal;
    inset->right = horizontal;
    inset->top = vertical;
    inset->bottom = vertical;
}
