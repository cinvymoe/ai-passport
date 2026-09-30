<p align="right">
  <strong>简体中文</strong> · <a href="spec.md">English</a>
</p>

# mahjong-score-transfer(麻将记分与近距划转)

## Purpose(目的)

mahjong-score-transfer 能力为用户与维护者记录已发布的行为。

## ADDED Requirements

### Requirement: R1 点数计算

系统 SHALL 依据(番、符、荣和/自摸、对方是否亲家、我方是否亲家)计算发送方应付点数,规则为标准立直点数表:基本点 b = 符 × 2^(番+2),上限 2000;番 ≥ 5 时按固定档位(子荣和总额):5 番 8000、6-7 番 12000、8-9 番 16000、10-11 番 18000、12 番及以上(含役满)32000。荣和总额 = b×4(对方子)或 b×6(对方亲);自摸我方应付 = ceil100(b×2)(对方亲,或我亲对方子)、ceil100(b)(双方皆子)。所有金额 SHALL 向上取整到 100 点。非法组合 SHALL 返回错误而非猜测值。

算分引擎 SHALL 为纯 C11 模块(`main/mahjong_score.{c,h}`),不依赖 ESP-IDF 与 LVGL,并在 `tests/test_mahjong_score.c` 中以宿主测试覆盖。

符选择合法性:20 符仅自摸可选;25 符仅 2-4 番可选;番 ≥ 5 时符不可选。UI SHALL 依 `mj_fu_valid()` 禁用非法项。

#### Scenario: 子家荣和 30 符 4 番

- **WHEN** 输入 番=4、符=30、荣和、对方=子、我方=子
- **THEN** 应付 = 7700(b=1920,×4=7680,ceil100)

#### Scenario: 亲家荣和 30 符 4 番

- **WHEN** 输入 番=4、符=30、荣和、对方=亲、我方=子
- **THEN** 应付 = 11600(b=1920,×6=11520,ceil100)

#### Scenario: 子家自摸我付子份 30 符 3 番

- **WHEN** 输入 番=3、符=30、自摸、对方=子、我方=子
- **THEN** 应付 = 1000(b=960,ceil100)

#### Scenario: 子家自摸我付亲份 30 符 3 番

- **WHEN** 输入 番=3、符=30、自摸、对方=子、我方=亲
- **THEN** 应付 = 2000(b=960,×2=1920,ceil100)

#### Scenario: 亲家自摸 30 符 4 番

- **WHEN** 输入 番=4、符=30、自摸、对方=亲(我方必为子)
- **THEN** 应付 = 3900(b=1920,×2=3840,ceil100)

#### Scenario: 满贯封顶 40 符 4 番与 70 符 3 番

- **WHEN** 分别输入 (番=4,符=40,荣和,对方=子) 与 (番=3,符=70,荣和,对方=子)
- **THEN** 两者应付均为 8000(b ≥ 2000 触发满贯)

#### Scenario: 档位表

- **WHEN** 输入 荣和、对方=子、番依次为 5/6/8/10/13
- **THEN** 应付依次为 8000/12000/16000/18000/32000;对方=亲时依次为 12000/18000/24000/27000/48000;自摸按档位折算(如 5 番对方亲、我子 → 4000)

#### Scenario: 七对子 25 符 2 番

- **WHEN** 输入 番=2、符=25、荣和、对方=子
- **THEN** 应付 = 1600(b=400,×4)

#### Scenario: 非法组合

- **WHEN** 输入 符=20、荣和
- **THEN** 计算返回错误(-1),UI 中该项不可选

#### Scenario: 番≥5 时符整体不可选但计算按档位

- **WHEN** 程序化输入 番=5、符=25(七对子+宝牌可达)
- **THEN** 符选择器不可选(`mj_fu_valid` 为 false),`mj_payment` 按满贯档位返回 8000,不返回错误

### Requirement: R2 ESP-NOW 近距传输

两台设备均在记分页面时,系统 SHALL 通过 ESP-NOW(默认信道 1)互传协议帧,不依赖任何 Wi-Fi 关联或配对。发送方在"发送屏"期间 SHALL 以约 5 Hz 周期广播 OFFER 帧(含 tid、金额、昵称)。接收端 SHALL 仅受理 RSSI ≥ `MJ_RSSI_THRESHOLD_DBM`(默认 -45 dBm,编译期常量)的 OFFER;低于阈值的帧 SHALL 被静默忽略,发送方 UI 显示"请靠近"提示。

ESP-NOW/Wi-Fi 初始化 SHALL 复用 `demo_radio_nvs_prepare()` 与 `demo_radio_network_prepare()`,遵循 `demo_wifi.c` 的启停与资源释放模式;页面退出时 SHALL 完整反初始化(esp_now_deinit、wifi_stop/deinit),重复进出页面无泄漏。

#### Scenario: 靠近给分

- **WHEN** 两台设备相距数厘米且均在页面内,发送方进入发送屏
- **THEN** 接收方在 1 秒内弹出确认弹窗(显示对方昵称+金额),发送方停止广播并显示成功,双方分数变更一致

#### Scenario: 距离过远

- **WHEN** 两台设备相距超过约 1 米
- **THEN** 接收方不弹窗;发送方持续显示"请靠近",双方分数不变

#### Scenario: 页面退出清理

- **WHEN** 用户在发送/接收过程中退出页面后再次进入
- **THEN** 传输栈可重复启停,无端口/任务泄漏,页面功能正常

### Requirement: R3 接收确认入账

接收端收到有效 OFFER(RSSI 达标、CRC 通过、tid 未见)SHALL 弹窗显示发送方昵称与金额;按 OK SHALL 立即加分并回发 COMMITTED(tid)帧三次;按 UP SHALL 忽略本次(不回帧,UI 回主屏)。弹窗期间 SHALL 暂停受理新的 OFFER。

#### Scenario: 确认入账

- **WHEN** 接收方对 OFFER 按 OK
- **THEN** 接收方分数 +金额,COMMITTED 帧发出,发送方收到后 -金额 并显示成功

#### Scenario: 拒绝

- **WHEN** 接收方对 OFFER 按 UP(忽略)
- **THEN** 双方分数不变,发送方超时后提示未确认

### Requirement: R4 传输幂等与一致性

同一 tid 在任一端 SHALL 至多生效一次:接收端记录近期 tid,重复 OFFER(同 tid)不重复弹窗、不重复加分;发送端对重复 COMMITTED(同 tid)只扣分一次。帧编解码 SHALL 含 CRC16-CCITT 校验,校验失败或版本不匹配的帧 SHALL 被丢弃。协议常量与编解码、tid 去重、RSSI 判定 SHALL 位于纯模块 `main/mahjong_proto.{c,h}` 并有宿主测试 `tests/test_mahjong_proto.c`。

#### Scenario: 重复 COMMITTED

- **WHEN** 发送端对同一 tid 收到 3 个 COMMITTED 帧
- **THEN** 只扣分一次

#### Scenario: 重复 OFFER

- **WHEN** 接收端在入账后再次收到同 tid OFFER
- **THEN** 不弹窗、不加分

#### Scenario: 坏帧

- **WHEN** 收到 CRC 错误或版本不符的帧
- **THEN** 帧被丢弃,无任何状态变化

### Requirement: R5 分数持久化

当前分数与设备昵称 SHALL 持久化于 NVS(命名空间 `mahjong`,键 `score`/`name`);首次启动 SHALL 初始化为 30000 分与 `MJ-XXXX`(XXXX 为 MAC 末 2 字节十六进制)。昵称可编辑(A-Z、0-9,长度 1-8)。设置屏 SHALL 提供"重置为 30000"入口。持久化 SHALL 通过 `main/mahjong_store.{c,h}` 实现并有 `tests/test_mahjong_store.c`(NVS 桩)覆盖。

#### Scenario: 重启保留

- **WHEN** 分数变更后重启设备并进入页面
- **THEN** 显示变更后的分数与昵称

#### Scenario: 重置

- **WHEN** 在设置屏执行重置
- **THEN** 分数回到 30000 并持久化

### Requirement: R6 手动调整

主屏 SHALL 提供 ±100/±1000 手动调整;分数允许为负(无 0 下限),调整与划转一致地持久化。

#### Scenario: 手动减分

- **WHEN** 依次执行 -1000、-100
- **THEN** 分数减少 1100,可为负,重启保留

### Requirement: R7 页面生命周期契约

页面 SHALL 按 `main/demo.h` 的 `demo_entry_t` 契约实现并注册为 `DEMOS[]` 条目(名称 "Mahjong"):enter/exit 持 LVGL 锁,start/stop 不持锁启动/停止 ESP-NOW 与 Wi-Fi,key 回调非阻塞(仅入队/置事件);删屏前 SHALL 停止所有可访问 UI 的任务、定时器与回调。运行时行为 SHALL 由 `tests/test_demo_mahjong_runtime.c`(demo_stubs 模式)覆盖。

#### Scenario: 注册与进出

- **WHEN** 构建固件并在菜单选择 Mahjong
- **THEN** 页面进入可用,退出后菜单正常,再进无异常

### Requirement: R8 中文界面与字形覆盖

页面 UI SHALL 使用中文文案,全部文案 SHALL 由 `assets/fonts/` 下按需字符集字体(`app_font_20`、`app_font_40`)渲染;字符清单 `mahjong-font-inventory.txt` 与 lv_font_conv 转换命令(含版本)SHALL 入库;交付前 SHALL 用字形探测(非 placeholder)验证每个用到的码点。菜单入口名 SHALL 为 ASCII("Mahjong"),不改动现有菜单字体。

#### Scenario: 无缺字

- **WHEN** 页面渲染主屏/算分/发送/接收/调整/设置全部文案
- **THEN** 每个 CJK 码点在所选字体中存在且非 placeholder 渲染
