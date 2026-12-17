#!/usr/bin/env bash
set -euo pipefail

# Install and enable whdmi_client as a systemd service that starts on boot (KMS/DRM fullscreen).
# Usage: sudo ./scripts/install_client_service.sh [whdmi_client args...]
# Example: sudo ./scripts/install_client_service.sh -F
# Note: Uses SDL_VIDEODRIVER=kmsdrm (for headless/console boot without X11/Wayland).

if [[ "${EUID}" -ne 0 ]]; then
    echo "Error: run with sudo: sudo $0 $*" >&2
    exit 1
fi

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN_PATH="${REPO_DIR}/whdmi_client"
SERVICE_PATH="/etc/systemd/system/whdmi-client.service"
RUN_USER="${SUDO_USER:-root}"
EXTRA_ARGS="${*:- -F}"

if [[ ! -x "${BIN_PATH}" ]]; then
    echo "Error: ${BIN_PATH} not found or not executable. Run 'make client' first." >&2
    exit 1
fi

cat > "${SERVICE_PATH}" <<EOF
[Unit]
Description=Wireless HDMI UDP Client (whdmi_client)
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User=${RUN_USER}
SupplementaryGroups=video render input
WorkingDirectory=${REPO_DIR}
Environment=SDL_VIDEODRIVER=kmsdrm
ExecStart=${BIN_PATH} ${EXTRA_ARGS# }
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
EOF

systemctl daemon-reload
systemctl enable --now whdmi-client.service

echo "whdmi-client.service installed and started."
echo "Check status with: sudo systemctl status whdmi-client"
echo "View logs with:    journalctl -u whdmi-client -f"
