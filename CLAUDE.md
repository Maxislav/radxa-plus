# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Состояние проекта

Репозиторий только создан: исходного кода, сборки и тестов пока нет (есть лишь пустая `.codemie/`). Когда появятся код и команды сборки/запуска/тестов, добавьте их сюда. Не считайте описанное ниже реализованным.

## Цель

Распознавание объектов на видео с камеры с помощью моделей YOLO. Код работает на мини-компьютере **Radxa Zero 3E**. Общаться с пользователем нужно по-русски.

## Целевая платформа

- Radxa Zero 3E построен на SoC Rockchip RK3566 (4× Cortex-A55, ARM64) с NPU на 0.8 TOPS. Мощности CPU мало, поэтому инференс YOLO нужно проводить на NPU через RKNN.
- Разработка идёт в WSL2 на x86_64, а выполнение происходит на ARM64-плате. Учитывайте это при выборе зависимостей: колёса и пакеты должны существовать для aarch64.
- Типичный путь для NPU: обучить или взять модель YOLO, экспортировать её в ONNX, затем конвертировать в `.rknn` через RKNN-Toolkit2 (запускается на x86 хосте) и выполнять на плате через RKNN-Toolkit-Lite2 или C API `librknnrt`. Подтвердите выбранный путь, когда он будет реализован, и обновите этот раздел.
- Квантование (INT8) обычно необходимо для приемлемой скорости на RK3566. Версии YOLO и операции, поддерживаемые RKNN, ограничены, поэтому проверяйте совместимость модели до того, как строить на ней пайплайн.

## Выбранная модель: YOLOv8

Пользователь работает с **YOLOv8**. За основу взят клон `rknn_model_zoo/` (github.com/airockchip/rknn_model_zoo, `--depth 1`), пример находится в `rknn_model_zoo/examples/yolov8/`. Это сторонний код, свои изменения лучше держать вне него.

- Модель в примере оптимизирована под RKNN и отличается от официальной YOLOv8: выход разбит на 3 группы (box `[1,64,H,W]`, классы `[1,80,H,W]`, сумма `[1,1,H,W]`). Официальный `.onnx` из Ultralytics подставлять нельзя, постобработка не сойдётся. Экспортировать надо через форк https://github.com/airockchip/ultralytics_yolov8 или скачать готовые `yolov8n/s/m.onnx`.
- Для Radxa Zero 3E целевая платформа в скриптах: `rk3566` для `convert.py` и `--target`, `rk356x` для `build-linux.sh`. Архитектура платы: `aarch64`.

Команды (из `rknn_model_zoo/examples/yolov8/`):

```shell
# скачать готовые ONNX-модели
cd model && ./download_model.sh

# конвертация ONNX -> RKNN (на x86 хосте, нужен RKNN-Toolkit2);
# dtype: i8/u8 (квантование, по умолчанию i8) или fp; результат по умолчанию model/yolov8.rknn
cd python && python convert.py ../model/yolov8n.onnx rk3566 [i8|u8|fp] [out.rknn]

# Python-демо (--img_show показывает результат)
python yolov8.py --model_path ../model/yolov8n.onnx --img_show                 # ONNX/PT на хосте
python yolov8.py --model_path ../model/yolov8.rknn --target rk3566 --img_show  # RKNN на плате
```

C++ демо для Linux (из корня `rknn_model_zoo/`, нужна кросс-компиляция по `docs/Compilation_Environment_Setup_Guide.md`):

```shell
./build-linux.sh -t rk356x -a aarch64 -d yolov8
# результат: install/rk356x_linux_aarch64/rknn_yolov8_demo/
# запуск на плате: export LD_LIBRARY_PATH=./lib && ./rknn_yolov8_demo model/yolov8.rknn model/bus.jpg  (создаёт out.png)
```

Калибровочные данные для квантования перечислены в `examples/yolov8/model/dataset.txt`, метки COCO в `coco_80_labels_list.txt`. В C++ части для RK356x используется `cpp/rknpu2/yolov8.cc`.

## Собственные скрипты (хост, Python)

Окружение: `.venv` в корне (torch CPU, ultralytics, onnxruntime, opencv). Запуск через `.venv/bin/python`.

- `scripts/export_yolov8n.py [imgsz]` экспортирует `models/yolov8n_<imgsz>.onnx` (по умолчанию 480; 320 тоже лежит как `yolov8n_320.onnx`, `yolov8n_416.onnx`; opset=12, без NMS, выход `[1, 84, N]`). Это стандартный формат Ultralytics, он **несовместим** с постобработкой из `rknn_model_zoo/examples/yolov8` (там 3 группы выходов).
- `scripts/infer_yolov8n.py <картинка|индекс камеры|видео>` — референсный инференс через onnxruntime с фильтрацией классов (`TARGET_CLASSES`, по умолчанию все 80 классов COCO), порогами по классам (`CLASS_CONF`) и NMS. Проверен на `bus.jpg` (bus + 4 person). Служит эталоном для порта постобработки на C++.
- `scripts/web_yolov8n.py` — веб-интерфейс на `http://localhost:8000`: камеру открывает браузер, кадры ровно 640 px по ширине (`FRAME_WIDTH`, высота по пропорциям, меньшие кадры увеличиваются; ~12 к/с) уходят POST-ом на `/detect`, сервер использует `detect()` из `infer_yolov8n.py` и возвращает JSON, рамки рисует страница. Камера работает только на `localhost`/HTTPS. Браузер на стороне Windows надёжнее, чем внутри WSLg. На странице видео и рамки в обоих режимах показываются шириной 640 px (CSS `width: 640px`).
  Режим `--video <файл> [--port N]`: сервер сам читает видео, приводит кадр к ширине 640, запускает детекцию, рисует рамки и отдаёт MJPEG (`/stream`) в реальном времени (лишние кадры пропускаются, в конце файл повторяется). Пример: `.venv/bin/python scripts/web_yolov8n.py --video hlam/0033_record_2024-08-25_19-08-31.mp4 --port 8001` (порт 8000 может быть занят сервером для камеры). Тестовое FPV-видео лежит в `hlam/`; на нём мелкие объекты на входе 320 в основном не находятся, это ограничение модели, а не ошибка кода.

## Открытые решения

Язык выбран: **преимущественно C++** (инференс и работа с камерой на плате). Python остаётся только для конвертации ONNX -> RKNN, потому что RKNN-Toolkit2 доступен только на Python. За основу C++ кода брать `examples/yolov8/cpp/` (для RK3566 это `cpp/rknpu2/yolov8.cc`).

Камера и вывод выбраны и работают: IP-камера SigmaStar SSC338Q (сенсор IMX415, Buildroot, `majestic` отдаёт RTSP, `msposd` рисует OSD) по Ethernet, результаты уходят по UDP на `msposd` этой же камеры (порт 5001). Остальное уточняйте у пользователя перед реализацией.

## radxa_detector/ (C++ для платы)

Детектор RTSP (H.264) -> YOLOv8 на NPU -> UDP; описание, формат пакета, сборка и запуск в `radxa_detector/README.md`. Собирается кросс-компиляцией `radxa_detector/build.sh` (toolchain `aarch64-linux-gnu`, GStreamer arm64). Код инференса и постобработки подключается прямо из `rknn_model_zoo/examples/yolov8/cpp` через CMake (zoo не менять). Модель для платы: экспорт 320 через форк `airockchip/ultralytics_yolov8` + `convert.py ... rk3566`; наш `models/yolov8n.onnx` ([1,84,N]) для платы не подходит. UDP-формат совместим с приёмником соседнего репозитория `~/Projects/msposd-plus` (`osd.c`, `accept_detections_packet`, порт 5001): записи по 12 байт big-endian u16 `x,y,w,h,class_id,confidence`; x,y,w,h в долях кадра 0..1000 (1000 = вся ширина/высота; формат уточнён по рабочей копии `osd.c` и `documentation/detections-udp.md`, правки в соседнем репозитории не закоммичены), confidence 0..1000; приёмник отбрасывает всю датаграмму при w или h равных 0, при x,y,w,h больше 1000 и при confidence больше 1000. Проверка: `scripts/udp_receiver.py`.

Модель для платы: `.venv/bin/python scripts/export_yolov8n_rknn.py` `[imgsz]` (по умолчанию 480) даёт `models/rknn/<imgsz>/yolov8n.onnx` (вход 480, 9 выходов: 64/80/1 на сетках 60/30/15; для 416 это 52/26/13, для 320 это 40/20/10) через форк `third_party_ultralytics_yolov8/` (клон airockchip, не править; скрипт подменяет `torch.onnx.export` на `dynamo=False`, иначе новый torch ломает opset 12). Затем конвертация в `.rknn` (раздел ниже).

Конвертация выполнена в отдельном окружении `.venv-rknn` (rknn-toolkit2 2.5.0 с PyPI, `setuptools<81`; версия совпадает с `librknnrt` 2.5.0 из zoo): `cd rknn_model_zoo/examples/yolov8/python && ../../../../.venv-rknn/bin/python convert.py ../../../../models/rknn/480/yolov8n.onnx rk3566 i8 ../../../../models/rknn/yolov8n_480.rknn` -> `models/rknn/yolov8n_480.rknn` (INT8, 4.4 МБ; прежние `yolov8n_320.rknn` и `yolov8n_416.rknn` сохранены в `models/rknn/`). Запустить `.rknn` на хосте нельзя (симулятор не поддерживает `load_rknn`), проверять только на плате. Python-демо zoo зашивает `IMG_SIZE=(640,640)`, для 480 (и любого другого размера) нужна копия с изменённой константой.

Сборка `radxa_detector` проверена: `./fetch-gst-sysroot.sh` (один раз, arm64-библиотеки в `sysroot/root` без установки в систему) и `./build.sh` дают ARM aarch64 бинарник в `install/rknn_rtsp_detector/` (требует glibc >= 2.34 на плате). Не ставить arm64-пакеты через `apt install ...:arm64`: apt удаляет системный amd64 python3 (инцидент 2026-12-21, восстановлено локальным скриптом, в git он не входит). Не использовать `atoi/atof/strtol` в коде для платы (при glibc хоста 2.38+ тянут `GLIBC_2.38`).

Развёртывание на плате (что копировать, права, systemd-автозапуск, проблемы): `radxa_detector/README_RADXA.md`.

**Рабочий размер входа сейчас 480x480** (кадр с RTSP на плате 480x270, `FRAME_W/FRAME_H` в `radxa_detector/src/main.cc`; `IMGSZ` в `scripts/infer_yolov8n.py`; модель на плате `model/yolov8n_480.rknn`). Размер должен быть кратен 32 и совпадать в экспорте, `.rknn`, `IMGSZ` и `FRAME_*`. На видео `hlam/` (FPV, мелкие объекты) 416 находил чуть больше, чем 320: кадров с детекциями 29 против 26 из 191, person 12 против 4. Скорость на плате измерена (см. ниже раздел «Состояние на плате»).

**Настройки `radxa_detector` берутся из `config.yml`, флагов нет** (rtsp_url, udp_ip, udp_port, model, conf, tcp, verbose, reconnect_s, trace_s, time_sync, time_sync_user, time_sync_key, test_image, log_file). Файл лежит рядом с бинарником, при старте программа делает `chdir` в свою папку. Разбор YAML свой (`src/config.cc`, плоские `ключ: значение`, без зависимостей). Текущие значения: `rtsp://192.168.1.10/stream=1`, UDP `192.168.1.10:5001`. При обновлении на плате не затирать `config.yml` (см. `README_RADXA.md`). Не писать в `bash -c`/heredoc длинные тексты со строкой `EOF` внутри: терминатор обрывает heredoc.

## Восстановление после клонирования репозитория

В git не входят окружения, сторонние клоны, модели, sysroot и видео (см. `.gitignore`). Чтобы восстановить рабочее состояние:

```shell
# сторонние репозитории на проверенных коммитах
git clone https://github.com/airockchip/rknn_model_zoo.git rknn_model_zoo
git -C rknn_model_zoo checkout 837db8e992815ff8647eadb709f07067f4bc3a71
git clone https://github.com/airockchip/ultralytics_yolov8.git third_party_ultralytics_yolov8
git -C third_party_ultralytics_yolov8 checkout 4674fe6e003dfbc5f2250d3b39dd31faaf7a9877

# окружение хоста: torch (CPU), ultralytics, onnx, onnxslim, onnxruntime, opencv, matplotlib, pandas, seaborn, pyyaml, scipy, tqdm, psutil, py-cpuinfo
python3 -m venv .venv
# окружение RKNN: rknn-toolkit2==2.5.0 и setuptools<81
python3 -m venv .venv-rknn

# веса и модели (yolov8n.pt скачивается ultralytics в models/), затем экспорт и конвертация (команды выше)
# sysroot для кросс-сборки и сама сборка
radxa_detector/fetch-gst-sysroot.sh && radxa_detector/build.sh
```

Тестовое видео (`hlam/`) в репозиторий не входит.

**Авторизация RTSP:** логин и пароль в `.env` рядом с бинарником (`RTSP_USER`, `RTSP_PASSWORD`), шаблон `radxa_detector/.env.example`. `.env` в `.gitignore`, никогда не коммитить и не печатать пароль. Код: `LoadCredentials` в `src/config.cc` (переменные окружения важнее файла, `#` в пароле допустим, предупреждение при правах шире 600); пароль передаётся в `rtspsrc` свойствами `user-id`/`user-pw` в `src/rtsp_source.cc`, а не в URL. На плате: `chown rknn:rknn` и `chmod 600` (см. `README_RADXA.md`).

## Состояние на плате (проверено на реальной камере)

- **Развёртывание:** `/opt/rknn_rtsp_detector` на плате (`ssh radxa`, пользователь `radxa`, `192.168.1.20`, ключи без пароля; запись `Host radxa` и `Host camera` в `~/.ssh/config`, ключ камеры `~/.ssh/id_ed25519_camera2`). Служба `rknn-rtsp-detector` (файл `radxa_detector/rknn-rtsp-detector.service`, запуск от `radxa`, без пользователя `rknn`) стартует при загрузке и сама переподключается к камере каждые `reconnect_s` с. Установка и перезапуск требуют `sudo` (пароль знает только пользователь: `! ssh -t radxa 'sudo ...'`). Обновление бинарника без остановки: `scp` во временное имя и `mv` поверх; новая версия подхватится после перезапуска службы или перезагрузки.
- **Сеть:** кабель можно подключить только парой (ПК-плата, ПК-камера, плата-камера); итог автономный режим плата-камера. Камера `192.168.1.10`, плата `192.168.1.20`, ПК `192.168.1.30` (адаптер `Ethernet 4`, без шлюза; интернет остаётся по Wi-Fi). Из WSL2 (NAT) плата и камера видны, а в обратную сторону нет: для тестов с потоком с ПК использовался обратный ssh-туннель (`ssh -R 127.0.0.1:8554:127.0.0.1:8554 radxa`).
- **Камера:** RTSP `rtsp://192.168.1.10/stream=0` (1280x720, основной, на нём `msposd` рисует рамки) и `stream=1` (640x360 H.264 Main, 30 к/с, на него смотрит детектор). Нужна авторизация (логин и пароль в `.env` на плате). `/etc/majestic.yaml`: `video0` 1280x720 4000 кбит/с, `video1` 640x360. Смена настроек `majestic` перезапускает все потоки, в том числе FPV. Часы камеры и платы сбиваются при каждом выключении (нет RTC, нет интернета).
- **Скорость (измерено, p50/p95):** декодирование H.264 + масштаб + RGB 15/28 мс (аппаратный `mppvideodec`), распознавание на NPU 27/34 мс (INT8, 480x480), сумма на плате 44/70 мс, обработка ~31-32 к/с без роста задержки. Снижение fps потока задержку не уменьшает (замер 30/25/20/15/10), держать 30.
- **Что дало свежесть кадров:** очередь на один кадр с `leaky=downstream` после декодера, `appsink max-buffers=1 drop=true`, масштабирование до конвертации в RGB и в 4 потока (20 -> ~31 к/с). До этого рамки отставали или смещались: детектор работал на устаревших кадрах. Геометрия проверена (подпоток и основной поток совпадают по полю зрения, `msposd` рисует рамки с ошибкой не больше толщины линии, пересчёт на плате совпадает с ONNX в пределах 1-2 px).
- **Журнал и трассировка:** `logs/detector.log` (метки времени, ротация 5 МБ), временная трассировка `trace_s` (`logs/trace.csv` и сводка при окончании окна, обрыве потока или остановке; строки `ДЕКОДИРОВАНИЕ` и `РАСПОЗНАВАНИЕ` p50/p95/p99/макс). Забрать на ПК: `scp radxa:/opt/rknn_rtsp_detector/logs/detector.log* logs/` (`logs/` в `.gitignore`). Подробности и чтение сводки: `radxa_detector/README_RADXA.md`, разделы 4a-4c.
- **Синхронизация времени:** после каждого успешного подключения `time_sync.sh` по ssh выставляет часы камеры по часам платы (ключ платы `/opt/rknn_rtsp_detector/ssh/id_ed25519`, публичная часть добавлена в `/etc/dropbear/authorized_keys` камеры). С ПК: `scripts/sync_clocks.sh` (часы платы и камеры по времени ПК).
- **Инструменты:** `scripts/check_camera_overlay.py` (при кабеле ПК-камера: поле зрения подпотока и основного, куда `msposd` рисует калибровочные рамки), режим `test_image` в `config.yml` (проверка координат и скорости NPU на картинке 480x270 без камеры).
- **Известная ошибка соседнего репозитория:** `msposd-plus` (`osd.c:1203`, `bmp/bitmap.c:902`) пишет за пределы буфера OSD, если верх рамки в верхних ~25 px кадра; инструкция исправления в `docs/msposd-plus-detections-fix.md`. Правки в `msposd-plus` без запроса пользователя не вносить.
- **Осторожно:** не запускать MediaMTX и подобные серверы из корня репозитория (они создают `auto.crt` и `auto.key`); не использовать `pkill -f` с шаблоном, который содержится в самой команде (убивает оболочку, код 144), точные имена через `pgrep -x`.
