#pragma once

#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace testutil {

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline std::string quote(const std::string& value) {
    return "'" + value + "'";
}

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::ostringstream message;                                         \
            message << __FILE__ << ":" << __LINE__ << ": CHECK(" #condition ") failed"; \
            throw testutil::Failure(message.str());                             \
        }                                                                       \
    } while (false)

#define CHECK_EQ(actual, expected)                                              \
    do {                                                                        \
        const auto actual_value = (actual);                                     \
        const auto expected_value = (expected);                                 \
        if (!(actual_value == expected_value)) {                                \
            std::ostringstream message;                                         \
            message << __FILE__ << ":" << __LINE__ << ": CHECK_EQ(" #actual ", " #expected \
                    << ") failed";                                              \
            throw testutil::Failure(message.str());                             \
        }                                                                       \
    } while (false)

#define CHECK_THROWS_AS(expression, ExceptionType)                              \
    do {                                                                        \
        bool thrown = false;                                                    \
        try {                                                                   \
            (void)(expression);                                                 \
        } catch (const ExceptionType&) {                                        \
            thrown = true;                                                      \
        }                                                                       \
        if (!thrown) {                                                          \
            std::ostringstream message;                                         \
            message << __FILE__ << ":" << __LINE__                              \
                    << ": expected exception " #ExceptionType " from " #expression; \
            throw testutil::Failure(message.str());                             \
        }                                                                       \
    } while (false)

inline int run_tests(const char* suite,
                     const std::vector<std::pair<std::string, std::function<void()>>>& tests) {
    int failed = 0;
    for (const auto& [name, fn] : tests) {
        try {
            fn();
            std::cout << "[PASS] " << suite << ": " << name << "\n";
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "[FAIL] " << suite << ": " << name << " — " << error.what() << "\n";
        } catch (...) {
            ++failed;
            std::cerr << "[FAIL] " << suite << ": " << name << " — неизвестное исключение\n";
        }
    }
    if (failed != 0) {
        std::cerr << suite << ": провалено тестов " << failed << " из " << tests.size() << "\n";
        return 1;
    }
    std::cout << suite << ": успешно " << tests.size() << " тестов\n";
    return 0;
}

} // namespace testutil
