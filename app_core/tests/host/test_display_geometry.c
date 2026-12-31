#include "app_manager_display_geometry.h"
#include "fakes/display/bsp_hal.h"

#include <assert.h>
#include <string.h>

static bsp_display_metrics_t s_metrics;

bsp_display_metrics_t bsp_display_get_metrics(void)
{
    return s_metrics;
}

static void _set_outline(uint16_t width, uint16_t height, uint32_t active_width_um,
                         uint32_t active_height_um, uint16_t radius_um, uint16_t tolerance_um)
{
    memset(&s_metrics, 0, sizeof(s_metrics));
    s_metrics.width = width;
    s_metrics.height = height;
    s_metrics.outline.active_width_um = active_width_um;
    s_metrics.outline.active_height_um = active_height_um;
    for (size_t i = 0; i < BSP_DISPLAY_CORNER_COUNT; i++)
    {
        s_metrics.outline.corner_radius_um[i] = radius_um;
    }
    s_metrics.outline.corner_radius_tolerance_um = tolerance_um;
}

int main(void)
{
    app_manager_display_safe_inset_t inset = {1, 1, 1, 1};
    app_manager_display_get_safe_inset(NULL);

    memset(&s_metrics, 0, sizeof(s_metrics));
    app_manager_display_get_safe_inset(&inset);
    assert(inset.left == 0 && inset.top == 0 && inset.right == 0 && inset.bottom == 0);

    _set_outline(480, 480, 38390, 38390, 6000, 0);
    app_manager_display_get_safe_inset(&inset);
    assert(inset.left == 22 && inset.top == 22 && inset.right == 22 && inset.bottom == 22);

    _set_outline(480, 480, 38390, 38390, 6000, 200);
    s_metrics.outline.corner_radius_um[BSP_DISPLAY_CORNER_BOTTOM_RIGHT] = 6500;
    app_manager_display_get_safe_inset(&inset);
    assert(inset.left == 25 && inset.top == 25);

    _set_outline(480, 200, 100000, 50000, 10000, 0);
    app_manager_display_get_safe_inset(&inset);
    assert(inset.left == 15 && inset.right == 15);
    assert(inset.top == 12 && inset.bottom == 12);

    return 0;
}
