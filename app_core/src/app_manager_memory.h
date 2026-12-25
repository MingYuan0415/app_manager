#ifndef __APP_MANAGER_MEMORY_H__
#define __APP_MANAGER_MEMORY_H__

/* Task-only storage. ESP-IDF falls back to internal BSS on targets without
 * external BSS placement. Keep synchronization and ISR state internal. */
#ifdef ESP_PLATFORM
    #include "esp_attr.h"
    #define APP_MANAGER_EXT_BSS EXT_RAM_BSS_ATTR
#else
    #define APP_MANAGER_EXT_BSS
#endif

#endif /* __APP_MANAGER_MEMORY_H__ */
