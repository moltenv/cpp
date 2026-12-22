#include "safesql/config.hpp"
#include "safesql/model_client.hpp"
#include "safesql/schema.hpp"
#include "test_util.hpp"

#include <nlohmann/json.hpp>

#include <string>

using namespace safesql;
using nlohmann::json;

namespace {

Config test_config() {
    Config cfg;
    cfg.server_url = "http://127.0.0.1:8080";
    cfg.model = "local-model";
    cfg.context_size = 4096;
    cfg.max_tokens = 300;
    cfg.temperature = 0.0;
    return cfg;
}

void test_schema_forces_whitelist_and_strictness() {
    const json schema = build_plan_response_schema(library_schema());
    CHECK_EQ(schema.at("type").get<std::string>(), std::string("object"));
    CHECK_EQ(schema.at("additionalProperties").get<bool>(), false);
    CHECK_EQ(schema.at("required").size(), std::size_t(9));
    CHECK(schema.at("required").dump().find("\"sql\"") == std::string::npos);

    // В перечислениях только поля белого списка.
    const auto& select_props = schema.at("properties").at("select").at("items").at("properties");
    const auto& select_enum = select_props.at("field").at("enum");
    CHECK(select_enum.dump().find("books.title") != std::string::npos);
    CHECK(select_enum.dump().find("books.rating") == std::string::npos);
    CHECK(select_enum.dump().find("\"*\"") != std::string::npos);

    const auto& table_enum = schema.at("properties").at("tables").at("items").at("enum");
    CHECK_EQ(table_enum.size(), std::size_t(4));
    CHECK(table_enum.dump().find("users") == std::string::npos);

    // Поля where не должны допускать "*".
    const auto& where_enum = schema.at("properties").at("where").at("items").at("properties")
                                    .at("field").at("enum");
    CHECK(where_enum.dump().find("\"*\"") == std::string::npos);

    // Каждый объект имеет additionalProperties=false.
    CHECK_EQ(select_props.size(), std::size_t(3));
    CHECK_EQ(schema.at("properties").at("select").at("items").at("additionalProperties").get<bool>(),
             false);
    CHECK_EQ(schema.at("properties").at("where").at("items").at("additionalProperties").get<bool>(),
             false);
    CHECK_EQ(schema.at("properties").at("order_by").at("items").at("additionalProperties").get<bool>(),
             false);
}

void test_schema_preserves_semantic_field_order() {
    // Грамматика structured output в llama-server наследует порядок свойств
    // JSON Schema. Если использовать обычный nlohmann::json (std::map),
    // поля идут по алфавиту, и небольшие модели заметно чаще ошибаются.
    const auto schema = build_plan_response_schema(library_schema());
    const std::string dumped = schema.dump();
    const char* fields[] = {"\"intent\":{", "\"reason\":{", "\"explanation\":{", "\"tables\":{",
                            "\"select\":{", "\"where\":{", "\"group_by\":{", "\"order_by\":{",
                            "\"limit\":{"};
    std::size_t previous = 0;
    bool first = true;
    for (const char* field : fields) {
        const std::size_t position = dumped.find(field);
        CHECK(position != std::string::npos);
        if (!first) {
            CHECK(position > previous);
        }
        previous = position;
        first = false;
    }

    const Config cfg = test_config();
    const std::string request = build_chat_request("Сколько всего книг?", cfg, library_schema()).dump();
    const std::size_t intent_position = request.find("\"properties\":{\"intent\":");
    const std::size_t limit_position = request.find("\"limit\":{\"type\":\"integer\"");
    CHECK(intent_position != std::string::npos);
    CHECK(limit_position != std::string::npos);
    CHECK(intent_position < limit_position);
}

void test_system_prompt_mentions_schema_and_rules() {
    const std::string prompt = build_system_prompt(library_schema());
    CHECK(prompt.find("books(id, title, author_id") != std::string::npos);
    CHECK(prompt.find("loans.book_id -> books.id") != std::string::npos);
    CHECK(prompt.find("2026-03-01..2026-03-31") != std::string::npos);
    CHECK(prompt.find("\"intent\":\"reject\"") != std::string::npos);
    CHECK(prompt.find("Мастер и Маргарита") != std::string::npos);
    CHECK(prompt.size() > 2000);
    CHECK(prompt.size() < 12000);
}

void test_chat_request_structure() {
    const Config cfg = test_config();
    const json request = build_chat_request("Сколько всего книг?", cfg, library_schema());
    CHECK_EQ(request.at("model").get<std::string>(), std::string("local-model"));
    CHECK_EQ(request.at("stream").get<bool>(), false);
    CHECK_EQ(request.at("max_tokens").get<int>(), 300);
    CHECK(request.at("temperature").is_number());
    CHECK_EQ(request.at("messages").size(), std::size_t(2));
    CHECK_EQ(request.at("messages")[0].at("role").get<std::string>(), std::string("system"));
    CHECK_EQ(request.at("messages")[1].at("role").get<std::string>(), std::string("user"));
    CHECK_EQ(request.at("messages")[1].at("content").get<std::string>(),
             std::string("Вопрос: Сколько всего книг?"));
    CHECK_EQ(request.at("response_format").at("type").get<std::string>(),
             std::string("json_schema"));
    CHECK_EQ(request.at("response_format").at("json_schema").at("strict").get<bool>(), true);
    CHECK_EQ(request.at("response_format").at("json_schema").at("name").get<std::string>(),
             std::string("query_plan"));
}

void test_parse_chat_response() {
    const std::string body = R"({
        "choices": [{"message": {"role": "assistant", "content": "{\"intent\":\"reject\"}"}}],
        "usage": {"prompt_tokens": 120, "completion_tokens": 34, "total_tokens": 154}
    })";
    const ParsedChatResponse parsed = parse_chat_response(body);
    CHECK_EQ(parsed.content, std::string("{\"intent\":\"reject\"}"));
    CHECK_EQ(parsed.usage.prompt_tokens, 120LL);
    CHECK_EQ(parsed.usage.completion_tokens, 34LL);
    CHECK_EQ(parsed.usage.total_tokens, 154LL);

    CHECK_THROWS_AS(parse_chat_response("not json"), ModelError);
    CHECK_THROWS_AS(parse_chat_response("{}"), ModelError);
    CHECK_THROWS_AS(parse_chat_response(R"({"choices":[]})"), ModelError);
    CHECK_THROWS_AS(parse_chat_response(R"({"choices":[{"message":{}}]})"), ModelError);
    CHECK_THROWS_AS(parse_chat_response(
                        R"({"choices":[{"message":{"content":"x"}}]})"),
                    ModelError);
    CHECK_THROWS_AS(parse_chat_response(
                        R"({"choices":[{"message":{"content":123}}],"usage":{"prompt_tokens":1,"completion_tokens":1,"total_tokens":2}})"),
                    ModelError);
    CHECK_THROWS_AS(parse_chat_response(
                        R"({"choices":[{"message":{"content":"x"}}],"usage":{"prompt_tokens":-1,"completion_tokens":1,"total_tokens":0}})"),
                    ModelError);
}

void test_parse_input_tokens_response() {
    CHECK_EQ(parse_input_tokens_response(R"({"input_tokens":1735})"), 1735LL);
    CHECK_EQ(parse_input_tokens_response(R"({"input_tokens":0})"), 0LL);
    CHECK_THROWS_AS(parse_input_tokens_response("oops"), ModelError);
    CHECK_THROWS_AS(parse_input_tokens_response("{}"), ModelError);
    CHECK_THROWS_AS(parse_input_tokens_response(R"({"input_tokens":"12"})"), ModelError);
    CHECK_THROWS_AS(parse_input_tokens_response(R"({"input_tokens":-5})"), ModelError);
    CHECK_THROWS_AS(parse_input_tokens_response(R"({"input_tokens":1.5})"), ModelError);
}

} // namespace

int main() {
    return testutil::run_tests("model_client_test", {
        {"response schema whitelist and strictness", test_schema_forces_whitelist_and_strictness},
        {"response schema preserves field order", test_schema_preserves_semantic_field_order},
        {"system prompt mentions schema and rules", test_system_prompt_mentions_schema_and_rules},
        {"chat request structure", test_chat_request_structure},
        {"parse chat response", test_parse_chat_response},
        {"parse input tokens response", test_parse_input_tokens_response}
    });
}
