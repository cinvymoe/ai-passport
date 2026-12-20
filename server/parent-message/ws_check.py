#!/usr/bin/env python3
"""WebSocket smoke checks for the parent-message server (run on the server)."""

import argparse
import asyncio
import json
import math
import os
import struct
import sys
import time
import wave

import aiohttp


SECRETS = []


def mask(value):
    text = str(value)
    if len(text) <= 8:
        return text[:2] + "…"
    return text[:4] + "…" + text[-2:]


def redact(text):
    out = str(text)
    for secret in SECRETS:
        if secret:
            out = out.replace(secret, mask(secret))
    return out


def ws_url(base_url, path):
    if base_url.startswith("https://"):
        return "wss://" + base_url[len("https://"):] + path
    if base_url.startswith("http://"):
        return "ws://" + base_url[len("http://"):] + path
    return base_url + path


async def request_json(session, method, url, token=None, json_body=None):
    headers = {}
    if token:
        headers["Authorization"] = "Bearer " + token
    async with session.request(method, url, headers=headers, json=json_body) as response:
        text = await response.text()
        if response.status != 200:
            raise AssertionError(
                "{} {} -> {}: {}".format(method, url, response.status, text[:300])
            )
        return json.loads(text)


async def recv_text(ws, timeout):
    msg = await asyncio.wait_for(ws.receive(), timeout=timeout)
    if msg.type == aiohttp.WSMsgType.TEXT:
        return msg.data
    raise AssertionError("expected TEXT frame, got {}".format(msg.type))


async def recv_matching(ws, predicate, timeout, label):
    loop = asyncio.get_event_loop()
    deadline = loop.time() + timeout
    while True:
        remaining = deadline - loop.time()
        if remaining <= 0:
            raise AssertionError("timeout waiting for " + label)
        msg = await asyncio.wait_for(ws.receive(), timeout=remaining)
        if msg.type == aiohttp.WSMsgType.TEXT:
            try:
                payload = json.loads(msg.data)
            except ValueError:
                continue
            if predicate(payload):
                return payload
        elif msg.type == aiohttp.WSMsgType.CLOSE:
            raise AssertionError("websocket closed while waiting for " + label)


def make_wav():
    rate = 16000
    frames = bytearray()
    for index in range(int(rate * 0.5)):
        sample = int(12000 * math.sin(2 * math.pi * 440 * index / rate))
        frames += struct.pack("<h", sample)
    tmp_path = "/tmp/ws-check-child-{}.wav".format(os.getpid())
    try:
        with wave.open(tmp_path, "wb") as handle:
            handle.setnchannels(1)
            handle.setsampwidth(2)
            handle.setframerate(rate)
            handle.writeframes(bytes(frames))
        with open(tmp_path, "rb") as handle:
            return handle.read()
    finally:
        try:
            os.remove(tmp_path)
        except OSError:
            pass


async def run(base_url, artifact_dir):
    timeout = aiohttp.ClientTimeout(total=90)
    async with aiohttp.ClientSession(timeout=timeout) as session:
        device_id = "ws-smoke-{}-{}".format(int(time.time()), os.getpid())
        reg = await request_json(
            session,
            "POST",
            base_url + "/api/device/register",
            json_body={"device_id": device_id, "name": "WS test device"},
        )
        device_token = reg["device_token"]
        SECRETS.append(device_token)
        print(
            "PASS: device registered for WS check (device_id={}, token={})".format(
                device_id, mask(device_token)
            )
        )

        device_ws_url = ws_url(base_url, "/ws/device?token=" + device_token)
        async with session.ws_connect(device_ws_url, heartbeat=None) as device_ws:
            await device_ws.send_str("ping")
            pong = await recv_text(device_ws, 5)
            assert pong == "pong", pong
            print("PASS: device WS ping -> pong")

            code_resp = await request_json(
                session, "POST", base_url + "/api/device/bind-code", token=device_token
            )
            code = code_resp["code"]
            parent1 = await request_json(
                session,
                "POST",
                base_url + "/api/app/bind",
                json_body={"code": code, "phone_name": "WS parent 1"},
            )
            parent1_token = parent1["parent_token"]
            SECRETS.append(parent1_token)
            bound = await recv_matching(
                device_ws, lambda p: p.get("type") == "bound", 5, "device bound push"
            )
            assert bound.get("parent_count") == 1, bound
            print("PASS: device WS received bound push (parent_count=1)")

            parent1_ws_url = ws_url(base_url, "/ws/app?token=" + parent1_token)
            async with session.ws_connect(parent1_ws_url, heartbeat=None) as parent1_ws:
                await parent1_ws.send_str("ping")
                assert await recv_text(parent1_ws, 5) == "pong"
                print("PASS: parent WS ping -> pong")

                parent2 = await request_json(
                    session,
                    "POST",
                    base_url + "/api/app/bind",
                    json_body={"code": code, "phone_name": "WS parent 2"},
                )
                parent2_token = parent2["parent_token"]
                SECRETS.append(parent2_token)
                bound2 = await recv_matching(
                    device_ws,
                    lambda p: p.get("type") == "bound",
                    5,
                    "second bound push",
                )
                assert bound2.get("parent_count") == 2, bound2
                print("PASS: device WS received second bound push (parent_count=2)")

                parent2_ws_url = ws_url(base_url, "/ws/app?token=" + parent2_token)
                async with session.ws_connect(
                    parent2_ws_url, heartbeat=None
                ) as parent2_ws:
                    sent = await request_json(
                        session,
                        "POST",
                        base_url + "/api/app/messages",
                        token=parent1_token,
                        json_body={"text": "WS push test"},
                    )
                    message_id = sent["id"]

                    device_push = await recv_matching(
                        device_ws,
                        lambda p: p.get("type") == "message"
                        and p.get("message", {}).get("id") == message_id,
                        10,
                        "device message push",
                    )
                    msg = device_push["message"]
                    assert msg["from"] == "parent", msg
                    assert msg["text"] == "WS push test", msg
                    assert msg["audio_url"] == "/api/audio/{}".format(message_id), msg
                    print(
                        "PASS: device WS received parent message push (id={})".format(
                            message_id
                        )
                    )

                    for label, ws in (("parent1", parent1_ws), ("parent2", parent2_ws)):
                        echo = await recv_matching(
                            ws,
                            lambda p: p.get("type") == "message"
                            and p.get("message", {}).get("id") == message_id,
                            10,
                            label + " message push",
                        )
                        assert echo["message"]["from"] == "parent", echo
                        assert echo["message"]["text"] == "WS push test", echo
                        print(
                            "PASS: {} WS received parent text echo (id={})".format(
                                label, message_id
                            )
                        )

                    wav_bytes = make_wav()
                    form = aiohttp.FormData()
                    form.add_field(
                        "audio",
                        wav_bytes,
                        filename="child.wav",
                        content_type="audio/wav",
                    )
                    async with session.post(
                        base_url + "/api/device/messages",
                        headers={"Authorization": "Bearer " + device_token},
                        data=form,
                    ) as response:
                        body = await response.text()
                        if response.status != 200:
                            raise AssertionError(
                                "child upload -> {}: {}".format(
                                    response.status, body[:300]
                                )
                            )
                        child = json.loads(body)
                    child_id = child["id"]

                    for label, ws in (("parent1", parent1_ws), ("parent2", parent2_ws)):
                        push = await recv_matching(
                            ws,
                            lambda p: p.get("type") == "message"
                            and p.get("message", {}).get("id") == child_id,
                            10,
                            label + " child push",
                        )
                        child_msg = push["message"]
                        assert child_msg["from"] == "child", child_msg
                        assert "text" not in child_msg, child_msg
                        assert child_msg["audio_url"] == "/api/audio/{}".format(
                            child_id
                        ), child_msg
                        print(
                            "PASS: {} WS received child audio push (id={})".format(
                                label, child_id
                            )
                        )

                    async with session.get(
                        base_url + "/api/audio/{}".format(child_id),
                        headers={"Authorization": "Bearer " + parent1_token},
                    ) as response:
                        downloaded = await response.read()
                        if response.status != 200:
                            raise AssertionError(
                                "child audio download -> {}".format(response.status)
                            )
                    assert downloaded == wav_bytes, "child audio download mismatch"
                    print(
                        "PASS: child audio download matches uploaded WAV ({} bytes)".format(
                            len(downloaded)
                        )
                    )
                    if artifact_dir:
                        os.makedirs(artifact_dir, exist_ok=True)
                        path = os.path.join(
                            artifact_dir, "ws-child-message-{}.wav".format(child_id)
                        )
                        with open(path, "wb") as handle:
                            handle.write(wav_bytes)
                        print("artifact={}".format(path))
    print("WS CHECKS PASSED")


def main():
    parser = argparse.ArgumentParser(description="WebSocket smoke checks")
    parser.add_argument("--base-url", default="http://127.0.0.1:18080")
    parser.add_argument("--artifact-dir", default="")
    args = parser.parse_args()
    try:
        asyncio.run(run(args.base_url.rstrip("/"), args.artifact_dir))
    except Exception as exc:
        print("FAIL: {}".format(redact("{}: {}".format(type(exc).__name__, exc))), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
