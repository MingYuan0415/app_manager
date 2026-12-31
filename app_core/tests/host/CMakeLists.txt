cmake_minimum_required(VERSION 3.16)
project(app_manager_host_tests C)

enable_testing()
find_package(Threads REQUIRED)

set(APP_CORE_DIR "${CMAKE_CURRENT_LIST_DIR}/../..")
set(APP_MANAGER_SANITIZER "none" CACHE STRING "none, address, or thread")
set_property(CACHE APP_MANAGER_SANITIZER PROPERTY STRINGS none address thread)
find_program(APP_MANAGER_SETARCH setarch)

function(configure_host_test target)
    target_sources(${target} PRIVATE host_freertos.c)
    target_compile_features(${target} PRIVATE c_std_11)
    target_compile_definitions(${target} PRIVATE HOST_TEST=1)
    target_compile_definitions(${target} PRIVATE
        CONFIG_MAIN_PROJECT_TASK_CORE_ID=0
        CONFIG_MAIN_PROJECT_TASK_AFFINITY_CPU0=0
        CONFIG_MAIN_PROJECT_TASK_AFFINITY_CPU1=0
    )
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}"
        "${APP_CORE_DIR}/include"
        "${APP_CORE_DIR}/src"
        "${APP_CORE_DIR}/../app_theme/include"
    )
    target_compile_options(${target} PRIVATE
        -include "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.h"
        -Wall -Wextra -Werror -Wpedantic -Wno-variadic-macros -UNDEBUG
    )
    target_link_libraries(${target} PRIVATE Threads::Threads)

    if(APP_MANAGER_SANITIZER STREQUAL "address")
        target_compile_options(${target} PRIVATE
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
        )
        target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    elseif(APP_MANAGER_SANITIZER STREQUAL "thread")
        target_compile_options(${target} PRIVATE -fsanitize=thread -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=thread)
    elseif(NOT APP_MANAGER_SANITIZER STREQUAL "none")
        message(FATAL_ERROR "Unknown APP_MANAGER_SANITIZER=${APP_MANAGER_SANITIZER}")
    endif()
endfunction()

function(add_host_test name target)
    if(APP_MANAGER_SANITIZER STREQUAL "thread" AND
            APP_MANAGER_SETARCH AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
        add_test(NAME ${name} COMMAND
            ${APP_MANAGER_SETARCH} x86_64 -R $<TARGET_FILE:${target}>)
    else()
        add_test(NAME ${name} COMMAND ${target})
    endif()
endfunction()

add_executable(test_mtfont
    test_mtfont.c
    "${APP_CORE_DIR}/src/app_manager_mtfont.c"
)
configure_host_test(test_mtfont)
add_host_test(mtfont test_mtfont)

add_executable(test_mailbox
    test_mailbox.c
    "${APP_CORE_DIR}/src/app_manager_mailbox.c"
)
configure_host_test(test_mailbox)
add_host_test(mailbox test_mailbox)

add_executable(test_navigation
    test_navigation.c
    task_switcher_stub.c
    power_menu_stub.c
    control_center_stub.c
    "${APP_CORE_DIR}/src/app_manager_navigation.c"
)
configure_host_test(test_navigation)
add_host_test(navigation test_navigation)

add_executable(test_registry
    test_registry.c
    "${APP_CORE_DIR}/src/app_manager_builtin.c"
)
configure_host_test(test_registry)
add_host_test(registry test_registry)

add_executable(test_nav_model
    test_nav_model.c
    "${APP_CORE_DIR}/src/app_manager_nav_model.c"
)
configure_host_test(test_nav_model)
add_host_test(nav_model test_nav_model)

add_executable(test_persistence
    test_persistence.c
    "${APP_CORE_DIR}/src/app_manager_persistence.c"
)
configure_host_test(test_persistence)
target_include_directories(test_persistence PRIVATE
    "${APP_CORE_DIR}/../../middleware/components/nv_storage/include"
)
add_host_test(persistence test_persistence)

function(add_lifecycle_test name target lifecycle_log)
    add_executable(${target}
        test_lifecycle.c
        task_switcher_stub.c
        power_menu_stub.c
        control_center_stub.c
        "${APP_CORE_DIR}/src/app_manager_mailbox.c"
        "${APP_CORE_DIR}/src/app_manager_builtin.c"
        "${APP_CORE_DIR}/src/app_manager_lifecycle.c"
        "${APP_CORE_DIR}/src/app_manager_lifecycle_api.c"
        "${APP_CORE_DIR}/src/app_manager_nav_model.c"
        "${APP_CORE_DIR}/src/app_manager_navigation.c"
    )
    configure_host_test(${target})
    target_compile_definitions(${target} PRIVATE
        CONFIG_APP_MANAGER_LIFECYCLE_DEBUG_LOG=${lifecycle_log}
    )
    add_host_test(${name} ${target})
endfunction()

add_lifecycle_test(lifecycle test_lifecycle 0)
add_lifecycle_test(lifecycle_debug_log test_lifecycle_debug_log 1)

add_executable(test_control
    test_pm.c
    power_menu_stub.c
    host_control_port.c
    "${APP_CORE_DIR}/src/app_manager_pm.c"
    "${APP_CORE_DIR}/src/app_manager_keymap.c"
    "${APP_CORE_DIR}/src/app_manager_pm_api.c"
    "${APP_CORE_DIR}/src/app_manager_pm_init.c"
    "${APP_CORE_DIR}/src/app_manager_pm_worker.c"
)
configure_host_test(test_control)
add_host_test(control test_control)
set_tests_properties(control PROPERTIES TIMEOUT 30)

function(add_adapter_test name target buffer_height diagnostics os_none)
    if(os_none)
        set(worker_stack_size 32768)
        set(worker_core_id 1)
    else()
        set(worker_stack_size 8192)
        set(worker_core_id -1)
    endif()
    add_executable(${target}
        test_adapter.c
        task_switcher_stub.c
        power_menu_stub.c
        control_center_stub.c
        charging_stub.c
        "${APP_CORE_DIR}/src/app_manager_mtfont.c"
        "${APP_CORE_DIR}/src/app_manager_lvgl_adapter.c"
    )
    if(NOT diagnostics)
        target_sources(${target} PRIVATE
            "${APP_CORE_DIR}/src/app_manager_display_diagnostics.c"
        )
    endif()
    configure_host_test(${target})
    target_compile_definitions(${target} PRIVATE
        CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS=1
        CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS=${diagnostics}
        CONFIG_APP_MANAGER_LVGL_PARTIAL_BUFFER_HEIGHT=${buffer_height}
        CONFIG_APP_MANAGER_LVGL_WORKER_STACK_SIZE=${worker_stack_size}
        CONFIG_APP_MANAGER_LVGL_WORKER_CORE_ID=${worker_core_id}
        CONFIG_LV_OS_NONE=${os_none}
    )
    add_host_test(${name} ${target})
endfunction()

add_adapter_test(adapter test_adapter 60 0 0)
add_adapter_test(adapter_height_120 test_adapter_height_120 120 0 0)
add_adapter_test(adapter_height_240 test_adapter_height_240 240 0 0)
add_adapter_test(adapter_height_448 test_adapter_height_448 448 0 0)
add_adapter_test(adapter_diagnostics test_adapter_diagnostics 60 1 0)
add_adapter_test(adapter_os_none test_adapter_os_none 60 0 1)
add_adapter_test(adapter_p4 test_adapter_p4 48 0 1)
target_compile_definitions(test_adapter_p4 PRIVATE
    ESP_PLATFORM=1
    CONFIG_IDF_TARGET_ESP32P4=1
    CONFIG_APP_MANAGER_LVGL_PPA_ACCEL=1
)
add_adapter_test(adapter_s3 test_adapter_s3 112 0 1)
target_compile_definitions(test_adapter_s3 PRIVATE
    ESP_PLATFORM=1
    CONFIG_IDF_TARGET_ESP32S3=1
    CONFIG_LV_DRAW_SW_SUPPORT_RGB565_SWAPPED=1
    EXPECTED_COLOR_FORMAT=LV_COLOR_FORMAT_RGB565_SWAPPED
)
add_adapter_test(adapter_s31 test_adapter_s31 160 0 1)
target_compile_definitions(test_adapter_s31 PRIVATE
    ESP_PLATFORM=1
    CONFIG_IDF_TARGET_ESP32S31=1
    CONFIG_APP_MANAGER_LVGL_PPA_ACCEL=1
    CONFIG_LV_DRAW_SW_SUPPORT_RGB565_SWAPPED=1
    EXPECTED_COLOR_FORMAT=LV_COLOR_FORMAT_RGB565_SWAPPED
)
add_adapter_test(adapter_s31_native test_adapter_s31_native 160 0 1)
target_compile_definitions(test_adapter_s31_native PRIVATE
    ESP_PLATFORM=1
    CONFIG_IDF_TARGET_ESP32S31=1
    CONFIG_LV_DRAW_SW_SUPPORT_RGB565_SWAPPED=0
)

add_executable(test_display_diagnostics_disabled
    test_display_diagnostics_disabled.c
    "${APP_CORE_DIR}/src/app_manager_display_diagnostics.c"
)
configure_host_test(test_display_diagnostics_disabled)
add_host_test(display_diagnostics_disabled test_display_diagnostics_disabled)

function(add_display_diagnostics_test name target draw_units os_none
         render_task_expected render_task_psram render_task_name
         render_task_core)
    add_executable(${target}
        test_display_diagnostics.c
        host_display_diagnostics_port.c
        "${APP_CORE_DIR}/src/app_manager_display_diagnostics.c"
    )
    configure_host_test(${target})
    target_compile_definitions(${target} PRIVATE
        CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS=1
        CONFIG_ESP_LVGL_ADAPTER_ENABLE_FPS_STATS=1
        CONFIG_LV_OS_NONE=${os_none}
        TEST_RENDER_TASK_EXPECTED=${render_task_expected}
        TEST_RENDER_TASK_PSRAM=${render_task_psram}
        TEST_RENDER_TASK_NAME="${render_task_name}"
        TEST_RENDER_TASK_CORE=${render_task_core}
        CONFIG_APP_MANAGER_LVGL_WORKER_CORE_ID=${render_task_core}
        APP_MANAGER_DISPLAY_DIAGNOSTICS_INTERVAL_MS=50
        APP_MANAGER_DISPLAY_BENCHMARK_INTERVAL_MS=5
    )
    if(NOT draw_units STREQUAL "undefined")
        target_compile_definitions(${target} PRIVATE
            CONFIG_LV_DRAW_SW_DRAW_UNIT_CNT=${draw_units})
    endif()
    add_host_test(${name} ${target})
endfunction()

add_display_diagnostics_test(display_diagnostics
    test_display_diagnostics 2 0 0 0 unused -1)
add_display_diagnostics_test(display_diagnostics_freertos_single
    test_display_diagnostics_freertos_single 1 0 1 0 swdraw -1)
add_display_diagnostics_test(display_diagnostics_os_none
    test_display_diagnostics_os_none 1 1 1 1 lvgl 1)
add_display_diagnostics_test(display_diagnostics_os_none_undefined_draw_units
    test_display_diagnostics_os_none_undefined_draw_units undefined 1 1 1 lvgl 1)

add_executable(test_display_geometry
    test_display_geometry.c
    "${APP_CORE_DIR}/src/app_manager_display_geometry.c"
)
target_include_directories(test_display_geometry BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/fakes/display"
)
target_include_directories(test_display_geometry PRIVATE
    "${APP_CORE_DIR}/include"
)
target_compile_features(test_display_geometry PRIVATE c_std_11)
target_compile_options(test_display_geometry PRIVATE
    -Wall -Wextra -Werror -Wpedantic -UNDEBUG
)
target_link_libraries(test_display_geometry PRIVATE m)
add_test(NAME display_geometry COMMAND test_display_geometry)
