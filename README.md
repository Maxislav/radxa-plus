# radxa-plus

Object detection (YOLOv8n) on a **Radxa Zero 3E** (Rockchip RK3566, 0.8 TOPS NPU). The board reads an H.264 RTSP stream,
runs YOLOv8n on the NPU through RKNN and sends the detected boxes over UDP in the format expected by
msposd-plus (`osd.c`, port 5001).

> **Status:** the C++ app cross-compiles to an aarch64 binary and the models were verified on the host (ONNX).
> It has **not been run on a board yet**, so NPU speed, INT8 accuracy and the hardware H.264 decoder are untested.

## Example

![YOLOv8n detections on a road video: cars, a person and a motorcycle with boxes, confidence and inference time](docs/example-video.png)

The screenshot comes from the host web UI running on a video file (`scripts/web_yolov8n.py --video`). Each detected
object gets a green box with its COCO class and confidence. The top-left corner shows the number of objects and the
inference time per frame. On the board the same boxes are sent over UDP instead of being drawn.

## How it works

```
RTSP (H.264) -> GStreamer -> 480x270 RGB -> letterbox 480x480 -> YOLOv8n INT8 on NPU -> UDP boxes
```

- Input size is **480x480** (must be a multiple of 32 and identical in the export, the `.rknn` file and the code).
- Inference and post-processing reuse the vendor code from
  [`rknn_model_zoo`](https://github.com/airockchip/rknn_model_zoo) (`examples/yolov8`), which is compiled in, not copied.
- Classes: all 80 COCO classes.

## Repository layout

| Path | Purpose |
|---|---|
| `radxa_detector/` | C++ application for the board (CMake, cross-compile, config, deploy docs) |
| `radxa_detector/config.yml` | Runtime settings in YAML (command-line flags are not used) |
| `radxa_detector/README_RADXA.md` | Copy to the board, permissions, systemd autostart, troubleshooting |
| `scripts/` | Host tools: model export, reference inference, web UI, UDP receiver |
| `CLAUDE.md` | Detailed project notes and commands |

Not in git (see `.gitignore`): virtual environments, third-party clones, models, the arm64 sysroot, test video.

## Configuration

Command-line flags are **not used**. Instead, the app reads all of its settings from a YAML file,
`config.yml`, located next to the binary. Edit the file and restart the app to apply changes.
Passing any argument makes the app print a message and exit with an error.

```yaml
rtsp_url: rtsp://192.168.1.10/stream=1   # H.264 stream
udp_ip: 192.168.1.10                     # receiver of the boxes
udp_port: 5001                           # msposd-plus listens on 5001
model: model/yolov8n_480.rknn
conf: 0.25                               # optional, minimum confidence 0..1
tcp: false                               # optional, RTSP over TCP
verbose: false                           # optional, print every box
```

### Camera credentials

If the camera's RTSP stream needs authentication, put the login and password in a `.env` file next to the binary
(never in `config.yml` or in the URL):

```shell
cp radxa_detector/.env.example .env     # on the board, next to the binary
chmod 600 .env
# RTSP_USER=admin
# RTSP_PASSWORD=your-password
```

`.env` is git-ignored; only `.env.example` is committed. The password is passed to GStreamer as a property (not in the URL),
so special characters need no escaping, and it is never printed. Environment variables `RTSP_USER` / `RTSP_PASSWORD` override the file.

## UDP format

Each datagram is a plain list of 12-byte records with no header; all fields are big-endian `u16`:

| Field | Meaning |
|---|---|
| `x`, `y` | left and top edge, 0..1000 of the frame width / height (1000 = whole frame) |
| `width`, `height` | box size, 1..1000 of the frame width / height (0 or above 1000 makes the receiver drop the whole datagram) |
| `class_id` | COCO class index |
| `confidence` | 0..1000 (per mille) |

Positions and sizes are **fractions of the video frame, 0..1000** (`DETECTION_SCALE` in msposd-plus `osd.c`), so the
detector's resolution does not matter. Frames without detections send nothing;
more than 100 boxes are split into several datagrams of up to 100 records.
Check what is sent with `python scripts/udp_receiver.py 5001`.

## Build (on an x86 Linux host)

Requirements: `cmake`, `pkg-config`, `gcc-aarch64-linux-gnu`, `g++-aarch64-linux-gnu`.

```shell
# 1. third-party repositories (pinned commits are listed in CLAUDE.md)
git clone https://github.com/airockchip/rknn_model_zoo.git
git clone https://github.com/airockchip/ultralytics_yolov8.git third_party_ultralytics_yolov8

# 2. arm64 GStreamer libraries, unpacked locally (nothing is installed system-wide)
radxa_detector/fetch-gst-sysroot.sh

# 3. build; the result is radxa_detector/install/rknn_rtsp_detector/
radxa_detector/build.sh
```

Do not install arm64 packages with `apt install ...:arm64` on the host: apt may remove the system `python3`.
`fetch-gst-sysroot.sh` exists to avoid that. It needs the `arm64` architecture and the `ports.ubuntu.com`
source enabled for `apt-get download`.

The binary needs **glibc >= 2.34** on the board (Debian 12 or newer). Check with `ldd --version`.

## Models

```shell
python3 -m venv .venv && .venv/bin/pip install ultralytics onnx onnxslim onnxruntime opencv-python \
    matplotlib pandas seaborn pyyaml scipy tqdm psutil py-cpuinfo
# board model: RKNN-optimised ONNX (3 output groups per scale) from the airockchip fork, input 480
.venv/bin/python scripts/export_yolov8n_rknn.py 480        # -> models/rknn/480/yolov8n.onnx
# host model: standard Ultralytics ONNX, output [1, 84, N], for the Python tools
.venv/bin/python scripts/export_yolov8n.py 480             # -> models/yolov8n_480.onnx

# convert to RKNN (INT8, rk3566) in a separate environment
python3 -m venv .venv-rknn && .venv-rknn/bin/pip install rknn-toolkit2==2.5.0 "setuptools<81"
cd rknn_model_zoo/examples/yolov8/python
../../../../.venv-rknn/bin/python convert.py ../../../../models/rknn/480/yolov8n.onnx rk3566 i8 \
    ../../../../models/rknn/yolov8n_480.rknn
```

The `.rknn` file cannot run on the host (the RKNN simulator does not load it), so it can only be tested on the board.
`librknnrt.so` 2.5.0 is bundled with the app and matches RKNN-Toolkit2 2.5.0.

## Host tools

```shell
.venv/bin/python scripts/infer_yolov8n.py image.jpg                      # reference inference, writes out.jpg
.venv/bin/python scripts/web_yolov8n.py                                  # web UI with browser webcam, http://localhost:8000
.venv/bin/python scripts/web_yolov8n.py --video clip.mp4 --port 8001     # web UI on a video file (MJPEG stream)
```

## Deploy to the board

See [`radxa_detector/README_RADXA.md`](radxa_detector/README_RADXA.md): what to copy and where, file permissions,
the systemd service for autostart, and a troubleshooting table.

## Notes

- Small or distant objects are detected poorly at 480x480 (for example, a person 25 px wide in a 1280x720 frame).
  A larger input (such as 640x352) detects more but costs NPU time; re-export and re-convert for another size.
- The Radxa Zero 3E has Ethernet only (no Wi-Fi). Connect it to the router with a cable or use a USB Wi-Fi adapter.
