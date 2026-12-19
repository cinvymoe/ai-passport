<p align="right">
  <strong>简体中文</strong> · <a href="spec.md">English</a>
</p>

# mahjong-auto-sleep

## 目的

mahjong-auto-sleep 能力增量:麻将应用 30 秒无操作自动熄屏并进入 ESP32-C3 深度休眠以节约电量,任一实体按键唤醒;配网期间豁免,按键按住时拒绝睡眠。

## ADDED Requirements

### Requirement: R1 空闲自动深度休眠

麻将应用 SHALL 在最后一次按键事件后空闲满 30 000 ms(含)时自动熄屏并进入深度休眠:背光熄灭与面板 Sleep In 由 `bsp_display_prepare_deep_sleep()` 完成,随后 `esp_deep_sleep_start()` 进入深睡。空闲时长 SHALL 以按键事件时间戳计算(所有按键事件均经 `on_key` 上报),巡检粒度 SHALL 不大于 1 s。

#### Scenario: 无操作 30 秒后入睡

- **WHEN** 设备停留在麻将 HOME 且 30 000 ms 内无任何按键事件
- **THEN** 背光熄灭、面板进入 Sleep In,芯片进入深度休眠(电流降至深睡水平)

#### Scenario: 持续操作不入睡

- **WHEN** 用户连续按键,任意两次按键间隔均小于 30 000 ms
- **THEN** 设备持续保持亮屏运行,不进入休眠

### Requirement: R2 任一按键唤醒并直达麻将 HOME

深度休眠期间,任一实体按键(UP/DOWN/OK,电气上共同拉低 GPIO0)SHALL 唤醒设备;唤醒 SHALL 等价于一次正常重启,经既有启动路径进入麻将 HOME,并以既有日志记录唤醒原因。唤醒后 SHALL 无需人工导航即处于可操作状态。

#### Scenario: 深睡中按键唤醒

- **WHEN** 设备处于深睡,用户短按任一按键
- **THEN** 设备重启并显示麻将 HOME,日志打印 GPIO 唤醒原因

#### Scenario: 唤醒即到应用

- **WHEN** 唤醒重启完成
- **THEN** 当前页面为麻将 HOME,无菜单中转,上一局记分状态不复原(深睡固有代价)

### Requirement: R3 配网期间豁免自动休眠

网页配网流程激活期间(`demo_mahjong_busy()` 为真,即 `s_webconf_active`)SHALL 不触发自动休眠;豁免 SHALL 仅在配网流程存活期间生效,配网结束后空闲判定恢复(按最近一次按键事件计时)。

#### Scenario: 手机配网中不睡眠

- **WHEN** 用户在手机上操作配网页面超过 30 秒且设备端无按键
- **THEN** 设备保持亮屏运行,配网 httpd/DNS 服务不中断

#### Scenario: 配网结束后恢复计时

- **WHEN** 配网流程结束且距最后一次按键事件已超过 30 000 ms
- **THEN** 设备在下一个巡检周期进入深度休眠

### Requirement: R4 按键按住时拒绝睡眠

空闲满 30 000 ms 且巡检时刻有按键处于按住状态(ADC 分压读数低于释放阈值)SHALL 不进入休眠,并 SHALL 在后续巡检中重新判定;按键释放且空闲条件仍满足后才 SHALL 入睡。释放共享 ADC 单元完成 pad 交接 SHALL 在判定按住为否之后进行,pad 交接后的 GPIO0 电平 SHALL 被记录。

#### Scenario: 按住按键不入睡

- **WHEN** 空闲满 30 000 ms 时用户正按住 OK 键
- **THEN** 本次巡检不入睡;用户松开后,若仍无操作,设备进入深度休眠

#### Scenario: pad 交接电平记录

- **WHEN** 深睡前完成 ADC 释放与 GPIO0 数字输入上拉交接
- **THEN** 日志记录交接后的 GPIO0 电平(无按键时为 1)

### Requirement: R5 关机顺序符合既有深睡契约

自动深睡 SHALL 按以下顺序执行,且不得早于页面停止:停止麻将页任务/定时器/电台(`demo_mahjong_stop`)→ `bsp_battery_sleep` → `bsp_audio_sleep` → `bsp_audio_prepare_deep_sleep` → `bsp_i2c_prepare_deep_sleep` → 持 `bsp_lvgl_lock` 后 `bsp_display_prepare_deep_sleep` → `bsp_button_prepare_deep_sleep`(释放 ADC、交还 GPIO0 数字输入上拉)→ `esp_deep_sleep_enable_gpio_wakeup(1ULL<<0, ESP_GPIO_WAKEUP_GPIO_LOW)` → `esp_deep_sleep_start`;深睡意外返回 SHALL 调用 `esp_restart()`。该顺序 SHALL 由静态契约测试(tests/test_deep_sleep_contract.py)对 app_power.c 与 bsp_button.c 源码强制。

#### Scenario: 静态契约校验通过

- **WHEN** 运行 `./tools/validate.sh --static`
- **THEN** 深睡关机顺序契约测试对新增 app_power.c 与 bsp_button.c 的调用顺序校验通过

#### Scenario: 页面先于外设停止

- **WHEN** 自动深睡流程启动
- **THEN** 麻将页任务与 ESP-NOW 电台先于任何外设深睡准备完成停止,无任务在 LVGL 锁外继续访问 UI

### Requirement: R6 触发条件不区分对战链路状态

自动休眠判定 SHALL 仅由空闲时长、配网豁免与按键按住三项构成;SHALL NOT 因 ESP-NOW 对战链接、发送等待等状态豁免或延迟自动休眠。深睡期间对端发分不可达 SHALL 为已接受后果,不构成实现行为约束。

#### Scenario: 链接中无操作仍入睡

- **WHEN** 双机对战链接保持且设备 30 000 ms 无按键事件
- **THEN** 设备照常熄屏并进入深度休眠(对端后续发分丢失)
