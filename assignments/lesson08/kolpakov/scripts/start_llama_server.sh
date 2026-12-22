#!/usr/bin/env bash
# Запускает локальный llama-server на CPU и ждёт готовности /health.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"

usage() {
    cat <<'EOF'
Использование: scripts/start_llama_server.sh

Переменные окружения (значения по умолчанию):
  MODEL_PATH       путь к GGUF; по умолчанию models/qwen2.5-3b-instruct-q4_k_m.gguf,
                   затем ~/llama.cpp/models/qwen2.5-3b-instruct-q4_k_m.gguf
  LLAMA_SERVER_BIN путь к llama-server; ищется в PATH, ~/llama.cpp/build/bin,
                   <проект>/llama.cpp/build/bin
  LLAMA_HOST       127.0.0.1
  LLAMA_PORT       8080
  LLAMA_ALIAS      local-model
  LLAMA_CTX        4096
  LLAMA_THREADS    6
  LLAMA_NGL        0 (только CPU)
  LLAMA_EXTRA_ARGS дополнительные аргументы llama-server
  LLAMA_START_TIMEOUT секунд ожидания /health (по умолчанию 120)
EOF
}

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    usage
    exit 0
fi
if [ "$#" -gt 0 ]; then
    echo "Ошибка: неизвестный аргумент: $1" >&2
    usage >&2
    exit 1
fi

HOST="${LLAMA_HOST:-127.0.0.1}"
PORT="${LLAMA_PORT:-8080}"
ALIAS="${LLAMA_ALIAS:-local-model}"
CTX="${LLAMA_CTX:-4096}"
THREADS="${LLAMA_THREADS:-6}"
NGL="${LLAMA_NGL:-0}"
EXTRA_ARGS="${LLAMA_EXTRA_ARGS:-}"
START_TIMEOUT="${LLAMA_START_TIMEOUT:-120}"

PID_FILE="$PROJECT_ROOT/.llama_server.pid"
LOG_FILE="$PROJECT_ROOT/.llama_server.log"
STATE_DIR="$PROJECT_ROOT/data"

find_server_bin() {
    if [ -n "${LLAMA_SERVER_BIN:-}" ]; then
        printf '%s\n' "$LLAMA_SERVER_BIN"
        return 0
    fi
    local candidate
    for candidate in \
        "$PROJECT_ROOT/llama.cpp/build/bin/llama-server" \
        "$PROJECT_ROOT/../llama.cpp/build/bin/llama-server" \
        "$HOME/llama.cpp/build/bin/llama-server"; do
        if [ -x "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    if command -v llama-server >/dev/null 2>&1; then
        command -v llama-server
        return 0
    fi
    return 1
}

find_model() {
    if [ -n "${MODEL_PATH:-}" ]; then
        printf '%s\n' "$MODEL_PATH"
        return 0
    fi
    local candidate
    for candidate in \
        "$PROJECT_ROOT/models/qwen2.5-3b-instruct-q4_k_m.gguf" \
        "$HOME/llama.cpp/models/qwen2.5-3b-instruct-q4_k_m.gguf"; do
        if [ -f "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

SERVER_BIN="$(find_server_bin || true)"
if [ -z "$SERVER_BIN" ] || [ ! -x "$SERVER_BIN" ]; then
    echo "Ошибка: не найден llama-server." >&2
    echo "Соберите llama.cpp или задайте LLAMA_SERVER_BIN=/путь/к/llama-server." >&2
    exit 1
fi

MODEL_FILE="$(find_model || true)"
if [ -z "$MODEL_FILE" ] || [ ! -f "$MODEL_FILE" ]; then
    echo "Ошибка: не найден файл модели." >&2
    echo "Скачайте модель: scripts/download_model.sh --model 3b" >&2
    echo "или задайте MODEL_PATH=/путь/к/модели.gguf." >&2
    exit 1
fi

HEALTH_URL="http://$HOST:$PORT/health"

if [ -f "$PID_FILE" ]; then
    old_pid="$(cat "$PID_FILE" 2>/dev/null || true)"
    if [ -n "$old_pid" ] && kill -0 "$old_pid" 2>/dev/null; then
        if curl -fsS --max-time 2 "$HEALTH_URL" >/dev/null 2>&1; then
            echo "llama-server уже запущен (PID $old_pid): $HEALTH_URL"
            exit 0
        fi
        echo "PID $old_pid из $PID_FILE ещё жив, но $HEALTH_URL не отвечает." >&2
        echo "Остановите его: scripts/stop_llama_server.sh" >&2
        exit 1
    fi
    rm -f "$PID_FILE"
fi

if curl -fsS --max-time 2 "$HEALTH_URL" >/dev/null 2>&1; then
    echo "Ошибка: порт $HOST:$PORT уже обслуживается другим процессом ($HEALTH_URL)." >&2
    echo "Остановите его или задайте другой LLAMA_PORT и порт в config.json." >&2
    exit 1
fi

command -v curl >/dev/null 2>&1 || { echo "Ошибка: не найден curl" >&2; exit 1; }
mkdir -p "$STATE_DIR"

# shellcheck disable=SC2086
"$SERVER_BIN" \
    --model "$MODEL_FILE" \
    --alias "$ALIAS" \
    -c "$CTX" \
    -ngl "$NGL" \
    -t "$THREADS" \
    -np 1 \
    --host "$HOST" \
    --port "$PORT" \
    --no-webui \
    $EXTRA_ARGS \
    >"$LOG_FILE" 2>&1 &
SERVER_PID=$!
echo "$SERVER_PID" > "$PID_FILE"

echo "Запущен llama-server (PID $SERVER_PID): $SERVER_BIN"
echo "Модель: $MODEL_FILE"
echo "Адрес:  http://$HOST:$PORT (алиас $ALIAS, ctx $CTX, потоков $THREADS, ngl $NGL)"
echo "Лог:    $LOG_FILE"

deadline=$(( $(date +%s) + START_TIMEOUT ))
while [ "$(date +%s)" -lt "$deadline" ]; do
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        echo "Ошибка: llama-server завершился при запуске. Последние строки лога:" >&2
        tail -n 30 "$LOG_FILE" >&2 || true
        rm -f "$PID_FILE"
        exit 1
    fi
    if curl -fsS --max-time 2 "$HEALTH_URL" >/dev/null 2>&1; then
        echo "Сервер готов: $HEALTH_URL"
        exit 0
    fi
    sleep 0.5
done

echo "Ошибка: llama-server не стал готов за ${START_TIMEOUT} с. Последние строки лога:" >&2
tail -n 30 "$LOG_FILE" >&2 || true
kill "$SERVER_PID" 2>/dev/null || true
rm -f "$PID_FILE"
exit 1
