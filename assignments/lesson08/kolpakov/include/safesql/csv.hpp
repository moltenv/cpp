#pragma once

#include "safesql/database.hpp"

#include <filesystem>
#include <string>

namespace safesql {

// Преобразует результат запроса в CSV (RFC 4180-подобное экранирование,
// NULL — пустое поле, разделитель строк '\n').
std::string result_to_csv(const QueryResult& result);

// Атомарно записывает CSV: сначала во временный файл рядом с целевым,
// затем переименовывает. При ошибке целевой файл не изменяется.
void write_csv_file(const std::filesystem::path& path, const QueryResult& result);

} // namespace safesql
