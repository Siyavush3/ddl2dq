// SPDX-License-Identifier: MIT
// ddl2dq command line tool.
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include "app.hpp"
#include "util.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

const char* const kUsage = R"(ddl2dq: data quality checks from DDL and the pipeline graph

Usage:
  ddl2dq [options] DDL...

  DDL                      CREATE TABLE files or folders (*.sql, *.ddl) for ClickHouse,
                           PostgreSQL or Greenplum

Graph (roles of tables, direct copies, DAG schedules):
  -g, --graph FILE         dag2drawio JSON (dag2drawio PROJECT -f json -o graph.json)
  -p, --project DIR        read DAGs and SQL from DIR with the built-in dag2drawio core
                           (can be repeated; no separate dag2drawio run is needed)

Policy and output:
  -r, --rules FILE         dq-rules.yml with the project policy
  -f, --format LIST        sql,dbt,soda,md,html (default: all five)
  -o, --output DIR         output folder (default: dq-checks); "-" prints one format
  -t, --tables LIST        only these tables (comma separated, * and ? allowed),
                           for example the tables changed in a pull request
  -d, --dialect NAME       clickhouse, postgres or greenplum, for DDL without clear marks
      --check-only         SQL returns only the ok_* columns (for SQLCheckOperator)
      --lang en|ru         language of the checklist and the report (default: en)
  -q, --quiet              print only errors
  -h, --help               this help
  -v, --version            version

Output:
  sql/<table>.sql          one query per table: all metrics in one pass, ok_* flags
  dbt/dq_sources.yml       dbt sources with data tests (not_null, unique, freshness ...)
  soda/<schema>.yml        SodaCL checks
  dq-checklist.md          checklist for a pull request
  dq-report.html           report to read in a browser (light and dark)

Examples:
  ddl2dq ddl/
  ddl2dq ddl/ -p dags/ -r dq-rules.yml
  ddl2dq ddl/ -g graph.json -f md -o - --tables "dm.*" > comment.md

Exit code: 0 success, 1 error, 2 bad arguments.
)";

int fail(const std::string& msg) {
    std::cerr << "ddl2dq: " << msg << "\n(see ddl2dq --help)\n";
    return 2;
}

std::vector<std::string> splitList(const std::string& v) {
    std::vector<std::string> r;
    for (const auto& p : d2d::split(v, ',')) {
        std::string s = d2d::trim(p);
        if (!s.empty()) r.push_back(s);
    }
    return r;
}

#ifdef _WIN32
std::vector<std::string> utf8Args() {
    std::vector<std::string> out;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return out;
    for (int i = 0; i < argc; ++i) {
        int len = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(len > 0 ? static_cast<size_t>(len - 1) : 0, '\0');
        if (len > 1) WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, &s[0], len, nullptr, nullptr);
        out.push_back(s);
    }
    LocalFree(argv);
    return out;
}
#endif

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args = utf8Args();
    if (args.empty()) {
        for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
    }
#else
    std::vector<std::string> args(argv, argv + argc);
#endif
    dq::Options opt;
    bool quiet = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto value = [&](std::string& out) -> bool {
            if (i + 1 >= args.size()) return false;
            out = args[++i];
            return true;
        };
        std::string v;
        if (a == "-h" || a == "--help" || a == "/?") {
            std::cout << kUsage;
            return 0;
        } else if (a == "-v" || a == "--version") {
            std::cout << "ddl2dq " << dq::kVersion << "\n";
            return 0;
        } else if (a == "-g" || a == "--graph") {
            if (!value(opt.graph)) return fail("missing value for " + a);
        } else if (a == "-p" || a == "--project") {
            if (!value(v)) return fail("missing value for " + a);
            opt.projects.push_back(v);
        } else if (a == "-r" || a == "--rules") {
            if (!value(opt.rules)) return fail("missing value for " + a);
        } else if (a == "-f" || a == "--format") {
            if (!value(v)) return fail("missing value for " + a);
            opt.formats.clear();
            for (auto f : splitList(d2d::toLower(v))) {
                if (f == "all") {
                    opt.formats = {"sql", "dbt", "soda", "md", "html"};
                    break;
                }
                if (f == "markdown") f = "md";
                if (f == "sodacl") f = "soda";
                if (f != "sql" && f != "dbt" && f != "soda" && f != "md" && f != "html") return fail("unknown format: " + f);
                opt.formats.push_back(f);
            }
            if (opt.formats.empty()) return fail("empty format list");
        } else if (a == "-o" || a == "--output") {
            if (!value(opt.output)) return fail("missing value for " + a);
        } else if (a == "-t" || a == "--tables") {
            if (!value(v)) return fail("missing value for " + a);
            for (const auto& t : splitList(v)) opt.only.push_back(t);
        } else if (a == "-d" || a == "--dialect") {
            if (!value(v)) return fail("missing value for " + a);
            if (!dq::parseDialect(v, opt.dialect)) return fail("unknown dialect: " + v);
        } else if (a == "--check-only") {
            opt.checkOnly = true;
        } else if (a == "--lang") {
            if (!value(v)) return fail("missing value for " + a);
            v = d2d::toLower(v);
            if (v != "en" && v != "ru") return fail("unknown language: " + v + " (en or ru)");
            opt.lang = v;
        } else if (a == "-q" || a == "--quiet") {
            quiet = true;
        } else if (!a.empty() && a[0] == '-' && a != "-") {
            return fail("unknown option: " + a);
        } else {
            opt.ddl.push_back(a);
        }
    }
    if (opt.ddl.empty()) return fail("no DDL files or folders given");

    dq::RunResult res;
    std::string error, text;
    auto log = [&](const std::string& m) {
        if (!quiet) std::cerr << m << "\n";
    };
    bool ok = dq::run(opt, res, error, log, opt.output == "-" ? &text : nullptr);
    if (!quiet) {
        for (const auto& w : res.warnings) std::cerr << "warning: " << w << "\n";
    }
    if (!ok) {
        std::cerr << "ddl2dq: " << error << "\n";
        return 1;
    }
    if (opt.output == "-") {
        std::cout << text;
        std::cout.flush();
    }
    if (!quiet) {
        std::cerr << "DDL files: " << res.ddlFiles << ", tables with checks: " << res.tables << ", checks: " << res.checks
                  << " (" << res.sqlChecks << " in SQL), skipped tables: " << res.skipped << "\n";
        if (!opt.graph.empty() || !opt.projects.empty())
            std::cerr << "Graph: " << res.graphTables << " tables, " << res.dags << " DAGs\n";
        else
            std::cerr << "No graph given (-g or -p): roles and schedules are unknown, all tables get single-table checks\n";
        if (opt.output != "-") {
            std::cerr << "Written to " << opt.output << ": " << res.written.size() << " files\n";
        }
    }
    return 0;
}
