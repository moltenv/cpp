#include "safesql/history.hpp"

#include <chrono>
#include <ctime>
#include <fstream>
#include <stdexcept>

namespace safesql {

namespace {

const nlohmann::json& require_member(const nlohmann::json& root, const char* key) {
    if (!root.contains(key)) {
        throw std::runtime_error(std::string("В записи истории отсутствует поле '") + key + "'");
    }
    return root.at(key);
}

std::string read_string(const nlohmann::json& root, const char* key) {
    const auto& value = require_member(root, key);
    if (!value.is_string()) {
        throw std::runtime_error(std::string("Поле истории '") + key + "' должно быть строкой");
    }
    return value.get<std::string>();
}

int read_int(const nlohmann::json& root, const char* key) {
    const auto& value = require_member(root, key);
    if (!value.is_number_integer()) {
        throw std::runtime_error(std::string("Поле истории '") + key +
                                 "' должно быть целым числом");
    }
    try {
        return value.get<int>();
    } catch (const nlohmann::json::exception&) {
        throw std::runtime_error(std::string("Поле истории '") + key +
                                 "' вне допустимого диапазона");
    }
}

double read_number(const nlohmann::json& root, const char* key) {
    const auto& value = require_member(root, key);
    if (!value.is_number()) {
        throw std::runtime_error(std::string("Поле истории '") + key + "' должно быть числом");
    }
    return value.get<double>();
}

long long read_long_long(const nlohmann::json& root, const char* key) {
    const auto& value = require_member(root, key);
    if (!value.is_number_integer()) {
        throw std::runtime_error(std::string("Поле истории '") + key +
                                 "' должно быть целым числом");
    }
    try {
        return value.get<long long>();
    } catch (const nlohmann::json::exception&) {
        throw std::runtime_error(std::string("Поле истории '") + key +
                                 "' вне допустимого диапазона");
    }
}

} // namespace

std::string utc_timestamp_now() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &time);
#else
    gmtime_r(&time, &tm);
#endif
    char buffer[32] = {};
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buffer;
}

nlohmann::json history_entry_to_json(const HistoryEntry& entry) {
    return {
        {"timestamp", entry.timestamp},
        {"question", entry.question},
        {"status", entry.status},
        {"reason", entry.reason},
        {"sql", entry.sql},
        {"row_count", entry.row_count},
        {"elapsed_ms", entry.elapsed_ms},
        {"model_elapsed_ms", entry.model_elapsed_ms},
        {"prompt_tokens", entry.prompt_tokens},
        {"completion_tokens", entry.completion_tokens}
    };
}

HistoryEntry history_entry_from_json(const nlohmann::json& root) {
    if (!root.is_object()) {
        throw std::runtime_error("Запись истории должна быть JSON-объектом");
    }

    HistoryEntry entry;
    entry.timestamp = read_string(root, "timestamp");
    entry.question = read_string(root, "question");
    entry.status = read_string(root, "status");
    entry.reason = read_string(root, "reason");
    entry.sql = read_string(root, "sql");
    entry.row_count = read_int(root, "row_count");
    entry.elapsed_ms = read_number(root, "elapsed_ms");
    entry.model_elapsed_ms = read_number(root, "model_elapsed_ms");
    entry.prompt_tokens = read_long_long(root, "prompt_tokens");
    entry.completion_tokens = read_long_long(root, "completion_tokens");

    if (entry.row_count < 0 || entry.elapsed_ms < 0.0 || entry.model_elapsed_ms < 0.0 ||
        entry.prompt_tokens < 0 || entry.completion_tokens < 0) {
        throw std::runtime_error("Отрицательные значения в записи истории");
    }
    return entry;
}

void append_history(const std::filesystem::path& path, const HistoryEntry& entry) {
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            throw std::runtime_error("Не удалось создать каталог истории '" +
                                     parent.string() + "': " + ec.message());
        }
    }

    std::ofstream out(path, std::ios::binary | std::ios::app);
    if (!out) {
        throw std::runtime_error("Не удалось открыть файл истории: " + path.string());
    }
    const std::string line = history_entry_to_json(entry).dump(
        -1, ' ', false, nlohmann::json::error_handler_t::replace);
    out.write(line.data(), static_cast<std::streamsize>(line.size()));
    out.put('\n');
    out.flush();
    if (!out) {
        throw std::runtime_error("Ошибка записи в файл истории: " + path.string());
    }
}

std::vector<HistoryEntry> load_history(const std::filesystem::path& path) {
    std::vector<HistoryEntry> entries;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (!std::filesystem::exists(path)) {
            return entries;
        }
        throw std::runtime_error("Не удалось открыть файл истории: " + path.string());
    }

    std::string line;
    std::size_t line_number = 0;
    while (std::getline(in, line)) {
        ++line_number;
        if (line.empty()) {
            continue;
        }
        try {
            entries.push_back(history_entry_from_json(nlohmann::json::parse(line)));
        } catch (const std::exception& error) {
            throw std::runtime_error("Повреждена строка " + std::to_string(line_number) +
                                     " файла истории: " + error.what());
        }
    }
    if (in.bad()) {
        throw std::runtime_error("Ошибка чтения файла истории: " + path.string());
    }
    return entries;
}

} // namespace safesql
