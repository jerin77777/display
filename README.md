# Wireless HDMI over UDP (YUY2 → H.264)

Ultra-low-latency C implementation for streaming an HDMI capture card (`YUY2`/`YUYV`) from an **Arduino UNO Q** (server) to a **Radxa** SBC (client) over Wi-Fi/Ethernet.

## Architecture
- **Capture (`server/v4l2_capture.c`)**: V4L2 `MMAP` triple-buffered capture (`V4L2_PIX_FMT_YUYV`).
- **Color Conversion (`common/yuv_convert.c`)**: ARM64 NEON-accelerated `YUYV → NV12` (for `h264_v4l2m2m`) and `YUYV → I420` (for `libx264`), with scalar fallback.
- **Encode (`server/server.c`)**: Uses hardware `h264_v4l2m2m` (auto-detected) or falls back to `libx264` (`ultrafast`, `zerolatency`, `repeat-headers=1`, zero B-frames).
- **Transport (`common/protocol.h`)**: MTU-safe UDP chunking (1380B payload + 16B header) with zero-stall frame reassembly and keyframe resync on packet loss.
- **Decode & Display (`client/client.c`)**: Low-delay `libavcodec` (`h264_v4l2m2m` or slice-threaded `h264`) rendered via `SDL2` (`IYUV`/`NV12` streaming texture, works on X11, Wayland, or headless `kmsdrm`).

---

## Build

### 1. Server (Arduino UNO Q — Debian Linux)
```bash
sudo apt update
sudo apt install -y build-essential pkg-config libavcodec-dev libavutil-dev v4l-utils
make server
```

### 2. Client (Radxa — Debian/Armbian)
```bash
sudo apt update
sudo apt install -y build-essential pkg-config libavcodec-dev libavutil-dev libswscale-dev libsdl2-dev
make client
```

---

## Run

1. **Verify your HDMI capture card** on the Arduino UNO Q:
   ```bash
   v4l2-ctl --list-devices
   v4l2-ctl -d /dev/video0 --list-formats-ext
   ```
2. **Set up Arduino UNO Q as Wi-Fi Router (AP mode)** (one-time setup):
   ```bash
   chmod +x scripts/setup_ap.sh
   sudo ./scripts/setup_ap.sh WirelessHDMI whdmi1234
   ```
   And connect the **Radxa** to that Wi-Fi network (one-time setup; auto-reconnects on boot):
   ```bash
   chmod +x scripts/connect_radxa.sh
   sudo ./scripts/connect_radxa.sh WirelessHDMI whdmi1234
   ```
3. **Start the server** on the Arduino UNO Q (**no IP needed**; auto-detects the YUYV capture device):
   ```bash
   ./whdmi_server -W 1280 -H 720 -f 30 -b 4000
   ```
   To run the server automatically on startup (`systemd` service with auto-restart):
   ```bash
   chmod +x scripts/install_server_service.sh
   sudo ./scripts/install_server_service.sh -W 1280 -H 720 -f 30 -b 4000
   ```
4. **Start the client** on the Radxa (**no IP needed**):
   ```bash
   # Windowed (X11/Wayland)
   ./whdmi_client

   # Fullscreen without X11/Wayland (direct KMS/DRM)
   SDL_VIDEODRIVER=kmsdrm ./whdmi_client -F
   ```
   To run the client automatically on startup (`systemd` service using `kmsdrm` fullscreen):
   ```bash
   chmod +x scripts/install_client_service.sh
   sudo ./scripts/install_client_service.sh -F
   ```
   *(If your Radxa boots into an X11/Wayland desktop instead of console, `kmsdrm` cannot claim the display while the desktop is running—stop/disable the desktop display manager or launch `./whdmi_client -F` from your desktop's autostart instead.)*
   - The client automatically discovers the server via UDP broadcast (`WHDMI_FLAG_HELLO`) and the server immediately locks onto the client's IP and sends a keyframe.
   - You can still pass `-c <RADXA_IP>` to `whdmi_server` or `-s <SERVER_IP>` to `whdmi_client` if needed on networks that block UDP broadcast.
   - Use `-e x264` or `-e v4l2` on the server to force a specific encoder (default `-e auto` tries `h264_v4l2m2m` first).
   - Use `-d sw` or `-d v4l2` on the client to force a specific decoder.

---

## Wireless USB Touch (Client → Server → PC/Laptop)
1. **On the Arduino UNO Q (server)**, connect its USB-C/OTG port to the PC/laptop and enable the USB HID touchscreen gadget:
   ```bash
   chmod +x scripts/setup_hid_touch.sh
   sudo ./scripts/setup_hid_touch.sh
   ```
2. **On the Radxa (client)**, `whdmi_client` automatically detects the USB touchscreen (`/dev/input/event*`) and forwards touch events over UDP port `5004` to `whdmi_server`, which injects them into `/dev/hidg0` (use `-t /dev/input/eventX` or `-t none` to override).
