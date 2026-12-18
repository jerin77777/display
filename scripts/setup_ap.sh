#!/usr/bin/env bash
set -euo pipefail

# Configure Arduino UNO Q as a Wi-Fi Router / Access Point for Wireless HDMI
# Usage: sudo ./scripts/setup_ap.sh [SSID] [PASSWORD] [WIFI_IFACE] [BAND]
#   BAND: bg (2.4 GHz, default) or a (5 GHz, lower latency if hardware supports AP mode)

SSID="${1:-WirelessHDMI}"
PASS="${2:-whdmi1234}"
IFACE="${3:-$(nmcli -t -f DEVICE,TYPE dev | awk -F: '$2=="wifi"{print $1; exit}')}"
BAND="${4:-bg}"
CON_NAME="whdmi-ap"

if [[ -z "${IFACE}" ]]; then
    echo "Error: no Wi-Fi interface found. Pass it as 3rd argument." >&2
    exit 1
fi

echo "Setting up AP '${SSID}' on interface '${IFACE}' (gateway 192.168.50.1/24)..."

# Remove existing profile if present
nmcli con delete "${CON_NAME}" >/dev/null 2>&1 || true

# Create persistent AP with built-in DHCP server (ipv4.method shared)
nmcli con add type wifi ifname "${IFACE}" con-name "${CON_NAME}" \
    autoconnect yes ssid "${SSID}"
nmcli con modify "${CON_NAME}" \
    802-11-wireless.mode ap \
    802-11-wireless.band "${BAND}" \
    wifi-sec.key-mgmt wpa-psk \
    wifi-sec.psk "${PASS}" \
    ipv4.method shared \
    ipv4.addresses 192.168.50.1/24 \
    ipv6.method ignore

if ! nmcli con up "${CON_NAME}"; then
    if [[ "${BAND}" != "bg" ]]; then
        echo "Warning: band '${BAND}' failed to start AP, falling back to 2.4 GHz (bg)..." >&2
        nmcli con modify "${CON_NAME}" 802-11-wireless.band bg
        nmcli con up "${CON_NAME}"
    else
        exit 1
    fi
fi

# Disable Wi-Fi power saving for minimal latency
iw dev "${IFACE}" set power_save off >/dev/null 2>&1 || true

echo "AP '${SSID}' is up. Start the server with: ./whdmi_server"
