#!/bin/sh
# Выставляет часы камеры по часам платы. Запускается детектором в фоне после каждого успешного подключения к камере.
# Использование: ./time_sync.sh ХОСТ ПОЛЬЗОВАТЕЛЬ КЛЮЧ     (запускать из папки программы)
# Точность порядка десятков миллисекунд: сначала открывается ssh-соединение (это медленно), затем ждём границу целой
# секунды и по уже открытому соединению отправляем команду date -s с этой секундой.
HOST="$1"; USER="$2"; KEY="$3"
DIR="$(cd "$(dirname "$0")" && pwd)"
LOG="$DIR/logs/time_sync.log"
mkdir -p "$DIR/logs" "$DIR/ssh"
say() { echo "$(date '+%Y-%m-%d %H:%M:%S.%3N') time_sync: $*" >> "$LOG"; }

case "$KEY" in /*) ;; *) KEY="$DIR/$KEY" ;; esac
if [ ! -r "$KEY" ]; then say "нет ключа $KEY (создайте: ssh-keygen -t ed25519 -N '' -f $KEY и добавьте .pub на камеру)"; exit 1; fi

CTL="/tmp/rknn-ts-$$.sock"
# LogLevel=ERROR: без предупреждения "Permanently added ... to the list of known hosts" в выводе
SSH="ssh -i $KEY -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=5 -o LogLevel=ERROR -o StrictHostKeyChecking=accept-new \
 -o UserKnownHostsFile=$DIR/ssh/known_hosts -o ControlPath=$CTL"

# 1. открыть общее соединение в фоне (рукопожатие ssh на слабой камере занимает время); дальше команды идут по нему быстро
ERR=$($SSH -o ControlMaster=yes -o ControlPersist=20 -fN "$USER@$HOST" 2>&1 </dev/null >/dev/null) || { say "ssh на $USER@$HOST не удался: $ERR"; exit 1; }
OUT=$($SSH -o ControlMaster=no "$USER@$HOST" 'date +%s' 2>/dev/null </dev/null)
case "$OUT" in ''|*[!0-9]*) say "камера вернула не время: '$OUT'"; $SSH -O exit "$USER@$HOST" >/dev/null 2>&1; exit 1;; esac
BOARD_NOW=$(date +%s)
say "до синхронизации: часы камеры $OUT, платы $BOARD_NOW, разница камера-плата $((OUT - BOARD_NOW)) с"

# 2. подождать границу целой секунды (с запасом ~20 мс на отправку) и выставить время камеры на эту секунду
NOW=$(date +%s.%N)
TARGET=$(awk -v n="$NOW" 'BEGIN{printf "%d", int(n)+2}')
WAIT=$(awk -v n="$NOW" -v t="$TARGET" 'BEGIN{w=t-n-0.02; if (w<0) w=0; printf "%.3f", w}')
T=$(date -u -d "@$TARGET" '+%Y-%m-%d %H:%M:%S')
sleep "$WAIT"
RES=$($SSH -o ControlMaster=no "$USER@$HOST" "date -u -s '$T' >/dev/null && date +%s" 2>&1 </dev/null) || { say "date -s на камере не удался: $RES"; $SSH -O exit "$USER@$HOST" >/dev/null 2>&1; exit 1; }
case "$RES" in ''|*[!0-9]*) say "после date -s камера вернула не время: '$RES'"; $SSH -O exit "$USER@$HOST" >/dev/null 2>&1; exit 1;; esac
BOARD_AFTER=$(date +%s)
say "выставлено $T UTC; камера сообщает $RES, плата $BOARD_AFTER, разница $((RES - BOARD_AFTER)) с"
$SSH -O exit "$USER@$HOST" >/dev/null 2>&1
exit 0
