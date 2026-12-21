#!/bin/bash
# Кросс-сборка для Radxa Zero 3E. Результат: install/rknn_rtsp_detector/
# Использование: ./build.sh [-DRADXA_GST_ROOT=/path] [-DRKNN_ZOO_DIR=/path]
set -e
cd "$(dirname "$0")"
BUILD_DIR=build
INSTALL_DIR=$PWD/install/rknn_rtsp_detector

cmake -S . -B "$BUILD_DIR" \
    -DCMAKE_TOOLCHAIN_FILE=$PWD/toolchain-aarch64.cmake \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$INSTALL_DIR" \
    "$@"
cmake --build "$BUILD_DIR" -j"$(nproc)"
cmake --install "$BUILD_DIR"
echo "Готово: $INSTALL_DIR"
