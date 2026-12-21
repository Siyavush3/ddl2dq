// SPDX-License-Identifier: MIT
#include "rules.hpp"

#include <algorithm>

#include "data.hpp"
#include "util.hpp"

namespace dq {

using d2d::toLower;
using d2d::trim;

const std::vector<std::string>& allCheckKinds() {
    static const std::vector<std::string> k = {"not_empty",      "schema",   "unique",       "unmerged",
                                               "not_null",       "empty_values", "freshness", "accepted_values",
                                               "row_count_diff", "volume", "unknown_values", "new_values",
                                               "orphan_values"};
    return k;
}

bool isCheckKind(const std::string& name) {
    const auto& k = allCheckKinds();
    return std::find(k.begin(), k.end(), name) != k.end();
}

bool globMatch(const std::string& pattern, const std::string& text) {
    std::string p = toLower(pattern), t = toLower(text);
    size_t pi = 0, ti = 0, star = std::string::npos, mark = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti])) {
            ++pi;
            ++ti;
        } else if (pi < p.size() && p[pi] == '*') {
            star = pi++;
            mark = ti;
        } else if (star != std::string::npos) {
            pi = star + 1;
            ti = ++mark;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

Rules Rules::defaults() {
    Rules r;
    // unknown_values and orphan_values come from the code that reads the table: every role gets them,
    // except temporary tables. new_values watches the input: sources and tables outside the graph.
    r.roles["source"].checks = {"not_empty",       "schema",         "not_null",   "empty_values", "freshness",
                                "accepted_values", "unknown_values", "new_values", "orphan_values"};
    r.roles["final"].checks = {"not_empty",       "unique",         "unmerged", "not_null",       "empty_values",
                               "freshness",       "accepted_values", "row_count_diff", "volume", "unknown_values",
                               "orphan_values"};
    r.roles["intermediate"].checks = {"unknown_values", "orphan_values"};
    r.roles["temp"].checks = {};
    // Tables that are not in the graph (or no graph was given): checks of a single table.
    r.roles["unknown"].checks = {"not_empty",       "unique",         "unmerged",   "not_null",     "empty_values",
                                 "freshness",       "accepted_values", "unknown_values", "new_values", "orphan_values"};
    return r;
}

const RoleRule* Rules::roleRule(const std::string& role) const {
    auto it = roles.find(role.empty() ? std::string("unknown") : role);
    return it == roles.end() ? nullptr : &it->second;
}

std::vector<const TableRule*> Rules::tableRules(const std::string& key) const {
    std::vector<const TableRule*> globs, exact;
    for (const auto& t : tables) {
        std::string p = toLower(t.pattern);
        if (p == key) exact.push_back(&t);
        else if (p.find_first_of("*?") != std::string::npos && globMatch(p, key)) globs.push_back(&t);
        else if (p.find('.') == std::string::npos && key.size() > p.size() && key.compare(key.size() - p.size(), p.size(), p) == 0 &&
                 key[key.size() - p.size() - 1] == '.')
            exact.push_back(&t);  // "orders" matches "dm.orders"
    }
    globs.insert(globs.end(), exact.begin(), exact.end());
    return globs;
}

bool Rules::excluded(const std::string& key) const {
    for (const auto& p : exclude) {
        if (globMatch(p, key)) return true;
    }
    return false;
}

namespace {

class Loader {
public:
    Loader(Rules& r, std::vector<std::string>& w) : r_(r), w_(w) {}

    bool load(const Value& root, std::string& error) {
        if (root.isNull()) return true;
        if (!root.isMap()) {
            error = "dq-rules.yml must be a map (key: value)";
            return false;
        }
        for (const auto& [key, v] : root.keys) {
            if (key == "version") continue;
            if (key == "defaults") defaults(v);
            else if (key == "roles") roles(v);
            else if (key == "exclude") r_.exclude = v.strings();
            else if (key == "tables") tables(v);
            else warn(v, "unknown key '" + key + "'");
        }
        return error_.empty() ? true : (error = error_, false);
    }

private:
    Rules& r_;
    std::vector<std::string>& w_;
    std::string error_;

    void warn(const Value& v, const std::string& msg) {
        w_.push_back("dq-rules.yml" + (v.line ? ":" + std::to_string(v.line) : std::string()) + ": " + msg);
    }

    bool number(const Value& v, double& out, const std::string& what) {
        double d = 0;
        if (!v.toNumber(d)) {
            warn(v, what + ": expected a number, got '" + v.str() + "'");
            return false;
        }
        out = d;
        return true;
    }

    std::vector<std::string> checkList(const Value& v) {
        std::vector<std::string> out;
        for (const auto& s : v.strings()) {
            std::string k = toLower(trim(s));
            if (k == "all") {
                return allCheckKinds();
            }
            if (k == "none") return {};
            if (!isCheckKind(k)) {
                warn(v, "unknown check '" + s + "' (known: " + d2d::join(allCheckKinds(), ", ") + ")");
                continue;
            }
            out.push_back(k);
        }
        return out;
    }

    void defaults(const Value& v) {
        for (const auto& [key, val] : v.keys) {
            double d = 0;
            if (key == "null_share_max") {
                if (number(val, d, key)) r_.nullShareMax = d;
            } else if (key == "empty_share_max") {
                if (number(val, d, key)) r_.emptyShareMax = d;
            } else if (key == "unmerged_share_max") {
                if (number(val, d, key)) r_.unmergedShareMax = d;
            } else if (key == "row_count_drop_max") {
                if (number(val, d, key)) r_.rowCountDropMax = d;
            } else if (key == "volume_drop_max") {
                if (number(val, d, key)) r_.volumeDropMax = d;
            } else if (key == "volume_days") {
                if (number(val, d, key)) r_.volumeDays = std::max(1, static_cast<int>(d));
            } else if (key == "window_days") {
                if (number(val, d, key)) r_.windowDays = std::max(0, static_cast<int>(d));
            } else if (key == "new_values_days") {
                if (number(val, d, key)) r_.newValuesDays = std::max(1, static_cast<int>(d));
            } else if (key == "freshness_grace") {
                if (number(val, d, key)) r_.freshnessGrace = d;
            } else if (key == "max_lag_hours") {
                if (number(val, d, key)) r_.defaultMaxLagHours = d;
            } else if (key == "unique_order_by") {
                bool b = false;
                if (val.toBool(b)) r_.uniqueOrderBy = b;
                else warn(val, key + ": expected true or false");
            } else {
                warn(val, "unknown key 'defaults." + key + "'");
            }
        }
    }

    void roles(const Value& v) {
        for (const auto& [role, val] : v.keys) {
            static const char* const known[] = {"source", "intermediate", "final", "temp", "unknown"};
            bool ok = false;
            for (const char* k : known) ok |= role == k;
            if (!ok) {
                warn(val, "unknown role '" + role + "' (known: source, intermediate, final, temp, unknown)");
                continue;
            }
            RoleRule& rr = r_.roles[role];
            if (val.isList() || val.isScalar()) {
                rr.checks = checkList(val);  // final: [unique, freshness]
                continue;
            }
            if (val.isNull()) {
                rr.checks.clear();
                continue;
            }
            for (const auto& [key, x] : val.keys) {
                double d = 0;
                if (key == "checks") rr.checks = checkList(x);
                else if (key == "max_lag_hours" && number(x, d, key)) rr.maxLagHours = d;
                else if (key != "max_lag_hours") warn(x, "unknown key 'roles." + role + "." + key + "'");
            }
        }
    }

    void tables(const Value& v) {
        if (!v.isMap()) {
            warn(v, "tables: expected a map of table names");
            return;
        }
        for (const auto& [name, val] : v.keys) {
            TableRule t;
            t.pattern = name;
            if (val.isScalar()) {
                std::string s = toLower(val.str());
                if (s == "skip" || s == "none" || s == "false") t.skip = true;
                else warn(val, "tables." + name + ": expected a map or 'skip'");
                r_.tables.push_back(t);
                continue;
            }
            for (const auto& [key, x] : val.keys) {
                double d = 0;
                if (key == "skip") {
                    bool b = false;
                    if (x.toBool(b)) t.skip = b;
                    else t.skipChecks = checkList(x);
                } else if (key == "role") {
                    t.role = toLower(x.str());
                } else if (key == "checks") {
                    t.checks = checkList(x);
                } else if (key == "skip_checks") {
                    t.skipChecks = checkList(x);
                } else if (key == "key" || key == "unique_key") {
                    t.key = x.strings();
                } else if (key == "not_null") {
                    t.notNull = x.strings();
                } else if (key == "accepted_values") {
                    for (const auto& [col, vals] : x.keys) t.acceptedValues[col] = vals.strings();
                } else if (key == "freshness_column") {
                    t.freshnessColumn = x.str();
                } else if (key == "window_column" || key == "date_column") {
                    t.windowColumn = x.str();
                } else if (key == "window_days") {
                    if (number(x, d, key)) t.windowDays = std::max(0, static_cast<int>(d));
                } else if (key == "max_lag_hours") {
                    if (number(x, d, key)) t.maxLagHours = d;
                } else if (key == "copy_of") {
                    t.copyOf = trim(x.str());
                } else if (key == "where") {
                    t.where = trim(x.str());
                } else if (key == "known_values") {
                    for (const auto& [col, vals] : x.keys) t.knownValues[col] = vals.strings();
                } else if (key == "value_columns") {
                    t.valueColumns = x.strings();
                } else if (key == "references") {
                    for (const auto& [col, ref] : x.keys) t.references[col] = trim(ref.str());
                } else {
                    warn(x, "unknown key 'tables." + name + "." + key + "'");
                }
            }
            r_.tables.push_back(std::move(t));
        }
    }
};

}  // namespace

bool loadRules(const std::string& yamlText, Rules& rules, std::string& error, std::vector<std::string>& warnings) {
    Value root;
    if (!parseYaml(yamlText, root, error)) {
        error = "dq-rules.yml: " + error;
        return false;
    }
    Loader l(rules, warnings);
    return l.load(root, error);
}

}  // namespace dq
