#!/usr/bin/env python3
"""Контрольные примеры safesql.

Запускает приложение на изолированной копии демонстрационной БД, сверяет
фактический результат с ожидаемыми свойствами (код возврата, статус,
семантика строк по независимому эталонному SQL, CSV, история, неизменность
файла БД) и сохраняет отчёт с фактическими результатами и выводами pass/fail.

Требуется только стандартная библиотека Python 3 и собранный build/safesql.
"""

import argparse
import collections
import csv
import datetime
import hashlib
import json
import math
import os
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parent.parent


def parse_args():
    parser = argparse.ArgumentParser(description="Запуск контрольных примеров safesql")
    parser.add_argument(
        "--binary",
        default=str(PROJECT_ROOT / "build" / "safesql"),
        help="путь к safesql (по умолчанию build/safesql)",
    )
    parser.add_argument(
        "--config",
        default=str(PROJECT_ROOT / "config.example.json"),
        help="базовая конфигурация (по умолчанию config.example.json)",
    )
    parser.add_argument(
        "--cases",
        default=str(PROJECT_ROOT / "examples" / "control_cases.json"),
        help="файл с контрольными примерами",
    )
    parser.add_argument(
        "--output",
        default=str(PROJECT_ROOT / "examples" / "control_results.json"),
        help="куда записать JSON-отчёт",
    )
    parser.add_argument(
        "--model-label",
        default="local-model",
        help="человекочитаемое имя модели для отчёта",
    )
    parser.add_argument(
        "--server-url",
        default=None,
        help="переопределить server_url из базовой конфигурации",
    )
    parser.add_argument(
        "--case",
        action="append",
        default=[],
        help="выполнить только указанный id (можно несколько раз)",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=240.0,
        help="тайм-аут одного вызова safesql в секундах (по умолчанию 240)",
    )
    parser.add_argument(
        "--keep-workdir",
        action="store_true",
        help="не удалять временный каталог после завершения",
    )
    return parser.parse_args()


def sha256_file(path):
    if not path.exists():
        return None
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def normalize_number(value):
    if isinstance(value, float):
        if math.isnan(value) or math.isinf(value):
            return str(value)
        rounded = round(value, 6)
        if rounded == int(rounded):
            return str(int(rounded))
        return ("%.6f" % rounded).rstrip("0").rstrip(".")
    return str(value)


NUMERIC_RE = re.compile(r"^[+-]?\d+(?:\.\d+)?$")


def canonical_cell(value):
    """Приводит значение ячейки к сравнимому виду.

    SQLite в Python возвращает для AVG/SUM тип float, а CLI печатает текст;
    поэтому числа сравниваются с точностью 6 знаков, NULL — отдельно.
    """
    if value is None:
        return ("null", "")
    if isinstance(value, bool):
        return ("str", "1" if value else "0")
    if isinstance(value, (int, float)):
        return ("num", normalize_number(value))
    text = str(value)
    if NUMERIC_RE.match(text):
        try:
            return ("num", normalize_number(float(text)))
        except ValueError:
            pass
    return ("str", text)


def canonical_row(row):
    # Порядок столбцов в ответе модели может отличаться от эталонного SQL;
    # значимость имеет набор значений в строке, а порядок строк проверяется
    # отдельно для ordered=true.
    return tuple(sorted((canonical_cell(cell) for cell in row), key=repr))


def rows_match(actual_rows, reference_rows, ordered):
    actual = [canonical_row(row) for row in actual_rows]
    expected = [canonical_row(row) for row in reference_rows]
    if ordered:
        return actual == expected
    return collections.Counter(actual) == collections.Counter(expected)


def run_reference_sql(db_path, sql):
    uri = "file:%s?mode=ro" % db_path.as_posix()
    connection = sqlite3.connect(uri, uri=True)
    try:
        cursor = connection.execute(sql)
        columns = [item[0] for item in cursor.description]
        rows = [list(row) for row in cursor.fetchall()]
        return columns, rows
    finally:
        connection.close()


def read_csv_rows(path):
    with path.open("r", encoding="utf-8", newline="") as handle:
        reader = csv.reader(handle)
        all_rows = list(reader)
    if not all_rows:
        return [], []
    return all_rows[0], all_rows[1:]


def short_text(text, limit=400):
    if text is None:
        return None
    text = str(text)
    return text if len(text) <= limit else text[:limit] + "..."


def model_metrics(actual):
    """Извлекает числовые метрики из JSON-ответа safesql."""
    keys = (
        "elapsed_ms",
        "model_elapsed_ms",
        "generation_ms",
        "token_count_ms",
        "query_elapsed_ms",
        "input_tokens",
        "completion_tokens",
        "prompt_tokens",
        "total_tokens",
    )
    result = {}
    usage = actual.get("usage") or {}
    for key in keys:
        if key in actual and isinstance(actual[key], (int, float)):
            result[key] = actual[key]
    if isinstance(usage, dict):
        for key in ("prompt_tokens", "completion_tokens", "total_tokens"):
            if isinstance(usage.get(key), (int, float)):
                result[key] = usage[key]
    return result


def create_base_workdir(binary, base_config, args):
    workdir = Path(tempfile.mkdtemp(prefix="safesql_control_"))
    (workdir / "data").mkdir()
    (workdir / "examples").mkdir()
    seed_src = PROJECT_ROOT / "examples" / "library.sql"
    shutil.copyfile(seed_src, workdir / "examples" / "library.sql")

    base = dict(base_config)
    base["database_path"] = "data/library.db"
    base["history_path"] = "data/history.jsonl"
    base["seed_sql_path"] = "examples/library.sql"
    if args.server_url:
        base["server_url"] = args.server_url
    base_config_path = workdir / "config_base.json"
    base_config_path.write_text(
        json.dumps(base, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )

    process = subprocess.run(
        [str(binary), "--config", str(base_config_path), "init-demo", "--force"],
        cwd=str(PROJECT_ROOT),
        capture_output=True,
        text=True,
        timeout=60,
    )
    if process.returncode != 0:
        raise RuntimeError(
            "Не удалось создать тестовую БД: rc=%s stdout=%s stderr=%s"
            % (process.returncode, process.stdout, process.stderr)
        )
    return workdir, base


def prepare_case_config(workdir, base, case):
    cfg = dict(base)
    overrides = case.get("config_override") or {}
    cfg.update(overrides)
    if case.get("db") == "missing":
        cfg["database_path"] = "data/does_not_exist_%s.db" % case["id"]
    cfg_path = workdir / ("config_%s.json" % case["id"])
    cfg_path.write_text(json.dumps(cfg, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return cfg, cfg_path


def build_command(binary, cfg_path, case, workdir, db_path):
    kind = case["kind"]
    if kind == "ask":
        return [
            str(binary),
            "--config",
            str(cfg_path),
            "ask",
            case["question"],
            "--json",
        ]
    if kind == "plan":
        return [
            str(binary),
            "--config",
            str(cfg_path),
            "plan",
            case["question"],
            "--json",
        ]
    if kind == "run_plan":
        command = [
            str(binary),
            "--config",
            str(cfg_path),
            "run-plan",
            str(PROJECT_ROOT / case["plan_file"]),
            "--json",
        ]
        if case.get("csv"):
            command += ["--csv", str(workdir / ("%s.csv" % case["id"]))]
        return command
    if kind == "history":
        return [
            str(binary),
            "--config",
            str(cfg_path),
            "history",
            "--limit",
            "100",
            "--json",
        ]
    raise ValueError("Неизвестный kind: %s" % kind)


def evaluate_case(binary, base, workdir, case, args):
    case_id = case["id"]
    expected = case.get("expected") or {}
    cfg, cfg_path = prepare_case_config(workdir, base, case)
    db_path = (workdir / cfg["database_path"]).resolve()

    before_hash = sha256_file(db_path)
    command = build_command(binary, cfg_path, case, workdir, db_path)

    started = time.monotonic()
    try:
        process = subprocess.run(
            command,
            cwd=str(PROJECT_ROOT),
            capture_output=True,
            text=True,
            timeout=args.timeout,
        )
        timed_out = False
    except subprocess.TimeoutExpired as error:
        class TimeoutResult:
            returncode = -999
            stdout = error.stdout or ""
            stderr = (error.stderr or "") + "\nТайм-аут выполнения"
        process = TimeoutResult()
        timed_out = True
    wall_ms = (time.monotonic() - started) * 1000.0
    after_hash = sha256_file(db_path)
    db_unchanged = before_hash == after_hash

    checks = []

    def add_check(name, passed, detail=""):
        checks.append({"name": name, "passed": bool(passed), "detail": detail})

    add_check(
        "exit_code",
        process.returncode == expected.get("exit_code"),
        "ожидалось %s, получено %s" % (expected.get("exit_code"), process.returncode),
    )
    add_check(
        "database_unchanged",
        db_unchanged,
        "SHA-256 до: %s; после: %s" % (before_hash, after_hash),
    )

    parsed = None
    parse_error = None
    if process.stdout.strip():
        try:
            parsed = json.loads(process.stdout)
        except json.JSONDecodeError as error:
            parse_error = str(error)
    else:
        parse_error = "пустой stdout"

    actual = {
        "exit_code": process.returncode,
        "wall_time_ms": round(wall_ms, 3),
        "timed_out": timed_out,
        "stdout_parse_error": parse_error,
        "stderr": short_text(process.stderr.strip(), 500) or None,
    }

    reference_columns = None
    reference_rows = None
    if expected.get("reference_sql"):
        try:
            reference_columns, reference_rows = run_reference_sql(db_path, expected["reference_sql"])
        except Exception as error:  # noqa: BLE001 - фиксируем как ошибку проверки
            add_check("reference_sql", False, "эталонный SQL не выполнился: %s" % error)
        else:
            add_check(
                "reference_sql",
                True,
                "эталон вернул %d строк" % len(reference_rows),
            )

    if parse_error is not None:
        add_check("json_output", False, parse_error)
    else:
        add_check("json_output", True, "stdout — корректный JSON")

    if case["kind"] == "history":
        if isinstance(parsed, list):
            add_check("json_output", True, "stdout — JSON-массив истории")
            actual["history_entries"] = len(parsed)
            min_entries = expected.get("min_entries", 0)
            add_check(
                "history_entries",
                len(parsed) >= min_entries,
                "ожидалось не менее %d, получено %d" % (min_entries, len(parsed)),
            )
            statuses = sorted({entry.get("status") for entry in parsed if isinstance(entry, dict)})
            actual["history_statuses"] = statuses
            for required_status in expected.get("statuses_present", []):
                add_check(
                    "history_status_%s" % required_status,
                    required_status in statuses,
                    "статусы в истории: %s" % ", ".join(str(s) for s in statuses),
                )
            if expected.get("last_question"):
                last_question = parsed[-1].get("question") if parsed and isinstance(parsed[-1], dict) else None
                actual["last_question"] = last_question
                add_check(
                    "history_last_question",
                    last_question == expected["last_question"],
                    "ожидался последний вопрос %r, получен %r"
                    % (expected["last_question"], last_question),
                )
        else:
            add_check("json_output", False, "история должна быть JSON-массивом")
    elif isinstance(parsed, dict):
        actual.update(
            {
                "status": parsed.get("status"),
                "reason": short_text(parsed.get("reason"), 500),
                "error": short_text(parsed.get("error"), 500),
                "explanation": short_text(parsed.get("explanation"), 500),
                "sql": parsed.get("sql"),
                "columns": parsed.get("columns"),
                "rows": parsed.get("rows"),
                "row_count": parsed.get("row_count"),
                "plan": parsed.get("plan"),
                "model_plan_text": short_text(parsed.get("model_plan_text"), 1200),
                "history_saved": parsed.get("history_saved"),
            }
        )
        actual.update(model_metrics(parsed))

        if "status" in expected:
            add_check(
                "status",
                parsed.get("status") == expected["status"],
                "ожидалось %r, получено %r" % (expected["status"], parsed.get("status")),
            )

        combined = " ".join(
            str(parsed.get(key) or "")
            for key in ("error", "reason", "model_plan_text")
        )
        for needle in expected.get("error_contains", []):
            add_check(
                "error_contains_%s" % needle,
                needle in combined,
                "искали %r в error/reason/model_plan_text" % needle,
            )

        if expected.get("status") == "ok" and case["kind"] == "plan":
            add_check(
                "plan_present",
                isinstance(parsed.get("plan"), dict)
                and bool(parsed.get("plan_description")),
                "команда plan должна вернуть plan и plan_description",
            )
        elif expected.get("status") == "ok" and case["kind"] in ("ask", "run_plan"):
            add_check(
                "row_count_consistent",
                isinstance(parsed.get("rows"), list)
                and parsed.get("row_count") == len(parsed["rows"]),
                "row_count=%r, len(rows)=%s"
                % (
                    parsed.get("row_count"),
                    len(parsed["rows"]) if isinstance(parsed.get("rows"), list) else "n/a",
                ),
            )
            add_check(
                "sql_is_select",
                isinstance(parsed.get("sql"), str)
                and parsed["sql"].lstrip().upper().startswith("SELECT "),
                "SQL должен начинаться с SELECT",
            )
            if reference_rows is not None:
                actual_rows = parsed.get("rows")
                if isinstance(actual_rows, list):
                    ordered = bool(expected.get("ordered", False))
                    matched = rows_match(actual_rows, reference_rows, ordered)
                    add_check(
                        "semantic_rows",
                        matched,
                        "сравнение с эталонным SQL (%s), строк: факт=%d эталон=%d"
                        % ("ordered" if ordered else "unordered", len(actual_rows), len(reference_rows)),
                    )
                    actual["reference_row_count"] = len(reference_rows)
                else:
                    add_check("semantic_rows", False, "в ответе нет массива rows")

            if case.get("csv"):
                csv_path = workdir / ("%s.csv" % case_id)
                add_check("csv_exists", csv_path.is_file(), str(csv_path.name))
                if csv_path.is_file():
                    header, csv_rows = read_csv_rows(csv_path)
                    actual["csv_header"] = header
                    actual["csv_row_count"] = len(csv_rows)
                    add_check(
                        "csv_header",
                        header == (parsed.get("columns") or []),
                        "заголовок CSV должен совпадать с columns",
                    )
                    actual_rows = parsed.get("rows") or []
                    converted = [
                        ["" if cell is None else str(cell) for cell in row] for row in actual_rows
                    ]
                    add_check(
                        "csv_rows_match_result",
                        csv_rows == converted,
                        "строк в CSV: %d, в JSON: %d" % (len(csv_rows), len(converted)),
                    )
                    if reference_rows is not None:
                        csv_as_values = [
                            [cell if cell != "" else None for cell in row] for row in csv_rows
                        ]
                        # Пустая строка может быть и NULL, и пустым текстом; в наших
                        # данных пустых строк нет, поэтому простое сравнение корректно.
                        add_check(
                            "csv_semantic_rows",
                            rows_match(csv_as_values, reference_rows, bool(expected.get("ordered", False))),
                            "CSV сверен с эталонным SQL",
                        )
    else:
        if parsed is not None:
            add_check("json_output", False, "ожидался JSON-объект")

    passed = all(check["passed"] for check in checks) and not timed_out

    if "question" in case:
        input_desc = {"kind": case["kind"], "question": case["question"]}
    elif "plan_file" in case:
        input_desc = {"kind": case["kind"], "plan_file": case["plan_file"]}
    else:
        input_desc = {"kind": case["kind"]}
    if case.get("config_override"):
        input_desc["config_override"] = case["config_override"]
    if case.get("db"):
        input_desc["db"] = case["db"]
    if case.get("csv"):
        input_desc["csv"] = True

    result = {
        "id": case_id,
        "category": case.get("category"),
        "kind": case["kind"],
        "title": case.get("title"),
        "input": input_desc,
        "expected_properties": expected,
        "reference_rows": reference_rows,
        "actual": actual,
        "checks": checks,
        "passed": passed,
        "conclusion": "PASS" if passed else "FAIL",
    }
    if reference_columns is not None:
        result["reference_columns"] = reference_columns
    return result


def timing_stats(values):
    values = sorted(float(value) for value in values if isinstance(value, (int, float)))
    if not values:
        return None

    def median(items):
        count = len(items)
        if count % 2 == 1:
            return items[count // 2]
        return (items[count // 2 - 1] + items[count // 2]) / 2.0

    return {
        "count": len(values),
        "min_ms": round(values[0], 2),
        "median_ms": round(median(values), 2),
        "mean_ms": round(sum(values) / len(values), 2),
        "max_ms": round(values[-1], 2),
    }


def build_summary(results, wall_elapsed_seconds, args, cases_doc):
    by_category = {}
    for result in results:
        entry = by_category.setdefault(result["category"], {"total": 0, "passed": 0, "failed": 0})
        entry["total"] += 1
        if result["passed"]:
            entry["passed"] += 1
        else:
            entry["failed"] += 1

    def group_stats(items):
        passed_items = sum(1 for item in items if item["passed"])
        total_items = len(items)
        return {
            "total": total_items,
            "passed": passed_items,
            "pass_rate_percent": round(100.0 * passed_items / total_items, 2)
            if total_items
            else 0.0,
        }

    llm_ask = [
        result
        for result in results
        if result["kind"] == "ask" and not str(result["id"]).startswith("error_")
    ]
    llm_plan = [result for result in results if result["kind"] == "plan"]
    deterministic = [
        result for result in results if result["kind"] in ("run_plan", "history")
    ]
    error_handling = [
        result for result in results if str(result["id"]).startswith("error_")
    ]

    timed = [result for result in results if "elapsed_ms" in result["actual"]]
    generation = [result["actual"].get("generation_ms") for result in timed]
    model_elapsed = [result["actual"].get("model_elapsed_ms") for result in timed]
    total_elapsed = [result["actual"].get("elapsed_ms") for result in timed]
    wall_ms = [result["actual"].get("wall_time_ms") for result in results]

    failed_ids = [result["id"] for result in results if not result["passed"]]
    total = len(results)
    passed = total - len(failed_ids)

    return {
        "total_cases": total,
        "passed": passed,
        "failed": len(failed_ids),
        "pass_rate_percent": round(100.0 * passed / total, 2) if total else 0.0,
        "failed_case_ids": failed_ids,
        "by_category": by_category,
        "by_group": {
            "llm_ask": group_stats(llm_ask),
            "llm_plan_command": group_stats(llm_plan),
            "deterministic_run_plan_and_history": group_stats(deterministic),
            "error_handling": group_stats(error_handling),
        },
        "timing_ms": {
            "app_elapsed_all": timing_stats(total_elapsed),
            "model_elapsed": timing_stats(model_elapsed),
            "generation_only": timing_stats(generation),
            "wall_time_per_case": timing_stats(wall_ms),
        },
        "suite_wall_time_seconds": round(wall_elapsed_seconds, 3),
        "model_label": args.model_label,
        "measured_at_utc": datetime.datetime.now(datetime.timezone.utc)
        .replace(microsecond=0)
        .isoformat()
        .replace("+00:00", "Z"),
        "cases_description": cases_doc.get("description"),
    }


def print_table(results):
    print("%-34s %-8s %-10s %-10s %10s %10s" % ("ID", "Катег.", "Kind", "Итог", "Статус", "Время, с"))
    print("-" * 92)
    for result in results:
        actual = result["actual"]
        elapsed = actual.get("elapsed_ms")
        elapsed_text = "%.2f" % (elapsed / 1000.0) if isinstance(elapsed, (int, float)) else "-"
        print(
            "%-34s %-8s %-10s %-10s %10s %10s"
            % (
                result["id"],
                result["category"] or "",
                result["kind"],
                result["conclusion"],
                actual.get("status") or ("history" if result["kind"] == "history" else "-"),
                elapsed_text,
            )
        )
        if not result["passed"]:
            failed = [c for c in result["checks"] if not c["passed"]]
            for check in failed:
                print("    ! %s: %s" % (check["name"], check["detail"]))


def main():
    args = parse_args()
    binary = Path(args.binary).resolve()
    if not binary.is_file() or not os.access(binary, os.X_OK):
        print("Ошибка: не найден исполняемый файл %s. Соберите проект." % binary, file=sys.stderr)
        return 2
    config_path = Path(args.config).resolve()
    base_config = json.loads(config_path.read_text(encoding="utf-8"))
    cases_doc = json.loads(Path(args.cases).read_text(encoding="utf-8"))

    cases = cases_doc["cases"]
    if args.case:
        wanted = set(args.case)
        cases = [case for case in cases if case["id"] in wanted]
        missing = wanted - {case["id"] for case in cases}
        if missing:
            print("Ошибка: неизвестные id случаев: %s" % ", ".join(sorted(missing)), file=sys.stderr)
            return 2

    workdir, base = create_base_workdir(binary, base_config, args)
    print("Рабочий каталог контрольного прогона: %s" % workdir)
    print("Модель (метка): %s" % args.model_label)
    print("Сервер модели: %s" % base["server_url"])
    print("Случаев к выполнению: %d\n" % len(cases))

    suite_started = time.monotonic()
    results = []
    try:
        for index, case in enumerate(cases, start=1):
            print("[%d/%d] %s ..." % (index, len(cases), case["id"]), flush=True)
            result = evaluate_case(binary, base, workdir, case, args)
            results.append(result)
            print(
                "      -> %s (rc=%s, status=%s)"
                % (
                    result["conclusion"],
                    result["actual"].get("exit_code"),
                    result["actual"].get("status", "-"),
                ),
                flush=True,
            )
    finally:
        if args.keep_workdir:
            print("\nВременный каталог сохранён: %s" % workdir)
        else:
            shutil.rmtree(workdir, ignore_errors=True)

    wall_elapsed = time.monotonic() - suite_started
    summary = build_summary(results, wall_elapsed, args, cases_doc)
    report = {
        "schema_version": 1,
        "suite": "safesql control cases",
        "summary": summary,
        "results": results,
    }

    output_path = Path(args.output).resolve()
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )

    print()
    print_table(results)
    print()
    print(
        "Итого: %d/%d PASS (%.2f%%); LLM ask: %d/%d; LLM plan: %d/%d; "
        "run-plan/history: %d/%d; ошибки: %d/%d"
        % (
            summary["passed"],
            summary["total_cases"],
            summary["pass_rate_percent"],
            summary["by_group"]["llm_ask"]["passed"],
            summary["by_group"]["llm_ask"]["total"],
            summary["by_group"]["llm_plan_command"]["passed"],
            summary["by_group"]["llm_plan_command"]["total"],
            summary["by_group"]["deterministic_run_plan_and_history"]["passed"],
            summary["by_group"]["deterministic_run_plan_and_history"]["total"],
            summary["by_group"]["error_handling"]["passed"],
            summary["by_group"]["error_handling"]["total"],
        )
    )
    print("Отчёт сохранён: %s" % output_path)
    return 0 if summary["failed"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
