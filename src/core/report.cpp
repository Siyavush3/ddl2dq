// SPDX-License-Identifier: MIT
// HTML report. The markup uses tables and simple CSS, so it looks the same in a browser
// and in the Qt rich text view of the desktop app (which ignores what it does not know,
// for example border-radius).
#include <algorithm>
#include <cctype>
#include <sstream>
#include <string>
#include <vector>

#include "emit.hpp"
#include "util.hpp"

namespace dq {

namespace {

using d2d::join;
using d2d::replaceAll;

struct Colors {
    const char* bg;
    const char* text;
    const char* muted;
    const char* border;
    const char* card;
    const char* accent;
    const char* srcBg;
    const char* srcFg;
    const char* finBg;
    const char* finFg;
    const char* midBg;
    const char* midFg;
    const char* tmpBg;
    const char* tmpFg;
    const char* unkBg;
    const char* unkFg;
    const char* noteBg;
    const char* noteFg;
    const char* sqlBg;
    const char* sqlFg;
};

const Colors kLight{"#ffffff", "#1f2328", "#656d76", "#d8dee4", "#f6f8fa", "#0969da", "#ddf4ff", "#0550ae",
                    "#dafbe1", "#116329", "#fbefff", "#6e40c9", "#fff8c5", "#7d4e00", "#eaeef2", "#424a53",
                    "#fff8c5", "#6c4400", "#ddf4ff", "#0550ae"};
const Colors kDark{"#0d1117", "#e6edf3", "#8d96a0", "#30363d", "#161b22", "#4493f8", "#0c2d6b", "#79c0ff",
                   "#0f3d1e", "#56d364", "#2b1a4a", "#d2a8ff", "#3b2a00", "#e3b341", "#21262d", "#b1bac4",
                   "#2e2400", "#e3b341", "#0c2d6b", "#79c0ff"};

std::string css(const Colors& c) {
    std::ostringstream o;
    o << "body { background-color: " << c.bg << "; color: " << c.text << "; }\n"
      << "a { color: " << c.accent << "; text-decoration: none; }\n"
      << ".muted, .why, .sub, th { color: " << c.muted << "; }\n"
      << "th { background-color: " << c.card << "; border-bottom: 1px solid " << c.border << "; }\n"
      << "td.cell { border-bottom: 1px solid " << c.border << "; }\n"
      << "td.stat { background-color: " << c.card << "; border: 1px solid " << c.border << "; }\n"
      << ".num { color: " << c.text << "; }\n"
      << ".r-source { background-color: " << c.srcBg << "; color: " << c.srcFg << "; }\n"
      << ".r-final { background-color: " << c.finBg << "; color: " << c.finFg << "; }\n"
      << ".r-intermediate { background-color: " << c.midBg << "; color: " << c.midFg << "; }\n"
      << ".r-temp { background-color: " << c.tmpBg << "; color: " << c.tmpFg << "; }\n"
      << ".r-unknown, .db { background-color: " << c.unkBg << "; color: " << c.unkFg << "; }\n"
      << ".sql { background-color: " << c.sqlBg << "; color: " << c.sqlFg << "; }\n"
      << ".warn { background-color: " << c.noteBg << "; color: " << c.noteFg << "; }\n"
      << "td.note { background-color: " << c.noteBg << "; color: " << c.noteFg << "; }\n"
      << "td.card { background-color: " << c.card << "; border: 1px solid " << c.border << "; }\n"
      << "code, .kind, .tname { color: " << c.text << "; }\n";
    return o.str();
}

const char* const kBaseCss = R"(body { font-family: "Segoe UI", -apple-system, "Helvetica Neue", Arial, sans-serif;
       font-size: 10pt; margin: 18px 22px; }
h1 { font-size: 17pt; font-weight: 600; margin: 0 0 2px 0; }
h2 { font-size: 13pt; font-weight: 600; margin: 22px 0 4px 0; }
code, .kind, .tname { font-family: "Cascadia Mono", Consolas, "SF Mono", Menlo, monospace; }
.tname { font-size: 12.5pt; font-weight: 600; }
p.thead { margin: 26px 0 2px 0; }
.sub { font-size: 9.5pt; margin: 0 0 12px 0; }
table { border-collapse: collapse; }
th { text-align: left; font-weight: 600; font-size: 9pt; padding: 6px 10px; }
td.cell { padding: 7px 10px; vertical-align: top; }
td.stat { padding: 10px 16px; }
.num { font-size: 18pt; font-weight: 600; }
.lbl { font-size: 9pt; }
.badge { font-size: 8.5pt; font-weight: 600; padding: 1px 7px; border-radius: 10px; white-space: nowrap; }
.why { font-size: 8.5pt; }
.kind { font-size: 8.5pt; }
.meta { margin: 0 0 8px 0; }
td.note { padding: 6px 10px; font-size: 9pt; }
td.card { padding: 10px 14px; }
.right { text-align: right; }
)";

std::string esc(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char ch : s) {
        switch (ch) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            default: o += ch;
        }
    }
    return o;
}

std::string roleClass(const std::string& role) {
    if (role == "source" || role == "final" || role == "intermediate" || role == "temp") return "r-" + role;
    return "r-unknown";
}

std::string badge(const std::string& cls, const std::string& text) {
    // &nbsp; gives the badge some room in the Qt view, which has no padding for inline text.
    return "<span class=\"badge " + cls + "\">&nbsp;" + esc(text) + "&nbsp;</span>";
}

std::string kindName(const std::string& kind, bool ru) {
    static const char* const names[][3] = {
        {"not_empty", "rows", "строки"},
        {"schema", "schema", "схема"},
        {"unique", "unique", "уникальность"},
        {"unmerged", "merges", "схлопывание"},
        {"not_null", "NULL", "NULL"},
        {"empty_values", "placeholders", "заглушки"},
        {"freshness", "freshness", "свежесть"},
        {"accepted_values", "values", "значения"},
        {"row_count_diff", "vs source", "с источником"},
        {"volume", "volume", "объём"},
        {"unknown_values", "code values", "значения кода"},
        {"new_values", "new values", "новые значения"},
        {"orphan_values", "references", "справочники"},
    };
    for (const auto& n : names) {
        if (kind == n[0]) return ru ? n[2] : n[1];
    }
    return kind;
}

std::string anchor(const std::string& name) {
    std::string a = "t-";
    for (char ch : name) a += (std::isalnum(static_cast<unsigned char>(ch)) ? ch : '-');
    return a;
}

// "`x`" from the check texts becomes <code>x</code>.
std::string richText(const std::string& s) {
    std::string e = esc(s);
    std::string out;
    bool open = false;
    for (char ch : e) {
        if (ch == '`') {
            out += open ? "</code>" : "<code>";
            open = !open;
        } else {
            out += ch;
        }
    }
    if (open) out += "</code>";
    return out;
}

}  // namespace

std::string emitHtml(const Plan& plan, const EmitOptions& opt, const std::string& sqlDir, const std::string& theme,
                     bool full) {
    const bool ru = opt.lang == "ru";
    auto t = [ru](const char* en, const char* r) { return std::string(ru ? r : en); };
    int total = 0, inSql = 0;
    std::vector<std::string> dagNames;
    for (const auto& tp : plan.tables) {
        for (const auto& c : tp.checks) {
            ++total;
            inSql += !c.enforced;
        }
        for (const auto* d : tp.dags) {
            if (std::find(dagNames.begin(), dagNames.end(), d->name) == dagNames.end()) dagNames.push_back(d->name);
        }
    }

    std::ostringstream o;
    o << "<!DOCTYPE html>\n<html lang=\"" << (ru ? "ru" : "en") << "\">\n<head>\n<meta charset=\"utf-8\">\n"
      << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
      << "<title>" << t("Data quality checks", "Проверки качества данных") << "</title>\n<style>\n"
      << kBaseCss;
    if (theme == "dark") {
        o << css(kDark);
    } else {
        o << css(kLight);
        if (theme == "auto") o << "@media (prefers-color-scheme: dark) {\n" << css(kDark) << "}\n";
    }
    if (!full) o << "body { margin: 4px 10px; } p.thead { margin-top: 6px; }\n";
    o << "</style>\n</head>\n<body>\n";

    if (full) {
    o << "<h1>" << t("Data quality checks", "Проверки качества данных") << "</h1>\n";
    o << "<p class=\"sub\">ddl2dq" << (opt.version.empty() ? "" : " " + esc(opt.version)) << " &middot; "
      << t("generated from the DDL", "по DDL")
      << (dagNames.empty() ? "" : t(" and the pipeline graph", " и графу пайплайнов")) << "</p>\n";

    // Stat cards
    auto stat = [&](int n, const std::string& label) {
        o << "<td class=\"stat\"><div class=\"num\">" << n << "</div><div class=\"lbl muted\">" << esc(label)
          << "</div></td>";
    };
    o << "<!--stats--><table cellspacing=\"8\" style=\"margin-left: -8px;\"><tr>";
    stat(static_cast<int>(plan.tables.size()), t("tables", "таблиц"));
    stat(total, t("checks", "проверок"));
    stat(inSql, t("in SQL", "в SQL"));
    stat(total - inSql, t("enforced by the DB", "гарантирует БД"));
    if (!dagNames.empty()) stat(static_cast<int>(dagNames.size()), "DAG");
    if (!plan.skipped.empty()) stat(static_cast<int>(plan.skipped.size()), t("skipped", "пропущено"));
    o << "</tr></table><!--/stats-->\n";

    if (plan.tables.empty()) {
        o << "<p class=\"muted\">" << t("No table got checks.", "Ни одна таблица не получила проверок.") << "</p>\n";
    }

    // Overview
    if (!plan.tables.empty()) {
        o << "<h2>" << t("Tables", "Таблицы") << "</h2>\n";
        o << "<table width=\"100%\" cellspacing=\"0\"><tr><th>" << t("Table", "Таблица") << "</th><th>"
          << t("Role", "Роль") << "</th><th>DAG</th><th class=\"right\">" << t("Checks", "Проверок")
          << "</th><th class=\"right\">" << t("In SQL", "В SQL") << "</th>" << (sqlDir.empty() ? "" : "<th>SQL</th>")
          << "</tr>\n";
        for (const auto& tp : plan.tables) {
            int n = 0;
            for (const auto& c : tp.checks) n += !c.enforced;
            std::vector<std::string> dags;
            for (const auto* d : tp.dags) {
                dags.push_back("<code>" + esc(d->name) + "</code>" +
                               (d->schedule.empty() ? "" : " <span class=\"muted\">" + esc(d->schedule) + "</span>"));
            }
            o << "<tr><td class=\"cell\"><a href=\"#" << anchor(tp.name()) << "\"><code>" << esc(tp.name())
              << "</code></a></td><td class=\"cell\">" << badge(roleClass(tp.role), roleName(tp.role, opt.lang))
              << "</td><td class=\"cell\">" << (dags.empty() ? "<span class=\"muted\">&mdash;</span>" : join(dags, "<br>"))
              << "</td><td class=\"cell right\">" << tp.checks.size() << "</td><td class=\"cell right\">" << n << "</td>";
            if (!sqlDir.empty()) {
                o << "<td class=\"cell\">";
                if (tp.hasSqlChecks()) {
                    std::string f = sqlDir + "/" + sqlFileName(tp);
                    o << "<a href=\"" << esc(replaceAll(f, " ", "%20")) << "\">" << esc(sqlFileName(tp)) << "</a>";
                } else {
                    o << "<span class=\"muted\">&mdash;</span>";
                }
                o << "</td>";
            }
            o << "</tr>\n";
        }
        o << "</table>\n";
    }

    }  // full

    // One section per table
    for (const auto& tp : plan.tables) {
        const Table& tb = *tp.table;
        o << "<p class=\"thead\"><a name=\"" << anchor(tp.name()) << "\"></a><span class=\"tname\">" << esc(tp.name())
          << "</span>&nbsp;&nbsp;" << badge(roleClass(tp.role), roleName(tp.role, opt.lang)) << "</p>\n";
        std::vector<std::string> meta;
        std::string dialect = dialectName(tb.dialect);
        if (dialect == "clickhouse") dialect = "ClickHouse";
        else if (dialect == "postgres") dialect = "PostgreSQL";
        else if (dialect == "greenplum") dialect = "Greenplum";
        meta.push_back(esc(dialect));
        if (!tb.engine.empty()) {
            meta.push_back(esc(tb.engine == "Distributed" && !tb.localEngine.empty() ? "Distributed → " + tb.localEngine
                                                                                      : tb.engine));
        }
        for (const auto* d : tp.dags) {
            meta.push_back("DAG <code>" + esc(d->name) + "</code>" + (d->schedule.empty() ? "" : " (" + esc(d->schedule) + ")"));
        }
        if (!tp.windowColumn.empty()) {
            meta.push_back(t("rows where ", "строки, где ") + "<code>" + esc(tp.windowColumn) + "</code> &ge; " +
                           (tb.dialect == Dialect::ClickHouse ? "today()" : "current_date") + " &minus; " +
                           std::to_string(tp.windowDays));
        }
        o << "<p class=\"meta muted\">" << join(meta, " &middot; ") << "</p>\n";
        if (!tb.comment.empty()) o << "<p class=\"meta\">" << esc(tb.comment) << "</p>\n";

        o << "<table width=\"100%\" cellspacing=\"0\">\n";
        for (const auto& c : tp.checks) {
            std::string why = explain(c.why, opt.lang);
            std::string what = describeCheck(c, opt.lang);
            o << "<tr><td class=\"cell\" width=\"110\"><span class=\"kind muted\">" << esc(kindName(c.kind, ru))
              << "</span></td><td class=\"cell\">" << richText(what);
            if (!why.empty() && what.find(why) == std::string::npos) o << "<br><span class=\"why\">" << richText(why) << "</span>";
            for (const auto& d : c.details) o << "<br><span class=\"why\">&middot; " << richText(explain(d, opt.lang)) << "</span>";
            o << "</td><td class=\"cell right\" width=\"60\">"
              << (c.enforced ? badge("db", t("DB", "БД"))
                  : c.warn   ? badge("warn", t("warning", "внимание"))
                             : badge("sql", "SQL"))
              << "</td></tr>\n";
        }
        o << "</table>\n";
        if (!tp.notes.empty()) {
            o << "<table width=\"100%\" cellspacing=\"0\" style=\"margin-top: 6px;\">";
            for (const auto& n : tp.notes) {
                o << "<tr><td class=\"note\">&#9888; " << t("Not checked: ", "Не проверяется: ")
                  << richText(explain(n, opt.lang)) << "</td></tr>";
            }
            o << "</table>\n";
        }
    }

    if (!plan.skipped.empty()) {
        o << "<h2>" << t("Skipped tables", "Пропущенные таблицы") << "</h2>\n<table width=\"100%\" cellspacing=\"0\">\n";
        for (const auto& s : plan.skipped) {
            o << "<tr><td class=\"cell\"><code>" << esc(s.name) << "</code></td><td class=\"cell muted\">"
              << richText(explain(s.reason, opt.lang)) << "</td></tr>\n";
        }
        o << "</table>\n";
    }

    if (full) o << "<p class=\"sub\" style=\"margin-top: 22px;\">"
      << t("Legend: SQL — checked by the generated query; DB — the database enforces it (constraint or type). "
           "Change the policy in dq-rules.yml.",
           "SQL — проверяется сгенерированным запросом; БД — гарантирует сама база (ограничение или тип). "
           "Политика проверок — в dq-rules.yml.")
      << "</p>\n";
    o << "</body>\n</html>\n";
    return o.str();
}

}  // namespace dq
