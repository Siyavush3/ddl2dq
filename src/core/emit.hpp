// SPDX-License-Identifier: MIT
// Output formats: batch SQL, dbt sources, SodaCL, Markdown checklist.
#pragma once

#include <map>
#include <string>

#include "checks.hpp"

namespace dq {

struct EmitOptions {
    bool checkOnly = false;  // SQL: only the ok_* columns (for SQLCheckOperator)
    std::string lang = "en";  // Markdown: en or ru
    std::string version;
};

// One SELECT per table that computes all metrics in one pass and returns ok_* flags.
// Empty if every check of the table is enforced by the database.
std::string emitSql(const TablePlan& tp, const EmitOptions& opt);

// File name for the table's SQL: "dm.orders.sql".
std::string sqlFileName(const TablePlan& tp);

// dbt sources with tests (schema.yml), one file for all tables.
std::string emitDbt(const Plan& plan, const EmitOptions& opt);

// SodaCL checks, one file per schema: file name -> text.
std::map<std::string, std::string> emitSoda(const Plan& plan, const EmitOptions& opt);

// Markdown checklist for a pull request. `sqlDir` is the relative folder of the SQL files
// ("" when SQL is not written).
std::string emitMarkdown(const Plan& plan, const EmitOptions& opt, const std::string& sqlDir);

// Quotes an identifier for the dialect when needed.
std::string quoteIdent(const std::string& name, Dialect d);

}  // namespace dq
