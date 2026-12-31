#define DBG_TAG "app_keymap"
#include "mt_log.h"
#ifndef HOST_TEST
    #include "nv_storage.h"
#else
    #include "host_control_port.h"
#endif

#include "app_manager_keymap.h"
#include "app_manager_persistence.h"
#include "app_manager_pm_internal.h"

#include <stdatomic.h>
#include <string.h>

_Static_assert(APP_MANAGER_KEY_COUNT == 2,
               "Keymap storage assumes two logical keys");
_Static_assert(APP_MANAGER_KEY_GESTURE_COUNT == 3,
               "Keymap storage assumes three gestures");
_Static_assert(APP_MANAGER_KEY_ACTION_COUNT <= 256,
               "Actions are stored in one byte");

static atomic_uint s_bindings[APP_MANAGER_KEY_COUNT];
static app_manager_key_action_ops_t s_action_ops;
/* A shortcut and an editor release use different tasks. Serialize only the
 * audio bridge calls, keeping the PM state lock out of codec transactions. */
static uint32_t s_volume_revision;

static const app_manager_key_action_t s_two_key_defaults[APP_MANAGER_KEY_COUNT]
[APP_MANAGER_KEY_GESTURE_COUNT] =
{
    {
        APP_MANAGER_KEY_ACTION_HOME_DEFAULT,
        APP_MANAGER_KEY_ACTION_TASK_SWITCHER,
        APP_MANAGER_KEY_ACTION_NONE,
    },
    {
        APP_MANAGER_KEY_ACTION_SCREEN_TOGGLE,
        APP_MANAGER_KEY_ACTION_NONE,
        APP_MANAGER_KEY_ACTION_POWER_MENU,
    },
};

static const app_manager_key_action_t s_ai_defaults[APP_MANAGER_KEY_COUNT]
[APP_MANAGER_KEY_GESTURE_COUNT] =
{
    [APP_MANAGER_KEY_HOME] = {
        APP_MANAGER_KEY_ACTION_HOME_DEFAULT,
        APP_MANAGER_KEY_ACTION_TASK_SWITCHER,
        APP_MANAGER_KEY_ACTION_POWER_MENU,
    },
    [APP_MANAGER_KEY_POWER] = {
        APP_MANAGER_KEY_ACTION_SCREEN_TOGGLE,
        APP_MANAGER_KEY_ACTION_NONE,
        APP_MANAGER_KEY_ACTION_NONE,
    },
};

static atomic_bool s_ai_key;

bool app_manager_keymap_uses_ai(void)
{
    return atomic_load(&s_ai_key);
}

static const app_manager_key_action_t *_keymap_defaults(size_t key)
{
    return app_manager_keymap_uses_ai() ? s_ai_defaults[key] : s_two_key_defaults[key];
}

static uint32_t _keymap_pack(const app_manager_key_action_t actions[
                                 APP_MANAGER_KEY_GESTURE_COUNT])
{
    return ((uint32_t)actions[0]) |
           ((uint32_t)actions[1] << 8) |
           ((uint32_t)actions[2] << 16);
}

static app_manager_key_action_t _keymap_unpack(uint32_t packed,
        app_manager_key_gesture_t gesture)
{
    const unsigned shift = (unsigned)gesture * 8U;
    return (app_manager_key_action_t)((packed >> shift) & 0xFFU);
}

void app_manager_keymap_reset_defaults_local(void)
{
    for (size_t key = 0U; key < APP_MANAGER_KEY_COUNT; ++key)
    {
        atomic_store_explicit(&s_bindings[key],
                              _keymap_pack(_keymap_defaults(key)),
                              memory_order_release);
    }
}

void app_manager_keymap_init(const app_manager_key_action_ops_t *ops, bool ai_key)
{
    atomic_store(&s_ai_key, ai_key);
    memset(&s_action_ops, 0, sizeof(s_action_ops));
    if (ops != NULL)
    {
        s_action_ops = *ops;
    }
    app_manager_keymap_reset_defaults_local();
}

void app_manager_keymap_deinit(void)
{
    atomic_store(&s_ai_key, false);
    memset(&s_action_ops, 0, sizeof(s_action_ops));
    app_manager_keymap_reset_defaults_local();
}

bool app_manager_keymap_action_supported(app_manager_key_action_t action)
{
    if ((unsigned)action >= (unsigned)APP_MANAGER_KEY_ACTION_COUNT)
    {
        return false;
    }
    switch (action)
    {
    case APP_MANAGER_KEY_ACTION_VOLUME_UP:
    case APP_MANAGER_KEY_ACTION_VOLUME_DOWN:
        return s_action_ops.get_volume != NULL &&
               s_action_ops.set_volume_persisted != NULL;
    case APP_MANAGER_KEY_ACTION_MUTE_TOGGLE:
        return s_action_ops.get_mute != NULL &&
               s_action_ops.set_mute != NULL;
    default:
        return true;
    }
}

app_manager_key_action_t app_manager_keymap_get(app_manager_key_t key,
        app_manager_key_gesture_t gesture)
{
    if (key < APP_MANAGER_KEY_HOME || key > APP_MANAGER_KEY_POWER ||
            gesture >= APP_MANAGER_KEY_GESTURE_COUNT)
    {
        return APP_MANAGER_KEY_ACTION_NONE;
    }
    const uint32_t packed = atomic_load_explicit(&s_bindings[key],
        memory_order_acquire);
    return _keymap_unpack(packed, gesture);
}

bool app_manager_keymap_has_double_action(app_manager_key_t key)
{
    return app_manager_keymap_get(key, APP_MANAGER_KEY_GESTURE_DOUBLE) !=
           APP_MANAGER_KEY_ACTION_NONE;
}

bool app_manager_keymap_set_local(app_manager_key_t key,
                                  app_manager_key_gesture_t gesture,
                                  app_manager_key_action_t action,
                                  app_manager_key_action_t *previous)
{
    if (key < APP_MANAGER_KEY_HOME || key > APP_MANAGER_KEY_POWER ||
            gesture >= APP_MANAGER_KEY_GESTURE_COUNT ||
            action >= APP_MANAGER_KEY_ACTION_COUNT)
    {
        return false;
    }
    const unsigned shift = (unsigned)gesture * 8U;
    const uint32_t mask = UINT32_C(0xFF) << shift;
    uint32_t current = atomic_load_explicit(&s_bindings[key],
                                            memory_order_acquire);
    for (;;)
    {
        const app_manager_key_action_t old_action =
            (app_manager_key_action_t)((current >> shift) & 0xFFU);
        if (old_action == action)
        {
            if (previous != NULL)
            {
                *previous = old_action;
            }
            return false;
        }
        if (previous != NULL)
        {
            *previous = old_action;
        }
        const uint32_t next = (current & ~mask) |
                              (((uint32_t)action) << shift);
        if (atomic_compare_exchange_weak_explicit(
                    &s_bindings[key], &current, next,
                    memory_order_acq_rel, memory_order_acquire))
        {
            return true;
        }
    }
}

void app_manager_keymap_revert_local(app_manager_key_t key,
                                     app_manager_key_gesture_t gesture,
                                     app_manager_key_action_t expected,
                                     app_manager_key_action_t previous)
{
    if (key < APP_MANAGER_KEY_HOME || key > APP_MANAGER_KEY_POWER ||
            gesture >= APP_MANAGER_KEY_GESTURE_COUNT ||
            previous >= APP_MANAGER_KEY_ACTION_COUNT)
    {
        return;
    }
    const unsigned shift = (unsigned)gesture * 8U;
    const uint32_t mask = UINT32_C(0xFF) << shift;
    uint32_t current = atomic_load_explicit(&s_bindings[key],
                                            memory_order_acquire);
    while (((current >> shift) & 0xFFU) == (uint32_t)expected)
    {
        const uint32_t next = (current & ~mask) |
                              (((uint32_t)previous) << shift);
        if (atomic_compare_exchange_weak_explicit(
                    &s_bindings[key], &current, next,
                    memory_order_acq_rel, memory_order_acquire))
        {
            return;
        }
    }
}

esp_err_t app_manager_keymap_save(void)
{
    uint8_t blob[APP_MANAGER_KEYMAP_BLOB_SIZE];
    blob[0] = (uint8_t)APP_MANAGER_KEYMAP_BLOB_VERSION;
    size_t offset = 1U;
    for (size_t key = 0U; key < APP_MANAGER_KEY_COUNT; ++key)
    {
        const uint32_t packed = atomic_load_explicit(&s_bindings[key],
            memory_order_acquire);
        for (size_t gesture = 0U;
                gesture < APP_MANAGER_KEY_GESTURE_COUNT; ++gesture)
        {
            blob[offset++] = (uint8_t)_keymap_unpack(
                                 packed,
                                 (app_manager_key_gesture_t)gesture);
        }
    }
    return nv_storage_set_blob(NVS_KEY_KEYMAP, blob, sizeof(blob));
}

void app_manager_keymap_load(void)
{
    uint8_t blob[APP_MANAGER_KEYMAP_BLOB_SIZE];
    size_t size = sizeof(blob);
    if (nv_storage_get_blob(NVS_KEY_KEYMAP, blob, &size) != ESP_OK ||
            size != sizeof(blob) ||
            blob[0] == 0U || blob[0] > APP_MANAGER_KEYMAP_BLOB_VERSION)
    {
        app_manager_keymap_reset_defaults_local();
        return;
    }

    /* Before v3 Mosaico stored an unused POWER row even for custom AI bindings. */
    const bool add_boot = app_manager_keymap_uses_ai() && blob[0] < 3U;
    const unsigned limit = blob[0] == 1U ? APP_MANAGER_KEY_ACTION_POWER_MENU :
                           APP_MANAGER_KEY_ACTION_COUNT;
    app_manager_key_action_t loaded[APP_MANAGER_KEY_COUNT]
    [APP_MANAGER_KEY_GESTURE_COUNT];
    size_t offset = 1U;
    for (size_t key = 0U; key < APP_MANAGER_KEY_COUNT; ++key)
    {
        for (size_t gesture = 0U;
                gesture < APP_MANAGER_KEY_GESTURE_COUNT; ++gesture)
        {
            const uint8_t value = blob[offset++];
            if (value >= limit)
            {
                app_manager_keymap_reset_defaults_local();
                return;
            }
            app_manager_key_action_t action = (app_manager_key_action_t)value;
            if (add_boot && key == APP_MANAGER_KEY_POWER)
            {
                action = s_ai_defaults[key][gesture];
            }
            else if (blob[0] == 1U && key == APP_MANAGER_KEY_POWER &&
                     gesture == APP_MANAGER_KEY_GESTURE_LONG && action == APP_MANAGER_KEY_ACTION_NONE)
            {
                action = APP_MANAGER_KEY_ACTION_POWER_MENU;
            }
            blob[offset - 1U] = (uint8_t)action;
            loaded[key][gesture] = app_manager_keymap_action_supported(action) ?
                                   action : APP_MANAGER_KEY_ACTION_NONE;
        }
    }
    for (size_t key = 0U; key < APP_MANAGER_KEY_COUNT; ++key)
    {
        atomic_store_explicit(&s_bindings[key],
                              _keymap_pack(loaded[key]),
                              memory_order_release);
    }
    if (add_boot || blob[0] == 1U)
    {
        blob[0] = APP_MANAGER_KEYMAP_BLOB_VERSION;
        const esp_err_t err = nv_storage_set_blob(NVS_KEY_KEYMAP, blob, sizeof(blob));
        if (err != ESP_OK)
        {
            LOG_W("keymap migration save failed: %d", (int)err);
        }
    }
}

esp_err_t app_manager_volume_read(const app_manager_control_center_ops_t *ops,
                                  uint8_t *percent, uint32_t *revision)
{
    if (ops == NULL || ops->get_volume == NULL || percent == NULL || revision == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!app_manager_control_access_begin())
    {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_volume_lock, portMAX_DELAY);
    const esp_err_t result = ops->get_volume(percent);
    *revision = s_volume_revision;
    xSemaphoreGive(s_volume_lock);
    app_manager_control_access_end();
    return result;
}

esp_err_t app_manager_volume_edit(const app_manager_control_center_ops_t *ops,
                                  uint32_t revision, uint8_t percent, bool commit)
{
    if (ops == NULL || ops->set_volume == NULL || percent > 100U)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!app_manager_control_access_begin())
    {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t result = ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_volume_lock, portMAX_DELAY);
    if (revision == s_volume_revision)
    {
        result = commit && ops->set_volume_persisted != NULL ?
                 ops->set_volume_persisted(percent) : ops->set_volume(percent);
    }
    xSemaphoreGive(s_volume_lock);
    app_manager_control_access_end();
    return result;
}

static esp_err_t _keymap_step_volume(bool up)
{
    uint8_t volume = 0U;
    esp_err_t result = s_action_ops.get_volume(&volume);
    if (result != ESP_OK || volume > 100U)
    {
        return ESP_FAIL;
    }
    /* At an endpoint the readback can be an uncommitted gesture preview. */
    if (volume == (up ? 100U : 0U))
    {
        return ESP_OK;
    }
    const uint8_t next = up ? (volume > 90U ? 100U : volume + 10U) :
                         (volume < 10U ? 0U : volume - 10U);
    result = s_action_ops.set_volume_persisted(next);
    if (result == ESP_OK)
    {
        ++s_volume_revision;
    }
    return result;
}

esp_err_t app_manager_keymap_apply_audio(app_manager_key_action_t action)
{
    switch (action)
    {
    case APP_MANAGER_KEY_ACTION_VOLUME_UP:
    case APP_MANAGER_KEY_ACTION_VOLUME_DOWN:
    {
        if (s_action_ops.get_volume == NULL ||
                s_action_ops.set_volume_persisted == NULL)
        {
            return ESP_OK;
        }
        xSemaphoreTake(s_volume_lock, portMAX_DELAY);
        const esp_err_t result = _keymap_step_volume(action == APP_MANAGER_KEY_ACTION_VOLUME_UP);
        xSemaphoreGive(s_volume_lock);
        return result;
    }
    case APP_MANAGER_KEY_ACTION_MUTE_TOGGLE:
        if (s_action_ops.get_mute == NULL || s_action_ops.set_mute == NULL)
        {
            return ESP_OK;
        }
        bool muted = false;
        if (s_action_ops.get_mute(&muted) != ESP_OK)
        {
            return ESP_FAIL;
        }
        return s_action_ops.set_mute(!muted);
    default:
        return ESP_ERR_INVALID_ARG;
    }
}

esp_err_t app_manager_key_binding_get(app_manager_key_t key,
                                      app_manager_key_gesture_t gesture,
                                      app_manager_key_action_t *action)
{
    if (key < APP_MANAGER_KEY_HOME || key > APP_MANAGER_KEY_POWER ||
            gesture >= APP_MANAGER_KEY_GESTURE_COUNT || action == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *action = app_manager_keymap_get(key, gesture);
    return ESP_OK;
}

static esp_err_t _keymap_request_save(void)
{
    control_command_t command =
    {
        .type = CONTROL_SAVE_KEYMAP,
    };
    return app_manager_control_post(command);
}

esp_err_t app_manager_key_binding_set(app_manager_key_t key,
                                      app_manager_key_gesture_t gesture,
                                      app_manager_key_action_t action)
{
    if (key < APP_MANAGER_KEY_HOME || key > APP_MANAGER_KEY_POWER ||
            gesture >= APP_MANAGER_KEY_GESTURE_COUNT ||
            action >= APP_MANAGER_KEY_ACTION_COUNT)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!app_manager_keymap_action_supported(action))
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    app_manager_key_action_t previous = APP_MANAGER_KEY_ACTION_NONE;
    if (!app_manager_keymap_set_local(key, gesture, action, &previous))
    {
        return ESP_OK;
    }
    const esp_err_t result = _keymap_request_save();
    if (result != ESP_OK)
    {
        app_manager_keymap_revert_local(key, gesture, action, previous);
    }
    return result;
}

esp_err_t app_manager_key_binding_reset_defaults(void)
{
    app_manager_key_action_t previous[APP_MANAGER_KEY_COUNT]
    [APP_MANAGER_KEY_GESTURE_COUNT];
    bool changed = false;
    for (size_t key = 0U; key < APP_MANAGER_KEY_COUNT; ++key)
    {
        for (size_t gesture = 0U;
                gesture < APP_MANAGER_KEY_GESTURE_COUNT; ++gesture)
        {
            previous[key][gesture] = app_manager_keymap_get(
                                         (app_manager_key_t)key,
                                         (app_manager_key_gesture_t)gesture);
            const bool field_changed = previous[key][gesture] !=
                                       _keymap_defaults(key)[gesture];
            changed = changed || field_changed;
            if (field_changed)
            {
                (void)app_manager_keymap_set_local((app_manager_key_t)key,
                                                   (app_manager_key_gesture_t)gesture,
                                                   _keymap_defaults(key)[gesture],
                                                   NULL);
            }
        }
    }
    if (!changed)
    {
        return ESP_OK;
    }
    const esp_err_t result = _keymap_request_save();
    if (result != ESP_OK)
    {
        for (size_t key = 0U; key < APP_MANAGER_KEY_COUNT; ++key)
        {
            for (size_t gesture = 0U;
                    gesture < APP_MANAGER_KEY_GESTURE_COUNT; ++gesture)
            {
                app_manager_keymap_revert_local(
                    (app_manager_key_t)key,
                    (app_manager_key_gesture_t)gesture,
                    _keymap_defaults(key)[gesture],
                    previous[key][gesture]);
            }
        }
    }
    return result;
}

bool app_manager_key_action_is_supported(app_manager_key_action_t action)
{
    return app_manager_keymap_action_supported(action);
}
