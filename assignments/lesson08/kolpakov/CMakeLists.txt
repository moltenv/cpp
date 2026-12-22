cmake_minimum_required(VERSION 3.20)
project(safesql LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(CURL REQUIRED)
find_package(SQLite3 REQUIRED)

include(FetchContent)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(nlohmann_json)

add_library(safesql_core STATIC
    src/config.cpp
    src/schema.cpp
    src/query_plan.cpp
    src/sql_builder.cpp
    src/database.cpp
    src/http_client.cpp
    src/model_client.cpp
    src/csv.cpp
    src/history.cpp
)
target_include_directories(safesql_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(safesql_core PUBLIC cxx_std_17)
target_compile_options(safesql_core PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(safesql_core
    PUBLIC nlohmann_json::nlohmann_json
    PRIVATE CURL::libcurl SQLite3::SQLite3
)

add_executable(safesql src/main.cpp)
target_compile_features(safesql PRIVATE cxx_std_17)
target_compile_options(safesql PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(safesql PRIVATE safesql_core)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
