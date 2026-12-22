#include "safesql/query_plan.hpp"
#include "safesql/schema.hpp"
#include "safesql/sql_builder.hpp"
#include "test_util.hpp"

#include <nlohmann/json.hpp>

#include <string>

using namespace safesql;
using nlohmann::json;

namespace {

QueryPlan plan_from(const std::string& text) {
    return validate_plan(json::parse(text), library_schema(), 50);
}

QueryPlan march_plan() {
    return plan_from(R"({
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
        "order_by": [{"field": "loans_count", "direction": "desc"}],
        "limit": 10
    })");
}

void test_march_sql_and_params() {
    const BuiltQuery built = build_query(march_plan(), library_schema());
    CHECK(built.sql.rfind("SELECT ", 0) == 0);
    CHECK(built.sql.find("FROM \"books\" JOIN \"loans\" ON \"loans\".\"book_id\" = \"books\".\"id\"") !=
          std::string::npos);
    CHECK(built.sql.find("\"loans\".\"loan_date\" BETWEEN ? AND ?") != std::string::npos);
    CHECK(built.sql.find("GROUP BY \"books\".\"title\"") != std::string::npos);
    CHECK(built.sql.find("ORDER BY \"loans_count\" DESC") != std::string::npos);
    CHECK(built.sql.find("LIMIT ?") != std::string::npos);
    CHECK(built.sql.find("2026-03-01") == std::string::npos);
    CHECK(built.sql.find("Мастер") == std::string::npos);
    CHECK_EQ(built.params.size(), std::size_t(3));
    CHECK(std::holds_alternative<std::string>(built.params[0]));
    CHECK_EQ(std::get<std::string>(built.params[0]), std::string("2026-03-01"));
    CHECK_EQ(std::get<std::string>(built.params[1]), std::string("2026-03-31"));
    CHECK(std::holds_alternative<std::int64_t>(built.params[2]));
    CHECK_EQ(std::get<std::int64_t>(built.params[2]), std::int64_t(10));
}

void test_injection_is_parameterized() {
    const QueryPlan plan = plan_from(R"({
        "intent": "query", "reason": "", "explanation": "inj",
        "tables": ["books"],
        "select": [{"field": "books.title", "agg": "none", "alias": "title"}],
        "where": [{"field": "books.title", "op": "eq", "value": "x'; DROP TABLE books; --"}],
        "group_by": [], "order_by": [], "limit": 5
    })");
    const BuiltQuery built = build_query(plan, library_schema());
    CHECK(built.sql.find("DROP") == std::string::npos);
    CHECK(built.sql.find(";") == std::string::npos);
    CHECK(built.sql.find("x'") == std::string::npos);
    CHECK_EQ(built.params.size(), std::size_t(2));
    CHECK_EQ(std::get<std::string>(built.params[0]),
             std::string("x'; DROP TABLE books; --"));
    CHECK_EQ(std::get<std::int64_t>(built.params[1]), std::int64_t(5));
}

void test_three_tables_join() {
    const QueryPlan plan = plan_from(R"({
        "intent": "query", "reason": "", "explanation": "join",
        "tables": ["loans", "books", "members"],
        "select": [{"field": "members.full_name", "agg": "none", "alias": "borrower"}],
        "where": [{"field": "books.title", "op": "eq", "value": "Мастер и Маргарита"}],
        "group_by": ["members.full_name"],
        "order_by": [{"field": "borrower", "direction": "asc"}],
        "limit": 10
    })");
    const BuiltQuery built = build_query(plan, library_schema());
    CHECK(built.sql.find("FROM \"books\"") != std::string::npos);
    CHECK(built.sql.find("JOIN \"loans\" ON \"loans\".\"book_id\" = \"books\".\"id\"") !=
          std::string::npos);
    CHECK(built.sql.find("JOIN \"members\" ON \"loans\".\"member_id\" = \"members\".\"id\"") !=
          std::string::npos);
    CHECK(built.sql.find("GROUP BY \"members\".\"full_name\"") != std::string::npos);
    CHECK(built.sql.find("ORDER BY \"borrower\" ASC") != std::string::npos);
    CHECK_EQ(built.params.size(), std::size_t(2));
}

void test_numeric_and_aggregate_params() {
    const QueryPlan plan = plan_from(R"({
        "intent": "query", "reason": "", "explanation": "avg",
        "tables": ["books"],
        "select": [
            {"field": "books.genre", "agg": "none", "alias": "genre"},
            {"field": "books.pages", "agg": "avg", "alias": "avg_pages"}
        ],
        "where": [{"field": "books.year", "op": "gt", "value": "1900"}],
        "group_by": ["books.genre"],
        "order_by": [{"field": "genre", "direction": "asc"}],
        "limit": 7
    })");
    const BuiltQuery built = build_query(plan, library_schema());
    CHECK(built.sql.find("AVG(\"books\".\"pages\") AS \"avg_pages\"") != std::string::npos);
    CHECK(built.sql.find("\"books\".\"year\" > ?") != std::string::npos);
    CHECK_EQ(built.params.size(), std::size_t(2));
    CHECK_EQ(std::get<std::int64_t>(built.params[0]), std::int64_t(1900));
    CHECK_EQ(std::get<std::int64_t>(built.params[1]), std::int64_t(7));
}

void test_quote_and_reject() {
    CHECK_EQ(quote_identifier("books"), std::string("\"books\""));
    CHECK_EQ(quote_identifier("a\"b"), std::string("\"a\"\"b\""));

    const QueryPlan reject = plan_from(R"({
        "intent": "reject", "reason": "нельзя", "explanation": "",
        "tables": [], "select": [], "where": [], "group_by": [], "order_by": [], "limit": 1
    })");
    CHECK_THROWS_AS(build_query(reject, library_schema()), PlanValidationError);
    CHECK(describe_plan(reject).find("нельзя") != std::string::npos);
    CHECK(describe_plan(march_plan()).find("limit=10") != std::string::npos);
}

} // namespace

int main() {
    return testutil::run_tests("sql_builder_test", {
        {"march SQL and params", test_march_sql_and_params},
        {"injection is parameterized", test_injection_is_parameterized},
        {"three tables join", test_three_tables_join},
        {"numeric and aggregate params", test_numeric_and_aggregate_params},
        {"quote identifier and reject", test_quote_and_reject}
    });
}
