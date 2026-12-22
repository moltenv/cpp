#include "safesql/config.hpp"
#include "safesql/csv.hpp"
#include "safesql/database.hpp"
#include "safesql/history.hpp"
#include "safesql/http_client.hpp"
#include "safesql/model_client.hpp"
#include "safesql/query_plan.hpp"
#include "safesql/schema.hpp"
#include "safesql/sql_builder.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using json = nlohmann::json;
using namespace safesql;

struct CliError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct ParsedOptions {
    std::vector<std::string> positional;
    std::map<std::string, std::string> values;
    std::set<std::string> flags;
};

ParsedOptions parse_options(const std::vector<std::string>& args,
                            const std::set<std::string>& value_options,
                            const std::set<std::string>& flag_options) {
    ParsedOptions result;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--") {
            for (std::size_t j = i + 1; j < args.size(); ++j) {
                result.positional.push_back(args[j]);
            }
            break;
        }
        if (arg.size() > 1 && arg[0] == '-') {
            if (flag_options.count(arg) != 0) {
                result.flags.insert(arg);
                continue;
            }
            if (value_options.count(arg) != 0) {
                if (i + 1 >= args.size()) {
                    throw CliError("Параметр " + arg + " требует значения");
                }
                result.values[arg] = args[++i];
                continue;
            }
            throw CliError("Неизвестный параметр: " + arg);
        }
        result.positional.push_back(arg);
    }
    return result;
}

std::string trim_copy(const std::string& value) {
    const auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return {};
    }
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(start, end - start + 1);
}

std::string join_question(const std::vector<std::string>& words) {
    std::string question;
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (i > 0) {
            question += ' ';
        }
        question += words[i];
    }
    question = trim_copy(question);
    if (question.empty()) {
        throw CliError("Текст вопроса не должен быть пустым");
    }
    if (question.size() > 1000) {
        throw CliError("Вопрос слишком длинный (максимум 1000 байт)");
    }
    return question;
}

std::size_t utf8_width(const std::string& text) {
    std::size_t width = 0;
    for (unsigned char c : text) {
        if ((c & 0xC0) != 0x80) {
            ++width;
        }
    }
    return width;
}

std::string pad_right(const std::string& text, std::size_t width) {
    const std::size_t current = utf8_width(text);
    if (current >= width) {
        return text;
    }
    return text + std::string(width - current, ' ');
}

void print_json(const json& value) {
    // replace: даже если модель вернула странный текст, JSON-вывод остаётся валидным.
    std::cout << value.dump(2, ' ', false, json::error_handler_t::replace) << '\n';
}

void print_result_table(const json& out) {
    const auto& columns = out.at("columns");
    const auto& rows = out.at("rows");
    if (!columns.is_array() || columns.empty()) {
        std::cout << "(нет столбцов)\n";
        return;
    }

    std::vector<std::size_t> widths(columns.size(), 0);
    for (std::size_t i = 0; i < columns.size(); ++i) {
        widths[i] = utf8_width(columns[i].get<std::string>());
    }

    auto cell_text = [](const json& cell) -> std::string {
        return cell.is_null() ? std::string("NULL") : cell.get<std::string>();
    };

    std::vector<std::vector<std::string>> rendered;
    rendered.reserve(rows.size());
    for (const auto& row : rows) {
        std::vector<std::string> cells;
        cells.reserve(row.size());
        for (std::size_t i = 0; i < row.size() && i < widths.size(); ++i) {
            cells.push_back(cell_text(row[i]));
            widths[i] = std::max(widths[i], utf8_width(cells.back()));
        }
        rendered.push_back(std::move(cells));
    }

    auto print_row = [&](const std::vector<std::string>& cells) {
        for (std::size_t i = 0; i < widths.size(); ++i) {
            if (i > 0) {
                std::cout << " | ";
            }
            std::cout << pad_right(i < cells.size() ? cells[i] : std::string{}, widths[i]);
        }
        std::cout << '\n';
    };

    std::vector<std::string> header;
    header.reserve(columns.size());
    for (const auto& column : columns) {
        header.push_back(column.get<std::string>());
    }
    print_row(header);
    for (std::size_t i = 0; i < widths.size(); ++i) {
        if (i > 0) {
            std::cout << "-+-";
        }
        std::cout << std::string(widths[i], '-');
    }
    std::cout << '\n';
    for (const auto& row : rendered) {
        print_row(row);
    }
}

json rows_to_json(const QueryResult& result) {
    json rows = json::array();
    for (const auto& row : result.rows) {
        json json_row = json::array();
        for (const auto& cell : row) {
            if (cell.has_value()) {
                json_row.push_back(*cell);
            } else {
                json_row.push_back(nullptr);
            }
        }
        rows.push_back(std::move(json_row));
    }
    return rows;
}

json usage_to_json(const TokenUsage& usage) {
    return {
        {"prompt_tokens", usage.prompt_tokens},
        {"completion_tokens", usage.completion_tokens},
        {"total_tokens", usage.total_tokens}
    };
}

double elapsed_since(const std::chrono::steady_clock::time_point& started) {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
}

void print_help(std::ostream& out) {
    out <<
        "safesql — безопасные вопросы к учебной базе библиотеки через локальную LLM\n"
        "\n"
        "Использование:\n"
        "  safesql [--config PATH] <команда> [параметры]\n"
        "\n"
        "Команды:\n"
        "  ask \"<вопрос>\" [--db PATH] [--csv PATH] [--json] [--no-save]\n"
        "      Превратить вопрос в ограниченный JSON-план, проверить его,\n"
        "      выполнить параметризованный SELECT только для чтения и вывести таблицу.\n"
        "  plan \"<вопрос>\" [--json]\n"
        "      Проверить БД и получить/проверить план модели, не выполняя его.\n"
        "  run-plan <plan.json> [--db PATH] [--csv PATH] [--json]\n"
        "      Проверить и выполнить готовый JSON-план без обращения к модели.\n"
        "  init-demo [--force] [--db PATH] [--sql PATH]\n"
        "      Создать/пересоздать демонстрационную базу из examples/library.sql.\n"
        "  schema [--json]\n"
        "      Показать белый список таблиц, полей и связей.\n"
        "  history [--limit N] [--json]\n"
        "      Показать последние сохранённые запросы (JSONL, по умолчанию 10).\n"
        "  help\n"
        "      Показать эту справку.\n"
        "\n"
        "Глобальные параметры:\n"
        "  --config PATH   файл конфигурации (по умолчанию config.json)\n"
        "\n"
        "Пути --db, --csv и путь к plan.json разрешаются относительно текущего каталога;\n"
        "пути внутри config.json — относительно каталога файла конфигурации.\n"
        "\n"
        "Коды возврата:\n"
        "  0 — успешный SELECT или просмотр справки/схемы/истории/плана;\n"
        "  2 — модель штатно отклонила запрос (intent=reject) или план содержит reject;\n"
        "  3 — ответ модели или файл плана не прошёл проверку;\n"
        "  1 — ошибка конфигурации, сети, модели, БД или ввода-вывода.\n";
}

void open_and_verify(const Config& cfg, Database& db) {
    db = Database::open_readonly(cfg.database_path);
    verify_schema(db, library_schema());
}

QueryLimits limits_from_config(const Config& cfg) {
    QueryLimits limits;
    limits.max_rows = cfg.max_rows;
    limits.query_timeout_ms = cfg.query_timeout_ms;
    limits.max_vm_steps = cfg.max_vm_steps;
    return limits;
}

std::filesystem::path resolve_cli_path(const std::string& value) {
    return resolve_path(std::filesystem::current_path(), value);
}

std::string read_text_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw CliError("Не удалось открыть файл: " + path.string());
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad()) {
        throw CliError("Ошибка чтения файла: " + path.string());
    }
    return buffer.str();
}

int cmd_schema(const std::vector<std::string>& args) {
    const auto options = parse_options(args, {}, {"--json"});
    if (!options.positional.empty()) {
        throw CliError("Команда schema не принимает позиционных аргументов");
    }
    const Schema schema = library_schema();
    if (options.flags.count("--json") != 0) {
        json out;
        out["tables"] = json::array();
        for (const auto& table : schema.tables) {
            json t;
            t["name"] = table.name;
            t["columns"] = json::array();
            for (const auto& column : table.columns) {
                json c;
                c["name"] = column.name;
                c["type"] = column_type_name(column.type);
                c["is_date"] = column.is_date;
                c["allowed_values"] = column.allowed_values;
                t["columns"].push_back(std::move(c));
            }
            out["tables"].push_back(std::move(t));
        }
        out["foreign_keys"] = json::array();
        for (const auto& fk : schema.foreign_keys) {
            out["foreign_keys"].push_back({
                {"from", fk.from_table + "." + fk.from_column},
                {"to", fk.to_table + "." + fk.to_column}
            });
        }
        print_json(out);
        return 0;
    }

    std::cout << "Белый список таблиц и полей:\n";
    for (const auto& table : schema.tables) {
        std::cout << "  " << table.name << "(";
        for (std::size_t i = 0; i < table.columns.size(); ++i) {
            if (i > 0) {
                std::cout << ", ";
            }
            const auto& column = table.columns[i];
            std::cout << column.name << " " << column_type_name(column.type);
            if (column.is_date) {
                std::cout << " [date]";
            }
            if (!column.allowed_values.empty()) {
                std::cout << " [";
                for (std::size_t j = 0; j < column.allowed_values.size(); ++j) {
                    if (j > 0) {
                        std::cout << "|";
                    }
                    std::cout << column.allowed_values[j];
                }
                std::cout << "]";
            }
        }
        std::cout << ")\n";
    }
    std::cout << "Внешние ключи:\n";
    for (const auto& fk : schema.foreign_keys) {
        std::cout << "  " << fk.from_table << "." << fk.from_column << " -> "
                  << fk.to_table << "." << fk.to_column << "\n";
    }
    return 0;
}

int cmd_init_demo(const Config& loaded_cfg, const std::vector<std::string>& args) {
    const auto options = parse_options(args, {"--db", "--sql"}, {"--force"});
    if (!options.positional.empty()) {
        throw CliError("Команда init-demo не принимает позиционных аргументов");
    }
    Config cfg = loaded_cfg;
    if (options.values.count("--db") != 0) {
        cfg.database_path = resolve_cli_path(options.values.at("--db"));
    }
    if (options.values.count("--sql") != 0) {
        cfg.seed_sql_path = resolve_cli_path(options.values.at("--sql"));
    }
    const bool force = options.flags.count("--force") != 0;
    init_demo_database(cfg.database_path, cfg.seed_sql_path, force);
    std::cout << "Демонстрационная база создана: " << cfg.database_path.string() << '\n';
    return 0;
}

int cmd_ask(const Config& loaded_cfg, const std::vector<std::string>& args) {
    const auto options = parse_options(args, {"--db", "--csv"}, {"--json", "--no-save"});
    const std::string question = join_question(options.positional);

    const bool json_mode = options.flags.count("--json") != 0;
    const bool save_history = options.flags.count("--no-save") == 0;

    Config cfg = loaded_cfg;
    if (options.values.count("--db") != 0) {
        cfg.database_path = resolve_cli_path(options.values.at("--db"));
    }
    bool has_csv = false;
    std::filesystem::path csv_path;
    if (options.values.count("--csv") != 0) {
        has_csv = true;
        csv_path = resolve_cli_path(options.values.at("--csv"));
    }

    const auto total_started = std::chrono::steady_clock::now();
    json out = json::object();
    out["question"] = question;
    out["model"] = cfg.model;

    try {
        const Schema schema = library_schema();
        Database db;
        // Сначала убеждаемся, что БД доступна только для чтения и совпадает с белым списком.
        open_and_verify(cfg, db);

        const CurlRuntime curl_runtime;
        const RawModelReply reply = request_raw_plan(question, cfg, schema);
        const double model_elapsed_ms = reply.token_count_ms + reply.chat_ms;

        out["input_tokens"] = reply.input_tokens;
        out["usage"] = usage_to_json(reply.usage);
        out["token_count_ms"] = reply.token_count_ms;
        out["generation_ms"] = reply.chat_ms;
        out["model_elapsed_ms"] = model_elapsed_ms;

        HistoryEntry history;
        history.timestamp = utc_timestamp_now();
        history.question = question;
        history.model_elapsed_ms = model_elapsed_ms;
        history.prompt_tokens = reply.usage.prompt_tokens;
        history.completion_tokens = reply.usage.completion_tokens;

        int exit_code = 0;
        try {
            const QueryPlan plan = parse_model_plan(reply.content, schema, cfg.max_rows);
            out["plan"] = plan_to_json(plan);
            out["explanation"] = plan.explanation;

            if (plan.intent == PlanIntent::Reject) {
                out["status"] = "rejected";
                out["reason"] = plan.reason;
                exit_code = 2;
                history.status = "rejected";
                history.reason = plan.reason;
            } else {
                const BuiltQuery built = build_query(plan, schema);
                const QueryResult result = execute_query(db, built, limits_from_config(cfg));
                out["sql"] = built.sql;
                out["columns"] = result.columns;
                out["rows"] = rows_to_json(result);
                out["row_count"] = result.rows.size();
                out["query_vm_steps"] = result.vm_steps;
                out["query_elapsed_ms"] = result.elapsed_ms;
                out["plan_description"] = built.description;

                if (has_csv) {
                    write_csv_file(csv_path, result);
                    out["csv_path"] = csv_path.string();
                }

                out["status"] = "ok";
                history.status = "ok";
                history.reason = plan.explanation;
                history.sql = built.sql;
                history.row_count = static_cast<int>(result.rows.size());
                exit_code = 0;
            }
        } catch (const PlanValidationError& error) {
            out["status"] = "invalid_plan";
            out["reason"] = error.what();
            out["model_plan_text"] = reply.content;
            history.status = "invalid_plan";
            history.reason = error.what();
            exit_code = 3;
        } catch (const ModelOutputError& error) {
            out["status"] = "invalid_plan";
            out["reason"] = error.what();
            out["model_plan_text"] = reply.content;
            history.status = "invalid_plan";
            history.reason = error.what();
            exit_code = 3;
        }

        out["elapsed_ms"] = elapsed_since(total_started);
        history.elapsed_ms = out["elapsed_ms"].get<double>();

        if (save_history) {
            append_history(cfg.history_path, history);
            out["history_saved"] = true;
        } else {
            out["history_saved"] = false;
        }

        if (json_mode) {
            print_json(out);
            return exit_code;
        }

        if (out["status"] == "ok") {
            std::cout << "Вопрос: " << question << '\n';
            std::cout << "Пояснение модели: " << out.value("explanation", "") << '\n';
            std::cout << "План: " << out.value("plan_description", "") << '\n';
            std::cout << "SQL: " << out.value("sql", "") << '\n';
            std::cout << "Результат (" << out["row_count"].get<std::size_t>() << " строк):\n";
            print_result_table(out);
            if (has_csv) {
                std::cout << "CSV сохранён: " << csv_path.string() << '\n';
            }
            std::cout << "Время: модель " << model_elapsed_ms << " мс, запрос "
                      << out.value("query_elapsed_ms", 0.0) << " мс, всего "
                      << out.value("elapsed_ms", 0.0) << " мс\n";
        } else if (out["status"] == "rejected") {
            std::cout << "Запрос отклонён моделью.\n";
            std::cout << "Причина: " << out.value("reason", "") << '\n';
        } else {
            std::cout << "Ответ модели отклонён проверкой плана.\n";
            std::cout << "Причина: " << out.value("reason", "") << '\n';
            std::cout << "Текст плана модели: " << out.value("model_plan_text", "") << '\n';
        }
        return exit_code;
    } catch (const std::exception& error) {
        out["status"] = "error";
        out["error"] = error.what();
        out["elapsed_ms"] = elapsed_since(total_started);
        if (json_mode) {
            print_json(out);
        } else {
            std::cerr << "Ошибка: " << error.what() << '\n';
        }
        return 1;
    }
}

int cmd_plan(const Config& cfg, const std::vector<std::string>& args) {
    const auto options = parse_options(args, {}, {"--json"});
    const std::string question = join_question(options.positional);
    const bool json_mode = options.flags.count("--json") != 0;

    const auto total_started = std::chrono::steady_clock::now();
    json out = json::object();
    out["question"] = question;
    out["model"] = cfg.model;

    try {
        const Schema schema = library_schema();
        Database db;
        // Даже для команды plan проверяем БД до обращения к модели.
        open_and_verify(cfg, db);

        const CurlRuntime runtime;
        const RawModelReply reply = request_raw_plan(question, cfg, schema);
        const double model_elapsed_ms = reply.token_count_ms + reply.chat_ms;

        out["input_tokens"] = reply.input_tokens;
        out["usage"] = usage_to_json(reply.usage);
        out["token_count_ms"] = reply.token_count_ms;
        out["generation_ms"] = reply.chat_ms;
        out["model_elapsed_ms"] = model_elapsed_ms;

        int exit_code = 0;
        try {
            const QueryPlan plan = parse_model_plan(reply.content, schema, cfg.max_rows);
            out["plan"] = plan_to_json(plan);
            if (plan.intent == PlanIntent::Reject) {
                out["status"] = "rejected";
                out["reason"] = plan.reason;
                exit_code = 2;
            } else {
                out["status"] = "ok";
                out["explanation"] = plan.explanation;
                out["plan_description"] = describe_plan(plan);
                exit_code = 0;
            }
        } catch (const PlanValidationError& error) {
            out["status"] = "invalid_plan";
            out["reason"] = error.what();
            out["model_plan_text"] = reply.content;
            exit_code = 3;
        } catch (const ModelOutputError& error) {
            out["status"] = "invalid_plan";
            out["reason"] = error.what();
            out["model_plan_text"] = reply.content;
            exit_code = 3;
        }
        out["elapsed_ms"] = elapsed_since(total_started);

        if (json_mode) {
            print_json(out);
        } else if (out["status"] == "ok") {
            std::cout << "План проверен: " << out.value("plan_description", "") << '\n';
            std::cout << "Пояснение: " << out.value("explanation", "") << '\n';
            std::cout << out["plan"].dump(2, ' ', false, json::error_handler_t::replace)
                      << '\n';
        } else if (out["status"] == "rejected") {
            std::cout << "Модель отклонила запрос: " << out.value("reason", "") << '\n';
        } else {
            std::cout << "План отклонён проверкой: " << out.value("reason", "") << '\n';
        }
        return exit_code;
    } catch (const std::exception& error) {
        out["status"] = "error";
        out["error"] = error.what();
        out["elapsed_ms"] = elapsed_since(total_started);
        if (json_mode) {
            print_json(out);
        } else {
            std::cerr << "Ошибка: " << error.what() << '\n';
        }
        return 1;
    }
}

int cmd_run_plan(const Config& loaded_cfg, const std::vector<std::string>& args) {
    const auto options = parse_options(args, {"--db", "--csv"}, {"--json"});
    if (options.positional.size() != 1) {
        throw CliError("Команда run-plan требует ровно один путь к JSON-файлу плана");
    }
    const bool json_mode = options.flags.count("--json") != 0;
    Config cfg = loaded_cfg;
    if (options.values.count("--db") != 0) {
        cfg.database_path = resolve_cli_path(options.values.at("--db"));
    }
    bool has_csv = false;
    std::filesystem::path csv_path;
    if (options.values.count("--csv") != 0) {
        has_csv = true;
        csv_path = resolve_cli_path(options.values.at("--csv"));
    }

    const auto total_started = std::chrono::steady_clock::now();
    json out = json::object();
    out["plan_file"] = options.positional.front();
    try {
        const Schema schema = library_schema();
        const std::string text = read_text_file(resolve_cli_path(options.positional.front()));
        QueryPlan plan;
        try {
            const json parsed = json::parse(text);
            plan = validate_plan(parsed, schema, cfg.max_rows);
        } catch (const json::parse_error& error) {
            throw PlanValidationError("Файл плана не является корректным JSON: " +
                                      std::string(error.what()));
        }
        out["plan"] = plan_to_json(plan);

        int exit_code = 0;
        if (plan.intent == PlanIntent::Reject) {
            out["status"] = "rejected";
            out["reason"] = plan.reason;
            exit_code = 2;
        } else {
            Database db;
            open_and_verify(cfg, db);
            const BuiltQuery built = build_query(plan, schema);
            const QueryResult result = execute_query(db, built, limits_from_config(cfg));
            out["status"] = "ok";
            out["explanation"] = plan.explanation;
            out["plan_description"] = built.description;
            out["sql"] = built.sql;
            out["columns"] = result.columns;
            out["rows"] = rows_to_json(result);
            out["row_count"] = result.rows.size();
            out["query_vm_steps"] = result.vm_steps;
            out["query_elapsed_ms"] = result.elapsed_ms;
            if (has_csv) {
                write_csv_file(csv_path, result);
                out["csv_path"] = csv_path.string();
            }
            exit_code = 0;
        }
        out["elapsed_ms"] = elapsed_since(total_started);

        if (json_mode) {
            print_json(out);
            return exit_code;
        }
        if (out["status"] == "ok") {
            std::cout << "Пояснение: " << out.value("explanation", "") << '\n';
            std::cout << "План: " << out.value("plan_description", "") << '\n';
            std::cout << "SQL: " << out.value("sql", "") << '\n';
            std::cout << "Результат (" << out["row_count"].get<std::size_t>() << " строк):\n";
            print_result_table(out);
            if (has_csv) {
                std::cout << "CSV сохранён: " << csv_path.string() << '\n';
            }
        } else {
            std::cout << "План отклонён (intent=reject): " << out.value("reason", "") << '\n';
        }
        return exit_code;
    } catch (const PlanValidationError& error) {
        out["status"] = "invalid_plan";
        out["reason"] = error.what();
        out["elapsed_ms"] = elapsed_since(total_started);
        if (json_mode) {
            print_json(out);
        } else {
            std::cout << "План отклонён проверкой: " << error.what() << '\n';
        }
        return 3;
    } catch (const std::exception& error) {
        out["status"] = "error";
        out["error"] = error.what();
        out["elapsed_ms"] = elapsed_since(total_started);
        if (json_mode) {
            print_json(out);
        } else {
            std::cerr << "Ошибка: " << error.what() << '\n';
        }
        return 1;
    }
}

int cmd_history(const Config& cfg, const std::vector<std::string>& args) {
    const auto options = parse_options(args, {"--limit"}, {"--json"});
    if (!options.positional.empty()) {
        throw CliError("Команда history не принимает позиционных аргументов");
    }
    const bool json_mode = options.flags.count("--json") != 0;

    try {
        std::size_t limit = 10;
        if (options.values.count("--limit") != 0) {
            try {
                const long long value = std::stoll(options.values.at("--limit"));
                if (value < 1 || value > 1000) {
                    throw std::out_of_range("range");
                }
                limit = static_cast<std::size_t>(value);
            } catch (const std::exception&) {
                throw CliError("--limit должен быть целым числом от 1 до 1000");
            }
        }

        const auto entries = load_history(cfg.history_path);
        const std::size_t begin = entries.size() > limit ? entries.size() - limit : 0;
        std::vector<HistoryEntry> shown(entries.begin() + static_cast<std::ptrdiff_t>(begin),
                                        entries.end());
        if (json_mode) {
            json out = json::array();
            for (const auto& entry : shown) {
                out.push_back(history_entry_to_json(entry));
            }
            print_json(out);
            return 0;
        }
        if (shown.empty()) {
            std::cout << "История пуста (" << cfg.history_path.string() << ")\n";
            return 0;
        }
        for (const auto& entry : shown) {
            std::cout << entry.timestamp << " | " << entry.status << " | строк: "
                      << entry.row_count << " | " << entry.elapsed_ms << " мс | "
                      << entry.question << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        if (json_mode) {
            json out;
            out["status"] = "error";
            out["error"] = error.what();
            print_json(out);
        } else {
            std::cerr << "Ошибка: " << error.what() << '\n';
        }
        return 1;
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i) {
            args.emplace_back(argv[i]);
        }

        std::string config_path = "config.json";
        std::vector<std::string> filtered;
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (args[i] == "--config") {
                if (i + 1 >= args.size()) {
                    throw CliError("Параметр --config требует значения");
                }
                config_path = args[++i];
            } else if (args[i].rfind("--config=", 0) == 0) {
                config_path = args[i].substr(9);
                if (config_path.empty()) {
                    throw CliError("Параметр --config требует значения");
                }
            } else {
                filtered.push_back(args[i]);
            }
        }

        if (filtered.empty()) {
            print_help(std::cerr);
            return 1;
        }
        for (const auto& arg : filtered) {
            if (arg == "--help" || arg == "-h") {
                print_help(std::cout);
                return 0;
            }
        }

        const std::string command = filtered.front();
        std::vector<std::string> command_args(filtered.begin() + 1, filtered.end());

        if (command == "help") {
            print_help(std::cout);
            return 0;
        }
        if (command == "schema") {
            return cmd_schema(command_args);
        }

        Config cfg;
        try {
            cfg = load_config(config_path);
        } catch (const ConfigFileError& error) {
            std::cerr << "Ошибка конфигурации: " << error.what() << '\n';
            std::cerr << "Скопируйте config.example.json в config.json или укажите --config PATH.\n";
            return 1;
        } catch (const ConfigSyntaxError& error) {
            std::cerr << "Ошибка конфигурации (синтаксис JSON): " << error.what() << '\n';
            return 1;
        } catch (const ConfigValidationError& error) {
            std::cerr << "Ошибка конфигурации: " << error.what() << '\n';
            return 1;
        }

        if (command == "ask") {
            return cmd_ask(cfg, command_args);
        }
        if (command == "plan") {
            return cmd_plan(cfg, command_args);
        }
        if (command == "run-plan") {
            return cmd_run_plan(cfg, command_args);
        }
        if (command == "init-demo") {
            return cmd_init_demo(cfg, command_args);
        }
        if (command == "history") {
            return cmd_history(cfg, command_args);
        }
        throw CliError("Неизвестная команда: " + command + " (используйте `safesql help`)");
    } catch (const std::exception& error) {
        std::cerr << "Ошибка: " << error.what() << '\n';
        return 1;
    }
}
