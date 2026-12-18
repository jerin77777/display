#!/usr/bin/env bash
set -euo pipefail

# Configure Arduino UNO Q USB-C/OTG port as a USB HID Touchscreen (/dev/hidg0)
# so wireless touch events from the Radxa client are injected into the host PC/laptop.
# Usage: sudo ./scripts/setup_hid_touch.sh

if [[ "${EUID}" -ne 0 ]]; then
    echo "Error: run with sudo: sudo $0" >&2
    exit 1
fi

modprobe libcomposite

if ! mountpoint -q /sys/kernel/config; then
    mount -t configfs none /sys/kernel/config
fi

GADGET_DIR="/sys/kernel/config/usb_gadget/whdmi_touch"

if [[ -e /dev/hidg0 && -d "${GADGET_DIR}" ]]; then
    chmod 0666 /dev/hidg0
    echo "USB HID touchscreen already configured at /dev/hidg0."
    exit 0
fi

UDC="$(ls /sys/class/udc 2>/dev/null | head -n1 || true)"
if [[ -z "${UDC}" ]]; then
    echo "Error: no UDC controller found in /sys/class/udc (USB OTG/device mode not active)." >&2
    exit 1
fi

mkdir -p "${GADGET_DIR}"
cd "${GADGET_DIR}"

echo 0x1d6b > idVendor  # Linux Foundation
echo 0x0104 > idProduct # Multifunction Composite Gadget
echo 0x0100 > bcdDevice
echo 0x0200 > bcdUSB

mkdir -p strings/0x409
echo "whdmi-0001"        > strings/0x409/serialnumber
echo "WirelessHDMI"      > strings/0x409/manufacturer
echo "Wireless Touch"    > strings/0x409/product

mkdir -p configs/c.1/strings/0x409
echo "HID Touch" > configs/c.1/strings/0x409/configuration
echo 120         > configs/c.1/MaxPower

mkdir -p functions/hid.usb0
echo 0 > functions/hid.usb0/protocol
echo 0 > functions/hid.usb0/subclass
echo 5 > functions/hid.usb0/report_length

# 5-byte HID Digitizer / Touchscreen descriptor (Tip Switch + 15-bit X/Y 0..32767)
printf '\x05\x0d\x09\x04\xa1\x01\x09\x22\xa1\x02\x09\x42\x15\x00\x25\x01\x75\x01\x95\x01\x81\x02\x75\x07\x95\x01\x81\x03\x05\x01\x09\x30\x15\x00\x26\xff\x7f\x75\x10\x95\x01\x81\x02\x09\x31\x15\x00\x26\xff\x7f\x75\x10\x95\x01\x81\x02\xc0\xc0' \
    > functions/hid.usb0/report_desc

ln -sf functions/hid.usb0 configs/c.1/
echo "${UDC}" > UDC

sleep 0.5
if [[ -e /dev/hidg0 ]]; then
    chmod 0666 /dev/hidg0
    echo "USB HID touchscreen ready at /dev/hidg0 (UDC: ${UDC})."
else
    echo "Warning: UDC bound (${UDC}) but /dev/hidg0 did not appear." >&2
    exit 1
fi
