# Parent Message Server

[简体中文](README.zh_CN.md)

HTTP/WebSocket relay server for the AI Passport phase 2 parent-message link. It listens on port 18080 on `180.76.225.4`, turns parent text messages into speech with the free Microsoft Edge TTS service (edge-tts), relays child voice recordings, and pushes events over WebSocket.

## Layout

- `app.py` - aiohttp application: REST endpoints, WebSocket hub, TTS orchestration.
- `db.py` - SQLite persistence (devices, bind codes, parents, messages).
- `tts.py` - edge-tts wrapper.
- `ws_check.py` - WebSocket smoke checks.
- `smoke_test.sh` - curl-based end-to-end smoke test, including restart persistence.
- `deploy.sh` - syncs this directory to `/opt/parent-message` over SSH and restarts the systemd unit.
- `parent-message.service` - systemd unit.
- `requirements.txt` - Python 3.7 compatible pinned dependencies (aiohttp 3.8.6, edge-tts 7.3.1).

## Deployment

The server runs Debian 10 with Python 3.7.3. Runtime directory is `/opt/parent-message`:

- code: `/opt/parent-message`
- virtualenv: `/opt/parent-message/venv` (aiohttp 3.8.6, edge-tts 7.3.1)
- persistent data: `/opt/parent-message/data` (`parent-message.db`, `audio/<message_id>.bin`, `smoke-artifacts/`)

The venv was created with `python3 -m venv --without-pip` because `ensurepip` is not installed on the host, then pip 24.0 was bootstrapped with `get-pip.py` for Python 3.7 and pinned cp37 wheels were installed. To recreate the venv, install `requirements.txt` with the Python 3.7 transitive pins: aiosignal 1.3.1, async-timeout 4.0.3, asynctest 0.13.0, attrs 24.2.0, certifi 2026.11.20, charset-normalizer 3.5.3, frozenlist 1.3.3, idna 3.10, importlib-metadata 6.7.0, multidict 6.0.5, tabulate 0.9.0, typing-extensions 4.7.1, yarl 1.9.4, zipp 3.15.0.

Deploy from a checkout:

    server/parent-message/deploy.sh

Then verify:

    systemctl is-active parent-message
    systemctl is-enabled parent-message
    ss -tlnp | grep 18080

Configuration environment variables:

- `PARENT_MESSAGE_HOST` (default `0.0.0.0`)
- `PARENT_MESSAGE_PORT` (default `18080`)
- `PARENT_MESSAGE_DATA_DIR` (default `<script dir>/data`)
- `PARENT_MESSAGE_TTS_VOICE` (default `zh-CN-XiaoxiaoNeural`)
- `PARENT_MESSAGE_TTS_PREFIX` (default a short Chinese announcement prefix defined in `tts.py`)
- `PARENT_MESSAGE_TTS_TIMEOUT` (default `60`)
- `PARENT_MESSAGE_LOG_LEVEL` (default `INFO`)

## API summary

See the phase 2 API contract for full request and response shapes. All JSON is UTF-8, timestamps are Unix seconds, and errors return `{"error":"..."}` with HTTP 4xx/5xx. Access logging is disabled and tokens are masked in application logs.

Device (Bearer device token):

- `POST /api/device/register`
- `POST /api/device/bind-code`
- `GET /api/device/bind-status`
- `GET /api/device/messages?unread=1`
- `POST /api/device/messages/<id>/read`
- `POST /api/device/messages` (multipart field `audio`)
- `GET /api/audio/<message_id>` (device or parent token, Bearer or `?token=`)
- `WS /ws/device?token=<device_token>`

Parent (Bearer parent token):

- `POST /api/app/bind`
- `POST /api/app/messages`
- `GET /api/app/messages?after_id=&limit=50`
- `WS /ws/app?token=<parent_token>`

Health check: `GET /health` returns `{"status":"ok","service":"parent-message"}`.

## TTS and persistence

- Parent text is stored first, then synthesized with edge-tts (`zh-CN-XiaoxiaoNeural`) using a short Chinese announcement prefix followed by the original text. Audio is written atomically to `data/audio/<message_id>.bin` with content type `audio/mpeg`.
- If TTS fails, the message stays stored and the endpoint still returns the message id. A background task retries after 5, 15, 30 and 60 seconds; pending messages are retried on startup.
- Child recordings are stored as uploaded bytes with the uploaded Content-Type preserved. A successful upload marks all unread messages for that device as read and pushes the child message to connected parents.
- SQLite runs in WAL mode. Devices, bindings, messages, unread state and audio files survive service restarts.

## Smoke test

Run on the server as root:

    /opt/parent-message/smoke_test.sh

The script uses curl for every endpoint, runs `ws_check.py` for WebSocket pushes, restarts `parent-message` and checks that devices, bindings, history, unread state and audio remain. Tokens are masked in all output. Downloaded sample audio is kept in `/opt/parent-message/data/smoke-artifacts/`. Set `RESTART=0` to skip the restart check.
