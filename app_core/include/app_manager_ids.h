/**
 * @brief Application ID string constants.
 * @note Has no dependencies; both apps and main may include this header.
 */

#ifndef __APP_MANAGER_IDS_H__
#define __APP_MANAGER_IDS_H__

/** @brief Stable identifier of the home application. */
#define APP_MANAGER_ID_HOME     "home"
/** @brief Page ID of the home application root page. */
#define APP_MANAGER_ID_HOME_ROOT "root"
/** @brief Stable identifier of the menu application. */
#define APP_MANAGER_ID_MENU     "menu"
/** @brief Stable identifier of the settings application. */
#define APP_MANAGER_ID_SETTINGS "settings"
/** @brief Page ID of the settings Wi-Fi page. */
#define APP_MANAGER_ID_SETTINGS_WIFI "wifi"
/** @brief Page ID of the settings Bluetooth page. */
#define APP_MANAGER_ID_SETTINGS_BLUETOOTH "bluetooth"
/** @brief Page ID of the settings display and power page. */
#define APP_MANAGER_ID_SETTINGS_DISPLAY "display"
/** @brief Settings battery overview. */
#define APP_MANAGER_ID_SETTINGS_BATTERY "battery"
/** @brief Page ID of the settings sound page. */
#define APP_MANAGER_ID_SETTINGS_SOUND "sound"
/** @brief Stable identifier of the setup application. */
#define APP_MANAGER_ID_SETUP    "setup"
/** @brief Stable identifier of the weather application. */
#define APP_MANAGER_ID_WEATHER  "weather"
/** @brief Stable identifier of the clock application. */
#define APP_MANAGER_ID_CLOCK    "clock"
/** @brief Stable identifier of the recorder application. */
#define APP_MANAGER_ID_RECORDER "recorder"
/** @brief Stable identifier of the level application. */
#define APP_MANAGER_ID_LEVEL    "level"
/** @brief Stable identifier of the magnetic compass. */
#define APP_MANAGER_ID_COMPASS  "compass"
/** @brief Stable identifier of the calendar application. */
#define APP_MANAGER_ID_CALENDAR "calendar"
/** @brief Stable identifier of the calculator application. */
#define APP_MANAGER_ID_CALCULATOR "calculator"
/** @brief Stable identifier of the file manager application. */
#define APP_MANAGER_ID_FILES    "files"
/** @brief Stable identifier of the hidden diagnostics application. */
#define APP_MANAGER_ID_DIAGNOSTICS "diagnostics"
/** @brief Stable identifier of the flybirds game application. */
#define APP_MANAGER_ID_FLYBIRDS "flybirds"
/** @brief Stable identifier of the QQ Music application. */
#define APP_MANAGER_ID_MUSIC "music"
/** @brief Stable identifier of the notes and to-do application. */
#define APP_MANAGER_ID_NOTES "notes"
/** @brief Stable identifier of the photo album application. */
#define APP_MANAGER_ID_ALBUM "album"

/** @brief Stable identifier of the camera application. */
#define APP_MANAGER_ID_CAMERA "camera"

/**
 * @brief Key for an additional build-time export of a 16-bit artwork ID.
 * @param id Base semantic ID, preserved in the low half.
 * @param variant Design width for icons or zero-based strip index for backgrounds.
 * @return Image lookup key. Zero selects the primary export.
 */
#define APP_MANAGER_IMAGE_VARIANT(id, variant) ((id) | ((variant) * 0x10000U))

/* Shared system UI image semantic IDs. The App resource header aliases these
 * values so a product-wide glyph renumbering has one owner. */
#define APP_MANAGER_IMAGE_UI_CLOSE      0x5781U
#define APP_MANAGER_IMAGE_UI_TRASH      0x5783U
#define APP_MANAGER_IMAGE_UI_VOLUME     0x5785U
#define APP_MANAGER_IMAGE_UI_BLUETOOTH  0x5787U
#define APP_MANAGER_IMAGE_UI_WIFI       0x5788U
#define APP_MANAGER_IMAGE_UI_BRIGHTNESS 0x578AU
#define APP_MANAGER_IMAGE_UI_POWER      0x578BU
#define APP_MANAGER_IMAGE_UI_STANDBY    0x578CU
#define APP_MANAGER_IMAGE_UI_BACK       0x5792U
#define APP_MANAGER_IMAGE_UI_MUTE       0x579FU

#endif /* __APP_MANAGER_IDS_H__ */
