/** @file Exercise the mapped font provider without shipping a font fixture. */
#include "app_manager_mtfont.h"
#include "app_theme.h"
#include "esp_heap_caps.h"
#include "esp_lv_adapter.h"
#include "mtfont_lvgl.h"

#include <assert.h>
#include <stdlib.h>

typedef enum
{
    NO_FAILURE,
    MISSING,
    EMPTY,
    UNMAPPED,
    ALLOCATION,
    OPEN,
    INIT,
    BIND,
    PUBLISH,
    LOCK,
    PINNED
} failure_t;

struct mmap_assets_t
{
    failure_t failure;
};

static struct mmap_assets_t s_assets;
static const uint8_t s_bytes[] = {1, 2, 3};
static const uint16_t s_sizes[] = APP_THEME_FONT_SIZES;
static void *s_allocation;
static bool s_locked;
static size_t s_published;
static size_t s_bound;
static mtfont_lv_context_t *s_context;

int mmap_assets_get_stored_files(mmap_assets_handle_t assets)
{
    assert(assets == &s_assets);
    return assets->failure == MISSING ? 2 : 3;
}

const char *mmap_assets_get_name(mmap_assets_handle_t assets, int index)
{
    static const char *const names[] = {NULL, "other.mtf", "font.mtf"};
    assert(index >= 0 && index < mmap_assets_get_stored_files(assets));
    return names[index];
}

int mmap_assets_get_size(mmap_assets_handle_t assets, int index)
{
    assert(index == 2);
    return assets->failure == EMPTY ? 0 : (int)sizeof(s_bytes);
}

const uint8_t *mmap_assets_get_mem(mmap_assets_handle_t assets, int index)
{
    assert(index == 2);
    return assets->failure == UNMAPPED ? NULL : s_bytes;
}

void *heap_caps_calloc(size_t count, size_t size, uint32_t caps)
{
    assert(s_allocation == NULL && count == 1);
    assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (s_assets.failure != ALLOCATION)
    {
        s_allocation = calloc(count, size);
        assert(s_allocation != NULL);
    }
    return s_allocation;
}

void heap_caps_free(void *memory)
{
    assert(memory != NULL && memory == s_allocation);
    assert(s_published == 0 || s_locked);
    free(memory);
    s_allocation = NULL;
    s_context = NULL;
}

mtfont_status_t mtfont_open(mtfont_face_t *face, const void *bytes, size_t length)
{
    assert(bytes == s_bytes && length == sizeof(s_bytes));
    face->bytes = bytes;
    return s_assets.failure == OPEN ? MTFONT_INVALID : MTFONT_OK;
}

bool mtfont_lv_init(mtfont_lv_context_t *context, const mtfont_lv_config_t *config)
{
    assert(config->face->bytes == s_bytes);
    assert(config->slots != NULL && config->slot_count == CONFIG_APP_MANAGER_MTFONT_CACHE_SLOTS);
    assert(config->pixel_budget == CONFIG_APP_MANAGER_MTFONT_CACHE_KIB * 1024U);
    s_context = context;
    return s_assets.failure != INIT;
}

bool mtfont_lv_bind(mtfont_lv_font_t *font, mtfont_lv_context_t *context, unsigned px)
{
    assert(context == s_context && s_bound < APP_THEME_FONT_MAX);
    assert(px == s_sizes[s_bound]);
    font->font.px = px;
    ++s_bound;
    return s_assets.failure != BIND || s_bound != 3;
}

esp_err_t app_theme_set_font(app_theme_font_id_t id, const lv_font_t *font)
{
    assert(s_bound == APP_THEME_FONT_MAX && s_published < APP_THEME_FONT_MAX);
    assert((size_t)id == s_published && font->px == s_sizes[s_published]);
    ++s_published;
    return s_assets.failure == PUBLISH && s_published == 2 ? ESP_FAIL : ESP_OK;
}

esp_err_t esp_lv_adapter_lock(int32_t timeout_ms)
{
    assert(!s_locked && timeout_ms == -1 && s_allocation != NULL);
    s_locked = s_assets.failure != LOCK;
    return s_locked ? ESP_OK : ESP_ERR_TIMEOUT;
}

void esp_lv_adapter_unlock(void)
{
    assert(s_locked);
    s_locked = false;
}

bool mtfont_lv_clear(mtfont_lv_context_t *context)
{
    assert(s_locked && context == s_context);
    return s_assets.failure != PINNED;
}

static void _test_load(failure_t failure, esp_err_t expected, size_t published)
{
    assert(!s_locked && s_allocation == NULL);
    s_assets.failure = failure;
    s_bound = 0;
    s_published = 0;
    assert(app_manager_mtfont_load(&s_assets, s_sizes, APP_THEME_FONT_MAX) == expected);
    assert(s_published == published);
    assert((s_allocation != NULL) == (published != 0));
}

static void test_failures(void)
{
    assert(app_manager_mtfont_load(NULL, s_sizes, APP_THEME_FONT_MAX) == ESP_ERR_INVALID_ARG);
    assert(app_manager_mtfont_load(&s_assets, NULL, APP_THEME_FONT_MAX) == ESP_ERR_INVALID_ARG);
    assert(app_manager_mtfont_load(&s_assets, s_sizes, 1) == ESP_ERR_INVALID_ARG);
    _test_load(MISSING, ESP_ERR_NOT_FOUND, 0);
    _test_load(EMPTY, ESP_ERR_INVALID_SIZE, 0);
    _test_load(UNMAPPED, ESP_ERR_INVALID_SIZE, 0);
    _test_load(ALLOCATION, ESP_ERR_NO_MEM, 0);
    _test_load(OPEN, ESP_ERR_INVALID_RESPONSE, 0);
    _test_load(INIT, ESP_ERR_INVALID_RESPONSE, 0);
    _test_load(BIND, ESP_ERR_INVALID_SIZE, 0);
    _test_load(PUBLISH, ESP_FAIL, 2);
    assert(app_manager_mtfont_release() == ESP_OK);
}

static void test_retry_teardown(void)
{
    _test_load(NO_FAILURE, ESP_OK, APP_THEME_FONT_MAX);
    s_assets.failure = LOCK;
    assert(app_manager_mtfont_release() == ESP_ERR_TIMEOUT);
    assert(s_allocation != NULL && !s_locked);
    s_assets.failure = PINNED;
    assert(app_manager_mtfont_release() == ESP_ERR_INVALID_STATE);
    assert(s_allocation != NULL && !s_locked);
    assert(app_manager_mtfont_load(&s_assets, s_sizes, APP_THEME_FONT_MAX) == ESP_ERR_INVALID_STATE);
    s_assets.failure = NO_FAILURE;
    assert(app_manager_mtfont_release() == ESP_OK);
    assert(app_manager_mtfont_release() == ESP_OK);
    assert(s_allocation == NULL && !s_locked);
}

int main(void)
{
    test_failures();
    test_retry_teardown();
    test_retry_teardown();
    return 0;
}
