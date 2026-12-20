#!/usr/bin/env python3
"""AI Passport parent-message server: HTTP/WebSocket relay + edge-tts (Python 3.7)."""

import asyncio
import json
import logging
import os
import re
import secrets
import time

import aiohttp
from aiohttp import web

from db import Database, message_to_dict
from tts import DEFAULT_PREFIX, DEFAULT_VOICE, synthesize_mp3

LOG = logging.getLogger("parent-message")

BIND_CODE_TTL = 600
BIND_CODE_RE = re.compile(r"^\d{6}$")
MAX_TEXT_LENGTH = 500
MAX_AUDIO_BYTES = 10 * 1024 * 1024
CLIENT_MAX_SIZE = MAX_AUDIO_BYTES + 2 * 1024 * 1024
DEFAULT_LIMIT = 50
MAX_LIMIT = 500
TTS_RETRY_DELAYS = (5, 15, 30, 60)
DEFAULT_HOST = "0.0.0.0"
DEFAULT_PORT = 18080


def json_dumps(obj):
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def json_response(data, status=200):
    return web.json_response(data, status=status, dumps=json_dumps)


def mask_id(value):
    if not value:
        return "?"
    text = str(value)
    if len(text) <= 6:
        return text[:2] + "…"
    return text[:4] + "…" + text[-2:]


class ApiError(Exception):
    def __init__(self, status, message):
        super().__init__(message)
        self.status = status
        self.message = message


class Connection:
    """A single WebSocket connection with serialized writes."""

    def __init__(self, ws):
        self.ws = ws
        self.lock = asyncio.Lock()

    async def send_text(self, text):
        if self.ws.closed:
            return
        async with self.lock:
            if not self.ws.closed:
                try:
                    await self.ws.send_str(text)
                except Exception:
                    pass

    async def send_json(self, payload):
        await self.send_text(json_dumps(payload))


class Hub:
    """Tracks WebSocket connections per device for devices and parents."""

    def __init__(self):
        self.devices = {}
        self.parents = {}

    def add_device(self, device_id, conn):
        self.devices.setdefault(device_id, set()).add(conn)

    def remove_device(self, device_id, conn):
        bucket = self.devices.get(device_id)
        if bucket is not None:
            bucket.discard(conn)
            if not bucket:
                self.devices.pop(device_id, None)

    def add_parent(self, device_id, conn):
        self.parents.setdefault(device_id, set()).add(conn)

    def remove_parent(self, device_id, conn):
        bucket = self.parents.get(device_id)
        if bucket is not None:
            bucket.discard(conn)
            if not bucket:
                self.parents.pop(device_id, None)

    async def broadcast(self, table, device_id, payload):
        conns = list(table.get(device_id, ()))
        if not conns:
            return
        text = json_dumps(payload)
        await asyncio.gather(*(conn.send_text(text) for conn in conns), return_exceptions=True)


class ParentMessageApp:
    def __init__(
        self,
        data_dir,
        voice=DEFAULT_VOICE,
        prefix=DEFAULT_PREFIX,
        tts_timeout=60.0,
        retry_delays=TTS_RETRY_DELAYS,
    ):
        self.db = Database(data_dir)
        self.hub = Hub()
        self.voice = voice
        self.prefix = prefix
        self.tts_timeout = tts_timeout
        self.retry_delays = tuple(retry_delays)
        self.tasks = set()
        self._cleanup_temp_files()

    def _cleanup_temp_files(self):
        try:
            names = os.listdir(self.db.audio_dir)
        except OSError:
            return
        for name in names:
            if name.startswith(".upload-") or name.endswith(".tmp"):
                path = os.path.join(self.db.audio_dir, name)
                try:
                    if os.path.isfile(path):
                        os.remove(path)
                except OSError:
                    pass

    # Middleware and request helpers

    @web.middleware
    async def error_middleware(self, request, handler):
        try:
            return await handler(request)
        except ApiError as exc:
            return json_response({"error": exc.message}, status=exc.status)
        except web.HTTPException as exc:
            if exc.status == 404:
                message = "接口不存在"
            elif exc.status == 405:
                message = "请求方法不允许"
            elif exc.status == 413:
                message = "请求体过大"
            else:
                message = exc.reason or "请求错误"
            return json_response({"error": message}, status=exc.status)
        except asyncio.CancelledError:
            raise
        except Exception:
            LOG.exception("unhandled error on %s %s", request.method, request.path)
            return json_response({"error": "服务器内部错误"}, status=500)

    @staticmethod
    def _request_token(request, allow_query=False):
        header = request.headers.get("Authorization", "")
        if header[:7].lower() == "bearer ":
            token = header[7:].strip()
            if token:
                return token
        if allow_query:
            token = (request.query.get("token") or "").strip()
            if token:
                return token
        return None

    def auth_device(self, request, allow_query=False):
        token = self._request_token(request, allow_query)
        if not token:
            raise ApiError(401, "缺少认证 token")
        row = self.db.get_device_by_token(token)
        if row is None:
            raise ApiError(401, "无效的设备 token")
        return row

    def auth_parent(self, request, allow_query=False):
        token = self._request_token(request, allow_query)
        if not token:
            raise ApiError(401, "缺少认证 token")
        row = self.db.get_parent_by_token(token)
        if row is None:
            raise ApiError(401, "无效的家长 token")
        return row

    @staticmethod
    async def read_json(request):
        try:
            data = await request.json()
        except Exception:
            raise ApiError(400, "请求体必须是合法 JSON")
        if not isinstance(data, dict):
            raise ApiError(400, "请求体必须是 JSON 对象")
        return data

    @staticmethod
    def parse_message_id(raw):
        try:
            value = int(raw)
        except (TypeError, ValueError):
            raise ApiError(400, "消息 id 无效")
        if value <= 0:
            raise ApiError(400, "消息 id 无效")
        return value

    # Device endpoints

    async def health(self, request):
        return json_response({"status": "ok", "service": "parent-message"})

    async def register_device(self, request):
        data = await self.read_json(request)
        device_id = data.get("device_id")
        if not isinstance(device_id, str):
            raise ApiError(400, "device_id 必须是非空字符串")
        device_id = device_id.strip()
        if (
            not device_id
            or len(device_id) > 128
            or any(ch.isspace() or ord(ch) < 32 or ord(ch) == 127 for ch in device_id)
        ):
            raise ApiError(400, "device_id 格式无效")
        name = None
        if "name" in data and data.get("name") is not None:
            raw_name = data.get("name")
            if not isinstance(raw_name, str):
                raise ApiError(400, "name 必须是字符串")
            raw_name = raw_name.strip()
            if not raw_name or len(raw_name) > 100:
                raise ApiError(400, "name 格式无效")
            name = raw_name
        device, created = self.db.register_device(device_id, name)
        LOG.info("device registered (%s, new=%s)", mask_id(device["device_id"]), created)
        return json_response(
            {"device_token": device["token"], "device_id": device["device_id"]}
        )

    async def request_bind_code(self, request):
        device = self.auth_device(request)
        code, ttl = self.db.issue_bind_code(device["device_id"], BIND_CODE_TTL)
        LOG.info("bind code issued for device (%s)", mask_id(device["device_id"]))
        return json_response({"code": code, "expires_in": ttl})

    async def bind_status(self, request):
        device = self.auth_device(request)
        count = self.db.get_parent_count(device["device_id"])
        return json_response({"bound": count > 0, "parent_count": count})

    async def device_messages(self, request):
        device = self.auth_device(request)
        unread_raw = (request.query.get("unread") or "").strip().lower()
        unread_only = unread_raw in ("1", "true", "yes")
        count, messages = self.db.get_device_messages(device["device_id"], unread_only)
        return json_response({"unread_count": count, "messages": messages})

    async def mark_device_message_read(self, request):
        device = self.auth_device(request)
        message_id = self.parse_message_id(request.match_info.get("message_id"))
        if not self.db.mark_read(device["device_id"], message_id):
            raise ApiError(404, "消息不存在")
        return json_response({"ok": True})

    async def upload_child_audio(self, request):
        device = self.auth_device(request)
        content_type_header = (request.headers.get("Content-Type") or "").lower()
        if not content_type_header.startswith("multipart/form-data"):
            raise ApiError(400, "需要 multipart/form-data 上传音频")
        temp_path = os.path.join(
            self.db.audio_dir, ".upload-{}.tmp".format(secrets.token_hex(8))
        )
        uploaded = False
        size = 0
        content_type = "application/octet-stream"
        try:
            reader = await request.multipart()
            while True:
                part = await reader.next()
                if part is None:
                    break
                if part.name != "audio":
                    continue
                uploaded = True
                content_type = (part.headers.get("Content-Type") or "").strip()
                if (
                    not content_type
                    or len(content_type) > 200
                    or "\r" in content_type
                    or "\n" in content_type
                ):
                    content_type = "application/octet-stream"
                with open(temp_path, "wb") as handle:
                    while True:
                        chunk = await part.read_chunk(64 * 1024)
                        if not chunk:
                            break
                        size += len(chunk)
                        if size > MAX_AUDIO_BYTES:
                            raise ApiError(413, "音频文件过大（最大 10 MB）")
                        handle.write(chunk)
                break
            if not uploaded:
                raise ApiError(400, "缺少 audio 字段")
            if size == 0:
                raise ApiError(400, "音频文件为空")
            row = self.db.add_child_message(device["device_id"], temp_path, content_type)
            temp_path = None
        except Exception:
            if temp_path and os.path.exists(temp_path):
                try:
                    os.remove(temp_path)
                except OSError:
                    pass
            raise
        message = message_to_dict(row)
        await self.hub.broadcast(
            self.hub.parents, device["device_id"], {"type": "message", "message": message}
        )
        LOG.info(
            "child message %s uploaded (%s, %s bytes)",
            row["id"],
            mask_id(device["device_id"]),
            size,
        )
        return json_response({"id": row["id"], "created_at": row["created_at"]})

    # Shared audio download

    async def get_audio(self, request):
        token = self._request_token(request, allow_query=True)
        if not token:
            raise ApiError(401, "缺少认证 token")
        device = self.db.get_device_by_token(token)
        parent = None if device is not None else self.db.get_parent_by_token(token)
        if device is None and parent is None:
            raise ApiError(401, "无效的 token")
        device_id = device["device_id"] if device is not None else parent["device_id"]
        message_id = self.parse_message_id(request.match_info.get("message_id"))
        row = self.db.get_message_row(message_id)
        if row is None:
            raise ApiError(404, "消息不存在")
        if row["device_id"] != device_id:
            raise ApiError(403, "无权访问该消息音频")
        if not row["audio_path"]:
            raise ApiError(404, "音频尚未生成")
        path = os.path.join(self.db.data_dir, row["audio_path"])
        if not os.path.isfile(path) or os.path.getsize(path) == 0:
            raise ApiError(404, "音频文件不存在")
        with open(path, "rb") as handle:
            body = handle.read()
        content_type = row["audio_content_type"] or "application/octet-stream"
        return web.Response(body=body, headers={"Content-Type": content_type})

    # Parent endpoints

    async def app_bind(self, request):
        data = await self.read_json(request)
        raw_code = data.get("code")
        if isinstance(raw_code, bool):
            raise ApiError(400, "code 必须是 6 位数字字符串")
        if isinstance(raw_code, int):
            if raw_code < 0 or raw_code > 999999:
                raise ApiError(400, "code 必须是 6 位数字字符串")
            code = "{:06d}".format(raw_code)
        elif isinstance(raw_code, str):
            code = raw_code.strip()
        else:
            raise ApiError(400, "code 必须是 6 位数字字符串")
        if not BIND_CODE_RE.match(code):
            raise ApiError(400, "code 必须是 6 位数字字符串")
        phone_name = "家长手机"
        if "phone_name" in data and data.get("phone_name") is not None:
            raw_phone = data.get("phone_name")
            if not isinstance(raw_phone, str):
                raise ApiError(400, "phone_name 必须是字符串")
            raw_phone = raw_phone.strip()
            if not raw_phone or len(raw_phone) > 100:
                raise ApiError(400, "phone_name 格式无效")
            phone_name = raw_phone
        result = self.db.bind_parent(code, phone_name)
        if result is None:
            raise ApiError(400, "绑定码无效或已过期")
        await self.hub.broadcast(
            self.hub.devices,
            result["device_id"],
            {"type": "bound", "parent_count": result["parent_count"]},
        )
        LOG.info(
            "parent bound to device (%s, parent_count=%s)",
            mask_id(result["device_id"]),
            result["parent_count"],
        )
        return json_response(
            {
                "parent_token": result["parent_token"],
                "device_id": result["device_id"],
                "device_name": result["device_name"],
            }
        )

    async def app_send_message(self, request):
        parent = self.auth_parent(request)
        data = await self.read_json(request)
        raw_text = data.get("text")
        if not isinstance(raw_text, str):
            raise ApiError(400, "text 必须是字符串")
        text = raw_text.strip()
        if not text:
            raise ApiError(400, "text 不能为空")
        if len(text) > MAX_TEXT_LENGTH:
            raise ApiError(400, "text 不能超过 500 字")
        row = self.db.add_parent_message(parent["device_id"], text)
        message_id = row["id"]
        ok = await self.process_tts(message_id)
        if not ok:
            self.spawn(self.run_tts_with_retries(message_id, initial_attempt_done=True))
        return json_response({"id": message_id, "created_at": row["created_at"]})

    async def app_messages(self, request):
        parent = self.auth_parent(request)
        after_raw = request.query.get("after_id", "0")
        limit_raw = request.query.get("limit", str(DEFAULT_LIMIT))
        try:
            after_id = int(after_raw)
        except (TypeError, ValueError):
            raise ApiError(400, "after_id 必须是整数")
        if after_id < 0:
            raise ApiError(400, "after_id 不能为负数")
        try:
            limit = int(limit_raw)
        except (TypeError, ValueError):
            raise ApiError(400, "limit 必须是整数")
        if limit < 1:
            raise ApiError(400, "limit 必须大于 0")
        limit = min(limit, MAX_LIMIT)
        messages = self.db.get_parent_messages(parent["device_id"], after_id, limit)
        return json_response({"messages": messages})

    # WebSocket endpoints

    async def handle_ws_text(self, conn, data):
        text = (data or "").strip()
        if text == "ping":
            await conn.send_text("pong")
            return
        try:
            payload = json.loads(text)
        except ValueError:
            return
        if isinstance(payload, dict) and payload.get("type") == "ping":
            await conn.send_json({"type": "pong"})

    async def _run_ws(self, request, conn, device_id, label, add, remove):
        ws = conn.ws
        await ws.prepare(request)
        add(device_id, conn)
        LOG.info("%s WS connected (%s)", label, mask_id(device_id))
        try:
            async for msg in ws:
                if msg.type == aiohttp.WSMsgType.TEXT:
                    await self.handle_ws_text(conn, msg.data)
                elif msg.type == aiohttp.WSMsgType.ERROR:
                    break
        except asyncio.CancelledError:
            raise
        except Exception:
            LOG.debug("%s WS closed with error", label)
        finally:
            remove(device_id, conn)
            LOG.info("%s WS disconnected (%s)", label, mask_id(device_id))
        return ws

    async def ws_device(self, request):
        token = self._request_token(request, allow_query=True)
        device = self.db.get_device_by_token(token) if token else None
        if device is None:
            raise ApiError(401, "无效的设备 token")
        conn = Connection(web.WebSocketResponse(autoping=True))
        return await self._run_ws(
            request,
            conn,
            device["device_id"],
            "device",
            self.hub.add_device,
            self.hub.remove_device,
        )

    async def ws_app(self, request):
        token = self._request_token(request, allow_query=True)
        parent = self.db.get_parent_by_token(token) if token else None
        if parent is None:
            raise ApiError(401, "无效的家长 token")
        conn = Connection(web.WebSocketResponse(autoping=True))
        return await self._run_ws(
            request,
            conn,
            parent["device_id"],
            "parent",
            self.hub.add_parent,
            self.hub.remove_parent,
        )

    # TTS handling

    def spawn(self, coro):
        task = asyncio.ensure_future(coro)
        self.tasks.add(task)
        task.add_done_callback(self.tasks.discard)
        return task

    async def process_tts(self, message_id):
        row = self.db.get_message_row(message_id)
        if row is None or row["sender"] != "parent":
            return False
        if row["tts_status"] == "done":
            return True
        speak = self.prefix + (row["text"] or "")
        rel_path = "audio/{}.bin".format(message_id)
        dest_path = os.path.join(self.db.data_dir, rel_path)
        try:
            await synthesize_mp3(speak, dest_path, voice=self.voice, timeout=self.tts_timeout)
        except Exception as exc:
            LOG.warning("TTS attempt failed for message %s: %s", message_id, exc)
            return False
        self.db.update_tts_success(message_id, rel_path, "audio/mpeg")
        message = self.db.get_message_dict(message_id)
        if message is not None:
            await self.push_message(row["device_id"], message, include_device=True)
        return True

    async def run_tts_with_retries(self, message_id, initial_attempt_done):
        if not initial_attempt_done:
            if await self.process_tts(message_id):
                return
        for delay in self.retry_delays:
            await asyncio.sleep(delay)
            row = self.db.get_message_row(message_id)
            if row is None or row["tts_status"] == "done":
                return
            if await self.process_tts(message_id):
                return
        row = self.db.get_message_row(message_id)
        if row is not None and row["tts_status"] != "done":
            self.db.update_tts_failure(message_id, "edge-tts failed after retries")
            message = self.db.get_message_dict(message_id)
            if message is not None:
                await self.push_message(row["device_id"], message, include_device=True)

    async def push_message(self, device_id, message, include_device):
        payload = {"type": "message", "message": message}
        if include_device:
            await self.hub.broadcast(self.hub.devices, device_id, payload)
        await self.hub.broadcast(self.hub.parents, device_id, payload)

    # Lifecycle

    async def on_startup(self, app):
        LOG.info("parent-message server starting (voice=%s)", self.voice)
        for row in self.db.pending_tts_messages():
            self.spawn(self.run_tts_with_retries(row["id"], initial_attempt_done=False))

    async def on_cleanup(self, app):
        for task in list(self.tasks):
            task.cancel()
        if self.tasks:
            await asyncio.gather(*list(self.tasks), return_exceptions=True)
        self.tasks.clear()
        for table in (self.hub.devices, self.hub.parents):
            for conns in list(table.values()):
                for conn in list(conns):
                    if not conn.ws.closed:
                        try:
                            await conn.ws.close()
                        except Exception:
                            pass
        self.db.close()
        LOG.info("parent-message server stopped")


def create_app(
    data_dir,
    voice=DEFAULT_VOICE,
    prefix=DEFAULT_PREFIX,
    tts_timeout=60.0,
    retry_delays=TTS_RETRY_DELAYS,
):
    server = ParentMessageApp(
        data_dir=data_dir,
        voice=voice,
        prefix=prefix,
        tts_timeout=tts_timeout,
        retry_delays=retry_delays,
    )
    app = web.Application(
        middlewares=[server.error_middleware], client_max_size=CLIENT_MAX_SIZE
    )
    router = app.router
    router.add_get("/health", server.health)
    router.add_post("/api/device/register", server.register_device)
    router.add_post("/api/device/bind-code", server.request_bind_code)
    router.add_get("/api/device/bind-status", server.bind_status)
    router.add_get("/api/device/messages", server.device_messages)
    router.add_post("/api/device/messages", server.upload_child_audio)
    router.add_post("/api/device/messages/{message_id}/read", server.mark_device_message_read)
    router.add_get("/api/audio/{message_id}", server.get_audio)
    router.add_get("/ws/device", server.ws_device)
    router.add_post("/api/app/bind", server.app_bind)
    router.add_post("/api/app/messages", server.app_send_message)
    router.add_get("/api/app/messages", server.app_messages)
    router.add_get("/ws/app", server.ws_app)
    app.on_startup.append(server.on_startup)
    app.on_cleanup.append(server.on_cleanup)
    return app


def main():
    logging.basicConfig(
        level=os.environ.get("PARENT_MESSAGE_LOG_LEVEL", "INFO").upper(),
        format="%(asctime)s %(levelname)s %(name)s: %(message)s",
    )
    host = os.environ.get("PARENT_MESSAGE_HOST", DEFAULT_HOST)
    port = int(os.environ.get("PARENT_MESSAGE_PORT", str(DEFAULT_PORT)))
    data_dir = os.environ.get(
        "PARENT_MESSAGE_DATA_DIR",
        os.path.join(os.path.dirname(os.path.abspath(__file__)), "data"),
    )
    voice = os.environ.get("PARENT_MESSAGE_TTS_VOICE", DEFAULT_VOICE)
    prefix = os.environ.get("PARENT_MESSAGE_TTS_PREFIX", DEFAULT_PREFIX)
    tts_timeout = float(os.environ.get("PARENT_MESSAGE_TTS_TIMEOUT", "60"))
    app = create_app(
        data_dir=data_dir,
        voice=voice,
        prefix=prefix,
        tts_timeout=tts_timeout,
    )
    web.run_app(app, host=host, port=port, access_log=None, print=None)


if __name__ == "__main__":
    main()
