[English](README.md) | **简体中文**

# app_core

`app_core` 是 App Manager 的核心组件：静态 App registry、固定容量导航 gateway、页面生命周期与驻留策略、独立 Screen 转换引擎、Sys Layer 边缘返回、统一 UI mailbox/dispatcher，以及显示与 PM 协作。

完整设计、不变量与验收边界见上级 [../README_ZH.md](../README_ZH.md)；本文件只概述本模块自身的公共 API。

## 对外 API

公共头 `include/app_manager.h`（同时聚合 `app_manager_types.h`、`app_manager_ids.h` 和 `app_theme.h`）：

- 生命周期：`app_manager_init()`（完整配置在 `app_manager_config.h`，仅装配层使用）、`app_manager_deinit()`、`app_manager_is_initialized()`。
- 导航：`app_manager_navigate()`（非 UI worker，等待稳定前台）、`app_manager_navigate_async()`（任意上下文，completion 在 UI worker 上恰好执行一次）。
- 查询：`app_manager_is_actived()`、`app_manager_get_active_app_id()`、`app_page_is_actived()`、`app_manager_is_page_present()`、`app_manager_is_all_closed()`、`app_manager_get_running_apps()`、`app_manager_get_recent_tasks()`、`app_manager_is_transitioning()`。
- 系统表面：`app_manager_control_center_show()` / `app_manager_control_center_hide()` / `app_manager_control_center_is_visible()` / `app_manager_control_center_set_enabled()` / `app_manager_control_center_is_enabled()`。任务切换器由导航系统命令驱动，其 `show()` / `is_visible()` 只存在于 `src/app_manager_task_switcher.h`。
- 边缘返回：`app_manager_back_gesture_set_enabled()` / `app_manager_back_gesture_is_enabled()`。
- 马达反馈：`app_manager_haptics_get()` / `app_manager_haptics_set()` / `app_manager_haptics_play()`；偏好默认开启、强度为 3 档中的第 2 档，无马达时 get 返回 `ESP_ERR_NOT_SUPPORTED`。
- 动作：`app_manager_motion_get()` / `app_manager_motion_set()` 读写独立保存的腕部唤醒（默认开启）与翻转（默认关闭）偏好。
- `app_manager_level_editor_open_async()` 在当前界面上打开系统音量或亮度调节页。返回时回到原入口。
- 页面上下文访问器：`app_manager_this_page_memory()` / `app_manager_this_page_userdata()` / `app_manager_this_page_screen()` / `app_manager_this_page_arguments()` / `app_manager_this_page_report_cleanup_error()`。
- Screen 控制：`app_manager_screen_suspend()` / `app_manager_screen_resume()` / `app_manager_screen_is_suspended()`、`app_manager_display_commit_initial()`、`app_manager_startup_commit()`、`app_manager_screen_set_brightness()` / `app_manager_screen_set_brightness_temp()` / `app_manager_screen_get_brightness()`、`app_manager_factory_reset_persisted_state()`。
- 输入与 PM：`app_manager_input_inject()`，以及 `app_manager_pm_*` 请求、通知（含后台唤醒）、状态、超时/待机延迟、待机能力查询与 standby commit 钩子。控制任务通过 `pm_callbacks.idle` 传递定时待机、手动待机或退出请求，退出成功后才恢复显示。
- 熄屏挂起时，Page 可在 `ONPAUSE` 中调用 `app_manager_this_page_require_retention()` 保留内存状态。只有本次挂起已完成且没有保留请求时，`app_manager_pm_can_deep_sleep()` 才返回真。
- `app_manager_config_t` 可用 `battery_ops` 报告已提交的前台应用变化并获取缓存的提醒和充电时间估计。
  电量计参数未匹配时，充电页提示「电量仅供参考」并隐藏预计充满时间。
  亮屏时可显示最长 4 秒的非模态提醒，点击进入 `settings/battery`。
  PM 的 `saving` 回调生效时将亮度限制在 40% 以内，最多 10 秒变暗、20 秒熄屏、
  熄屏后 5 秒待机。已保存的亮度、更短的延迟和「从不」设置均保留。
- Registry：`app_manager_builtin_discover()` / `app_manager_builtin_list_open()` / `app_manager_builtin_list_get_next()` / `app_manager_builtin_has_app()`；导出宏 `APP_MANAGER_APP_EXPORT` / `APP_MANAGER_APP_EXPORT_META` / `APP_MANAGER_APP_EXPORT_META_CARD`。
- UI 与资源：`app_manager_ui_post()` / `app_manager_ui_call()` / `app_manager_get_ui_dispatch_fn()`、`app_manager_get_font()`、`app_manager_get_image()` 和 `app_manager_get_sized_image()`。后者按设计尺寸选取原尺寸资源，未命中时回退到主图。

`include/app_manager_types.h` 定义 App/Page descriptor、route、definition、Typed Blob、生命周期消息与转场类型；`include/app_manager_ids.h` 提供稳定 App ID；`include/app_manager_display_diagnostics.h` 为仅开发用的显示诊断 API。

## 配置与依赖

- `idf_component.yml`：`idf: ">=5.0"`、`espressif/esp_lvgl_adapter: "0.8.0~1"`。
- CMake：`REQUIRES app_theme bsp lvgl__lvgl esp_common`；`PRIV_REQUIRES espressif__esp_lvgl_adapter esp_lcd esp_driver_gpio mt_log nvs_flash nv_storage esp_timer freertos heap esp_mmap_assets mtfont`。
- 产品容量与行为由 `Kconfig` 中的 `CONFIG_APP_MANAGER_*` 符号决定；装配由 `main` 通过 `app_manager_config_t` 提供。
- 关闭 `CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS` 时，资源计数为 0，适配器不接受图像绑定。映射字体也不可用。
- 启用 `CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS` 时，应用管理器通过 MTFont 组件将七档主题角色绑定到同一个映射文件 `font.mtf`。LVGL 工作线程在各字号间共享一个 PSRAM 工作区和一份缓存。
  `CONFIG_APP_MANAGER_MTFONT_CACHE_SLOTS` 默认为 128 个缓存槽。
  `CONFIG_APP_MANAGER_MTFONT_CACHE_KIB` 默认为 128 KiB，包含 A8 像素及行填充，元数据和分配器开销另计。像素预算设为零时使用 LVGL 的临时绘制缓冲区。
- 适配器先解除并重置主题，再释放字体。如果还有位图正在绘制，缓存和资源映射会保留到下一次清理。
- 所有构建中，非 NULL 的 `font_sizes` 数组必须恰好包含 `APP_THEME_FONT_MAX` 项。
- `linker.lf` 保留唯一的 `.app_manager_apps` App descriptor 段。

## 产品策略与显示端口

Mosaico 的 AI 键映射到逻辑 HOME。单击执行与当前页面相关的 `HOME_DEFAULT`，
双击打开最近任务，长按打开电源菜单。BOOT 键映射到逻辑 POWER，默认单击开关屏幕。熄屏后首次单击任一键只唤醒屏幕。
硬件 POWER 不参与软件绑定和事件注入。后台唤醒通知在不点亮显示的情况下完成一次待机周期。Mosaico 支持待机。

显示端口的 `x_alignment` 和 `y_alignment` 分别指定水平和垂直对齐粒度。
适配器向外扩展 LVGL 的局部刷新区域，并将其限制在屏幕范围内。
启用 TE 时，若板级驱动提供 `wait_for_window` 回调，适配器保留局部刷新，
在提交每个区域前调用该回调。回调为空时，适配器使用整帧同步。

`app_manager_display_get_safe_inset()` 将板级发光区域轮廓转换为可见内容与输入边界的边缘留白。它按最大名义圆角加公差，使矩形内容区保持在轮廓内。这些留白是下限，与已有页边距取较大值而非叠加；矩形屏幕返回零。背景仍可覆盖整个显示区域。

## 测试边界

- `tests/host`（见其 README）覆盖 registry、nav model、navigation gateway、lifecycle、mailbox、PM 与 adapter；presentation 转场由 `tests/integration` 覆盖。
- 真机显示、触摸、DMA、功耗与性能仅由上板验收覆盖，宿主测试不证明这些。
