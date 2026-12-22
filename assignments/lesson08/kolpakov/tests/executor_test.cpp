#include "safesql/database.hpp"
#include "safesql/query_plan.hpp"
#include "safesql/schema.hpp"
#include "safesql/sql_builder.hpp"
#include "test_util.hpp"

#include <sqlite3.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace safesql;

namespace {

std::filesystem::path temp_db_path(const std::string& name) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           ("safesql_test_" + name + "_" + std::to_string(stamp) + ".db");
}

QueryPlan plan_from(const std::string& text) {
    return validate_plan(nlohmann::json::parse(text), library_schema(), 50);
}

void test_demo_init_and_readonly_query() {
    const auto db_path = temp_db_path("init");
    const auto seed = std::filesystem::path(SAFESQL_SOURCE_DIR) / "examples/library.sql";
    init_demo_database(db_path, seed, true);

    {
        Database db = Database::open_readonly(db_path);
        verify_schema(db, library_schema());

        const QueryPlan count_plan = plan_from(R"({
            "intent": "query", "reason": "", "explanation": "count",
            "tables": ["books"],
            "select": [{"field": "*", "agg": "count", "alias": "n"}],
            "where": [], "group_by": [], "order_by": [], "limit": 10
        })");
        QueryLimits limits;
        const QueryResult count = execute_query(db, build_query(count_plan, library_schema()), limits);
        CHECK_EQ(count.rows.size(), std::size_t(1));
        CHECK_EQ(count.columns[0], std::string("n"));
        CHECK(count.rows[0][0].has_value());
        CHECK_EQ(*count.rows[0][0], std::string("15"));

        const QueryPlan march = plan_from(R"({
            "intent": "query", "reason": "", "explanation": "март",
            "tables": ["loans", "books"],
            "select": [
                {"field": "books.title", "agg": "none", "alias": "title"},
                {"field": "*", "agg": "count", "alias": "loans_count"}
            ],
            "where": [
                {"field": "loans.loan_date", "op": "between", "value": "2026-03-01..2026-03-31"}
            ],
            "group_by": ["books.title"],
            "order_by": [
                {"field": "loans_count", "direction": "desc"},
                {"field": "title", "direction": "asc"}
            ],
            "limit": 10
        })");
        const QueryResult march_result = execute_query(db, build_query(march, library_schema()), limits);
        CHECK_EQ(march_result.rows.size(), std::size_t(6));
        CHECK_EQ(march_result.columns.size(), std::size_t(2));
        CHECK_EQ(*march_result.rows[0][0], std::string("Мастер и Маргарита"));
        CHECK_EQ(*march_result.rows[0][1], std::string("4"));

        const QueryPlan avg = plan_from(R"({
            "intent": "query", "reason": "", "explanation": "avg",
            "tables": ["books"],
            "select": [
                {"field": "books.genre", "agg": "none", "alias": "genre"},
                {"field": "books.pages", "agg": "avg", "alias": "avg_pages"}
            ],
            "where": [], "group_by": ["books.genre"],
            "order_by": [{"field": "genre", "direction": "asc"}], "limit": 10
        })");
        const QueryResult avg_result = execute_query(db, build_query(avg, library_schema()), limits);
        CHECK_EQ(avg_result.rows.size(), std::size_t(4));
        CHECK(avg_result.vm_steps >= 0);
    }

    // Повторная инициализация без force запрещена.
    CHECK_THROWS_AS(init_demo_database(db_path, seed, false), DatabaseError);

    // Принудительное пересоздание атомарно заменяет существующую базу.
    init_demo_database(db_path, seed, true);
    {
        Database db = Database::open_readonly(db_path);
        verify_schema(db, library_schema());
        QueryLimits limits;
        const QueryPlan count_plan = plan_from(R"({
            "intent": "query", "reason": "", "explanation": "count",
            "tables": ["books"],
            "select": [{"field": "*", "agg": "count", "alias": "n"}],
            "where": [], "group_by": [], "order_by": [], "limit": 10
        })");
        const QueryResult count = execute_query(db, build_query(count_plan, library_schema()), limits);
        CHECK_EQ(*count.rows[0][0], std::string("15"));
    }

    // Неудачная инициализация (битый SQL) не должна портить существующую базу.
    const auto bad_seed = temp_db_path("bad_seed.sql");
    {
        std::ofstream out(bad_seed);
        out << "CREATE TABLE broken(id INTEGER); INSERT INTO missing VALUES (1);\n";
    }
    CHECK_THROWS_AS(init_demo_database(db_path, bad_seed, true), DatabaseError);
    std::filesystem::remove(bad_seed);
    {
        Database db = Database::open_readonly(db_path);
        QueryLimits limits;
        const QueryPlan count_plan = plan_from(R"({
            "intent": "query", "reason": "", "explanation": "count",
            "tables": ["books"],
            "select": [{"field": "*", "agg": "count", "alias": "n"}],
            "where": [], "group_by": [], "order_by": [], "limit": 10
        })");
        const QueryResult count = execute_query(db, build_query(count_plan, library_schema()), limits);
        CHECK_EQ(*count.rows[0][0], std::string("15"));
    }

    std::filesystem::remove(db_path);
}

void test_readonly_blocks_writes_and_pragma() {
    const auto db_path = temp_db_path("readonly");
    const auto seed = std::filesystem::path(SAFESQL_SOURCE_DIR) / "examples/library.sql";
    init_demo_database(db_path, seed, true);
    {
        Database db = Database::open_readonly(db_path);
        QueryLimits limits;
        const std::vector<BuiltQuery> forbidden = {
            {"DELETE FROM books", {}, "delete"},
            {"UPDATE books SET title = 'x'", {}, "update"},
            {"INSERT INTO authors(id, name, country) VALUES (99, 'x', 'y')", {}, "insert"},
            {"DROP TABLE books", {}, "drop"},
            {"CREATE TABLE hacked(x INTEGER)", {}, "create"},
            {"PRAGMA user_version = 1", {}, "pragma"}
        };
        for (const auto& query : forbidden) {
            CHECK_THROWS_AS(execute_query(db, query, limits), DatabaseError);
        }

        // Даже прямой вызов sqlite3_exec через соединение не может изменить БД.
        char* error = nullptr;
        const int rc = sqlite3_exec(db.raw(), "DELETE FROM books", nullptr, nullptr, &error);
        CHECK(rc != SQLITE_OK);
        if (error != nullptr) sqlite3_free(error);

        // Разрешённое чтение продолжает работать.
        const QueryPlan count_plan = plan_from(R"({
            "intent": "query", "reason": "", "explanation": "count",
            "tables": ["books"],
            "select": [{"field": "*", "agg": "count", "alias": "n"}],
            "where": [], "group_by": [], "order_by": [], "limit": 10
        })");
        const QueryResult count = execute_query(db, build_query(count_plan, library_schema()), limits);
        CHECK_EQ(*count.rows[0][0], std::string("15"));

        // Множественные инструкции и несовпадение параметров отклоняются.
        CHECK_THROWS_AS(execute_query(db, {"SELECT 1; SELECT 2", {}, "multi"}, limits),
                        DatabaseError);
        CHECK_THROWS_AS(execute_query(db, {"SELECT ?", {}, "params"}, limits), DatabaseError);
    }
    std::filesystem::remove(db_path);
}

void test_limits() {
    const auto db_path = temp_db_path("limits");
    const auto seed = std::filesystem::path(SAFESQL_SOURCE_DIR) / "examples/library.sql";
    init_demo_database(db_path, seed, true);
    {
        Database db = Database::open_readonly(db_path);

        QueryLimits row_limits;
        row_limits.max_rows = 5;
        CHECK_THROWS_AS(execute_query(db, {"SELECT id FROM books", {}, "rows"}, row_limits),
                        DatabaseError);

        QueryLimits step_limits;
        step_limits.max_vm_steps = 1000;
        bool complexity_thrown = false;
        try {
            (void)execute_query(
                db,
                {"SELECT COUNT(*) FROM loans a, loans b, loans c, loans d, loans e", {}, "steps"},
                step_limits);
        } catch (const DatabaseError& error) {
            complexity_thrown = std::string(error.what()).find("сложности") != std::string::npos;
        }
        CHECK(complexity_thrown);

        QueryLimits time_limits;
        time_limits.max_vm_steps = 1000000000LL;
        time_limits.query_timeout_ms = 1;
        bool timeout_thrown = false;
        try {
            (void)execute_query(
                db,
                {"SELECT COUNT(*) FROM loans a, loans b, loans c, loans d, loans e, loans f", {}, "time"},
                time_limits);
        } catch (const DatabaseError& error) {
            timeout_thrown = std::string(error.what()).find("времени") != std::string::npos;
        }
        CHECK(timeout_thrown);
    }
    std::filesystem::remove(db_path);
}

} // namespace

int main() {
    return testutil::run_tests("executor_test", {
        {"demo init and readonly query", test_demo_init_and_readonly_query},
        {"readonly blocks writes and pragma", test_readonly_blocks_writes_and_pragma},
        {"row, step and time limits", test_limits}
    });
}
