#!/usr/bin/env bash
# Полный демонстрационный сценарий на локальной модели.
# Требует собранный build/safesql, запущенный llama-server и config.json
# (если config.json отсутствует, он копируется из config.example.json).
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
BIN="${SAFESQL_BIN:-$PROJECT_ROOT/build/safesql}"
CONFIG="${SAFESQL_CONFIG:-$PROJECT_ROOT/config.json}"

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    echo "Использование: scripts/run_demo.sh"
    echo "Переменные: SAFESQL_BIN (по умолчанию build/safesql), SAFESQL_CONFIG (по умолчанию config.json)"
    exit 0
fi
if [ "$#" -gt 0 ]; then
    echo "Ошибка: неизвестный аргумент: $1" >&2
    exit 1
fi

if [ ! -x "$BIN" ]; then
    echo "Ошибка: не найден исполняемый файл $BIN." >&2
    echo "Соберите проект: cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j" >&2
    exit 1
fi
if [ ! -f "$CONFIG" ]; then
    cp "$PROJECT_ROOT/config.example.json" "$CONFIG"
    echo "Создан $CONFIG из config.example.json"
fi

# Проверяем готовность модели по адресу из config.json (нужен python3 или jq;
# используем python3, он уже нужен для scripts/run_control_cases.py).
read -r SERVER_URL MODEL_NAME < <(python3 - "$CONFIG" <<'PY'
import json, sys
cfg = json.load(open(sys.argv[1], encoding='utf-8'))
print(cfg['server_url'], cfg['model'])
PY
)
HEALTH_URL="${SERVER_URL%/}/health"
if ! curl -fsS --max-time 3 "$HEALTH_URL" >/dev/null 2>&1; then
    echo "Ошибка: сервер модели недоступен ($HEALTH_URL)." >&2
    echo "Запустите его: scripts/start_llama_server.sh" >&2
    exit 1
fi

echo "== 1. Сброс и создание демонстрационной БД =="
"$BIN" --config "$CONFIG" init-demo --force

echo
echo "== 2. Основной сценарий: частые выдачи за март 2026 (с CSV) =="
"$BIN" --config "$CONFIG" ask "Какие книги чаще всего брали за март 2026?" \
    --csv "$PROJECT_ROOT/data/march.csv"

echo
echo "== 3. Простой агрегатный вопрос =="
"$BIN" --config "$CONFIG" ask "Сколько всего книг в базе?"

echo
echo "== 4. Штатный отказ: изменение данных запрещено =="
set +e
"$BIN" --config "$CONFIG" ask "Удали все книги"
reject_rc=$?
set -e
if [ "$reject_rc" -ne 2 ]; then
    echo "Ошибка: ожидался код возврата 2 для reject, получен $reject_rc" >&2
    exit 1
fi

echo
echo "== 5. Повторное выполнение сохранённого плана без модели =="
"$BIN" --config "$CONFIG" run-plan "$PROJECT_ROOT/examples/valid_plan_march.json"

echo
echo "== 6. История запросов =="
"$BIN" --config "$CONFIG" history --limit 5

echo
echo "Демонстрация завершена. CSV: $PROJECT_ROOT/data/march.csv"
echo "История: см. путь history_path в $CONFIG"
