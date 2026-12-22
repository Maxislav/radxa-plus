"""Экспорт yolov8n.pt в ONNX для RKNN (форк airockchip: 3 группы выходов, без DFL), вход IMGSZxIMGSZ (по умолчанию 480).

Запуск (из корня проекта):
    .venv/bin/python scripts/export_yolov8n_rknn.py [imgsz]      # по умолчанию 480, кратно 32
Результат: models/rknn/<imgsz>/yolov8n.onnx (не затирает другие размеры и models/yolov8n_*.onnx с выходом [1, 84, N]).
Дальше (в .venv-rknn): rknn_model_zoo/examples/yolov8/python/convert.py models/rknn/<imgsz>/yolov8n.onnx rk3566 i8 models/rknn/yolov8n_<imgsz>.rknn
"""
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "third_party_ultralytics_yolov8"))  # форк должен перекрыть установленный ultralytics

import functools  # noqa: E402

import torch  # noqa: E402

# Форк вызывает torch.onnx.export(opset_version=12); в новом torch по умолчанию dynamo-экспортёр (opset >= 18).
# Принудительно используем классический TorchScript-экспортёр, форк при этом не правим.
torch.onnx.export = functools.partial(torch.onnx.export, dynamo=False)

from ultralytics import YOLO  # noqa: E402

IMGSZ = int(sys.argv[1]) if len(sys.argv) > 1 else 480

# экспорт кладёт .onnx рядом с весами, поэтому каждый размер экспортируем из своей папки
WORK = ROOT / "models" / "rknn" / str(IMGSZ)
WORK.mkdir(parents=True, exist_ok=True)
WEIGHTS = WORK / "yolov8n.pt"
if not WEIGHTS.exists():
    shutil.copy(ROOT / "models" / "yolov8n.pt", WEIGHTS)

model = YOLO(str(WEIGHTS))
print("ultralytics из:", sys.modules["ultralytics"].__file__)
print("saved:", model.export(format="rknn", imgsz=IMGSZ))
