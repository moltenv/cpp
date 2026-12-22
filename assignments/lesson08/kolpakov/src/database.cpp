#include "safesql/database.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <type_traits>
#include <utility>
#include <variant>

namespace safesql {

namespace {

std::string sqlite_error(sqlite3* db, const std::string& prefix) {
    const char* message = db != nullptr ? sqlite3_errmsg(db) : "нет соединения";
    return prefix + ": " + (message != nullptr ? message : "неизвестная ошибка SQLite");
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw DatabaseError("Не удалось открыть SQL-файл: " + path.string());
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad()) {
        throw DatabaseError("Ошибка чтения SQL-файла: " + path.string());
    }
    return buffer.str();
}

void exec_sql(sqlite3* db, const std::string& sql, const std::string& context) {
    char* error = nullptr;
    const int rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &error);
    if (rc != SQLITE_OK) {
        std::string message = error != nullptr ? error : sqlite3_errmsg(db);
        if (error != nullptr) {
            sqlite3_free(error);
        }
        throw DatabaseError(context + ": " + message);
    }
}

void verify_schema_raw(sqlite3* db, const Schema& schema) {
    for (const auto& table : schema.tables) {
        const std::string sql = "PRAGMA table_info(" + quote_identifier(table.name) + ")";
        sqlite3_stmt* raw_stmt = nullptr;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &raw_stmt, nullptr) != SQLITE_OK) {
            throw DatabaseError(sqlite_error(db, "Не удалось прочитать схему таблицы " +
                                                    table.name));
        }
        std::set<std::string> columns;
        while (true) {
            const int rc = sqlite3_step(raw_stmt);
            if (rc == SQLITE_ROW) {
                const auto* name = reinterpret_cast<const char*>(sqlite3_column_text(raw_stmt, 1));
                if (name != nullptr) {
                    columns.insert(name);
                }
            } else if (rc == SQLITE_DONE) {
                break;
            } else {
                const std::string message = sqlite_error(db, "Ошибка чтения схемы таблицы " +
                                                                 table.name);
                sqlite3_finalize(raw_stmt);
                throw DatabaseError(message);
            }
        }
        sqlite3_finalize(raw_stmt);

        if (columns.empty()) {
            throw DatabaseError("Схема базы не соответствует ожидаемой: нет таблицы '" +
                                table.name + "'");
        }
        for (const auto& column : table.columns) {
            if (columns.count(column.name) == 0) {
                throw DatabaseError("Схема базы не соответствует ожидаемой: в таблице '" +
                                    table.name + "' нет столбца '" + column.name + "'");
            }
        }
    }
}

int authorizer_callback(void*, int action, const char* arg1, const char*,
                        const char*, const char*) {
    switch (action) {
        case SQLITE_SELECT:
        case SQLITE_READ:
        case SQLITE_FUNCTION:
            return SQLITE_OK;
        case SQLITE_PRAGMA:
            // Разрешаем только чтение метаданных таблицы (используется verify_schema).
            if (arg1 != nullptr && std::string(arg1) == "table_info") {
                return SQLITE_OK;
            }
            return SQLITE_DENY;
        default:
            return SQLITE_DENY;
    }
}

struct ProgressState {
    std::chrono::steady_clock::time_point started;
    long timeout_ms = 1000;
    long long max_vm_steps = 200000;
    long long calls = 0;
    long long interval = 1000;
    std::string abort_reason;
};

int progress_callback(void* raw_state) {
    auto* state = static_cast<ProgressState*>(raw_state);
    ++state->calls;
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - state->started);
    if (elapsed.count() > state->timeout_ms) {
        state->abort_reason = "timeout";
        return 1;
    }
    if (state->calls * state->interval > state->max_vm_steps) {
        state->abort_reason = "steps";
        return 1;
    }
    return 0;
}

struct ProgressGuard {
    sqlite3* db = nullptr;
    ProgressGuard(sqlite3* connection, ProgressState* state) : db(connection) {
        sqlite3_progress_handler(db, static_cast<int>(state->interval),
                                 progress_callback, state);
    }
    ~ProgressGuard() {
        if (db != nullptr) {
            sqlite3_progress_handler(db, 0, nullptr, nullptr);
        }
    }
    ProgressGuard(const ProgressGuard&) = delete;
    ProgressGuard& operator=(const ProgressGuard&) = delete;
};

std::string format_cell(sqlite3_stmt* stmt, int column) {
    switch (sqlite3_column_type(stmt, column)) {
        case SQLITE_NULL:
            return {};
        case SQLITE_INTEGER:
            return std::to_string(sqlite3_column_int64(stmt, column));
        case SQLITE_FLOAT: {
            const auto* text = sqlite3_column_text(stmt, column);
            const int bytes = sqlite3_column_bytes(stmt, column);
            return text != nullptr ? std::string(reinterpret_cast<const char*>(text),
                                                 static_cast<std::size_t>(bytes))
                                   : std::string{};
        }
        case SQLITE_TEXT: {
            const auto* text = sqlite3_column_text(stmt, column);
            const int bytes = sqlite3_column_bytes(stmt, column);
            return text != nullptr ? std::string(reinterpret_cast<const char*>(text),
                                                 static_cast<std::size_t>(bytes))
                                   : std::string{};
        }
        case SQLITE_BLOB: {
            const int bytes = sqlite3_column_bytes(stmt, column);
            return "<blob " + std::to_string(bytes) + " bytes>";
        }
        default:
            return {};
    }
}

} // namespace

Database::Database(sqlite3* db) : db_(db) {}

Database::~Database() {
    close();
}

Database::Database(Database&& other) noexcept : db_(other.db_) {
    other.db_ = nullptr;
}

Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        close();
        db_ = other.db_;
        other.db_ = nullptr;
    }
    return *this;
}

void Database::close() {
    if (db_ != nullptr) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool Database::is_open() const {
    return db_ != nullptr;
}

Database Database::open_readonly(const std::filesystem::path& path) {
    sqlite3* raw = nullptr;
    const int flags = SQLITE_OPEN_READONLY;
    const int rc = sqlite3_open_v2(path.string().c_str(), &raw, flags, nullptr);
    if (rc != SQLITE_OK) {
        std::string message = "Не удалось открыть базу данных в режиме только чтения '" +
                              path.string() + "'";
        if (raw != nullptr) {
            message += ": " + std::string(sqlite3_errmsg(raw));
            sqlite3_close(raw);
        }
        throw DatabaseError(message);
    }

    Database db(raw);
    sqlite3_extended_result_codes(raw, 1);
    int old_defensive = 0;
    sqlite3_db_config(raw, SQLITE_DBCONFIG_DEFENSIVE, 1, &old_defensive);
    exec_sql(raw, "PRAGMA query_only = ON;", "Не удалось включить режим только чтения");
    exec_sql(raw, "PRAGMA trusted_schema = OFF;", "Не удалось отключить trusted_schema");
    sqlite3_set_authorizer(raw, authorizer_callback, nullptr);
    return db;
}

void verify_schema(Database& db, const Schema& schema) {
    if (!db.is_open()) {
        throw DatabaseError("База данных не открыта");
    }
    verify_schema_raw(db.raw(), schema);
}

QueryResult execute_query(Database& db, const BuiltQuery& query, const QueryLimits& limits) {
    if (!db.is_open()) {
        throw DatabaseError("База данных не открыта");
    }
    if (limits.max_rows < 1 || limits.query_timeout_ms < 1 || limits.max_vm_steps < 1) {
        throw DatabaseError("Некорректные ограничения выполнения запроса");
    }

    const auto started = std::chrono::steady_clock::now();
    sqlite3_stmt* raw_stmt = nullptr;
    const char* tail = nullptr;
    const int prepare_rc = sqlite3_prepare_v2(db.raw(), query.sql.c_str(), -1,
                                              &raw_stmt, &tail);
    if (prepare_rc != SQLITE_OK) {
        throw DatabaseError(sqlite_error(db.raw(), "Не удалось подготовить запрос"));
    }
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw_stmt, sqlite3_finalize);
    if (tail != nullptr) {
        while (*tail == ' ' || *tail == '\t' || *tail == '\r' || *tail == '\n') {
            ++tail;
        }
        if (*tail != '\0') {
            throw DatabaseError("Запрос содержит несколько SQL-инструкций");
        }
    }

    for (std::size_t i = 0; i < query.params.size(); ++i) {
        const int index = static_cast<int>(i) + 1;
        int rc = SQLITE_OK;
        std::visit([&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, std::int64_t>) {
                rc = sqlite3_bind_int64(stmt.get(), index, value);
            } else if constexpr (std::is_same_v<T, double>) {
                rc = sqlite3_bind_double(stmt.get(), index, value);
            } else {
                rc = sqlite3_bind_text(stmt.get(), index, value.c_str(),
                                       static_cast<int>(value.size()), SQLITE_TRANSIENT);
            }
        }, query.params[i]);
        if (rc != SQLITE_OK) {
            throw DatabaseError(sqlite_error(db.raw(), "Не удалось привязать параметр запроса"));
        }
    }
    if (sqlite3_bind_parameter_count(stmt.get()) != static_cast<int>(query.params.size())) {
        throw DatabaseError("Число параметров запроса не совпадает с числом заполнителей");
    }

    QueryResult result;
    const int column_count = sqlite3_column_count(stmt.get());
    result.columns.reserve(static_cast<std::size_t>(column_count));
    for (int i = 0; i < column_count; ++i) {
        const char* name = sqlite3_column_name(stmt.get(), i);
        result.columns.emplace_back(name != nullptr ? name : "");
    }

    ProgressState state;
    state.started = started;
    state.timeout_ms = limits.query_timeout_ms;
    state.max_vm_steps = limits.max_vm_steps;
    {
        ProgressGuard guard(db.raw(), &state);
        while (true) {
            const int rc = sqlite3_step(stmt.get());
            if (rc == SQLITE_ROW) {
                if (static_cast<int>(result.rows.size()) >= limits.max_rows) {
                    throw DatabaseError("Результат превышает допустимое число строк max_rows=" +
                                        std::to_string(limits.max_rows));
                }
                std::vector<std::optional<std::string>> row;
                row.reserve(static_cast<std::size_t>(column_count));
                for (int column = 0; column < column_count; ++column) {
                    if (sqlite3_column_type(stmt.get(), column) == SQLITE_NULL) {
                        row.emplace_back(std::nullopt);
                    } else {
                        row.emplace_back(format_cell(stmt.get(), column));
                    }
                }
                result.rows.push_back(std::move(row));
            } else if (rc == SQLITE_DONE) {
                break;
            } else if (rc == SQLITE_INTERRUPT) {
                if (state.abort_reason == "timeout") {
                    throw DatabaseError("Превышен лимит времени выполнения запроса (" +
                                        std::to_string(limits.query_timeout_ms) + " мс)");
                }
                if (state.abort_reason == "steps") {
                    throw DatabaseError("Превышен лимит сложности запроса (vm_steps=" +
                                        std::to_string(limits.max_vm_steps) + ")");
                }
                throw DatabaseError(sqlite_error(db.raw(), "Запрос прерван"));
            } else {
                throw DatabaseError(sqlite_error(db.raw(), "Ошибка выполнения запроса"));
            }
        }
    }

    result.vm_steps = state.calls * state.interval;
    result.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    return result;
}

void init_demo_database(const std::filesystem::path& db_path,
                        const std::filesystem::path& seed_sql_path,
                        bool force) {
    if (!force && std::filesystem::exists(db_path)) {
        throw DatabaseError("База данных уже существует: " + db_path.string() +
                            " (используйте --force для пересоздания)");
    }

    const std::string script = read_file(seed_sql_path);

    const auto parent = db_path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            throw DatabaseError("Не удалось создать каталог для базы '" + parent.string() +
                                "': " + ec.message());
        }
    }

    // Уникальное временное имя рядом с целевым файлом: замена происходит
    // в том же каталоге и на POSIX выполняется атомарным rename(2).
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path temp_path =
        db_path.string() + ".init." + std::to_string(stamp) + ".tmp";
    std::error_code ec;

    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(temp_path.string().c_str(), &raw,
                                   SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (rc != SQLITE_OK) {
        std::string message = "Не удалось создать временную базу: " + temp_path.string();
        if (raw != nullptr) {
            message += ": " + std::string(sqlite3_errmsg(raw));
            sqlite3_close(raw);
        }
        throw DatabaseError(message);
    }

    auto cleanup_temp = [&]() {
        if (raw != nullptr) {
            sqlite3_close(raw);
            raw = nullptr;
        }
        std::error_code remove_ec;
        std::filesystem::remove(temp_path, remove_ec);
    };

    try {
        exec_sql(raw, "PRAGMA foreign_keys = ON;", "Не удалось включить внешние ключи");
        exec_sql(raw, script, "Ошибка выполнения демонстрационного SQL");

        // Проверка ссылочной целостности после заполнения.
        sqlite3_stmt* fk_stmt = nullptr;
        if (sqlite3_prepare_v2(raw, "PRAGMA foreign_key_check;", -1, &fk_stmt, nullptr) != SQLITE_OK) {
            throw DatabaseError(sqlite_error(raw, "Не удалось проверить внешние ключи"));
        }
        const int fk_rc = sqlite3_step(fk_stmt);
        sqlite3_finalize(fk_stmt);
        if (fk_rc == SQLITE_ROW) {
            throw DatabaseError("Демонстрационные данные нарушают ссылочную целостность");
        }
        if (fk_rc != SQLITE_DONE) {
            throw DatabaseError(sqlite_error(raw, "Ошибка проверки внешних ключей"));
        }

        verify_schema_raw(raw, library_schema());

        if (sqlite3_close(raw) != SQLITE_OK) {
            throw DatabaseError("Не удалось корректно закрыть временную базу");
        }
        raw = nullptr;
    } catch (...) {
        cleanup_temp();
        throw;
    }

    // На Linux std::filesystem::rename заменяет существующий файл атомарно:
    // читатель увидит либо старую базу целиком, либо новую базу целиком.
    // При ошибке исходный целевой файл не удаляется.
    std::filesystem::rename(temp_path, db_path, ec);
    if (ec) {
        std::error_code remove_temp_ec;
        std::filesystem::remove(temp_path, remove_temp_ec);
        throw DatabaseError("Не удалось атомарно заменить базу данных '" + db_path.string() +
                            "': " + ec.message());
    }
}

} // namespace safesql
