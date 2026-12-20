<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# 资源目录（Assets）

本目录集中存放可复用的资源（字库、图片、音乐、电池参数等），按资源类型分子目录管理。每个资源放在其类型对应的子目录，并记录放置路径、命名方式、集成方式与来源/许可。二进制资源（字体、图片、音频）不属于纯 markdown 文档，请勿与文档混放。涉及版权/授权的资源需注明来源与许可。

## 字库（fonts）

可复用的字库文件与生成的字库源码放在 `fonts/`。

- 命名要能反映字族、字重、字级与格式。
- 记录来源、许可、字符范围、转换命令与目标放置路径。
- 添加字库前评估 Flash 与内部 RAM 影响；ESP32-C3 无 PSRAM。
- 不提交许可不允许分发的字库。

### 语音界面中文字库子集

AI 语音界面（`main/voice_ui.c`）使用四款生成的 LVGL 字库：
[`fonts/voice_font_14.c`](fonts/voice_font_14.c)、
[`fonts/voice_font_16.c`](fonts/voice_font_16.c)、
[`fonts/voice_font_20.c`](fonts/voice_font_20.c)、
[`fonts/voice_font_28.c`](fonts/voice_font_28.c)（14/16/20/28 px，4 bpp，未压缩，
无字偶距，LVGL 9 格式）。

- 来源与许可：Noto Sans CJK SC Regular（版本 2.004），从
  `/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc`（子字体索引 2）提取，
  上游为 <https://github.com/googlefonts/noto-cjk>。许可为 SIL Open Font
  License 1.1，完整许可与版权声明见
  [`fonts/LICENSE-NotoSansCJK-OFL-1.1.txt`](fonts/LICENSE-NotoSansCJK-OFL-1.1.txt)。
  不提交源 TTC/OTF。
- 字符范围：共 161 个码点——可打印 ASCII `U+0020..U+007E`，加上
  `main/voice_ui.c` 固定文案块使用的 66 个非 ASCII 字符（中文文案、`，`、`…`）。
  完整清单见 [`fonts/voice_ui_charset.txt`](fonts/voice_ui_charset.txt)。
  `main/voice_ui.c` 会把字库中无字形的动态字符替换为 `?`。
- 转换命令：在仓库根目录运行 `tools/gen_voice_fonts.sh`。脚本使用 `fontTools`
  将 SC 子字体提取到 `/tmp/voice-fonts/`，并调用
  `npx --yes lv_font_conv@1.5.3`，参数为 `--size N --bpp 4 --format lvgl
  --no-compress --no-kerning --lv-font-name voice_font_N --lv-include lvgl.h`；
  同时重写 `fonts/voice_ui_charset.txt`，并调用 `tools/check_voice_glyphs.py`
  验证字形覆盖。
- Flash 占用（ESP32-C3，text 段）：14 px 10,773 B；16 px 13,345 B；20 px
  19,286 B；28 px 35,772 B（合计 79,176 B）。
- 目标路径：`main/CMakeLists.txt`（由集成者维护）需将 `voice_ui.c` 与四个
  `../assets/fonts/voice_font_*.c` 加入 `SRCS`。

### 麻将界面字库

| 文件 | 格式 | 用途与来源 |
| --- | --- | --- |
| [`fonts/app_font_20.c`](fonts/app_font_20.c) | LVGL 9 位图字体源码，20 px，4 bpp，未压缩 | 麻将记分页面文案：可打印 ASCII、`±` 及 [`fonts/mahjong-font-inventory.txt`](fonts/mahjong-font-inventory.txt) 所列 CJK 码点。源字体 Noto Sans CJK SC（SIL Open Font License 1.1），`lv_font_conv` 1.5.3 生成；用 [`fonts/gen-fonts.sh`](fonts/gen-fonts.sh) 复现。编入 `main` 组件。 |
| [`fonts/app_font_40.c`](fonts/app_font_40.c) | LVGL 9 位图字体源码，40 px，4 bpp，未压缩 | 麻将记分大分数显示：数字 `0-9`、`-` 及 亲/子/分。来源与命令同 `app_font_20`。 |
| [`fonts/app_font_cjk_20.c`](fonts/app_font_cjk_20.c) | LVGL 9 位图字体源码，20 px，4 bpp，未压缩 | 麻将记分器昵称界面（HOME、SETTINGS、提醒弹窗对家昵称）以及 webconf 码点谓词的字形权威：可打印 ASCII 加 [`fonts/gb2312.txt`](fonts/gb2312.txt) 的完整 GB2312 字符集。源字体 Noto Sans CJK SC（SIL Open Font License 1.1），`lv_font_conv` 1.5.3 生成；用 [`fonts/gen-fonts.sh`](fonts/gen-fonts.sh) 复现。需要 `CONFIG_LV_FONT_FMT_TXT_LARGE`（字形偏移超出 16 位）。编入 `main` 组件。 |
| [`fonts/gb2312.txt`](fonts/gb2312.txt) | UTF-8 文本列表，每行一个字符 | 完整 GB2312 字符集（6,763 个字符；首字节 B0–F7 × 尾字节 A1–FE），通过 python3 解码双字节范围生成；请勿手工编辑。由 [`fonts/gen-fonts.sh`](fonts/gen-fonts.sh) 作为 `app_font_cjk_20` 字符集使用；一致性契约见 `tests/test_mahjong_fonts.py`。 |

## 图片（images）

可复用的源图与生成的显示资产放在 `images/`。

| 文件 | 尺寸与格式 | 用途与来源 |
| --- | --- | --- |
| [`images/home.jpg`](images/home.jpg) | 3840 × 2160，JPEG | 嵌入中英文项目 README 的产品主图，突出 AI Passport 产品形象与开放、人人可创作的理念。 |
| [`images/readme-hardware-specs.png`](images/readme-hardware-specs.png) | 2172 × 724，PNG RGBA | 保留为可选技术参考图，不再用于首页主视觉。于 2026-09-17 使用内置图像生成工具为本仓库生成；已根据文档中的硬件能力契约核对图中的六项标签与参数。 |
| [`images/logo-wordmark.png`](images/logo-wordmark.png) | 1648 × 336，PNG RGBA | 从仓库原始 `images/logo.png` 中精确裁切并去除背景的黑色字标；用于中英文项目 README 的浅色主题。 |
| [`images/logo-wordmark-dark.png`](images/logo-wordmark-dark.png) | 1648 × 336，PNG RGBA | 提取字标的白色版本；README 使用 `<picture>` 在 GitHub 深色主题下显示。 |

- 使用描述性命名，并记录尺寸、像素格式、转换步骤与目标路径。
- 优先采用适合 240 × 320 RGB565 显示的格式，并纳入 Flash 与内部 RAM 考量。
- 许可允许时保留可编辑源文件，并记录来源与许可。
- 图片中不得包含设备二维码秘密、凭证或个人数据。

## 音乐与音效（music）

可复用的音乐与音效源码放在 `music/`。

- 记录来源、许可、采样率、位深、声道、转换命令与目标路径。
- 与当前 BSP 音频路径匹配时优先采用 16 kHz、16 位单声道 PCM。
- 嵌入音频前评估 Flash 与内部 RAM 成本；长录音应流式或分块。
- 无再分发许可不提交媒体文件。

## 电池参数（battery）

[`battery/wanli-500mah-profile2-xil40x-20261020.txt`](battery/wanli-500mah-profile2-xil40x-20261020.txt)
保存万锂新能源 500 mAh 电芯的 CW2017 参数（profile2、XIL40X、2026-10-20）。
该文件是项目提供的 `喜梨_智能工卡_万锂新能源500mAh_profile2_XIL40X_20261020.txt`
的原样副本，按维护者要求保留用于本次固件更新；原文件没有附带单独的许可说明。

格式为 80 行两位十六进制数字，每行一个字节，按寄存器顺序排列。
BSP 在 `components/bsp/src/bsp_battery.c` 中嵌入这 80 字节，主机检查会验证
源文件及数组内容完全一致。文本文件 SHA-256：
`7ea96eba4634f4495a37c25ffacd54c1deaa0693b162c892d671a2ba68460919`。
解码后 80 字节 SHA-256：
`fa7365671093ef449c5bdcfb4adb279e3d275f888109f50b6b2f21e9b96220d5`。
这是电量计参数，不是充电配置，也不能通用于所有 500 mAh 电芯；详见
[硬件指南](../docs/hardware-design/AI_HARDWARE_DEVELOPMENT_GUIDE.zh_CN.md#9-cw2017-电池计)。
