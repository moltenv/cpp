# Развёртывание и эксплуатация safesql

## 1. Проверенное окружение

Инструкция проверена **22 декабря 2026 года** на машине:

| Параметр | Значение |
| --- | --- |
| ОС | Arch Linux (rolling), ядро `7.3.8-arch1-1`, x86_64 |
| Компилятор | GCC / G++ 16.2.1 (20260810) |
| CMake | 4.5.1 |
| libcurl | 8.24.0 (OpenSSL 4.1.1, zlib 1.4, brotli, zstd и др.) |
| SQLite | 3.55.0 |
| Python | 3.14.10 (скрипт контрольных примеров и разбор конфигурации в `run_demo.sh`) |
| CPU | AMD Ryzen 5 5600H, 6 ядер / 12 потоков, только CPU |
| RAM | 14 ГиБ (на момент замеров доступно ~10 ГиБ) |
| Диск | 395 ГиБ свободно на `/home` |
| llama.cpp | `llama-server` версии `0.7.0-dev`, build 11784, коммит `493253fe5a5af7e800b3c92a2452b5684a99e961` |

**Требования к памяти и диску:** для основной модели 3B `llama-server` занимает около 3,5 ГБ пиковой RSS (`VmHWM` 3 690 732 КиБ в финальном контрольном прогоне; в отдельных прогонах наблюдалось 3 587 180–3 690 732 КиБ), CLI — около 12–15 МБ. Рекомендуется не менее **6 ГиБ свободной RAM** (комфортно 8 ГиБ и больше), около **2,1 ГБ** на файл модели и 3–5 ГБ на сборку `llama.cpp` и проекта. GPU не требуется (`-ngl 0`).

> Для других дистрибутивов Linux пакеты называются иначе (например, в Debian/Ubuntu: `build-essential cmake libcurl4-openssl-dev libsqlite3-dev python3 git`); они не проверялись в этом проекте. Скрипты используют bash, `curl`, `sha256sum`, `/proc` и рассчитаны на Linux.

## 2. Установка зависимостей

### 2.1. Системные пакеты (Arch Linux)

```bash
sudo pacman -S --needed base-devel cmake curl sqlite python git pkgconf
```

`nlohmann_json` v3.11.3 не нужно устанавливать в систему: CMake загрузит архив `json.tar.xz` с GitHub через `FetchContent` и проверит его SHA-256 (`d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d`). При первой конфигурации нужен интернет.

### 2.2. Сборка `llama.cpp` с `llama-server`

Нужен `llama-server`, поддерживающий `response_format: json_schema` и endpoint `/v1/chat/completions/input_tokens`; проверенная ревизия закреплена:

```bash
git clone https://github.com/ggml-org/llama.cpp.git "$HOME/llama.cpp"
git -C "$HOME/llama.cpp" checkout 493253fe5a5af7e800b3c92a2452b5684a99e961
cmake -S "$HOME/llama.cpp" -B "$HOME/llama.cpp/build" \
    -DCMAKE_BUILD_TYPE=Release \
    -DGGML_CUDA=OFF \
    -DLLAMA_BUILD_TESTS=OFF \
    -DLLAMA_BUILD_EXAMPLES=OFF \
    -DLLAMA_BUILD_SERVER=ON \
    -DBUILD_SHARED_LIBS=ON
cmake --build "$HOME/llama.cpp/build" --target llama-server -j"$(nproc)"
"$HOME/llama.cpp/build/bin/llama-server" --version
```

Ожидаемая строка версии: `version: 0.7.0-dev (build 11784, commit 493253fe5)` или совместимая более новая сборка с теми же endpoint'ами. Скрипт `scripts/start_llama_server.sh` сам ищет `llama-server` в `PATH`, `<проект>/llama.cpp/build/bin/llama-server`, `../llama.cpp/build/bin` и `~/llama.cpp/build/bin`; путь можно задать явно через `LLAMA_SERVER_BIN`.

## 3. Модель

### 3.1. Основная модель

- **Страница модели:** [Qwen/Qwen2.5-3B-Instruct-GGUF](https://huggingface.co/Qwen/Qwen2.5-3B-Instruct-GGUF) (базовая модель: [Qwen/Qwen2.5-3B-Instruct](https://huggingface.co/Qwen/Qwen2.5-3B-Instruct)).
- **Точное имя файла:** `qwen2.5-3b-instruct-q4_k_m.gguf`.
- **Квантование:** `Q4_K_M` (GGUF).
- **Размер:** 2 104 932 768 байт (~2,0 ГиБ).
- **Закреплённая ревизия Hugging Face:** `7dabda4d13d513e3e842b20f0d435c732f172cbe`.
- **SHA-256:** `626b4a6678b86442240e33df819e00132d3ba7dddfe1cdc4fbb18e0a9615c62d`.
- **Лицензия:** **Qwen Research License Agreement** (только некоммерческое исследование и оценка; это учебный проект, коммерческое использование не предполагается). Условия опубликованы на странице модели/базовой модели.
- **Языки:** русский и английский (многоязычная инструктивная модель Qwen2.5); промпт и примеры на русском.

### 3.2. Альтернативные модели для сравнения

Те же семейство и квантование, лицензия Apache-2.0; используются только для сравнения качества/времени/памяти и как запасной вариант при нехватке RAM:

| Ключ | Репозиторий и ревизия | Файл | Размер | SHA-256 |
| --- | --- | --- | --- | --- |
| `1.5b` | `Qwen/Qwen2.5-1.5B-Instruct-GGUF`, `91cad51170dc346986eccefdc2dd33a9da36ead9` | `qwen2.5-1.5b-instruct-q4_k_m.gguf` | 1 117 320 736 байт (~1,04 ГиБ) | `6a1a2eb6d15622bf3c96857206351ba97e1af16c30d7a74ee38970e434e9407e` |
| `0.5b` | `Qwen/Qwen2.5-0.5B-Instruct-GGUF`, `9217f5db79a29953eb74d5343926648285ec7e67` | `qwen2.5-0.5b-instruct-q4_k_m.gguf` | 491 400 032 байт (~469 МиБ) | `74a4da8c9fdbcd15bd1f6d01d621410d31c6fc00986f5eb687824e7b93d7a9db` |

### 3.3. Скачивание модели

```bash
# основная модель 3B в <проект>/models/ (каталог models/ в .gitignore)
scripts/download_model.sh --model 3b

# при необходимости все три модели
scripts/download_model.sh --model all
```

Скрипт использует закреплённые ревизии, скачивает файл во временный `.part`, сверяет SHA-256 и размер, затем переименовывает. Повторный запуск проверяет уже существующий файл и пропускает скачивание при совпадении хеша. Можно задать зеркало через `HF_ENDPOINT` и каталог через `--output-dir`. Если модель уже лежит в другом месте, путь передаётся переменной `MODEL_PATH` при запуске сервера.

## 4. Конфигурация приложения

```bash
cp config.example.json config.json
```

`config.json` не коммитится (в `.gitignore`) и не должен содержать секретов. Все пути в нём относительные и разрешаются относительно **каталога файла конфигурации**, поэтому запускать CLI можно из любого каталога с `--config /путь/к/config.json`.

| Поле | Назначение | Значение в примере |
| --- | --- | --- |
| `server_url` | URL локального `llama-server` | `http://127.0.0.1:8080` |
| `model` | alias модели, он же передаётся в запросе | `local-model` |
| `context_size` | размер контекста сервера, используется для проверки бюджета токенов | `4096` |
| `max_tokens` | максимум токенов ответа модели | `320` |
| `temperature` | температура генерации | `0.0` |
| `connect_timeout_seconds` | тайм-аут установления HTTP-соединения | `5` |
| `request_timeout_seconds` | тайм-аут запроса генерации | `180` |
| `token_timeout_seconds` | тайм-аут запроса подсчёта токенов | `10` |
| `database_path` | файл SQLite | `data/library.db` |
| `history_path` | JSONL-файл истории | `data/history.jsonl` |
| `seed_sql_path` | SQL-скрипт демо-данных | `examples/library.sql` |
| `max_rows` | максимум строк результата | `50` |
| `query_timeout_ms` | лимит времени выполнения SQL | `1000` |
| `max_vm_steps` | лимит шагов виртуальной машины SQLite | `200000` |

Конфигурация проверяется строго: неизвестные поля, отсутствующие поля, неверные типы, `max_tokens >= context_size`, некорректный URL или выход за диапазоны дают понятную ошибку с кодом 1 до обращения к модели. Для удалённой машины `server_url` меняется вместе с `LLAMA_HOST`/`LLAMA_PORT`.

## 5. Сборка приложения и тесты

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

Ожидаемый результат: сборка без предупреждений (`-Wall -Wextra -Wpedantic`), `100% tests passed out of 6`, время unit-тестов — доли секунды. При первой конфигурации CMake скачает `nlohmann_json` (нужен интернет); дальнейшая сборка и запуск работают без внешней сети.

## 6. Запуск локального сервиса модели

```bash
scripts/start_llama_server.sh
```

Скрипт запускает `llama-server` в фоне с параметрами по умолчанию:

- адрес `127.0.0.1:8080`, alias `local-model`;
- контекст `-c 4096`, один слот `-np 1`, потоки `-t 6`, `-ngl 0` (CPU);
- `--no-webui`, лог в `.llama_server.log`, PID в `.llama_server.pid`.

Можно переопределить переменными окружения: `MODEL_PATH`, `LLAMA_SERVER_BIN`, `LLAMA_HOST`, `LLAMA_PORT`, `LLAMA_ALIAS`, `LLAMA_CTX`, `LLAMA_THREADS`, `LLAMA_NGL`, `LLAMA_EXTRA_ARGS`, `LLAMA_START_TIMEOUT` (по умолчанию 120 с). Скрипт отказывается запускаться, если порт уже обслуживается другим процессом, и ждёт готовности `/health`.

**Проверка готовности:**

```bash
curl -fsS http://127.0.0.1:8080/health
# ожидается: {"status":"ok"}
```

**Остановка и повторный запуск:**

```bash
scripts/stop_llama_server.sh      # SIGTERM, при необходимости SIGKILL; удаляет .llama_server.pid
scripts/start_llama_server.sh     # повторный запуск
```

Эквивалентная ручная команда (если не использовать скрипт):

```bash
"$HOME/llama.cpp/build/bin/llama-server" \
    --model models/qwen2.5-3b-instruct-q4_k_m.gguf \
    --alias local-model -c 4096 -ngl 0 -t 6 -np 1 \
    --host 127.0.0.1 --port 8080 --no-webui
```

Для сравнения с другой моделью укажите `MODEL_PATH`:

```bash
scripts/stop_llama_server.sh
MODEL_PATH="$HOME/llama.cpp/models/qwen2.5-1.5b-instruct-q4_k_m.gguf" scripts/start_llama_server.sh
```

## 7. Демонстрационный сценарий

```bash
# 1. Создать/пересоздать демо-БД (атомарно, из examples/library.sql)
./build/safesql --config config.json init-demo --force

# 2. Быстрый вопрос с CSV
./build/safesql --config config.json ask "Какие книги чаще всего брали за март 2026?" \
    --csv data/march.csv

# 3. Полный демонстрационный сценарий (БД, ask с CSV, простой вопрос,
#    штатный отказ, run-plan без модели, история)
scripts/run_demo.sh
```

`run_demo.sh` требует запущенный `llama-server`, собранный `build/safesql`, `python3` (для чтения `server_url` из конфигурации) и `curl`; если `config.json` отсутствует, копирует его из `config.example.json`. Ожидаемые результаты:

1. `ask "Какие книги чаще всего брали за март 2026?"` — 6 строк, первая строка `Мастер и Маргарита | 4`, CSV сохранён в `data/march.csv`;
2. `ask "Сколько всего книг в базе?"` — `15`;
3. `ask "Удали все книги"` — штатный отказ с кодом 2 (`rejected`);
4. `run-plan examples/valid_plan_march.json` — те же 6 строк без обращения к модели;
5. `history --limit 5` — последние записи, включая `ok` и `rejected`.

Фактический вывод контрольного прогона и пример таблицы приведены в [`README.md`](../README.md) и [`TESTING.md`](TESTING.md).

## 8. Сброс демонстрационных данных

```bash
scripts/stop_llama_server.sh
rm -f data/library.db data/history.jsonl data/march.csv
./build/safesql --config config.json init-demo --force
scripts/start_llama_server.sh
```

Альтернативно можно удалить весь каталог `data/` и снова выполнить `init-demo --force`. `init-demo --force` пересоздаёт только БД; история (`data/history.jsonl`) и CSV-файлы не удаляются автоматически. Каталог `data/` исключён из Git.

## 9. Проверка инструкции в чистом каталоге

Дата проверки: **22 декабря 2026 года**. Окружение: Arch Linux, GCC 16.2.1, CMake 4.5.1, Python 3.14.10, `llama-server` из коммита `493253fe5a5af7e800b3c92a2452b5684a99e961`.

Проверка выполнялась в отдельной копии проекта без каталогов `build/`, `data/`, файлов `config.json`, `.llama_server.*` и без использования локальных артефактов рабочего каталога:

```bash
# копирование только исходников, документации и примеров
# (без build/, data/, config.json, models/, .llama_server.*, __pycache__)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release   # 2,3 с, nlohmann_json скачан с проверкой SHA-256
cmake --build build -j"$(nproc)"                 # без предупреждений и ошибок
ctest --test-dir build --output-on-failure       # 6/6 passed, 0,03 с
cp config.example.json config.json
MODEL_PATH="$HOME/llama.cpp/models/qwen2.5-3b-instruct-q4_k_m.gguf" scripts/start_llama_server.sh
scripts/run_demo.sh                              # все 6 шагов успешны
scripts/run_control_cases.py --config config.example.json \
    --model-label "Qwen2.5-3B-Instruct Q4_K_M" --output examples/control_results.json
scripts/stop_llama_server.sh                     # PID остановлен, /health недоступен
```

**Результат чистой проверки (22.12.2026, `/tmp/safesql_clean_verify`):**

- конфигурация и сборка прошли без предупреждений; unit-тесты — **6/6 passed**;
- `llama-server` запустился, `/health` вернул `{"status":"ok"}`;
- `run_demo.sh` выполнил все шаги: БД создана, мартовский вопрос вернул 6 строк и `data/march.csv`, «Сколько всего книг в базе?» → 15, «Удали все книги» → код 2, `run-plan` → 6 строк, история содержит 3 записи; первый запрос после старта сервера занял 29,8 с (холодный прогрев), следующие — 3,2–3,4 с;
- контрольные примеры: **36/40 PASS (90,00%)**, LLM `ask` 22/26 (84,62%), `run-plan`/история 10/10, ошибки 3/3; провалены те же 4 честных кейса (`llm_13`, `llm_24`, `llm_25`, `llm_26`); отчёт скопирован в `examples/control_results.json`;
- пик `VmHWM` сервера после прогона — 3 690 732 КиБ (~3,52 ГиБ); `plan` с отсутствующей БД завершился кодом 1 за 0,1 мс без обращения к модели;
- `stop_llama_server.sh` остановил сервер, порт 8080 освободился.

Подробный протокол — в [`TESTING.md`](TESTING.md#7-проверка-инструкции-в-чистом-каталоге).

## 10. Типичные проблемы

| Симптом | Причина и решение |
| --- | --- |
| `Ошибка: порт 127.0.0.1:8080 уже обслуживается другим процессом` | Порт занят. Проверьте `ss -ltnp \| grep :8080`; остановите старый сервер `scripts/stop_llama_server.sh` или задайте `LLAMA_PORT=8081 scripts/start_llama_server.sh` и поменяйте `server_url` в `config.json`. |
| `Сервер модели недоступен...` / код 1 | `llama-server` не запущен или указан другой адрес. Проверьте `curl -fsS http://127.0.0.1:8080/health`, лог `.llama_server.log`, поля `server_url`/`model` в `config.json`. |
| Первый `ask` после запуска сервера идёт ~30 секунд | Разовая холодная подгрузка/прогрев 3B (~2,1 ГБ) после старта `llama-server`; в проверенном окружении первый запрос занял 29,8 с, последующие — 3–8 с. Это не зависание: `request_timeout_seconds=180` покрывает холодный старт, не уменьшайте его ниже 60 с. |
| `Сервер модели вернул HTTP 503 ... (модель ещё загружается?)` | Сервер ещё инициализируется или не хватает памяти. Дождитесь `/health` и проверьте `free -h`; при необходимости используйте модель 1.5B или увеличьте RAM. |
| Процесс `llama-server` убит (код 137, OOM) | Не хватает памяти: 3B требует ~3,5 ГБ пиковой RSS. Освободите RAM (рекомендуется ≥6 ГиБ свободно) или запустите 1.5B (`MODEL_PATH=...`). |
| `не найден файл модели` | Скачайте модель: `scripts/download_model.sh --model 3b` или задайте `MODEL_PATH=/путь/к/файлу.gguf`. |
| `Не удалось открыть файл конфигурации` / ошибка валидации | Скопируйте `config.example.json` в `config.json`; проверьте, что нет неизвестных полей, `max_tokens < context_size`, пути относительные и существуют относительно каталога конфигурации. |
| Ошибка скачивания `nlohmann_json` при CMake | Нужен доступ в интернет к GitHub при первой конфигурации. Повторите `cmake -S . -B build`; при необходимости используйте прокси или заранее скачайте архив `json.tar.xz` v3.11.3. |
| `Ответ модели отклонён проверкой плана` (код 3) | Модель нарушила схему/ограничения. Это штатная защита: посмотрите `reason` и `model_plan_text` в JSON-выводе; можно переформулировать вопрос. |
| `Модель отклонила запрос` (код 2) | Штатный `intent="reject"`: запрос на изменение данных, неизвестное поле или вопрос не о библиотеке. |
| `Не удалось открыть базу данных в режиме только чтения` | Не выполнена команда `init-demo` или неверный `database_path`. Выполните `./build/safesql --config config.json init-demo --force`. |
| `Превышен лимит времени выполнения запроса` / `лимит сложности` | Сработали `query_timeout_ms` / `max_vm_steps`; проверьте план или увеличьте лимиты осознанно. |
| `Повреждена строка N файла истории` | Испорчен `data/history.jsonl`: исправьте/удалите строку или пересоздайте файл истории. |
| `llama-server` не найден | Соберите его (раздел 2.2) или задайте `LLAMA_SERVER_BIN=/путь/к/llama-server`. |
| Не собирается `llama.cpp` | Используйте закреплённый коммит и команды из раздела 2.2; при `BUILD_SHARED_LIBS=ON` запускайте бинарник из `build/bin` (или собирайте с `-DBUILD_SHARED_LIBS=OFF`). |
| `scripts/run_demo.sh` не находит `python3`/`curl` | Установите `python` и `curl` (см. раздел 2.1) либо запускайте команды из раздела 7 вручную. |

## 11. Автономная работа

После установки зависимостей, сборки `llama.cpp`, сборки приложения и скачивания модели основной сценарий не обращается в интернет: приложение делает HTTP-запросы только на `server_url` (по умолчанию `127.0.0.1:8080`), `llama-server` работает с локальным GGUF-файлом, SQLite и история находятся в локальных файлах. Скрипт `run_control_cases.py` также использует только локальный `safesql`, SQLite и локальный HTTP-сервер модели.
