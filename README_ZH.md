[English](README.md) | **简体中文**

# MicroTech App Manager 0.7.1

`layers/app_manager` 提供 ESP32-S3 上的应用运行时、静态应用注册、App/Page
导航、LVGL Screen 转换、显示休眠、输入路由和应用级 PM。业务应用位于
`layers/apps/`，系统装配入口位于 `main/app_runtime.c`。

0.7.1 的核心约束是：导航模型和所有 LVGL 对象只由 UI worker 修改；应用和页面
使用静态 App descriptor 和 App 私有路由；每个已挂载页面拥有独立 Screen；所有同步和异步导航都经过
同一个固定容量 command gateway。边缘返回只在永久 Sys Layer 上呈现手势反馈，
Page Screen 始终通过既有导航动画完成切换，不参与实时跟手。

## 1. 设计不变量

以下约束属于公共行为，不应在局部重构中改变：

1. UI worker 是 nav model、页面生命周期和 LVGL 对象的唯一写入者。
2. 物理上最多驻留 8 个 App、保留 12 个 Page，页面私有内存来自固定 arena。
3. 稳定前台只挂载一个 Page Screen；动画期间临时同时保留 source 和 target。
4. 后台 App 保留导航和私有状态，但不保留 Screen、timer、订阅、输入或活动会话。
5. `ONPAUSE` 或 `ONSTOP` 清理失败时保留实例、句柄和 cleanup ownership，以便重试。
6. App descriptor、Page route 和 Page definition 均为固件全生命周期 immutable 对象。
7. 动画、生命周期和必要清理完成后，导航命令才完成。
8. 屏幕休眠和 deinit 会先快进当前动画，再进入稳定页面状态并关闭新准入。
9. PM generation/commit、mailbox 超时和显示 DMA fence 语义保持独立有效。
10. 冷启动期间物理按键和 inactivity PM 保持关闭；首帧、面板和依赖服务提交后才开放。
11. 边缘返回 indicator 和可用性标记只属于 Sys Layer；可穿透 read gate 不进入 Page
    Screen 生命周期。
12. 手势跟踪只更新 indicator；Page Screen 的位置、透明度和样式始终不实时跟手。

## 2. 模块职责

| 路径 | 职责 |
| --- | --- |
| `app_core/include/app_manager_types.h` | descriptor、Typed Blob、导航、动画、生命周期和硬件端口类型 |
| `app_core/include/app_manager.h` | 应用、导航、查询、UI dispatcher、显示和 PM 公共 API |
| `app_core/include/app_manager_config.h` | 装配层使用的 BSP、资源、驻留策略和默认动画配置 |
| `app_core/src/app_manager_builtin.c` | 静态 App registry、路由校验和查询 |
| `app_core/src/app_manager_nav_model.c` | App/Page 固定槽、双向链表、arena 和模型不变量 |
| `app_core/src/app_manager_navigation.c` | 固定容量 sync/async command gateway 和超时语义（产品基线 8 槽） |
| `app_core/src/app_manager_lifecycle.c` | 生命周期执行、驻留策略、失败回滚和 cleanup ownership |
| `app_core/src/app_manager_presentation.c` | neutral Screen、Page Screen、全分辨率快照/Image 转场、原生回退和触摸屏障 |
| `app_core/src/app_manager_back_gesture.c` | 可穿透 read callback 边缘门控、程序化 A8 Canvas indicator、返回目标门控和运行时开关 |
| `app_core/src/app_manager_mailbox.c` | 任意任务到 UI worker 的固定容量 dispatcher |
| `app_core/src/app_manager_lvgl_adapter.c` | LVGL、显示、触摸、字体、资源和 suspend/resume 事务 |
| `app_core/src/app_manager_task_switcher.c` | Sys Layer 系统任务切换器：纵向任务栈、逐行关闭（按钮或左滑）、二次确认全部清除、设备内存概览与生命周期协作 |
| `app_core/src/app_manager_charging.c` | Sys Layer 充电表面：功率快照边沿锁存、百分比刷新、完整物理键所有权与屏幕休眠处理 |
| `app_core/src/app_manager_control_center.c` | Sys Layer 控制中心、活动卡片、设置入口与底部手柄 |
| `app_core/src/app_manager_control_detail.c` | 共用的数值调节页、静音和电源操作确认页 |
| `app_core/src/app_manager_pm*.c` | app-control、输入合并、显示 PM 和 system standby 协作 |
| `app_core/linker.lf` | 保留唯一的 App descriptor 链接段 |
| `app_core/tests/host/` | model、registry、gateway、lifecycle、mailbox、control、PM 和 adapter 测试 |
| `app_theme/` | 七档语义字体角色、暖色深色调色板与默认 LVGL 主题 |

主要依赖关系如下：

```text
ordinary task / UI callback / lifecycle callback / Sys Layer gesture
                    |
                    v
        navigation command gateway (8)
                    |
                    v
             UI worker mailbox
                    |
        +-----------+-------------+
        |           |             |
        v           v             v
    lifecycle    nav model    presentation
        |                         |
        v                         v
 static app routes         LVGL Page Screens
```

`app-control` 是显示、亮度、输入和 standby 策略的独立串行域。它通过 mailbox 请求
UI pause/resume，不直接修改 nav model 或页面对象。

## 3. 固定容量与运行模型

| 资源 | 上限 | 满时行为 |
| --- | ---: | --- |
| 驻留 App 槽 | `CONFIG_APP_MANAGER_MAX_RESIDENT_APPS`（默认 8） | 按驻留策略拒绝或淘汰 |
| Page 槽 | `CONFIG_APP_MANAGER_MAX_PAGE_INSTANCES`（默认 12） | `ESP_ERR_NO_MEM` |
| 导航命令槽 | `CONFIG_APP_MANAGER_NAV_COMMAND_CAPACITY`（产品基线 8，Kconfig 缺省 24） | `ESP_ERR_NO_MEM` |
| App/Page ID | 最多 31 字节加 `\0` | `ESP_ERR_INVALID_ARG` |
| Typed Blob | 96 字节，其中 payload 88 字节 | `ESP_ERR_INVALID_ARG` |
| 动画时长 | 1..2000 ms，0 表示使用默认值 | `ESP_ERR_INVALID_ARG` |

启用 `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` 后，导航模型、导航命令数组、
控制中心和任务切换器的状态存放在 PSRAM 中。导航信号量使用内部 RAM。

构建生成的只读图片由 Apps/App Theme manifest 聚合，装配层使用
`app_manager_image_resource_config_t` 将产品语义 ID 映射
到 mmap asset index。App descriptor 使用 `uint32_t icon_id` 绑定应用图标，最近任务快照
复制该 ID，任务切换器在任务行的 52 px 窗口内居中显示主图，资源缺失或 ID 为零时
回退 LVGL symbol。初始化时 App Manager 在 PSRAM 创建小型描述符表，并校验 LVGL 9
BIN magic、尺寸、偶数 stride、数据长度及语义 ID 唯一性。
不透明背景使用 `RGB565`，带独立透明度平面的图片使用 `RGB565A8`。描述符表在
发布前按语义 ID 原地排序，查询时使用二分查找。像素 payload 始终直接指向 `res` 分区的
mmap Flash 地址。`app_manager_get_image()` 返回的描述符持续到 `app_manager_deinit()`，
因此全部 LVGL Image 对象必须先由正常页面生命周期销毁。

`APP_MANAGER_IMAGE_VARIANT(id, variant)` 在查找键低 16 位保留基础图片 ID，
高 16 位选择设计尺寸、背景分块或精灵部件。零表示主图。
`app_manager_get_sized_image()` 先查找指定设计尺寸，缺失时再查找主图。
控制中心按选中资源的原尺寸绘制。

每个 App 节点拥有独立 Page 栈，App 节点本身组成前台历史：

```text
App history:  home <-> settings <-> setup
                                      ^ active_app

settings:     root <-> power <-> about
                                  ^ current_page
```

页面 arena 按 `APP_MANAGER_MAX_PAGE_INSTANCES` 分槽，每槽大小由
`CONFIG_APP_MANAGER_PAGE_STATE_BYTES` 唯一确定。Page definition 的 `memory_size` 必须
不大于 `APP_MANAGER_PAGE_STATE_BYTES`；页面分配和释放时只清零声明的范围。
`app_manager_this_page_memory()` 只在当前生命周期回调期间有效；ops 通过 callback-scoped
context 访问同一 Page state。页面成功释放后不得继续保存该指针。

`app_manager_config_t.max_resident_apps` 为 0 时使用
`CONFIG_APP_MANAGER_MAX_RESIDENT_APPS`。驻留策略为：

- `APP_MANAGER_RESIDENT_REJECT`：达到上限后拒绝新 App。
- `APP_MANAGER_RESIDENT_EVICT_OLDEST_BACKGROUND`：淘汰最旧、非 pinned 的后台 App。

`APP_MANAGER_APP_FLAG_PINNED` 阻止自动淘汰和普通后台清理。HOME 应标为 pinned；
默认双击 HOME 打开系统任务切换器，单击 HOME 在任务切换器或控制中心可见时先关闭该
表面，否则按当前活跃 App 路由：Home 处于根页时进入应用目录；Home 处于子页或
其他 App 活跃时回到 HOME 根页；这些手势均可配置（见第 10.1 节）。需要释放
其他后台 App 时提交 `APP_MANAGER_NAV_OP_CLEANUP_BACKGROUND`。

## 4. 静态 Registry 与 App-owned Routes

Page 实现由 immutable definition 描述，App 通过私有 route 表显式选择可导航页面：

```c
static const app_manager_page_definition_t s_example_root_definition =
{
    .handler = _example_page_handler,
    .memory_size = sizeof(example_page_state_t),
};

static const app_manager_page_route_t s_example_routes[] =
{
    {
        .page_id = "root",
        .definition = &s_example_root_definition,
        .user_data = NULL,
    },
};

APP_MANAGER_APP_EXPORT(example, 0U, "example", "example", "root",
                       APP_MANAGER_APP_FLAG_NONE, s_example_routes);
```

只有 App descriptor 写入 `.app_manager_apps`；`app_core/linker.lf` 对该段执行
`KEEP()` 并生成首尾符号。definition 和 route 表是普通 `const` 对象，通过 App
descriptor 可达，不存在独立 Page 链接段。宿主测试没有 ESP-IDF linker fragment，
因此内部 fixture 可通过 `app_manager_builtin.h` 中的
`app_manager_register_builtin_descriptors()` 安装固件生命周期内有效的 App 数组；
该函数不是运行时注册 API。

初始化按编译期单页容量一次性校验：

- App ID、Page ID 非空且长度合法；
- App ID 全局不重复，同一 App 内 Page ID 不重复；
- flags 合法，route 数组与数量一致且非空；
- 每个 App 的根 Page 恰好存在于自己的 route 表；
- route 的 definition 非空，且 definition 必须且只能设置 `.handler` 或 `.ops`；
- definition 的 `memory_size` 不超过 `APP_MANAGER_PAGE_STATE_BYTES`。

同一 Page ID 可存在于不同 App；同一 definition 也可由多个 App route 引用。每个 route
拥有独立的 `page_id` 和稳定、非托管 `user_data`，每次页面实例仍获得独立私有内存和
导航栈。公共页面必须由目标 App 显式 opt-in；未绑定 route 时导航返回
`ESP_ERR_NOT_FOUND`；公共 `app_manager_is_page_present()` 等布尔查询返回 `false`。
所有 descriptor、route 和 definition 生命周期覆盖整个固件运行期，不提供动态 App、
provider、lease、运行时裸 handler 创建或自由挂载接口。

## 5. Typed Blob 与 New Intent

导航参数使用固定 96 字节的版本化值：

```c
typedef struct app_manager_typed_blob
{
    uint16_t version;
    uint16_t type;
    uint16_t size;
    uint16_t reserved;
    uint8_t payload[88];
} app_manager_typed_blob_t;
```

提交命令时 request、ID 字符串和整个 blob 都复制到 command slot；调用返回后，调用方
可立即释放 request 和 ID 存储。异步 completion 的 `context` 不复制，调用方必须保证它
持续有效直到 completion 执行。

有效 blob 必须满足：

- `version == APP_MANAGER_TYPED_BLOB_VERSION`；
- `size <= APP_MANAGER_TYPED_BLOB_PAYLOAD_BYTES`；
- `reserved == 0`。

首次创建 App/Page 时，参数在 `ONSTART` 前已经可通过
`app_manager_this_page_arguments()` 读取。重复 RUN 已有 App 或 OPEN 已有 Page 会完整
替换原参数并发送 `ONNEWINTENT`。后台目标的 `ONNEWINTENT` 发生在其
`ONMOUNT/ONRESUME` 之前；若目标正在前台，Screen 仍然可用，但 UI 只能在
`ONMOUNT` 中创建。

## 6. 页面生命周期

一个正常页面实例遵循：

```text
ONSTART -> ONMOUNT -> ONRESUME -> ONPAUSE -> ONUNMOUNT -> ONSTOP
```

`ONNEWINTENT` 是已有实例接收新参数的旁路消息，不替代上述阶段。普通导航中，source
成功 `ONPAUSE` 后，target 会在 presentation start 和目标首帧之前收到 `ONRESUME`。
此时 target 已拥有前台活动资源，但 nav model 尚未提交；动画成功结束、source 清理完成
后才成为稳定前台。若提交前失败，已经 RESUME 的 target 会收到补偿性 `ONPAUSE`，因此
页面必须允许一次 `ONRESUME -> ONPAUSE` 配对发生在从未稳定可见的导航尝试中。

| 消息 | 所有权边界 | 应执行的操作 |
| --- | --- | --- |
| `ONSTART` | Page 实例和私有内存开始存在 | 初始化非视觉状态和长期句柄的无效值 |
| `ONMOUNT` | 框架已创建该 Page 的 Screen | 只在 `app_manager_this_page_screen()` 下创建 UI |
| `ONRESUME` | source 已暂停，Page 即将参与目标首帧；nav 尚未提交 | 启动 timer、订阅、输入和活动会话 |
| `ONPAUSE` | Page 离开前台，或未提交导航正在补偿回滚 | 停止 timer、退订、关闭输入和活动会话 |
| `ONUNMOUNT` | Screen 仍可访问 | 删除页面 UI 并清空所有 LVGL 对象指针 |
| `ONSTOP` | Page 实例即将释放 | 释放剩余非视觉资源；此时没有可用 Screen |
| `ONNEWINTENT` | 已有实例参数已更新 | 读取并消费最新 Typed Blob |

资源放置规则：

- `ONMOUNT/ONUNMOUNT` 只管理 LVGL UI。
- `ONRESUME/ONPAUSE` 只管理前台活动资源。
- `ONSTART/ONSTOP` 管理页面实例级非视觉状态。
- `ONRESUME` 启动的 timer、订阅、输入和活动会话可在动画期间产生副作用；回调只能操作
  target 自己的已挂载 Screen，不得把动画完成或 nav model 提交作为隐含前提。
- `ONRESUME/ONPAUSE` 必须成对可补偿。`ONPAUSE` 清理失败时保留有效 handle 并报告错误，
  不得提前销毁 UI 或假定 source 已恢复。
- 不得用 `lv_screen_active()` 作为页面根节点；它在动画期间并不表示当前 lifecycle callback 的
  所有者。
- lifecycle callback、ops context、`this_page_*` 返回值和 route `user_data` 不提供跨任务
  UI 所有权。
- 清理错误只允许从 `ONPAUSE` 或 `ONSTOP` 报告。
- 框架会在 `UNMOUNT` 删除 Page Screen 时保存最多四个可垂直滚动后代的滚动偏移，并在下一次
  `ONMOUNT` 后恢复；每个后代用最多八层子对象索引路径定位。这样在 Page 实例生命周期内，
  前进/返回、应用切换和屏幕暂停/恢复都能保持可见位置。页面仍需在 `ONMOUNT` 中从干净对象树
  创建 UI，不需要保存任何 LVGL 指针。`ONNEWINTENT` 仅在参数存在性或内容变化时丢弃待恢复的
  滚动快照；无参数或相同意图重入会保留该快照。

## 7. 独立 Screen 与转换引擎

presentation 初始化一个永久 neutral Screen。Page 在 MOUNT 前由框架创建独立
LVGL Screen，在 UNMOUNT 后删除。稳定前台只有一个 Page Screen；后台页面没有
LVGL 对象。启用 `CONFIG_APP_MANAGER_PRESENTATION_SNAPSHOT_ANIMATION` 时，符合条件的
动画仅在 PSRAM 中按需分配两张全分辨率 RGB565 快照。368 x 448 面板上每张 329,728 B，
合计 659,456 B（644 KiB）。即时切换不分配快照。动画完成、取消或回退时先删除已有的
overlay，再释放缓冲。分配失败只影响当次转场。

对有效的非 `NONE` 转场，后端先采集 source 与 target，再将两张 Image 放入 target Screen
的全屏不透明 child overlay 并只动画 Image；target 因而在动画开始后保持 active，而其 live
对象树被 overlay 覆盖。两张 Image 共同覆盖整个 overlay，因此 overlay 保留不透明遮挡判定，
跳过自身的背景填充。动画完成时先删除 overlay，随后才交付既有 lifecycle completion，
避免 source 清理时仍有 Image 引用快照。显式关闭功能或快照资源/采集/对象/动画失败时，自动回退
`lv_screen_load_anim()` 原生路径。原生调用仍使用 `auto_del=false`，Screen 的最终删除继续由
lifecycle 决定。非空 Page Screen 必须至少有一个覆盖全屏的不透明直接 child，整个对象树也
不得设置 `LV_OBJ_FLAG_OVERFLOW_VISIBLE`；透明根或需要屏外绘制的页面会在该次转场回退
原生动画。

支持 14 种实际效果和一个配置占位值：

| 类别 | 枚举 |
| --- | --- |
| 配置占位 | `DEFAULT` |
| 立即切换 | `NONE` |
| 淡入 | `FADE` |
| 覆盖 | `COVER_LEFT`、`COVER_RIGHT`、`COVER_UP`、`COVER_DOWN` |
| 推动 | `PUSH_LEFT`、`PUSH_RIGHT`、`PUSH_UP`、`PUSH_DOWN` |
| 揭示 | `REVEAL_LEFT`、`REVEAL_RIGHT`、`REVEAL_UP`、`REVEAL_DOWN` |

四类默认转换保存在 `app_manager_config_t`：

| 场景 | 默认值 |
| --- | --- |
| App 前进 | `FADE`, 220 ms |
| App 返回 | `FADE`, 220 ms |
| Page 前进 | `PUSH_LEFT`, 220 ms |
| Page 返回 | `PUSH_RIGHT`, 220 ms |

每个 `app_manager_nav_request_t` 可覆盖 effect 和 duration。`DEFAULT` 使用场景默认
effect；duration 为 0 使用场景默认时长；`NONE` 始终禁用动画并忽略时长。

### 7.1 提交顺序

App/Page 前进：

```text
target START 或 NEW_INTENT
target MOUNT
source PAUSE
target RESUME
presentation start，提交目标首帧并播放 source -> target
source UNMOUNT
提交 nav model
完成命令
```

Page 返回或 App 退出：

```text
target MOUNT（没有目标时使用 neutral）
source PAUSE
target RESUME（没有目标时跳过）
presentation start，提交目标首帧并播放 source -> target/neutral
source UNMOUNT -> STOP
提交 nav model
完成命令
```

target `ONRESUME` 先于 presentation start，因此它的 timer、订阅、输入和活动会话在整段
动画期间已经运行；透明屏障只阻止 LVGL 触摸，不撤销这些资源产生的服务请求、事件回调
或其他外部副作用。target lifecycle callback 此时可以更新自己的 Screen，但不得依据 active/present
查询判断导航已经提交。

presentation 无法启动时，若能立即加载 target，则降级为 `NONE` 并继续执行动画后的清理
和提交；否则框架先向 target 发送补偿性 `ONPAUSE`，再恢复 source（START/MOUNT/立即加载/
RESUME），最后 UNMOUNT target 并回滚其创建状态。动画结束后的 source `STOP` 失败也使用
相同补偿顺序，最终以原错误完成命令。target 补偿 PAUSE 失败时不得 UNMOUNT target 或 RESUME source；框架保留 target
的 Screen 和活动资源并提交为前台，以原始错误完成命令。source 根据转换类型保留为
`UNMOUNT_ONLY`、`DESTROY_PAGE` 或 `DESTROY_APP` cleanup owner；后续导航先重试该动作，
避免两个页面同时持有前台会话。`UNMOUNT_ONLY` 不会 STOP 后台驻留 Page；
`DESTROY_APP` 只销毁页面、Screen 和运行节点，静态 descriptor 始终有效。

`BACK_TO` 只在起点和最终目标之间播放一次动画；中间页面按栈顶到栈底执行 STOP/free，
清理失败前已经成功移除的页面属于允许的部分提交。

动画期间 presentation 在 Sys Layer 放置透明触摸屏障。它只阻止 LVGL 触摸，不阻止
HOME、POWER 或 app-control。新导航到达时先把当前动画推进到完成回调和稳定 target，
再执行 FIFO 中的下一条命令。Screen 创建或动画启动失败遵循上述降级或补偿回滚规则，
任何失败都不能绕过 target PAUSE、遗失 cleanup ownership 或形成双 active 会话。

`app_manager_is_transitioning()` 可区分动画临时状态。动画期间 active/present/userdata
等拓扑查询返回与 Screen 暂停相同的保守值，不能把 `false` 或 `NULL` 解释为实例已被
销毁。

### 7.2 Sys Layer 边缘返回

边缘返回属于 app-manager 的系统级输入，不属于任何 App 或 Page。框架在触摸输入设备上
安装可穿透的 read callback 门控，并在 Sys Layer 保留左右两个不可点击的可用性标记。
在屏幕任意位置，门控都会比较每次采样与按下起点的位移。任一方向超过下表的方向判定
阈值后，本次触摸不再触发点击或后续长按，即使手指滑回起点也一样。LVGL 仍接收拖动、
滚动和松手事件。

按压起点落在边缘区域、向屏幕内部移动达到手势启动距离后，才判定为返回手势。
在此之前，边缘下方的控件仍可处理点击和滚动。判定为返回手势后，控制器调用
`lv_indev_wait_release()` 取消原按压的 click 并接管后续指针序列。门控会识别系统
浮层。控制中心或任务切换器打开时，边缘手势在松手后关闭最上层界面。调节页或确认页
会回到原入口。页内模态 sheet 标记为输入屏障时，边缘手势不接管该按压。手势反馈是独立的 `64x144`
A8 Canvas indicator，不接收点击，也不进入 Page 的 MOUNT/UNMOUNT 生命周期。
框架不携带静态图片，也不依赖 LVGL Vector 或 ThorVG；弧形 alpha mask 在初始化时以
Q15 整数运算程序化生成。indicator 从本次手势所属的屏幕外侧水平移入；两侧图标文本都
使用 `LV_SYMBOL_LEFT`，不改用 `LV_SYMBOL_RIGHT`。

一次有效手势必须同时满足：

- 全局边缘返回开关已启用；
- Screen 处于稳定可交互状态，没有页面动画、Screen suspend 或 deinit；
- 当前页面存在合法返回目标；
- 指针起点位于左侧或右侧边缘启动区域，向内移动至少达到手势启动距离，且没有以纵向
  位移为主，并继续移动到提交阈值。

0.7.1 的几何参数按显示分辨率计算并限制上下界：

| 参数 | 计算规则 |
| --- | --- |
| 边缘启动宽度 | 屏宽 8%，限制为 24..32 px；368 px 屏宽下为 29 px |
| 手势启动距离 | 等于边缘启动宽度；达到该向内位移前不接管按压 |
| 提交距离 | 屏宽 15%，限制为 48..80 px；368 px 屏宽下为 55 px |
| 方向判定 slop | 屏宽 3%，限制为 10..16 px |
| armed 回退滞回 | 提交距离的 1/5，限制为 10..18 px |
| Canvas 尺寸 | 固定 64x144 px，手势期间不缩放、不变形 |
| indicator Y 锚点 | 按下时以触点居中并限制 8 px 垂直边距，本次手势内保持固定 |
| indicator 样式 | 固定 `APP_THEME_COLOR_PLUME_HI`（`#393430`）、不透明度 220；仅轮廓边缘使用 1 px alpha 抗锯齿 |

Canvas 使用一块 9,220 bytes（64x144 A8 + 4 B 对齐余量）的固定外部 RAM BSS draw buffer
（`APP_MANAGER_EXT_BSS` -> `.ext_ram.bss`；产品启用
`CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`），不在手势期间分配内存。
弧形按行计算：先按 `u = abs(2*y-(H-1))/(H-1)` 将行坐标归一化到 Q15，再计算
`smooth = u * u * (3 - 2 * u)` 和 `depth = 62 - (62 - 28) * smooth`，把有效深度
从中部 62 px 平滑收窄到上下端 28 px。
左侧填充 `[0, depth)`，右侧填充 `[64-depth, 64)`；左右手势共用同一缓冲区，仅在捕获
侧发生变化时重新生成镜像轮廓并 invalidate Canvas。

向内位移达到 slop，且垂直位移不大于向内位移的两倍时锁定水平方向。尚未锁定时，只有
垂直位移达到两个 slop，且大于两倍的非负向内位移时才抑制本次序列；位于两者之间的
斜向移动保持未决并继续观察，避免轻微垂直偏移导致误取消。明显向外移动超过一个 slop
时仍立即取消。向内位移达到提交距离后进入 armed；回撤到“提交距离减滞回值”以下才
解除 armed，避免阈值附近抖动反复切换。

Home 根页始终没有手势返回入口，即使全局开关已启用；Home 子页返回上一 Page。
其他 App 优先返回栈内的上一 Page。位于栈底时，手势返回需要 App 历史中有前一个 App。
没有目标时边缘标记保持无效，边缘输入继续由正常 LVGL hit-test 处理。

手势跟踪期间框架只按 `inward / trigger_distance` 更新 Canvas 的水平位置。左侧 X 从
`-64` 移到 `0`，右侧 X 从屏宽移到“屏宽减 64”；Canvas 尺寸、轮廓、不透明度和 Y
锚点全程不变。`LV_SYMBOL_LEFT` Label 是 Canvas 子对象，仅在进入 ARMED 后显示，回撤
解除 ARMED 后立即隐藏。Page Screen 的坐标、透明度、样式和 active 状态不随手指实时
变化，也不创建全屏快照。手势跟踪阶段绝不采集快照；释放前未达到阈值、方向错误、输入
取消或状态被抢占时，只复位 indicator，不产生导航命令；达到阈值后提交一条既有异步
`BACK`，并由 Page/App 返回场景的默认动画完成实际 Screen 切换。

按下时手势控制器会取得 navigation epoch token，并在移动和释放时持续校验。若期间已有
其他导航获得准入，token 立即失效，本次手势只隐藏 indicator，不提交过期 `BACK`；
释放时的条件提交还会再次核对 epoch 和当前 source App。成功提交后命令仍进入统一的
固定容量命令 FIFO，不建立第二套导航队列。

新导航开始、Screen suspend 或 deinit 会取消尚未提交的指针序列并隐藏 indicator；
Screen resume 或导航稳定结束后重新计算当前页面是否允许捕获。已经成功准入 navigation
gateway 的手势 `BACK` 不会因随后关闭开关而撤销，仍按普通异步导航的 exactly-once
完成语义达到稳定状态。

运行时开关是公共 API，不增加 `app_manager_config_t` 字段：

```c
esp_err_t app_manager_back_gesture_set_enabled(bool enabled);
bool app_manager_back_gesture_is_enabled(void);
```

初始化成功后全局开关默认为 `true`。
`app_manager_back_gesture_set_enabled(false)` 会阻止新手势并复位尚未提交的 indicator；
`app_manager_back_gesture_is_enabled()` 只报告这个全局策略值，不表示当前页面一定存在返回
目标。Home、无 App 历史、Screen 暂停或动画期间，策略值仍可能为 `true`，但有效捕获为
`false`；初始化前和 deinit 后 getter 返回 `false`。setter 在策略已应用或已保存供下次
Screen resume 使用时返回 `ESP_OK`，否则返回准入或 UI dispatcher 错误。
页面在 `ONMOUNT` 中调用 `app_manager_this_page_bind_back()`，返回控件在已挂载
页面存续期间有效。仅在存在返回目标，且全局边缘返回关闭或 App 处于独占流程时，
框架显示该控件。业务页面不得直接访问或重排 Sys Layer 手势诊断标记对象。

### 7.3 控制中心

控制中心位于 LVGL Sys Layer。指针读回调跟踪从顶部 24 px 内开始的拖动，左右各留出
76 px 给页面控件。点按仍由页面处理。向下位移大于水平位移且达到 8 px 时，控制中心
接管手势，松手时向下位移达到 48 px 即打开面板。点顶部或两侧空白处、从边缘向内滑动、
按默认配置单击 HOME 或导航到其他页面都能关闭面板。

不透明面板在 140 ms 内纵向滑动，底层页面不变暗。过渡期间全屏遮罩拦截输入。
退场一开始即对外报告不可见，面板完全隐藏后才恢复下拉捕获。熄屏、待机、导航开始、
策略禁用、`hide()` 和 deinit 会取消动画并立即隐藏面板。首次打开时才构建控件，
此时适配器已能解析图标。

页头左侧显示时间，右侧显示日期。时间无效时显示「控制中心」和「时间未同步」。
活动卡片位于系统入口之前。亮度与音量作为一对显示只读百分比，点按后打开对应调节页。
Wi-Fi 和蓝牙磁贴成对显示连接状态，点按后通过 `APP_MANAGER_NAV_OP_OPEN_PAGE` 打开对应设置页。
已连接的 Wi-Fi 名称过长时省略末尾。无线服务不可用或蓝牙正在切换时，对应磁贴
禁用。静音、熄屏以及设备支持的待机操作各自打开独立确认页。
亮度与音量调节页以及静音显示「完成」，熄屏与待机确认显示「取消」。

`app_manager_level_editor_open_async()` 请求打开单个参数的调节页。调节页覆盖当前
应用或已展开的控制中心。返回时取消未完成的调节，回到原入口。扬声器静音时，音量调节页
显示「已静音 · 解除后生效」。调整音量会保留静音状态。两类调节都遵循以下行为。

- 按下只记录起点。横向短拖可微调，超过调节区宽度的四分之一后加快变化。
  只有在区域内松手且最终值发生变化时才提交一次。
- 纵向手势、输入设备重置和移出区域后松手都会取消预览。读回值与预期一致时
  保持当前手势，外部改值优先于尚未结束的拖动。
- 亮度将 0–100% 映射到 16–255。取消时恢复原始硬件值。快捷键调节亮度或系统接收
  外部亮度写入后会更新版本号，旧手势的预览、取消和排队中的提交随即失效。
  PM 完成写入后，调节页读回保存值。
- 音量拖动预览每 60 ms 最多请求一次编解码器。预览或提交失败时，调节页读回音量。
  若仍为本次调节的临时值，则恢复拖动前的音量，恢复过程不请求写入存储。
  音频通路中断后，即使调节页已经关闭，控制中心也会在通路恢复时重试。
  期间通过快捷键设置的新音量优先。静音保留音量。音频通路不可用时，音量与静音入口均禁用。

有已挂载的应用卡片时，面板允许纵向滚动，底部固定的 52 px 手柄仅在内容溢出时显示方向图标。
点按手柄可回到页首，在页首点按则收起控制中心。上拖手柄达到 48 px 即收起，
较短的拖动会回弹。在页尾重新起手上滑也能收起。

App 卡片：应用可选地通过 `APP_MANAGER_APP_EXPORT_META_CARD` 绑定静态
`app_manager_control_center_card_ops_t`。provider 是串行化的单例视图：其指针必须在所有已
注册 App descriptor 中唯一，并且同一时间最多挂载一张使用它的卡片。provider 暴露
`is_active`、`mount`、`refresh` 和 `unmount`，四个回调均为必填并在 LVGL worker 上执行。
`mount` 接收全宽、可交互且由应用控制的宿主并返回不透明 state；表面打开期间由 `refresh`
更新；卡片失活、表面关闭、导航开始、屏幕休眠或 manager deinit 时，控制中心先删除宿主树，
再调用 `unmount` 释放应用资源。首次挂载失败后最多重试三次；重试期间已经挂载的卡片保留其
宿主与状态。provider 按应用的 `launcher_order` 排序；卡片 provider 的数量由
`CONFIG_APP_MANAGER_CONTROL_CENTER_CARD_MAX` 单独限制，产品注册的 provider 超过上限时由
registry 校验直接拒绝，而不是在运行时静默丢弃卡片。音乐、时钟与录音分别用该契约提供播放、
计时和录音卡片。时钟 provider 将倒计时、秒表与专注作为相互独立的行，同时活动的计时器都会
保留在卡片中，点按整行打开对应计时器。秒表按累计时长显示，包含小时。
点按音乐与录音卡片同样打开对应应用。
provider 只读取线程安全的服务快照，并提交非阻塞服务或导航请求；不得保留 Page state、
Page Screen、活动订阅或已 `unmount` 的 LVGL 对象。`is_active` 表示当前存在需要卡片的持续
操作；服务冷启动不可用或快照读取失败本身不会激活卡片。卡片挂载后若后端服务随后失败，
provider 渲染不可用、错误和忙碌状态，并禁用这些状态下无效的动作，而不是保留陈旧动作。控制中心入场和退场动画期间，仅由全屏
过渡遮罩阻止输入，卡片宿主本身保持可交互。产品未选择某 App 时，其卡片 provider 也不会
进入固件。

服务桥：app_manager 不依赖 connectivity/device_link/time/audio，控制中心经注入的
`app_manager_control_center_ops_t`（`app_manager_config_t` 可选字段）读取与请求；
`main/app_runtime_control.c` 从 `connectivity_manager`、`device_link_service`、
`time_service`、`audio_service` 适配。无线磁贴需要同时提供读写回调，点按后打开设置。
音量行需要同时提供 `get_volume` 和 `set_volume`。缺少 `set_volume_persisted` 时，松手
仅应用音量。ops 的 getter 在 LVGL worker 上运行且
非阻塞；setter 只入队（Bluetooth 使用 0 等待），或执行由 audio_service 串行化的短
codec 控制传输；落定的一字节 flash 提交由 `audio_service` 排入 chore worker，LVGL
worker 从不执行它。持久化因此不归 app_manager：`volume` 这个 key 由 `audio_service` 持有，
它在 `audio_service_init()` 之后恢复、由工厂复位擦除；`main/app_runtime_control.c`
只转调落定请求，因此表面仍然区分「拖动预览」与「已提交电平」，却不必知道电平存在何处。

可配置按键动作使用独立可选字段 `app_manager_key_action_ops_t`。
`main/app_runtime_control.c` 使用与控制中心相同的 `audio_service` 读取、持久化音量
步进和静音调用填充它；音量或静音回调对为 NULL 时对应动作不受支持，在设置页动作选择
器中显示为不可选。回调在 app-control worker 上运行且不得阻塞；音量持久化仍归
`audio_service`。

屏幕处于活动状态且页面转场结束后才能下拉。独占流程、模态面板、电源菜单、
最近任务和已打开的调节或确认页优先处理输入。熄屏时先暂停页面，再关闭控制中心。

运行时开关与公共 API：

```c
esp_err_t app_manager_control_center_show(void);
esp_err_t app_manager_control_center_hide(void);
bool      app_manager_control_center_is_visible(void);
esp_err_t app_manager_control_center_set_enabled(bool enabled);
bool      app_manager_control_center_is_enabled(void);
esp_err_t app_manager_level_editor_open_async(app_manager_level_t level);
esp_err_t app_manager_pm_request_standby(void);
bool      app_manager_pm_is_standby_supported(void);
```

`app_manager_pm_request_standby()` 复用 suspend 路径，屏幕熄灭后立即进入 standby，不等待
配置的待机延时；任何用户活动或唤醒都会取消该意图。不支持待机的产品上该接口返回
`ESP_ERR_NOT_SUPPORTED`，调用方必须先通过 `app_manager_pm_is_standby_supported()`
隐藏待机控件。

### 7.4 充电表面

充电表面是 app-manager 的系统级界面（`app_manager_charging.c`），不属于任何 App 或
Page。只有在收到有效充电快照时才在 LVGL Sys Layer 创建一个不透明的全屏表面。该表面与
模态 sheet 一样标记 `user flag 1`，因此边缘返回手势不会捕获其上的按压；触摸按压会立即
关闭表面。它唯一的动效是内容列 120 ms 的不透明度淡入，满足解析后的 `micro` 动效预算。

输入所有权覆盖完整的物理按键序列。表面可见时，首个 DOWN/CLICK/LONG_PRESS 由 App
Manager 消费、投递关闭，并仍通知 PM 用户活动，因此按键即使不进入正常 PM 输入路径也能
唤醒 dim 屏幕；后续 UP 与 CLICK 也一并消费，因此关闭后 POWER 不会关屏、HOME 不会
导航；长按会消费其后的 UP 而不产生 click。绑定 `POWER_MENU` 时转发 POWER 长按事件。

功率桥在 publisher task 调用 `app_manager_charging_update(info)`。初始化后的第一条有效
充电快照即视为上升沿，即使设备开机时已经在充电。每个充电会话只显示一次；用户关闭后
锁存到充电状态下降并再次上升。表面可见时，后续快照原地更新百分比；未知百分比
（`battery_percent < 0`）显示为 `--`，不伪装成 `0%`。无效快照（`valid == false`）保持
最后一次有效的充电状态，不因 PMU 的瞬时采样失败而隐藏表面。下降沿拥有 generation
校验的关闭事务：投递失败时保留 generation 锁存，下一次充电快照会重试关闭；新的上升沿、
screen suspend 或 deinit 也会清除该锁存。show 在发布 `visible` 后再次校验 generation，
因此 show 窗口内拔线不会留下过期的全屏表面。Screen suspend 会隐藏表面
并取消已排队的 UI 操作，但不清除会话锁存，因此正常唤醒不会重放。若熄屏事务中止，适配器
的表面快照会调用充电恢复路径，恢复失败挂起前可见的会话。若挂起期间屏幕唤醒请求被拒绝，
会话保持锁存，后续充电快照会先重试唤醒再显示表面。deinit 在 LVGL worker 上删除表面树后
再进行 presentation teardown。

```c
esp_err_t app_manager_charging_update(const app_manager_charging_info_t *info);
```

充电表面在 96 × 96 px 窗口内居中显示按面板导出的主题图 `0x57D0`。
图片缺失时回退到 `LV_SYMBOL_CHARGE`。

## 8. 统一导航 Gateway

所有导航使用 `app_manager_nav_request_t`：

| operation | 语义 |
| --- | --- |
| `RUN` | 创建 App，或把已有 App 提到前台 |
| `START_EXCLUSIVE` | 启动首个 App，导航仅限本应用内的页面 |
| `FINISH_EXCLUSIVE` | 从独占根页切换到另一个 App，并移除首个 App |
| `EXIT` | 退出指定 App |
| `EXIT_SELF` | 退出发起生命周期回调所属的 App |
| `OPEN_PAGE` | 打开静态 Page；必要时启动或前置目标 App |
| `BACK` | 返回栈内的上一 Page，位于栈底时退出当前 App |
| `BACK_TO` | 返回到当前 App 栈中已有的指定 Page |
| `REMOVE_PAGE` | 删除指定 Page；删除当前页按 BACK 处理 |
| `CLEANUP_BACKGROUND` | 重试清理所有非 pinned 后台 App |

`EXIT_SELF` 只在 lifecycle callback 内接受，request 的 `app_id` 必须为 `NULL`；gateway
会在 callback 返回前复制 owner ID。普通 task 或一般 LVGL event 应使用 `EXIT`、`BACK`
或其他显式导航操作。

`OPEN_PAGE` 只接受 registry 中的静态 Page ID：

- 冷启动时默认先创建根页，目标页与根页不同时再创建目标页。声明
  `APP_MANAGER_APP_FLAG_TRANSIENT_ROOT` 的 App 只创建目标页。若根路由提供
  `resolve_entry`，框架会在冷启动 `RUN`、对驻留根页执行 `RUN` 或显式
  `OPEN_PAGE` 请求根页时，在挂载前读取快照并解析入口。回调返回静态 Page ID
  或 `NULL`（打开根页）。对驻留的非根页执行 `RUN` 会恢复该页。
- App 在后台时把它提到前台；
- Page 已存在时更新 intent，并执行一次 back-to；
- Page 不存在时创建并压入目标 App 的页面栈。

向已驻留的 App 压入新页时，如果栈顶是由 `APP_MANAGER_APP_FLAG_TRANSIENT_ROOT`
标记的根页，框架会移除它，即使该 App 原本在后台。仅切换应用不会移除根页。

声明 `.transient = true` 的路由在多页流程内保留返回历史。压入非临时页时，框架
从目标栈顶移除连续的临时页，保留更早的普通页面。两条移除规则都在转场收尾、
导航完成通知之前执行，无需再次投递邮箱请求。STOP 失败时，导航报告错误并尝试
恢复来源页，不会重新启动已停止的实例。

### 8.1 同步 API

```c
app_manager_nav_request_t request =
{
    .operation = APP_MANAGER_NAV_OP_RUN,
    .app_id = "settings",
    .transition = {.effect = APP_MANAGER_TRANSITION_DEFAULT},
};

esp_err_t result = app_manager_navigate(&request, UINT32_MAX);
```

`app_manager_navigate()` 只能由非 UI task 调用。它等待动画、生命周期和必要清理达到
稳定结果；在 UI worker 上调用返回 `ESP_ERR_INVALID_STATE`。

同步超时沿用 mailbox 安全语义：

- 命令尚未开始时取消，回调不会执行；
- 命令已经开始时继续等待稳定完成，但最终向调用者返回 `ESP_ERR_TIMEOUT`。

因此同步 API 返回后，栈上 request 可以安全销毁，即使实际等待超过指定 timeout。

### 8.2 异步 API

```c
static void _navigation_complete(esp_err_t result, void *context)
{
    /* 在 UI worker 上运行。 */
}

app_manager_nav_request_t request =
{
    .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
    .app_id = "settings",
    .page_id = "power",
};

esp_err_t admitted = app_manager_navigate_async(
                         &request, _navigation_complete, context);
```

`app_manager_navigate_async()` 可从普通 task、LVGL event、navigation completion 或
lifecycle callback 调用。返回值只表示 command slot 和 mailbox 准入；准入成功后的最终
结果由 UI worker 上的 completion 给出。生命周期回调内的重入请求进入同一 FIFO，不会
递归修改当前 nav model。

固定 command pool 容量由 `CONFIG_APP_MANAGER_NAV_COMMAND_CAPACITY` 决定（产品基线 8）。池满或 mailbox 拒绝时立即返回 `ESP_ERR_NO_MEM`，此时
completion 不会执行。

## 9. 清理失败与失败回滚

raw handler 是 `void`。`ONPAUSE` 或 `ONSTOP` 释放资源失败时必须报告：

```c
esp_err_t result = event_bus_unsubscribe(state->subscription);
if (result != ESP_OK)
{
    app_manager_this_page_report_cleanup_error(result);
    return; /* 保留有效 handle，后续重试。 */
}
state->subscription = EVENT_BUS_SUB_HANDLE_INVALID;
```

typed ops 的 `pause` 和 `stop` 直接返回 `esp_err_t`；未提供的回调视为成功的 no-op，
不得再调用 `app_manager_this_page_report_cleanup_error()` 重复报告。

框架只记录当前回调报告的第一个非 `ESP_OK` 错误：

- PAUSE 失败时页面仍保持 active，不继续 UNMOUNT/STOP；
- STOP 失败时实例、私有内存和未释放句柄继续归原 owner；
- 未提交 target 已经 RESUME 时，回滚必须先执行 target PAUSE，再 UNMOUNT target 和
  RESUME source；应用应把它视为正常的补偿性生命周期配对；
- target 的补偿 PAUSE 失败时保留 target 的 Screen、活动资源和 recovery ownership，
  不得继续 UNMOUNT target 或 RESUME source；
- 返回/退出的 STOP 失败会在 target 补偿成功后恢复 source Page，而不是提交半个前台；
- 后台清理、驻留淘汰和 deinit 可再次执行同一清理；
- 释放失败后不得提前清空 handle，否则框架无法替业务代码恢复所有权证据。

`ONMOUNT/ONUNMOUNT` 不提供 cleanup error 通道。LVGL Screen 创建、删除或动画启动失败
由 presentation/lifecycle 自身回滚。任何失败路径都不得丢失 Page slot、Screen
或 cleanup ownership。

## 10. Screen Suspend、Resume 与 Deinit

### 10.1 可配置按键与系统任务切换器

每个逻辑按键（`APP_MANAGER_KEY_HOME`、`APP_MANAGER_KEY_POWER`）的单击、双击和长按
各绑定一个 `app_manager_key_action_t`：`NONE`、`HOME_DEFAULT`、`BACK`、`CONTROL_CENTER`、
`TASK_SWITCHER`、`SCREEN_TOGGLE`、`BRIGHTNESS_UP`、`BRIGHTNESS_DOWN`、`VOLUME_UP`、
`VOLUME_DOWN`、`MUTE_TOGGLE`、`POWER_MENU`。S3 和 P4 默认将 HOME 单击设为 `HOME_DEFAULT`、
双击设为 `TASK_SWITCHER`、长按设为 `NONE`。POWER 单击、双击、长按分别对应
`SCREEN_TOGGLE`、`NONE` 和 `POWER_MENU`。

Mosaico 将 AI 键映射到逻辑 HOME，默认单击、双击、长按分别对应
`HOME_DEFAULT`、`TASK_SWITCHER`、`POWER_MENU`。BOOT 键映射到逻辑 POWER，默认单击为 `SCREEN_TOGGLE`，双击和长按均为 `NONE`。熄屏后首次按任一键唤醒屏幕并消费本次单击。
硬件 POWER 不参与软件绑定和事件注入。该产品支持 CPU 待机。后台唤醒时保持熄屏并重新计算待机延时。启用抬腕亮屏后，确认抬腕即可唤醒显示。

`HOME_DEFAULT` 是情境相关的 HOME 单击动作：任务切换器可见时提交
`APP_MANAGER_NAV_SYSTEM_TASK_SWITCHER_SHOW` 切换关闭（任务切换器位于被覆盖的控制中心
之上）；控制中心可见时提交 `APP_MANAGER_NAV_SYSTEM_CONTROL_CENTER_SHOW` 切换关闭并播放
退场动画；否则按活跃 App 快照路由：Home 根页提交 `RUN` 进入应用目录，Home 子页或
其他 App 提交 `OPEN_PAGE(home, root)`，快照不可用时不动作。`BACK` 通过导航网关提交
`APP_MANAGER_NAV_SYSTEM_BACK` 并遵循边缘返回规则：系统表面可见时只关闭可见的任务
切换器或控制中心，页面模态 sheet 活跃时不动作，永远不从 Home 根页退入 App 历史，
其余情况为当前 App 提交 `APP_MANAGER_NAV_OP_BACK`。首次开机的独占流程期间按键动作
被抑制。

电源菜单接管 Sys Layer 并保持亮屏。菜单提示松开当前按键，松开后才可选择操作。执行前，短按 HOME 或 POWER 可关闭菜单。
点选「关机」或「重启」后进入二次确认。确认后以常规保存规则暂停前台页面，
等 app-control 完成已排队的设置写入，再通过 `power_ops` 请求运行时执行。
请求失败时恢复页面并提供重试入口。

Mosaico 的 `keymap` 从 v1 或 v2 迁移到 v3 时保留 AI 绑定，用 BOOT 默认值初始化闲置的 POWER 行。v3 中显式选择的 `NONE` 会保留。
S3 和 P4 从 v1 迁移时，仅将 POWER 长按的 `NONE` 替换为 `POWER_MENU`。
v2 中用户显式选择的 `NONE` 会保留。绑定保存在 `keymap` 这一带版本的 NVS blob 中，由
`app_manager_factory_reset_persisted_state()` 擦除；版本、长度或动作字节非法时恢复默认
值，已知动作但当前构建缺少对应可选音频回调时按 `NONE` 加载。公共接口为
`app_manager_key_binding_get()`、`app_manager_key_binding_set()`、
`app_manager_key_binding_reset_defaults()` 和 `app_manager_key_action_is_supported()`；
setter 立即更新原子快照并把 blob 写入排到 app-control worker。音频动作使用可选配置
字段 `app_manager_key_action_ops_t`：音量通过 `get_volume`/`set_volume_persisted` 以
10 个百分点步进（持久化仍归 `audio_service`），静音通过 `get_mute`/`set_mute` 切换。
在 100% 继续增加或在 0% 继续降低音量时跳过存储请求。每次快捷键成功改值都会使旧拖动手势失效，
即使下一次按键又把音量调回相同的百分比。
亮度在可用面板范围内按 10 个百分点步进，并走正常亮度持久化路径。

同一按键的单击与双击仅在该键存在非 `NONE` 双击动作时由 app-control 在 350 ms 窗口内
消歧：窗口内第二次点击执行双击动作，窗口到期执行单击动作；没有双击动作时单击立即
执行。长按先取消待定窗口再执行自身动作。长按动作使面板休眠时，其尾随松手被消费且
不再唤醒面板。普通熄屏时持续按住 POWER 可在唤醒后触发绑定的 `POWER_MENU`，其他唤醒手势只恢复显示；
standby 准备和 deinit 取消待定窗口。所有导航动作在 worker 状态机决出唯一动作后经统一
navigation gateway 异步提交，因此导航 FIFO 中不会出现可被取消的先行命令。worker 按
HOME 与 POWER 窗口截止时间的较小值缩短轮询等待，延迟单击不超过 350 ms 加一个轮询
周期。

最近任务是 App Manager 的系统级界面（`app_manager_task_switcher.c`），不属于任何
App 或 Page：它在 LVGL Sys Layer 创建全屏表面，打开时原前台 App 保持运行且不收到
PAUSE/UNMOUNT，触摸由切换器完全接管——全屏 root 保持 CLICKABLE，被覆盖页面收不到
任何触摸。打开经 `app_manager_lifecycle_recent_tasks_call()` 复制 MRU 任务列表（含
当前任务与 `cleanup_pending` 状态）并立即显示。标题、任务行以及列表末尾的 RAM 与
PSRAM 共享同一滚动区域。应用名可换行，默认使用 HEAD，四项及以上改用
BODY 并收紧间距。每行显示 52 px 图标、SMALL 状态文字（“前台运行”、“后台运行”
或“清理待重试”）和独立的 52 px 关闭按钮。当前行使用强调色底衬和描边。应用目录已
注册时，空列表提供“全部应用”入口。

- 点按后台任务经 `RUN` 恢复。普通导航在执行前隐藏切换器，切换失败时重新打开并显示
  “切换失败”。「完成」按钮、当前任务行、空白背景、HOME 和边缘返回都能关闭切换器。
  直接关闭不影响下一次下拉控制中心。
- 拖动超过 10 px 后不再触发点击。任务行向左横滑至少 64 px 显示“松开关闭”，滑回可
  取消。此时松手或点按关闭按钮即提交带有 `keep_switcher_alive` 的 `EXIT`。列表按
  原滚动位置重建，失败时显示“关闭失败”。
- 标题栏显示标题和「完成」按钮，并使用垃圾桶图标。点按垃圾桶后，标题栏显示任务
  数量、「取消」和“确认清除”，有效期为 3 s。点按其他位置取消确认。`CLEAR_ALL`
  在同一条网关命令中
  切换到 Home 并停止符合条件的任务。
  成功时关闭切换器，失败时显示“清除失败”及剩余任务。

切换器初始化时创建隐藏的根对象和两个暂停的定时器。首次打开时构建子控件，关闭时清空任务行。
UI 定时器保存单次操作和稳定的 App ID，等输入分发结束后执行。隐藏或重建列表会取消
未执行的操作。关闭和清除期间，忙碌遮罩拦截后续点击。熄屏时隐藏切换器并释放任务行，
重新打开时从顶部显示。deinit 释放定时器和常驻的 Sys Layer 对象树。

底栏显示内部 RAM 和可用 PSRAM 的已用量、总量及使用条，在列表重建时和可见期间每秒
刷新。使用率达到 85% 时使用条改用警告色。启用 PSRAM 时 `heap_caps_get_total_size()`
重复计算内部 DMA 预留区，因此仅从内部总量扣除该区域。空闲量直接取自
`heap_caps_get_free_size()`。

最近任务数据由 `app_manager_get_recent_tasks()` 提供：按 MRU 顺序返回最多
`APP_MANAGER_MAX_RECENT_TASKS` 个非 pinned、非 hidden 的驻留 App，每项包含静态
descriptor（含 `display_name` 和 `icon_id`）、保留的当前 Page ID、`active` 与
`cleanup_pending` 状态。App 销毁（EXIT、淘汰、回滚清理、deinit）时由生命周期统一
释放实例；图标缺失时切换器使用符号回退。
清理失败的任务保留在列表中并标记 `cleanup_pending`，允许再次重试；处于该状态的
实例从公共拓扑查询（`app_manager_is_page_present` 等）保守隐藏，但保留驻留计数、
保留在 recent-tasks 列表中，下一次导航先重试其清理再继续。

Screen suspend 不播放动画：

```text
关闭导航/系统表面准入并排空已准入命令
禁用触摸，挂起边缘返回
快进当前动画并提交稳定 target
current PAUSE
load neutral
current UNMOUNT，删除 Page Screen
保存运行 App 数快照
记录可见系统表面快照，然后隐藏表面
拒绝新 Screen 访问并等待在途访问
pause LVGL adapter
等待 panel IO / DMA fence
提交硬件 suspend
```

表面快照在硬件 suspend 提交后，或成功的中止恢复 refresh 消费后清除。事务中止时，
下一次成功 refresh 会在无触摸收尾之后按控制中心、任务切换器、充电表面的顺序恢复失败
挂起前可见的表面（充电最后恢复并置顶）；正常唤醒保持这些表面关闭。

Screen resume 同样不播放动画：

```text
硬件 resume_prepare（面板仍隐藏）
resume LVGL adapter
current MOUNT
load current Screen
current RESUME
刷新并等待 fence
恢复 indev、亮度和 resume_commit
```

PAUSING、PAUSED 和动画期间的拓扑查询是保守值。成功进入 PAUSED 后，
`app_manager_get_running_apps()` 和 `app_manager_is_all_closed()` 使用暂停时保存的
running-count 快照；其余 active/present 查询返回 `false` 或 `NULL`。

`app_manager_deinit()` 不能从 UI worker 调用。正常顺序为：

1. app-control 停止生产者、注销输入并取消 standby（`app_manager_control_deinit`）；
2. 边缘返回停止准入；navigation 停止准入、排空命令并快进最后动画；
3. lifecycle 置 CLOSED，等待已准入访问退出；
4. UI worker 依次 deinit 充电表面、控制中心、任务切换器、lifecycle（PAUSE/UNMOUNT/STOP、
   删除 Screen、释放运行节点）、边缘返回对象和 presentation（neutral Screen、屏障、
   completion timer）；
5. 重置 registry，关闭 mailbox 并释放命令池；
6. 暂停并 fence LVGL adapter，释放主题与字体（adapter VFS 仍挂载）；
7. deinit LVGL adapter；
8. 释放资源映射（mmap assets）。

任一步清理失败都保留对应 ready/ownership 状态。一旦 mailbox shutdown call 已开始，
后续 `app_manager_deinit()` 即使 lifecycle 阶段已经 retire，也通过
`mailbox_shutdown_call` 重试；admission 关闭后不再使用普通 `ui_call`。冷启动、Screen
resume 和 deinit 不播放页面动画。

## 11. 显示与 PM 协作

app-control task 串行管理显示和 standby：

```text
ACTIVE -> DIM -> SCREEN_OFF -> STANDBY_PREPARING -> STANDBY
   ^        |          |                 |              |
   +--------+----------+-----------------+--------------+
                    user activity / wake
```

POWER、HOME、touch 和 system wake 通过 generation/pending 状态合并。standby guard 在
系统提交点重新检查本地 epoch、显示规范休眠状态和 wake intent；commit callback 只做
无阻塞原子记录，最终状态仍由 app-control 核对后发布。
显示已休眠时，由物理按键开始的唤醒序列恢复显示，其尾随 `UP/CLICK` 不重放为
导航或关屏操作；下一次在活动显示上开始的独立按键序列恢复正常语义。

亮度寄存器和 LVGL color flush 共用 panel IO。所有正常亮度、临时亮度、DIM 和恢复亮度
都同步派发到 UI worker，不能从 app-control 或启动 task 直接调用 BSP panel 操作。冷启动
的 input/PM admission 在 `app_manager_init()` 后仍保持关闭；`app_manager_startup_commit()`
注册物理输入并从首屏真正可操作的时刻重置 inactivity epoch。
正常亮度、熄屏和待机延迟由 App Manager 自身持久化。DIM 延迟为只读值，
来自 NVS 键 `pm_dim_to`，缺省为 15 s；当前没有公开的 DIM 设置 API。
同步 PM setter 只接受非 UI worker 调用（UI worker 上返回
`ESP_ERR_INVALID_STATE`），设置页通过 `*_async` post 提交并经 getter 观察持久化
结果；恢复出厂在初始化前调用
`app_manager_factory_reset_persisted_state()` 幂等删除这些设置，后续初始化恢复默认值。

显示恢复遵循 `resume_prepare -> adapter resume -> Page MOUNT/RESUME -> refresh/fence ->
resume_commit`。面板显示和物理触摸只在完整恢复帧提交后启用，避免旧帧、触摸穿透和
DMA 未完成。

ESP32-S3 非 TE 显示路径默认使用两块 112 行的 PSRAM 绘制缓冲（共 164,864 B），
448 行的整帧分四次绘制。BSP 请求每次 SPI 传输 5 行（3,680 B），队列深度为 2。
IDF 6.1 将事务上限向上取整到 4,092 B，内部 DMA 中转缓冲同时最多容纳 8,184 B
像素数据，不含分配器开销。S3 不启用 PSRAM 直 DMA，也不依赖周期性 SPI fence。

ESP-Mosaico 使用两块 480 行的 PSRAM 绘制缓冲（共 921,600 B），由 DMA 直接读取。
LVGL 只绘制失效区域，整屏更新也只需提交一次位图。
[BSP 显示端口](../bsp/README_ZH.md)根据面板 TE 信号选择每次提交的时机。
DMA 读取一块缓冲时，LVGL 可在另一块缓冲上绘制。传输完成后适配器才释放已提交的缓冲。

软件绘制支持 `RGB565_SWAPPED` 时，ESP32-S3 和 ESP32-S31 通常按面板字节序绘制。
不透明快照在动画前转换一次字节序，FADE 的目标快照保留原生 RGB565。
S31 默认开启 `CONFIG_APP_MANAGER_LVGL_PPA_ACCEL`，此时 FADE 的两张快照和绘制缓冲
均使用原生 RGB565 进行硬件混合，由适配器将结果转换为面板字节序。
动画完成、提前结束或回退时均恢复面板字节序。P4 和模拟器保留原生 RGB565 绘制缓冲。

`CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS` 用于开发阶段的真机测量。模拟器同步该配置，
基准测试 API 返回 `ESP_ERR_NOT_SUPPORTED`。真机启用后，低优先级 PSRAM 栈
任务周期采样 adapter FPS、DMA/internal heap 和 PSRAM；LVGL display event 同时记录
render、flush、flush-wait，panel 代理记录提交次数、像素、失败和同步调用耗时。
presentation 只在 `lv_anim_get()` 确认真正启动后记录动画边界，并按具体 effect 汇总
active duration、final-flush interval 的 P50/P95/P99/max、33,333 us 达标数以及连续超过
41,667 us 的最大长度。停止诊断时先注销 display event，再确认任务退出并释放 PSRAM 栈，
之后才允许销毁 LVGL adapter。App Manager Kconfig 只保留 diagnostics 和显示静态资源/
功能 gate。

`CONFIG_APP_MANAGER_LIFECYCLE_DEBUG_LOG` 默认关闭。仅在调试生命周期顺序时启用；它统一
输出 `START/MOUNT/RESUME/PAUSE/UNMOUNT/STOP/NEW_INTENT` 的 INFO trace。关闭时编译器会
裁剪事件名表和日志调用，不影响 lifecycle callback、observer 或状态迁移。

`APP_MANAGER_MSG_COUNT` 是生命周期消息数量和数组边界，不是可分发消息。旧名称
`APP_MANAGER_MSG_USER_END` 仅作为源码兼容别名保留，新代码不得使用。

## 12. 应用开发契约

本节描述 `layers/apps` 中内置 App/Page 的现行契约。公共类型和容量以
`app_core/include/app_manager_types.h` 和 `app_core/include/app_manager.h` 为准，应用不
复制容量、队列或版本常量。

### 12.1 Page 模型与定义

内置 Page 按实际资源所有权组合以下模型：

| Page 模型 | 生命周期阶段 | 所有资源 |
| --- | --- | --- |
| 静态 | MOUNT、UNMOUNT | LVGL 对象 |
| 刷新 | MOUNT、RESUME、PAUSE、UNMOUNT | timer、UI subscription |
| 会话 | START 到 STOP | retained state、活动服务会话 |
| Worker | RESUME、PAUSE | 页面 worker、线程安全 snapshot |
| 参数 | START 或 NEWINTENT，以及所需 UI 阶段 | Typed Blob、route data |

Page definition 必须且只能设置 `.ops` 或 `.handler`。类型化 ops 用于普通生命周期阶段；
raw handler 仅保留直接接收 `app_manager_msg_type_t` 和 route `user_data` 的兼容能力，不作为
新应用首选接口。应用只需实现实际需要的 ops，未提供的回调是成功的 no-op。`STOP` 是最终
实例清理边界。

Page state 只保存实例私有状态，其 `memory_size` 不超过
`APP_MANAGER_PAGE_STATE_BYTES`；大 payload 独立分配，不放入 Page state，也不通过跨实例
全局状态保存。immutable Page definition 由所属 App 的静态 route 绑定，同一 definition
可由多个 App 显式引用，但每个实例拥有独立 state 和导航栈。运行时不存在脱离 route 的
裸 Page。

### 12.2 Context 与生命周期所有权

`app_manager_page_context_t` 仅在当前 ops 回调期间有效：

- `state` 指向框架清零的 Page 私有内存，持续到成功 STOP；START 只需设置无效 handle 和
  其他非零初值。
- `route_user_data` 来自 immutable route，其存储覆盖整个固件运行期。
- `screen` 在 MOUNT、RESUME、PAUSE、UNMOUNT 中有效；START、STOP 中为 `NULL`；
  NEWINTENT 仅在实例已挂载时携带 Screen。
- `arguments` 指向当前不可变 Typed Blob，只能在回调期间读取；回调结束后仍需使用的
  payload 由 Page 校验并复制。

阶段顺序、所有权边界和补偿性的 `RESUME -> PAUSE` 见
[Page Lifecycle](#6-页面生命周期)。

ops 的 PAUSE/STOP 直接返回 `esp_err_t`；raw handler 的 PAUSE/STOP 通过
`app_manager_this_page_report_cleanup_error()` 报告第一个释放错误，两种通道不混用。
清理失败时，实例、资源和有效 handle 仍归原 owner，后续生命周期请求可重试。PAUSE 或
STOP 成功后才清空对应 handle。

### 12.3 导航与参数

- 普通 RUN、OPEN_PAGE 和 BACK 由 `app_ui_request_*` 发起。
- 自定义转场、Typed Blob 或 completion 使用 `app_manager_navigate_async()`。
- LVGL event callback 使用异步导航；UI worker 不调用同步
  `app_manager_navigate()`。
- request、ID 和 Typed Blob 在准入时按值复制；completion context 不复制。
- 参数 Page 使用应用私有 type 和 payload，并校验 blob version、type 和精确 size，再以
  `memcpy` 解码。
- 目标 Page 必须存在于目标 App 的静态 route 表。

Weather 的 root、forecast、alerts 和 alert-detail 使用类型化 ops；alert-detail 通过
Typed Blob 接收预警标识并处理 NEWINTENT：已挂载实例立即刷新，后台实例保留复制后的参数
并在 RESUME 时刷新。Weather 同时是订阅 handle、immutable snapshot 和 PAUSE 所有权的
现有参考。主页、应用目录、设置、网络设置、时钟、录音、水平仪和诊断页面均采用同一 typed ops 约定。

### 12.4 并发与资源边界

- UI worker 不执行文件、音频、网络解析或硬件阻塞操作。
- 页面 worker 只通过线程安全 snapshot 或 UI dispatcher 更新 UI，并在 PAUSE 返回前同步
  停止。
- UI subscription 不保证 publisher 已停止；退订失败时保留 handle。
- LVGL 指针只在 mounted 生命周期解引用，动画回调只修改本 Page 的 Screen。
- 应用不创建第二个 LVGL task、tick、Screen manager，也不绕过 App Manager 获取显示
  所有权。

### 12.5 验证边界

App Manager 宿主测试覆盖 registry、lifecycle、ops/raw 互斥、context、参数以及 PAUSE/
STOP 失败重试。应用和跨层宿主测试覆盖真实 Page 的 Screen、object、timer、订阅、worker
和 snapshot 基线。相关命令与 sanitizer 配置见第 14 节。

宿主测试不证明真机显示、触摸、DMA、射频、功耗或性能；这些结果只由对应的上板测试和
资源观测确认。

## 13. 初始化配置

`app_manager_config_t` 中与 0.7.1 导航直接相关的字段：

| 字段 | 含义 |
| --- | --- |
| `resident_policy` | 满容量拒绝或淘汰最旧后台 App |
| `app_forward_transition` | App 前进默认动画 |
| `app_back_transition` | App 返回默认动画 |
| `page_forward_transition` | Page 前进默认动画 |
| `page_back_transition` | Page 返回默认动画 |
| `control_center_ops` | 可选；控制中心服务桥，为 NULL 的回调隐藏其对应的磁贴或行 |
| `power_ops` | 可选，提供关机能力、录音状态、操作请求及进度查询 |
| `key_action_ops` | 可选；可配置按键音量/静音动作的音频回调，缺失回调使对应动作不可选 |
| `standby_supported` | 仅在产品支持 CPU 待机时为 true；false 表示只提供熄屏 |
| `font_sizes` / `font_count` | 非 NULL 时必须为 `APP_THEME_FONT_MAX`（7）项，按角色顺序；`font_count` 同理 |
| `max_resident_apps` | 驻留上限；0 使用 `CONFIG_APP_MANAGER_MAX_RESIDENT_APPS`，更大的值被拒绝 |
| `control_task_priority` | app-control worker 优先级，必须在 `[1, configMAX_PRIORITIES)` |

其余必需字段提供 display/touch、字体和资源盘符，以及 `screen_ops`、`input_ops`。
`standby_ops` 为可选：`standby_supported` 为 true 时必须同时提供 request/cancel
回调；为 false 时所有 standby 回调必须为 NULL，产品只提供熄屏。`screen_ops` 的
suspend/resume_prepare 在 app-control 上执行，set_brightness/set_brightness_temp/
resume_commit 分发到 UI worker。配置结构由初始化路径读取，硬件操作表会复制到内部
owner。边缘返回不增加配置字段；初始化后默认启用，需要运行时关闭时调用公共开关 API。

推荐启动顺序：

```text
BSP / system PM ready
app_manager_init（input/PM admission closed）
register UI dispatcher with event bus
start power service
start connectivity services
navigate START_EXCLUSIVE SETUP（待引导）或 RUN HOME
app_manager_display_commit_initial（show panel, keep indev closed）
app_manager_startup_commit（open touch, key, and PM admission）
```

`main/app_runtime.c` 在首帧提交前初始化连接服务；面板在 display_commit_initial
之前保持关闭，因此连接服务初始化会计入首帧前的隐藏时间。具备无线能力且安装了 Setup
的产品在待引导时独占启动向导。此时主页快捷键、根页返回、任务切换器和控制中心不能跳出或覆盖向导，
子页仍可返回。`FINISH_EXCLUSIVE` 成功时从历史中移除 Setup，切换失败则保留向导。
从设置正常打开向导时不独占。

`app_manager_pm_hold_display(duration_ms)` 推迟自动调暗和熄屏，不改动用户配置的超时时间。
正数表示保亮时长（毫秒），零表示释放保亮，`APP_MANAGER_PM_HOLD_UNTIL_RELEASE` 表示一直保持到
显式传零释放（关机流程也会清除保亮）。前台页面在暂停时传零释放保亮，主动熄屏仍然有效。

## 14. 测试与验证

app-core 宿主套件：

```sh
cmake -S layers/app_manager/app_core/tests/host \
      -B /tmp/mt-app-core -G Ninja
cmake --build /tmp/mt-app-core
ctest --test-dir /tmp/mt-app-core --output-on-failure
```

该套件包括 `mailbox`、`navigation`、`registry`、`nav_model`、`lifecycle`（含
debug-log 变体）、`persistence`、`control`、`adapter`（含高度与 OS 组合变体）和
`display_diagnostics`（含启用/禁用与单任务/无 OS 变体）。其中 navigation/lifecycle 测试覆盖边缘返回的 epoch 准入、条件 BACK、
并发 FIFO 和稳定 back-target；Sys Layer 对象、几何识别及跨层资源清理由下述
cross-layer 套件覆盖。ASan/UBSan 与 TSan 分别使用：

```sh
cmake -S layers/app_manager/app_core/tests/host \
      -B /tmp/mt-app-core-asan -G Ninja \
      -DAPP_MANAGER_SANITIZER=address
cmake --build /tmp/mt-app-core-asan
ctest --test-dir /tmp/mt-app-core-asan --output-on-failure

cmake -S layers/app_manager/app_core/tests/host \
      -B /tmp/mt-app-core-tsan -G Ninja \
      -DAPP_MANAGER_SANITIZER=thread
cmake --build /tmp/mt-app-core-tsan
ctest --test-dir /tmp/mt-app-core-tsan --output-on-failure
```

应用、main 和跨层套件：

```sh
cmake -S layers/apps/tests/host -B /tmp/mt-apps -G Ninja
cmake --build /tmp/mt-apps
ctest --test-dir /tmp/mt-apps --output-on-failure

cmake -S main/tests/host -B /tmp/mt-main -G Ninja
cmake --build /tmp/mt-main
ctest --test-dir /tmp/mt-main --output-on-failure

cmake -S tests/integration -B /tmp/mt-integration -G Ninja
cmake --build /tmp/mt-integration
ctest --test-dir /tmp/mt-integration --output-on-failure
```

对应 sanitizer cache 变量为 `APPS_SANITIZER`、`MAIN_HOST_SANITIZER` 和
`CROSS_LAYER_SANITIZER`，取值同样是 `address` 或 `thread`。跨层 `presentation` 测试
覆盖 14 种效果、快照起始/中间/完成、原生回退、立即完成、触摸屏障和快进；`cross_layer` 覆盖实际应用的
App/Page 前进返回、Screen pause/resume、清理回滚和 Sys Layer 边缘手势。手势断言除
导航结果外，还应检查稳定时一个 Page Screen、普通非 `NONE` 转场的 overlay/Image 在完成后
释放、`PENDING` 期间不创建快照、Page Screen 不随 `PENDING` 改变、Canvas 固定为
`64x144`、indicator Y 锚点固定、左右弧形互为镜像，
以及 indicator、timer、订阅和活动会话在取消或完成后回到基线。A8 buffer 测试还应采样
顶部、四分之一、中部和底部的 depth 与边缘 alpha，验证 Q15 曲线和 1 px 抗锯齿；
368 px 屏宽下检查边缘启动区域为 29 px、提交距离为 55 px，并分别检查左侧 X 为
`-64/-26/0`、右侧 X 为 `368/330/304`（中间值对应 inward=33）；左侧 `x=28` 启动而
`x=29` 不启动，右侧
`x=339` 启动而 `x=338` 不启动，提交边界应覆盖向内位移 `54/55`。同时确认轻微斜滑
能够锁定水平，明显垂直或向外移动被取消，以及箭头在阈值前隐藏、ARMED 后显示、迟滞
回撤后再次隐藏。

控制中心的导航系统命令（`APP_MANAGER_NAV_SYSTEM_CONTROL_CENTER_SHOW`）在 app-core
宿主套件中以 stub 覆盖。Sys Layer 表面与指针读回调下拉路径由跨层套件编译真实模块覆盖，
`sim.control_center` 提供确定性的打开/关闭与可见性查询。

提交前清单以根仓库 `AGENTS.md` 与 `doc/code-style.md` §8.2 为准，本节不另立门禁。
C/C++ 文件按 `doc/code-style.md` 运行 AStyle。显示和生命周期变更仍需上板循环验证：

- App/Page 双向切换至少 100 次，无空白帧和触摸穿透；
- 左右边缘分别执行至少 100 次提交和取消，Home 根页、无目标、休眠和动画抢占均不误导航；
- 拖动时 Sys Layer Canvas 仅从屏幕外水平平移，固定尺寸、轮廓、不透明度和 Y 锚点；
  箭头仅在 ARMED 时可见，Page Screen 在释放提交前保持不动；
- 动画平均帧率不低于 25 FPS；
- Screen、LVGL object、timer、订阅和活动会话无增长；
- 无 panel IO、DMA 或 fence 错误；
- 记录内部 RAM/PSRAM 低水位及 ROM/RAM 增量，新增内部 BSS 不超过 10 KiB；
  手势 A8 buffer 位于 PSRAM，不计入该预算。

## 15. 明确边界

0.7.1 不包含：

- 动态 App、provider 插件 ABI、运行时 Page 挂载、裸 handler 创建或脚本应用；
- Page Screen 实时跟手返回或自定义 ZOOM；边缘拖动只更新 Sys Layer indicator，释放提交后
  才按普通 Page/App 返回动画决定是否创建全分辨率快照；
- 静态 indicator 图片、LVGL Vector 或 ThorVG；弧形只由固定 A8 Canvas 程序化生成；
- popup/overlay manager；系统任务切换器是 App Manager 自有的 Sys Layer 界面，
  不属于业务 overlay 框架，业务 App 不得创建或复用该表面；
- 多个 app-manager 实例；
- 对 ESP-IDF、LVGL 或 `managed_components/` 的本地修改。

## 16. 推荐阅读顺序

1. `app_core/include/app_manager_types.h`
2. `app_core/include/app_manager.h`
3. `app_core/src/app_manager_navigation.c`
4. `app_core/src/app_manager_nav_model.c`
5. `app_core/src/app_manager_lifecycle.c`
6. `app_core/src/app_manager_presentation.c`
7. `app_core/src/app_manager_back_gesture.c`
8. `app_core/src/app_manager_builtin.c`
9. `app_core/src/app_manager_lvgl_adapter.c`
10. `app_core/tests/host/`
11. `tests/integration/test_cross_layer.c`

## 17. License

本模块采用 [MIT License](LICENSE)。
