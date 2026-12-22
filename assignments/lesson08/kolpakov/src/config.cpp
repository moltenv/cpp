#include "safesql/config.hpp"

#include <fstream>
#include <limits>
#include <set>

namespace safesql {

namespace {

void require_object(const nlohmann::json& root) {
    if (!root.is_object()) {
        throw ConfigValidationError("Корень конфигурации должен быть JSON-объектом");
    }
}

void ensure_known_keys(const nlohmann::json& root) {
    static const std::set<std::string> known = {
        "server_url",
        "model",
        "context_size",
        "max_tokens",
        "temperature",
        "connect_timeout_seconds",
        "request_timeout_seconds",
        "token_timeout_seconds",
        "database_path",
        "history_path",
        "seed_sql_path",
        "max_rows",
        "query_timeout_ms",
        "max_vm_steps"
    };
    for (auto it = root.begin(); it != root.end(); ++it) {
        if (known.count(it.key()) == 0) {
            throw ConfigValidationError("Неизвестное поле конфигурации: " + it.key());
        }
    }
}

void require_key(const nlohmann::json& root, const char* key) {
    if (!root.contains(key)) {
        throw ConfigValidationError(std::string("Отсутствует обязательное поле: ") + key);
    }
}

std::string read_string(const nlohmann::json& root, const char* key, bool allow_empty = false) {
    require_key(root, key);
    const auto& value = root.at(key);
    if (!value.is_string()) {
        throw ConfigValidationError(std::string("Поле ") + key + " должно быть строкой");
    }
    auto result = value.get<std::string>();
    if (!allow_empty && result.empty()) {
        throw ConfigValidationError(std::string("Поле ") + key + " не должно быть пустым");
    }
    return result;
}

long long read_integer(const nlohmann::json& root, const char* key,
                       long long min_value, long long max_value) {
    require_key(root, key);
    const auto& value = root.at(key);
    if (!value.is_number_integer()) {
        throw ConfigValidationError(std::string("Поле ") + key + " должно быть целым числом");
    }
    long long result = 0;
    try {
        result = value.get<long long>();
    } catch (const nlohmann::json::exception&) {
        throw ConfigValidationError(std::string("Поле ") + key + " вне допустимого диапазона");
    }
    if (result < min_value || result > max_value) {
        throw ConfigValidationError(std::string("Поле ") + key + " должно быть в диапазоне [" +
                                    std::to_string(min_value) + ", " +
                                    std::to_string(max_value) + "]");
    }
    return result;
}

double read_number(const nlohmann::json& root, const char* key,
                   double min_value, double max_value) {
    require_key(root, key);
    const auto& value = root.at(key);
    if (!value.is_number()) {
        throw ConfigValidationError(std::string("Поле ") + key + " должно быть числом");
    }
    const double result = value.get<double>();
    if (!(result >= min_value && result <= max_value)) {
        throw ConfigValidationError(std::string("Поле ") + key + " должно быть в диапазоне [" +
                                    std::to_string(min_value) + ", " +
                                    std::to_string(max_value) + "]");
    }
    return result;
}

} // namespace

std::filesystem::path resolve_path(const std::filesystem::path& base_dir,
                                   const std::filesystem::path& path) {
    if (path.is_absolute()) {
        return path.lexically_normal();
    }
    if (base_dir.empty()) {
        return path.lexically_normal();
    }
    return (base_dir / path).lexically_normal();
}

Config config_from_json(const nlohmann::json& root,
                        const std::filesystem::path& base_dir) {
    require_object(root);
    ensure_known_keys(root);

    Config cfg;
    cfg.server_url = read_string(root, "server_url");
    if (cfg.server_url.rfind("http://", 0) != 0 &&
        cfg.server_url.rfind("https://", 0) != 0) {
        throw ConfigValidationError("server_url должен начинаться с http:// или https://");
    }
    const std::size_t host_offset = cfg.server_url.find("://") + 3;
    while (cfg.server_url.size() > host_offset && cfg.server_url.back() == '/') {
        cfg.server_url.pop_back();
    }
    const std::string host_and_path = cfg.server_url.substr(host_offset);
    if (host_and_path.empty()) {
        throw ConfigValidationError("server_url должен содержать адрес сервера");
    }
    for (unsigned char c : host_and_path) {
        if (c <= 0x20 || c == 0x7f || c == '?' || c == '#') {
            throw ConfigValidationError(
                "server_url содержит недопустимые символы (пробелы, управляющие символы, ? или #)");
        }
    }

    cfg.model = read_string(root, "model");

    cfg.context_size = static_cast<int>(
        read_integer(root, "context_size", 256, 131072));
    cfg.max_tokens = static_cast<int>(
        read_integer(root, "max_tokens", 1, 8192));
    if (cfg.max_tokens >= cfg.context_size) {
        throw ConfigValidationError(
            "max_tokens должен быть меньше context_size: иначе ответ не поместится в контекст");
    }

    cfg.temperature = read_number(root, "temperature", 0.0, 2.0);
    cfg.connect_timeout_seconds = static_cast<long>(
        read_integer(root, "connect_timeout_seconds", 1, 120));
    cfg.request_timeout_seconds = static_cast<long>(
        read_integer(root, "request_timeout_seconds", 1, 3600));
    cfg.token_timeout_seconds = static_cast<long>(
        read_integer(root, "token_timeout_seconds", 1, 120));

    cfg.database_path = resolve_path(base_dir, read_string(root, "database_path"));
    cfg.history_path = resolve_path(base_dir, read_string(root, "history_path"));
    cfg.seed_sql_path = resolve_path(base_dir, read_string(root, "seed_sql_path"));

    cfg.max_rows = static_cast<int>(read_integer(root, "max_rows", 1, 1000));
    cfg.query_timeout_ms = static_cast<long>(
        read_integer(root, "query_timeout_ms", 1, 60000));
    cfg.max_vm_steps = read_integer(root, "max_vm_steps", 1000, 100000000LL);

    return cfg;
}

Config load_config(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw ConfigFileError("Не удалось открыть файл конфигурации: " + path);
    }

    nlohmann::json parsed;
    try {
        in >> parsed;
    } catch (const nlohmann::json::parse_error& error) {
        throw ConfigSyntaxError("Синтаксическая ошибка в JSON конфигурации: " +
                                std::string(error.what()));
    }

    const std::filesystem::path config_path(path);
    auto base_dir = config_path.parent_path();
    if (base_dir.empty()) {
        base_dir = ".";
    }
    return config_from_json(parsed, base_dir);
}

} // namespace safesql
