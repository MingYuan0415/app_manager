#ifndef __APP_MANAGER_IMAGE_H__
#define __APP_MANAGER_IMAGE_H__

#include "app_manager_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Resolve one product semantic ID to a persistent mmap image.
 *
 * @param semantic_id is the nonzero product-owned image identity.
 * @param image receives a descriptor valid until app_manager_deinit().
 * @return ESP_OK when found; ESP_ERR_NOT_FOUND for an unknown ID; otherwise
 *         an argument or lifecycle error.
 */
esp_err_t app_manager_get_image(uint32_t semantic_id,
                                const lv_image_dsc_t **image);

/**
 * @brief Find native artwork for a design slot, falling back to its primary export.
 * @param id Base semantic ID of the artwork.
 * @param design_size Design width requested by the caller, before panel adaptation.
 * @return Borrowed image descriptor, or NULL when the artwork is unavailable.
 */
static inline const lv_image_dsc_t *app_manager_get_sized_image(uint32_t id, uint16_t design_size)
{
    if (id == 0U)
    {
        return NULL;
    }
    const lv_image_dsc_t *image = NULL;
    if (id <= UINT16_MAX && design_size != 0U &&
            app_manager_get_image(APP_MANAGER_IMAGE_VARIANT(id, design_size), &image) == ESP_OK)
    {
        return image;
    }
    return app_manager_get_image(id, &image) == ESP_OK ? image : NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* __APP_MANAGER_IMAGE_H__ */
