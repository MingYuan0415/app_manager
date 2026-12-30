[English](README.md) | **简体中文**

# app_theme

`app_theme` 为系统界面、标准共享组件和 LVGL 回退主题提供七档语义字体和暖色深色调色板，AMOLED 与 IPS 产品共享同一组颜色角色。应用页面可自行定义配色、背景和图形。

完整设计见上级 [../README_ZH.md](../README_ZH.md)；本文件只概述本模块自身的公共 API。

## 对外 API

`include/app_theme.h`：

- `app_theme_init()` / `app_theme_deinit()`：复位或释放字体表。
- `app_theme_lvgl_attach()` / `app_theme_lvgl_detach()`：在显示创建完成且字体加载后挂载或释放唯一的项目 LVGL 主题；显示必须存活到 detach，首个显示仍挂载时拒绝第二个显示。
- `app_theme_set_font()` / `app_theme_get_font()`：按 `app_theme_font_id_t` 角色（BODY / SMALL / HEAD / BIGL / HUGE / TITLE / DISPLAY）设置或获取已加载字体。
- `APP_THEME_FONT_SIZES`：默认字号表 `{24, 20, 30, 36, 56, 64, 96}`：BODY 24（行标题、按钮）、SMALL 20（说明、单位）、HEAD 30（卡片数值、面板标题）、BIGL 36（页标题）、HUGE 56（计时/结果数字）、TITLE 64（天气温度、时钟）、DISPLAY 96（主页时钟）。

`include/app_theme_colors.h` 定义纯黑画布 `VOID`、暖灰色表面层级 `PLUME`、`SHEET`、
`PLUME_HI` 和 `TRACK`，以及凹陷区域 `SUNKEN` 和分隔线 `HAIRLINE`。文字使用
`INK`、`INK_SOFT`、`INK_FAINT` 三档。亮色主按钮上的文字和图标使用深色 `ON_ACCENT`。

沿用的宏名 `AZURE` 和 `AZURE_HI` 分别表示杏色主操作及其按下态。`AMBER`、`MINT`、
`CORAL` 分别用于提醒、成功和危险操作。`*_TINT` 是选中项和状态提示的不透明底色。

## 配置与依赖

- `idf_component.yml`：`idf: ">=5.0"`；`lvgl/lvgl` 9.6 由根工程按目标生成的 `dependencies.lock.<target>` 固定，本地主题副本在编译期检查版本。
- CMake：`REQUIRES lvgl__lvgl`。
- `resource_manifest.cmake` 注册 [MicroTech Sans SC](assets/font.mtf) 和充电图标
  （`0x57D0`、`assets/charging.svg`）。图标以设计边长 96 应用 `FIT`，在 S3 上导出为 96 × 96 px，在 P4 上为 83 × 83 px。
- 七档主题字体共用一个 MTF2 字包，源自 Noto Sans SC 2.04 的 400 字重。
  [字符范围](font-ranges.txt) 涵盖 28,123 个 Unicode 码点。
  制包时仅对其中的 27,558 个汉字拟合二次曲线、微调网格坐标，其他字符保留原量化轮廓。
  字包内嵌[版权声明和 OFL 1.1](font-OFL.txt)，来源与修改说明见[第三方声明](THIRD_PARTY_NOTICES.md)。
- `sdkconfig.defaults` 关闭 LVGL 内建主题；`src/app_theme_lvgl.c` 通过仅主题可见的控件掩码编译项目自有的固定版本 `src/lv_theme_default_local.inc` 默认主题副本，控件 Kconfig 保持开启，未使用控件由 `--gc-sections` 回收；本地副本固定为 LVGL 9.6，并在编译期检查版本。
- `src/lv_theme_default_local.inc` 派生自 LVGL 的 MIT 默认主题，上游声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

## 重新生成字包

仅维护字体时需要安装 [MTFont 主机工具](https://github.com/MingYuan0415/mtfont)。
将 `SOURCE` 设为原始可变字体文件路径，`THEME` 设为本组件的绝对路径，
在 MTFont 仓库根目录运行以下命令。

```sh
python -m mtfont build "$SOURCE" --weight 400 --grid 320 \
  --fit-ranges U+3400-U+4DBF,U+4E00-U+9FFF \
  --ranges "$(cat "$THEME/font-ranges.txt")" --notice "$THEME/font-OFL.txt" \
  -o "$THEME/assets/font.mtf"
python -m mtfont verify "$THEME/assets/font.mtf"
```

## 测试边界

- 本组件无 `tests/host`；字体加载与颜色呈现由 App Manager 宿主/跨层测试和上板显示验收覆盖；LVGL 主题 attach/detach 顺序与失败回滚由 App Manager adapter 宿主测试覆盖。
