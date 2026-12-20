#!/usr/bin/env bash
# End-to-end smoke test for the parent-message server (run on the server as root).
# Uses curl for every HTTP endpoint, ws_check.py for WebSocket pushes, and
# restarts the systemd service to verify persistence. Tokens are always masked.
set -euo pipefail

BASE_URL="${BASE_URL:-http://127.0.0.1:18080}"
PY="${PY:-/opt/parent-message/venv/bin/python}"
ARTIFACT_DIR="${ARTIFACT_DIR:-/opt/parent-message/data/smoke-artifacts}"
RESTART="${RESTART:-1}"
SERVICE_NAME="${SERVICE_NAME:-parent-message}"
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

WORK="$(mktemp -d /tmp/parent-message-smoke.XXXXXX)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$ARTIFACT_DIR"

PASS_COUNT=0
FAIL_COUNT=0

ok() {
    PASS_COUNT=$((PASS_COUNT + 1))
    printf 'PASS: %s\n' "$*"
}

fail() {
    FAIL_COUNT=$((FAIL_COUNT + 1))
    printf 'FAIL: %s\n' "$*" >&2
}

expect_eq() { # actual expected label
    if [ "$1" = "$2" ]; then
        ok "$3"
    else
        fail "$3 (expected '$2', got '$1')"
    fi
}

mask() {
    local value="$1"
    local length=${#value}
    if [ "$length" -le 8 ]; then
        printf '%s…' "${value:0:2}"
    else
        printf '%s…%s' "${value:0:4}" "${value: -2}"
    fi
}

json_get() { # file dotted.key
    "$PY" - "$1" "$2" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as handle:
    value = json.load(handle)
for key in sys.argv[2].split("."):
    if isinstance(value, list):
        value = value[int(key)]
    else:
        value = value[key]
if isinstance(value, bool):
    print("true" if value else "false")
elif isinstance(value, (dict, list)):
    print(json.dumps(value, ensure_ascii=False, sort_keys=True))
else:
    print(value)
PY
}

json_len() { # file dotted.key
    "$PY" - "$1" "$2" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as handle:
    value = json.load(handle)
for key in sys.argv[2].split("."):
    value = value[key]
print(len(value))
PY
}

http_code() { # method path token output [curl args...]
    local method="$1"
    local path="$2"
    local token="$3"
    local out="$4"
    shift 4
    if [ -n "$token" ]; then
        curl -sS --max-time 60 -o "$out" -w '%{http_code}' -X "$method" \
            -H "Authorization: Bearer $token" "$@" "${BASE_URL}${path}"
    else
        curl -sS --max-time 60 -o "$out" -w '%{http_code}' -X "$method" "$@" "${BASE_URL}${path}"
    fi
}

expect_error() { # file label
    if "$PY" - "$1" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as handle:
    data = json.load(handle)
assert isinstance(data, dict), data
assert isinstance(data.get("error"), str) and data["error"], data
PY
    then
        ok "$2"
    else
        fail "$2 (missing error string)"
    fi
}

echo "==> Health"
code=$(curl -sS --max-time 10 -o "$WORK/health.json" -w '%{http_code}' "$BASE_URL/health")
expect_eq "$code" "200" "GET /health"
expect_eq "$(json_get "$WORK/health.json" status)" "ok" "health status=ok"

echo "==> Device registration"
DEVICE_ID="smoke-$(date +%s)-$RANDOM"
code=$(http_code POST /api/device/register "" "$WORK/register1.json" \
    -H 'Content-Type: application/json' \
    --data-binary "{\"device_id\":\"$DEVICE_ID\",\"name\":\"橙小伴\"}")
expect_eq "$code" "200" "POST /api/device/register"
DEVICE_TOKEN=$(json_get "$WORK/register1.json" device_token)
expect_eq "$(json_get "$WORK/register1.json" device_id)" "$DEVICE_ID" "register returns device_id"
if [ -n "$DEVICE_TOKEN" ]; then
    ok "register returns device_token"
else
    fail "register device_token is empty"
fi
echo "device_id=$DEVICE_ID device_token=$(mask "$DEVICE_TOKEN")"

code=$(http_code POST /api/device/register "" "$WORK/register2.json" \
    -H 'Content-Type: application/json' \
    --data-binary "{\"device_id\":\"$DEVICE_ID\",\"name\":\"橙小伴\"}")
expect_eq "$code" "200" "POST /api/device/register (repeat)"
expect_eq "$(json_get "$WORK/register2.json" device_token)" "$DEVICE_TOKEN" "repeat register returns same token"
expect_eq "$(json_get "$WORK/register2.json" device_id)" "$DEVICE_ID" "repeat register returns same device_id"

echo "==> Bind codes and parent binding"
code=$(http_code POST /api/device/bind-code "$DEVICE_TOKEN" "$WORK/bindcode1.json")
expect_eq "$code" "200" "POST /api/device/bind-code"
CODE1=$(json_get "$WORK/bindcode1.json" code)
expect_eq "$(json_get "$WORK/bindcode1.json" expires_in)" "600" "bind code expires_in=600"
if [[ "$CODE1" =~ ^[0-9]{6}$ ]]; then
    ok "bind code is 6 digits (masked $(mask "$CODE1"))"
else
    fail "bind code is not 6 digits"
fi

code=$(http_code POST /api/device/bind-code "$DEVICE_TOKEN" "$WORK/bindcode2.json")
expect_eq "$code" "200" "POST /api/device/bind-code (refresh)"
CODE2=$(json_get "$WORK/bindcode2.json" code)
if [ "$CODE1" != "$CODE2" ]; then
    ok "new bind code replaces old code (masked $(mask "$CODE2"))"
else
    fail "bind code did not change"
fi

code=$(http_code POST /api/app/bind "" "$WORK/bind_old.json" \
    -H 'Content-Type: application/json' \
    --data-binary "{\"code\":\"$CODE1\",\"phone_name\":\"妈妈的手机\"}")
expect_eq "$code" "400" "POST /api/app/bind rejects old bind code"
expect_error "$WORK/bind_old.json" "old bind code returns error JSON"

code=$(http_code POST /api/app/bind "" "$WORK/bind1.json" \
    -H 'Content-Type: application/json' \
    --data-binary "{\"code\":\"$CODE2\",\"phone_name\":\"妈妈的手机\"}")
expect_eq "$code" "200" "POST /api/app/bind (parent 1)"
PARENT1_TOKEN=$(json_get "$WORK/bind1.json" parent_token)
expect_eq "$(json_get "$WORK/bind1.json" device_id)" "$DEVICE_ID" "bind returns device_id"
expect_eq "$(json_get "$WORK/bind1.json" device_name)" "橙小伴" "bind returns device_name"
echo "parent1_token=$(mask "$PARENT1_TOKEN")"

code=$(http_code POST /api/app/bind "" "$WORK/bind2.json" \
    -H 'Content-Type: application/json' \
    --data-binary "{\"code\":\"$CODE2\",\"phone_name\":\"爸爸的手机\"}")
expect_eq "$code" "200" "POST /api/app/bind (parent 2 with same code)"
PARENT2_TOKEN=$(json_get "$WORK/bind2.json" parent_token)
if [ "$PARENT1_TOKEN" != "$PARENT2_TOKEN" ]; then
    ok "second parent gets its own token"
else
    fail "second parent token equals first parent token"
fi
echo "parent2_token=$(mask "$PARENT2_TOKEN")"

code=$(http_code GET /api/device/bind-status "$DEVICE_TOKEN" "$WORK/bindstatus.json")
expect_eq "$code" "200" "GET /api/device/bind-status"
expect_eq "$(json_get "$WORK/bindstatus.json" bound)" "true" "bind-status bound=true"
expect_eq "$(json_get "$WORK/bindstatus.json" parent_count)" "2" "bind-status parent_count=2"

echo "==> Parent text message and TTS audio"
read -r code tts_time <<< "$(curl -sS --max-time 90 -o "$WORK/msg1.json" -w '%{http_code} %{time_total}' -X POST \
    -H "Authorization: Bearer $PARENT1_TOKEN" -H 'Content-Type: application/json' \
    --data-binary '{"text":"测试留言"}' "$BASE_URL/api/app/messages")"
expect_eq "$code" "200" "POST /api/app/messages (测试留言)"
MSG1_ID=$(json_get "$WORK/msg1.json" id)
echo "parent message id=$MSG1_ID tts_time=${tts_time}s"
if [ "$MSG1_ID" -gt 0 ]; then ok "parent message returns numeric id"; else fail "parent message id invalid"; fi
case "$(json_get "$WORK/msg1.json" created_at)" in
    ''|*[!0-9]*) fail "created_at is not an integer" ;;
    *) ok "created_at is Unix seconds" ;;
esac

code=$(http_code GET "/api/audio/$MSG1_ID" "$PARENT1_TOKEN" "$WORK/audio1.mp3" -D "$WORK/audio1.headers")
expect_eq "$code" "200" "GET /api/audio/<id> (parent Bearer)"
PARENT_AUDIO_SIZE=$(wc -c < "$WORK/audio1.mp3" | tr -d ' ')
if [ "$PARENT_AUDIO_SIZE" -gt 1000 ]; then
    ok "parent audio non-empty ($PARENT_AUDIO_SIZE bytes)"
else
    fail "parent audio too small ($PARENT_AUDIO_SIZE bytes)"
fi
if grep -qi '^content-type: audio/mpeg' "$WORK/audio1.headers"; then
    ok "parent audio Content-Type audio/mpeg"
else
    fail "parent audio Content-Type not audio/mpeg"
fi
cp "$WORK/audio1.mp3" "$ARTIFACT_DIR/parent-message-$MSG1_ID.mp3"
echo "artifact=$ARTIFACT_DIR/parent-message-$MSG1_ID.mp3"

code=$(http_code GET "/api/audio/$MSG1_ID" "$DEVICE_TOKEN" "$WORK/audio1-device.mp3")
expect_eq "$code" "200" "GET /api/audio/<id> (device Bearer)"
if cmp -s "$WORK/audio1.mp3" "$WORK/audio1-device.mp3"; then
    ok "device audio download matches parent download"
else
    fail "device audio download differs from parent download"
fi

code=$(curl -sS --max-time 30 -o "$WORK/audio1-query.mp3" -w '%{http_code}' "${BASE_URL}/api/audio/$MSG1_ID?token=$PARENT1_TOKEN")
expect_eq "$code" "200" "GET /api/audio/<id>?token= (query token)"
if cmp -s "$WORK/audio1.mp3" "$WORK/audio1-query.mp3"; then
    ok "query-token audio download matches Bearer download"
else
    fail "query-token audio download differs"
fi

code=$(curl -sS --max-time 30 -o "$WORK/audio_noauth.json" -w '%{http_code}' "$BASE_URL/api/audio/$MSG1_ID")
expect_eq "$code" "401" "GET /api/audio/<id> without token rejected"
expect_error "$WORK/audio_noauth.json" "missing audio token returns error JSON"

OTHER_DEVICE_ID="smoke-other-$(date +%s)-$RANDOM"
code=$(http_code POST /api/device/register "" "$WORK/register_other.json" \
    -H 'Content-Type: application/json' \
    --data-binary "{\"device_id\":\"$OTHER_DEVICE_ID\",\"name\":\"其他设备\"}")
expect_eq "$code" "200" "POST /api/device/register (other device)"
OTHER_TOKEN=$(json_get "$WORK/register_other.json" device_token)
code=$(http_code GET "/api/audio/$MSG1_ID" "$OTHER_TOKEN" "$WORK/audio_other.json")
expect_eq "$code" "403" "GET /api/audio/<id> rejects another device token"
expect_error "$WORK/audio_other.json" "forbidden audio returns error JSON"

echo "==> Device unread and read"
code=$(http_code GET "/api/device/messages?unread=1" "$DEVICE_TOKEN" "$WORK/unread1.json")
expect_eq "$code" "200" "GET /api/device/messages?unread=1"
expect_eq "$(json_get "$WORK/unread1.json" unread_count)" "1" "unread_count=1"
expect_eq "$(json_len "$WORK/unread1.json" messages)" "1" "unread messages length=1"
expect_eq "$(json_get "$WORK/unread1.json" messages.0.id)" "$MSG1_ID" "unread message id matches"
expect_eq "$(json_get "$WORK/unread1.json" messages.0.from)" "parent" "unread message from=parent"
expect_eq "$(json_get "$WORK/unread1.json" messages.0.text)" "测试留言" "unread message text=测试留言"
expect_eq "$(json_get "$WORK/unread1.json" messages.0.audio_url)" "/api/audio/$MSG1_ID" "audio_url matches"
expect_eq "$(json_get "$WORK/unread1.json" messages.0.read)" "false" "unread message read=false"
if "$PY" - "$WORK/unread1.json" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as handle:
    data = json.load(handle)
msg = data["messages"][0]
assert set(msg.keys()) == {"id", "from", "text", "audio_url", "created_at", "read"}, msg
assert isinstance(msg["id"], int), msg
assert isinstance(msg["created_at"], int), msg
assert isinstance(msg["read"], bool), msg
PY
then
    ok "message object fields match contract"
else
    fail "message object fields mismatch"
fi

code=$(http_code POST "/api/device/messages/$MSG1_ID/read" "$DEVICE_TOKEN" "$WORK/read1.json")
expect_eq "$code" "200" "POST /api/device/messages/<id>/read"
expect_eq "$(json_get "$WORK/read1.json" ok)" "true" "read returns ok=true"
code=$(http_code GET "/api/device/messages?unread=1" "$DEVICE_TOKEN" "$WORK/unread2.json")
expect_eq "$(json_get "$WORK/unread2.json" unread_count)" "0" "unread_count=0 after read"
code=$(http_code GET /api/device/messages "$DEVICE_TOKEN" "$WORK/device_all.json")
expect_eq "$code" "200" "GET /api/device/messages"
expect_eq "$(json_get "$WORK/device_all.json" messages.0.read)" "true" "read flag persisted"

echo "==> Second parent message, child voice upload, parent history"
code=$(http_code POST /api/app/messages "$PARENT1_TOKEN" "$WORK/msg2.json" \
    -H 'Content-Type: application/json' --data-binary '{"text":"第二条留言"}')
expect_eq "$code" "200" "POST /api/app/messages (第二条留言)"
MSG2_ID=$(json_get "$WORK/msg2.json" id)
code=$(http_code GET "/api/device/messages?unread=1" "$DEVICE_TOKEN" "$WORK/unread_pre_child.json")
expect_eq "$(json_get "$WORK/unread_pre_child.json" unread_count)" "1" "unread_count=1 before child upload"

WAV_FILE="$WORK/child.wav"
"$PY" - "$WAV_FILE" <<'PY'
import math
import struct
import sys
import wave

path = sys.argv[1]
rate = 16000
frames = bytearray()
for index in range(int(rate * 0.5)):
    sample = int(12000 * math.sin(2 * math.pi * 440 * index / rate))
    frames += struct.pack("<h", sample)
with wave.open(path, "wb") as handle:
    handle.setnchannels(1)
    handle.setsampwidth(2)
    handle.setframerate(rate)
    handle.writeframes(bytes(frames))
PY
WAV_SIZE=$(wc -c < "$WAV_FILE" | tr -d ' ')
echo "child wav size=$WAV_SIZE bytes"

code=$(http_code POST /api/device/messages "$DEVICE_TOKEN" "$WORK/child.json" \
    -F "audio=@$WAV_FILE;type=audio/wav")
expect_eq "$code" "200" "POST /api/device/messages (child audio)"
CHILD_ID=$(json_get "$WORK/child.json" id)
echo "child message id=$CHILD_ID"
if [ "$CHILD_ID" -gt "$MSG2_ID" ]; then
    ok "child message id increases"
else
    fail "child message id not increasing"
fi
code=$(http_code GET "/api/device/messages?unread=1" "$DEVICE_TOKEN" "$WORK/unread3.json")
expect_eq "$(json_get "$WORK/unread3.json" unread_count)" "0" "child upload clears device unread"

code=$(http_code GET /api/app/messages "$PARENT1_TOKEN" "$WORK/app_msgs.json")
expect_eq "$code" "200" "GET /api/app/messages"
expect_eq "$(json_len "$WORK/app_msgs.json" messages)" "3" "parent history has 3 messages"
expect_eq "$(json_get "$WORK/app_msgs.json" messages.0.id)" "$MSG1_ID" "history ascending: first=msg1"
expect_eq "$(json_get "$WORK/app_msgs.json" messages.1.id)" "$MSG2_ID" "history ascending: second=msg2"
expect_eq "$(json_get "$WORK/app_msgs.json" messages.2.id)" "$CHILD_ID" "history ascending: third=child"
expect_eq "$(json_get "$WORK/app_msgs.json" messages.2.from)" "child" "child message from=child"
if "$PY" - "$WORK/app_msgs.json" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as handle:
    data = json.load(handle)
child = [m for m in data["messages"] if m["from"] == "child"][0]
assert set(child.keys()) == {"id", "from", "audio_url", "created_at", "read"}, child
assert "text" not in child, child
PY
then
    ok "child message object has no text field"
else
    fail "child message object fields mismatch"
fi

code=$(http_code GET /api/app/messages "$PARENT2_TOKEN" "$WORK/app_msgs2.json")
expect_eq "$code" "200" "GET /api/app/messages (parent 2 shared history)"
expect_eq "$(json_len "$WORK/app_msgs2.json" messages)" "3" "parent 2 sees same 3 messages"

code=$(http_code GET "/api/app/messages?after_id=$MSG1_ID&limit=50" "$PARENT1_TOKEN" "$WORK/app_after.json")
expect_eq "$(json_len "$WORK/app_after.json" messages)" "2" "after_id filters older messages"
expect_eq "$(json_get "$WORK/app_after.json" messages.0.id)" "$MSG2_ID" "after_id first message is msg2"
code=$(http_code GET "/api/app/messages?limit=1" "$PARENT1_TOKEN" "$WORK/app_limit.json")
expect_eq "$(json_len "$WORK/app_limit.json" messages)" "1" "limit=1 returns one message"

code=$(http_code GET "/api/audio/$CHILD_ID" "$PARENT1_TOKEN" "$WORK/child_dl.wav" -D "$WORK/child_dl.headers")
expect_eq "$code" "200" "GET /api/audio/<child id> (parent)"
if cmp -s "$WAV_FILE" "$WORK/child_dl.wav"; then
    ok "child audio bytes preserved"
else
    fail "child audio bytes changed"
fi
if grep -qi '^content-type: audio/wav' "$WORK/child_dl.headers"; then
    ok "child audio Content-Type preserved (audio/wav)"
else
    fail "child audio Content-Type not preserved"
fi
cp "$WORK/child_dl.wav" "$ARTIFACT_DIR/child-message-$CHILD_ID.wav"
echo "artifact=$ARTIFACT_DIR/child-message-$CHILD_ID.wav"

echo "==> Error handling"
code=$(http_code POST /api/app/messages "$PARENT1_TOKEN" "$WORK/err_empty.json" \
    -H 'Content-Type: application/json' --data-binary '{"text":"   "}')
expect_eq "$code" "400" "empty text rejected"
expect_error "$WORK/err_empty.json" "empty text returns error JSON"

LONG_TEXT=$("$PY" -c 'print("长" * 501)')
code=$(http_code POST /api/app/messages "$PARENT1_TOKEN" "$WORK/err_long.json" \
    -H 'Content-Type: application/json' --data-binary "{\"text\":\"$LONG_TEXT\"}")
expect_eq "$code" "400" "501-character text rejected"
expect_error "$WORK/err_long.json" "long text returns error JSON"

code=$(http_code POST /api/app/messages "$PARENT1_TOKEN" "$WORK/err_json.json" \
    -H 'Content-Type: application/json' --data-binary '{bad')
expect_eq "$code" "400" "invalid JSON rejected"
expect_error "$WORK/err_json.json" "invalid JSON returns error JSON"

code=$(http_code POST /api/device/register "" "$WORK/err_register.json" \
    -H 'Content-Type: application/json' --data-binary '{"name":"x"}')
expect_eq "$code" "400" "register without device_id rejected"
expect_error "$WORK/err_register.json" "bad register returns error JSON"

code=$(http_code POST /api/app/bind "" "$WORK/err_code.json" \
    -H 'Content-Type: application/json' --data-binary '{"code":"12ab56","phone_name":"x"}')
expect_eq "$code" "400" "malformed bind code rejected"
expect_error "$WORK/err_code.json" "malformed bind code returns error JSON"

code=$(http_code GET /api/device/messages "" "$WORK/err_auth.json")
expect_eq "$code" "401" "missing device token rejected"
expect_error "$WORK/err_auth.json" "missing device token returns error JSON"

code=$(http_code GET /api/app/messages "not-a-real-token" "$WORK/err_bad_token.json")
expect_eq "$code" "401" "invalid parent token rejected"
expect_error "$WORK/err_bad_token.json" "invalid parent token returns error JSON"

code=$(curl -sS --max-time 30 -o "$WORK/err_404.json" -w '%{http_code}' "$BASE_URL/api/unknown")
expect_eq "$code" "404" "unknown route returns 404"
expect_error "$WORK/err_404.json" "unknown route returns error JSON"

echo "==> WebSocket checks"
"$PY" "$SCRIPT_DIR/ws_check.py" --base-url "$BASE_URL" --artifact-dir "$ARTIFACT_DIR"
ok "WebSocket checks passed (ping/pong, bound, parent push, parent echo, child audio push)"

echo "==> Restart persistence"
code=$(http_code POST /api/app/messages "$PARENT1_TOKEN" "$WORK/msg3.json" \
    -H 'Content-Type: application/json' --data-binary '{"text":"重启前未读留言"}')
expect_eq "$code" "200" "POST /api/app/messages (before restart)"
MSG3_ID=$(json_get "$WORK/msg3.json" id)
code=$(http_code GET "/api/device/messages?unread=1" "$DEVICE_TOKEN" "$WORK/unread_pre_restart.json")
expect_eq "$(json_get "$WORK/unread_pre_restart.json" unread_count)" "1" "unread_count=1 before restart"
expect_eq "$(json_get "$WORK/unread_pre_restart.json" messages.0.id)" "$MSG3_ID" "unread message id before restart"

if [ "$RESTART" = "1" ]; then
    systemctl restart "$SERVICE_NAME"
    ready=0
    for _ in $(seq 1 60); do
        if curl -fsS --max-time 2 "$BASE_URL/health" >/dev/null 2>&1; then
            ready=1
            break
        fi
        sleep 0.5
    done
    if [ "$ready" = "1" ]; then
        ok "systemctl restart $SERVICE_NAME and /health recovered"
    else
        fail "service did not recover after restart"
    fi
    expect_eq "$(systemctl is-active "$SERVICE_NAME")" "active" "systemctl is-active $SERVICE_NAME"
fi

code=$(http_code POST /api/device/register "" "$WORK/register_after.json" \
    -H 'Content-Type: application/json' \
    --data-binary "{\"device_id\":\"$DEVICE_ID\",\"name\":\"橙小伴\"}")
expect_eq "$code" "200" "POST /api/device/register after restart"
expect_eq "$(json_get "$WORK/register_after.json" device_token)" "$DEVICE_TOKEN" "device token persisted after restart"
code=$(http_code GET /api/device/bind-status "$DEVICE_TOKEN" "$WORK/bindstatus_after.json")
expect_eq "$(json_get "$WORK/bindstatus_after.json" bound)" "true" "binding persisted after restart"
expect_eq "$(json_get "$WORK/bindstatus_after.json" parent_count)" "2" "parent_count persisted after restart"
code=$(http_code GET "/api/device/messages?unread=1" "$DEVICE_TOKEN" "$WORK/unread_after.json")
expect_eq "$(json_get "$WORK/unread_after.json" unread_count)" "1" "unread_count persisted after restart"
expect_eq "$(json_get "$WORK/unread_after.json" messages.0.id)" "$MSG3_ID" "unread message id persisted after restart"
code=$(http_code GET /api/app/messages "$PARENT1_TOKEN" "$WORK/history_after.json")
expect_eq "$(json_len "$WORK/history_after.json" messages)" "4" "history persisted after restart (4 messages)"
code=$(http_code GET "/api/audio/$MSG1_ID" "$PARENT1_TOKEN" "$WORK/audio1_after.mp3")
expect_eq "$code" "200" "parent audio downloadable after restart"
if cmp -s "$WORK/audio1.mp3" "$WORK/audio1_after.mp3"; then
    ok "parent audio bytes unchanged after restart"
else
    fail "parent audio bytes changed after restart"
fi
code=$(http_code GET "/api/audio/$CHILD_ID" "$PARENT1_TOKEN" "$WORK/child_after.wav")
expect_eq "$code" "200" "child audio downloadable after restart"
if cmp -s "$WAV_FILE" "$WORK/child_after.wav"; then
    ok "child audio bytes unchanged after restart"
else
    fail "child audio bytes changed after restart"
fi
code=$(http_code GET "/api/audio/$MSG3_ID" "$PARENT1_TOKEN" "$WORK/audio3_after.mp3")
expect_eq "$code" "200" "new message audio downloadable after restart"
code=$(http_code POST "/api/device/messages/$MSG3_ID/read" "$DEVICE_TOKEN" "$WORK/read3.json")
expect_eq "$code" "200" "POST /api/device/messages/<id>/read after restart"
code=$(http_code GET "/api/device/messages?unread=1" "$DEVICE_TOKEN" "$WORK/unread_final.json")
expect_eq "$(json_get "$WORK/unread_final.json" unread_count)" "0" "unread_count=0 after post-restart read"

echo "SMOKE SUMMARY: PASS=$PASS_COUNT FAIL=$FAIL_COUNT device_id=$DEVICE_ID messages=$MSG1_ID,$MSG2_ID,$MSG3_ID child=$CHILD_ID"
if [ "$FAIL_COUNT" -ne 0 ]; then
    exit 1
fi
