// SPDX-License-Identifier: MIT
#include "emit.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>
#include <sstream>

#include "util.hpp"

namespace dq {

using d2d::iequals;
using d2d::join;
using d2d::replaceAll;
using d2d::toLower;

namespace {

std::string fmt(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.4f", v);
    std::string s = buf;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s.empty() ? "0" : s;
}

std::string pct(double share) { return fmt(share * 100) + "%"; }

// ClickHouse also reads backslash escapes in string literals; PostgreSQL (standard strings) does not.
std::string sqlString(const std::string& s, bool clickhouse) {
    std::string v = clickhouse ? replaceAll(s, "\\", "\\\\") : s;
    return "'" + replaceAll(v, "'", "''") + "'";
}

std::string yamlString(const std::string& s) { return "'" + replaceAll(s, "'", "''") + "'"; }

bool isReserved(const std::string& low) {
    static const std::set<std::string> words = {
        "all",    "and",   "any",    "as",     "asc",       "between", "by",     "case",   "check",  "column",
        "create", "cross", "date",   "default", "desc",     "distinct", "else",  "end",    "from",   "full",
        "group",  "having", "in",    "index",  "inner",     "insert",  "interval", "into", "is",     "join",
        "key",    "left",  "like",   "limit",  "not",       "null",    "on",     "or",     "order",  "outer",
        "primary", "right", "select", "table", "then",      "to",      "union",  "unique", "user",   "using",
        "when",   "where", "with",   "year",   "month",     "day",     "hour",   "time",   "timestamp", "final"};
    return words.count(low) != 0;
}

}  // namespace

std::string quoteIdent(const std::string& name, Dialect d) {
    bool plain = !name.empty() && !std::isdigit(static_cast<unsigned char>(name[0]));
    for (char c : name) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) plain = false;
    }
    if (isPostgresLike(d) && name != toLower(name)) plain = false;
    if (plain && isReserved(toLower(name))) plain = false;
    if (plain) return name;
    if (d == Dialect::ClickHouse) return "`" + replaceAll(name, "`", "``") + "`";
    return "\"" + replaceAll(name, "\"", "\"\"") + "\"";
}

namespace {

std::string tableRef(const Table& t) {
    if (t.schema.empty()) return quoteIdent(t.name, t.dialect);
    return quoteIdent(t.schema, t.dialect) + "." + quoteIdent(t.name, t.dialect);
}

// A reference to a table that is only known by name (from the graph): keep dots as separators.
std::string nameRef(const std::string& name, Dialect d) {
    std::vector<std::string> parts = d2d::split(name, '.');
    std::vector<std::string> q;
    for (const auto& p : parts) q.push_back(quoteIdent(p, d));
    return join(q, ".");
}

class SqlWriter {
public:
    SqlWriter(const TablePlan& tp, const EmitOptions& opt)
        : tp_(tp), t_(*tp.table), d_(t_.dialect), ch_(d_ == Dialect::ClickHouse), opt_(opt) {}

    std::string run() {
        if (!tp_.hasSqlChecks()) return {};
        std::vector<std::pair<std::string, std::string>> metrics;  // expression, alias
        std::vector<std::pair<std::string, std::string>> oks;      // condition, name
        const std::string self = tableRef(t_);
        const std::string winFilter = filter(self, tp_.windowColumn, tp_.windowDays, true);
        metrics.emplace_back(count(), "total_rows");
        std::vector<std::string> enforced;
        for (const auto& c : tp_.checks) {
            if (c.enforced) {
                enforced.push_back(describe(c));
                continue;
            }
            if (c.kind == "not_empty") {
                oks.emplace_back("total_rows > 0", "ok_not_empty");
            } else if (c.kind == "schema") {
                std::vector<std::string> names;
                for (const auto& col : c.columns) names.push_back(sqlString(ch_ ? col : toLower(col), ch_));
                std::string q;
                if (ch_) {
                    std::string db = t_.schema.empty() ? "currentDatabase()" : sqlString(t_.schema, true);
                    q = "(SELECT count() FROM system.columns WHERE database = " + db + " AND table = " +
                        sqlString(t_.name, true) + " AND name IN (" + join(names, ", ") + "))";
                } else {
                    std::string sch = t_.schema.empty() ? "current_schema()" : sqlString(toLower(t_.schema), false);
                    q = "(SELECT count(*) FROM information_schema.columns WHERE table_schema = " + sch +
                        " AND lower(table_name) = " + sqlString(toLower(t_.name), false) + " AND lower(column_name) IN (" +
                        join(names, ", ") + "))";
                }
                metrics.emplace_back(q, c.id);
                oks.emplace_back(c.id + " = " + std::to_string(c.columns.size()), "ok_schema");
            } else if (c.kind == "unique") {
                std::vector<std::string> ex;
                for (const auto& e : c.exprs) ex.push_back(expr(e));
                std::string m;
                if (ch_) {
                    m = "count() - uniqExact(" + join(ex, ", ") + ")";
                } else if (ex.size() == 1) {
                    m = "count(" + ex[0] + ") - count(DISTINCT " + ex[0] + ")";
                } else {
                    m = "count(*) - count(DISTINCT (" + join(ex, ", ") + "))";
                }
                metrics.emplace_back(m, c.id);
                oks.emplace_back(c.id + " = 0", "ok_" + c.id);
            } else if (c.kind == "unmerged") {
                metrics.emplace_back("(SELECT count() FROM " + self + " FINAL" + winFilter + ")", c.id);
                oks.emplace_back("total_rows - " + c.id + " <= total_rows * " + fmt(c.threshold), "ok_unmerged");
            } else if (c.kind == "not_null") {
                metrics.emplace_back(countIf(col(c.columns[0]) + " IS NULL"), c.id);
                oks.emplace_back(limit(c), "ok_" + c.id);
            } else if (c.kind == "empty_values") {
                std::vector<std::string> conds;
                for (const auto& e : c.exprs) conds.push_back(replaceAll(e, "{c}", col(c.columns[0])));
                metrics.emplace_back(countIf(join(conds, " OR ")), c.id);
                oks.emplace_back(limit(c), "ok_" + c.id);
            } else if (c.kind == "freshness") {
                metrics.emplace_back(freshness(c, self), c.id);
                oks.emplace_back(c.id + " <= " + fmt(c.threshold), "ok_freshness");
            } else if (c.kind == "accepted_values") {
                std::vector<std::string> vals;
                for (const auto& v : c.values) vals.push_back(sqlString(v, ch_));
                metrics.emplace_back(countIf(col(c.columns[0]) + " NOT IN (" + join(vals, ", ") + ")"), c.id);
                oks.emplace_back(c.id + " = 0", "ok_" + c.id);
            } else if (c.kind == "unknown_values") {
                std::vector<std::string> vals;
                for (const auto& v : c.values) vals.push_back(sqlString(v, ch_));
                const std::string x = col(c.columns[0]);
                std::string cond = x + " IS NOT NULL AND " + x + " NOT IN (" + join(vals, ", ") + ")";
                metrics.emplace_back(countIf(cond), c.id);
                metrics.emplace_back(sample(x, cond), c.id + "_sample");
                flag(c, c.id + " = 0");
            } else if (c.kind == "new_values") {
                const std::string x = col(c.columns[0]), w = col(tp_.windowColumn);
                std::string extra = tp_.where.empty() ? "" : " AND (" + tp_.where + ")";
                std::string before = "SELECT DISTINCT " + x + " FROM " + self + " WHERE " + w + " >= " + today() + " - " +
                                     std::to_string(tp_.windowDays + c.periodDays) + " AND " + w + " < " + today() + " - " +
                                     std::to_string(tp_.windowDays) + " AND " + x + " IS NOT NULL" + extra;
                std::string cond = x + " IS NOT NULL AND " + x + notIn(nullptr) + "(" + before + ")";
                metrics.emplace_back(countIf(cond), c.id);
                metrics.emplace_back(sample(x, cond), c.id + "_sample");
                flag(c, c.id + " = 0");
            } else if (c.kind == "orphan_values") {
                std::vector<std::string> mine, theirs, present;
                for (const auto& x : c.columns) {
                    mine.push_back(col(x));
                    present.push_back(col(x) + " IS NOT NULL");
                }
                for (const auto& x : c.exprs) theirs.push_back(quoteIdent(x, d_));
                std::string ref = c.other ? tableRef(*c.other) : nameRef(c.otherName, d_);
                std::string lhs = mine.size() == 1 ? mine[0] : "(" + join(mine, ", ") + ")";
                std::string cond = join(present, " AND ") + " AND " + lhs + notIn(c.other) + "(SELECT " + join(theirs, ", ") +
                                   " FROM " + ref + ")";
                metrics.emplace_back(countIf(cond), c.id);
                std::string key = mine.size() == 1 ? mine[0] : (ch_ ? "tuple(" : "ROW(") + join(mine, ", ") + ")";
                metrics.emplace_back(sample(key, cond), c.id + "_sample");
                flag(c, c.id + " = 0");
            } else if (c.kind == "row_count_diff") {
                bool windows = !tp_.windowColumn.empty() && !c.otherWindowColumn.empty();
                std::string src = c.other ? tableRef(*c.other) : nameRef(c.otherName, d_);
                std::string srcFilter = windows ? filter(src, c.otherWindowColumn, tp_.windowDays, false) : "";
                metrics.emplace_back("(SELECT " + count() + " FROM " + src + srcFilter + ")", "source_rows");
                std::string target = "total_rows";
                if (!windows && !winFilter.empty()) {
                    std::string whereOnly = tp_.where.empty() ? "" : " WHERE " + tp_.where;
                    metrics.emplace_back("(SELECT " + count() + " FROM " + self + whereOnly + ")", "target_rows");
                    target = "target_rows";
                }
                oks.emplace_back(target + " >= source_rows * " + fmt(1 - c.threshold), "ok_row_count_diff");
            } else if (c.kind == "volume") {
                const std::string w = col(c.columns[0]);
                std::string extra = tp_.where.empty() ? "" : " AND (" + tp_.where + ")";
                metrics.emplace_back("(SELECT " + count() + " FROM " + self + " WHERE " + w + " >= " + today() + " - 1 AND " +
                                         w + " < " + today() + extra + ")",
                                     "rows_last_day");
                metrics.emplace_back("(SELECT " + count() + " FROM " + self + " WHERE " + w + " >= " + today() + " - " +
                                         std::to_string(c.periodDays + 1) + " AND " + w + " < " + today() + " - 1" +
                                         extra + ") / " + (ch_ ? std::to_string(c.periodDays) : std::to_string(c.periodDays) + ".0"),
                                     "avg_rows_before");
                oks.emplace_back("rows_last_day >= avg_rows_before * " + fmt(1 - c.threshold), "ok_volume");
            }
        }
        // Warnings are separate columns: a SQLCheckOperator fails only on ok_*.
        oks.insert(oks.end(), pendingOk_.begin(), pendingOk_.end());
        if (opt_.checkOnly) {
            if (oks.empty()) oks.emplace_back("1 = 1", "ok_no_errors");
        } else {
            oks.insert(oks.end(), warns_.begin(), warns_.end());
        }
        std::ostringstream out;
        header(out, enforced);
        out << "WITH m AS (\n    SELECT\n";
        for (size_t i = 0; i < metrics.size(); ++i) {
            out << "        " << metrics[i].first << " AS " << metrics[i].second << (i + 1 < metrics.size() ? "," : "")
                << "\n";
        }
        out << "    FROM " << self << winFilter << "\n)\nSELECT\n";
        if (!opt_.checkOnly) out << "    *,\n";
        for (size_t i = 0; i < oks.size(); ++i) {
            out << "    " << oks[i].first << " AS " << oks[i].second << (i + 1 < oks.size() ? "," : "") << "\n";
        }
        out << "FROM m;\n";
        return out.str();
    }

private:
    const TablePlan& tp_;
    const Table& t_;
    Dialect d_;
    bool ch_;
    const EmitOptions& opt_;

    std::vector<std::pair<std::string, std::string>> warns_;
    // A pending flag: ok_<id> for errors; warn_<id> for warnings (collected apart, put after the ok_* columns).
    void flag(const Check& c, const std::string& cond) {
        if (c.warn) warns_.emplace_back(cond, "warn_" + c.id);
        else pendingOk_.emplace_back(cond, "ok_" + c.id);
    }
    std::vector<std::pair<std::string, std::string>> pendingOk_;
    // NOT IN for a subquery; ClickHouse needs GLOBAL when a Distributed table is read.
    std::string notIn(const Table* other) const {
        bool global = ch_ && (!t_.distributedOver.empty() || (other && !other->distributedOver.empty()));
        return global ? " GLOBAL NOT IN " : " NOT IN ";
    }
    // Up to 10 offending values (ClickHouse) or one example (PostgreSQL, Greenplum).
    std::string sample(const std::string& x, const std::string& cond) const {
        if (ch_) return "groupUniqArrayIf(10)(" + x + ", " + cond + ")";
        return "min(CASE WHEN " + cond + " THEN " + x + "::text END)";
    }
    std::string count() const { return ch_ ? "count()" : "count(*)"; }
    std::string today() const { return ch_ ? "today()" : "current_date"; }
    std::string col(const std::string& name) const { return quoteIdent(name, d_); }
    std::string countIf(const std::string& cond) const {
        if (ch_) return "countIf(" + cond + ")";
        return "coalesce(sum(CASE WHEN " + cond + " THEN 1 ELSE 0 END), 0)";
    }
    // A key expression as written: a bare column name gets quotes when needed.
    std::string expr(const std::string& e) const {
        const Column* c = t_.column(e);
        return c ? col(c->name) : e;
    }
    std::string limit(const Check& c) const {
        if (c.strict) return c.id + " = 0";
        return c.id + " <= total_rows * " + fmt(c.threshold);
    }
    // " WHERE ..." with the window and the rules filter, or "".
    std::string filter(const std::string& self, const std::string& windowCol, int days, bool withWhere) const {
        (void)self;
        std::vector<std::string> parts;
        if (!windowCol.empty() && days > 0) parts.push_back(col(windowCol) + " >= " + today() + " - " + std::to_string(days));
        if (withWhere && !tp_.where.empty()) parts.push_back("(" + tp_.where + ")");
        return parts.empty() ? std::string() : " WHERE " + join(parts, " AND ");
    }
    std::string freshness(const Check& c, const std::string& self) const {
        const std::string column = col(c.columns[0]);
        std::string lag;
        if (ch_) {
            lag = c.days ? "dateDiff('day', max(" + column + "), today())" : "dateDiff('hour', max(" + column + "), now())";
        } else {
            lag = c.days ? "current_date - max(" + column + ")"
                         : "EXTRACT(EPOCH FROM (LOCALTIMESTAMP - max(" + column + ")::timestamp)) / 3600";
        }
        // Only recent partitions are read: the newest rows are there.
        std::vector<std::string> parts;
        if (!tp_.windowColumn.empty()) {
            int back = std::max(2, static_cast<int>(std::ceil((c.days ? c.threshold : c.threshold / 24.0))) + 1);
            parts.push_back(col(tp_.windowColumn) + " >= " + today() + " - " + std::to_string(back));
        }
        if (!tp_.where.empty()) parts.push_back("(" + tp_.where + ")");
        return "(SELECT " + lag + " FROM " + self + (parts.empty() ? "" : " WHERE " + join(parts, " AND ")) + ")";
    }
    std::string describe(const Check& c) const {
        std::string cols = c.columns.empty() ? join(c.exprs, ", ") : join(c.columns, ", ");
        return c.kind + " (" + cols + "): " + c.why;
    }
    void header(std::ostringstream& out, const std::vector<std::string>& enforced) const {
        out << "-- " << t_.fullName() << " (" << dialectName(d_) << ")";
        if (!tp_.role.empty()) out << ", " << tp_.role << " table";
        out << "\n";
        for (const DagInfo* dag : tp_.dags) {
            out << "-- written by DAG " << dag->name;
            if (!dag->schedule.empty()) out << ", schedule " << dag->schedule;
            out << "\n";
        }
        if (!t_.engine.empty()) {
            out << "-- engine " << t_.engine;
            if (!t_.localEngine.empty()) out << " over " << t_.localEngine;
            out << "\n";
        }
        if (!tp_.windowColumn.empty())
            out << "-- rows since " << today() << " - " << tp_.windowDays << " by " << tp_.windowColumn << "\n";
        // One line per kind and reason: "-- empty_values (a, b): default value of a non-Nullable column"
        std::vector<std::pair<std::string, std::vector<std::string>>> lines;
        for (const auto& c : tp_.checks) {
            if (c.enforced) continue;
            std::string head = c.kind + (c.warn ? " (warning)" : "") + "|" + c.why;
            auto it = std::find_if(lines.begin(), lines.end(), [&](const auto& l) { return l.first == head; });
            if (it == lines.end()) {
                lines.push_back({head, {}});
                it = lines.end() - 1;
            }
            for (const auto& col : c.columns) {
                if (c.kind != "schema") it->second.push_back(col);
            }
        }
        for (const auto& l : lines) {
            size_t bar = l.first.find('|');
            out << "-- " << l.first.substr(0, bar);
            if (!l.second.empty()) out << " (" << join(l.second, ", ") << ")";
            out << ": " << l.first.substr(bar + 1) << "\n";
        }
        for (const auto& c : tp_.checks) {
            for (const auto& d : c.details) out << "--   " << c.columns[0] << ": " << d << "\n";
        }
        if (!enforced.empty()) {
            out << "-- enforced by the database, not checked here:\n";
            for (const auto& e : enforced) out << "--   " << e << "\n";
        }
        for (const auto& n : tp_.notes) out << "-- not checked: " << n << "\n";
        bool hasWarn = false;
        for (const auto& c : tp_.checks) hasWarn = hasWarn || (c.warn && !c.enforced);
        out << "-- Generated by ddl2dq" << (opt_.version.empty() ? "" : " " + opt_.version)
            << ". Every ok_* column must be true (1).\n";
        if (hasWarn && !opt_.checkOnly)
            out << "-- warn_* columns are warnings: the data may be wrong, nothing fails. *_sample shows the values.\n";
    }
};

std::string schemaName(const Table& t) { return t.schema.empty() ? std::string("default") : t.schema; }

// dbt: a warning does not fail the build.
std::string severity(const Check& c) {
    return c.warn ? "\n                  config:\n                    severity: warn" : "";
}

}  // namespace

std::string emitSql(const TablePlan& tp, const EmitOptions& opt) {
    SqlWriter w(tp, opt);
    return w.run();
}

std::string sqlFileName(const TablePlan& tp) {
    std::string n;
    for (char c : tp.table->fullName()) {
        n += (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '-' ||
              static_cast<unsigned char>(c) >= 0x80)
                 ? c
                 : '_';
    }
    return n + ".sql";
}

// ---------------------------------------------------------------------------
// dbt
// ---------------------------------------------------------------------------
std::string emitDbt(const Plan& plan, const EmitOptions& opt) {
    std::ostringstream out;
    out << "# dbt sources with data tests, generated by ddl2dq" << (opt.version.empty() ? "" : " " + opt.version)
        << " from DDL.\n"
        << "# Needs the dbt_utils package for at_least_one, unique_combination_of_columns,\n"
        << "# not_null_proportion and expression_is_true. For dbt older than 1.8 rename data_tests to tests.\n"
        << "version: 2\n\nsources:\n";
    std::vector<std::string> schemas;
    for (const auto& tp : plan.tables) {
        std::string s = schemaName(*tp.table);
        if (std::find(schemas.begin(), schemas.end(), s) == schemas.end()) schemas.push_back(s);
    }
    for (const auto& schema : schemas) {
        out << "  - name: " << schema << "\n";
        if (schema != "default") out << "    schema: " << schema << "\n";
        out << "    tables:\n";
        for (const auto& tp : plan.tables) {
            if (schemaName(*tp.table) != schema) continue;
            const Table& t = *tp.table;
            const bool ch = t.dialect == Dialect::ClickHouse;
            out << "      - name: " << t.name << "\n";
            std::string desc = tp.role.empty() ? std::string() : tp.role + " table";
            for (const DagInfo* d : tp.dags) desc += (desc.empty() ? "" : "; ") + std::string("written by DAG ") + d->name;
            if (!desc.empty()) out << "        description: " << yamlString(desc) << "\n";
            std::vector<std::string> notExported;
            std::vector<std::string> tableTests;
            std::vector<std::pair<std::string, std::vector<std::string>>> colTests;  // column -> tests (YAML lines)
            auto addColTest = [&](const std::string& col, const std::string& test) {
                for (auto& ct : colTests) {
                    if (ct.first == col) {
                        if (std::find(ct.second.begin(), ct.second.end(), test) == ct.second.end()) ct.second.push_back(test);
                        return;
                    }
                }
                colTests.push_back({col, {test}});
            };
            for (const auto& c : tp.checks) {
                if (c.kind == "freshness") {
                    std::string field = c.days ? (ch ? "toDateTime(" + quoteIdent(c.columns[0], t.dialect) + ")"
                                                     : quoteIdent(c.columns[0], t.dialect) + "::timestamp")
                                               : c.columns[0];
                    out << "        loaded_at_field: " << yamlString(field) << "\n";
                    out << "        freshness:\n          error_after: {count: " << fmt(c.threshold)
                        << ", period: " << (c.days ? "day" : "hour") << "}\n";
                } else if (c.kind == "not_empty") {
                    // at_least_one needs a column: the first key column, else the first column.
                    std::string first;
                    for (const auto& x : tp.checks) {
                        if (first.empty() && x.kind == "unique" && !x.columns.empty()) first = x.columns[0];
                    }
                    if (first.empty() && !t.columns.empty()) first = t.columns[0].name;
                    if (!first.empty()) addColTest(first, "- dbt_utils.at_least_one");
                } else if (c.kind == "unique") {
                    if (c.columns.size() == 1 && c.exprs.size() == 1) {
                        addColTest(c.columns[0], "- unique");
                    } else if (c.columns.size() == c.exprs.size() && !c.columns.empty()) {
                        tableTests.push_back("- dbt_utils.unique_combination_of_columns:\n              combination_of_columns: [" +
                                             join(c.columns, ", ") + "]");
                    } else {
                        notExported.push_back("unique (" + join(c.exprs, ", ") + "): key has expressions");
                    }
                } else if (c.kind == "not_null") {
                    if (c.strict) addColTest(c.columns[0], "- not_null");
                    else
                        addColTest(c.columns[0], "- dbt_utils.not_null_proportion:\n                  at_least: " +
                                                     fmt(1 - c.threshold));
                } else if (c.kind == "empty_values" && c.strict) {
                    std::vector<std::string> conds;
                    for (const auto& lit : c.values) conds.push_back("!= " + lit);
                    if (conds.size() == 1)
                        addColTest(c.columns[0], "- dbt_utils.expression_is_true:\n                  expression: " +
                                                     yamlString(conds[0]));
                    else
                        notExported.push_back("empty_values (" + c.columns[0] + ")");
                } else if (c.kind == "accepted_values") {
                    std::vector<std::string> vals;
                    for (const auto& v : c.values) vals.push_back(yamlString(v));
                    addColTest(c.columns[0], "- accepted_values:\n                  values: [" + join(vals, ", ") + "]");
                } else if (c.kind == "unknown_values") {
                    std::vector<std::string> vals;
                    for (const auto& v : c.values) vals.push_back(yamlString(v));
                    addColTest(c.columns[0], "- accepted_values:\n                  values: [" + join(vals, ", ") + "]" +
                                                 severity(c));
                } else if (c.kind == "orphan_values" && c.columns.size() == 1 && c.other &&
                           std::any_of(plan.tables.begin(), plan.tables.end(),
                                       [&](const TablePlan& x) { return x.table == c.other; })) {
                    addColTest(c.columns[0], "- relationships:\n                  to: source('" + schemaName(*c.other) + "', '" +
                                                 c.other->name + "')\n                  field: " + c.exprs[0] + severity(c));
                } else {
                    std::string what = c.kind;
                    if (!c.columns.empty() && c.kind != "schema") what += " (" + join(c.columns, ", ") + ")";
                    notExported.push_back(what);
                }
            }
            if (!tableTests.empty()) {
                out << "        data_tests:\n";
                for (const auto& tt : tableTests) out << "          " << tt << "\n";
            }
            if (!colTests.empty()) {
                out << "        columns:\n";
                for (const auto& [col, tests] : colTests) {
                    out << "          - name: " << col << "\n            data_tests:\n";
                    for (const auto& test : tests) out << "              " << test << "\n";
                }
            }
            if (!notExported.empty()) {
                out << "        # no standard dbt test, see the SQL file: " << join(notExported, "; ") << "\n";
            }
        }
    }
    return out.str();
}

// ---------------------------------------------------------------------------
// SodaCL
// ---------------------------------------------------------------------------
std::map<std::string, std::string> emitSoda(const Plan& plan, const EmitOptions& opt) {
    std::map<std::string, std::ostringstream> files;
    for (const auto& tp : plan.tables) {
        const Table& t = *tp.table;
        std::ostringstream& out = files[schemaName(t) + ".yml"];
        if (out.tellp() == 0) {
            out << "# SodaCL checks for schema " << schemaName(t) << ", generated by ddl2dq"
                << (opt.version.empty() ? "" : " " + opt.version) << " from DDL.\n"
                << "# Use a data source that points to this schema.\n";
        }
        out << "\n# " << t.fullName();
        if (!tp.role.empty()) out << ": " << tp.role << " table";
        for (const DagInfo* d : tp.dags) out << ", DAG " << d->name;
        out << "\nchecks for " << t.name << ":\n";
        std::vector<std::string> notExported;
        for (const auto& c : tp.checks) {
            const std::string col = c.columns.empty() ? std::string() : c.columns[0];
            if (c.kind == "not_empty") {
                out << "  - row_count > 0\n";
            } else if (c.kind == "schema") {
                out << "  - schema:\n      fail:\n        when required column missing: [" << join(c.columns, ", ") << "]\n";
            } else if (c.kind == "unique") {
                if (c.columns.size() == c.exprs.size() && !c.columns.empty())
                    out << "  - duplicate_count(" << join(c.columns, ", ") << ") = 0\n";
                else
                    notExported.push_back("unique (" + join(c.exprs, ", ") + ")");
            } else if (c.kind == "not_null") {
                if (c.strict) out << "  - missing_count(" << col << ") = 0\n";
                else out << "  - missing_percent(" << col << ") <= " << fmt(c.threshold * 100) << "\n";
            } else if (c.kind == "empty_values") {
                // NULL goes to missing_*, placeholders to invalid_*: one check per metric and column.
                bool hasValid = false;
                for (const auto& x : tp.checks)
                    hasValid |= (x.kind == "accepted_values" || x.kind == "unknown_values") && x.columns == c.columns;
                if (hasValid) continue;  // valid values already reject the placeholders
                std::string head = c.strict ? "  - invalid_count(" + col + ") = 0:\n"
                                            : "  - invalid_percent(" + col + ") <= " + fmt(c.threshold * 100) + ":\n";
                out << head << "      invalid values: [" << join(c.values, ", ") << "]\n";
            } else if (c.kind == "freshness") {
                out << "  - freshness(" << col << ") < " << fmt(c.threshold) << (c.days ? "d" : "h") << "\n";
            } else if (c.kind == "accepted_values") {
                std::vector<std::string> vals;
                for (const auto& v : c.values) vals.push_back(yamlString(v));
                out << "  - invalid_count(" << col << ") = 0:\n      valid values: [" << join(vals, ", ") << "]\n";
            } else if (c.kind == "unknown_values") {
                bool hasValid = false;
                for (const auto& x : tp.checks) hasValid |= x.kind == "accepted_values" && x.columns == c.columns;
                if (hasValid) {
                    notExported.push_back(c.kind + " (" + col + ")");
                    continue;
                }
                std::vector<std::string> vals;
                for (const auto& v : c.values) vals.push_back(yamlString(v));
                if (c.warn)
                    out << "  - invalid_count(" << col << "):\n      valid values: [" << join(vals, ", ") << "]\n"
                        << "      warn: when > 0\n";
                else
                    out << "  - invalid_count(" << col << ") = 0:\n      valid values: [" << join(vals, ", ") << "]\n";
            } else if (c.kind == "orphan_values" && c.other && schemaName(*c.other) == schemaName(t)) {
                out << "  - values in (" << join(c.columns, ", ") << ") must exist in " << c.other->name << " ("
                    << join(c.exprs, ", ") << ")\n";
            } else {
                notExported.push_back(c.kind);
            }
        }
        if (!notExported.empty()) out << "  # not in SodaCL, see the SQL file: " << join(notExported, ", ") << "\n";
    }
    std::map<std::string, std::string> r;
    for (auto& kv : files) r[kv.first] = kv.second.str();
    return r;
}

// ---------------------------------------------------------------------------
// Markdown
// ---------------------------------------------------------------------------
namespace {

struct Words {
    bool ru;
    const char* t(const char* en, const char* rus) const { return ru ? rus : en; }
};

std::string code(const std::string& s) { return "`" + s + "`"; }

std::string roleText(const Words& w, const std::string& role) {
    if (role == "source") return w.t("source", "источник");
    if (role == "final") return w.t("final", "витрина");
    if (role == "intermediate") return w.t("intermediate", "промежуточная");
    if (role == "temp") return w.t("temp", "временная");
    return w.t("not in the graph", "нет в графе");
}

std::string checkText(const Words& w, const Check& c);

}  // namespace

std::string roleName(const std::string& role, const std::string& lang) { return roleText(Words{lang == "ru"}, role); }
std::string describeCheck(const Check& c, const std::string& lang) { return checkText(Words{lang == "ru"}, c); }

// Reasons and notes are built in English from fixed phrases and names; Russian replaces the phrases.
std::string explain(const std::string& text, const std::string& lang) {
    if (lang != "ru") return text;
    static const std::pair<const char*, const char*> phrases[] = {
        // skipped tables
        {"no columns in the DDL", "в DDL нет колонок"},
        {"local table, checked through ", "локальная таблица, проверяется через "},
        {"excluded in dq-rules.yml", "исключена в dq-rules.yml"},
        {"skip in dq-rules.yml", "skip в dq-rules.yml"},
        {"no checks apply", "проверки не подходят"},
        {"temp table: no checks by the rules", "временная таблица: по правилам проверок нет"},
        {"intermediate table: no checks by the rules", "промежуточная таблица: по правилам проверок нет"},
        {"source table: no checks by the rules", "источник: по правилам проверок нет"},
        {"final table: no checks by the rules", "витрина: по правилам проверок нет"},
        {" table: no checks by the rules", ": по правилам проверок нет"},
        // notes
        {", but the names differ (an aggregate?); set copy_of in dq-rules.yml if it is a copy",
         ", но имена разные (агрегат?); если это копия, задайте copy_of в dq-rules.yml"},
        {"row_count_diff: source ", "row_count_diff: источник "},
        {", cannot compare in one query", ", одним запросом не сравнить"},
        {" ORDER BY is not a unique key; set key: [...] in dq-rules.yml",
         ": ORDER BY — не уникальный ключ; задайте key: [...] в dq-rules.yml"},
        {"no PRIMARY KEY or UNIQUE; set key: [...] in dq-rules.yml",
         "нет PRIMARY KEY и UNIQUE; задайте key: [...] в dq-rules.yml"},
        {"no date/time column found (set freshness_column in dq-rules.yml)",
         "не найдена колонка даты или времени (задайте freshness_column в dq-rules.yml)"},
        {"no date partition column (set window_column in dq-rules.yml)",
         "нет колонки-даты в PARTITION BY (задайте window_column в dq-rules.yml)"},
        {" is not a column of the table", " — нет такой колонки в таблице"},
        // reasons
        {"the table has rows", "в таблице есть строки"},
        {"rows since today - ", "строки начиная с today - "},
        {" columns from the DDL", " колонок из DDL"},
        {"empty string in a key-like column", "пустая строка в колонке-ключе"},
        {"default value of a non-Nullable column", "значение по умолчанию в не-Nullable колонке"},
        {"key column: ", "колонка ключа: "},
        {"key-like column", "колонка, похожая на ключ"},
        {"window column", "колонка окна"},
        {", nullable", ", допускает NULL"},
        {"NOT NULL in the DDL", "NOT NULL в DDL"},
        {"Enum type", "тип Enum"},
        {"CHECK constraint", "ограничение CHECK"},
        {"; the source is not in the DDL, same database assumed", "; источника нет в DDL, считаем, что он в той же БД"},
        {"built only from ", "строится только из "},
        {" (1 to 1 in the graph)", " (1 к 1 в графе)"},
        {"yesterday against the average of ", "вчера против среднего за "},
        {" days before", " дней до этого"},
        {" merges rows by ORDER BY ", " схлопывает строки по ORDER BY "},
        {"ORDER BY of ", "ORDER BY "},
        {"max_lag_hours for source tables", "max_lag_hours для источников"},
        {"max_lag_hours for final tables", "max_lag_hours для витрин"},
        {"max_lag_hours for intermediate tables", "max_lag_hours для промежуточных таблиц"},
        {"max_lag_hours for temp tables", "max_lag_hours для временных таблиц"},
        {"max_lag_hours for unknown tables", "max_lag_hours для таблиц вне графа"},
        {"default, no DAG writes the table", "по умолчанию: ни один DAG не пишет таблицу"},
        {"default, the DAG has no schedule", "по умолчанию: у DAG нет расписания"},
        {"load time column", "колонка времени загрузки"},
        {"PARTITION BY column", "колонка PARTITION BY"},
        {"date column", "колонка даты"},
        {"schedule ", "расписание "},
        {" of DAG ", " DAG "},
        // value checks
        {"values known by the code of ", "значения, которые знает код "},
        {"status-like column", "колонка со статусами или типами"},
        {"value_columns in dq-rules.yml", "value_columns в dq-rules.yml"},
        {"references in dq-rules.yml", "references в dq-rules.yml"},
        {"dictGet returns the default for a missing key", "dictGet вернёт значение по умолчанию для ключа, которого нет"},
        {"JOIN drops rows without a match", "JOIN отбросит строки без пары"},
        {"LEFT JOIN gives empty attributes for a missing key", "LEFT JOIN даст пустые атрибуты для ключа, которого нет"},
        {" without ELSE: an unknown value becomes NULL or the type default",
         " без ELSE: неизвестное значение станет NULL или значением по умолчанию"},
        {" without a default: an unknown value becomes NULL or the type default",
         " без значения по умолчанию: неизвестное значение станет NULL или значением по умолчанию"},
        {": an unknown value fails the load", ": неизвестное значение уронит загрузку"},
        {": an unknown value passes as is", ": неизвестное значение пройдёт как есть"},
        {": an unknown value becomes NULL", ": неизвестное значение станет NULL"},
        {": an unknown value falls into ELSE", ": неизвестное значение попадёт в ELSE"},
        {": an unknown value gets the default", ": неизвестное значение получит значение по умолчанию"},
        {"CAST to Enum", "CAST в Enum"},
        {"Enum column", "колонка Enum"},
        {"orphan_values: references ", "orphan_values: references "},
        {" is not found in the DDL", " — нет в DDL"},
        {" in dq-rules.yml", " в dq-rules.yml"},
    };
    std::string out = text;
    for (const auto& p : phrases) out = replaceAll(out, p.first, p.second);
    return out;
}

namespace {

std::string checkText(const Words& w, const Check& c) {
    const std::string col = c.columns.empty() ? std::string() : code(c.columns[0]);
    if (c.kind == "not_empty") return w.t("the table has rows", "в таблице есть строки");
    if (c.kind == "schema")
        return std::string(w.t("all ", "в базе есть все ")) + std::to_string(c.columns.size()) +
               w.t(" columns from the DDL exist", " колонок из DDL");
    if (c.kind == "unique") {
        std::vector<std::string> ex;
        for (const auto& e : c.exprs) ex.push_back(code(e));
        return std::string(w.t("no duplicates of ", "нет дублей по ")) + join(ex, ", ");
    }
    if (c.kind == "unmerged")
        return std::string(w.t("rows not merged yet ≤ ", "ещё не схлопнутых строк ≤ ")) + pct(c.threshold) +
               w.t(" (count with FINAL vs without)", " (count с FINAL против count без него)");
    if (c.kind == "not_null") {
        if (c.strict) return col + w.t(" has no NULL", " без NULL");
        return std::string(w.t("NULL in ", "NULL в ")) + col + " ≤ " + pct(c.threshold);
    }
    if (c.kind == "empty_values") {
        std::string vals = join(c.values, ", ");
        if (c.strict) return col + w.t(" has no placeholder values ", " без значений-заглушек ") + "(" + vals + ")";
        return std::string(w.t("placeholders ", "заглушек ")) + "(" + vals + w.t(") in ", ") в ") + col + " ≤ " + pct(c.threshold);
    }
    if (c.kind == "freshness")
        return std::string(w.t("lag of ", "отставание ")) + col + " ≤ " + fmt(c.threshold) + " " +
               (c.days ? w.t("days", "дн.") : w.t("h", "ч"));
    if (c.kind == "accepted_values") {
        std::vector<std::string> vals;
        for (const auto& v : c.values) vals.push_back(code(v));
        return col + w.t(" only in ", " только из ") + join(vals, ", ");
    }
    if (c.kind == "row_count_diff")
        return std::string(w.t("rows ≥ ", "строк ≥ ")) + pct(1 - c.threshold) + w.t(" of the source ", " от источника ") +
               code(c.otherName);
    if (c.kind == "unknown_values") {
        std::vector<std::string> vals;
        for (const auto& v : c.values) vals.push_back(code(v));
        return col + w.t(" only values the code knows: ", " только значения, которые знает код: ") + join(vals, ", ");
    }
    if (c.kind == "new_values")
        return std::string(w.t("no new values in ", "нет новых значений в ")) + col +
               w.t(" against the ", " относительно прошлых ") + std::to_string(c.periodDays) + w.t(" days before", " дней");
    if (c.kind == "orphan_values") {
        std::vector<std::string> mine, theirs;
        for (const auto& x : c.columns) mine.push_back(code(x));
        for (const auto& x : c.exprs) theirs.push_back(code(x));
        return std::string(w.t("every ", "все ")) + join(mine, ", ") + w.t(" exists in ", " есть в ") + code(c.otherName) +
               " (" + join(theirs, ", ") + ")";
    }
    if (c.kind == "volume")
        return std::string(w.t("yesterday's rows ≥ ", "строк за вчера ≥ ")) + pct(1 - c.threshold) +
               w.t(" of the average of ", " от среднего за ") + std::to_string(c.periodDays) + w.t(" days before", " дней до этого");
    return c.kind;
}

}  // namespace

std::string emitMarkdown(const Plan& plan, const EmitOptions& opt, const std::string& sqlDir) {
    Words w{opt.lang == "ru"};
    std::ostringstream out;
    int total = 0, inSql = 0;
    for (const auto& tp : plan.tables) {
        for (const auto& c : tp.checks) {
            ++total;
            inSql += !c.enforced;
        }
    }
    out << "## " << w.t("Data quality checks", "Проверки качества данных") << "\n\n";
    if (!plan.tables.empty() && plan.tables.size() <= 3) {
        for (const auto& tp : plan.tables) {
            int n = static_cast<int>(tp.checks.size());
            out << w.t("For table ", "Для таблицы ") << code(tp.name()) << w.t(" ", " сгенерированы ") << n
                << w.t(" basic DQ checks were generated: add them to the pipeline.\n",
                       " базовые DQ-проверки: добавь их в пайплайн.\n");
        }
        out << "\n";
    }
    out << w.t("Tables: ", "Таблиц: ") << plan.tables.size() << ", " << w.t("checks: ", "проверок: ") << total << " ("
        << inSql << w.t(" in SQL, ", " в SQL, ") << (total - inSql)
        << w.t(" enforced by the database)", " гарантирует сама БД)") << ".\n\n";
    if (!plan.tables.empty()) {
        out << w.t("| Table | Role | DAG | Checks | SQL |\n", "| Таблица | Роль | DAG | Проверок | SQL |\n")
            << "|---|---|---|---|---|\n";
        for (const auto& tp : plan.tables) {
            std::vector<std::string> dags;
            for (const DagInfo* d : tp.dags) dags.push_back(d->schedule.empty() ? code(d->name) : code(d->name) + " (" + code(d->schedule) + ")");
            std::string sql = "—";
            if (!sqlDir.empty() && tp.hasSqlChecks()) {
                std::string f = sqlDir + "/" + sqlFileName(tp);
                sql = "[" + sqlFileName(tp) + "](" + replaceAll(f, " ", "%20") + ")";
            }
            out << "| " << code(tp.name()) << " | " << roleText(w, tp.role) << " | " << (dags.empty() ? "—" : join(dags, ", "))
                << " | " << tp.checks.size() << " | " << sql << " |\n";
        }
        out << "\n";
    }
    for (const auto& tp : plan.tables) {
        out << "### " << code(tp.name()) << "\n\n";
        for (const auto& c : tp.checks) {
            out << "- [ ] " << checkText(w, c);
            if (c.enforced) out << w.t(" — enforced by the database", " — гарантирует сама БД");
            if (c.warn && !c.enforced) out << w.t(" — warning", " — предупреждение");
            std::string why = explain(c.why, opt.lang);
            if (!why.empty() && checkText(w, c).find(why) == std::string::npos) out << " <sub>" << why << "</sub>";
            out << "\n";
            for (const auto& d : c.details) out << "  - <sub>" << explain(d, opt.lang) << "</sub>\n";
        }
        for (const auto& n : tp.notes) out << "- " << w.t("Not checked: ", "Не проверяется: ") << explain(n, opt.lang) << "\n";
        out << "\n";
    }
    if (!plan.skipped.empty()) {
        out << "<details><summary>" << w.t("Skipped tables", "Пропущенные таблицы") << " (" << plan.skipped.size()
            << ")</summary>\n\n";
        for (const auto& s : plan.skipped) out << "- " << code(s.name) << ": " << explain(s.reason, opt.lang) << "\n";
        out << "\n</details>\n\n";
    }
    out << "<sub>" << w.t("Generated by ", "Сгенерировано ") << "ddl2dq" << (opt.version.empty() ? "" : " " + opt.version)
        << w.t(". Change the policy in dq-rules.yml.", ". Политика проверок — в dq-rules.yml.") << "</sub>\n";
    return out.str();
}

}  // namespace dq
