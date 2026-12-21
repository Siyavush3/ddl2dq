// SPDX-License-Identifier: MIT
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "checks.hpp"
#include "ddl.hpp"
#include "emit.hpp"
#include "pipeline.hpp"
#include "rules.hpp"

namespace dq {

extern const char* const kVersion;

struct Options {
    std::vector<std::string> ddl;       // DDL files or folders (*.sql, *.ddl)
    std::string graph;                  // dag2drawio JSON (dag2drawio -f json)
    std::vector<std::string> projects;  // folders with DAGs / SQL, read with the dag2drawio core
    std::string rules;                  // dq-rules.yml
    std::vector<std::string> formats = {"sql", "dbt", "soda", "md", "html"};
    std::string output = "dq-checks";  // folder, or "-" for stdout (one format)
    Dialect dialect = Dialect::Unknown;  // for DDL without clear markers
    std::vector<std::string> only;       // table globs
    bool checkOnly = false;              // SQL: only ok_* columns
    std::string lang = "en";             // Markdown language: en, ru
};

struct RunResult {
    int ddlFiles = 0;
    int tables = 0;       // tables with checks
    int checks = 0;
    int sqlChecks = 0;    // checks in SQL (not enforced by the database)
    int skipped = 0;
    int graphTables = 0;  // tables known from the graph
    int dags = 0;
    int sqlWrites = 0;    // statements of the projects that write tables
    std::vector<std::string> written;  // files written
    std::vector<std::string> warnings;
};

using LogFn = std::function<void(const std::string&)>;

// One output file in memory.
struct OutputFile {
    std::string path;    // relative to the output folder: "sql/dm.orders.sql"
    std::string format;  // sql, dbt, soda, md, html
    std::string table;   // sql: the table; empty for files with many tables
    std::string text;
};

// Everything a run makes, before it is written. Not copyable: the plan points into `tables`.
struct Generated {
    Generated() = default;
    Generated(const Generated&) = delete;
    Generated& operator=(const Generated&) = delete;

    std::vector<Table> tables;
    PipelineInfo graph;
    Plan plan;
    std::vector<OutputFile> files;
};

// Reads DDL from files and folders. Folders are searched for *.sql and *.ddl files.
bool loadDdl(const Options& opt, std::vector<Table>& tables, RunResult& res, std::string& error);

// Reads the graph JSON and the project folders.
bool loadGraph(const Options& opt, PipelineInfo& info, RunResult& res, std::string& error, const LogFn& log);

// Reads, plans and renders the formats of `opt` in memory. `opt.output` is not used.
bool generate(const Options& opt, Generated& out, RunResult& res, std::string& error, const LogFn& log);

// Writes the files of `gen` under `folder`; adds them to `res.written`.
bool writeFiles(const Generated& gen, const std::string& folder, RunResult& res, std::string& error);

// Whole run: read, plan, write. With output "-" the text goes to `stdoutText`.
bool run(const Options& opt, RunResult& res, std::string& error, const LogFn& log, std::string* stdoutText = nullptr);

}  // namespace dq
