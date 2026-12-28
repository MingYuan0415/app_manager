#ifndef __APP_MANAGER_KEYMAP_H__
#define __APP_MANAGER_KEYMAP_H__

#include "app_manager.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief Version stored in the persisted keymap blob. */
#define APP_MANAGER_KEYMAP_BLOB_VERSION 2U
/** @brief Version byte followed by one action byte per binding. */
#define APP_MANAGER_KEYMAP_BLOB_SIZE \
    (1U + APP_MANAGER_KEY_COUNT * APP_MANAGER_KEY_GESTURE_COUNT)

/** @brief Install the optional audio action callbacks and reset the snapshot. */
void app_manager_keymap_init(const app_manager_key_action_ops_t *ops, bool ai_key);
/** @brief Whether AI is the only software key for the active product. */
bool app_manager_keymap_uses_ai(void);
/** @brief Load persisted bindings, falling back to defaults on any error. */
void app_manager_keymap_load(void);
/** @brief Release the optional callbacks and restore default bindings. */
void app_manager_keymap_deinit(void);
/** @brief Restore default bindings without persisting them. */
void app_manager_keymap_reset_defaults_local(void);
/**
 * @brief Read one binding from the atomic snapshot.
 * @param key is the logical key.
 * @param gesture is the gesture slot.
 * @return The configured action.
 */
app_manager_key_action_t app_manager_keymap_get(app_manager_key_t key,
        app_manager_key_gesture_t gesture);
/**
 * @brief Report whether a key has a non-NONE double-click action.
 * @param key is the logical key.
 * @return true when single clicks must wait for the double-click window.
 */
bool app_manager_keymap_has_double_action(app_manager_key_t key);
/**
 * @brief Report whether an action is valid and its dependencies exist.
 * @param action is the action to test.
 * @return true when the action may run on this build.
 */
bool app_manager_keymap_action_supported(app_manager_key_action_t action);
/**
 * @brief Persist the current snapshot to NVS.
 * @return ESP_OK on success, otherwise an NVS error.
 */
esp_err_t app_manager_keymap_save(void);
/**
 * @brief Execute one audio action through the optional callbacks.
 * @param action is a VOLUME or MUTE action.
 * @return ESP_OK when applied or the action has no callbacks; otherwise a
 *         service error.
 */
esp_err_t app_manager_keymap_apply_audio(app_manager_key_action_t action);

/**
 * @brief Read the editor's speaker level and shortcut revision together.
 * @param ops supplies the control center audio bridge.
 * @param percent receives the current level including a transient preview.
 * @param revision receives the generation of the last volume shortcut.
 * @return ESP_OK for a usable level or a bridge or lifecycle error.
 */
esp_err_t app_manager_volume_read(const app_manager_control_center_ops_t *ops,
                                  uint8_t *percent, uint32_t *revision);

/**
 * @brief Apply a preview, rollback or release unless a key superseded it.
 * @param ops supplies the control center audio bridge.
 * @param revision identifies the last observed shortcut.
 * @param percent is the requested level in the range 0 to 100.
 * @param commit requests persistence when supported.
 * @return ESP_ERR_INVALID_STATE for a stale edit or the bridge result.
 */
esp_err_t app_manager_volume_edit(const app_manager_control_center_ops_t *ops,
                                  uint32_t revision, uint8_t percent, bool commit);

/**
 * @brief Update one binding in the atomic snapshot.
 * @param key is the logical key.
 * @param gesture is the gesture slot.
 * @param action is the new action.
 * @param previous receives the previous action when non-NULL.
 * @return true when the snapshot changed.
 */
bool app_manager_keymap_set_local(app_manager_key_t key,
                                  app_manager_key_gesture_t gesture,
                                  app_manager_key_action_t action,
                                  app_manager_key_action_t *previous);
/**
 * @brief Restore one previously captured value if the field still holds
 *        @p expected.
 */
void app_manager_keymap_revert_local(app_manager_key_t key,
                                     app_manager_key_gesture_t gesture,
                                     app_manager_key_action_t expected,
                                     app_manager_key_action_t previous);

#endif /* __APP_MANAGER_KEYMAP_H__ */
