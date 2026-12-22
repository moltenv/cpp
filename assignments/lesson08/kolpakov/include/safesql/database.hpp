#pragma once

#include "safesql/schema.hpp"
#include "safesql/sql_builder.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

struct sqlite3;

namespace safesql {

class DatabaseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct QueryLimits {
    int max_rows = 50;
    long query_timeout_ms = 1000;
    long long max_vm_steps = 200000;
};

struct QueryResult {
    std::vector<std::string> columns;
    std::vector<std::vector<std::optional<std::string>>> rows;
    long long vm_steps = 0;
    double elapsed_ms = 0.0;
};

class Database {
public:
    Database() = default;
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    Database(Database&& other) noexcept;
    Database& operator=(Database&& other) noexcept;

    // Открывает существующий файл SQLite строго в режиме только чтения,
    // включает query_only/defensive и authorizer, разрешающий только SELECT/READ.
    static Database open_readonly(const std::filesystem::path& path);

    void close();
    bool is_open() const;
    sqlite3* raw() const { return db_; }

private:
    explicit Database(sqlite3* db);
    sqlite3* db_ = nullptr;
};

// Сверяет фактическую схему БД с ожидаемым белым списком (таблицы и колонки).
void verify_schema(Database& db, const Schema& schema);

// Выполняет подготовленный параметризованный SELECT с ограничениями
// по строкам, времени и числу шагов виртуальной машины SQLite.
QueryResult execute_query(Database& db, const BuiltQuery& query, const QueryLimits& limits);

// Создаёт демонстрационную БД из SQL-скрипта. Запись идёт во временный файл,
// после успешной проверки схема и внешние ключи проверяются, затем файл
// атомарно заменяет целевой. При ошибке целевая БД не изменяется.
void init_demo_database(const std::filesystem::path& db_path,
                        const std::filesystem::path& seed_sql_path,
                        bool force);

} // namespace safesql
