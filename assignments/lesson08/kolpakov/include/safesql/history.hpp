#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace safesql {

struct HistoryEntry {
    std::string timestamp;
    std::string question;
    std::string status; // ok | rejected | invalid_plan
    std::string reason;
    std::string sql;
    int row_count = 0;
    double elapsed_ms = 0.0;
    double model_elapsed_ms = 0.0;
    long long prompt_tokens = 0;
    long long completion_tokens = 0;
};

std::string utc_timestamp_now();

nlohmann::json history_entry_to_json(const HistoryEntry& entry);
HistoryEntry history_entry_from_json(const nlohmann::json& root);

void append_history(const std::filesystem::path& path, const HistoryEntry& entry);

// Читает JSONL-файл истории. Пустой/отсутствующий файл даёт пустой вектор.
// Повреждённая строка — ошибка с указанием номера строки.
std::vector<HistoryEntry> load_history(const std::filesystem::path& path);

} // namespace safesql
