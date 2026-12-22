#pragma once

#include "safesql/query_plan.hpp"
#include "safesql/schema.hpp"

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace safesql {

using SqlParam = std::variant<std::int64_t, double, std::string>;

struct BuiltQuery {
    std::string sql;
    std::vector<SqlParam> params;
    std::string description;
};

// Строит параметризованный SELECT по уже проверенному плану.
// Идентификаторы берутся только из белого списка схемы/валидированных alias
// и заключаются в кавычки; значения передаются только через параметры (?).
BuiltQuery build_query(const QueryPlan& plan, const Schema& schema);

std::string quote_identifier(const std::string& identifier);

// Детерминированное человекочитаемое описание плана (без участия модели).
std::string describe_plan(const QueryPlan& plan);

} // namespace safesql
