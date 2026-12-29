[English](README.md) | **简体中文**

# App Manager 宿主测试

这些测试编译生产代码中的静态 registry、导航模型、命令网关、mailbox、生命周期、控制与
LVGL adapter 源文件，仅将 FreeRTOS/LVGL/硬件 port 接口替换为宿主 shim。

套件覆盖持久化、显示诊断 profile、App 自有 route 与共享 definition 校验、随机模型不变量、
固定容量导航池（`CONFIG_APP_MANAGER_NAV_COMMAND_CAPACITY`，产品基线 8）、值复制语义、
回调重入、两条超时路径、七阶段生命周期顺序、new intent 投递、驻留淘汰、detached 清理、
Screen 回滚、suspend/resume，以及可重试的 PAUSE/STOP 失败。适配器测试通过模拟接口覆盖文件映射、字体初始化与释放，
并在各个阶段注入失败，验证逆序回滚与重试行为。`test_mtfont.c` 单独检查文件查找、绑定、
部分发布、缓存仍在使用时的释放与重试。control 套件
还在待机边界注入活动，确认已接纳的唤醒请求不会被 generation 初始化覆盖；它验证启动期
input/PM 接纳保持关闭、亮度操作经 UI dispatcher 执行，以及 suspend 回滚失败后重启
inactivity epoch 而不是每个轮询 tick 重试。熄屏亮度更新、启动触摸门控与启动/deinit 接纳
竞态均有显式覆盖。lifecycle 套件构建两次并捕获 `stderr`，在启用
`CONFIG_APP_MANAGER_LIFECYCLE_DEBUG_LOG` 时验证七种生命周期 trace 事件均存在，在禁用时
验证 trace 完全移除，同时两次构建运行相同的行为断言。

shim 头文件有意保留 FreeRTOS 与 ESP-IDF 函数名，使生产源文件除 `HOST_TEST` 外无需测试专用
分支。

从 `layers/app_manager` 目录运行：

```sh
cmake -S app_core/tests/host -B /tmp/mt-app-manager-host-tests
cmake --build /tmp/mt-app-manager-host-tests
ctest --test-dir /tmp/mt-app-manager-host-tests --output-on-failure

```

`APP_MANAGER_SANITIZER=address` 或 `thread` 选择 sanitizer profile；每个 profile 使用独立
构建目录。

在 x86_64 Linux 上，TSan profile 在可用时使用 `setarch -R`，以避开 WSL2 ASLR 下 GCC
运行时的 `unexpected memory mapping` 失败。
