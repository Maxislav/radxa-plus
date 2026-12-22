"""Инференс yolov8n.onnx (выход [1, 84, N]) с фильтрацией по классам COCO (по умолчанию все 80).

Запуск:
    python scripts/infer_yolov8n.py image.jpg            # картинка, результат в out.jpg
    python scripts/infer_yolov8n.py 0                    # веб-камера (q — выход)
    python scripts/infer_yolov8n.py video.mp4            # видеофайл (q — выход)
"""
import sys

import cv2
import numpy as np
import onnxruntime as ort

IMGSZ = 480  # должен совпадать с размером, на который экспортирована модель
MODEL_PATH = f"models/yolov8n_{IMGSZ}.onnx"
IOU_THRESHOLD = 0.45
DEFAULT_CONF = 0.35
# class_id -> label: все 80 классов COCO. Чтобы оставить только часть, удалите лишние id из словаря.
COCO_NAMES = [
    "person", "bicycle", "car", "motorcycle", "airplane", "bus", "train", "truck", "boat",
    "traffic light", "fire hydrant", "stop sign", "parking meter", "bench", "bird", "cat", "dog",
    "horse", "sheep", "cow", "elephant", "bear", "zebra", "giraffe", "backpack", "umbrella",
    "handbag", "tie", "suitcase", "frisbee", "skis", "snowboard", "sports ball", "kite",
    "baseball bat", "baseball glove", "skateboard", "surfboard", "tennis racket", "bottle",
    "wine glass", "cup", "fork", "knife", "spoon", "bowl", "banana", "apple", "sandwich", "orange",
    "broccoli", "carrot", "hot dog", "pizza", "donut", "cake", "chair", "couch", "potted plant",
    "bed", "dining table", "toilet", "tv", "laptop", "mouse", "remote", "keyboard", "cell phone",
    "microwave", "oven", "toaster", "sink", "refrigerator", "book", "clock", "vase", "scissors",
    "teddy bear", "hair drier", "toothbrush",
]
TARGET_CLASSES = dict(enumerate(COCO_NAMES))
# индивидуальные пороги; остальные классы используют DEFAULT_CONF
CLASS_CONF = {0: 0.25, 3: 0.25}

_ids = np.array(list(TARGET_CLASSES))
_thr = np.array([CLASS_CONF.get(c, DEFAULT_CONF) for c in _ids], dtype=np.float32)


def letterbox(img):
    h, w = img.shape[:2]
    r = IMGSZ / max(h, w)
    nw, nh = round(w * r), round(h * r)
    resized = cv2.resize(img, (nw, nh), interpolation=cv2.INTER_LINEAR)
    pad_x, pad_y = (IMGSZ - nw) // 2, (IMGSZ - nh) // 2
    canvas = np.full((IMGSZ, IMGSZ, 3), 114, dtype=np.uint8)
    canvas[pad_y:pad_y + nh, pad_x:pad_x + nw] = resized
    return canvas, r, pad_x, pad_y


def detect(session, frame):
    """Возвращает список {class_id, label, confidence, bbox: [x1, y1, x2, y2]}."""
    h, w = frame.shape[:2]
    img, r, pad_x, pad_y = letterbox(frame)
    blob = cv2.cvtColor(img, cv2.COLOR_BGR2RGB).astype(np.float32) / 255.0
    blob = blob.transpose(2, 0, 1)[None]

    out = session.run(None, {session.get_inputs()[0].name: blob})[0]  # [1, 84, N]
    pred = out[0].T                                                    # [N, 84]
    boxes, scores = pred[:, :4], pred[:, 4:][:, _ids]                  # только нужные классы

    best = scores.argmax(1)
    conf = scores[np.arange(len(scores)), best]
    keep = conf >= _thr[best]                                          # порог по классу, до NMS
    if not keep.any():
        return []
    boxes, conf, cls = boxes[keep], conf[keep], _ids[best[keep]]

    # cx,cy,w,h (в пикселях letterbox) -> x1,y1,x2,y2 в координатах исходного кадра
    x1 = (boxes[:, 0] - boxes[:, 2] / 2 - pad_x) / r
    y1 = (boxes[:, 1] - boxes[:, 3] / 2 - pad_y) / r
    x2 = (boxes[:, 0] + boxes[:, 2] / 2 - pad_x) / r
    y2 = (boxes[:, 1] + boxes[:, 3] / 2 - pad_y) / r
    xyxy = np.stack([x1, y1, x2, y2], 1).clip(0, [w, h, w, h])

    # NMS отдельно по каждому классу (смещение боксов на class_id * большое число)
    nms_boxes = xyxy + cls[:, None] * 10000.0
    xywh = np.stack([nms_boxes[:, 0], nms_boxes[:, 1],
                     nms_boxes[:, 2] - nms_boxes[:, 0], nms_boxes[:, 3] - nms_boxes[:, 1]], 1)
    idx = cv2.dnn.NMSBoxes(xywh.tolist(), conf.tolist(), 0.0, IOU_THRESHOLD)

    return [{"class_id": int(cls[i]), "label": TARGET_CLASSES[int(cls[i])],
             "confidence": float(conf[i]), "bbox": [float(v) for v in xyxy[i]]}
            for i in np.array(idx).flatten()]


def draw(frame, objs):
    for o in objs:
        x1, y1, x2, y2 = map(int, o["bbox"])
        cv2.rectangle(frame, (x1, y1), (x2, y2), (0, 255, 0), 2)
        cv2.putText(frame, f'{o["label"]} {o["confidence"]:.2f}', (x1, max(y1 - 5, 12)),
                    cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 1)


def main():
    src = sys.argv[1]
    session = ort.InferenceSession(MODEL_PATH, providers=["CPUExecutionProvider"])

    if src.lower().endswith((".jpg", ".jpeg", ".png", ".bmp")):
        frame = cv2.imread(src)
        objs = detect(session, frame)
        for o in objs:
            print(o)
        draw(frame, objs)
        cv2.imwrite("out.jpg", frame)
        print("saved: out.jpg")
        return

    cap = cv2.VideoCapture(int(src) if src.isdigit() else src)
    while True:
        ok, frame = cap.read()
        if not ok:
            break
        draw(frame, detect(session, frame))
        cv2.imshow("yolov8n", frame)
        if cv2.waitKey(1) & 0xFF == ord("q"):
            break


if __name__ == "__main__":
    main()
