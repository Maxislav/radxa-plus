# Запуск rknn_rtsp_detector на Radxa Zero 3E

Пошаговая инструкция: что скопировать на плату, какие права выдать, как проверить и как добавить в автозапуск.
Сборка на хосте описана в `README.md`. Здесь всё, что делается на плате и при копировании.

Что делает программа: принимает H.264 по RTSP, детектирует объекты YOLOv8n на NPU и шлёт рамки по UDP
(формат msposd-plus, порт приёмника 5001).

## 0. Что должно быть готово на хосте

```shell
cd ~/Projects/my-radxa/radxa_detector
./build.sh     # результат: install/rknn_rtsp_detector/ (бинарник, lib/, model/)
ls install/rknn_rtsp_detector/model    # должны быть coco_80_labels_list.txt и yolov8n_480.rknn
```

Если `yolov8n_480.rknn` нет, положите его в `radxa_detector/model/` (получается из `models/rknn/yolov8n_480.rknn`) и повторите `./build.sh`.

## 1. Проверка платы

Выполняется на плате (по SSH):

```shell
ldd --version | head -1          # нужна glibc >= 2.34 (Debian 12 и новее). На Debian 11 (2.31) бинарник не запустится
uname -m                         # aarch64
ls /dev | grep -iE "rga|mpp_service|dri|dma_heap"      # устройства для RGA, декодера и памяти
sudo dmesg | grep -i rknpu       # драйвер NPU должен быть загружен
sudo cat /sys/kernel/debug/rknpu/version 2>/dev/null     # версия драйвера NPU
```

Если драйвер NPU не виден, обновите ядро/образ Radxa OS до версии с поддержкой RK3566 NPU. Библиотека
`librknnrt.so` в сборке версии 2.5.0; она берётся из каталога `lib/` рядом с бинарником, системная не нужна.
Драйвер NPU должен быть совместим с версией 2.5.0 (если `rknn_init` падает, см. раздел «Проблемы»).

Пакеты GStreamer (плагины для RTSP и H.264):

```shell
sudo apt update
sudo apt install -y gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-libav
gst-inspect-1.0 rtspsrc rtph264depay h264parse | grep -c "Factory Details"    # должно быть 3
gst-inspect-1.0 mppvideodec 2>&1 | head -1    # аппаратный декодер (VPU); если нет, декодируется на CPU (avdec_h264)
```

Аппаратный декодер даёт пакет `gstreamer1.0-rockchip` (есть не во всех образах). Без него программа работает,
но декодирование нагружает CPU.

## 2. Что и куда копировать

Копируется **вся папка** `install/rknn_rtsp_detector/` (бинарник, `config.yml`, `lib/`, `model/`) в `/opt/rknn_rtsp_detector` на плате.
Структура должна сохраниться: бинарник ищет `lib/`, `model/` и `config.yml` рядом с собой (`RUNPATH=$ORIGIN/lib`, при запуске
программа сама переходит в свою папку, так что запускать можно откуда угодно).

С хоста (подставьте пользователя и IP платы). `config.yml` при обновлении **не перезаписывается**, чтобы не потерять настройки платы:

```shell
BOARD=radxa@192.168.1.50
SRC=~/Projects/my-radxa/radxa_detector/install/rknn_rtsp_detector
rsync -av --exclude config.yml $SRC/ $BOARD:/tmp/rknn_rtsp_detector/
scp $SRC/config.yml $BOARD:/tmp/config.yml
ssh -t $BOARD 'sudo mkdir -p /opt/rknn_rtsp_detector && sudo cp -a /tmp/rknn_rtsp_detector/. /opt/rknn_rtsp_detector/ && sudo cp -n /tmp/config.yml /opt/rknn_rtsp_detector/config.yml'
```

`cp -n` кладёт `config.yml` только если его там ещё нет. Если нет `rsync` на хосте или плате, замените первую команду на
`scp -r $SRC/. $BOARD:/tmp/rknn_rtsp_detector/` (лишний `config.yml` в `/tmp` ничему не мешает).

Итоговая раскладка на плате:

```
/opt/rknn_rtsp_detector/
  rknn_rtsp_detector            исполняемый
  config.yml                    настройки (rtsp, udp, модель)
  lib/librknnrt.so, librga.so
  model/coco_80_labels_list.txt
  model/yolov8n_480.rknn
```

## 3. Права

На плате:

```shell
sudo chown -R root:root /opt/rknn_rtsp_detector
sudo chmod 755 /opt/rknn_rtsp_detector /opt/rknn_rtsp_detector/lib /opt/rknn_rtsp_detector/model
sudo chmod 755 /opt/rknn_rtsp_detector/rknn_rtsp_detector
sudo chmod 755 /opt/rknn_rtsp_detector/lib/*.so
sudo chmod 644 /opt/rknn_rtsp_detector/model/* /opt/rknn_rtsp_detector/config.yml
```

Для запуска не от root нужен доступ к устройствам NPU, RGA, VPU и dma_heap. Создайте служебного пользователя
и добавьте в группы `video` и `render`:

```shell
sudo useradd --system --no-create-home --shell /usr/sbin/nologin -G video,render rknn
ls -l /dev/rga /dev/mpp_service /dev/dri/ /dev/dma_heap/ 2>&1     # группы-владельцы устройств
```

Если `useradd` ругается, что группы `render` нет (в некоторых образах её нет), уберите её из `-G video,render` и из
`SupplementaryGroups` в unit (раздел 5). Какие группы реально нужны, показывает вывод `ls -l` выше.

Если у какого-то из устройств другая группа (например `root`), либо добавьте пользователя в неё, либо
правилом udev выдайте группу `video`, либо просто запускайте сервис от root (раздел 5, строки `User`/`Group` убрать).
Если программа от пользователя `rknn` не стартует с ошибками доступа, это первое, что проверять.

### Логин и пароль камеры (.env)

Если RTSP камеры требует авторизации, логин и пароль хранятся в файле `.env` рядом с бинарником, **а не** в `config.yml` и не в URL.
Файл создаётся на плате (в git и в папку `install/` не попадает, туда кладётся только шаблон `.env.example`).
Выполняйте после создания пользователя `rknn` и команд `chown`/`chmod` выше (они сбрасывают владельца файлов):

```shell
sudo cp -n /opt/rknn_rtsp_detector/.env.example /opt/rknn_rtsp_detector/.env
sudo nano /opt/rknn_rtsp_detector/.env        # впишите RTSP_USER и RTSP_PASSWORD
sudo chown rknn:rknn /opt/rknn_rtsp_detector/.env
sudo chmod 600 /opt/rknn_rtsp_detector/.env   # читать может только владелец
```

Формат: `RTSP_USER=admin` и `RTSP_PASSWORD=ваш_пароль`, по строке на значение. Пароль пишется как есть, символы `#`, `@`, `:`, `/`, `%` допустимы
(программа передаёт его в GStreamer отдельным свойством, а не через URL, поэтому кодировать ничего не нужно). Если пароль начинается или
заканчивается пробелом, возьмите его в кавычки. Должны быть заданы оба значения; для камеры без авторизации `.env` не нужен.
Те же имена можно передать переменными окружения (они важнее файла). Если права на `.env` слишком широкие, программа выведет предупреждение.
При обновлении (раздел 6) `.env` не затрагивается, но после повторного `chown -R root:root` выполните последние две команды заново.

## 4. Настройки (config.yml) и проверка вручную

Флаги командной строки **не используются**. Вместо них программа читает все настройки из YAML-файла `config.yml`
рядом с бинарником при старте (после правки перезапустите программу или сервис). Любой переданный аргумент приводит к ошибке.
Файл по умолчанию:

```yaml
rtsp_url: rtsp://192.168.1.10/stream=1     # поток H.264
udp_ip: 192.168.1.10                       # куда слать рамки
udp_port: 5001                             # порт приёмника (msposd-plus: 5001)
model: model/yolov8n_480.rknn
conf: 0.25
tcp: false
verbose: false
```

Править прямо на плате: `sudo nano /opt/rknn_rtsp_detector/config.yml`. Допустимы плоские строки `ключ: значение`, комментарии `#`, значения в кавычках.

| Ключ | Значение |
|---|---|
| `rtsp_url` | адрес потока H.264 (обязательно, начинается с `rtsp://`) |
| `udp_ip`, `udp_port` | куда слать рамки (обязательно). Если приёмник на этой же плате, `udp_ip: 127.0.0.1` |
| `model` | путь к `.rknn` (относительно папки программы), по умолчанию `model/yolov8n_480.rknn` |
| `conf` | минимальная уверенность 0..1, по умолчанию 0.25 (ниже внутреннего порога опустить нельзя) |
| `tcp` | `true`: RTSP по TCP, надёжнее по Wi-Fi; по умолчанию `false` |
| `verbose` | `true`: печатать каждую рамку |

При ошибке в файле программа сообщает, что не так, и завершается (например, `ошибка настроек: udp_port должен быть от 1 до 65535`).
Неизвестные ключи игнорируются с предупреждением.

Сначала убедитесь, что поток читается (с авторизацией подставьте логин и пароль; в истории оболочки они останутся, поэтому очистите её
или используйте тестовую учётку):

```shell
ffprobe -rtsp_transport tcp rtsp://192.168.1.10/stream=1                 # без авторизации, должен показать видео h264
ffprobe -rtsp_transport tcp rtsp://ЛОГИН:ПАРОЛЬ@192.168.1.10/stream=1    # с авторизацией (спецсимволы в пароле кодируются: @ -> %40)
```

Запуск вручную:

```shell
sudo -u rknn /opt/rknn_rtsp_detector/rknn_rtsp_detector
```

Ожидаемо: строка `настройки: rtsp=... udp=...`, строка `авторизация RTSP: пользователь ..., пароль задан` (сам пароль нигде не печатается), затем `подключено к rtsp://...`, а при `verbose: true` строки с классом и размером.
Проверка приёма на другой машине:

```shell
python3 scripts/udp_receiver.py 5001        # из корня проекта, печатает класс, уверенность, положение, размер
# или посмотреть, что пакеты идут:
sudo tcpdump -ni any udp port 5001
```

Остановка: Ctrl+C.

## 5. Автозапуск (systemd)

Сервис не содержит параметров: все настройки в `/opt/rknn_rtsp_detector/config.yml`.

`/etc/systemd/system/rknn-rtsp-detector.service`:

```shell
sudo tee /etc/systemd/system/rknn-rtsp-detector.service >/dev/null <<'EOF'
[Unit]
Description=YOLOv8 RTSP detector (RKNN) to UDP
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User=rknn
Group=rknn
SupplementaryGroups=video render
ExecStart=/opt/rknn_rtsp_detector/rknn_rtsp_detector
Restart=always
RestartSec=3
# библиотека RKNN пишет строку на каждый кадр в stdout; не засоряем журнал, ошибки (stderr) остаются
StandardOutput=null
StandardError=journal

[Install]
WantedBy=multi-user.target
EOF
```

Включить и запустить:

```shell
sudo systemctl daemon-reload
sudo systemctl enable --now rknn-rtsp-detector
```

Управление и логи:

```shell
systemctl status rknn-rtsp-detector
journalctl -u rknn-rtsp-detector -f          # логи (ошибки, переподключения)
sudo nano /opt/rknn_rtsp_detector/config.yml # поменять настройки
sudo systemctl restart rknn-rtsp-detector    # применить (конфиг читается только при старте)
sudo systemctl disable --now rknn-rtsp-detector    # убрать из автозапуска
```

При `StandardOutput=null` сообщения «настройки» и «подключено» в журнал не попадают (они идут в stdout). Чтобы их видеть, замените
на `StandardOutput=journal`, но тогда журнал заполняет строка `rknn_run` от библиотеки на каждый кадр.

Если сервис запускается раньше, чем поднялась сеть или камера, он сам повторит подключение: при обрыве потока программа ждёт 2 с
и подключается заново, а при падении процесса или ошибке в `config.yml` systemd перезапускает его через 3 с.

Для запуска от root уберите из unit строки `User`, `Group` и `SupplementaryGroups`.

## 6. Обновление

Остановить сервис, скопировать новую версию (раздел 2, `config.yml` сохранится), запустить:

```shell
sudo systemctl stop rknn-rtsp-detector
# повторить копирование из раздела 2 и права из раздела 3
sudo systemctl start rknn-rtsp-detector
```

Новая модель: положить `.rknn` в `/opt/rknn_rtsp_detector/model/` и указать её имя в `model:` в `config.yml`, затем перезапустить сервис.

## 7. Проблемы

| Симптом | Причина и что делать |
|---|---|
| `version 'GLIBC_2.34' not found` | glibc платы старее 2.34 (Debian 11). Нужна ОС новее или сборка с более старой toolchain |
| `error while loading shared libraries: librknnrt.so` | `lib/` скопирована не рядом с бинарником или нет прав на чтение; проверить раздел 2 и 3 |
| `rknn_init fail` | драйвер NPU не загружен или версия драйвера не совместима с librknnrt 2.5.0 (`dmesg \| grep -i rknpu`); обновить драйвер/ядро |
| `ошибка авторизации: нужно задать и RTSP_USER, и RTSP_PASSWORD` | в `.env` задано только одно из двух значений |
| `GStreamer: ... Unauthorized` (401) | неверный логин или пароль в `.env`, либо у учётной записи нет доступа к потоку; проверить через `ffprobe` с теми же данными |
| `предупреждение: .env доступен другим пользователям` | выполнить `sudo chmod 600 /opt/rknn_rtsp_detector/.env` |
| `ошибка настроек: ...` | неверный или отсутствующий `config.yml`; читается рядом с бинарником, сообщение называет строку или ключ |
| `Флаги не используются` | программе передали аргументы; уберите их, все настройки в `config.yml` |
| `Load ./model/coco_80_labels_list.txt failed` | нет файла `model/coco_80_labels_list.txt` рядом с бинарником; проверить раздел 2 |
| `нет кадров, переподключение` | адрес потока недоступен или не H.264; проверить `ffprobe`, поставить `tcp: true` в `config.yml`, проверить firewall |
| `GStreamer: ... no element "..."` | не хватает плагина; раздел 1 (`gstreamer1.0-plugins-good/bad/libav`) |
| Высокая загрузка CPU | идёт программное декодирование; поставить `gstreamer1.0-rockchip` (`mppvideodec`) |
| Рамок на приёмнике нет | сначала `verbose: true` (есть ли детекции), затем `tcpdump` на порту 5001, затем `udp_ip` в `config.yml`; msposd-plus отбрасывает датаграммы с нулевым размером рамки и уверенностью выше 1000 |
| Ошибки доступа к `/dev/...` | пользователь `rknn` не в нужной группе; раздел 3, либо запуск от root |

Частоту NPU и CPU при необходимости можно зафиксировать скриптом `rknn_model_zoo/scaling_frequency.sh -c rk3566`
(на плате, от root; для RK3566 поддержка зависит от прошивки, скрипт сообщит, удалось ли выставить).
