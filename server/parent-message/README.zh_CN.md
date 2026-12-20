# 家长留言服务器

[English](README.md)

AI Passport 二期家长留言链路的 HTTP/WebSocket 中继服务器。服务监听 `180.76.225.4:18080`，使用免费的微软 Edge TTS（edge-tts）把家长文字留言合成为语音，转发孩子语音录音，并通过 WebSocket 推送事件。

## 目录结构

- `app.py` - aiohttp 应用：REST 接口、WebSocket 推送中心、TTS 调度。
- `db.py` - SQLite 持久化（设备、绑定码、家长、消息）。
- `tts.py` - edge-tts 封装。
- `ws_check.py` - WebSocket 冒烟检查。
- `smoke_test.sh` - 基于 curl 的端到端冒烟测试，包含重启持久化检查。
- `deploy.sh` - 通过 SSH 把本目录同步到 `/opt/parent-message` 并重启 systemd 服务。
- `parent-message.service` - systemd 单元文件。
- `requirements.txt` - 兼容 Python 3.7 的固定依赖（aiohttp 3.8.6、edge-tts 7.3.1）。

## 部署

服务器为 Debian 10 + Python 3.7.3。运行目录为 `/opt/parent-message`：

- 代码：`/opt/parent-message`
- 虚拟环境：`/opt/parent-message/venv`（aiohttp 3.8.6、edge-tts 7.3.1）
- 持久化数据：`/opt/parent-message/data`（`parent-message.db`、`audio/<message_id>.bin`、`smoke-artifacts/`）

由于服务器缺少 `ensurepip`，虚拟环境用 `python3 -m venv --without-pip` 创建，再用 Python 3.7 的 `get-pip.py` 引导出 pip 24.0，然后安装固定的 cp37 wheel。重建虚拟环境时请安装 `requirements.txt` 以及 Python 3.7 的传递依赖版本：aiosignal 1.3.1、async-timeout 4.0.3、asynctest 0.13.0、attrs 24.2.0、certifi 2026.11.20、charset-normalizer 3.5.3、frozenlist 1.3.3、idna 3.10、importlib-metadata 6.7.0、multidict 6.0.5、tabulate 0.9.0、typing-extensions 4.7.1、yarl 1.9.4、zipp 3.15.0。

在仓库检出目录执行部署：

    server/parent-message/deploy.sh

部署后核对：

    systemctl is-active parent-message
    systemctl is-enabled parent-message
    ss -tlnp | grep 18080

配置环境变量：

- `PARENT_MESSAGE_HOST`（默认 `0.0.0.0`）
- `PARENT_MESSAGE_PORT`（默认 `18080`）
- `PARENT_MESSAGE_DATA_DIR`（默认 `<脚本目录>/data`）
- `PARENT_MESSAGE_TTS_VOICE`（默认 `zh-CN-XiaoxiaoNeural`）
- `PARENT_MESSAGE_TTS_PREFIX`（默认见 `tts.py`，为「你有新留言：」）
- `PARENT_MESSAGE_TTS_TIMEOUT`（默认 `60`）
- `PARENT_MESSAGE_LOG_LEVEL`（默认 `INFO`）

## 接口概览

完整请求与响应结构见二期接口约定文档。所有 JSON 均为 UTF-8，时间为 Unix 秒，错误返回 HTTP 4xx/5xx 和 `{"error":"..."}`。服务关闭了访问日志，应用日志中的 token 均做打码处理。

设备（Bearer device_token）：

- `POST /api/device/register`
- `POST /api/device/bind-code`
- `GET /api/device/bind-status`
- `GET /api/device/messages?unread=1`
- `POST /api/device/messages/<id>/read`
- `POST /api/device/messages`（multipart 字段 `audio`）
- `GET /api/audio/<message_id>`（device_token 或 parent_token，支持 Bearer 或 `?token=`）
- `WS /ws/device?token=<device_token>`

家长（Bearer parent_token）：

- `POST /api/app/bind`
- `POST /api/app/messages`
- `GET /api/app/messages?after_id=&limit=50`
- `WS /ws/app?token=<parent_token>`

健康检查：`GET /health` 返回 `{"status":"ok","service":"parent-message"}`。

## TTS 与持久化

- 家长文字先落库，再用 edge-tts（`zh-CN-XiaoxiaoNeural`）合成，语音内容为「你有新留言：」加家长原文。音频原子写入 `data/audio/<message_id>.bin`，Content-Type 为 `audio/mpeg`。
- TTS 失败时留言仍保留，接口仍返回消息 id；后台任务按 5、15、30、60 秒重试，服务启动时会恢复重试 `pending` 状态的消息。
- 孩子语音按上传字节原样保存，并保留上传的 Content-Type。上传成功会清除该设备所有未读，并把孩子消息推送给在线家长。
- SQLite 使用 WAL 模式。设备、绑定关系、消息、未读状态和音频文件在服务重启后保留。

## 冒烟测试

在服务器上以 root 执行：

    /opt/parent-message/smoke_test.sh

脚本用 curl 覆盖全部接口，调用 `ws_check.py` 验证 WebSocket 推送，重启 `parent-message` 后检查设备、绑定、历史、未读和音频是否保留。所有输出中的 token 都会打码。下载的示例音频保留在 `/opt/parent-message/data/smoke-artifacts/`。设置 `RESTART=0` 可跳过重启检查。
