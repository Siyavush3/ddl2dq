// SPDX-License-Identifier: MIT
#include "checks.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>

#include "util.hpp"

namespace dq {

using d2d::endsWith;
using d2d::iequals;
using d2d::startsWith;
using d2d::toLower;

bool TablePlan::hasSqlChecks() const {
    for (const auto& c : checks) {
        if (!c.enforced) return true;
    }
    return false;
}

namespace {

std::string ident(const std::string& s) {
    std::string r;
    for (char c : toLower(s)) {
        if (std::isalnum(static_cast<unsigned char>(c))) r += c;
        else if (!r.empty() && r.back() != '_') r += '_';
    }
    while (!r.empty() && r.back() == '_') r.pop_back();
    if (r.empty() || std::isdigit(static_cast<unsigned char>(r[0]))) r = "c_" + r;
    return r;
}

std::string fmt(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.4f", v);
    std::string s = buf;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string percent(double share) { return fmt(share * 100) + "%"; }

bool isDateLike(const Column& c) { return c.cls == TypeClass::Date || c.cls == TypeClass::DateTime; }

bool keyLikeName(const std::string& name) {
    std::string n = toLower(name);
    return n == "id" || endsWith(n, "_id") || endsWith(n, "_key") || endsWith(n, "_uuid") ||
           endsWith(n, "_guid") || endsWith(n, "_sk") || endsWith(n, "_hk");
}

// The table key in the graph that matches a DDL table, or "".
std::string graphKey(const Table& t, const PipelineInfo& g) {
    std::string key = t.key();
    if (g.roles.count(key)) return key;
    std::string name = toLower(t.name);
    if (g.roles.count(name)) return name;  // the graph has no schema
    std::string found;
    for (const auto& kv : g.roles) {
        const std::string& k = kv.first;
        if (k.size() > name.size() && endsWith(k, "." + name)) {
            if (!t.schema.empty() && toLower(t.schema) != "public") continue;  // another schema
            if (!found.empty()) return {};  // ambiguous
            found = k;
        }
    }
    return found;
}

// Table name without schema, layer prefixes (stg_, ods_ ...) and storage suffixes (_local ...):
// "stg.stg_orders" -> "orders", "ods.orders_local" -> "orders".
std::string baseName(const std::string& key) {
    std::string n = key.substr(key.find('.') == std::string::npos ? 0 : key.find('.') + 1);
    static const char* const prefixes[] = {"raw_", "stg_", "stage_", "staging_", "ods_", "dds_", "dm_", "dwh_",
                                           "core_", "src_", "mart_", "int_", "base_", "landing_", "l0_", "l1_", "l2_"};
    static const char* const suffixes[] = {"_local", "_distributed", "_dist", "_replicated", "_all", "_view", "_v"};
    for (bool changed = true; changed;) {
        changed = false;
        for (const char* p : prefixes) {
            if (startsWith(n, p) && n.size() > std::string(p).size()) {
                n = n.substr(std::string(p).size());
                changed = true;
            }
        }
        for (const char* sfx : suffixes) {
            if (endsWith(n, sfx) && n.size() > std::string(sfx).size()) {
                n = n.substr(0, n.size() - std::string(sfx).size());
                changed = true;
            }
        }
    }
    return n;
}

}  // namespace

const Column* findFreshnessColumn(const Table& t, std::string& why) {
    std::set<std::string> partCols;
    for (const auto& p : t.partitionBy) {
        for (const auto& c : columnsIn(p, t)) partCols.insert(toLower(c));
    }
    const Column* best = nullptr;
    int bestScore = 0;
    for (const auto& c : t.columns) {
        if (c.computed || !isDateLike(c)) continue;
        std::string n = toLower(c.name);
        int score = 0;
        std::string reason;
        static const char* const tech[] = {"load", "updat", "insert", "modif", "chang", "etl", "ingest", "dwh_", "sys_"};
        for (const char* m : tech) {
            if (n.find(m) != std::string::npos) {
                score = 100;
                reason = "load time column";
                break;
            }
        }
        if (score == 0 && partCols.count(n)) {
            score = 80;
            reason = "PARTITION BY column";
        }
        if (score == 0) {
            static const char* const ends[] = {"_date", "_dt", "_dttm", "_at", "_time", "_ts", "_datetime", "_timestamp"};
            bool named = n == "dt" || n == "date" || n == "ts" || n == "datetime" || n == "timestamp";
            for (const char* e : ends) named |= endsWith(n, e);
            if (named) {
                score = startsWith(n, "event") || startsWith(n, "report") || startsWith(n, "business") ? 60 : 50;
                reason = "date column";
            }
        }
        if (score > 0 && c.cls == TypeClass::DateTime) score += 5;
        if (score > bestScore) {
            best = &c;
            bestScore = score;
            why = reason;
        }
    }
    return best;
}

namespace {

class Planner {
public:
    Planner(const std::vector<Table>& tables, const PipelineInfo& g, const Rules& r) : tables_(tables), g_(g), r_(r) {
        for (const auto& t : tables_) byKey_[t.key()] = &t;
        collectFacts();
    }

    Plan run(const PlanOptions& opt) {
        Plan plan;
        for (const auto& t : tables_) {
            std::string key = t.key();
            if (!opt.only.empty()) {
                bool match = false;
                for (const auto& p : opt.only) {
                    match |= globMatch(p, key) || globMatch(p, toLower(t.name));
                }
                if (!match) continue;
            }
            if (t.columns.empty()) {
                plan.skipped.push_back({t.fullName(), "no columns in the DDL"});
                continue;
            }
            if (!t.storedIn.empty()) {
                plan.skipped.push_back({t.fullName(), "local table, checked through " + t.storedIn});
                continue;
            }
            if (r_.excluded(key)) {
                plan.skipped.push_back({t.fullName(), "excluded in dq-rules.yml"});
                continue;
            }
            auto rules = r_.tableRules(key);
            bool skip = false;
            for (auto* tr : rules) skip |= tr->skip;
            if (skip) {
                plan.skipped.push_back({t.fullName(), "skip in dq-rules.yml"});
                continue;
            }
            TablePlan tp = planTable(t, rules);
            if (tp.checks.empty()) {
                std::string why = tp.role.empty() ? std::string("no checks apply")
                                                  : tp.role + " table: no checks by the rules";
                if (!tp.notes.empty() && !(tp.role == "temp" || tp.role == "intermediate")) why += "; " + tp.notes[0];
                plan.skipped.push_back({t.fullName(), why});
                continue;
            }
            plan.tables.push_back(std::move(tp));
        }
        std::sort(plan.tables.begin(), plan.tables.end(),
                  [](const TablePlan& a, const TablePlan& b) { return a.table->key() < b.table->key(); });
        return plan;
    }

private:
    const std::vector<Table>& tables_;
    const PipelineInfo& g_;
    const Rules& r_;
    std::map<std::string, const Table*> byKey_;

    const Table* findTable(const std::string& key) const {
        auto it = byKey_.find(key);
        if (it != byKey_.end()) return it->second;
        const Table* found = nullptr;
        std::string name = key.substr(key.find('.') == std::string::npos ? 0 : key.find('.') + 1);
        for (const auto& kv : byKey_) {
            if (toLower(kv.second->name) == name) {
                if (found) return nullptr;
                found = kv.second;
            }
        }
        return found;
    }

    static bool sameFamily(Dialect a, Dialect b) {
        return a == b || (isPostgresLike(a) && isPostgresLike(b));
    }
    // ---------------------------------------------------------------------------------
    // What the SQL of the project says about values and joins (unknown_values, orphan_values).
    // ---------------------------------------------------------------------------------
    struct Use {
        std::vector<std::string> values;
        std::string context, fallback, target, column, file, text;
    };
    struct ColumnFacts {
        std::vector<Use> uses;
        std::vector<std::string> filterValues;
    };
    struct Ref {
        std::vector<std::string> cols, refCols;
        const Table* ref = nullptr;
        std::string kind;    // inner, left, dict, rules
        bool lost = false;   // rows without a match are dropped (not only empty attributes)
        std::vector<std::string> details;
    };
    std::map<const Table*, std::map<std::string, ColumnFacts>> values_;
    std::map<const Table*, std::vector<Ref>> refs_;

    static void addValue(std::vector<std::string>& v, const std::string& x) {
        if (std::find(v.begin(), v.end(), x) == v.end()) v.push_back(x);
    }

    // The DDL table and column of a column reference; local tables go to their Distributed table.
    bool resolve(const ColumnRef& r, const Table*& table, const Column*& col) const {
        table = nullptr;
        col = nullptr;
        for (const auto& name : r.tables) {
            const Table* t = findTable(tableKey(name));
            if (t && !t->storedIn.empty()) {
                if (const Table* d = findTable(tableKey(t->storedIn))) t = d;
            }
            if (!t) continue;
            const Column* c = t->column(r.column);
            if (!c) continue;
            if (table && table != t) return false;  // more than one table has the column
            table = t;
            col = c;
        }
        return table != nullptr;
    }

    void keyColumns(const Table& t, std::vector<std::set<std::string>>& keys) const {
        keys.clear();
        auto add = [&](const std::vector<std::string>& exprs) {
            std::set<std::string> k;
            for (const auto& e : exprs) {
                for (const auto& c : columnsIn(e, t)) k.insert(toLower(c));
            }
            if (!k.empty()) keys.push_back(k);
        };
        add(t.primaryKey);
        for (const auto& u : t.uniqueKeys) add(u);
        if (t.dialect == Dialect::ClickHouse) add(t.orderBy);
        for (auto* tr : r_.tableRules(t.key())) {
            if (!tr->key.empty()) add(tr->key);
        }
    }

    bool isKey(const Table& t, const std::vector<std::string>& cols) const {
        std::set<std::string> c;
        for (const auto& x : cols) c.insert(toLower(x));
        std::vector<std::set<std::string>> keys;
        keyColumns(t, keys);
        for (const auto& k : keys) {
            if (k == c) return true;
        }
        return false;
    }

    static bool referenceName(const Table& t) {
        std::string n = toLower(t.name), s = toLower(t.schema);
        static const char* const parts[] = {"dim_", "dict", "ref_", "_ref", "lookup", "catalog", "directory", "reference",
                                            "_types", "_statuses", "mapping", "map_", "sprav", "spr_"};
        for (const char* p : parts) {
            if (n.find(p) != std::string::npos) return true;
        }
        static const char* const schemas[] = {"dict", "dim", "ref", "reference", "lookup", "nsi", "mdm"};
        for (const char* p : schemas) {
            if (s == p) return true;
        }
        return false;
    }

    static std::string fallbackPhrase(const std::string& context, const std::string& fallback) {
        if (fallback == "error") return ": an unknown value fails the load";
        if (fallback == "passthrough") return ": an unknown value passes as is";
        if (fallback == "null") return ": an unknown value becomes NULL";
        if (fallback == "value" || fallback == "expr")
            return context == "case" ? ": an unknown value falls into ELSE" : ": an unknown value gets the default";
        return context == "case" ? " without ELSE: an unknown value becomes NULL or the type default"
                                 : " without a default: an unknown value becomes NULL or the type default";
    }

    static std::string contextName(const std::string& context) {
        if (context == "case") return "CASE";
        if (context == "enum_cast") return "CAST to Enum";
        if (context == "enum_target") return "Enum column";
        return context;  // multiIf, transform
    }

    void collectFacts() {
        for (const auto& w : g_.writes) {
            for (const auto& u : w.values) {
                const Table* t = nullptr;
                const Column* c = nullptr;
                if (!resolve(u.ref, t, c)) continue;
                ColumnFacts& f = values_[t][toLower(c->name)];
                if (u.context == "filter") {
                    for (const auto& v : u.values) addValue(f.filterValues, v);
                } else {
                    f.uses.push_back({u.values, u.context, u.fallback, w.target, u.column, w.file, u.text});
                }
            }
            // A column copied as is into an Enum (or CHECK IN) column of the target: other values fail the insert.
            const Table* target = findTable(tableKey(w.target));
            if (target && !target->storedIn.empty()) {
                if (const Table* d = findTable(tableKey(target->storedIn))) target = d;
            }
            if (target) {
                std::vector<const Column*> stored;
                for (const auto& c : target->columns) {
                    if (!c.computed) stored.push_back(&c);
                }
                for (size_t k = 0; k < w.columns.size(); ++k) {
                    const OutputColumn& oc = w.columns[k];
                    if (!oc.direct || oc.refs.size() != 1) continue;
                    const Column* tc = w.positional ? (k < stored.size() ? stored[k] : nullptr) : target->column(oc.name);
                    if (!tc || tc->enumValues.empty()) continue;
                    const Table* st = nullptr;
                    const Column* sc = nullptr;
                    if (!resolve(oc.refs[0], st, sc) || !sc->enumValues.empty() || st == target) continue;
                    values_[st][toLower(sc->name)].uses.push_back(
                        {tc->enumValues, "enum_target", "error", w.target, tc->name, w.file, oc.expr});
                }
            }
            for (const auto& l : w.joins) joinFacts(w, l);
        }
    }

    void joinFacts(const WriteQuery& w, const JoinLink& l) {
        auto addRef = [&](const Table* f, Ref ref) {
            auto& list = refs_[f];
            for (auto& x : list) {
                if (x.cols == ref.cols && x.ref == ref.ref && x.refCols == ref.refCols) {
                    x.lost = x.lost || ref.lost;
                    for (const auto& d : ref.details) addValue(x.details, d);
                    return;
                }
            }
            list.push_back(std::move(ref));
        };
        const std::string where = " (" + w.file + ")";
        if (l.kind == "dict") {
            const Table* d = findTable(tableKey(l.joined.empty() ? std::string() : l.joined[0]));
            if (!d || l.pairs.size() != 1) return;
            std::vector<std::set<std::string>> keys;
            keyColumns(*d, keys);
            if (keys.empty() || keys[0].size() != 1) return;
            const Column* dk = d->column(*keys[0].begin());
            const Table* f = nullptr;
            const Column* fc = nullptr;
            if (!dk || !resolve(l.pairs[0].first, f, fc) || f == d) return;
            Ref r;
            r.cols = {fc->name};
            r.refCols = {dk->name};
            r.ref = d;
            r.kind = "dict";
            r.details.push_back(w.target + ": " + l.text + where);
            addRef(f, std::move(r));
            return;
        }
        const Table *a = nullptr, *b = nullptr;
        std::vector<std::string> ac, bc;
        for (const auto& p : l.pairs) {
            const Table *ta = nullptr, *tb = nullptr;
            const Column *ca = nullptr, *cb = nullptr;
            if (!resolve(p.first, ta, ca) || !resolve(p.second, tb, cb)) return;
            if ((a && a != ta) || (b && b != tb) || ta == tb) return;
            a = ta;
            b = tb;
            ac.push_back(ca->name);
            bc.push_back(cb->name);
        }
        if (!a || !b) return;
        auto joined = [&](const Table* t) {
            for (const auto& n : l.joined) {
                const Table* x = findTable(tableKey(n));
                if (x && !x->storedIn.empty()) {
                    if (const Table* d = findTable(tableKey(x->storedIn))) x = d;
                }
                if (x == t) return true;
            }
            return false;
        };
        bool aKey = isKey(*a, ac), bKey = isKey(*b, bc);
        const Table *f = nullptr, *d = nullptr;
        std::vector<std::string> fc, dc;
        if (bKey && !aKey) f = a, d = b, fc = ac, dc = bc;
        else if (aKey && !bKey) f = b, d = a, fc = bc, dc = ac;
        else if (!aKey && !bKey && joined(b) && referenceName(*b)) f = a, d = b, fc = ac, dc = bc;
        else if (!aKey && !bKey && joined(a) && referenceName(*a)) f = b, d = a, fc = bc, dc = ac;
        if (!f) return;
        Ref r;
        r.cols = fc;
        r.refCols = dc;
        r.ref = d;
        r.kind = l.kind;
        // LEFT JOIN keeps the rows of the left side; a fact on the joined side is dropped.
        r.lost = l.kind != "left" || joined(f);
        r.details.push_back(w.target + ": " + (l.kind == "left" ? std::string("LEFT JOIN ") : std::string("JOIN ")) +
                            d->fullName() + " " + l.text + where);
        addRef(f, std::move(r));
    }

    static bool statusLike(const Column& c) {
        if (c.cls != TypeClass::String || c.computed || !c.enumValues.empty()) return false;
        static const std::set<std::string> yes = {"status", "state",  "type",     "kind",    "category", "channel",
                                                  "source", "segment", "reason",  "stage",   "tier",     "level",
                                                  "method", "mode",   "platform", "currency", "country", "gender",
                                                  "priority", "grade", "class"};
        static const std::set<std::string> no = {"id", "uuid", "guid", "name", "email", "comment", "description",
                                                 "text", "payload", "url", "phone", "address", "hash", "json"};
        bool hit = false;
        for (const auto& part : d2d::split(toLower(c.name), '_')) {
            if (no.count(part)) return false;
            hit = hit || yes.count(part) != 0;
        }
        return hit;
    }

    void valueChecks(const Table& t, TablePlan& tp, const std::vector<const TableRule*>& rules,
                     const std::function<bool(const char*)>& enabled) {
        std::map<std::string, std::vector<std::string>> known;
        std::optional<std::vector<std::string>> valueCols;
        std::map<std::string, std::string> ruleRefs;
        for (auto* tr : rules) {
            for (const auto& kv : tr->knownValues) {
                for (const auto& v : kv.second) addValue(known[toLower(kv.first)], v);
            }
            if (tr->valueColumns) valueCols = tr->valueColumns;
            for (const auto& kv : tr->references) ruleRefs[kv.first] = kv.second;
        }
        std::set<std::string> covered;
        // unknown_values
        if (enabled("unknown_values")) {
            auto it = values_.find(&t);
            for (const auto& col : t.columns) {
                const ColumnFacts* f = nullptr;
                if (it != values_.end()) {
                    auto fi = it->second.find(toLower(col.name));
                    if (fi != it->second.end() && !fi->second.uses.empty()) f = &fi->second;
                }
                if (!f || !col.enumValues.empty() || col.computed) continue;
                Check c;
                c.kind = "unknown_values";
                c.id = "unknown_" + ident(col.name);
                c.columns = {col.name};
                c.strict = true;
                c.warn = true;
                std::vector<std::string> targets;
                for (const auto& u : f->uses) {
                    for (const auto& v : u.values) addValue(c.values, v);
                    if (u.fallback == "error") c.warn = false;
                    addValue(targets, u.target);
                    std::string at = u.column.empty() ? u.target : u.target + "." + u.column;
                    addValue(c.details, at + ": " + contextName(u.context) + fallbackPhrase(u.context, u.fallback) +
                                            " (" + u.file + ")");
                }
                for (const auto& v : f->filterValues) addValue(c.values, v);
                auto kn = known.find(toLower(col.name));
                if (kn != known.end()) {
                    for (const auto& v : kn->second) addValue(c.values, v);
                }
                c.why = "values known by the code of " + d2d::join(targets, ", ");
                covered.insert(toLower(col.name));
                tp.checks.push_back(c);
            }
        }
        // new_values
        if (enabled("new_values")) {
            std::vector<const Column*> cols;
            if (valueCols) {
                for (const auto& name : *valueCols) {
                    const Column* col = t.column(name);
                    if (!col) tp.notes.push_back("new_values: " + name + " is not a column of the table");
                    else cols.push_back(col);
                }
            } else {
                for (const auto& col : t.columns) {
                    if (statusLike(col) && !covered.count(toLower(col.name))) cols.push_back(&col);
                }
            }
            if (!cols.empty() && tp.windowColumn.empty()) {
                tp.notes.push_back("new_values: no date partition column (set window_column in dq-rules.yml)");
            } else {
                for (const Column* col : cols) {
                    Check c;
                    c.kind = "new_values";
                    c.id = "new_" + ident(col->name);
                    c.columns = {col->name};
                    c.strict = true;
                    c.warn = true;
                    c.periodDays = r_.newValuesDays;
                    c.why = valueCols ? "value_columns in dq-rules.yml" : "status-like column";
                    tp.checks.push_back(c);
                }
            }
        }
        // orphan_values
        if (enabled("orphan_values")) {
            std::vector<Ref> list;
            auto it = refs_.find(&t);
            if (it != refs_.end()) list = it->second;
            for (const auto& kv : ruleRefs) {
                const Column* col = t.column(kv.first);
                size_t dot = kv.second.rfind('.');
                const Table* d = dot == std::string::npos ? nullptr : findTable(tableKey(kv.second.substr(0, dot)));
                const Column* dc = d ? d->column(kv.second.substr(dot + 1)) : nullptr;
                if (!col || !dc) {
                    tp.notes.push_back("orphan_values: references " + kv.first + ": " + kv.second + " is not found in the DDL");
                    continue;
                }
                Ref r;
                r.cols = {col->name};
                r.refCols = {dc->name};
                r.ref = d;
                r.kind = "rules";
                list.erase(std::remove_if(list.begin(), list.end(),
                                          [&](const Ref& x) { return x.cols == r.cols && x.ref == r.ref; }),
                           list.end());
                list.push_back(r);
            }
            for (const auto& r : list) {
                if (!sameFamily(r.ref->dialect, t.dialect)) {
                    tp.notes.push_back("orphan_values: " + r.ref->fullName() + " is in " + dialectName(r.ref->dialect) +
                                       ", cannot compare in one query");
                    continue;
                }
                Check c;
                c.kind = "orphan_values";
                c.id = "orphan_" + ident(d2d::join(r.cols, "_"));
                c.columns = r.cols;
                c.exprs = r.refCols;
                c.other = r.ref;
                c.otherName = r.ref->fullName();
                c.strict = true;
                c.warn = true;
                c.details = r.details;
                if (r.kind == "rules") c.why = "references in dq-rules.yml";
                else if (r.kind == "dict") c.why = "dictGet returns the default for a missing key";
                else if (r.lost) c.why = "JOIN drops rows without a match";
                else c.why = "LEFT JOIN gives empty attributes for a missing key";
                tp.checks.push_back(c);
            }
        }
    }


    TablePlan planTable(const Table& t, const std::vector<const TableRule*>& rules) {
        TablePlan tp;
        tp.table = &t;
        const std::string gkey = graphKey(t, g_);
        // Role
        std::string ruleRole;
        for (auto* tr : rules) {
            if (!tr->role.empty()) ruleRole = tr->role;
        }
        if (!ruleRole.empty()) {
            tp.role = ruleRole;
            tp.roleFrom = "rules";
        } else if (!gkey.empty()) {
            tp.role = g_.role(gkey);
            tp.roleFrom = "graph";
        } else if (t.temporary || endsWith(t.key(), "_tmp") || endsWith(t.key(), "_temp") ||
                   endsWith(t.key(), "_tmp_local") || startsWith(t.key(), "tmp.")) {
            tp.role = "temp";
            tp.roleFrom = "name";
        } else {
            tp.roleFrom = g_.empty() ? "none" : "not in graph";
        }
        if (!gkey.empty()) tp.dags = g_.writersOf(gkey);

        // Which kinds
        std::vector<std::string> kinds;
        if (const RoleRule* rr = r_.roleRule(tp.role)) kinds = rr->checks;
        for (auto* tr : rules) {
            if (tr->checks) kinds = *tr->checks;
        }
        for (auto* tr : rules) {
            for (const auto& s : tr->skipChecks) kinds.erase(std::remove(kinds.begin(), kinds.end(), s), kinds.end());
        }
        auto enabled = [&](const char* k) { return std::find(kinds.begin(), kinds.end(), k) != kinds.end(); };

        // Settings from the rules (later = more specific)
        std::string windowCol, freshCol, where;
        std::optional<int> windowDays;
        std::optional<double> maxLag;
        std::vector<std::string> ruleKey, ruleNotNull;
        std::map<std::string, std::vector<std::string>> ruleValues;
        for (auto* tr : rules) {
            if (!tr->windowColumn.empty()) windowCol = tr->windowColumn;
            if (!tr->freshnessColumn.empty()) freshCol = tr->freshnessColumn;
            if (!tr->where.empty()) where = tr->where;
            if (tr->windowDays) windowDays = tr->windowDays;
            if (tr->maxLagHours) maxLag = tr->maxLagHours;
            if (!tr->key.empty()) ruleKey = tr->key;
            for (const auto& c : tr->notNull) ruleNotNull.push_back(c);
            for (const auto& kv : tr->acceptedValues) ruleValues[kv.first] = kv.second;
        }
        tp.where = where;

        // Window: a date partition column
        tp.windowDays = windowDays ? *windowDays : r_.windowDays;
        const Column* win = nullptr;
        if (!windowCol.empty()) {
            win = t.column(windowCol);
            if (!win) tp.notes.push_back("window_column " + windowCol + " is not a column of the table");
        } else {
            for (const auto& p : t.partitionBy) {
                auto cols = columnsIn(p, t);
                if (cols.size() == 1) {
                    const Column* c = t.column(cols[0]);
                    if (c && isDateLike(*c)) {
                        win = c;
                        break;
                    }
                }
            }
        }
        if (win && tp.windowDays > 0) {
            tp.windowColumn = win->name;
            tp.windowIsDate = win->cls == TypeClass::Date;
        }

        const bool ch = t.dialect == Dialect::ClickHouse;
        std::set<std::string> keyCols;
        for (const auto& k : t.primaryKey) {
            for (const auto& c : columnsIn(k, t)) keyCols.insert(toLower(c));
        }
        for (const auto& k : t.orderBy) {
            for (const auto& c : columnsIn(k, t)) keyCols.insert(toLower(c));
        }
        for (const auto& u : t.uniqueKeys) {
            for (const auto& k : u) keyCols.insert(toLower(k));
        }
        for (const auto& k : ruleKey) keyCols.insert(toLower(k));
        auto isKeyLike = [&](const Column& c) { return keyLikeName(c.name) || keyCols.count(toLower(c.name)) != 0; };
        std::set<std::string> strictCols;  // primary / unique / rule key columns: no placeholders at all
        for (const auto& k : t.primaryKey) {
            for (const auto& c : columnsIn(k, t)) strictCols.insert(toLower(c));
        }
        if (ch && t.mergesBySortingKey()) {
            // Replacing / Collapsing ...: ORDER BY is the row key.
            for (const auto& k : t.orderBy) {
                for (const auto& c : columnsIn(k, t)) strictCols.insert(toLower(c));
            }
        }
        for (const auto& k : ruleKey) strictCols.insert(toLower(k));
        for (const auto& c : ruleNotNull) strictCols.insert(toLower(c));

        // not_empty
        if (enabled("not_empty")) {
            Check c;
            c.kind = "not_empty";
            c.id = "total_rows";
            c.why = tp.windowColumn.empty() ? "the table has rows" : "rows since today - " + std::to_string(tp.windowDays);
            tp.checks.push_back(c);
        }
        // schema
        if (enabled("schema")) {
            Check c;
            c.kind = "schema";
            c.id = "schema_columns";
            for (const auto& col : t.columns) {
                if (!col.computed) c.columns.push_back(col.name);
            }
            c.threshold = static_cast<double>(c.columns.size());
            c.why = std::to_string(c.columns.size()) + " columns from the DDL";
            tp.checks.push_back(c);
        }
        // unique / unmerged
        if (enabled("unique") || enabled("unmerged")) uniqueChecks(t, tp, ruleKey, enabled("unique"), enabled("unmerged"));
        // not_null
        if (enabled("not_null")) {
            std::set<std::string> done;
            for (const auto& name : ruleNotNull) {
                const Column* col = t.column(name);
                if (!col) {
                    tp.notes.push_back("not_null: " + name + " is not a column of the table");
                    continue;
                }
                done.insert(toLower(col->name));
                Check c;
                c.kind = "not_null";
                c.id = "null_" + ident(col->name);
                c.columns = {col->name};
                c.strict = true;
                c.enforced = !col->nullable;
                c.why = c.enforced ? "NOT NULL in the DDL" : "not_null in dq-rules.yml";
                tp.checks.push_back(c);
            }
            for (const auto& col : t.columns) {
                if (col.computed || done.count(toLower(col.name))) continue;
                bool isWin = iequals(col.name, tp.windowColumn);
                if (!isKeyLike(col) && !isWin) continue;
                Check c;
                c.kind = "not_null";
                c.id = "null_" + ident(col.name);
                c.columns = {col.name};
                if (!col.nullable) {
                    if (ch) continue;  // a non-Nullable ClickHouse column cannot hold NULL: see empty_values
                    c.enforced = true;
                    c.strict = true;
                    c.why = strictCols.count(toLower(col.name)) ? "PRIMARY KEY" : "NOT NULL in the DDL";
                } else {
                    c.strict = strictCols.count(toLower(col.name)) != 0;
                    c.threshold = r_.nullShareMax;
                    c.why = std::string(isWin ? "window column" : "key-like column") + ", nullable";
                }
                tp.checks.push_back(c);
            }
        }
        // empty_values
        if (enabled("empty_values")) {
            for (const auto& col : t.columns) {
                if (col.computed) continue;
                std::vector<std::string> conds, literals;
                bool keyLike = isKeyLike(col) || strictCols.count(toLower(col.name));
                switch (col.cls) {
                    case TypeClass::String:
                        if (keyLike && (ch ? !col.nullable : true)) {
                            conds.push_back("{c} = ''");
                            literals.push_back("''");
                        }
                        break;
                    case TypeClass::Integer:
                    case TypeClass::Decimal:
                        if (ch && keyLike && !col.nullable) {
                            conds.push_back("{c} = 0");
                            literals.push_back("0");
                        }
                        break;
                    case TypeClass::Date:
                        if (ch && !col.nullable) {
                            conds.push_back("{c} = toDate(0)");
                            literals.push_back("'1970-01-01'");
                        }
                        break;
                    case TypeClass::DateTime:
                        if (ch && !col.nullable) {
                            conds.push_back("toUnixTimestamp({c}) = 0");
                            literals.push_back("'1970-01-01 00:00:00'");
                        }
                        break;
                    case TypeClass::Uuid:
                        if (ch && !col.nullable) {
                            conds.push_back("{c} = toUUID('00000000-0000-0000-0000-000000000000')");
                            literals.push_back("'00000000-0000-0000-0000-000000000000'");
                        }
                        break;
                    default: break;
                }
                if (conds.empty()) continue;
                Check c;
                c.kind = "empty_values";
                c.id = "empty_" + ident(col.name);
                c.columns = {col.name};
                c.exprs = conds;
                c.values = literals;
                c.strict = strictCols.count(toLower(col.name)) != 0;
                c.threshold = r_.emptyShareMax;
                c.why = ch && !col.nullable ? "default value of a non-Nullable column" : "empty string in a key-like column";
                if (c.strict) c.why = "key column: " + c.why;
                tp.checks.push_back(c);
            }
        }
        // freshness
        if (enabled("freshness")) freshness(t, tp, freshCol, maxLag);
        // accepted_values
        if (enabled("accepted_values")) {
            for (const auto& col : t.columns) {
                auto rv = ruleValues.end();
                for (auto it = ruleValues.begin(); it != ruleValues.end(); ++it) {
                    if (iequals(it->first, col.name)) rv = it;
                }
                if (rv == ruleValues.end() && col.enumValues.empty()) continue;
                Check c;
                c.kind = "accepted_values";
                c.id = "bad_" + ident(col.name);
                c.columns = {col.name};
                if (rv != ruleValues.end()) {
                    c.values = rv->second;
                    c.why = "accepted_values in dq-rules.yml";
                } else {
                    c.values = col.enumValues;
                    c.enforced = true;
                    c.why = col.cls == TypeClass::Enum ? "Enum type" : "CHECK constraint";
                }
                c.strict = true;
                tp.checks.push_back(c);
            }
            for (const auto& kv : ruleValues) {
                if (!t.column(kv.first)) tp.notes.push_back("accepted_values: " + kv.first + " is not a column of the table");
            }
        }
        // row_count_diff: only for copies. A table built from one table can still be an aggregate,
        // so the graph link counts only when the names match (stg.orders -> dm.orders); copy_of in
        // the rules names the source explicitly.
        std::string copyOf;
        for (auto* tr : rules) {
            if (!tr->copyOf.empty()) copyOf = tr->copyOf;
        }
        if (enabled("row_count_diff") && (!gkey.empty() || !copyOf.empty())) {
            std::string src = copyOf.empty() ? g_.singleSource(gkey) : tableKey(copyOf);
            if (!src.empty() && src[0] != '~' && copyOf.empty() && baseName(src) != baseName(gkey)) {
                tp.notes.push_back("row_count_diff: built only from " + src +
                                   ", but the names differ (an aggregate?); set copy_of in dq-rules.yml if it is a copy");
                src.clear();
            }
            if (!src.empty() && src[0] != '~') {
                const Table* st = findTable(src);
                Check c;
                c.kind = "row_count_diff";
                c.id = "source_rows";
                c.threshold = r_.rowCountDropMax;
                c.other = st;
                c.otherName = st ? st->fullName() : (g_.names.count(src) ? g_.names.at(src) : src);
                c.why = copyOf.empty() ? "built only from " + c.otherName + " (1 to 1 in the graph)"
                                       : "copy_of in dq-rules.yml";
                if (st && !sameFamily(st->dialect, t.dialect)) {
                    tp.notes.push_back("row_count_diff: source " + c.otherName + " is in " + dialectName(st->dialect) +
                                       ", cannot compare in one query");
                } else {
                    if (st && !tp.windowColumn.empty()) {
                        for (const auto& p : st->partitionBy) {
                            auto cols = columnsIn(p, *st);
                            const Column* sc = cols.size() == 1 ? st->column(cols[0]) : nullptr;
                            if (sc && isDateLike(*sc)) {
                                c.otherWindowColumn = sc->name;
                                break;
                            }
                        }
                    }
                    if (!st) c.why += "; the source is not in the DDL, same database assumed";
                    tp.checks.push_back(c);
                }
            }
        }
        // volume
        if (enabled("volume")) {
            if (!win) {
                tp.notes.push_back("volume: no date partition column (set window_column in dq-rules.yml)");
            } else {
                Check c;
                c.kind = "volume";
                c.id = "rows_last_day";
                c.columns = {win->name};
                c.threshold = r_.volumeDropMax;
                c.periodDays = r_.volumeDays;
                c.why = "yesterday against the average of " + std::to_string(r_.volumeDays) + " days before";
                tp.checks.push_back(c);
            }
        }
        valueChecks(t, tp, rules, enabled);
        return tp;
    }

    void uniqueChecks(const Table& t, TablePlan& tp, const std::vector<std::string>& ruleKey, bool unique, bool unmerged) {
        const bool ch = t.dialect == Dialect::ClickHouse;
        auto add = [&](const std::vector<std::string>& exprs, bool enforced, const std::string& why) {
            Check c;
            c.kind = "unique";
            c.exprs = exprs;
            for (const auto& e : exprs) {
                auto cols = columnsIn(e, t);
                if (cols.size() == 1) c.columns.push_back(cols[0]);
            }
            int n = 0;
            for (const auto& x : tp.checks) n += x.kind == "unique";
            c.id = n == 0 ? "key_dups" : "dups_" + ident(d2d::join(c.columns, "_"));
            c.enforced = enforced;
            c.strict = true;
            c.why = why;
            tp.checks.push_back(c);
        };
        if (!ruleKey.empty()) {
            if (unique) add(ruleKey, false, "key in dq-rules.yml");
        } else if (ch) {
            std::vector<std::string> sortKey = !t.orderBy.empty() ? t.orderBy : t.primaryKey;
            if (t.mergesBySortingKey()) {
                if (unmerged && !sortKey.empty()) {
                    Check c;
                    c.kind = "unmerged";
                    c.id = "rows_after_final";
                    c.exprs = sortKey;
                    c.threshold = r_.unmergedShareMax;
                    c.why = t.engineFamily() + " merges rows by ORDER BY (" + d2d::join(sortKey, ", ") + ")";
                    tp.checks.push_back(c);
                }
            } else if (unique && !sortKey.empty()) {
                if (r_.uniqueOrderBy) add(sortKey, false, "ORDER BY of " + t.engineFamily() + " (unique_order_by)");
                else
                    tp.notes.push_back("unique: " + (t.engine.empty() ? std::string("MergeTree") : t.engineFamily()) +
                                       " ORDER BY is not a unique key; set key: [...] in dq-rules.yml");
            }
        } else if (unique) {
            if (!t.primaryKey.empty()) add(t.primaryKey, true, "PRIMARY KEY (" + d2d::join(t.primaryKey, ", ") + ")");
            for (const auto& u : t.uniqueKeys) {
                if (u == t.primaryKey) continue;
                add(u, true, "UNIQUE (" + d2d::join(u, ", ") + ")");
            }
            if (t.primaryKey.empty() && t.uniqueKeys.empty())
                tp.notes.push_back("unique: no PRIMARY KEY or UNIQUE; set key: [...] in dq-rules.yml");
        }
    }

    void freshness(const Table& t, TablePlan& tp, const std::string& freshCol, std::optional<double> tableMaxLag) {
        const Column* col = nullptr;
        std::string colWhy;
        if (!freshCol.empty()) {
            col = t.column(freshCol);
            colWhy = "freshness_column in dq-rules.yml";
            if (!col) {
                tp.notes.push_back("freshness: " + freshCol + " is not a column of the table");
                return;
            }
        } else {
            col = findFreshnessColumn(t, colWhy);
        }
        if (!col) {
            tp.notes.push_back("freshness: no date/time column found (set freshness_column in dq-rules.yml)");
            return;
        }
        double hours = 0;
        std::string why;
        const RoleRule* rr = r_.roleRule(tp.role);
        if (tableMaxLag) {
            hours = *tableMaxLag;
            why = "max_lag_hours in dq-rules.yml";
        } else if (rr && rr->maxLagHours) {
            hours = *rr->maxLagHours;
            why = "max_lag_hours for " + (tp.role.empty() ? std::string("unknown") : tp.role) + " tables";
        } else {
            double period = 0;
            const DagInfo* by = nullptr;
            for (const DagInfo* d : tp.dags) {
                double p = schedulePeriodHours(d->schedule);
                if (p > period) {
                    period = p;
                    by = d;
                }
            }
            if (by) {
                hours = std::max(period * (1 + r_.freshnessGrace), period + 1);
                hours = std::ceil(hours);
                why = "schedule " + by->schedule + " of DAG " + by->name + " + " + percent(r_.freshnessGrace);
            } else {
                hours = r_.defaultMaxLagHours;
                why = tp.dags.empty() ? "default, no DAG writes the table" : "default, the DAG has no schedule";
            }
        }
        Check c;
        c.kind = "freshness";
        c.columns = {col->name};
        c.days = col->cls == TypeClass::Date;
        if (c.days) {
            c.id = "lag_days";
            c.threshold = std::max(1.0, std::ceil(hours / 24.0));
        } else {
            c.id = "lag_hours";
            c.threshold = hours;
        }
        c.why = colWhy + "; " + why;
        tp.checks.push_back(c);
    }
};

}  // namespace

Plan makePlan(const std::vector<Table>& tables, const PipelineInfo& graph, const Rules& rules, const PlanOptions& opt) {
    Planner p(tables, graph, rules);
    return p.run(opt);
}

}  // namespace dq
