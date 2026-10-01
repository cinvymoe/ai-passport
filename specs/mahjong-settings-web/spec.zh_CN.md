<p align="right">
  <strong>简体中文</strong> · <a href="spec.md">English</a>
</p>

# mahjong-settings-web(网页配网昵称设置)

## 目的

mahjong-settings-web 能力以手机友好的流程取代设备端昵称编辑:进入 SETTINGS 启动 SoftAP 与 192.168.4.1 的 captive-portal 网页进行昵称配置;离开 SETTINGS 关闭全部无线。

## 需求

### Requirement: R1 进入设置时启动 SoftAP 会话

进入 SETTINGS 页 SHALL 先停止 ESP-NOW 传输层,再启动 WPA2 SoftAP:SSID 为当前设备昵称(默认 `MJ-XXXX`,构造上纯 ASCII),密码为本次设置会话新生成的 10 位随机 ASCII 字母数字字符串。页面 SHALL 渲染 LVGL 二维码(`lv_qrcode`,经 `CONFIG_LV_USE_QRCODE=y` 启用),编码 `WIFI:T:WPA;S:<ssid>;P:<pass>;;` 载荷使手机相机原生入网,并 SHALL 同时显示文本 `192.168.4.1` 作为手动回退。

#### Scenario: 扫码入网

- **WHEN** 用户打开 SETTINGS,手机相机扫描屏上二维码
- **THEN** 手机无需输入密码即加入设备 AP

#### Scenario: 每次会话密码全新

- **WHEN** 两次进入 SETTINGS(中间退出)
- **THEN** 两次会话使用不同的 AP 密码

### Requirement: R2 Captive Portal

SETTINGS 激活期间,captive DNS 服务器 SHALL 对每个 A 查询回答 AP 接口地址(192.168.4.1),DHCP SHALL 通告 captive-portal URI(Option 114),80 端口 HTTP 服务器 SHALL 将平台探测路径(`/generate_204`、`/hotspot-detect.html`、`/connecttest.txt`、`/redirect`)以 302 重定向到 `/`。仅提供 80 端口纯 HTTP;HTTPS 请求 MUST NOT 被重定向。

#### Scenario: 探测路径被重定向

- **WHEN** 手机请求 `http://captive.apple.com/hotspot-detect.html`
- **THEN** 收到 302 到 `http://192.168.4.1/`,配置页加载

### Requirement: R3 网页昵称配置

`GET /` SHALL 返回单一 HTML 页,显示当前昵称与一个输入框。`POST /save` SHALL 接受 `name` 为 ≤15 字节的 UTF-8 字符串,且每个字符或为 `[A-Za-z0-9-]`、或为设备字体 `app_font_cjk_20` 内已有字形的 CJK 字符(GB2312 覆盖,经字体 cmap 判定——权威字符集校验在设备端);成功时 SHALL 把昵称持久化到 NVS、刷新屏上昵称(HOME 与 SETTINGS)并返回成功页;非法输入(超 15 字节、空串、含其他字符)SHALL 返回错误响应且 NVS 保持不变。昵称 MUST NOT 可在设备端编辑。网页 SHALL 以用户语言说明限额(最多 5 个汉字或 8 个字母,混合按 UTF-8 字节计)。

#### Scenario: 大小写混合昵称保存

- **WHEN** 手机提交 `name=Cinvy`
- **THEN** NVS 保存 `Cinvy`,设备屏显示 `Cinvy`,响应确认成功

#### Scenario: 中文昵称保存

- **WHEN** 手机提交 `name=<4字中文昵称>`(UTF-8 12 字节)
- **THEN** NVS 保存该中文昵称,设备屏以 GB2312 字体渲染,响应确认成功

#### Scenario: 超限或不支持字符被拒

- **WHEN** 手机提交 `name=<6字中文昵称>`(6 字=18 字节,超 15 字节上限)或 `name=Hi<emoji>`
- **THEN** 响应指示输入非法,NVS 仍为原昵称

### Requirement: R4 退出时无线拆除

离开 SETTINGS SHALL 停止 HTTP 服务器与 DNS 任务,调用 `esp_wifi_stop()` + `esp_wifi_deinit()`,释放 QR 画布缓冲,并重启 ESP-NOW 传输层,使返回 HOME 后记分传输立即可用。为设置会话启动的所有定时器与任务 MUST 在页面销毁前停止。

#### Scenario: 退出后传输照常

- **WHEN** 用户退出 SETTINGS,两台设备进行近距给分传输
- **THEN** 传输与之前一样完成

### Requirement: R5 保留重置分数

SETTINGS 页 SHALL 保留既有重置分数动作(重置为 30000)及二次确认交互。重置按钮文案 SHALL 足够短以完整渲染进按钮(文案等价于"重置30000",至多 6 个汉字宽字形加数字)。

#### Scenario: 重置文案不溢出

- **WHEN** SETTINGS 页渲染重置按钮
- **THEN** 完整标签在按钮边界内可见,无溢出

#### Scenario: 重置仍可用

- **WHEN** 用户在 SETTINGS 确认重置动作
- **THEN** 分数变为 30000 并持久化
