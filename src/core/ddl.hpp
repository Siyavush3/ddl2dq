// SPDX-License-Identifier: MIT
// CREATE TABLE statements of ClickHouse, PostgreSQL and Greenplum.
#pragma once

#include <string>
#include <vector>

namespace dq {

enum class Dialect { Unknown, ClickHouse, Postgres, Greenplum };

const char* dialectName(Dialect d);                       // clickhouse, postgres, greenplum, unknown
bool parseDialect(const std::string& text, Dialect& d);  // accepts ch, pg, gp and full names
bool isPostgresLike(Dialect d);                           // PostgreSQL or Greenplum

enum class TypeClass { Other, String, Integer, Decimal, Float, Date, DateTime, Bool, Uuid, Enum, Array, Map };

struct Column {
    std::string name;
    std::string type;      // as written, for example LowCardinality(Nullable(String)) or character varying(20)
    std::string baseType;  // lower case, without Nullable / LowCardinality / arguments: string, int32, varchar
    TypeClass cls = TypeClass::Other;
    bool nullable = true;  // ClickHouse: Nullable(...); PostgreSQL: no NOT NULL (set by finalizeColumns)
    bool declaredNotNull = false;   // NOT NULL, PRIMARY KEY, ALTER ... SET NOT NULL
    bool declaredNullable = false;  // Nullable(...) or NULL after the type
    bool computed = false;  // ClickHouse ALIAS / EPHEMERAL: not stored
    std::vector<std::string> enumValues;  // Enum8('a' = 1, ...) or CHECK (c IN ('a', 'b'))
    std::string comment;
    int line = 0;
};

struct Table {
    Dialect dialect = Dialect::Unknown;
    std::string schema;  // database (ClickHouse) or schema; may be empty
    std::string name;
    std::vector<Column> columns;
    std::vector<std::string> primaryKey;               // expressions (usually column names)
    std::vector<std::vector<std::string>> uniqueKeys;  // PostgreSQL UNIQUE constraints and unique indexes
    std::vector<std::string> orderBy;                  // ClickHouse sorting key
    std::vector<std::string> partitionBy;              // expressions of PARTITION BY
    std::vector<std::string> distributedBy;            // Greenplum
    std::vector<std::string> checks;                   // CHECK expressions as written
    std::string engine;     // ClickHouse engine name, for example ReplicatedReplacingMergeTree
    std::string engineArgs;  // text inside the engine brackets
    std::string localEngine;  // Distributed tables: engine of the local table
    std::string asTable;     // CREATE TABLE x AS y / (LIKE y): columns come from y
    std::string distributedOver;  // ClickHouse Distributed(...): the local table
    std::string storedIn;         // this local table is read through the Distributed table here
    bool temporary = false;
    bool alterOnly = false;             // from ALTER TABLE / CREATE UNIQUE INDEX: merged into the table
    std::vector<std::string> setNotNull;  // ALTER ... SET NOT NULL columns (alterOnly entries)
    std::string comment;
    std::string file;
    int line = 0;

    std::string fullName() const { return schema.empty() ? name : schema + "." + name; }
    // Lower case "schema.name" (or "name"), used to match tables between files and the graph.
    std::string key() const;
    const Column* column(const std::string& name) const;
    // ReplacingMergeTree, CollapsingMergeTree ... (Replicated and Shared prefixes removed).
    std::string engineFamily() const;
    // The engine merges rows with the same sorting key (Replacing, Collapsing, Aggregating, Summing).
    bool mergesBySortingKey() const;
};

struct DdlResult {
    std::vector<Table> tables;
    std::vector<std::string> warnings;
};

// Parses CREATE TABLE, ALTER TABLE ... ADD PRIMARY KEY / UNIQUE / CHECK / SET NOT NULL
// and CREATE UNIQUE INDEX. Other statements are skipped. `hint` is used for tables
// whose dialect cannot be told from the text.
DdlResult parseDdl(const std::string& text, const std::string& file, Dialect hint = Dialect::Unknown);

// Links tables between files: copies columns for CREATE TABLE x AS y, connects
// ClickHouse Distributed tables with their local tables, merges duplicates.
void resolveTables(std::vector<Table>& tables, std::vector<std::string>& warnings);

// Lower case key of a table name as written ("db.t", "t", "`db`.`t`").
std::string tableKey(const std::string& name);

// Sets Column::nullable from the declarations and the table dialect.
void finalizeColumns(Table& t);

// Column names used in an expression: "toYYYYMM(event_date)" -> {"event_date"}.
std::vector<std::string> columnsIn(const std::string& expr, const Table& t);

}  // namespace dq
