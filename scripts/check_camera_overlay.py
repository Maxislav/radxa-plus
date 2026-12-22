"""Проверка соответствия координат между детектором и OSD камеры (запускать при кабеле ПК-камера).

Две проверки:
1. Поле зрения: берёт кадры основного потока (stream=0, 1280x720) и подпотока (stream=1, 640x360), на который смотрит
   детектор, и считает сдвиг и масштаб между ними. Если подпоток снят с другим кадрированием, рамки детектора
   окажутся смещены даже при правильной математике.
2. Рисование рамок: отправляет на камеру (UDP 5001) калибровочные рамки с известными долями 0..1000, снимает кадр
   основного потока и измеряет, где msposd их на самом деле нарисовал, в сравнении с ожидаемыми пикселями.

Запуск (логин и пароль RTSP запрашиваются, нигде не сохраняются и не печатаются):
    .venv/bin/python scripts/check_camera_overlay.py [--ip 192.168.1.10] [--port 5001]

Калибровочные рамки намеренно стоят не у верхнего края кадра: там у msposd есть ошибка подписи (см.
docs/msposd-plus-detections-fix.md), которая может уронить OSD.
"""
import argparse
import getpass
import os
import socket
import struct
import sys
import threading
import time
from urllib.parse import quote

import cv2
import numpy as np

os.environ.setdefault("OPENCV_FFMPEG_CAPTURE_OPTIONS", "rtsp_transport;tcp")

# (x, y, w, h, class_id, confidence) в долях 0..1000; confidence >= 700 даёт красную рамку, меньше оранжевую
CALIBRATION_BOXES = [
    (100, 150, 200, 250, 0, 900),   # слева сверху, красная
    (700, 500, 250, 300, 2, 500),   # справа внизу, оранжевая
    (400, 300, 200, 300, 0, 800),   # по центру, красная
]
VIDEO_W, VIDEO_H = 1280, 720  # основной поток, на нём msposd рисует рамки


def open_stream(ip, user, password, n):
    url = f"rtsp://{quote(user, safe='')}:{quote(password, safe='')}@{ip}:554/stream={n}"
    cap = cv2.VideoCapture(url, cv2.CAP_FFMPEG)
    if not cap.isOpened():
        raise SystemExit(f"не удалось открыть stream={n} (адрес, логин, пароль?)")
    return cap


def grab_frames(cap, count, skip=5):
    frames = []
    for i in range(count + skip):
        ok, fr = cap.read()
        if ok and i >= skip:
            frames.append(fr)
    cap.release()
    if not frames:
        raise SystemExit("кадры не получены")
    return frames


def check_fov(ip, user, password):
    print("=== 1. Поле зрения основного потока и подпотока ===")
    main = grab_frames(open_stream(ip, user, password, 0), 1)[-1]
    sub = grab_frames(open_stream(ip, user, password, 1), 1)[-1]
    print(f"stream=0: {main.shape[1]}x{main.shape[0]}, stream=1: {sub.shape[1]}x{sub.shape[0]}")
    sh, sw = sub.shape[:2]
    main_s = cv2.resize(main, (sw, sh), interpolation=cv2.INTER_AREA)
    g1, g2 = (cv2.cvtColor(x, cv2.COLOR_BGR2GRAY) for x in (main_s, sub))
    orb = cv2.ORB_create(1500)
    k1, d1 = orb.detectAndCompute(g1, None)
    k2, d2 = orb.detectAndCompute(g2, None)
    if d1 is not None and d2 is not None and len(k1) > 20 and len(k2) > 20:
        m = sorted(cv2.BFMatcher(cv2.NORM_HAMMING, crossCheck=True).match(d1, d2), key=lambda x: x.distance)[:200]
        if len(m) >= 12:
            src = np.float32([k1[x.queryIdx].pt for x in m]).reshape(-1, 1, 2)
            dst = np.float32([k2[x.trainIdx].pt for x in m]).reshape(-1, 1, 2)
            A, inl = cv2.estimateAffinePartial2D(src, dst, method=cv2.RANSAC, ransacReprojThreshold=3.0)
            if A is not None and inl is not None and int(inl.sum()) >= 10:
                scale = float(np.hypot(A[0, 0], A[1, 0]))
                tx, ty = float(A[0, 2]), float(A[1, 2])
                print(f"по {int(inl.sum())} совпавшим точкам: масштаб подпотока относительно основного x{scale:.3f}, "
                      f"сдвиг {tx:+.1f} px по x ({tx / sw * 100:+.1f}% ширины), {ty:+.1f} px по y ({ty / sh * 100:+.1f}% высоты)")
                if abs(scale - 1) > 0.03 or abs(tx) / sw > 0.02 or abs(ty) / sh > 0.02:
                    print("ВЫВОД: поле зрения подпотока ОТЛИЧАЕТСЯ от основного: рамки детектора будут смещены.")
                else:
                    print("ВЫВОД: поле зрения совпадает (отличие в пределах 2-3%).")
                return
    (dx, dy), resp = cv2.phaseCorrelate(np.float32(g1), np.float32(g2))
    print(f"мало опорных точек, фазовая корреляция: сдвиг {dx:+.1f} px по x, {dy:+.1f} px по y (достоверность {resp:.2f})")


def sender(ip, port, stop):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    packet = b"".join(struct.pack("!6H", *b) for b in CALIBRATION_BOXES)
    while not stop.is_set():
        s.sendto(packet, (ip, port))
        time.sleep(0.04)  # 25 пакетов в секунду: рамка живёт 100 мс


def find_boxes(img):
    b, g, r = [img[..., i].astype(int) for i in range(3)]
    red = (r > 190) & (g < 90) & (b < 90)
    org = (r > 210) & (g > 120) & (g < 200) & (b < 70)
    out = []
    for name, m in (("red", red), ("orange", org)):
        m = cv2.dilate(m.astype(np.uint8) * 255, np.ones((5, 5), np.uint8))
        n, _, st, _ = cv2.connectedComponentsWithStats(m, 8)
        for i in range(1, n):
            x, y, w, h, a = st[i]
            if w >= 40 and h >= 40 and a < 0.6 * w * h:
                out.append((name, x, y, x + w, y + h))
    return out


def check_overlay(ip, port, user, password):
    print("\n=== 2. Куда msposd рисует рамки ===")
    stop = threading.Event()
    th = threading.Thread(target=sender, args=(ip, port, stop), daemon=True)
    th.start()
    time.sleep(1.0)
    frames = grab_frames(open_stream(ip, user, password, 0), 40, skip=10)
    stop.set()
    th.join()
    H, W = frames[0].shape[:2]
    best = max(frames, key=lambda f: len(find_boxes(f)))
    found = find_boxes(best)
    print(f"кадр основного потока {W}x{H}, найдено нарисованных рамок: {len(found)} из {len(CALIBRATION_BOXES)} отправленных")
    if not found:
        print("рамки не найдены: msposd не принимает пакеты (порт 5001?), OSD выключен или рамки живут слишком мало.")
        cv2.imwrite("/tmp/overlay_check.png", best)
        return
    cv2.imwrite("/tmp/overlay_check.png", best)
    print("снимок сохранён: /tmp/overlay_check.png")
    # ожидаемые пиксели по формулам msposd (osd.c, draw_detection_i4)
    for (x, y, w, h, cls, conf) in CALIBRATION_BOXES:
        el, et = x * W // 1000, y * H // 1000
        er, eb = ((x + w) * W - 1) // 1000, ((y + h) * H - 1) // 1000
        color = "red" if conf >= 700 else "orange"
        cand = [f for f in found if f[0] == color]
        if not cand:
            print(f"ожидалась {color} рамка L{el} T{et} R{er} B{eb}: не найдена")
            continue
        n, l, t, r, b = min(cand, key=lambda f: abs(f[1] - el) + abs(f[2] - et))
        print(f"ожидалось L{el:4d} T{et:4d} R{er:4d} B{eb:4d} | нарисовано L{l:4d} T{t:4d} R{r:4d} B{b:4d} | "
              f"отличие dL{l - el:+d} dT{t - et:+d} dR{r - er:+d} dB{b - eb:+d} px ({color})")
    print("Допуск порядка 3-4 px (толщина линий). Систематическое смещение по x или y означает ошибку масштаба или сдвига в msposd.")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ip", default="192.168.1.10")
    ap.add_argument("--port", type=int, default=5001)
    ap.add_argument("--only", choices=("fov", "overlay"), help="выполнить только одну проверку")
    args = ap.parse_args()
    user = os.environ.get("RTSP_USER") or input("RTSP логин: ")
    password = os.environ.get("RTSP_PASSWORD") or getpass.getpass("RTSP пароль: ")
    if args.only != "overlay":
        check_fov(args.ip, user, password)
    if args.only != "fov":
        check_overlay(args.ip, args.port, user, password)


if __name__ == "__main__":
    sys.exit(main())
