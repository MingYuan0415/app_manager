/** @brief Stub the subset of the external MTFont API used during startup. */
#ifndef __HOST_MTFONT_LVGL_H__
#define __HOST_MTFONT_LVGL_H__

#include "lvgl.h"

#include <stddef.h>

struct _lv_font_t
{
    unsigned px;
};

typedef struct mtfont_face
{
    const void *bytes;
} mtfont_face_t;

typedef struct mtfont_lv_slot
{
    unsigned pins;
} mtfont_lv_slot_t;

typedef struct mtfont_lv_config
{
    const mtfont_face_t *face;
    mtfont_lv_slot_t *slots;
    size_t slot_count;
    size_t pixel_budget;
} mtfont_lv_config_t;

typedef struct mtfont_lv_context
{
    mtfont_lv_config_t config;
} mtfont_lv_context_t;

typedef struct mtfont_lv_font
{
    lv_font_t font;
} mtfont_lv_font_t;

typedef enum
{
    MTFONT_OK,
    MTFONT_INVALID
} mtfont_status_t;

mtfont_status_t mtfont_open(mtfont_face_t *face, const void *bytes, size_t length);
bool mtfont_lv_init(mtfont_lv_context_t *context, const mtfont_lv_config_t *config);
bool mtfont_lv_bind(mtfont_lv_font_t *font, mtfont_lv_context_t *context, unsigned px);
bool mtfont_lv_clear(mtfont_lv_context_t *context);

#endif /* __HOST_MTFONT_LVGL_H__ */
