#!/usr/bin/env bash
set -euo pipefail

# Install and enable whdmi_server as a systemd service that starts on boot.
# Usage: sudo ./scripts/install_server_service.sh [whdmi_server args...]
# Example: sudo ./scripts/install_server_service.sh -W 1280 -H 720 -f 30 -b 4000

if [[ "${EUID}" -ne 0 ]]; then
    echo "Error: run with sudo: sudo $0 $*" >&2
    exit 1
fi

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN_PATH="${REPO_DIR}/whdmi_server"
SERVICE_PATH="/etc/systemd/system/whdmi-server.service"
RUN_USER="${SUDO_USER:-root}"
EXTRA_ARGS="$*"

if [[ ! -x "${BIN_PATH}" ]]; then
    echo "Error: ${BIN_PATH} not found or not executable. Run 'make server' first." >&2
    exit 1
fi

cat > "${SERVICE_PATH}" <<EOF
[Unit]
Description=Wireless HDMI UDP Server (whdmi_server)
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User=${RUN_USER}
SupplementaryGroups=video
WorkingDirectory=${REPO_DIR}
ExecStartPre=-+${REPO_DIR}/scripts/setup_hid_touch.sh
ExecStart=${BIN_PATH}${EXTRA_ARGS:+ ${EXTRA_ARGS}}
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
EOF

systemctl daemon-reload
systemctl enable --now whdmi-server.service

echo "whdmi-server.service installed and started."
echo "Check status with: sudo systemctl status whdmi-server"
echo "View logs with:    journalctl -u whdmi-server -f"
