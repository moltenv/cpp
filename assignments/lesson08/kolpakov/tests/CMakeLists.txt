include(CTest)

function(add_safesql_test name source)
    add_executable(${name} ${source})
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(${name} PRIVATE cxx_std_17)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_definitions(${name} PRIVATE
        SAFESQL_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(${name} PRIVATE safesql_core)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

add_safesql_test(config_test config_test.cpp)
add_safesql_test(plan_test plan_test.cpp)
add_safesql_test(sql_builder_test sql_builder_test.cpp)
add_safesql_test(executor_test executor_test.cpp)
add_safesql_test(history_csv_test history_csv_test.cpp)
add_safesql_test(model_client_test model_client_test.cpp)
