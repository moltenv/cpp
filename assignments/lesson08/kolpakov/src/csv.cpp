#include "safesql/csv.hpp"

#include <chrono>
#include <fstream>
#include <stdexcept>

namespace safesql {

namespace {

std::string escape_csv_field(const std::string& value) {
    const bool needs_quotes = value.find_first_of(",\"\r\n") != std::string::npos;
    if (!needs_quotes) {
        return value;
    }
    std::string result = "\"";
    for (char c : value) {
        if (c == '"') {
            result += "\"\"";
        } else {
            result += c;
        }
    }
    result += '"';
    return result;
}

void append_row(std::string& out, const std::vector<std::optional<std::string>>& row) {
    for (std::size_t i = 0; i < row.size(); ++i) {
        if (i > 0) out += ',';
        out += row[i].has_value() ? escape_csv_field(*row[i]) : std::string{};
    }
    out += '\n';
}

} // namespace

std::string result_to_csv(const QueryResult& result) {
    std::string out;
    out.reserve(256);
    std::vector<std::optional<std::string>> header;
    header.reserve(result.columns.size());
    for (const auto& column : result.columns) {
        header.emplace_back(column);
    }
    append_row(out, header);
    for (const auto& row : result.rows) {
        append_row(out, row);
    }
    return out;
}

void write_csv_file(const std::filesystem::path& path, const QueryResult& result) {
    const std::string content = result_to_csv(result);
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            throw std::runtime_error("Не удалось создать каталог для CSV '" +
                                     parent.string() + "': " + ec.message());
        }
    }

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path temp_path =
        path.string() + ".tmp." + std::to_string(stamp);
    {
        std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            throw std::runtime_error("Не удалось открыть временный CSV-файл: " +
                                     temp_path.string());
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out) {
            out.close();
            std::error_code remove_ec;
            std::filesystem::remove(temp_path, remove_ec);
            throw std::runtime_error("Ошибка записи CSV-файла: " + temp_path.string());
        }
    }

    std::error_code ec;
    std::filesystem::rename(temp_path, path, ec);
    if (ec) {
        std::error_code remove_ec;
        std::filesystem::remove(temp_path, remove_ec);
        throw std::runtime_error("Не удалось сохранить CSV-файл '" + path.string() +
                                 "': " + ec.message());
    }
}

} // namespace safesql
