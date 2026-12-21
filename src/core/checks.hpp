// SPDX-License-Identifier: MIT
// Data quality checks derived from DDL, the pipeline graph and the rules.
#pragma once

#include <string>
#include <vector>

#include "ddl.hpp"
#include "pipeline.hpp"
#include "rules.hpp"

namespace dq {

struct Check {
    std::string kind;   // not_empty, schema, unique, unmerged, not_null, empty_values, freshness,
                        // accepted_values, row_count_diff, volume, unknown_values, new_values, orphan_values (see rules.hpp)
    std::string id;     // metric name in SQL: total_rows, key_dups, null_customer_id ...
    std::vector<std::string> columns;  // columns the check is about
    std::vector<std::string> exprs;    // key expressions (ClickHouse sorting key may hold functions)
    std::vector<std::string> values;   // accepted values, or placeholders for empty_values
    double threshold = 0;  // share (0..1), hours or days, depending on the kind
    bool strict = false;   // must be exactly zero (not a share)
    bool days = false;     // freshness of a Date column: measured in days
    bool enforced = false;  // the database already enforces it: only in dbt / Soda / checklist
    std::string why;        // where it comes from: "PRIMARY KEY (id)", "schedule @daily + 25%"
    // row_count_diff
    const Table* other = nullptr;
    std::string otherName;
    std::string otherWindowColumn;
    int periodDays = 0;  // volume: days for the average; new_values: days of history
    bool warn = false;   // a warning: the data is wrong but nothing fails (SQL: warn_* column, dbt: severity warn)
    std::vector<std::string> details;  // where it comes from, one line each: the code that uses the values
};

struct TablePlan {
    const Table* table = nullptr;
    std::string role;      // source, intermediate, final, temp or "" (not in the graph)
    std::string roleFrom;  // graph, rules, name, none
    std::vector<const DagInfo*> dags;  // DAGs that write the table
    std::string windowColumn;          // checks look at rows where this column >= today - windowDays
    bool windowIsDate = false;         // Date (not DateTime)
    int windowDays = 0;
    std::string where;                 // extra filter from the rules
    std::vector<Check> checks;
    std::vector<std::string> notes;    // what could not be checked and why

    std::string name() const { return table->fullName(); }
    bool hasSqlChecks() const;
};

struct SkippedTable {
    std::string name;
    std::string reason;
};

struct Plan {
    std::vector<TablePlan> tables;
    std::vector<SkippedTable> skipped;
    std::vector<std::string> warnings;
};

struct PlanOptions {
    std::vector<std::string> only;  // table globs; empty = all
};

Plan makePlan(const std::vector<Table>& tables, const PipelineInfo& graph, const Rules& rules,
              const PlanOptions& opt = {});

// Column that tells how fresh the data is, or nullptr. `why` says how it was chosen.
const Column* findFreshnessColumn(const Table& t, std::string& why);

}  // namespace dq
