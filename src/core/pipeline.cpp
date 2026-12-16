// SPDX-License-Identifier: MIT
#include "pipeline.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "ddl.hpp"
#include "util.hpp"

namespace dq {

using d2d::Edge;
using d2d::EdgeKind;
using d2d::Graph;
using d2d::Node;
using d2d::NodeKind;
using d2d::startsWith;
using d2d::toLower;
using d2d::trim;

std::string PipelineInfo::role(const std::string& key) const {
    auto it = roles.find(key);
    return it == roles.end() ? std::string() : it->second;
}

std::string PipelineInfo::singleSource(const std::string& key) const {
    auto it = sources.find(key);
    if (it == sources.end() || it->second.size() != 1) return {};
    return *it->second.begin();
}

std::vector<const DagInfo*> PipelineInfo::writersOf(const std::string& key) const {
    std::vector<const DagInfo*> r;
    auto it = writers.find(key);
    if (it == writers.end()) return r;
    for (const auto& id : it->second) {
        auto d = dags.find(id);
        if (d != dags.end()) r.push_back(&d->second);
    }
    return r;
}

std::string scheduleFromSubtitle(const std::string& subtitle) {
    // Parts are separated by new lines and " · " (U+00B7).
    std::string s = d2d::replaceAll(subtitle, "\xC2\xB7", "\n");
    for (const auto& part : d2d::split(s, '\n')) {
        std::string p = trim(part);
        if (startsWith(p, "schedule:")) return trim(p.substr(9));
    }
    return {};
}

namespace {

bool isTableNode(const Node& n) {
    return (n.kind == NodeKind::Table || n.kind == NodeKind::View) && startsWith(n.id, "tbl:");
}

std::string keyOf(const Node& n) { return tableKey(n.id.substr(4)); }

// Technical copies that pipelines create and drop: x_tmp, x_tmp_local ...
bool looksTemporary(const std::string& key) {
    static const char* const suffixes[] = {"_tmp", "_temp", "_tmp_local", "_temp_local", "_tmp_dist", "_tmp_distributed"};
    for (const char* s : suffixes) {
        if (d2d::endsWith(key, s)) return true;
    }
    std::string schema = key.find('.') == std::string::npos ? std::string() : key.substr(0, key.find('.'));
    return schema == "tmp" || schema == "temp" || schema == "scratch";
}

// Cron field -> sorted values in [lo, hi].
bool cronField(const std::string& field, int lo, int hi, std::vector<int>& out,
               const std::vector<std::string>& names = {}) {
    std::set<int> vals;
    for (const auto& part0 : d2d::split(field, ',')) {
        std::string part = toLower(trim(part0));
        if (part.empty()) return false;
        int step = 1;
        size_t slash = part.find('/');
        if (slash != std::string::npos) {
            step = std::atoi(part.substr(slash + 1).c_str());
            if (step <= 0) return false;
            part = part.substr(0, slash);
        }
        auto num = [&](const std::string& s, int& v) {
            for (size_t i = 0; i < names.size(); ++i) {
                if (s == names[i]) {
                    v = static_cast<int>(i) + lo;
                    return true;
                }
            }
            if (s.empty() || !std::isdigit(static_cast<unsigned char>(s[0]))) return false;
            v = std::atoi(s.c_str());
            return true;
        };
        int a = lo, b = hi;
        if (part == "*" || part == "?") {
            // whole range
        } else if (part.find('-') != std::string::npos) {
            if (!num(part.substr(0, part.find('-')), a) || !num(part.substr(part.find('-') + 1), b)) return false;
        } else {
            if (!num(part, a)) return false;
            b = slash == std::string::npos ? a : hi;
        }
        for (int v = a; v <= b; v += step) vals.insert(v);
    }
    out.assign(vals.begin(), vals.end());
    return !out.empty();
}

// Largest gap between sorted points on a circle of length `period`.
double maxGap(const std::vector<double>& points, double period) {
    if (points.empty()) return 0;
    if (points.size() == 1) return period;
    double gap = 0;
    for (size_t i = 1; i < points.size(); ++i) gap = std::max(gap, points[i] - points[i - 1]);
    gap = std::max(gap, points.front() + period - points.back());
    return gap;
}

double timedeltaHours(const std::string& s) {
    // timedelta(hours=6), timedelta(days=1, hours=2), timedelta(minutes=30)
    double hours = 0;
    bool any = false;
    std::string low = toLower(s);
    static const std::pair<const char*, double> units[] = {
        {"weeks", 168}, {"days", 24}, {"hours", 1}, {"minutes", 1.0 / 60}, {"seconds", 1.0 / 3600}};
    for (const auto& u : units) {
        size_t p = low.find(u.first);
        if (p == std::string::npos) continue;
        size_t eq = low.find('=', p);
        if (eq == std::string::npos) continue;
        hours += std::atof(low.c_str() + eq + 1) * u.second;
        any = true;
    }
    if (!any) {
        // timedelta(1) means one day
        size_t open = low.find('(');
        if (open != std::string::npos && std::isdigit(static_cast<unsigned char>(low[open + 1])))
            return std::atof(low.c_str() + open + 1) * 24;
    }
    return hours;
}

}  // namespace

double schedulePeriodHours(const std::string& schedule) {
    std::string s = trim(schedule);
    if (s.size() >= 2 && (s.front() == '"' || s.front() == '\'') && s.back() == s.front()) s = s.substr(1, s.size() - 2);
    std::string low = toLower(s);
    if (low.empty() || low == "none" || low == "@once" || low == "@continuous" || low == "null") return 0;
    if (low == "@hourly") return 1;
    if (low == "@daily" || low == "@midnight") return 24;
    if (low == "@weekly") return 168;
    if (low == "@monthly") return 744;
    if (low == "@quarterly") return 2208;
    if (low == "@yearly" || low == "@annually") return 8784;
    if (low.find("timedelta") != std::string::npos) return timedeltaHours(low);
    std::vector<std::string> f;
    for (const auto& p : d2d::split(low, ' ')) {
        if (!trim(p).empty()) f.push_back(trim(p));
    }
    if (f.size() == 6) f.erase(f.begin());  // seconds field
    if (f.size() != 5) return 0;
    std::vector<int> minutes, hours, dom, months, dow;
    static const std::vector<std::string> dowNames = {"sun", "mon", "tue", "wed", "thu", "fri", "sat"};
    static const std::vector<std::string> monNames = {"jan", "feb", "mar", "apr", "may", "jun",
                                                      "jul", "aug", "sep", "oct", "nov", "dec"};
    if (!cronField(f[0], 0, 59, minutes) || !cronField(f[1], 0, 23, hours) || !cronField(f[2], 1, 31, dom) ||
        !cronField(f[3], 1, 12, months, monNames) || !cronField(f[4], 0, 7, dow, dowNames))
        return 0;
    for (auto& d : dow) {
        if (d == 7) d = 0;
    }
    std::sort(dow.begin(), dow.end());
    dow.erase(std::unique(dow.begin(), dow.end()), dow.end());
    if (f[3] != "*" && months.size() < 12) {
        std::vector<double> pts;
        for (int m : months) pts.push_back(m);
        return maxGap(pts, 12) * 732;  // about a month in hours
    }
    if (f[2] != "*" && dom.size() < 31) {
        std::vector<double> pts;
        for (int d : dom) pts.push_back(d);
        return maxGap(pts, 31) * 24;
    }
    // Fire times within a week, in hours.
    std::vector<double> pts;
    for (int d : dow) {
        for (int h : hours) {
            for (int m : minutes) pts.push_back(d * 24.0 + h + m / 60.0);
        }
    }
    std::sort(pts.begin(), pts.end());
    return maxGap(pts, 168);
}

void addGraphs(const std::vector<Graph>& pages, PipelineInfo& out) {
    for (const auto& g : pages) {
        std::map<std::string, const Node*> byId;
        for (const auto& n : g.nodes()) byId[n.id] = &n;
        auto dagOf = [&](const Node* n) -> const Node* {
            for (int guard = 0; n && guard < 20; ++guard) {
                if (n->kind == NodeKind::Dag || n->kind == NodeKind::Pipeline) return n;
                auto it = byId.find(n->parent);
                n = it == byId.end() ? nullptr : it->second;
            }
            return nullptr;
        };
        for (const auto& n : g.nodes()) {
            if (isTableNode(n)) {
                std::string k = keyOf(n);
                out.names.emplace(k, n.id.substr(4));
                out.roles.emplace(k, std::string());
                if (n.variant == "temp" || n.variant == "ephemeral") out.roles[k] = "temp";
            }
            if (n.kind == NodeKind::Dag || n.kind == NodeKind::Pipeline) {
                DagInfo& d = out.dags[n.id];
                d.id = n.id;
                d.name = n.label;
                std::string sch = scheduleFromSubtitle(n.subtitle);
                if (!sch.empty()) d.schedule = sch;
                if (d.file.empty() && !n.files.empty()) d.file = n.files[0];
            }
        }
        // Reads and writes of each task (or whole DAG block).
        std::map<std::string, std::set<std::string>> taskReads, taskWrites;
        std::set<std::string> taskOtherInputs;
        for (const auto& e : g.edges()) {
            auto fi = byId.find(e.from), ti = byId.find(e.to);
            if (fi == byId.end() || ti == byId.end()) continue;
            const Node& a = *fi->second;
            const Node& b = *ti->second;
            if (e.kind == EdgeKind::Lineage) {
                if (isTableNode(a) && isTableNode(b)) out.sources[keyOf(b)].insert(keyOf(a));
                else if (isTableNode(b)) out.sources[keyOf(b)].insert("~" + a.id);  // a file or external source
            } else if (e.kind == EdgeKind::TaskRead) {
                // A whole DAG block (data flow page) mixes the inputs of all its tasks: only tasks count.
                if (b.kind == NodeKind::Pipeline) continue;
                if (isTableNode(a)) taskReads[b.id].insert(keyOf(a));
                else taskOtherInputs.insert(b.id);
            } else if (e.kind == EdgeKind::TaskWrite && isTableNode(b)) {
                if (const Node* dag = dagOf(&a)) out.writers[keyOf(b)].insert(dag->id);
                if (a.kind == NodeKind::Pipeline) {
                    out.writtenTables.insert(keyOf(b));
                    continue;
                }
                taskWrites[a.id].insert(keyOf(b));
            }
        }
        for (const auto& [task, writes] : taskWrites) {
            for (const auto& w : writes) {
                auto& src = out.sources[w];
                for (const auto& r : taskReads[task]) {
                    if (r != w) src.insert(r);
                }
                if (taskOtherInputs.count(task)) src.insert("~" + task);
                if (taskReads[task].empty() && !taskOtherInputs.count(task)) src.insert("~" + task);
            }
        }
        for (const auto& [task, reads] : taskReads) {
            for (const auto& r : reads) out.sources.emplace(r, std::set<std::string>());
            (void)task;
        }
    }
    // Roles: read but not written -> source; written but not read -> final; both -> intermediate.
    for (const auto& [dst, srcs] : out.sources) {
        for (const auto& src : srcs) {
            if (src[0] != '~') out.readTables.insert(src);
        }
        if (!srcs.empty()) out.writtenTables.insert(dst);
    }
    for (const auto& g : pages) {
        for (const auto& e : g.edges()) {
            if ((e.kind == EdgeKind::TaskRead || e.kind == EdgeKind::Lineage) && startsWith(e.from, "tbl:"))
                out.readTables.insert(tableKey(e.from.substr(4)));
        }
    }
    const auto& read = out.readTables;
    const auto& written = out.writtenTables;
    for (auto& [key, role] : out.roles) {
        if (role == "temp" || looksTemporary(key)) {
            role = "temp";
            continue;
        }
        bool r = read.count(key) != 0, w = written.count(key) != 0;
        role = r && w ? "intermediate" : w ? "final" : "source";
    }
    // Only table-to-table links count as direct sources.
    for (auto& [dst, srcs] : out.sources) {
        bool external = false;
        for (const auto& s : srcs) external |= s[0] == '~';
        if (external) {
            std::set<std::string> keep;
            for (const auto& s : srcs) {
                if (s[0] != '~') keep.insert(s);
            }
            // A table built from a table and something else is not a direct copy: keep a marker.
            if (!keep.empty()) keep.insert("~mixed");
            srcs = keep;
        }
    }
}

bool loadGraphJson(const std::string& text, PipelineInfo& out, std::string& error) {
    Value root;
    if (!parseJson(text, root, error)) return false;
    const Value* pages = root.get("pages");
    if (!pages || !pages->isList()) {
        error = "not a dag2drawio JSON file: no \"pages\" list (make it with dag2drawio -f json)";
        return false;
    }
    static const std::map<std::string, NodeKind> kinds = {
        {"task", NodeKind::Task},         {"dag", NodeKind::Dag},         {"group", NodeKind::Group},
        {"schema", NodeKind::Schema},     {"table", NodeKind::Table},     {"view", NodeKind::View},
        {"external", NodeKind::External}, {"dataset", NodeKind::Dataset}, {"query", NodeKind::Query},
        {"pipeline", NodeKind::Pipeline}};
    static const std::map<std::string, EdgeKind> edgeKinds = {
        {"dependency", EdgeKind::Dependency}, {"lineage", EdgeKind::Lineage},     {"cross_dag", EdgeKind::CrossDag},
        {"task_read", EdgeKind::TaskRead},    {"task_write", EdgeKind::TaskWrite}, {"dataset", EdgeKind::Dataset}};
    std::vector<Graph> graphs;
    for (const auto& p : pages->items) {
        Graph g;
        g.name = p.str("name");
        if (const Value* nodes = p.get("nodes")) {
            for (const auto& n : nodes->items) {
                auto k = kinds.find(n.str("kind"));
                Node& node = g.addNode(n.str("id"), k == kinds.end() ? NodeKind::External : k->second, n.str("label"));
                node.variant = n.str("variant");
                node.parent = n.str("parent");
                node.subtitle = n.str("subtitle");
                if (const Value* files = n.get("files")) node.files = files->strings();
            }
        }
        if (const Value* edges = p.get("edges")) {
            for (const auto& e : edges->items) {
                auto k = edgeKinds.find(e.str("kind"));
                if (k == edgeKinds.end()) continue;
                g.addEdge(e.str("from"), e.str("to"), k->second, e.str("label"));
            }
        }
        graphs.push_back(std::move(g));
    }
    addGraphs(graphs, out);
    return true;
}

}  // namespace dq
