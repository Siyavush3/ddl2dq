// SPDX-License-Identifier: MIT
#pragma once

#include <string>
#include <vector>

namespace d2d {

// Data flow of one SQL statement.
struct SqlStatement {
    std::string kind;                          // INSERT, CTAS, VIEW, MERGE, UPDATE, DELETE, COPY, dbt model ...
    std::vector<std::string> targets;          // tables written by the statement
    std::vector<std::string> sources;          // tables read by the statement
    std::vector<std::string> externalSources;  // files, stages, URLs read
    std::vector<std::string> externalTargets;  // files, stages, URLs written
    bool targetIsView = false;
    bool targetIsTemp = false;
    bool definitionOnly = false;  // CREATE TABLE without a data source
    bool isQuery = false;         // plain SELECT that writes nothing
    int line = 1;
};

struct SqlAnalysis {
    std::vector<SqlStatement> statements;
    bool dbtModel = false;     // the text uses dbt Jinja (ref, source, config)
    std::string modelName;     // dbt model or snapshot name
    std::string materialized;  // dbt materialization from config()
};

// Finds table level lineage in SQL text. Supports common dialects
// (PostgreSQL, MySQL, T-SQL, Oracle, Snowflake, BigQuery, Spark/Hive, ClickHouse)
// and dbt Jinja ({{ ref() }}, {{ source() }}, {{ config() }}).
// `modelName` is used for dbt models: a bare SELECT becomes the model itself.
SqlAnalysis analyzeSql(const std::string& text, const std::string& modelName = {});

// True if the text looks like a SQL statement (used for strings inside Python code).
bool looksLikeSql(const std::string& text);

// Stricter: the text starts with a statement that reads or writes data
// (SELECT, WITH, INSERT, UPDATE, DELETE, MERGE, CREATE, COPY, EXCHANGE, RENAME ...),
// after spaces, comments and opening brackets. Used for strings passed to calls
// in Python code, where any string could be a log message.
bool startsLikeSql(const std::string& text);

}  // namespace d2d
