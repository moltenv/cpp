#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <stdexcept>
#include <string>

namespace safesql {

class ConfigFileError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class ConfigSyntaxError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class ConfigValidationError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Config {
    std::string server_url;
    std::string model;
    int context_size = 4096;
    int max_tokens = 320;
    double temperature = 0.0;
    long connect_timeout_seconds = 5;
    long request_timeout_seconds = 180;
    long token_timeout_seconds = 10;

    // Пути хранятся в нормализованном виде: относительные пути из JSON
    // разрешаются относительно каталога файла конфигурации.
    std::filesystem::path database_path;
    std::filesystem::path history_path;
    std::filesystem::path seed_sql_path;

    int max_rows = 50;
    long query_timeout_ms = 1000;
    long long max_vm_steps = 200000;
};

std::filesystem::path resolve_path(const std::filesystem::path& base_dir,
                                   const std::filesystem::path& path);

Config config_from_json(const nlohmann::json& root,
                        const std::filesystem::path& base_dir);

Config load_config(const std::string& path);

} // namespace safesql
