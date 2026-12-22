#include "safesql/http_client.hpp"

#include <curl/curl.h>

#include <limits>
#include <memory>
#include <string>

namespace safesql {

namespace {

std::size_t append_response(char* data, std::size_t size,
                            std::size_t count, void* destination) noexcept {
    if (size != 0 && count > std::numeric_limits<std::size_t>::max() / size) {
        return 0;
    }
    const auto bytes = size * count;
    try {
        static_cast<std::string*>(destination)->append(data, bytes);
        return bytes;
    } catch (...) {
        return 0;
    }
}

void check_curl(CURLcode result) {
    if (result != CURLE_OK) {
        throw HttpError(std::string("Ошибка libcurl: ") + curl_easy_strerror(result));
    }
}

} // namespace

CurlRuntime::CurlRuntime() {
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        throw HttpError("Не удалось инициализировать libcurl");
    }
}

CurlRuntime::~CurlRuntime() {
    curl_global_cleanup();
}

HttpResponse http_post_json(const std::string& url,
                            const std::string& payload,
                            long connect_timeout_seconds,
                            long total_timeout_seconds) {
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> connection(
        curl_easy_init(), curl_easy_cleanup);
    if (!connection) {
        throw HttpError("Не удалось создать HTTP-соединение");
    }
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(
        curl_slist_append(nullptr, "Content-Type: application/json"),
        curl_slist_free_all);
    if (!headers) {
        throw HttpError("Не удалось создать HTTP-заголовок");
    }

    std::string response_body;
    char details[CURL_ERROR_SIZE] = {};
    auto* curl = connection.get();
    check_curl(curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, details));
    check_curl(curl_easy_setopt(curl, CURLOPT_URL, url.c_str()));
    check_curl(curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get()));
    check_curl(curl_easy_setopt(curl, CURLOPT_POST, 1L));
    check_curl(curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str()));
    check_curl(curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE,
                                static_cast<long>(payload.size())));
    check_curl(curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, connect_timeout_seconds));
    check_curl(curl_easy_setopt(curl, CURLOPT_TIMEOUT, total_timeout_seconds));
    check_curl(curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L));
    check_curl(curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append_response));
    check_curl(curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response_body));

    const CURLcode result = curl_easy_perform(curl);
    if (result == CURLE_OPERATION_TIMEDOUT) {
        throw HttpError("Истёк тайм-аут HTTP-запроса к серверу модели (" +
                        std::to_string(total_timeout_seconds) + " с)");
    }
    if (result == CURLE_COULDNT_CONNECT || result == CURLE_COULDNT_RESOLVE_HOST) {
        throw HttpError("Сервер модели недоступен. Проверьте запуск llama-server и адрес " + url);
    }
    if (result != CURLE_OK) {
        throw HttpError(std::string("Ошибка HTTP-запроса: ") +
                        (details[0] != '\0' ? details : curl_easy_strerror(result)));
    }

    long status = 0;
    check_curl(curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status));
    return HttpResponse{status, std::move(response_body)};
}

} // namespace safesql
