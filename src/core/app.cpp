// SPDX-License-Identifier: MIT
#include "app.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <set>

#include "python.hpp"
#include "util.hpp"

// The vendored dag2drawio core has its own app.hpp: include it by path.
#include "../../third_party/dag2drawio/app.hpp"

#ifndef DDL2DQ_VERSION
#define DDL2DQ_VERSION "0.0.0"
#endif

namespace dq {

namespace fs = std::filesystem;

const char* const kVersion = DDL2DQ_VERSION;

namespace {

bool skipDir(const std::string& name) {
    static const std::set<std::string> dirs = {".git", ".svn", ".hg", "node_modules", "venv", ".venv", "__pycache__",
                                               "target", "dbt_packages", "build", "dist", ".idea", ".vscode"};
    return dirs.count(name) != 0;
}

bool isDdlFile(const fs::path& p) {
    std::string ext = d2d::toLower(d2d::pathToUtf8(p.extension()));
    return ext == ".sql" || ext == ".ddl";
}

constexpr std::uintmax_t kMaxFile = 64u * 1024 * 1024;

}  // namespace

bool loadDdl(const Options& opt, std::vector<Table>& tables, RunResult& res, std::string& error) {
    std::vector<fs::path> files;
    for (const auto& in : opt.ddl) {
        fs::path p = d2d::pathFromUtf8(in);
        std::error_code ec;
        if (fs::is_directory(p, ec)) {
            fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end;
            for (; it != end; it.increment(ec)) {
                if (ec) break;
                if (it->is_directory(ec)) {
                    if (skipDir(d2d::pathToUtf8(it->path().filename()))) it.disable_recursion_pending();
                    continue;
                }
                if (it->is_regular_file(ec) && isDdlFile(it->path())) files.push_back(it->path());
            }
        } else if (fs::is_regular_file(p, ec)) {
            files.push_back(p);
        } else {
            error = "not found: " + in;
            return false;
        }
    }
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        std::error_code ec;
        if (fs::file_size(f, ec) > kMaxFile) {
            res.warnings.push_back(d2d::displayPath(f) + ": larger than 64 MB, skipped");
            continue;
        }
        std::string text;
        if (!d2d::readTextFile(f, text)) {
            res.warnings.push_back(d2d::displayPath(f) + ": cannot read");
            continue;
        }
        DdlResult r = parseDdl(text, d2d::displayPath(f), opt.dialect);
        ++res.ddlFiles;
        for (auto& w : r.warnings) res.warnings.push_back(std::move(w));
        for (auto& t : r.tables) tables.push_back(std::move(t));
    }
    resolveTables(tables, res.warnings);
    if (tables.empty()) {
        error = "no CREATE TABLE statements found in " + d2d::join(opt.ddl, ", ");
        return false;
    }
    return true;
}

bool loadGraph(const Options& opt, PipelineInfo& info, RunResult& res, std::string& error, const LogFn& log) {
    if (!opt.graph.empty()) {
        std::string text;
        if (!d2d::readTextFile(d2d::pathFromUtf8(opt.graph), text)) {
            error = "cannot read " + opt.graph;
            return false;
        }
        std::string err;
        if (!loadGraphJson(text, info, err)) {
            error = opt.graph + ": " + err;
            return false;
        }
    }
    if (!opt.projects.empty()) {
        d2d::Options d;
        d.inputs = opt.projects;
        d.format = "json";
        std::vector<d2d::SourceFile> files;
        std::string err;
        if (!d2d::collectFiles(d, files, err, log)) {
            error = err;
            return false;
        }
        d2d::RunStats stats;
        std::vector<d2d::Graph> pages = d2d::buildGraphs(files, d, stats);
        for (auto& w : stats.warnings) res.warnings.push_back(w);
        addGraphs(pages, info);
        // The SQL itself: which values and joins the code uses.
        info.haveSql = true;
        for (const auto& f : files) {
            auto add = [&](std::vector<WriteQuery> ws) {
                for (auto& w : ws) info.writes.push_back(std::move(w));
            };
            if (f.isSql) {
                add(parseWrites(f.text, f.path));
            } else if (d2d::endsWith(d2d::toLower(f.path), ".py") && d2d::looksLikePipelineCode(f.text)) {
                d2d::PyOptions po;
                po.path = f.path;
                std::string stem = f.path.substr(f.path.rfind('/') == std::string::npos ? 0 : f.path.rfind('/') + 1);
                if (stem.rfind('.') != std::string::npos) stem = stem.substr(0, stem.rfind('.'));
                d2d::PyAnalysis pa = d2d::analyzePython(f.text, stem, po);
                for (const auto& dag : pa.dags) {
                    for (const auto& t : dag.tasks) {
                        for (const auto& sql : t.sqlTexts) add(parseWrites(sql, f.path, t.line));
                        for (const auto& sql : t.codeSql) add(parseWrites(sql, f.path, t.line));
                    }
                }
            }
        }
        res.sqlWrites = static_cast<int>(info.writes.size());
    }
    res.graphTables = static_cast<int>(info.roles.size());
    res.dags = static_cast<int>(info.dags.size());
    return true;
}

namespace {

bool checkFormats(const Options& opt, std::string& error) {
    for (const auto& f : opt.formats) {
        if (f != "sql" && f != "dbt" && f != "soda" && f != "md" && f != "html") {
            error = "unknown format '" + f + "' (use sql, dbt, soda, md, html)";
            return false;
        }
    }
    return true;
}

}  // namespace

bool generate(const Options& opt, Generated& out, RunResult& res, std::string& error, const LogFn& log) {
    if (!checkFormats(opt, error)) return false;
    Rules rules = Rules::defaults();
    if (!opt.rules.empty()) {
        std::string text;
        if (!d2d::readTextFile(d2d::pathFromUtf8(opt.rules), text)) {
            error = "cannot read " + opt.rules;
            return false;
        }
        if (!loadRules(text, rules, error, res.warnings)) return false;
    }
    if (!loadDdl(opt, out.tables, res, error)) return false;
    if (!loadGraph(opt, out.graph, res, error, log)) return false;

    PlanOptions po;
    po.only = opt.only;
    out.plan = makePlan(out.tables, out.graph, rules, po);
    if (!out.graph.haveSql && log)
        log("unknown_values and orphan_values read the SQL of the pipelines: give the project folders (--project)");
    res.tables = static_cast<int>(out.plan.tables.size());
    res.skipped = static_cast<int>(out.plan.skipped.size());
    for (const auto& tp : out.plan.tables) {
        for (const auto& c : tp.checks) {
            ++res.checks;
            res.sqlChecks += !c.enforced;
        }
    }

    EmitOptions eo;
    eo.checkOnly = opt.checkOnly;
    eo.lang = opt.lang;
    eo.version = kVersion;
    auto has = [&](const char* f) { return std::find(opt.formats.begin(), opt.formats.end(), f) != opt.formats.end(); };
    if (has("sql")) {
        for (const auto& tp : out.plan.tables) {
            std::string sql = emitSql(tp, eo);
            if (!sql.empty()) out.files.push_back({"sql/" + sqlFileName(tp), "sql", tp.name(), sql});
        }
    }
    if (has("dbt") && !out.plan.tables.empty()) out.files.push_back({"dbt/dq_sources.yml", "dbt", "", emitDbt(out.plan, eo)});
    if (has("soda")) {
        for (const auto& kv : emitSoda(out.plan, eo)) out.files.push_back({"soda/" + kv.first, "soda", "", kv.second});
    }
    if (has("md")) out.files.push_back({"dq-checklist.md", "md", "", emitMarkdown(out.plan, eo, has("sql") ? "sql" : "")});
    if (has("html")) out.files.push_back({"dq-report.html", "html", "", emitHtml(out.plan, eo, has("sql") ? "sql" : "")});
    return true;
}

bool writeFiles(const Generated& gen, const std::string& folder, RunResult& res, std::string& error) {
    fs::path root = d2d::pathFromUtf8(folder);
    for (const auto& f : gen.files) {
        fs::path p = root / d2d::pathFromUtf8(f.path);
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        if (!d2d::writeTextFile(p, f.text)) {
            error = "cannot write " + d2d::displayPath(p);
            return false;
        }
        res.written.push_back(d2d::displayPath(p));
    }
    return true;
}

bool run(const Options& opt, RunResult& res, std::string& error, const LogFn& log, std::string* stdoutText) {
    if (!checkFormats(opt, error)) return false;
    const bool toStdout = opt.output == "-";
    if (toStdout && opt.formats.size() != 1) {
        error = "with -o - choose one format: -f sql, -f dbt, -f soda, -f md or -f html";
        return false;
    }
    Generated gen;
    if (!generate(opt, gen, res, error, log)) return false;
    if (!toStdout) return writeFiles(gen, opt.output, res, error);
    std::string out;
    if (opt.formats[0] == "md" || opt.formats[0] == "html") {
        // A checklist printed alone has no SQL files to link to.
        EmitOptions eo;
        eo.lang = opt.lang;
        eo.version = kVersion;
        out = opt.formats[0] == "md" ? emitMarkdown(gen.plan, eo, "") : emitHtml(gen.plan, eo, "");
    } else {
        for (const auto& f : gen.files) out += (out.empty() ? "" : "\n") + f.text;
    }
    if (stdoutText) *stdoutText = out;
    return true;
}

}  // namespace dq
