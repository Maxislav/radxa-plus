# radxa-plus

Object detection (YOLOv8n) on a **Radxa Zero 3E** (Rockchip RK3566, 0.8 TOPS NPU). The board reads an H.264 RTSP stream,
runs YOLOv8n on the NPU through RKNN and sends the detected boxes over UDP in the format expected by
msposd-plus (`osd.c`, port 5001).

> **Status:** works on a real board with a real camera (Radxa Zero 3E, SSC338Q camera with majestic RTSP and msposd-plus
> OSD). The app runs as a systemd service, reconnects to the camera by itself and keeps a journal. Measured on the board
> (640x360 H.264 sub-stream at 30 fps, hardware decoder `mppvideodec`, INT8 model at 480x480):
>
> | Stage | p50 | p95 |
> |---|---|---|
> | H.264 decode + scale + RGB convert | ~15 ms | ~28 ms |
> | Detection (prepare + NPU + post-processing) | ~27 ms | ~34 ms |
> | Total on the board (decode + frame age + detection + send) | ~44 ms | ~70 ms |
>
> Throughput is ~31-32 frames per second with no latency growth over time. Camera encoding, network and the OSD redraw
> add to this and are not included.

## Example

![YOLOv8n detections on a road video: cars, a person and a motorcycle with boxes, confidence and inference time](docs/example-video.png)

The screenshot comes from the host web UI running on a video file (`scripts/web_yolov8n.py --video`). Each detected
object gets a green box with its COCO class and confidence. The top-left corner shows the number of objects and the
inference time per frame. On the board the same boxes are sent over UDP instead of being drawn.

## How it works

```
RTSP (H.264) -> GStreamer (HW decode, 1-frame leaky queue, scale, RGB) -> 480x270 -> letterbox 480x480
             -> YOLOv8n INT8 on NPU -> UDP boxes
```

The newest frame always wins: a one-frame leaky queue after the decoder and `appsink` with `drop=true` discard stale
frames, so detection never works on a backlog. Scaling runs before the RGB conversion (cheaper) and in 4 threads,
which raised the throughput from ~20 to ~31 fps.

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
reconnect_s: 5                           # pause before reconnecting to the camera, seconds (1..300)
trace_s: 120                             # temporary speed trace after each connection, seconds (0 = off)
time_sync: true                          # set the camera clock from the board clock after each connection (ssh)
log_file: logs/detector.log              # journal with timestamps, rotated at 5 MB
```

More keys (`time_sync_user`, `time_sync_key`, `test_image`) and the details are in
[`radxa_detector/README_RADXA.md`](radxa_detector/README_RADXA.md).

### Journal and speed trace

The app writes `logs/detector.log` next to the binary (connections, errors with the reason, statistics every 5 s). With
`trace_s: 120` it also writes `logs/trace.csv` (one row per frame) and a summary at the end of the window, **or when the
stream drops or the app stops**. The summary starts with the decode and detection lines (p50/p95/p99/max in ms).
`p50` is the median (half of the frames are faster), `p95` means 95% of the frames are faster than that value.
Fetch the logs back to the PC with `scp radxa:/opt/rknn_rtsp_detector/logs/detector.log* logs/` (`logs/` is git-ignored).

### Clock sync

The board and the camera lose their clock on every power-off (no RTC battery, no internet). After each successful camera
connection the app sets the camera clock from the board clock over ssh (accuracy tens of ms), so logs on both sides can
be compared. Setup and details: `radxa_detector/README_RADXA.md`, section 4c. From the PC, `scripts/sync_clocks.sh`
sets both clocks from the PC time.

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
.venv/bin/python scripts/check_camera_overlay.py                         # check the camera: stream FOV and where msposd draws boxes
scripts/sync_clocks.sh                                                   # set the board and camera clocks from the PC time
```

`web_yolov8n.py` also lets you pick a video file from your laptop in the browser (button on the page, `/live`).
`check_camera_overlay.py` asks for the RTSP login and password (never stored) and needs the PC cabled to the camera.

## Deploy to the board

See [`radxa_detector/README_RADXA.md`](radxa_detector/README_RADXA.md): what to copy and where, file permissions,
the systemd service for autostart, and a troubleshooting table.

## Notes

- Small or distant objects are detected poorly at 480x480 (for example, a person 25 px wide in a 1280x720 frame).
  A larger input (such as 640x352) detects more but costs NPU time; re-export and re-convert for another size.
- The Radxa Zero 3E has Ethernet only (no Wi-Fi). Connect it to the router with a cable or use a USB Wi-Fi adapter.
- Lowering the camera sub-stream fps does not reduce latency (measured at 30/25/20/15/10 fps: the board time per frame
  stays ~43-52 ms, boxes just update less often and flicker at 10 fps). Keep 30 fps, 20-25 only to reduce heat/load.
- If boxes seem to lag or drift, check the "frame age" and "dropped" lines of the trace summary first, then run
  `scripts/check_camera_overlay.py` (geometry of the stream and of the OSD) before changing the model or the sizes.
- A known problem is on the msposd-plus side: a box whose top edge is within ~25 px of the frame top can write outside the
  OSD buffer. Fix instructions: [`docs/msposd-plus-detections-fix.md`](docs/msposd-plus-detections-fix.md).
