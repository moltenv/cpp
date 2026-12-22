#pragma once

#include "safesql/config.hpp"
#include "safesql/schema.hpp"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

namespace safesql {

class ModelError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct TokenUsage {
    long long prompt_tokens = 0;
    long long completion_tokens = 0;
    long long total_tokens = 0;
};

struct ParsedChatResponse {
    std::string content;
    TokenUsage usage;
};

struct RawModelReply {
    std::string content;
    TokenUsage usage;
    long long input_tokens = 0;
    double token_count_ms = 0.0;
    double chat_ms = 0.0;
};

// Динамическая JSON Schema для response_format (structured output llama-server).
nlohmann::ordered_json build_plan_response_schema(const Schema& schema);

// Системный промпт с описанием схемы БД, правил и примерами.
std::string build_system_prompt(const Schema& schema);

// Полный JSON-запрос к /v1/chat/completions.
nlohmann::ordered_json build_chat_request(const std::string& question,
                                        const Config& config,
                                        const Schema& schema);

// Строгий разбор ответа /v1/chat/completions (content + usage).
ParsedChatResponse parse_chat_response(const std::string& body);

// Строгий разбор ответа /v1/chat/completions/input_tokens.
long long parse_input_tokens_response(const std::string& body);

// Считает токены входа, проверяет бюджет контекста и запрашивает у модели
// текст плана. Сетевые ошибки, тайм-ауты, HTTP-ошибки и неверная структура
// ответа сервера превращаются в ModelError.
RawModelReply request_raw_plan(const std::string& question,
                               const Config& config,
                               const Schema& schema);

} // namespace safesql
