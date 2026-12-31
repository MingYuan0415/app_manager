#ifndef TEST_BSP_HAL_H
#define TEST_BSP_HAL_H

#include <stdint.h>

typedef enum bsp_display_corner
{
    BSP_DISPLAY_CORNER_TOP_LEFT,
    BSP_DISPLAY_CORNER_TOP_RIGHT,
    BSP_DISPLAY_CORNER_BOTTOM_LEFT,
    BSP_DISPLAY_CORNER_BOTTOM_RIGHT,
    BSP_DISPLAY_CORNER_COUNT,
} bsp_display_corner_t;

typedef struct bsp_display_outline
{
    uint32_t active_width_um;
    uint32_t active_height_um;
    uint16_t corner_radius_um[BSP_DISPLAY_CORNER_COUNT];
    uint16_t corner_radius_tolerance_um;
} bsp_display_outline_t;

typedef struct bsp_display_metrics
{
    uint16_t width;
    uint16_t height;
    bsp_display_outline_t outline;
} bsp_display_metrics_t;

bsp_display_metrics_t bsp_display_get_metrics(void);

#endif
