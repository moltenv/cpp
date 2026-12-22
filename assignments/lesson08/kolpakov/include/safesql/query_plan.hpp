#pragma once

#include "safesql/schema.hpp"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>
#include <vector>

namespace safesql {

class ModelOutputError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class PlanValidationError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

enum class PlanIntent {
    Query,
    Reject
};

enum class Agg {
    None,
    Count,
    Sum,
    Avg,
    Min,
    Max
};

enum class CompareOp {
    Eq,
    Ne,
    Gt,
    Ge,
    Lt,
    Le,
    Like,
    Between
};

enum class Direction {
    Asc,
    Desc
};

struct SelectItem {
    std::string field;
    Agg agg = Agg::None;
    std::string alias;
};

struct WhereCondition {
    std::string field;
    CompareOp op = CompareOp::Eq;
    std::string value;
};

struct OrderItem {
    std::string field;
    Direction direction = Direction::Asc;
};

struct QueryPlan {
    PlanIntent intent = PlanIntent::Query;
    std::string reason;
    std::string explanation;
    std::vector<std::string> tables;
    std::vector<SelectItem> select;
    std::vector<WhereCondition> where;
    std::vector<std::string> group_by;
    std::vector<OrderItem> order_by;
    int limit = 10;
};

const char* agg_to_string(Agg agg);
const char* op_to_string(CompareOp op);
const char* direction_to_string(Direction direction);

// Строгая проверка присланного модели JSON-объекта плана.
// Проверяет типы, отсутствие лишних полей, белый список таблиц/столбцов,
// допустимые операции, типы и диапазоны значений, связность таблиц,
// корректность группировки/сортировки и limit.
QueryPlan validate_plan(const nlohmann::json& root,
                        const Schema& schema,
                        int max_rows);

// Разбирает текст message.content как JSON и валидирует план.
// Бросает ModelOutputError при некорректном JSON и PlanValidationError
// при нарушении схемы/ограничений.
QueryPlan parse_model_plan(const std::string& content,
                           const Schema& schema,
                           int max_rows);

nlohmann::json plan_to_json(const QueryPlan& plan);

} // namespace safesql
