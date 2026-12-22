#include "safesql/config.hpp"
#include "test_util.hpp"

#include <filesystem>
#include <fstream>
#include <string>

using namespace safesql;

namespace {

nlohmann::json example_config_json() {
    return {
        {"server_url", "http://127.0.0.1:8080/"},
        {"model", "local-model"},
        {"context_size", 4096},
        {"max_tokens", 320},
        {"temperature", 0.0},
        {"connect_timeout_seconds", 5},
        {"request_timeout_seconds", 180},
        {"token_timeout_seconds", 10},
        {"database_path", "data/library.db"},
        {"history_path", "data/history.jsonl"},
        {"seed_sql_path", "examples/library.sql"},
        {"max_rows", 50},
        {"query_timeout_ms", 1000},
        {"max_vm_steps", 200000}
    };
}

void test_valid_config() {
    const Config cfg = config_from_json(example_config_json(), "/project");
    CHECK_EQ(cfg.server_url, std::string("http://127.0.0.1:8080"));
    CHECK_EQ(cfg.model, std::string("local-model"));
    CHECK_EQ(cfg.context_size, 4096);
    CHECK_EQ(cfg.max_tokens, 320);
    CHECK_EQ(cfg.max_rows, 50);
    CHECK_EQ(cfg.database_path.string(), std::string("/project/data/library.db"));
    CHECK_EQ(cfg.history_path.string(), std::string("/project/data/history.jsonl"));
    CHECK_EQ(cfg.seed_sql_path.string(), std::string("/project/examples/library.sql"));
}

void test_absolute_paths_kept() {
    auto root = example_config_json();
    root["database_path"] = "/tmp/abs.db";
    const Config cfg = config_from_json(root, "/project");
    CHECK_EQ(cfg.database_path.string(), std::string("/tmp/abs.db"));
}

void test_missing_field() {
    auto root = example_config_json();
    root.erase("model");
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);
}

void test_unknown_field() {
    auto root = example_config_json();
    root["unexpected"] = 1;
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);
}

void test_wrong_types() {
    auto root = example_config_json();
    root["context_size"] = 4096.5;
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["model"] = nullptr;
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["temperature"] = "hot";
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["database_path"] = "";
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);
}

void test_ranges() {
    auto root = example_config_json();
    root["temperature"] = 2.5;
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["temperature"] = -0.1;
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["max_tokens"] = 4096;
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["context_size"] = 100;
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["max_rows"] = 0;
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["server_url"] = "ftp://127.0.0.1:8080";
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["server_url"] = "http://";
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);

    root = example_config_json();
    root["server_url"] = "http://127.0.0.1:8080/?x=1";
    CHECK_THROWS_AS(config_from_json(root, "."), ConfigValidationError);
}

void test_root_not_object() {
    CHECK_THROWS_AS(config_from_json(nlohmann::json::array(), "."), ConfigValidationError);
}

void test_file_errors() {
    CHECK_THROWS_AS(load_config("/definitely/missing/config.json"), ConfigFileError);

    const auto temp = std::filesystem::temp_directory_path() / "safesql_bad_config_test.json";
    {
        std::ofstream out(temp);
        out << "{ invalid json ";
    }
    CHECK_THROWS_AS(load_config(temp.string()), ConfigSyntaxError);
    std::filesystem::remove(temp);
}

} // namespace

int main() {
    return testutil::run_tests("config_test", {
        {"valid config and relative paths", test_valid_config},
        {"absolute paths kept", test_absolute_paths_kept},
        {"missing field", test_missing_field},
        {"unknown field", test_unknown_field},
        {"wrong types", test_wrong_types},
        {"ranges and URL", test_ranges},
        {"root not object", test_root_not_object},
        {"file errors", test_file_errors}
    });
}
