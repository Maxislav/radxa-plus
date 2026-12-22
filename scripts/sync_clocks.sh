#!/bin/sh
# Выставляет часы платы и камеры по времени ПК. Работает с теми из устройств, которые сейчас доступны по ssh
# (при кабеле ПК-плата это плата radxa, при кабеле ПК-камера это камера camera; записи Host в ~/.ssh/config).
# Часы у обоих устройств сбиваются при каждом выключении (нет батарейки RTC, нет интернета).
# Для платы нужен sudo: пароль спросит ssh. Использование: scripts/sync_clocks.sh
NOW=$(date -u '+%Y-%m-%d %H:%M:%S')
echo "время ПК (UTC): $NOW"
done_any=0
if ssh -o BatchMode=yes -o ConnectTimeout=4 camera true 2>/dev/null; then
    ssh -o BatchMode=yes camera "date -u -s '$NOW' >/dev/null && echo 'камера: '\$(date)" && done_any=1
fi
if ssh -o BatchMode=yes -o ConnectTimeout=4 radxa true 2>/dev/null; then
    ssh -t radxa "sudo date -u -s '$NOW' >/dev/null && echo 'плата: '\$(date)" && done_any=1
fi
[ "$done_any" = 1 ] || { echo "ни камера, ни плата не отвечают по ssh"; exit 1; }
