"""Экспорт yolov8n.pt (COCO) в ONNX со стандартным выходом [1, 84, N], без NMS.

Запуск (из корня проекта):
    .venv/bin/python scripts/export_yolov8n.py [imgsz]      # по умолчанию 416
Результат: models/yolov8n_<imgsz>.onnx (файлы других размеров не затираются).
"""
import shutil
import sys
from pathlib import Path

from ultralytics import YOLO

IMGSZ = int(sys.argv[1]) if len(sys.argv) > 1 else 416  # кратно 32
OPSET = 12
SIMPLIFY = True
MODELS_DIR = Path(__file__).resolve().parent.parent / "models"

# ultralytics кладёт .onnx рядом с весами; экспортируем из отдельной папки, чтобы не затереть чужой размер
work = MODELS_DIR / f"_work_std_{IMGSZ}"
work.mkdir(parents=True, exist_ok=True)
weights = work / "yolov8n.pt"
if not weights.exists():
    shutil.copy(MODELS_DIR / "yolov8n.pt", weights)

model = YOLO(str(weights))
out = model.export(format="onnx", imgsz=IMGSZ, opset=OPSET, simplify=SIMPLIFY, nms=False)
dst = MODELS_DIR / f"yolov8n_{IMGSZ}.onnx"
shutil.move(out, dst)
print("saved:", dst)
