# rknn_rtsp_detector

Radxa Zero 3E (RK3566): принимает H.264-видео по RTSP, прогоняет кадры 416x234 через YOLOv8n на NPU
и отправляет по UDP рамки (положение, размер, класс, уверенность) в формате msposd-plus. Инференс и постобработка берутся из
`../rknn_model_zoo/examples/yolov8` (файлы zoo не копируются и не меняются).

Развёртывание на плате (копирование, права, автозапуск через systemd): **`README_RADXA.md`**.

## Запуск на плате (из папки install/rknn_rtsp_detector)

Флаги командной строки **не используются**. Вместо них все настройки задаются в YAML-файле `config.yml`
рядом с бинарником (после правки перезапустите программу; любой переданный аргумент приводит к ошибке):

```yaml
rtsp_url: rtsp://192.168.1.10/stream=1
udp_ip: 192.168.1.10
udp_port: 5001
model: model/yolov8n_416.rknn
conf: 0.25      # необязательно
tcp: false      # необязательно
verbose: false  # необязательно
```

```shell
./rknn_rtsp_detector
```

Если RTSP камеры требует авторизации, логин и пароль берутся из файла `.env` рядом с бинарником (`RTSP_USER`, `RTSP_PASSWORD`;
шаблон `.env.example`, настоящий `.env` в git не попадает). В `config.yml` и в URL пароль не пишется.

При старте программа сама переходит в свою папку, поэтому запускать её можно откуда угодно. Шаблон настроек лежит в
`radxa_detector/config.yml` и копируется в `install/` при сборке. Подробности в `README_RADXA.md`.

Кадр приводится к 416x234 (ожидается источник 16:9, иначе картинка растянется), затем letterbox до 416x416.

## Формат UDP (совместим с msposd-plus, `osd.c`)

Датаграмма = N записей по 12 байт без заголовка, все поля big-endian u16:

| Поле | Описание |
|---|---|
| x, y | левый и верхний край рамки, 0..1000 от ширины и высоты кадра (1000 = весь кадр) |
| width, height | размер рамки, 1..1000 от ширины и высоты кадра (0 или больше 1000: приёмник отбросит всю датаграмму) |
| class_id | индекс COCO |
| confidence | уверенность в промилле, 0..1000 |

Координаты и размеры передаются **в долях кадра 0..1000** (`DETECTION_SCALE` в `osd.c`): 1000 соответствует всей ширине или
высоте видео, разрешение детектора значения не имеет. Кадр 416x234 покрывает всё видео. Приёмник msposd-plus слушает порт **5001**. Кадр без детекций ничего не отправляет. Если рамок больше 100,
они делятся на несколько датаграмм по 1200 байт (лимит приёмника 8192 байта).

Приёмник для проверки: `python ../scripts/udp_receiver.py 5001` (правила проверки те же, что в `osd.c`).

## Сборка (кросс-компиляция на x86-хосте)

Зависимости хоста (Ubuntu 24.04): `sudo apt install cmake pkg-config gcc-aarch64-linux-gnu g++-aarch64-linux-gnu`.

arm64-библиотеки GStreamer **не устанавливаются в систему**: `fetch-gst-sysroot.sh` скачивает `.deb` (`apt-get download`) и
распаковывает их (`dpkg -x`) в `sysroot/root`. Root не нужен. Требуется однократно включить архитектуру arm64 в apt
(`dpkg --add-architecture arm64`, источник `ports.ubuntu.com` с `Architectures: arm64`, а основные источники с `Architectures: amd64`).

> Не делайте `apt install libgstreamer1.0-dev:arm64`: apt тянет arm64-python и удаляет системный `python3` и другие
> amd64-пакеты (так уже случилось, см. `recover-host-python.sh`).

```shell
./fetch-gst-sysroot.sh   # один раз, ~110 МБ
./build.sh               # результат: install/rknn_rtsp_detector/
```

Модель `.rknn` положить в `radxa_detector/model/` до сборки (копируется в install) или в `model/` рядом с бинарником после.

## На плате

```shell
sudo apt install gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-libav
# для аппаратного декодера H.264 (VPU): пакет gstreamer1.0-rockchip, если есть в вашем образе
```

Бинарник требует **glibc >= 2.34** (Debian 12 / Ubuntu 22.04 и новее); на Debian 11 (glibc 2.31) не запустится.
Проверка на плате: `ldd --version`.
Версия `librknnrt.so` на плате должна совпадать по major-версии с `rknn_model_zoo/3rdparty/rknpu2`.
