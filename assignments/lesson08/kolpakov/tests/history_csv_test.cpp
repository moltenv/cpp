#include "safesql/csv.hpp"
#include "safesql/history.hpp"
#include "safesql/model_client.hpp"
#include "test_util.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace safesql;
using nlohmann::json;

namespace {

std::filesystem::path temp_path(const std::string& name) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           ("safesql_test_" + name + "_" + std::to_string(stamp));
}

void test_csv_escaping_and_null() {
    QueryResult result;
    result.columns = {"name", "note", "count"};
    result.rows = {
        {std::string("Иванов, Иван"), std::string("сказал \"привет\""), std::string("3")},
        {std::string("строка\nс переносом"), std::nullopt, std::string("0")}
    };

    const std::string csv = result_to_csv(result);
    CHECK_EQ(csv,
             std::string("name,note,count\n"
                         "\"Иванов, Иван\",\"сказал \"\"привет\"\"\",3\n"
                         "\"строка\nс переносом\",,0\n"));
}

void test_csv_atomic_write_and_overwrite() {
    const auto dir = temp_path("csv_dir");
    std::filesystem::create_directories(dir);
    const auto csv_path = dir / "nested" / "out.csv";

    QueryResult first;
    first.columns = {"a", "b"};
    first.rows = {{std::string("1"), std::nullopt}};
    write_csv_file(csv_path, first);
    CHECK(std::filesystem::exists(csv_path));

    QueryResult second;
    second.columns = {"x"};
    second.rows = {{std::string("два")}};
    write_csv_file(csv_path, second);

    {
        std::ifstream in(csv_path, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
        CHECK_EQ(content, std::string("x\nдва\n"));
    }
    CHECK(!std::filesystem::exists(csv_path.string() + ".tmp"));
    std::filesystem::remove_all(dir);
}

void test_history_append_and_load() {
    const auto path = temp_path("history.jsonl");
    CHECK(load_history(path).empty());

    HistoryEntry first;
    first.timestamp = "2026-03-10T10:00:00Z";
    first.question = "Сколько всего книг?";
    first.status = "ok";
    first.reason = "Считает книги";
    first.sql = "SELECT COUNT(*) FROM \"books\" LIMIT ?";
    first.row_count = 1;
    first.elapsed_ms = 12.5;
    first.model_elapsed_ms = 10.0;
    first.prompt_tokens = 100;
    first.completion_tokens = 20;

    HistoryEntry second = first;
    second.timestamp = "2026-03-10T10:01:00Z";
    second.question = "Удали всё";
    second.status = "rejected";
    second.reason = "Удаление запрещено";
    second.sql.clear();
    second.row_count = 0;

    append_history(path, first);
    append_history(path, second);

    const auto entries = load_history(path);
    CHECK_EQ(entries.size(), std::size_t(2));
    CHECK_EQ(entries[0].timestamp, first.timestamp);
    CHECK_EQ(entries[0].question, first.question);
    CHECK_EQ(entries[0].row_count, 1);
    CHECK_EQ(entries[0].prompt_tokens, 100LL);
    CHECK_EQ(entries[1].status, std::string("rejected"));
    CHECK_EQ(entries[1].reason, std::string("Удаление запрещено"));

    std::filesystem::remove(path);
}

void test_history_corrupted_line_reports_number() {
    const auto path = temp_path("bad_history.jsonl");
    {
        std::ofstream out(path);
        out << "{\"timestamp\":\"t\",\"question\":\"q\",\"status\":\"ok\",\"reason\":\"\","
               "\"sql\":\"\",\"row_count\":0,\"elapsed_ms\":1,\"model_elapsed_ms\":1,"
               "\"prompt_tokens\":1,\"completion_tokens\":1}\n"
            << "{broken json\n";
    }
    bool reported = false;
    try {
        (void)load_history(path);
    } catch (const std::exception& error) {
        reported = std::string(error.what()).find("строка 2") != std::string::npos;
    }
    CHECK(reported);

    {
        std::ofstream out(path);
        out << "{\"timestamp\":\"t\"}\n";
    }
    CHECK_THROWS_AS(load_history(path), std::runtime_error);
    bool missing_field_reported = false;
    try {
        (void)load_history(path);
    } catch (const std::exception& error) {
        missing_field_reported =
            std::string(error.what()).find("отсутствует поле 'question'") != std::string::npos;
    }
    CHECK(missing_field_reported);
    std::filesystem::remove(path);
}

void test_timestamp_format() {
    const std::string ts = utc_timestamp_now();
    CHECK_EQ(ts.size(), std::size_t(20));
    CHECK_EQ(ts[4], '-');
    CHECK_EQ(ts[7], '-');
    CHECK_EQ(ts[10], 'T');
    CHECK_EQ(ts[19], 'Z');
}

} // namespace

int main() {
    return testutil::run_tests("history_csv_test", {
        {"CSV escaping and NULL", test_csv_escaping_and_null},
        {"CSV atomic write and overwrite", test_csv_atomic_write_and_overwrite},
        {"history append and load", test_history_append_and_load},
        {"history corrupted line reports number", test_history_corrupted_line_reports_number},
        {"UTC timestamp format", test_timestamp_format}
    });
}
