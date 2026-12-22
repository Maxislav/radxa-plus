"""Приёмник рамок от radxa_detector. Разбирает формат msposd-plus (osd.c) и проверяет датаграмму
теми же правилами, что и osd.c: accept_detections_packet().

Формат: N записей по 12 байт, big-endian u16: x, y, width, height, class_id, confidence.
x, y, width, height задаются в долях кадра 0..1000 (1000 = вся ширина или высота), confidence 0..1000. Запуск: python scripts/udp_receiver.py [порт]   (по умолчанию 5001)
"""
import socket
import struct
import sys

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 5001
RECORD = 12
MAX_DATAGRAM = 8192
LABELS = "rknn_model_zoo/examples/yolov8/model/coco_80_labels_list.txt"
try:
    names = open(LABELS).read().split("\n")
except OSError:
    names = []

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("0.0.0.0", PORT))
print(f"слушаю UDP :{PORT}")
while True:
    data, addr = sock.recvfrom(65535)
    if len(data) > MAX_DATAGRAM // RECORD * RECORD or len(data) % RECORD:
        print(f"ОТБРОШЕНО приёмником: длина {len(data)} не кратна {RECORD} или слишком велика")
        continue
    recs = [struct.unpack_from(">6H", data, o) for o in range(0, len(data), RECORD)]
    if any(w == 0 or h == 0 or max(x, y, w, h, conf) > 1000 for x, y, w, h, _, conf in recs):
        print("ОТБРОШЕНО приёмником: нулевой размер рамки или x, y, width, height, confidence больше 1000")
        continue
    out = []
    for x, y, w, h, cls, conf in recs:
        label = names[cls] if cls < len(names) and names[cls] else str(cls)
        out.append(f"{label} {conf / 10:.1f}% x={x / 10:.1f}% y={y / 10:.1f}% w={w / 10:.1f}% h={h / 10:.1f}% кадра")
    print(f"{addr[0]}: {'; '.join(out) if out else '-'}")
