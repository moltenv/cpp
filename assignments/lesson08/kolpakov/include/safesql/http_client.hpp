#pragma once

#include <stdexcept>
#include <string>

namespace safesql {

class HttpError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class CurlRuntime {
public:
    CurlRuntime();
    ~CurlRuntime();
    CurlRuntime(const CurlRuntime&) = delete;
    CurlRuntime& operator=(const CurlRuntime&) = delete;
};

struct HttpResponse {
    long status = 0;
    std::string body;
};

// Выполняет HTTP POST с телом JSON. Бросает HttpError при транспортной
// ошибке, тайм-ауте или недоступности сервера. HTTP-статус, отличный от 200,
// возвращается вызывающему коду для формирования понятного сообщения.
HttpResponse http_post_json(const std::string& url,
                            const std::string& payload,
                            long connect_timeout_seconds,
                            long total_timeout_seconds);

} // namespace safesql
