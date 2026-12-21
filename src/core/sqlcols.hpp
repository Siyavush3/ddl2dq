// SPDX-License-Identifier: MIT
// Column level logic of SQL that writes tables: how each column of a target table is
// computed, which rows are taken, which source columns it is built from, which values
// of a column the code knows (CASE, multiIf, transform, CAST to Enum, IN) and how
// tables are joined. Taken from dag2impact and extended for the value checks.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace dq {

// A column of a source table that an expression reads.
struct ColumnRef {
    std::vector<std::string> tables;  // candidate source tables (more than one for an unqualified name in a join)
    std::string column;               // "*" for every column (SELECT *, count())
};

// Values of a source column that the code compares it with.
struct ValueUse {
    ColumnRef ref;                    // the source column
    std::vector<std::string> values;  // literals, unquoted
    // case       CASE ... WHEN col = 'a' ... / CASE col WHEN 'a' ...
    // multiIf    multiIf(col = 'a', ..., col = 'b', ..., else), if(...) chains
    // transform  transform(col, ['a', 'b'], [...], default)
    // enum_cast  CAST(col AS Enum8('a' = 1, ...)), col::Enum8(...)
    // filter     col = 'a', col IN (...), col != 'a', col NOT IN (...) outside the constructs above
    std::string context;
    // What an unknown value gets: none (no ELSE: NULL or the type default), null, value (a literal),
    // expr (another expression), passthrough (transform without default), error (throwIf, CAST to Enum).
    std::string fallback;
    std::string column;  // output column it is in ("" in WHERE, HAVING, JOIN ON)
    int position = -1;   // index of that output column in the SELECT list (-1: not in this statement's list)
    std::string text;    // the construct as written, shortened
};

// Columns of two tables that a JOIN links: left.column = right.column.
struct JoinLink {
    std::string kind;  // inner, left, dict (dictGet)
    std::vector<std::pair<ColumnRef, ColumnRef>> pairs;  // for dict: second has the dictionary in tables, column ""
    std::vector<std::string> joined;  // tables of the joined side (the piece after JOIN)
    std::string text;                 // the condition as written
};

struct OutputColumn {
    std::string name;     // lower case
    std::string expr;      // as written in the SELECT
    std::string resolved;  // with the columns of CTEs and subqueries put in
    std::string key;       // normalized resolved expression, for comparison
    std::vector<ColumnRef> refs;
    std::vector<std::string> params;  // template parameters used: params.x, var.value.x, {NAME}
    bool direct = false;              // the expression is one source column (refs[0])
};

// One statement that writes a table: INSERT ... SELECT, CREATE TABLE ... AS SELECT,
// CREATE [MATERIALIZED] VIEW ... AS SELECT.
struct WriteQuery {
    std::string target;   // table name as written (schema.table)
    std::string file;     // path:line
    std::vector<std::string> sources;    // tables read (CTEs and subqueries resolved)
    std::vector<OutputColumn> columns;   // in order
    bool positional = false;             // INSERT without a column list: names come from the SELECT
    std::vector<std::string> starFrom;   // SELECT * / t.*: every column of these tables is passed on
    // The rows: FROM and JOIN structure, WHERE, GROUP BY, HAVING, QUALIFY, DISTINCT, LIMIT.
    std::map<std::string, std::string> clauses;  // clause name -> text as written
    std::string rowKey;                          // normalized, for comparison
    std::vector<ColumnRef> rowRefs;              // columns used by the row clauses
    std::vector<std::string> rowParams;
    std::vector<ValueUse> values;  // values of source columns the statement knows
    std::vector<JoinLink> joins;
};

// Parses every writing statement of the SQL text. `file` and `line0` locate the text
// (line0 is the line of the first character, for SQL inside Python code).
std::vector<WriteQuery> parseWrites(const std::string& sql, const std::string& file, int line0 = 1);

// Normalized expression: lower case outside strings, no spaces around punctuation,
// table aliases removed (o.amount -> amount).
std::string normalizeExpr(const std::string& expr);

// Template parameters in a text: params.x, var.value.x, var.json.x, macros, {{ x }}.
std::vector<std::string> templateParams(const std::string& text);

}  // namespace dq
