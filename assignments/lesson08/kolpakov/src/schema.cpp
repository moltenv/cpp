#include "safesql/schema.hpp"

#include <algorithm>
#include <map>
#include <queue>
#include <set>

namespace safesql {

namespace {

bool is_identifier_start(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

bool is_identifier_char(char c) {
    return is_identifier_start(c) || (c >= '0' && c <= '9');
}

bool valid_identifier(const std::string& s) {
    if (s.empty() || !is_identifier_start(s.front())) {
        return false;
    }
    for (char c : s) {
        if (!is_identifier_char(c)) {
            return false;
        }
    }
    return true;
}

Table make_table(std::string name, std::vector<Column> columns) {
    Table t;
    t.name = std::move(name);
    t.columns = std::move(columns);
    return t;
}

Column col(std::string name, ColumnType type, bool is_date = false,
           std::vector<std::string> allowed = {}) {
    Column c;
    c.name = std::move(name);
    c.type = type;
    c.is_date = is_date;
    c.allowed_values = std::move(allowed);
    return c;
}

} // namespace

const Column* Table::find_column(const std::string& column_name) const {
    for (const auto& column : columns) {
        if (column.name == column_name) {
            return &column;
        }
    }
    return nullptr;
}

const Table* Schema::find_table(const std::string& table_name) const {
    for (const auto& table : tables) {
        if (table.name == table_name) {
            return &table;
        }
    }
    return nullptr;
}

const Column* Schema::find_column(const std::string& table_name,
                                  const std::string& column_name) const {
    const auto* table = find_table(table_name);
    if (table == nullptr) {
        return nullptr;
    }
    return table->find_column(column_name);
}

bool Schema::has_table(const std::string& table_name) const {
    return find_table(table_name) != nullptr;
}

bool Schema::has_column(const std::string& table_name,
                        const std::string& column_name) const {
    return find_column(table_name, column_name) != nullptr;
}

Schema library_schema() {
    Schema schema;

    schema.tables.push_back(make_table("authors", {
        col("id", ColumnType::Integer),
        col("name", ColumnType::Text),
        col("country", ColumnType::Text)
    }));

    schema.tables.push_back(make_table("books", {
        col("id", ColumnType::Integer),
        col("title", ColumnType::Text),
        col("author_id", ColumnType::Integer),
        col("genre", ColumnType::Text),
        col("year", ColumnType::Integer),
        col("pages", ColumnType::Integer),
        col("copies_total", ColumnType::Integer),
        col("copies_available", ColumnType::Integer)
    }));

    schema.tables.push_back(make_table("members", {
        col("id", ColumnType::Integer),
        col("full_name", ColumnType::Text),
        col("group_name", ColumnType::Text),
        col("joined_year", ColumnType::Integer)
    }));

    schema.tables.push_back(make_table("loans", {
        col("id", ColumnType::Integer),
        col("book_id", ColumnType::Integer),
        col("member_id", ColumnType::Integer),
        col("loan_date", ColumnType::Text, true),
        col("return_date", ColumnType::Text, true),
        col("status", ColumnType::Text, false, {"returned", "active", "overdue"})
    }));

    schema.foreign_keys = {
        {"books", "author_id", "authors", "id"},
        {"loans", "book_id", "books", "id"},
        {"loans", "member_id", "members", "id"}
    };

    return schema;
}

std::optional<QualifiedField> parse_qualified_field(const std::string& text) {
    const auto dot = text.find('.');
    if (dot == std::string::npos || text.find('.', dot + 1) != std::string::npos) {
        return std::nullopt;
    }
    const std::string table = text.substr(0, dot);
    const std::string column = text.substr(dot + 1);
    if (!valid_identifier(table) || !valid_identifier(column)) {
        return std::nullopt;
    }
    return QualifiedField{table, column};
}

std::string column_type_name(ColumnType type) {
    switch (type) {
        case ColumnType::Integer:
            return "INTEGER";
        case ColumnType::Real:
            return "REAL";
        case ColumnType::Text:
            return "TEXT";
    }
    return "TEXT";
}

bool tables_connected(const Schema& schema,
                      const std::vector<std::string>& tables) {
    if (tables.empty()) {
        return false;
    }

    std::set<std::string> requested(tables.begin(), tables.end());
    std::map<std::string, std::vector<std::string>> graph;
    for (const auto& fk : schema.foreign_keys) {
        graph[fk.from_table].push_back(fk.to_table);
        graph[fk.to_table].push_back(fk.from_table);
    }

    std::set<std::string> visited;
    std::queue<std::string> queue;
    queue.push(tables.front());
    visited.insert(tables.front());

    while (!queue.empty()) {
        const std::string current = queue.front();
        queue.pop();
        for (const auto& neighbor : graph[current]) {
            if (requested.count(neighbor) != 0 && visited.count(neighbor) == 0) {
                visited.insert(neighbor);
                queue.push(neighbor);
            }
        }
    }
    return visited.size() == requested.size();
}

} // namespace safesql
