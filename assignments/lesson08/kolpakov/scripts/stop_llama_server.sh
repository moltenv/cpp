#!/usr/bin/env bash
# Останавливает llama-server, запущенный scripts/start_llama_server.sh.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
PID_FILE="$PROJECT_ROOT/.llama_server.pid"

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    echo "Использование: scripts/stop_llama_server.sh"
    exit 0
fi
if [ "$#" -gt 0 ]; then
    echo "Ошибка: неизвестный аргумент: $1" >&2
    exit 1
fi

if [ ! -f "$PID_FILE" ]; then
    echo "PID-файл $PID_FILE не найден: сервер не запущен этим скриптом."
    exit 0
fi

pid="$(cat "$PID_FILE" 2>/dev/null || true)"
if [ -z "$pid" ] || ! kill -0 "$pid" 2>/dev/null; then
    echo "Процесс ${pid:-<пусто>} уже не запущен. Удаляю устаревший PID-файл."
    rm -f "$PID_FILE"
    exit 0
fi

# Убеждаемся, что это действительно llama-server, а не переиспользованный PID.
if [ -r "/proc/$pid/cmdline" ] && ! tr '\0' ' ' < "/proc/$pid/cmdline" | grep -q 'llama-server'; then
    echo "Ошибка: PID $pid не похож на llama-server; не убиваю его. Удалите $PID_FILE вручную." >&2
    exit 1
fi

kill -TERM "$pid" 2>/dev/null || true
for _ in $(seq 1 50); do
    if ! kill -0 "$pid" 2>/dev/null; then
        rm -f "$PID_FILE"
        echo "llama-server (PID $pid) остановлен."
        exit 0
    fi
    sleep 0.2
done

echo "Процесс $pid не завершился по SIGTERM, отправляю SIGKILL." >&2
kill -KILL "$pid" 2>/dev/null || true
sleep 0.2
rm -f "$PID_FILE"
if kill -0 "$pid" 2>/dev/null; then
    echo "Ошибка: не удалось остановить PID $pid." >&2
    exit 1
fi
echo "llama-server (PID $pid) остановлен принудительно."
