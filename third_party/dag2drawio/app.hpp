// SPDX-License-Identifier: MIT
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "graph.hpp"

namespace d2d {

extern const char* const kVersion;

// What to document.
enum class Mode {
    All,  // DAG pages and the SQL lineage page
    Sql,  // only SQL lineage: *.sql files and SQL found inside DAG tasks
    Dag,  // only DAG structure: no lineage page, no tables unless taskSql is 1
};

const char* modeName(Mode m);                         // "all", "sql", "dag"
bool parseMode(const std::string& text, Mode& mode);  // accepts all/sql/dag/python

struct Options {
    std::vector<std::string> inputs;  // files or folders (UTF-8)
    std::string output;               // output file, "-" for stdout, empty for automatic
    std::string format = "drawio";    // drawio, mermaid, json
    Mode mode = Mode::All;
    bool split = false;           // one page per DAG
    bool leftToRight = true;
    std::string sqlGroup = "schema";  // schema, file, none
    // SQL used by tasks (sql=, query=, *.sql templates):
    // -1 automatic (used in All and Sql modes, not in Dag mode), 0 never, 1 always.
    // All: tasks are linked to the tables. Sql: the statements join the lineage.
    // Dag: tasks are linked to the tables, but there is no lineage page.
    int taskSql = -1;
    bool legend = true;
    bool edgeLabels = false;
    bool queries = true;          // show SELECT-only statements
    bool allPython = false;       // parse every .py file, not only pipeline code
    bool flow = true;             // "Data flow" page: each DAG as one block between the data it reads and writes
    bool mergeTechTables = true;  // show x_tmp, x_tmp_local, x_local ... as the table x
    std::vector<std::string> excludes;
};

struct SourceFile {
    std::string path;     // display path, relative to the input root, '/' separators
    std::string absPath;  // absolute path (UTF-8), may be empty in tests
    std::string text;
    bool isSql = false;
};

// True if SQL used by tasks is analyzed for these options.
bool useTaskSql(const Options& opt);

struct RunStats {
    int sqlFiles = 0;
    int pyFiles = 0;
    int pipelineFiles = 0;
    int dags = 0;
    int tasks = 0;
    int sqlTasks = 0;  // tasks with SQL that was analyzed
    int tables = 0;
    int edges = 0;
    int pages = 0;
    std::vector<std::string> warnings;
    std::string outputPath;
};

using LogFn = std::function<void(const std::string&)>;

// Builds the graphs (diagram pages) from loaded files. No file system access
// except for resolving *.sql templates referenced by tasks.
std::vector<Graph> buildGraphs(const std::vector<SourceFile>& files, const Options& opt, RunStats& stats);

// Renders the pages in the selected format.
std::string renderOutput(const std::vector<Graph>& pages, const Options& opt);

// Collects files from the inputs. Returns false and sets `error` if nothing usable was found.
bool collectFiles(const Options& opt, std::vector<SourceFile>& files, std::string& error, const LogFn& log);

// Whole pipeline: collect, analyze, render and write the output file.
// If the output is "-", the text is stored in `stdoutText` instead of a file.
bool run(const Options& opt, RunStats& stats, std::string& error, const LogFn& log,
         std::string* stdoutText = nullptr);

// Default output file name for the inputs.
std::string defaultOutputPath(const Options& opt);

// Writes text to a file (UTF-8 path), creating parent folders.
bool writeOutputFile(const std::string& path, const std::string& text, std::string& error);

}  // namespace d2d
