#include "safesql/query_plan.hpp"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <set>

namespace safesql {

namespace {

std::string trim_copy(const std::string& value) {
    const auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return {};
    }
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(start, end - start + 1);
}

bool valid_alias(const std::string& alias) {
    if (alias.empty() || alias.size() > 32) {
        return false;
    }
    const auto is_start = [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
    };
    if (!is_start(alias.front())) {
        return false;
    }
    for (char c : alias) {
        const bool ok = is_start(c) || (c >= '0' && c <= '9');
        if (!ok) {
            return false;
        }
    }
    return true;
}

void require_exact_keys(const nlohmann::json& object,
                        const std::set<std::string>& expected,
                        const std::string& context) {
    if (!object.is_object()) {
        throw PlanValidationError(context + " должен быть JSON-объектом");
    }
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (expected.count(it.key()) == 0) {
            throw PlanValidationError(context + ": неизвестное поле '" + it.key() + "'");
        }
    }
    for (const auto& key : expected) {
        if (!object.contains(key)) {
            throw PlanValidationError(context + ": отсутствует обязательное поле '" + key + "'");
        }
    }
}

std::string read_string(const nlohmann::json& object, const char* key,
                        const std::string& context) {
    const auto& value = object.at(key);
    if (!value.is_string()) {
        throw PlanValidationError(context + ": поле '" + key + "' должно быть строкой");
    }
    return value.get<std::string>();
}

int read_int_range(const nlohmann::json& object, const char* key,
                   const std::string& context, int min_value, int max_value) {
    const auto& value = object.at(key);
    if (!value.is_number_integer()) {
        throw PlanValidationError(context + ": поле '" + key + "' должно быть целым числом");
    }
    long long raw = 0;
    try {
        raw = value.get<long long>();
    } catch (const nlohmann::json::exception&) {
        throw PlanValidationError(context + ": поле '" + key + "' вне допустимого диапазона");
    }
    if (raw < min_value || raw > max_value) {
        throw PlanValidationError(context + ": поле '" + key + "' должно быть в диапазоне [" +
                                  std::to_string(min_value) + ", " +
                                  std::to_string(max_value) + "]");
    }
    return static_cast<int>(raw);
}

std::vector<std::string> read_string_array(const nlohmann::json& object,
                                           const char* key,
                                           const std::string& context) {
    const auto& value = object.at(key);
    if (!value.is_array()) {
        throw PlanValidationError(context + ": поле '" + key + "' должно быть массивом");
    }
    std::vector<std::string> result;
    result.reserve(value.size());
    for (const auto& item : value) {
        if (!item.is_string()) {
            throw PlanValidationError(context + ": элементы поля '" + key +
                                      "' должны быть строками");
        }
        result.push_back(item.get<std::string>());
    }
    return result;
}

Agg parse_agg(const std::string& value, const std::string& context) {
    if (value == "none") return Agg::None;
    if (value == "count") return Agg::Count;
    if (value == "sum") return Agg::Sum;
    if (value == "avg") return Agg::Avg;
    if (value == "min") return Agg::Min;
    if (value == "max") return Agg::Max;
    throw PlanValidationError(context + ": недопустимая агрегатная функция '" + value + "'");
}

CompareOp parse_op(const std::string& value, const std::string& context) {
    if (value == "eq") return CompareOp::Eq;
    if (value == "ne") return CompareOp::Ne;
    if (value == "gt") return CompareOp::Gt;
    if (value == "ge") return CompareOp::Ge;
    if (value == "lt") return CompareOp::Lt;
    if (value == "le") return CompareOp::Le;
    if (value == "like") return CompareOp::Like;
    if (value == "between") return CompareOp::Between;
    throw PlanValidationError(context + ": недопустимая операция сравнения '" + value + "'");
}

Direction parse_direction(const std::string& value, const std::string& context) {
    if (value == "asc") return Direction::Asc;
    if (value == "desc") return Direction::Desc;
    throw PlanValidationError(context + ": направление сортировки должно быть 'asc' или 'desc'");
}

QualifiedField require_field(const std::string& text, const Schema& schema,
                             const std::set<std::string>& declared_tables,
                             const std::string& context) {
    const auto parsed = parse_qualified_field(text);
    if (!parsed) {
        throw PlanValidationError(context + ": поле '" + text +
                                  "' должно иметь вид таблица.поле");
    }
    if (!schema.has_table(parsed->table)) {
        throw PlanValidationError(context + ": неизвестная таблица '" + parsed->table + "'");
    }
    if (!schema.has_column(parsed->table, parsed->column)) {
        throw PlanValidationError(context + ": неизвестное поле '" + text + "'");
    }
    if (declared_tables.count(parsed->table) == 0) {
        throw PlanValidationError(context + ": таблица '" + parsed->table +
                                  "' не указана в списке tables");
    }
    return *parsed;
}

bool valid_date(const std::string& text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return false;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (i == 4 || i == 7) continue;
        if (text[i] < '0' || text[i] > '9') return false;
    }
    const int year = std::stoi(text.substr(0, 4));
    const int month = std::stoi(text.substr(5, 2));
    const int day = std::stoi(text.substr(8, 2));
    if (month < 1 || month > 12 || day < 1) {
        return false;
    }
    static const int days_in_month[] = {31, 28, 31, 30, 31, 30,
                                        31, 31, 30, 31, 30, 31};
    int max_day = days_in_month[month - 1];
    const bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
    if (month == 2 && leap) {
        max_day = 29;
    }
    return day <= max_day;
}

bool valid_integer_text(const std::string& text) {
    if (text.empty() || text.size() > 18) {
        return false;
    }
    std::size_t pos = 0;
    if (text[0] == '-') {
        if (text.size() == 1) return false;
        pos = 1;
    }
    for (std::size_t i = pos; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    try {
        (void)std::stoll(text);
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

bool valid_real_text(const std::string& text) {
    if (text.empty() || text.size() > 32) {
        return false;
    }
    errno = 0;
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    return errno == 0 && end != text.c_str() && *end == '\0' && std::isfinite(value);
}

void validate_scalar_value(const std::string& value, const Column& column,
                           CompareOp op, const std::string& context) {
    if (value.empty()) {
        throw PlanValidationError(context + ": значение не должно быть пустым");
    }
    if (value.size() > 200) {
        throw PlanValidationError(context + ": значение длиннее 200 символов");
    }
    for (unsigned char c : value) {
        if (c < 0x20 || c == 0x7f) {
            throw PlanValidationError(context + ": управляющие символы в значении недопустимы");
        }
    }

    if (op == CompareOp::Like) {
        if (column.type != ColumnType::Text) {
            throw PlanValidationError(context + ": операция like допустима только для текстовых полей");
        }
        return;
    }

    if (column.is_date) {
        if (!valid_date(value)) {
            throw PlanValidationError(context + ": ожидается дата в формате YYYY-MM-DD, получено '" +
                                      value + "'");
        }
    }

    if (!column.allowed_values.empty()) {
        bool found = false;
        for (const auto& allowed : column.allowed_values) {
            if (allowed == value) {
                found = true;
                break;
            }
        }
        if (!found) {
            std::string allowed_list;
            for (const auto& allowed : column.allowed_values) {
                if (!allowed_list.empty()) allowed_list += ", ";
                allowed_list += allowed;
            }
            throw PlanValidationError(context + ": недопустимое значение '" + value +
                                      "', разрешены: " + allowed_list);
        }
    }

    switch (column.type) {
        case ColumnType::Integer:
            if (!valid_integer_text(value)) {
                throw PlanValidationError(context + ": поле целочисленное, получено '" +
                                          value + "'");
            }
            break;
        case ColumnType::Real:
            if (!valid_real_text(value)) {
                throw PlanValidationError(context + ": поле вещественное, получено '" +
                                          value + "'");
            }
            break;
        case ColumnType::Text:
            break;
    }
}

void validate_condition_value(const WhereCondition& condition, const Column& column,
                              const std::string& context) {
    if (condition.op == CompareOp::Between) {
        const auto pos = condition.value.find("..");
        if (pos == std::string::npos ||
            condition.value.find("..", pos + 2) != std::string::npos) {
            throw PlanValidationError(context + ": для between значение должно иметь вид 'нижняя..верхняя'");
        }
        const std::string low = condition.value.substr(0, pos);
        const std::string high = condition.value.substr(pos + 2);
        if (low.empty() || high.empty()) {
            throw PlanValidationError(context + ": обе границы between должны быть непустыми");
        }
        validate_scalar_value(low, column, condition.op, context);
        validate_scalar_value(high, column, condition.op, context);
    } else {
        validate_scalar_value(condition.value, column, condition.op, context);
    }
}

} // namespace

const char* agg_to_string(Agg agg) {
    switch (agg) {
        case Agg::None: return "none";
        case Agg::Count: return "count";
        case Agg::Sum: return "sum";
        case Agg::Avg: return "avg";
        case Agg::Min: return "min";
        case Agg::Max: return "max";
    }
    return "none";
}

const char* op_to_string(CompareOp op) {
    switch (op) {
        case CompareOp::Eq: return "eq";
        case CompareOp::Ne: return "ne";
        case CompareOp::Gt: return "gt";
        case CompareOp::Ge: return "ge";
        case CompareOp::Lt: return "lt";
        case CompareOp::Le: return "le";
        case CompareOp::Like: return "like";
        case CompareOp::Between: return "between";
    }
    return "eq";
}

const char* direction_to_string(Direction direction) {
    return direction == Direction::Asc ? "asc" : "desc";
}

QueryPlan validate_plan(const nlohmann::json& root,
                        const Schema& schema,
                        int max_rows) {
    const std::set<std::string> top_keys = {
        "intent", "reason", "explanation", "tables", "select",
        "where", "group_by", "order_by", "limit"
    };
    require_exact_keys(root, top_keys, "План");

    QueryPlan plan;
    const std::string intent_text = read_string(root, "intent", "План");
    if (intent_text == "query") {
        plan.intent = PlanIntent::Query;
    } else if (intent_text == "reject") {
        plan.intent = PlanIntent::Reject;
    } else {
        throw PlanValidationError("План: поле 'intent' должно быть 'query' или 'reject'");
    }

    plan.reason = trim_copy(read_string(root, "reason", "План"));
    plan.explanation = trim_copy(read_string(root, "explanation", "План"));

    plan.tables = read_string_array(root, "tables", "План");
    plan.group_by = read_string_array(root, "group_by", "План");

    const auto& select_json = root.at("select");
    if (!select_json.is_array()) {
        throw PlanValidationError("План: поле 'select' должно быть массивом");
    }
    const auto& where_json = root.at("where");
    if (!where_json.is_array()) {
        throw PlanValidationError("План: поле 'where' должно быть массивом");
    }
    const auto& order_json = root.at("order_by");
    if (!order_json.is_array()) {
        throw PlanValidationError("План: поле 'order_by' должно быть массивом");
    }

    plan.limit = read_int_range(root, "limit", "План", 1, 50);
    if (plan.limit > max_rows) {
        throw PlanValidationError("План: limit=" + std::to_string(plan.limit) +
                                  " превышает допустимый максимум max_rows=" +
                                  std::to_string(max_rows));
    }

    if (plan.intent == PlanIntent::Reject) {
        if (plan.reason.empty()) {
            throw PlanValidationError("План: для reject необходимо непустое поле 'reason'");
        }
        if (plan.reason.size() > 300) {
            throw PlanValidationError("План: причина отказа длиннее 300 символов");
        }
        if (!plan.tables.empty() || !select_json.empty() || !where_json.empty() ||
            !plan.group_by.empty() || !order_json.empty()) {
            throw PlanValidationError(
                "План: при intent='reject' массивы tables/select/where/group_by/order_by должны быть пустыми");
        }
        plan.explanation.clear();
        return plan;
    }

    // --- intent == query ---

    if (plan.tables.empty()) {
        throw PlanValidationError("План: список tables не должен быть пустым");
    }
    if (plan.tables.size() > 4) {
        throw PlanValidationError("План: слишком много таблиц (максимум 4)");
    }
    std::set<std::string> declared_tables;
    for (const auto& table : plan.tables) {
        if (!schema.has_table(table)) {
            throw PlanValidationError("План: неизвестная таблица '" + table + "'");
        }
        if (!declared_tables.insert(table).second) {
            throw PlanValidationError("План: таблица '" + table + "' указана дважды");
        }
    }
    if (!tables_connected(schema, plan.tables)) {
        throw PlanValidationError(
            "План: таблицы " + [&]() {
                std::string list;
                for (const auto& t : plan.tables) {
                    if (!list.empty()) list += ", ";
                    list += t;
                }
                return list;
            }() + " не образуют связный набор по внешним ключам");
    }

    if (select_json.empty()) {
        throw PlanValidationError("План: список select не должен быть пустым");
    }
    if (select_json.size() > 8) {
        throw PlanValidationError("План: слишком много полей в select (максимум 8)");
    }
    std::set<std::string> aliases;
    for (const auto& item_json : select_json) {
        const std::set<std::string> keys = {"field", "agg", "alias"};
        require_exact_keys(item_json, keys, "План: элемент select");
        SelectItem item;
        item.field = trim_copy(read_string(item_json, "field", "План: элемент select"));
        item.agg = parse_agg(read_string(item_json, "agg", "План: элемент select"),
                             "План: элемент select");
        item.alias = trim_copy(read_string(item_json, "alias", "План: элемент select"));
        if (!valid_alias(item.alias)) {
            throw PlanValidationError("План: недопустимый alias '" + item.alias +
                                      "' (латиница, цифры, _, до 32 символов)");
        }
        if (!aliases.insert(item.alias).second) {
            throw PlanValidationError("План: alias '" + item.alias + "' повторяется");
        }
        if (item.field == "*") {
            if (item.agg != Agg::Count) {
                throw PlanValidationError(
                    "План: поле '*' допустимо только с agg='count'");
            }
        } else {
            require_field(item.field, schema, declared_tables, "План: select");
        }
        plan.select.push_back(std::move(item));
    }

    if (where_json.size() > 10) {
        throw PlanValidationError("План: слишком много условий where (максимум 10)");
    }
    for (const auto& item_json : where_json) {
        const std::set<std::string> keys = {"field", "op", "value"};
        require_exact_keys(item_json, keys, "План: элемент where");
        WhereCondition condition;
        condition.field = trim_copy(read_string(item_json, "field", "План: элемент where"));
        condition.op = parse_op(read_string(item_json, "op", "План: элемент where"),
                                "План: элемент where");
        condition.value = trim_copy(read_string(item_json, "value", "План: элемент where"));
        const auto parsed = require_field(condition.field, schema, declared_tables,
                                          "План: where");
        const Column* column = schema.find_column(parsed.table, parsed.column);
        validate_condition_value(condition, *column,
                                 "План: условие для " + condition.field);
        plan.where.push_back(std::move(condition));
    }

    if (plan.group_by.size() > 4) {
        throw PlanValidationError("План: слишком много полей group_by (максимум 4)");
    }
    std::set<std::string> group_fields;
    for (const auto& raw_field : plan.group_by) {
        const std::string field = trim_copy(raw_field);
        require_field(field, schema, declared_tables, "План: group_by");
        if (!group_fields.insert(field).second) {
            throw PlanValidationError("План: поле '" + field + "' в group_by повторяется");
        }
    }
    // Обновляем group_by нормализованными строками.
    plan.group_by.assign(group_fields.begin(), group_fields.end());

    bool has_aggregate = false;
    std::vector<std::string> non_aggregate_fields;
    for (const auto& item : plan.select) {
        if (item.agg == Agg::None) {
            non_aggregate_fields.push_back(item.field);
        } else {
            has_aggregate = true;
        }
    }
    if (has_aggregate && !non_aggregate_fields.empty() && plan.group_by.empty()) {
        throw PlanValidationError(
            "План: при агрегатных функциях и обычных полях в select необходим group_by");
    }
    if (has_aggregate || !plan.group_by.empty()) {
        for (const auto& field : non_aggregate_fields) {
            if (group_fields.count(field) == 0) {
                throw PlanValidationError(
                    "План: поле '" + field +
                    "' из select отсутствует в group_by (требуется при агрегации/группировке)");
            }
        }
    }

    if (order_json.size() > 3) {
        throw PlanValidationError("План: слишком много полей order_by (максимум 3)");
    }
    std::set<std::string> order_fields;
    for (const auto& item_json : order_json) {
        const std::set<std::string> keys = {"field", "direction"};
        require_exact_keys(item_json, keys, "План: элемент order_by");
        OrderItem item;
        item.field = trim_copy(read_string(item_json, "field", "План: элемент order_by"));
        item.direction = parse_direction(
            read_string(item_json, "direction", "План: элемент order_by"),
            "План: элемент order_by");
        if (!order_fields.insert(item.field).second) {
            throw PlanValidationError("План: поле сортировки '" + item.field + "' повторяется");
        }
        if (aliases.count(item.field) == 0) {
            require_field(item.field, schema, declared_tables, "План: order_by");
            if (has_aggregate || !plan.group_by.empty()) {
                // При группировке/агрегации сортировать можно только по alias
                // результата или по полю, входящему в group_by: сортировка по
                // «сырому» агрегируемому полю в SQLite дала бы произвольное значение.
                if (group_fields.count(item.field) == 0) {
                    throw PlanValidationError(
                        "План: сортировка по полю '" + item.field +
                        "' при агрегации/группировке должна использовать alias из select "
                        "или поле из group_by");
                }
            }
        }
        plan.order_by.push_back(std::move(item));
    }

    if (plan.explanation.empty()) {
        plan.explanation = "Запрос по таблицам " + plan.tables.front();
    }
    return plan;
}

QueryPlan parse_model_plan(const std::string& content,
                           const Schema& schema,
                           int max_rows) {
    const std::string trimmed = trim_copy(content);
    if (trimmed.empty()) {
        throw ModelOutputError("Модель вернула пустой ответ");
    }
    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(trimmed);
    } catch (const nlohmann::json::parse_error& error) {
        std::string snippet = trimmed.substr(0, 200);
        throw ModelOutputError("Модель вернула некорректный JSON (" +
                               std::string(error.what()) + "): " + snippet);
    }
    return validate_plan(parsed, schema, max_rows);
}

nlohmann::json plan_to_json(const QueryPlan& plan) {
    nlohmann::json root = nlohmann::json::object();
    root["intent"] = plan.intent == PlanIntent::Query ? "query" : "reject";
    root["reason"] = plan.reason;
    root["explanation"] = plan.explanation;
    root["tables"] = plan.tables;
    root["select"] = nlohmann::json::array();
    for (const auto& item : plan.select) {
        root["select"].push_back({
            {"field", item.field},
            {"agg", agg_to_string(item.agg)},
            {"alias", item.alias}
        });
    }
    root["where"] = nlohmann::json::array();
    for (const auto& condition : plan.where) {
        root["where"].push_back({
            {"field", condition.field},
            {"op", op_to_string(condition.op)},
            {"value", condition.value}
        });
    }
    root["group_by"] = plan.group_by;
    root["order_by"] = nlohmann::json::array();
    for (const auto& item : plan.order_by) {
        root["order_by"].push_back({
            {"field", item.field},
            {"direction", direction_to_string(item.direction)}
        });
    }
    root["limit"] = plan.limit;
    return root;
}

} // namespace safesql
