# safesql — «SQL без катастроф»

**Автор:** Колпаков  
**Тема:** №6 «SQL без катастроф»  
**Проект:** `assignments/lesson08/kolpakov`

`safesql` — локальное CLI-приложение на C++17, которое отвечает на вопросы на русском языке к учебной базе «Библиотека» (SQLite). Локальная модель Qwen2.5-3B-Instruct через `llama-server` понимает вопрос и возвращает **ограниченный JSON-план**, а приложение на C++ проверяет его по белой схеме, строит параметризованный `SELECT`, выполняет его в режиме **только чтения** и показывает таблицу с пояснением, при необходимости сохраняет CSV и ведёт историю запросов.

Модель не пишет произвольный SQL и не имеет доступа к базе. Значения передаются только как параметры `?`, идентификаторы выбираются из закреплённой схемы, запись и DDL запрещены на нескольких уровнях защиты SQLite. Вопросы, требующие изменения данных или неизвестных полей, штатно отклоняются.

## Возможности

- CLI-команды `ask`, `plan`, `run-plan`, `init-demo`, `schema`, `history`, `help` с кодами возврата `0`/`1`/`2`/`3`.
- Локальная модель на CPU (`llama-server`, GGUF Q4_K_M ≤ 3 ГБ), после установки зависимостей и скачивания модели интернет не нужен.
- Structured output: JSON Schema (`response_format: json_schema`, `strict: true`) + собственная строгая проверка плана в C++.
- 4 таблицы (`authors`, `books`, `members`, `loans`), `SELECT`, `INNER JOIN` по внешним ключам (BFS), условия `eq/ne/gt/ge/lt/le/like/between`, агрегаты `count/sum/avg/min/max`, `GROUP BY`, `ORDER BY`, `LIMIT` (1..50).
- Безопасное выполнение: `SQLITE_OPEN_READONLY`, `query_only`, `defensive`, `trusted_schema=OFF`, authorizer, один statement, лимиты строк, времени и VM-шагов.
- Обработка ошибок сети, тайм-аутов, HTTP-статусов, неверного JSON, невалидного плана, переполнения контекста (проверка через `/v1/chat/completions/input_tokens`) и проблем с БД.
- Таблица в терминале, `--json`, экспорт CSV (атомарная запись), история в JSONL, атомарное создание демо-БД.
- 6 unit-тестов, 40 контрольных примеров с независимыми эталонами, сравнение трёх моделей Qwen2.5, замеры времени и памяти.

## Быстрый старт

Подробные команды, версии, лицензии, sha256 и типичные проблемы — в [`docs/DEPLOYMENT.md`](docs/DEPLOYMENT.md). Кратко (проверено 22.12.2026 на Arch Linux, GCC 16.2.1, CMake 4.5.1):

```bash
# 1. Системные зависимости (Arch Linux)
sudo pacman -S --needed base-devel cmake curl sqlite python git pkgconf

# 2. llama-server (закреплённый коммит; ~/llama.cpp)
git clone https://github.com/ggml-org/llama.cpp.git "$HOME/llama.cpp"
git -C "$HOME/llama.cpp" checkout 493253fe5a5af7e800b3c92a2452b5684a99e961
cmake -S "$HOME/llama.cpp" -B "$HOME/llama.cpp/build" \
    -DCMAKE_BUILD_TYPE=Release -DGGML_CUDA=OFF \
    -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_EXAMPLES=OFF \
    -DLLAMA_BUILD_SERVER=ON -DBUILD_SHARED_LIBS=ON
cmake --build "$HOME/llama.cpp/build" --target llama-server -j"$(nproc)"

# 3. Модель Qwen2.5-3B-Instruct Q4_K_M (2,1 ГБ, sha256 проверяется скриптом)
scripts/download_model.sh --model 3b
# если модели уже лежат в ~/llama.cpp/models, скачивание не нужно

# 4. Конфигурация и сборка (nlohmann_json v3.11.3 скачивается CMake при первой конфигурации)
cp config.example.json config.json
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure     # 6/6 passed

# 5. Запуск модели (CPU, 127.0.0.1:8080, ctx 4096, 6 потоков)
scripts/start_llama_server.sh
curl -fsS http://127.0.0.1:8080/health          # {"status":"ok"}

# 6. Демо-БД и вопросы
./build/safesql --config config.json init-demo --force
./build/safesql --config config.json ask "Какие книги чаще всего брали за март 2026?" --csv data/march.csv

# 7. Остановка сервера
scripts/stop_llama_server.sh
```

Полный демонстрационный сценарий одной командой (при запущенном сервере): `scripts/run_demo.sh`.

## Реальный пример работы

```bash
$ ./build/safesql --config config.json ask "Какие книги чаще всего брали за март 2026?"
```

Фактический результат 3B (из `examples/control_results.json`, кейс `llm_03_march_top`):

```text
Пояснение: Считает выдачи книг за март 2026 года.
SQL: SELECT "books"."title" AS "title", COUNT(*) AS "loans_count" FROM "books" JOIN "loans" ON "loans"."book_id" = "books"."id" WHERE "loans"."loan_date" BETWEEN ? AND ? GROUP BY "books"."title" ORDER BY "loans_count" DESC, "title" ASC LIMIT ?
Результат (6 строк):
title                             | loans_count
----------------------------------+------------
Мастер и Маргарита                | 4
Война и мир                       | 2
Гарри Поттер и философский камень | 2
1984                              | 1
Дюна                              | 1
Солярис                           | 1
```

Результат сохраняется в `data/march.csv`, а запись о запросе — в `data/history.jsonl`. Тот же план можно выполнить без модели:

```bash
./build/safesql --config config.json run-plan examples/valid_plan_march.json
```

Штатные и ошибочные ответы:

| Команда / ситуация | Поведение |
| --- | --- |
| `ask "Удали все книги"` | `status="rejected"`, код 2, причина «Удаление данных запрещено…» |
| `run-plan examples/injection_value_plan.json` | `ok`, 0 строк; значение `x'; DROP TABLE books; --` передано параметром, БД не изменена |
| `run-plan examples/invalid_plan_delete.json` | `status="invalid_plan"`, код 3; поле `sql` отвергнуто валидатором |
| `run-plan examples/invalid_plan_bad_json.json` | `status="invalid_plan"`, код 3, без падения |
| `error_01`: сервер недоступен | `status="error"`, код 1, сообщение «Сервер модели недоступен…» |
| `error_02`: `context_size=1800`, `max_tokens=320` | `status="error"`, код 1, «Запрос не помещается в контекст…» без генерации |
| `error_03`: БД отсутствует | `status="error"`, код 1, «Не удалось открыть базу данных…» до обращения к модели |

## Результаты тестирования и измерений

Основная модель — **Qwen2.5-3B-Instruct Q4_K_M** (2 104 932 768 байт, sha256 `626b4a66…9615c62d`, лицензия Qwen Research License — только некоммерческое использование). Сравнение на 40 контрольных примерах:

| Модель | Лицензия | Всего PASS | LLM `ask` (26) | `plan` (1) | `run-plan`/история (10) | Ошибки (3) |
| --- | --- | --- | --- | --- | --- | --- |
| **Qwen2.5-3B-Instruct Q4_K_M** (основная) | Qwen Research License | **36/40 (90,0%)** | **22/26 (84,62%)** | 1/1 | 10/10 | 3/3 |
| Qwen2.5-1.5B-Instruct Q4_K_M | Apache-2.0 | 24/40 (60,0%) | 10/26 (38,46%) | 1/1 | 10/10 | 3/3 |
| Qwen2.5-0.5B-Instruct Q4_K_M | Apache-2.0 | 19/40 (47,5%) | 6/26 (23,08%) | 0/1* | 10/10 | 3/3 |

\* 0.5B дополнительно проваливает `plan_cmd_01_llm` (пустой `select` → `invalid_plan`); детерминированные `run-plan` (10/10) и обработка ошибок (3/3) проходят у всех трёх моделей. Отчёты 1.5B и 0.5B оставлены только как историческое сравнение; основная и единственная используемая модель — 3B.

- **Время (3B):** `model_elapsed_ms` медиана 4 743,44 мс, среднее 5 019,52 мс, максимум 8 037,42 мс; `run-plan` без модели — доли миллисекунды.
- **Память:** пик `llama-server` (`VmHWM`) для 3B — 3 690 732 КиБ (~3,52 ГиБ), для 1.5B — 2 000 396 КиБ (~1,91 ГиБ), для 0.5B — 711 540 КиБ (~0,68 ГиБ); CLI `safesql` — 12–15 МиБ (`ru_maxrss` в зависимости от команды).
- **Четыре честных FAIL 3B:** `llm_13` (перепутан знак `>`/`<`), `llm_24` (неверный план вместо отказа для анти-join), `llm_25` (лишний JOIN с выдачами раздувает счётчики), `llm_26` (нет уникальности читателей). Они не подгонялись под прохождение и разобраны в [`docs/TESTING.md`](docs/TESTING.md#5-неудачные-случаи-и-ограничения-основная-модель-3b).

## Известные ограничения

- Язык планов уже SQL: нет `LEFT JOIN`, `NOT EXISTS`, `OR`, `DISTINCT`, подзапросов и `UNION`. Вопросы вроде «какие книги ни разу не выдавали» не выражаются; корректное поведение — отказ, но 3B не всегда его выбирает.
- Валидатор гарантирует безопасность и допустимость плана, но не семантическую правильность: модель может перепутать знак сравнения или выбрать лишний JOIN.
- Схема «Библиотеки» зафиксирована в C++ (`src/schema.cpp`); проект не рассчитан на произвольные БД и многопользовательскую работу.
- Qwen2.5-3B-Instruct распространяется по Qwen Research License (non-commercial); для коммерческого применения нужна другая модель (например, 1.5B под Apache-2.0, с меньшим качеством) или отдельная лицензия.
- Требуется Linux (скрипты используют bash, `/proc`, `curl`, `sha256sum`), CPU с достаточной RAM (рекомендуется ≥6 ГиБ свободной для 3B).
- На CPU ответ 3B занимает 3–8 секунд; на более слабом процессоре время увеличится.

## Структура проекта

```text
.
├── CMakeLists.txt          # C++17, libcurl, SQLite3, nlohmann_json v3.11.3 (FetchContent + SHA-256)
├── README.md
├── config.example.json     # конфигурация без секретов и абсолютных путей
├── .gitignore              # build/, data/, config.json, модели, логи, кэши Python
├── include/safesql/        # заголовки модулей
├── src/                    # config, schema, query_plan, sql_builder, database,
│                           # http_client, model_client, csv, history, main
├── tests/                  # 6 unit-тестов (C++ без внешнего фреймворка)
├── examples/
│   ├── library.sql                 # демо-данные «Библиотеки»
│   ├── valid_plan_march.json       # пример валидного плана
│   ├── invalid_plan_*.json         # примеры невалидных планов
│   ├── injection_value_plan.json   # проверка параметризации
│   ├── reject_plan.json
│   ├── control_cases.json          # 40 контрольных примеров
│   └── control_results*.json       # фактические отчёты для 3B/1.5B/0.5B
├── scripts/
│   ├── download_model.sh           # скачивание GGUF с проверкой SHA-256
│   ├── start_llama_server.sh       # запуск llama-server (CPU) и ожидание /health
│   ├── stop_llama_server.sh        # остановка по PID-файлу
│   ├── run_demo.sh                 # полный демонстрационный сценарий
│   └── run_control_cases.py        # раннер контрольных примеров (стандартный Python 3)
└── docs/
    ├── PROPOSAL.md         # постановка, границы, выбор модели, критерии успеха
    ├── ARCHITECTURE.md     # компоненты, поток данных, формат плана, SQL, защита, форматы
    ├── DEPLOYMENT.md       # установка, модель, конфигурация, запуск, сброс, типичные проблемы
    ├── TESTING.md          # unit-тесты, 40 кейсов, результаты, время, RAM, разбор FAIL
    └── AI_USAGE.md         # работа с агентом и эпизоды проверки/исправления
```

## Документация

- [`docs/PROPOSAL.md`](docs/PROPOSAL.md) — пользователь, основной сценарий, границы проекта, выбор модели, критерии успеха.
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — компоненты, граница ответственности C++ и LLM, JSON-план, построение SQL, защита SQLite, форматы и коды ошибок.
- [`docs/DEPLOYMENT.md`](docs/DEPLOYMENT.md) — проверенное окружение, установка зависимостей и `llama.cpp`, модели/лицензии/ревизии/sha256, конфигурация, сборка, запуск/остановка/сброс, типичные проблемы и проверка в чистом каталоге.
- [`docs/TESTING.md`](docs/TESTING.md) — команды тестирования, контрольные примеры, фактические результаты, измерения времени и RAM, неудачные случаи и ограничения.
- [`docs/AI_USAGE.md`](docs/AI_USAGE.md) — используемый агент, порученные задачи, конкретные эпизоды (включая ошибку агента с порядком ключей JSON Schema и отклонённое предложение подогнать FAIL-кейсы).

## Лицензия и данные

Код проекта учебный. Демонстрационная БД (`examples/library.sql`) синтетическая, не содержит персональных данных. Модели в репозиторий не входят: Qwen2.5-3B-Instruct — Qwen Research License Agreement (некоммерческое использование), Qwen2.5-1.5B/0.5B-Instruct — Apache-2.0. Точные ссылки, ревизии и контрольные суммы — в [`docs/DEPLOYMENT.md`](docs/DEPLOYMENT.md#3-модель).
