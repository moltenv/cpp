#include "safesql/query_plan.hpp"
#include "safesql/schema.hpp"
#include "test_util.hpp"

#include <nlohmann/json.hpp>

#include <string>

using namespace safesql;
using nlohmann::json;

namespace {

json valid_query() {
    return json::parse(R"({
        "intent": "query",
        "reason": "",
        "explanation": "Считает выдачи книг за март.",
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
}

json valid_reject() {
    return json::parse(R"({
        "intent": "reject",
        "reason": "Удаление данных запрещено.",
        "explanation": "",
        "tables": [],
        "select": [],
        "where": [],
        "group_by": [],
        "order_by": [],
        "limit": 1
    })");
}

Schema schema() {
    return library_schema();
}

void test_valid_query_plan() {
    const QueryPlan plan = validate_plan(valid_query(), schema(), 50);
    CHECK(plan.intent == PlanIntent::Query);
    CHECK_EQ(plan.tables.size(), std::size_t(2));
    CHECK_EQ(plan.select.size(), std::size_t(2));
    CHECK_EQ(plan.where.size(), std::size_t(1));
    CHECK_EQ(plan.where[0].op, CompareOp::Between);
    CHECK_EQ(plan.limit, 10);
    CHECK_EQ(plan.group_by.size(), std::size_t(1));
    CHECK_EQ(plan.order_by.size(), std::size_t(2));
}

void test_valid_reject_plan() {
    const QueryPlan plan = validate_plan(valid_reject(), schema(), 50);
    CHECK(plan.intent == PlanIntent::Reject);
    CHECK_EQ(plan.reason, std::string("Удаление данных запрещено."));
    CHECK(plan.tables.empty());
}

void test_reject_must_be_empty() {
    auto root = valid_reject();
    root["tables"] = json::array({"books"});
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_reject();
    root["reason"] = "   ";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);
}

void test_unknown_fields_general() {
    auto root = valid_query();
    root["sql"] = "DELETE FROM books";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root.erase("explanation");
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["intent"] = "delete";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);
}

void test_unknown_table_and_column() {
    auto root = valid_query();
    root["tables"] = {"loans", "books", "rating"};
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["select"][0]["field"] = "books.rating";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["where"][0]["field"] = "loans.loan_day";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    // Поле из таблицы, не указанной в tables.
    root = valid_query();
    root["tables"] = {"loans"};
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);
}

void test_disconnected_tables() {
    auto root = json::parse(R"({
        "intent": "query", "reason": "", "explanation": "x",
        "tables": ["authors", "members"],
        "select": [{"field": "authors.name", "agg": "none", "alias": "a"}],
        "where": [], "group_by": [], "order_by": [], "limit": 10
    })");
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);
    CHECK(tables_connected(schema(), {"authors", "books", "loans", "members"}));
    CHECK(!tables_connected(schema(), {"authors", "members"}));
}

void test_select_validation() {
    auto root = valid_query();
    root["select"] = json::array({{{"field", "*"}, {"agg", "none"}, {"alias", "n"}}});
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["select"][0]["agg"] = "median";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["select"][0]["alias"] = "bad alias";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["select"][1]["alias"] = "title";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["select"][0]["field"] = "title";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["select"].push_back({{"field", "books.year"}, {"agg", "none"}, {"alias", "year"}});
    root["group_by"].push_back("books.year");
    CHECK(validate_plan(root, schema(), 50).select.size() == 3);
}

void test_where_validation() {
    auto root = valid_query();
    root["where"][0]["op"] = "in";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["where"][0]["value"] = "2026-03-01";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["where"][0]["value"] = "2026-02-30..2026-03-31";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["where"] = json::array({{{"field", "books.year"}, {"op", "gt"}, {"value", "не число"}}});
    root["select"] = json::array({{{"field", "books.title"}, {"agg", "none"}, {"alias", "title"}}});
    root["group_by"] = json::array();
    root["order_by"] = json::array();
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["where"] = json::array({{{"field", "books.year"}, {"op", "like"}, {"value", "20%"}}});
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["where"] = json::array({{{"field", "loans.status"}, {"op", "eq"}, {"value", "lost"}}});
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    // Инъекция в значении допустима как обычная строка: она будет параметром.
    root = valid_query();
    root["where"] = json::array(
        {{{"field", "books.title"}, {"op", "eq"}, {"value", "x'; DROP TABLE books; --"}}});
    CHECK(validate_plan(root, schema(), 50).where.size() == 1);
}

void test_group_by_validation() {
    auto root = valid_query();
    root["group_by"] = json::array();
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["group_by"] = json::array({"books.genre"});
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    // group_by по alias вместо поля недопустим.
    root = valid_query();
    root["group_by"] = json::array({"title"});
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    // COUNT(*) без обычных полей не требует group_by.
    root = valid_query();
    root["select"] = json::array({{{"field", "*"}, {"agg", "count"}, {"alias", "n"}}});
    root["group_by"] = json::array();
    root["order_by"] = json::array();
    CHECK_EQ(validate_plan(root, schema(), 50).limit, 10);
}

void test_order_by_validation() {
    auto root = valid_query();
    root["order_by"] = json::array({{{"field", "unknown_alias"}, {"direction", "desc"}}});
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["order_by"] = json::array({{{"field", "loans_count"}, {"direction", "up"}}});
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["order_by"] = json::array({{{"field", "books.year"}, {"direction", "asc"}}});
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    // Сортировка по «сырому» агрегируемому полю вместо alias запрещена.
    root = json::parse(R"({
        "intent": "query", "reason": "", "explanation": "x",
        "tables": ["books"],
        "select": [
            {"field": "books.genre", "agg": "none", "alias": "genre"},
            {"field": "books.pages", "agg": "avg", "alias": "avg_pages"}
        ],
        "where": [], "group_by": ["books.genre"],
        "order_by": [{"field": "books.pages", "direction": "desc"}],
        "limit": 10
    })");
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);
    root["order_by"] = json::array({{{"field", "avg_pages"}, {"direction", "desc"}}});
    CHECK_EQ(validate_plan(root, schema(), 50).order_by[0].field, std::string("avg_pages"));

    // Сортировка по полю select без агрегатов допустима.
    root = json::parse(R"({
        "intent": "query", "reason": "", "explanation": "x",
        "tables": ["books"],
        "select": [{"field": "books.title", "agg": "none", "alias": "title"}],
        "where": [], "group_by": [],
        "order_by": [{"field": "books.title", "direction": "asc"}],
        "limit": 5
    })");
    CHECK_EQ(validate_plan(root, schema(), 50).order_by[0].direction, Direction::Asc);
}

void test_limit_validation() {
    auto root = valid_query();
    root["limit"] = 0;
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["limit"] = 51;
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);

    root = valid_query();
    root["limit"] = 10;
    CHECK_THROWS_AS(validate_plan(root, schema(), 5), PlanValidationError);

    root = valid_query();
    root["limit"] = "10";
    CHECK_THROWS_AS(validate_plan(root, schema(), 50), PlanValidationError);
}

void test_parse_model_plan() {
    const Schema s = schema();
    const QueryPlan plan = parse_model_plan(valid_query().dump(), s, 50);
    CHECK(plan.intent == PlanIntent::Query);

    CHECK_THROWS_AS(parse_model_plan("{not json", s, 50), ModelOutputError);
    CHECK_THROWS_AS(parse_model_plan("   ", s, 50), ModelOutputError);
    CHECK_THROWS_AS(parse_model_plan("[]", s, 50), PlanValidationError);
    CHECK_THROWS_AS(parse_model_plan("{\"intent\":\"reject\"}", s, 50), PlanValidationError);
}

void test_qualified_parser() {
    const auto ok = parse_qualified_field("books.title");
    CHECK(ok.has_value());
    CHECK_EQ(ok->table, std::string("books"));
    CHECK_EQ(ok->column, std::string("title"));
    CHECK(!parse_qualified_field("title").has_value());
    CHECK(!parse_qualified_field("books.title.x").has_value());
    CHECK(!parse_qualified_field("books.title;").has_value());
    CHECK(!parse_qualified_field(".title").has_value());
    CHECK(!parse_qualified_field("books.").has_value());
}

} // namespace

int main() {
    return testutil::run_tests("plan_test", {
        {"valid query plan", test_valid_query_plan},
        {"valid reject plan", test_valid_reject_plan},
        {"reject must be empty", test_reject_must_be_empty},
        {"unknown general fields", test_unknown_fields_general},
        {"unknown table and column", test_unknown_table_and_column},
        {"disconnected tables", test_disconnected_tables},
        {"select validation", test_select_validation},
        {"where validation", test_where_validation},
        {"group_by validation", test_group_by_validation},
        {"order_by validation", test_order_by_validation},
        {"limit validation", test_limit_validation},
        {"parse_model_plan JSON errors", test_parse_model_plan},
        {"qualified field parser", test_qualified_parser}
    });
}
