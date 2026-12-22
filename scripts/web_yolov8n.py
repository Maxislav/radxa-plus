"""Веб-интерфейс: YOLOv8n с рамками в браузере.

Камера (по умолчанию): браузер открывает веб-камеру, кадры уходят на сервер, сервер возвращает рамки.
    .venv/bin/python scripts/web_yolov8n.py
    Открыть: http://localhost:8000 (камеру разрешает браузер; работает только с localhost или HTTPS)

Видеофайл: сервер читает файл, рисует рамки и отдаёт браузеру MJPEG-поток (воспроизведение в реальном
времени, если инференс не успевает, кадры пропускаются; в конце файл повторяется).
Со страницы http://localhost:8000/live (в режиме камеры это главная) можно кнопкой выбрать видеофайл с
компьютера: он играет в браузере, на сервер уходят только кадры, рамки рисует страница.
    .venv/bin/python scripts/web_yolov8n.py --video hlam/файл.mp4 [--port 8001]
"""
import argparse
import json
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import Lock

import cv2
import numpy as np
import onnxruntime as ort

import infer_yolov8n as yolo  # детектор из соседнего скрипта

HOST = "0.0.0.0"
PORT = 8000
MODEL_PATH = Path(__file__).resolve().parent.parent / yolo.MODEL_PATH  # модель и IMGSZ берутся из infer_yolov8n.py
JPEG_QUALITY = 0.7  # качество кадра, отправляемого из браузера

session = ort.InferenceSession(str(MODEL_PATH), providers=["CPUExecutionProvider"])
lock = Lock()  # один инференс за раз
VIDEO = None  # путь к видеофайлу, если запущен с --video
STREAM_JPEG_QUALITY = 80
FRAME_WIDTH = 640  # кадры для детекции и видеопотока всегда ровно такой ширины (высота по пропорциям)


def to_frame_width(frame):
    """Приводит кадр к ширине FRAME_WIDTH: уменьшает или увеличивает, пропорции сохраняются."""
    h, w = frame.shape[:2]
    if w == FRAME_WIDTH:
        return frame
    new_h = max(1, round(h * FRAME_WIDTH / w))
    interp = cv2.INTER_AREA if w > FRAME_WIDTH else cv2.INTER_LINEAR
    return cv2.resize(frame, (FRAME_WIDTH, new_h), interpolation=interp)


VIDEO_PAGE = """<!doctype html>
<html lang="ru"><head><meta charset="utf-8"><title>YOLOv8n видео</title>
<style>
  body { margin: 0; background: #111; color: #eee; font: 14px sans-serif; text-align: center; }
  img { width: __FRAME_W__px; max-width: 100vw; height: auto; margin-top: 8px; }
  a { color: #8cf; }
</style></head><body>
<p><a href="/live">Выбрать свой видеофайл или камеру</a></p>
<img src="/stream" alt="поток">
</body></html>
""".replace("__FRAME_W__", str(FRAME_WIDTH))

PAGE = """<!doctype html>
<html lang="ru"><head><meta charset="utf-8"><title>YOLOv8n</title>
<style>
  body { margin: 0; background: #111; color: #eee; font: 14px sans-serif; text-align: center; }
  #wrap { position: relative; display: inline-block; margin-top: 12px; width: __FRAME_W__px; max-width: 100vw; }
  video { display: block; width: 100%; height: auto; }
  canvas { display: block; position: absolute; left: 0; top: 0; width: 100%; height: 100%; pointer-events: none; }
  button { font: inherit; padding: 6px 14px; margin: 0 4px; cursor: pointer; }
  #bar { margin-top: 12px; }
</style></head><body>
<div id="bar">
  <button id="pick">Выбрать видеофайл...</button>
  <button id="cam" hidden>Камера</button>
  <input id="file" type="file" accept="video/*" hidden>
</div>
<div id="wrap"><video id="v" autoplay playsinline muted></video><canvas id="c"></canvas></div>
<p id="s">Запуск камеры...</p>
<script>
const v = document.getElementById('v'), c = document.getElementById('c'), s = document.getElementById('s');
const grab = document.createElement('canvas');
const ctx = c.getContext('2d');
let frames = 0, scale = 1;
const GRAB_W = __FRAME_W__, MIN_INTERVAL = 80;  // ширина отправляемого кадра (всегда ровно такая) и пауза между кадрами (мс)

let fileMode = false, camStream = null;

async function loop() {
  // ждём, пока есть кадр; файл на паузе не отправляем
  if (!v.videoWidth || v.readyState < 2 || (fileMode && (v.paused || v.ended))) {
    setTimeout(loop, 100);
    return;
  }
  scale = GRAB_W / v.videoWidth;  // и уменьшаем, и увеличиваем, чтобы ширина была всегда GRAB_W
  grab.width = Math.round(v.videoWidth * scale); grab.height = Math.round(v.videoHeight * scale);
  grab.getContext('2d').drawImage(v, 0, 0, grab.width, grab.height);
  const blob = await new Promise(r => grab.toBlob(r, 'image/jpeg', __QUALITY__));
  const t0 = performance.now();
  const ac = new AbortController();
  const timer = setTimeout(() => ac.abort(), 5000);  // не даём запросу повиснуть навсегда
  try {
    const res = await fetch('/detect', { method: 'POST', body: blob, signal: ac.signal });
    const objs = await res.json();
    draw(objs);
    frames++;
    s.textContent = 'кадр ' + frames + ': ' + objs.length + ' объектов, ' + Math.round(performance.now() - t0) + ' мс';
  } catch (e) {
    s.textContent = 'Ошибка: ' + e + ' (повтор)';
    await new Promise(r => setTimeout(r, 500));
  }
  clearTimeout(timer);
  setTimeout(loop, Math.max(0, MIN_INTERVAL - (performance.now() - t0)));  // в отличие от requestAnimationFrame, не замирает в фоновой вкладке
}

function draw(objs) {
  // холст имеет размер отправленного кадра (GRAB_W по ширине), рамки от сервера приходят в тех же координатах;
  // на странице и видео, и холст показываются шириной GRAB_W (см. CSS)
  const h = Math.round(v.videoHeight * scale);
  if (c.width !== GRAB_W || c.height !== h) { c.width = GRAB_W; c.height = h; }
  ctx.clearRect(0, 0, c.width, c.height);
  ctx.lineWidth = 2; ctx.font = '16px sans-serif';
  for (const o of objs) {
    const [x1, y1, x2, y2] = o.bbox;
    const text = o.label + ' ' + (o.confidence * 100).toFixed(0) + '%';
    ctx.strokeStyle = '#00ff66'; ctx.strokeRect(x1, y1, x2 - x1, y2 - y1);
    const th = parseInt(ctx.font, 10) + 4, tw = ctx.measureText(text).width + 6;
    ctx.fillStyle = '#00ff66'; ctx.fillRect(x1, Math.max(0, y1 - th), tw, th);
    ctx.fillStyle = '#000'; ctx.fillText(text, x1 + 3, Math.max(th - 4, y1 - 4));
  }
}

const pick = document.getElementById('pick'), cam = document.getElementById('cam'), fileInput = document.getElementById('file');

function clearBoxes() { ctx.clearRect(0, 0, c.width, c.height); frames = 0; }

function startCamera() {
  fileMode = false; cam.hidden = true;
  if (v.src) { URL.revokeObjectURL(v.src); v.removeAttribute('src'); }
  v.controls = false; v.loop = false; v.muted = true;
  clearBoxes();
  s.textContent = 'Запуск камеры...';
  navigator.mediaDevices.getUserMedia({ video: { width: { ideal: 640 }, height: { ideal: 480 }, frameRate: { ideal: 15 } } }).then(stream => {
    camStream = stream;
    v.srcObject = stream;
    v.play();
  }).catch(e => s.textContent = 'Нет доступа к камере: ' + e);
}

function startFile(file) {
  if (camStream) { camStream.getTracks().forEach(t => t.stop()); camStream = null; }
  v.srcObject = null;
  if (v.src) URL.revokeObjectURL(v.src);
  fileMode = true; cam.hidden = false;
  clearBoxes();
  v.src = URL.createObjectURL(file);  // файл не загружается на сервер: играет в браузере, на сервер уходят только кадры
  v.controls = true; v.loop = true;
  v.play();
  s.textContent = 'Файл: ' + file.name;
}

pick.onclick = () => fileInput.click();
cam.onclick = startCamera;
fileInput.onchange = () => { if (fileInput.files[0]) startFile(fileInput.files[0]); fileInput.value = ''; };

startCamera();
loop();
</script></body></html>
""".replace("__QUALITY__", str(JPEG_QUALITY)).replace("__FRAME_W__", str(FRAME_WIDTH))


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"  # keep-alive: одно соединение на много кадров
    disable_nagle_algorithm = True  # без задержки ~40 мс на ответ при keep-alive
    timeout = 30  # закрываем простаивающие соединения, чтобы не копились потоки

    def handle(self):
        # клиент закрыл вкладку или оборвал запрос по таймауту — это не ошибка сервера
        try:
            super().handle()
        except (ConnectionError, TimeoutError):
            pass

    def _send(self, code, body, ctype):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/":
            page = VIDEO_PAGE if VIDEO else PAGE
            self._send(200, page.encode(), "text/html; charset=utf-8")
        elif self.path == "/live":  # страница с камерой и выбором файла (доступна и при запуске с --video)
            self._send(200, PAGE.encode(), "text/html; charset=utf-8")
        elif self.path == "/stream" and VIDEO:
            self._stream_video()
        else:
            self._send(404, b"not found", "text/plain")

    def _stream_video(self):
        """MJPEG: читает VIDEO, запускает детекцию, рисует рамки. Скорость привязана к времени видео."""
        cap = cv2.VideoCapture(VIDEO)
        if not cap.isOpened():
            return self._send(500, b"cannot open video", "text/plain")
        fps = cap.get(cv2.CAP_PROP_FPS) or 30.0
        self.send_response(200)
        self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=frame")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "close")
        self.end_headers()
        self.close_connection = True

        start, index, det_ms = time.time(), 0, 0.0
        try:
            while True:
                ahead = index / fps - (time.time() - start)  # опережаем реальное время: ждём
                if ahead > 0:
                    time.sleep(ahead)
                due = int((time.time() - start) * fps)  # номер кадра, который должен быть показан сейчас
                ok = True
                while index < due and ok:               # пропускаем кадры, если не успеваем
                    ok = cap.grab()
                    index += 1
                ok, frame = cap.read()
                index += 1
                if not ok:                               # конец файла: начинаем сначала
                    cap.set(cv2.CAP_PROP_POS_FRAMES, 0)
                    start, index = time.time(), 0
                    continue

                frame = to_frame_width(frame)  # детекция и поток всегда шириной FRAME_WIDTH
                t0 = time.time()
                with lock:
                    objs = yolo.detect(session, frame)
                det_ms = (time.time() - t0) * 1000
                yolo.draw(frame, objs)
                cv2.putText(frame, f"{len(objs)} obj  {det_ms:.0f} ms", (10, 25),
                            cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 255), 2)

                ok, jpg = cv2.imencode(".jpg", frame, [cv2.IMWRITE_JPEG_QUALITY, STREAM_JPEG_QUALITY])
                if not ok:
                    continue
                data = jpg.tobytes()
                self.wfile.write(b"--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n\r\n" % len(data))
                self.wfile.write(data)
                self.wfile.write(b"\r\n")
        finally:
            cap.release()

    def do_POST(self):
        if self.path != "/detect":
            return self._send(404, b"not found", "text/plain")
        data = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        frame = cv2.imdecode(np.frombuffer(data, np.uint8), cv2.IMREAD_COLOR)
        if frame is None:
            return self._send(400, b"bad image", "text/plain")
        frame = to_frame_width(frame)  # рамки возвращаются в координатах кадра шириной FRAME_WIDTH (страница уже шлёт такой)
        t0 = time.time()
        with lock:  # время ожидания лока + инференса
            objs = yolo.detect(session, frame)
        if time.time() - t0 > 1:
            print(f"медленный кадр: {time.time() - t0:.1f} с")
        self._send(200, json.dumps(objs).encode(), "application/json")

    def log_message(self, *args):  # без лога на каждый кадр
        pass


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="YOLOv8n веб-интерфейс")
    ap.add_argument("--video", help="видеофайл вместо веб-камеры")
    ap.add_argument("--port", type=int, default=PORT)
    args = ap.parse_args()
    if args.video:
        if not Path(args.video).is_file():
            raise SystemExit(f"файл не найден: {args.video}")
        VIDEO = args.video
    print(f"http://localhost:{args.port}" + (f"  (видео: {VIDEO})" if VIDEO else ""))
    ThreadingHTTPServer.daemon_threads = True
    ThreadingHTTPServer((HOST, args.port), Handler).serve_forever()
