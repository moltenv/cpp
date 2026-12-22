#include "safesql/sql_builder.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>

namespace safesql {

namespace {

const Column& require_column(const Schema& schema, const std::string& field,
                             const std::set<std::string>& tables) {
    const auto parsed = parse_qualified_field(field);
    if (!parsed) {
        throw PlanValidationError("Некорректное имя поля: " + field);
    }
    const auto* column = schema.find_column(parsed->table, parsed->column);
    if (column == nullptr) {
        throw PlanValidationError("Неизвестное поле: " + field);
    }
    if (tables.count(parsed->table) == 0) {
        throw PlanValidationError("Таблица поля не указана в плане: " + parsed->table);
    }
    return *column;
}

std::string qualified_identifier(const std::string& field) {
    const auto parsed = parse_qualified_field(field);
    if (!parsed) {
        throw PlanValidationError("Некорректное имя поля: " + field);
    }
    return quote_identifier(parsed->table) + "." + quote_identifier(parsed->column);
}

SqlParam parse_param(const std::string& text, const Column& column,
                     const std::string& context) {
    if (column.type == ColumnType::Integer) {
        try {
            std::size_t used = 0;
            const long long value = std::stoll(text, &used);
            if (used != text.size()) {
                throw std::invalid_argument("tail");
            }
            return static_cast<std::int64_t>(value);
        } catch (const std::exception&) {
            throw PlanValidationError(context + ": ожидается целое число, получено '" +
                                      text + "'");
        }
    }
    if (column.type == ColumnType::Real) {
        errno = 0;
        char* end = nullptr;
        const double value = std::strtod(text.c_str(), &end);
        if (errno != 0 || end == text.c_str() || *end != '\0' || !std::isfinite(value)) {
            throw PlanValidationError(context + ": ожидается число, получено '" + text + "'");
        }
        return value;
    }
    return text;
}

std::string sql_operator(CompareOp op) {
    switch (op) {
        case CompareOp::Eq: return "=";
        case CompareOp::Ne: return "!=";
        case CompareOp::Gt: return ">";
        case CompareOp::Ge: return ">=";
        case CompareOp::Lt: return "<";
        case CompareOp::Le: return "<=";
        case CompareOp::Like: return "LIKE";
        case CompareOp::Between: return "BETWEEN";
    }
    return "=";
}

std::string agg_sql(Agg agg) {
    switch (agg) {
        case Agg::Count: return "COUNT";
        case Agg::Sum: return "SUM";
        case Agg::Avg: return "AVG";
        case Agg::Min: return "MIN";
        case Agg::Max: return "MAX";
        case Agg::None: return {};
    }
    return {};
}

struct JoinStep {
    std::string table;
    const ForeignKey* fk = nullptr; // nullptr для первой таблицы (FROM)
};

std::vector<JoinStep> plan_joins(const Schema& schema,
                                 const std::vector<std::string>& requested) {
    std::set<std::string> requested_set(requested.begin(), requested.end());
    std::map<std::string, std::vector<std::pair<std::string, std::size_t>>> adjacency;
    for (std::size_t i = 0; i < schema.foreign_keys.size(); ++i) {
        const auto& fk = schema.foreign_keys[i];
        adjacency[fk.from_table].push_back({fk.to_table, i});
        adjacency[fk.to_table].push_back({fk.from_table, i});
    }
    for (auto& entry : adjacency) {
        std::sort(entry.second.begin(), entry.second.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
    }

    std::vector<std::string> sorted = requested;
    std::sort(sorted.begin(), sorted.end());

    std::vector<JoinStep> steps;
    std::set<std::string> visited;
    std::queue<std::string> queue;

    steps.push_back(JoinStep{sorted.front(), nullptr});
    visited.insert(sorted.front());
    queue.push(sorted.front());

    while (!queue.empty()) {
        const std::string current = queue.front();
        queue.pop();
        const auto it = adjacency.find(current);
        if (it == adjacency.end()) {
            continue;
        }
        for (const auto& [neighbor, fk_index] : it->second) {
            if (requested_set.count(neighbor) == 0 || visited.count(neighbor) != 0) {
                continue;
            }
            visited.insert(neighbor);
            queue.push(neighbor);
            steps.push_back(JoinStep{neighbor, &schema.foreign_keys[fk_index]});
        }
    }

    if (visited.size() != requested_set.size()) {
        throw PlanValidationError("Таблицы плана не образуют связный набор по внешним ключам");
    }
    return steps;
}

} // namespace

std::string quote_identifier(const std::string& identifier) {
    std::string result = "\"";
    for (char c : identifier) {
        if (c == '"') {
            result += "\"\"";
        } else {
            result += c;
        }
    }
    result += '"';
    return result;
}

BuiltQuery build_query(const QueryPlan& plan, const Schema& schema) {
    if (plan.intent != PlanIntent::Query) {
        throw PlanValidationError("Нельзя построить SELECT для плана с intent='reject'");
    }

    const std::set<std::string> declared_tables(plan.tables.begin(), plan.tables.end());
    if (declared_tables.size() != plan.tables.size() || declared_tables.empty()) {
        throw PlanValidationError("Некорректный список таблиц плана");
    }
    for (const auto& table : plan.tables) {
        if (!schema.has_table(table)) {
            throw PlanValidationError("Неизвестная таблица: " + table);
        }
    }

    BuiltQuery built;

    // FROM / JOIN.
    const auto steps = plan_joins(schema, plan.tables);
    built.sql = "SELECT ";

    // SELECT.
    if (plan.select.empty()) {
        throw PlanValidationError("Пустой список select");
    }
    std::set<std::string> aliases;
    for (std::size_t i = 0; i < plan.select.size(); ++i) {
        const auto& item = plan.select[i];
        if (item.alias.empty()) {
            throw PlanValidationError("Пустой alias в select");
        }
        if (!aliases.insert(item.alias).second) {
            throw PlanValidationError("Повторяющийся alias: " + item.alias);
        }
        std::string expression;
        if (item.field == "*") {
            if (item.agg != Agg::Count) {
                throw PlanValidationError("Поле '*' допустимо только с count");
            }
            expression = "COUNT(*)";
        } else {
            (void)require_column(schema, item.field, declared_tables);
            if (item.agg == Agg::None) {
                expression = qualified_identifier(item.field);
            } else {
                expression = std::string(agg_sql(item.agg)) + "(" +
                             qualified_identifier(item.field) + ")";
            }
        }
        if (i > 0) built.sql += ", ";
        built.sql += expression + " AS " + quote_identifier(item.alias);
    }

    built.sql += " FROM " + quote_identifier(steps.front().table);
    for (std::size_t i = 1; i < steps.size(); ++i) {
        const auto& step = steps[i];
        const ForeignKey& fk = *step.fk;
        // Ориентация условия всегда одинаковая: дочерняя таблица -> родительская.
        const std::string condition =
            quote_identifier(fk.from_table) + "." + quote_identifier(fk.from_column) +
            " = " + quote_identifier(fk.to_table) + "." + quote_identifier(fk.to_column);
        built.sql += " JOIN " + quote_identifier(step.table) + " ON " + condition;
    }

    // WHERE.
    if (!plan.where.empty()) {
        built.sql += " WHERE ";
        for (std::size_t i = 0; i < plan.where.size(); ++i) {
            const auto& condition = plan.where[i];
            const Column& column = require_column(schema, condition.field, declared_tables);
            if (i > 0) built.sql += " AND ";
            built.sql += qualified_identifier(condition.field) + " ";
            if (condition.op == CompareOp::Between) {
                const auto pos = condition.value.find("..");
                if (pos == std::string::npos) {
                    throw PlanValidationError("Некорректное значение between: " +
                                              condition.value);
                }
                const std::string low = condition.value.substr(0, pos);
                const std::string high = condition.value.substr(pos + 2);
                built.sql += "BETWEEN ? AND ?";
                built.params.push_back(parse_param(low, column, "between"));
                built.params.push_back(parse_param(high, column, "between"));
            } else {
                built.sql += sql_operator(condition.op) + " ?";
                built.params.push_back(parse_param(condition.value, column, "where"));
            }
        }
    }

    // GROUP BY.
    if (!plan.group_by.empty()) {
        built.sql += " GROUP BY ";
        for (std::size_t i = 0; i < plan.group_by.size(); ++i) {
            (void)require_column(schema, plan.group_by[i], declared_tables);
            if (i > 0) built.sql += ", ";
            built.sql += qualified_identifier(plan.group_by[i]);
        }
    }

    // ORDER BY.
    if (!plan.order_by.empty()) {
        built.sql += " ORDER BY ";
        for (std::size_t i = 0; i < plan.order_by.size(); ++i) {
            const auto& item = plan.order_by[i];
            if (i > 0) built.sql += ", ";
            if (aliases.count(item.field) != 0) {
                built.sql += quote_identifier(item.field);
            } else {
                (void)require_column(schema, item.field, declared_tables);
                built.sql += qualified_identifier(item.field);
            }
            built.sql += item.direction == Direction::Asc ? " ASC" : " DESC";
        }
    }

    // LIMIT всегда передаётся параметром.
    built.sql += " LIMIT ?";
    if (plan.limit < 1) {
        throw PlanValidationError("limit должен быть положительным");
    }
    built.params.push_back(static_cast<std::int64_t>(plan.limit));

    built.description = describe_plan(plan);
    return built;
}

std::string describe_plan(const QueryPlan& plan) {
    if (plan.intent == PlanIntent::Reject) {
        return "Отказ от выполнения запроса: " + plan.reason;
    }
    std::string result = "SELECT по таблицам: ";
    for (std::size_t i = 0; i < plan.tables.size(); ++i) {
        if (i > 0) result += ", ";
        result += plan.tables[i];
    }
    result += "; полей: " + std::to_string(plan.select.size());
    result += "; условий: " + std::to_string(plan.where.size());
    if (!plan.group_by.empty()) {
        result += "; группировка: " + std::to_string(plan.group_by.size());
    }
    if (!plan.order_by.empty()) {
        result += "; сортировка: " + std::to_string(plan.order_by.size());
    }
    result += "; limit=" + std::to_string(plan.limit);
    return result;
}

} // namespace safesql
