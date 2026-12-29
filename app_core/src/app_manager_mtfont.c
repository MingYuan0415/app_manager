#include "app_manager_mtfont.h"

#include "app_theme.h"
#include "esp_heap_caps.h"
#include "esp_lv_adapter.h"
#include "mtfont_lvgl.h"
#include "sdkconfig.h"

#include <string.h>

/* The single LVGL worker shares one outline, raster workspace and bounded
 * A8 cache across all sizes. The resource partition owns the font bytes. */
typedef struct app_mtfont_store
{
    mtfont_face_t face;
    mtfont_lv_context_t context;
    mtfont_lv_slot_t slots[CONFIG_APP_MANAGER_MTFONT_CACHE_SLOTS];
    mtfont_lv_font_t fonts[APP_THEME_FONT_MAX];
} app_mtfont_store_t;

static app_mtfont_store_t *s_store;

static esp_err_t _app_mtfont_find(mmap_assets_handle_t assets,
                                  const uint8_t **bytes, size_t *length)
{
    const int files = mmap_assets_get_stored_files(assets);
    for (int i = 0; i < files; ++i)
    {
        const char *name = mmap_assets_get_name(assets, i);
        if (name == NULL || strcmp(name, "font.mtf") != 0)
        {
            continue;
        }
        const int size = mmap_assets_get_size(assets, i);
        *bytes = mmap_assets_get_mem(assets, i);
        if (size <= 0 || *bytes == NULL)
        {
            return ESP_ERR_INVALID_SIZE;
        }
        *length = (size_t)size;
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t app_manager_mtfont_load(mmap_assets_handle_t assets,
                                  const uint16_t *sizes, size_t count)
{
    if (assets == NULL || sizes == NULL || count != APP_THEME_FONT_MAX)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_store != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    const uint8_t *bytes = NULL;
    size_t length = 0;
    esp_err_t result = _app_mtfont_find(assets, &bytes, &length);
    if (result != ESP_OK)
    {
        return result;
    }

    app_mtfont_store_t *store = heap_caps_calloc(1, sizeof(*store),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (store == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    const mtfont_lv_config_t cfg =
    {
        .face = &store->face,
        .slots = store->slots,
        .slot_count = CONFIG_APP_MANAGER_MTFONT_CACHE_SLOTS,
        .pixel_budget = CONFIG_APP_MANAGER_MTFONT_CACHE_KIB * 1024U,
    };
    if (mtfont_open(&store->face, bytes, length) != MTFONT_OK ||
            !mtfont_lv_init(&store->context, &cfg))
    {
        heap_caps_free(store);
        return ESP_ERR_INVALID_RESPONSE;
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (!mtfont_lv_bind(&store->fonts[i], &store->context, sizes[i]))
        {
            heap_caps_free(store);
            return ESP_ERR_INVALID_SIZE;
        }
    }

    /* From the first published pointer, even partial failure must keep the
     * store alive until the adapter detaches and resets the theme. */
    s_store = store;
    for (size_t i = 0; i < count; ++i)
    {
        result = app_theme_set_font((app_theme_font_id_t)i, &store->fonts[i].font);
        if (result != ESP_OK)
        {
            return result;
        }
    }
    return ESP_OK;
}

esp_err_t app_manager_mtfont_release(void)
{
    if (s_store == NULL)
    {
        return ESP_OK;
    }
    esp_err_t result = esp_lv_adapter_lock(-1);
    if (result != ESP_OK)
    {
        return result;
    }
    if (mtfont_lv_clear(&s_store->context))
    {
        heap_caps_free(s_store);
        s_store = NULL;
    }
    else
    {
        result = ESP_ERR_INVALID_STATE;
    }
    esp_lv_adapter_unlock();
    return result;
}
