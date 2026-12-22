#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace safesql {

enum class ColumnType {
    Integer,
    Real,
    Text
};

struct Column {
    std::string name;
    ColumnType type = ColumnType::Text;
    bool is_date = false;
    // Непустой список допустимых значений для полей-перечислений
    // (например, loans.status).
    std::vector<std::string> allowed_values;
};

struct Table {
    std::string name;
    std::vector<Column> columns;

    const Column* find_column(const std::string& column_name) const;
};

struct ForeignKey {
    std::string from_table;
    std::string from_column;
    std::string to_table;
    std::string to_column;
};

struct QualifiedField {
    std::string table;
    std::string column;
};

struct Schema {
    std::vector<Table> tables;
    std::vector<ForeignKey> foreign_keys;

    const Table* find_table(const std::string& table_name) const;
    const Column* find_column(const std::string& table_name,
                              const std::string& column_name) const;
    bool has_table(const std::string& table_name) const;
    bool has_column(const std::string& table_name,
                    const std::string& column_name) const;
};

// Единая схема демонстрационной учебной базы «Библиотека».
// Это белый список: модель не может обратиться к таблице или столбцу,
// которых здесь нет.
Schema library_schema();

// Разбирает строку вида "table.column". Возвращает nullopt для любых
// отклонений: нет точки, несколько точек, пустые части, недопустимые символы.
std::optional<QualifiedField> parse_qualified_field(const std::string& text);

std::string column_type_name(ColumnType type);

// Проверяет, что таблицы образуют связный набор по внешним ключам.
bool tables_connected(const Schema& schema,
                      const std::vector<std::string>& tables);

} // namespace safesql
