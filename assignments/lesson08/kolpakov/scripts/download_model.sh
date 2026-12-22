#!/usr/bin/env bash
# Скачивает GGUF-модель Qwen2.5-Instruct с Hugging Face по закреплённой ревизии
# и проверяет SHA-256. Файлы моделей не попадают в Git (см. .gitignore).
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"

usage() {
    cat <<'EOF'
Использование: scripts/download_model.sh [--model 3b|1.5b|0.5b|all] [--output-dir DIR]

По умолчанию скачивается модель 3b (Qwen2.5-3B-Instruct Q4_K_M) в каталог
<корень проекта>/models. Файлы уже существующей модели с верным SHA-256
пропускаются, поэтому скрипт можно запускать повторно.

Переменные окружения:
  HF_ENDPOINT  зеркало Hugging Face (по умолчанию https://huggingface.co)
EOF
}

MODEL_CHOICE="3b"
OUTPUT_DIR="$PROJECT_ROOT/models"

while [ "$#" -gt 0 ]; do
    case "$1" in
        --model)
            [ "$#" -ge 2 ] || { echo "Ошибка: --model требует значения" >&2; exit 1; }
            MODEL_CHOICE="$2"
            shift 2
            ;;
        --output-dir)
            [ "$#" -ge 2 ] || { echo "Ошибка: --output-dir требует значения" >&2; exit 1; }
            OUTPUT_DIR="$2"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Ошибка: неизвестный аргумент: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

HF_ENDPOINT="${HF_ENDPOINT:-https://huggingface.co}"
HF_ENDPOINT="${HF_ENDPOINT%/}"

case "$MODEL_CHOICE" in
    3b|1.5b|0.5b) MODELS=("$MODEL_CHOICE") ;;
    all) MODELS=("3b" "1.5b" "0.5b") ;;
    *) echo "Ошибка: --model должен быть 3b, 1.5b, 0.5b или all" >&2; exit 1 ;;
esac

# Точные ревизии Hugging Face (не latest/main), имена файлов и SHA-256.
model_spec() {
    case "$1" in
        3b)
            REPO="Qwen/Qwen2.5-3B-Instruct-GGUF"
            REVISION="7dabda4d13d513e3e842b20f0d435c732f172cbe"
            FILENAME="qwen2.5-3b-instruct-q4_k_m.gguf"
            SHA256="626b4a6678b86442240e33df819e00132d3ba7dddfe1cdc4fbb18e0a9615c62d"
            SIZE_BYTES="2104932768"
            SIZE_LABEL="~2.0 GiB"
            LICENSE_NOTE="Qwen Research License Agreement (только некоммерческое исследование/оценка)"
            ;;
        1.5b)
            REPO="Qwen/Qwen2.5-1.5B-Instruct-GGUF"
            REVISION="91cad51170dc346986eccefdc2dd33a9da36ead9"
            FILENAME="qwen2.5-1.5b-instruct-q4_k_m.gguf"
            SHA256="6a1a2eb6d15622bf3c96857206351ba97e1af16c30d7a74ee38970e434e9407e"
            SIZE_BYTES="1117320736"
            SIZE_LABEL="~1.04 GiB"
            LICENSE_NOTE="Apache-2.0"
            ;;
        0.5b)
            REPO="Qwen/Qwen2.5-0.5B-Instruct-GGUF"
            REVISION="9217f5db79a29953eb74d5343926648285ec7e67"
            FILENAME="qwen2.5-0.5b-instruct-q4_k_m.gguf"
            SHA256="74a4da8c9fdbcd15bd1f6d01d621410d31c6fc00986f5eb687824e7b93d7a9db"
            SIZE_BYTES="491400032"
            SIZE_LABEL="~469 MiB"
            LICENSE_NOTE="Apache-2.0"
            ;;
    esac
}

download_model() {
    local key="$1"
    model_spec "$key"

    mkdir -p "$OUTPUT_DIR"
    local target="$OUTPUT_DIR/$FILENAME"
    local partial="$target.part"
    local url="$HF_ENDPOINT/$REPO/resolve/$REVISION/$FILENAME"

    echo "== Модель $key =="
    echo "Репозиторий: $REPO"
    echo "Ревизия:     $REVISION"
    echo "Файл:        $FILENAME ($SIZE_LABEL, $SIZE_BYTES байт)"
    echo "Лицензия:    $LICENSE_NOTE"
    echo "URL:         $url"

    if [ -f "$target" ]; then
        local actual
        actual="$(sha256sum "$target" | awk '{print $1}')"
        if [ "$actual" = "$SHA256" ]; then
            echo "Уже скачано, SHA-256 совпадает: $target"
            return 0
        fi
        echo "Существующий файл имеет неверный SHA-256 ($actual); он будет заменён." >&2
    fi

    command -v curl >/dev/null 2>&1 || { echo "Ошибка: не найден curl" >&2; exit 1; }
    command -v sha256sum >/dev/null 2>&1 || { echo "Ошибка: не найден sha256sum" >&2; exit 1; }

    rm -f "$partial"
    echo "Скачивание во временный файл $partial ..."
    if ! curl -fL --retry 3 --retry-delay 2 --connect-timeout 20 -C - \
              -o "$partial" "$url"; then
        echo "Ошибка скачивания. Проверьте интернет/HF_ENDPOINT или скачайте файл вручную:" >&2
        echo "  $url" >&2
        rm -f "$partial"
        exit 1
    fi

    local actual actual_size
    actual="$(sha256sum "$partial" | awk '{print $1}')"
    actual_size="$(wc -c < "$partial" | tr -d ' ')"
    if [ "$actual" != "$SHA256" ] || [ "$actual_size" != "$SIZE_BYTES" ]; then
        echo "Ошибка проверки целостности:" >&2
        echo "  ожидалось: $SHA256 ($SIZE_BYTES байт)" >&2
        echo "  получено:  $actual ($actual_size байт)" >&2
        rm -f "$partial"
        exit 1
    fi
    mv -f "$partial" "$target"
    echo "Готово. SHA-256 проверен: $actual"
    echo "Путь: $target"
}

for key in "${MODELS[@]}"; do
    download_model "$key"
done

echo
echo "Модели сохранены в $OUTPUT_DIR (каталог models/ исключён из Git)."
