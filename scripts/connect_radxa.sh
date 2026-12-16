#!/usr/bin/env bash
set -euo pipefail

# Connect Radxa client to the Arduino UNO Q Wi-Fi AP (auto-reconnects on boot)
# Usage: sudo ./scripts/connect_radxa.sh [SSID] [PASSWORD] [WIFI_IFACE]

SSID="${1:-WirelessHDMI}"
PASS="${2:-whdmi1234}"
IFACE="${3:-$(nmcli -t -f DEVICE,TYPE dev | awk -F: '$2=="wifi"{print $1; exit}')}"

if [[ -z "${IFACE}" ]]; then
    echo "Error: no Wi-Fi interface found. Pass it as 3rd argument." >&2
    exit 1
fi

echo "Connecting '${IFACE}' to '${SSID}'..."
nmcli dev wifi rescan ifname "${IFACE}" >/dev/null 2>&1 || true
sleep 2
nmcli dev wifi connect "${SSID}" password "${PASS}" ifname "${IFACE}"
nmcli con modify "${SSID}" connection.autoconnect yes >/dev/null 2>&1 || true

# Disable Wi-Fi power saving for minimal latency
iw dev "${IFACE}" set power_save off >/dev/null 2>&1 || true

echo "Connected! Start the client with: ./whdmi_client -F"
