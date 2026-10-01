<p align="right">
  <strong>简体中文</strong> · <a href="spec.md">English</a>
</p>

# mahjong-app-shell(麻将应用外壳)

## 目的

mahjong-app-shell 能力定义产品成为专用麻将记分器后的设备外壳行为:开机直达记分器、电量可见性、主页信息层级与焦点反馈。

## 需求

### Requirement: R1 开机直达记分器

系统 SHALL 在 `app_main` 完成 BSP/LVGL 初始化后直接进入麻将记分页(`demo_mahjong_enter` + `demo_mahjong_start`),不渲染任何演示菜单、不需要按键。演示菜单、`DEMOS[]` 表中 Mahjong 之外的表项、以及 OK 长按返回菜单的钩子 SHALL 被移除。

#### Scenario: 上电落在记分主页

- **WHEN** 设备上电且初始化成功
- **THEN** 麻将 HOME 界面(标题、昵称、分数、菜单项 给分/调整/设置)无需任何按键即可见

#### Scenario: OK 长按不离开应用

- **WHEN** 用户在任意记分页长按 OK 超过长按阈值
- **THEN** 不出现演示菜单,记分应用保持活跃

### Requirement: R2 电量指示

HOME 页 SHALL 在右上角显示电量荷电状态百分比字符串,取自 `bsp_battery_soc()`(`components/bsp/include/bsp_battery.h:16`)。数值 SHALL 通过 `lv_timer` 至少每 5 秒刷新,低于 20% 时 SHALL 以红色渲染,`bsp_battery_soc()` 返回 -1 时 SHALL 渲染为 `--`。该定时器 MUST 在页面销毁前删除。

#### Scenario: 正常电量

- **WHEN** HOME 可见时 `bsp_battery_soc()` 返回 73
- **THEN** 右上角以默认文字色显示 `73%`

#### Scenario: 低电量

- **WHEN** `bsp_battery_soc()` 返回 15
- **THEN** 指示以红色显示 `15%`

#### Scenario: 读取失败

- **WHEN** `bsp_battery_soc()` 返回 -1
- **THEN** 指示显示 `--`

### Requirement: R3 主页焦点指示随导航

HOME 页的金色焦点高亮 SHALL 恰好落在当前聚焦的菜单项(给分、调整、设置)上。按 UP 或 DOWN SHALL 同帧把高亮移到新聚焦项,使用既有 `st_card_focus` 聚焦态样式(`main/demo_mahjong.c:273`),并 SHALL 对旧、新两个聚焦对象都调用 `lv_obj_invalidate`。

#### Scenario: 从给分移到调整

- **WHEN** 焦点在给分上,用户按 DOWN
- **THEN** 金色高亮出现在调整上,并从给分移除

### Requirement: R4 主页信息层级

HOME 页 SHALL 一屏无滚动即可见:设备昵称、带"分"单位的当前分数、三个菜单项。昵称 SHALL 以不小于 `app_font_20` 的字号渲染,且 SHALL 在网页配置页修改昵称后立即更新。

#### Scenario: 昵称可见

- **WHEN** 存储昵称为 `MJ-1A2B` 且 HOME 渲染
- **THEN** 屏上与分数一起可见 `MJ-1A2B`

### Requirement: R5 计分表保持在视口内

给分(compute)页 SHALL 在所有选择状态下把每一选择行、付米条与发送按钮完整保持在 240×320 视口内,包括番数 ≥5 隐藏副行时。行高 SHALL 不小于 40 px,选择值 SHALL 使用 `app_font_20` 或更大字号。

#### Scenario: 五行布局

- **WHEN** 番 < 5,五行选择行全部可见
- **THEN** 发送按钮底边 ≤ 320 且行间无重叠

#### Scenario: 四行布局

- **WHEN** 番 ≥ 5 隐藏副行
- **THEN** 剩余四行、付米条与发送按钮保持完整可见

### Requirement: R6 计分页文本完整

给分(compute)页 SHALL 完整渲染每行标题与取值——无裁切或截断字形——覆盖所有选择状态,包括最长标题(对方/我方行)。行布局 SHALL 为 `app_font_20` 渲染文本预留足够宽度;页面 SHALL 在左上角提供返回 HOME 的按钮。

#### Scenario: 长标题完整可见

- **WHEN** 计分页渲染 对方 与 我方 选择行
- **THEN** 每个标题字形完整落在其行卡内,无裁切

#### Scenario: 返回 HOME

- **WHEN** 用户点击计分页左上角返回按钮
- **THEN** 显示 HOME 页

### Requirement: R7 发送态手动取消

发送页(SENDING)激活时,按 UP/DOWN/OK 任一键 SHALL 取消在途传输尝试并返回计分页,使用与既有超时取消相同的拆除路径。手动取消后,该次尝试 SHALL 不应用 COMMITTED 接受,本地分数 SHALL 不变。

#### Scenario: 发送中手动取消

- **WHEN** 发送页正在等待对端确认,用户按 OK
- **THEN** 尝试被取消,显示计分页,本地分数等于发送前数值

#### Scenario: 超时路径不变

- **WHEN** 无按键且确认窗口超时
- **THEN** 既有超时取消照常执行

### Requirement: R8 一致的返回导航

从 HOME 进入的每个子页(给分、调整、设置)SHALL 在左上角呈现视觉一致、标注"返回"的按钮。"忽略"(MJT_IGNORE)标签 SHALL 从所有导航角色中移除。

#### Scenario: 统一返回入口

- **WHEN** 用户依次打开 给分、调整、设置
- **THEN** 每页显示同样式的左上角"返回"按钮,点击后回到 HOME

### Requirement: R9 CJK 昵称渲染

显示昵称的每一处——HOME 昵称标签、SETTINGS 页昵称、调整提醒弹窗内的对端昵称——SHALL 使用全 GB2312 点阵字体 `app_font_cjk_20` 正确渲染 GB2312 中文昵称(如 东风一号),并 SHALL 在同一标签内渲染 ASCII+CJK 混合昵称。昵称字节长度以 UTF-8 15 字节为上限(协议 name 字段 16 字节)。

#### Scenario: 中文昵称上 HOME

- **WHEN** 存储昵称为 4 字中文昵称(如 `东风一号`)且 HOME 渲染
- **THEN** 四字全部可见,不被 `0` 或空白字形替代

#### Scenario: 提醒弹窗内的对端中文昵称

- **WHEN** ADJUST 帧来自昵称为 4 字中文(如 `东风一号`)的对端
- **THEN** 提醒弹窗正确显示该中文昵称

#### Scenario: 既有 ASCII 昵称不受影响

- **WHEN** 存储昵称为 `MJ-1A2B` 或 `Cinvy`
- **THEN** 按存储原样渲染(大小写与连字符保留)
