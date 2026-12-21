#!/bin/bash
# Скачивает arm64-версии GStreamer и зависимостей и распаковывает в ./sysroot/root БЕЗ установки в систему
# (apt-get download + dpkg -x, root не нужен, пакеты хоста не затрагиваются).
# Требуется: источник ports.ubuntu.com для arm64 и `dpkg --add-architecture arm64` (apt update выполнен).
set -e
cd "$(dirname "$0")"
mkdir -p sysroot/debs sysroot/root
PKGS=$(apt-cache depends --recurse --no-recommends --no-suggests --no-conflicts --no-breaks --no-replaces --no-enhances \
        libgstreamer1.0-dev:arm64 libgstreamer-plugins-base1.0-dev:arm64 2>/dev/null \
      | grep -E '^[a-z0-9].*:arm64$' | grep -vE '^(python|libpython|perl|libperl)')
(cd sysroot/debs && apt-get download $PKGS)
for d in sysroot/debs/*.deb; do dpkg -x "$d" sysroot/root; done
ls sysroot/root/usr/lib/aarch64-linux-gnu/pkgconfig/gstreamer-app-1.0.pc
