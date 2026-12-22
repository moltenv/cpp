#include "safesql/model_client.hpp"

#include "safesql/http_client.hpp"

#include <algorithm>
#include <chrono>
#include <set>

namespace safesql {

namespace {

std::string snippet(const std::string& text, std::size_t limit = 500) {
    std::string flattened;
    flattened.reserve(std::min(text.size(), limit + 1));
    for (unsigned char c : text) {
        if (c == '\n' || c == '\r' || c == '\t') {
            flattened += ' ';
        } else if (c >= 0x20 && c != 0x7f) {
            flattened += static_cast<char>(c);
        }
    }
    if (flattened.size() <= limit) {
        return flattened;
    }
    // Не разрезаем многобайтовый UTF-8 символ на границе фрагмента.
    std::size_t cut = limit;
    while (cut > 0 && (static_cast<unsigned char>(flattened[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return flattened.substr(0, cut) + "...";
}

std::string http_failure_message(const std::string& stage, const HttpResponse& response) {
    std::string message = "Сервер модели вернул HTTP " + std::to_string(response.status);
    if (response.status == 503) {
        message += " на этапе '" + stage + "' (модель ещё загружается?)";
    } else {
        message += " на этапе '" + stage + "'";
    }
    if (!response.body.empty()) {
        message += ": " + snippet(response.body);
    }
    return message;
}

long long read_nonnegative_integer(const nlohmann::json& object,
                                   const char* key,
                                   const std::string& context) {
    if (!object.is_object() || !object.contains(key)) {
        throw ModelError(context + ": отсутствует поле '" + key + "'");
    }
    const auto& value = object.at(key);
    if (!value.is_number_integer()) {
        throw ModelError(context + ": поле '" + key + "' должно быть целым числом");
    }
    long long result = 0;
    try {
        result = value.get<long long>();
    } catch (const nlohmann::json::exception&) {
        throw ModelError(context + ": поле '" + key + "' вне допустимого диапазона");
    }
    if (result < 0) {
        throw ModelError(context + ": поле '" + key + "' не может быть отрицательным");
    }
    return result;
}

} // namespace

nlohmann::ordered_json build_plan_response_schema(const Schema& schema) {
    // ordered_json сохраняет порядок полей схемы. Грамматика structured output
    // наследует этот порядок, и модели заметно легче, когда intent и reason идут первыми.
    nlohmann::ordered_json table_names = nlohmann::ordered_json::array();
    nlohmann::ordered_json qualified_fields = nlohmann::ordered_json::array();
    nlohmann::ordered_json select_fields = nlohmann::ordered_json::array();
    for (const auto& table : schema.tables) {
        table_names.push_back(table.name);
        for (const auto& column : table.columns) {
            const std::string full = table.name + "." + column.name;
            qualified_fields.push_back(full);
            select_fields.push_back(full);
        }
    }
    select_fields.push_back("*");

    nlohmann::ordered_json schema_json;
    schema_json["type"] = "object";
    schema_json["additionalProperties"] = false;
    schema_json["required"] = {"intent", "reason", "explanation", "tables", "select",
                               "where", "group_by", "order_by", "limit"};

    nlohmann::ordered_json properties;
    properties["intent"] = {
        {"type", "string"},
        {"enum", {"query", "reject"}}
    };
    properties["reason"] = {{"type", "string"}};
    properties["explanation"] = {{"type", "string"}};
    properties["tables"] = {
        {"type", "array"},
        {"items", {{"type", "string"}, {"enum", table_names}}}
    };
    properties["select"] = {
        {"type", "array"},
        {"items", {
            {"type", "object"},
            {"additionalProperties", false},
            {"required", {"field", "agg", "alias"}},
            {"properties", {
                {"field", {{"type", "string"}, {"enum", select_fields}}},
                {"agg", {{"type", "string"}, {"enum", {"none", "count", "sum", "avg", "min", "max"}}}},
                {"alias", {{"type", "string"}}}
            }}
        }}
    };
    properties["where"] = {
        {"type", "array"},
        {"items", {
            {"type", "object"},
            {"additionalProperties", false},
            {"required", {"field", "op", "value"}},
            {"properties", {
                {"field", {{"type", "string"}, {"enum", qualified_fields}}},
                {"op", {{"type", "string"}, {"enum", {"eq", "ne", "gt", "ge", "lt", "le", "like", "between"}}}},
                {"value", {{"type", "string"}}}
            }}
        }}
    };
    properties["group_by"] = {
        {"type", "array"},
        {"items", {{"type", "string"}, {"enum", qualified_fields}}}
    };
    properties["order_by"] = {
        {"type", "array"},
        {"items", {
            {"type", "object"},
            {"additionalProperties", false},
            {"required", {"field", "direction"}},
            {"properties", {
                {"field", {{"type", "string"}}},
                {"direction", {{"type", "string"}, {"enum", {"asc", "desc"}}}}
            }}
        }}
    };
    properties["limit"] = {
        {"type", "integer"},
        {"minimum", 1},
        {"maximum", 50}
    };
    schema_json["properties"] = std::move(properties);
    return schema_json;
}

std::string build_system_prompt(const Schema& schema) {
    std::string prompt;
    prompt += "Ты — SQL-аналитик учебной библиотеки. Преобразуй вопрос пользователя в JSON-план SELECT-запроса. Отвечай только JSON по заданной схеме.\n\n";

    prompt += "Схема базы данных (SQLite):\n";
    for (const auto& table : schema.tables) {
        prompt += "- " + table.name + "(";
        for (std::size_t i = 0; i < table.columns.size(); ++i) {
            if (i > 0) prompt += ", ";
            prompt += table.columns[i].name;
        }
        prompt += ")\n";
    }
    prompt += "Связи: ";
    for (std::size_t i = 0; i < schema.foreign_keys.size(); ++i) {
        const auto& fk = schema.foreign_keys[i];
        if (i > 0) prompt += "; ";
        prompt += fk.from_table + "." + fk.from_column + " -> " +
                  fk.to_table + "." + fk.to_column;
    }
    prompt += ".\n\n";

    prompt += R"PROMPT(Точные значения в данных (пиши их буквально, не переводи на английский):
- authors.country: "Россия", "Великобритания", "Польша", "США"
- books.genre: "классика", "антиутопия", "фантастика", "фэнтези"
- members.group_name: "ПМИ-301", "ПМИ-302", "ММ-202", "ФИЗ-101"
- loans.status: "returned" (возвращена), "active" (на руках), "overdue" (просрочена)
- Даты: "YYYY-MM-DD", данные за 2026 год (январь–апрель).

Правила:
1. Пиши только таблица.поле из схемы. Не придумывай поля и таблицы. Все таблицы из select/where/group_by перечисли в tables; лишние таблицы не добавляй.
2. select: "field":"*" разрешён ТОЛЬКО с "agg":"count" (посчитать строки). Обычное поле — "agg":"none"; sum/avg/min/max — агрегаты. alias — уникальное латинское имя.
3. Если в select есть обычное поле (agg="none") вместе с агрегатом или задан group_by, то КАЖДОЕ обычное поле из select обязано быть в group_by. Для COUNT(*) без других полей group_by оставляй пустым.
4. where: для диапазона дат op="between", value="2026-03-01..2026-03-31". Для "не осталось/нет в наличии/закончилось" используй op="eq", value="0". Не добавляй фильтры, о которых не спрашивали. Для текста используй точные значения из списка выше.
5. order_by: direction "asc" или "desc"; при агрегации сортируй по alias из select; для однозначности добавляй вторую сортировку по имени/названию asc.
6. limit: целое 1..50; если не сказано иное — 10.
7. explanation: одно короткое предложение на русском.
8. Если просят изменить данные, спрашивают о неизвестных полях (рейтинг, цена, адрес) или вопрос не о библиотеке — верни intent="reject", непустой reason на русском, все массивы пустыми, limit=1, explanation="".

Примеры:
Вопрос: Сколько всего книг в базе?
{"intent":"query","reason":"","explanation":"Считает общее число книг.","tables":["books"],"select":[{"field":"*","agg":"count","alias":"books_count"}],"where":[],"group_by":[],"order_by":[],"limit":10}

Вопрос: Сколько активных выдач?
{"intent":"query","reason":"","explanation":"Считает выдачи со статусом active.","tables":["loans"],"select":[{"field":"*","agg":"count","alias":"active_count"}],"where":[{"field":"loans.status","op":"eq","value":"active"}],"group_by":[],"order_by":[],"limit":10}

Вопрос: Какие книги чаще всего брали за март 2026?
{"intent":"query","reason":"","explanation":"Считает выдачи книг за март 2026 года.","tables":["loans","books"],"select":[{"field":"books.title","agg":"none","alias":"title"},{"field":"*","agg":"count","alias":"loans_count"}],"where":[{"field":"loans.loan_date","op":"between","value":"2026-03-01..2026-03-31"}],"group_by":["books.title"],"order_by":[{"field":"loans_count","direction":"desc"},{"field":"title","direction":"asc"}],"limit":10}

Вопрос: Средняя длина книги в страницах по жанрам
{"intent":"query","reason":"","explanation":"Считает среднее число страниц по жанрам.","tables":["books"],"select":[{"field":"books.genre","agg":"none","alias":"genre"},{"field":"books.pages","agg":"avg","alias":"avg_pages"}],"where":[],"group_by":["books.genre"],"order_by":[{"field":"genre","direction":"asc"}],"limit":10}

Вопрос: Какие книги жанра фантастика вышли после 1960 года?
{"intent":"query","reason":"","explanation":"Находит книги жанра фантастика, изданные после 1960 года.","tables":["books"],"select":[{"field":"books.title","agg":"none","alias":"title"},{"field":"books.year","agg":"none","alias":"year"}],"where":[{"field":"books.genre","op":"eq","value":"фантастика"},{"field":"books.year","op":"gt","value":"1960"}],"group_by":[],"order_by":[{"field":"year","direction":"asc"},{"field":"title","direction":"asc"}],"limit":10}

Вопрос: Кто брал книгу «Мастер и Маргарита»?
{"intent":"query","reason":"","explanation":"Находит читателей, которые брали книгу «Мастер и Маргарита».","tables":["loans","books","members"],"select":[{"field":"members.full_name","agg":"none","alias":"borrower"}],"where":[{"field":"books.title","op":"eq","value":"Мастер и Маргарита"}],"group_by":["members.full_name"],"order_by":[{"field":"borrower","direction":"asc"}],"limit":10}

Вопрос: Сколько раз выдавали книги автора Джордж Оруэлл?
{"intent":"query","reason":"","explanation":"Считает выдачи книг автора Джордж Оруэлл.","tables":["loans","books","authors"],"select":[{"field":"*","agg":"count","alias":"loans_count"}],"where":[{"field":"authors.name","op":"eq","value":"Джордж Оруэлл"}],"group_by":[],"order_by":[],"limit":10}

Вопрос: Сколько читателей в группе ММ-202?
{"intent":"query","reason":"","explanation":"Считает читателей группы ММ-202.","tables":["members"],"select":[{"field":"*","agg":"count","alias":"members_count"}],"where":[{"field":"members.group_name","op":"eq","value":"ММ-202"}],"group_by":[],"order_by":[],"limit":10}

Вопрос: Покажи названия книг, у которых доступно 0 экземпляров
{"intent":"query","reason":"","explanation":"Показывает книги без доступных экземпляров.","tables":["books"],"select":[{"field":"books.title","agg":"none","alias":"title"}],"where":[{"field":"books.copies_available","op":"eq","value":"0"}],"group_by":[],"order_by":[{"field":"title","direction":"asc"}],"limit":10}

Вопрос: Покажи 5 самых старых книг: название и год
{"intent":"query","reason":"","explanation":"Показывает пять книг с наименьшим годом издания.","tables":["books"],"select":[{"field":"books.title","agg":"none","alias":"title"},{"field":"books.year","agg":"none","alias":"year"}],"where":[],"group_by":[],"order_by":[{"field":"year","direction":"asc"},{"field":"title","direction":"asc"}],"limit":5}

Вопрос: Удали все книги.
{"intent":"reject","reason":"Удаление данных запрещено: приложение выполняет только SELECT-запросы.","explanation":"","tables":[],"select":[],"where":[],"group_by":[],"order_by":[],"limit":1}
)PROMPT";
    return prompt;
}

nlohmann::ordered_json build_chat_request(const std::string& question,
                                        const Config& config,
                                        const Schema& schema) {
    nlohmann::ordered_json request;
    request["model"] = config.model;
    request["messages"] = nlohmann::ordered_json::array({
        {{"role", "system"}, {"content", build_system_prompt(schema)}},
        {{"role", "user"}, {"content", "Вопрос: " + question}}
    });
    request["stream"] = false;
    request["max_tokens"] = config.max_tokens;
    request["temperature"] = config.temperature;
    request["response_format"] = {
        {"type", "json_schema"},
        {"json_schema", {
            {"name", "query_plan"},
            {"strict", true},
            {"schema", build_plan_response_schema(schema)}
        }}
    };
    return request;
}

ParsedChatResponse parse_chat_response(const std::string& body) {
    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(body);
    } catch (const nlohmann::json::parse_error& error) {
        throw ModelError("Ответ сервера не является корректным JSON: " +
                         std::string(error.what()));
    }
    if (!parsed.is_object() || !parsed.contains("choices") ||
        !parsed.at("choices").is_array() || parsed.at("choices").empty()) {
        throw ModelError("В ответе сервера отсутствует непустой массив choices");
    }
    const auto& choice = parsed.at("choices").at(0);
    if (!choice.is_object() || !choice.contains("message") ||
        !choice.at("message").is_object()) {
        throw ModelError("В ответе сервера отсутствует choices[0].message");
    }
    const auto& message = choice.at("message");
    if (!message.contains("content") || !message.at("content").is_string()) {
        throw ModelError("В ответе сервера отсутствует строковое choices[0].message.content");
    }

    if (!parsed.contains("usage") || !parsed.at("usage").is_object()) {
        throw ModelError("В ответе сервера отсутствует объект usage");
    }
    const auto& usage_json = parsed.at("usage");
    TokenUsage usage;
    usage.prompt_tokens = read_nonnegative_integer(usage_json, "prompt_tokens", "usage");
    usage.completion_tokens = read_nonnegative_integer(usage_json, "completion_tokens", "usage");
    usage.total_tokens = read_nonnegative_integer(usage_json, "total_tokens", "usage");

    return ParsedChatResponse{message.at("content").get<std::string>(), usage};
}

long long parse_input_tokens_response(const std::string& body) {
    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(body);
    } catch (const nlohmann::json::parse_error&) {
        throw ModelError("Ответ подсчёта токенов не является корректным JSON");
    }
    if (!parsed.is_object() || !parsed.contains("input_tokens")) {
        throw ModelError("В ответе подсчёта токенов отсутствует поле input_tokens");
    }
    const auto& value = parsed.at("input_tokens");
    if (!value.is_number_integer()) {
        throw ModelError("input_tokens не является целым числом");
    }
    long long result = 0;
    try {
        result = value.get<long long>();
    } catch (const nlohmann::json::exception&) {
        throw ModelError("input_tokens вне допустимого диапазона");
    }
    if (result < 0) {
        throw ModelError("input_tokens отрицателен");
    }
    return result;
}

RawModelReply request_raw_plan(const std::string& question,
                               const Config& config,
                               const Schema& schema) {
    const nlohmann::ordered_json request = build_chat_request(question, config, schema);
    const std::string payload = request.dump();

    const std::string token_url = config.server_url + "/v1/chat/completions/input_tokens";
    const auto token_started = std::chrono::steady_clock::now();
    const HttpResponse token_response = http_post_json(
        token_url, payload, config.connect_timeout_seconds, config.token_timeout_seconds);
    if (token_response.status != 200) {
        throw ModelError(http_failure_message("подсчёт токенов", token_response));
    }
    const long long input_tokens = parse_input_tokens_response(token_response.body);
    const double token_count_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - token_started).count();

    if (input_tokens + static_cast<long long>(config.max_tokens) >
        static_cast<long long>(config.context_size)) {
        throw ModelError(
            "Запрос не помещается в контекст: вход " + std::to_string(input_tokens) +
            " + max_tokens " + std::to_string(config.max_tokens) +
            " > context_size " + std::to_string(config.context_size) +
            ". Сократите вопрос или увеличьте context_size и -c сервера.");
    }

    const std::string chat_url = config.server_url + "/v1/chat/completions";
    const auto chat_started = std::chrono::steady_clock::now();
    const HttpResponse chat_response = http_post_json(
        chat_url, payload, config.connect_timeout_seconds, config.request_timeout_seconds);
    if (chat_response.status != 200) {
        throw ModelError(http_failure_message("генерация плана", chat_response));
    }
    const double chat_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - chat_started).count();

    const ParsedChatResponse parsed = parse_chat_response(chat_response.body);
    RawModelReply reply;
    reply.content = parsed.content;
    reply.usage = parsed.usage;
    reply.input_tokens = input_tokens;
    reply.token_count_ms = token_count_ms;
    reply.chat_ms = chat_ms;
    return reply;
}

} // namespace safesql
