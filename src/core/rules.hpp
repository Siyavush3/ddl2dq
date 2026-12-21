// SPDX-License-Identifier: MIT
// Project policy from dq-rules.yml.
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace dq {

// Check kinds. The names are used in dq-rules.yml and in the output.
//   not_empty        the table has rows (in the window)
//   schema           the columns from the DDL exist in the database
//   unique           no duplicates of PRIMARY KEY / UNIQUE / sorting key
//   unmerged         ClickHouse Replacing/Collapsing...: share of rows not merged yet (FINAL vs no FINAL)
//   not_null         share of NULL in nullable key-like columns
//   empty_values     placeholder values ('', 0, 1970-01-01) in key-like and date columns
//   freshness        lag of the newest date/time value
//   accepted_values  Enum / CHECK (x IN (...)) / values from the rules
//   row_count_diff   a direct copy has not much fewer rows than its source
//   volume           rows in the window against the average of previous days
//   unknown_values   values the code does not know: CASE / multiIf / transform / CAST to Enum / Enum column
//                    that the SQL of the project maps the column with (needs the project folders)
//   new_values       values of a status-like column that were not there in the days before
//   orphan_values    join keys that the reference table (JOIN, dictGet) does not have
const std::vector<std::string>& allCheckKinds();
bool isCheckKind(const std::string& name);

struct TableRule {
    std::string pattern;  // table key or glob (* and ?)
    bool skip = false;    // no checks for this table
    std::string role;     // overrides the role from the graph
    std::optional<std::vector<std::string>> checks;  // only these kinds
    std::vector<std::string> skipChecks;
    std::vector<std::string> key;                    // business key for "unique"
    std::vector<std::string> notNull;                // columns that must never be NULL / empty
    std::map<std::string, std::vector<std::string>> acceptedValues;
    std::string freshnessColumn;
    std::string windowColumn;
    std::optional<int> windowDays;
    std::optional<double> maxLagHours;
    std::string where;  // extra filter for every check of the table
    std::string copyOf;  // row_count_diff: the table is a copy of this one (overrides the graph)
    std::map<std::string, std::vector<std::string>> knownValues;  // unknown_values: more known values
    std::optional<std::vector<std::string>> valueColumns;         // new_values: these columns
    std::map<std::string, std::string> references;                // orphan_values: column -> table.column
};

struct RoleRule {
    std::vector<std::string> checks;
    std::optional<double> maxLagHours;
};

struct Rules {
    // Defaults; dq-rules.yml can change all of them.
    double nullShareMax = 0.05;       // not_null: share of NULL in a nullable key-like column
    double emptyShareMax = 0.05;      // empty_values: share of placeholders
    double unmergedShareMax = 0.10;   // unmerged: share of rows that FINAL removes
    double rowCountDropMax = 0.5;     // row_count_diff: target may have at most 50% fewer rows
    double volumeDropMax = 0.5;       // volume: rows may drop at most 50% against the average
    int volumeDays = 7;               // volume: days for the average
    int windowDays = 1;               // checks look at rows from today - N (0: whole table)
    int newValuesDays = 30;           // new_values: values seen in the N days before the window are known
    double freshnessGrace = 0.25;     // SLA = schedule period * (1 + grace), at least +1 hour
    double defaultMaxLagHours = 26;   // when nothing else gives the SLA
    bool uniqueOrderBy = false;       // ClickHouse MergeTree: treat ORDER BY as a unique key
    std::map<std::string, RoleRule> roles;  // source, intermediate, final, temp, unknown
    std::vector<std::string> exclude;       // table globs
    std::vector<TableRule> tables;

    // Built-in policy: sources get the input contract, final tables the business checks,
    // intermediate and temporary tables get nothing.
    static Rules defaults();

    const RoleRule* roleRule(const std::string& role) const;
    // Rules matching the table key, most specific (exact name) last.
    std::vector<const TableRule*> tableRules(const std::string& key) const;
    bool excluded(const std::string& key) const;
};

// Reads dq-rules.yml over the defaults. Returns false and sets `error` on bad input;
// unknown keys are reported in `warnings`.
bool loadRules(const std::string& yamlText, Rules& rules, std::string& error, std::vector<std::string>& warnings);

// Glob match: * any text, ? one character. Case-insensitive.
bool globMatch(const std::string& pattern, const std::string& text);

}  // namespace dq
