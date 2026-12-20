#!/usr/bin/env bash
# Deploy server/parent-message to /opt/parent-message over SSH and restart the service.
set -euo pipefail

SERVER="${SERVER:-root@180.76.225.4}"
REMOTE_DIR="${REMOTE_DIR:-/opt/parent-message}"
SERVICE_NAME="${SERVICE_NAME:-parent-message}"
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

echo "==> Checking SSH key access to ${SERVER}"
ssh -o BatchMode=yes "$SERVER" "test -d '${REMOTE_DIR}/venv'"

echo "==> Syncing source files to ${REMOTE_DIR}"
tar -C "$SCRIPT_DIR" \
    --exclude='./venv' \
    --exclude='./data' \
    --exclude='./__pycache__' \
    --exclude='*.pyc' \
    -cf - . | ssh -o BatchMode=yes "$SERVER" "mkdir -p '${REMOTE_DIR}' && tar -C '${REMOTE_DIR}' -xf - && chmod +x '${REMOTE_DIR}/deploy.sh' '${REMOTE_DIR}/smoke_test.sh' '${REMOTE_DIR}/ws_check.py'"

echo "==> Installing systemd unit"
scp -o BatchMode=yes -q "$SCRIPT_DIR/parent-message.service" "$SERVER:/etc/systemd/system/${SERVICE_NAME}.service"

echo "==> Enabling and restarting ${SERVICE_NAME}"
ssh -o BatchMode=yes "$SERVER" "systemctl daemon-reload && systemctl enable '${SERVICE_NAME}.service' && systemctl restart '${SERVICE_NAME}.service'"

echo "==> Waiting for health endpoint"
ssh -o BatchMode=yes "$SERVER" 'for _ in $(seq 1 40); do if curl -fsS --max-time 2 http://127.0.0.1:18080/health >/dev/null 2>&1; then echo "healthy"; exit 0; fi; sleep 0.5; done; systemctl status parent-message --no-pager; exit 1'

echo "==> Deploy complete"
