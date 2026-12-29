/** @brief App Core-private mapped font provider. */
#ifndef __APP_MANAGER_MTFONT_H__
#define __APP_MANAGER_MTFONT_H__

#include "esp_err.h"
#include "esp_mmap_assets.h"

#include <stddef.h>
#include <stdint.h>

/** @brief Bind the theme roles before the UI worker starts. */
esp_err_t app_manager_mtfont_load(mmap_assets_handle_t assets,
                                  const uint16_t *sizes, size_t count);

/** @brief Drop the cache after detaching the theme, before unmapping assets.
 * A busy cache stays alive for a subsequent teardown attempt. */
esp_err_t app_manager_mtfont_release(void);

#endif /* __APP_MANAGER_MTFONT_H__ */
