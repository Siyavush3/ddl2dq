// SPDX-License-Identifier: MIT
#include "render.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

#include "util.hpp"

namespace d2d {
namespace {

struct Palette {
    const char* fill;
    const char* stroke;
};

Palette taskPalette(const std::string& v) {
    if (v == "python") return {"#D5E8D4", "#82B366"};
    if (v == "bash") return {"#FFF2CC", "#D6B656"};
    if (v == "sql") return {"#E1D5E7", "#9673A6"};
    if (v == "sensor") return {"#FFE6CC", "#D79B00"};
    if (v == "empty") return {"#F5F5F5", "#999999"};
    if (v == "branch") return {"#FFF2CC", "#B09500"};
    if (v == "trigger") return {"#F8CECC", "#B85450"};
    if (v == "container") return {"#B1DDF0", "#10739E"};
    if (v == "notify") return {"#FAD9D5", "#AE4132"};
    return {"#DAE8FC", "#6C8EBF"};
}

Palette tablePalette(const std::string& v) {
    if (v == "source") return {"#D5E8D4", "#82B366"};
    if (v == "final") return {"#FFE6CC", "#D79B00"};
    if (v == "temp" || v == "ephemeral") return {"#F5F5F5", "#999999"};
    return {"#DAE8FC", "#6C8EBF"};
}

std::string nodeStyle(const Node& n, double header) {
    std::ostringstream s;
    switch (n.kind) {
        case NodeKind::Dag:
            s << "swimlane;html=1;whiteSpace=wrap;startSize=" << header
              << ";rounded=1;arcSize=3;fillColor=#E6E6E6;strokeColor=#666666;swimlaneFillColor=#FCFCFC;"
                 "fontStyle=1;fontSize=13;container=1;collapsible=1;";
            break;
        case NodeKind::Group:
            s << "swimlane;html=1;whiteSpace=wrap;startSize=" << header
              << ";rounded=1;arcSize=6;dashed=1;fillColor=#E1D5E7;strokeColor=#9673A6;swimlaneFillColor=#FBF8FD;"
                 "fontStyle=1;container=1;collapsible=1;";
            break;
        case NodeKind::Schema:
            s << "swimlane;html=1;whiteSpace=wrap;startSize=" << header
              << ";rounded=1;arcSize=4;fillColor=#DAE8FC;strokeColor=#6C8EBF;swimlaneFillColor=#F7FAFF;"
                 "fontStyle=1;container=1;collapsible=1;";
            break;
        case NodeKind::Task: {
            Palette p = taskPalette(n.variant);
            s << "rounded=1;whiteSpace=wrap;html=1;arcSize=14;fillColor=" << p.fill << ";strokeColor=" << p.stroke << ";";
            if (n.variant == "sensor") s << "dashed=1;dashPattern=6 3;";
            if (n.variant == "empty") s << "fontColor=#555555;";
            if (n.subtitle.find("[mapped]") != std::string::npos) s << "shadow=1;";
            break;
        }
        case NodeKind::Table: {
            Palette p = tablePalette(n.variant);
            s << "shape=cylinder3;whiteSpace=wrap;html=1;boundedLbl=1;backgroundOutline=1;size=7;fillColor=" << p.fill
              << ";strokeColor=" << p.stroke << ";";
            if (n.variant == "temp" || n.variant == "ephemeral") s << "dashed=1;";
            break;
        }
        case NodeKind::View:
            s << "rounded=1;whiteSpace=wrap;html=1;arcSize=30;dashed=1;dashPattern=8 4;fillColor=#E1D5E7;"
                 "strokeColor=#9673A6;";
            break;
        case NodeKind::External:
            if (n.variant == "dag") {
                s << "shape=hexagon;perimeter=hexagonPerimeter2;whiteSpace=wrap;html=1;fixedSize=1;size=14;"
                     "fillColor=#F8CECC;strokeColor=#B85450;";
            } else if (n.variant == "kafka") {
                s << "shape=parallelogram;perimeter=parallelogramPerimeter;whiteSpace=wrap;html=1;fixedSize=1;size=12;"
                     "fillColor=#E8DEF8;strokeColor=#7E57C2;";
            } else if (n.variant == "s3") {
                s << "shape=document;whiteSpace=wrap;html=1;boundedLbl=1;size=0.18;fillColor=#D5F0EC;"
                     "strokeColor=#2D8C7A;";
            } else if (n.variant == "system") {
                s << "rounded=1;whiteSpace=wrap;html=1;arcSize=14;dashed=1;fillColor=#F5F5F5;strokeColor=#666666;";
            } else {
                s << "shape=document;whiteSpace=wrap;html=1;boundedLbl=1;size=0.18;fillColor=#F5F5F5;"
                     "strokeColor=#666666;";
            }
            break;
        case NodeKind::Dataset:
            s << "shape=parallelogram;perimeter=parallelogramPerimeter;whiteSpace=wrap;html=1;fixedSize=1;size=12;"
                 "fillColor=#FFF2CC;strokeColor=#D6B656;";
            break;
        case NodeKind::Query:
            s << "shape=note;whiteSpace=wrap;html=1;backgroundOutline=1;size=12;fillColor=#FFFFFF;strokeColor=#999999;";
            break;
        case NodeKind::Pipeline:
            s << "rounded=1;whiteSpace=wrap;html=1;arcSize=8;fillColor=#E6E6E6;strokeColor=#666666;strokeWidth=2;"
                 "spacing=6;";
            break;
    }
    return s.str();
}

std::string edgeStyle(EdgeKind k) {
    std::string base = "edgeStyle=orthogonalEdgeStyle;rounded=1;orthogonalLoop=1;jettySize=auto;html=1;endArrow=block;endFill=1;";
    switch (k) {
        case EdgeKind::Dependency: return base + "strokeColor=#4D4D4D;";
        case EdgeKind::Lineage: return base + "strokeColor=#6C8EBF;strokeWidth=1.5;";
        case EdgeKind::CrossDag: return base + "strokeColor=#B85450;dashed=1;strokeWidth=1.5;";
        case EdgeKind::TaskRead: return base + "strokeColor=#9673A6;dashed=1;dashPattern=2 3;endArrow=open;";
        case EdgeKind::TaskWrite: return base + "strokeColor=#D79B00;dashed=1;dashPattern=2 3;";
        case EdgeKind::Dataset: return base + "strokeColor=#B09500;dashed=1;";
    }
    return base;
}

std::string legendLabel(const Node& n) {
    switch (n.kind) {
        case NodeKind::Task: {
            const std::string& v = n.variant;
            if (v == "python") return "Python / @task";
            if (v == "bash") return "Bash / SSH";
            if (v == "sql") return "SQL operator";
            if (v == "sensor") return "Sensor";
            if (v == "empty") return "Empty / Dummy";
            if (v == "branch") return "Branch";
            if (v == "trigger") return "Trigger DAG";
            if (v == "container") return "Container / K8s";
            if (v == "notify") return "Notification / HTTP";
            return "Operator";
        }
        case NodeKind::Table:
            if (n.variant == "source") return "Source table";
            if (n.variant == "final") return "Final table";
            if (n.variant == "temp") return "Temporary table";
            if (n.variant == "ephemeral") return "Ephemeral model";
            return "Intermediate table";
        case NodeKind::View: return "View";
        case NodeKind::External:
            if (n.variant == "dag") return "External DAG";
            if (n.variant == "kafka") return "Kafka topic";
            if (n.variant == "s3") return "S3 / object storage";
            if (n.variant == "system") return "External system";
            return "File / stage";
        case NodeKind::Dataset: return "Dataset / asset";
        case NodeKind::Query: return "Query (SELECT)";
        case NodeKind::Pipeline: return "DAG";
        default: return {};
    }
}

const char* edgeLegend(EdgeKind k) {
    switch (k) {
        case EdgeKind::Dependency: return "Task dependency";
        case EdgeKind::Lineage: return "Data flow";
        case EdgeKind::CrossDag: return "Cross-DAG link";
        case EdgeKind::TaskRead: return "Task reads";
        case EdgeKind::TaskWrite: return "Task writes";
        case EdgeKind::Dataset: return "Dataset link";
    }
    return "";
}

std::string labelHtml(const Node& n) {
    std::string html = htmlEscape(n.label);
    if (isContainer(n.kind) || n.kind == NodeKind::Pipeline) html = "<b>" + html + "</b>";
    if (!n.subtitle.empty()) {
        std::string sub = htmlEscape(n.subtitle);
        for (size_t p; (p = sub.find('\n')) != std::string::npos;) sub.replace(p, 1, "<br>");
        html += "<br><font style=\"font-size: 10px;\" color=\"#555555\">" + sub + "</font>";
    }
    return html;
}

std::string attrName(const std::string& s) {
    std::string r;
    for (char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') r += c;
        else r += '_';
    }
    if (r.empty() || (r[0] >= '0' && r[0] <= '9')) r = "_" + r;
    return r;
}

struct PageRender {
    const Graph& g;
    const RenderOptions& opt;
    int pageNo;
    LayoutOptions lopt;
    std::ostringstream out;

    PageRender(const Graph& graph, const RenderOptions& o, int no) : g(graph), opt(o), pageNo(no) {
        lopt.leftToRight = o.leftToRight;
    }

    std::string cellId(size_t i) const { return "p" + std::to_string(pageNo) + "n" + std::to_string(i); }

    void writeVertex(const std::string& id, const std::string& value, const std::string& style,
                     const std::string& parent, const Box& b, const std::vector<std::pair<std::string, std::string>>& attrs,
                     const std::string& tooltip) {
        auto geom = [&]() {
            std::ostringstream gs;
            gs << "<mxGeometry x=\"" << b.x << "\" y=\"" << b.y << "\" width=\"" << b.w << "\" height=\"" << b.h
               << "\" as=\"geometry\" />";
            return gs.str();
        };
        if (attrs.empty() && tooltip.empty()) {
            out << "        <mxCell id=\"" << id << "\" value=\"" << xmlEscape(value) << "\" style=\"" << xmlEscape(style)
                << "\" vertex=\"1\" parent=\"" << parent << "\">\n          " << geom() << "\n        </mxCell>\n";
            return;
        }
        out << "        <UserObject id=\"" << id << "\" label=\"" << xmlEscape(value) << "\"";
        if (!tooltip.empty()) out << " tooltip=\"" << xmlEscape(tooltip) << "\"";
        for (auto& a : attrs) out << " " << attrName(a.first) << "=\"" << xmlEscape(a.second) << "\"";
        out << ">\n          <mxCell style=\"" << xmlEscape(style) << "\" vertex=\"1\" parent=\"" << parent << "\">\n            "
            << geom() << "\n          </mxCell>\n        </UserObject>\n";
    }

    void render() {
        auto boxes = layoutGraph(g, lopt);
        const auto& nodes = g.nodes();
        std::unordered_map<std::string, size_t> index;
        for (size_t i = 0; i < nodes.size(); ++i) index[nodes[i].id] = i;
        auto parentOf = [&](size_t i) -> long {
            auto it = index.find(nodes[i].parent);
            return nodes[i].parent.empty() || it == index.end() ? -1 : static_cast<long>(it->second);
        };

        const double top = 70;  // room for the title
        double contentW = 0, contentH = 0;
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (parentOf(i) >= 0) continue;
            Box& b = boxes[nodes[i].id];
            b.y += top;
            contentW = std::max(contentW, b.x + b.w);
            contentH = std::max(contentH, b.y + b.h);
        }

        // Absolute boxes for port selection.
        std::vector<Box> abs(nodes.size());
        std::vector<int> depth(nodes.size(), 0);
        for (size_t i = 0; i < nodes.size(); ++i) {
            Box b = boxes[nodes[i].id];
            long p = parentOf(i);
            int d = 0;
            while (p >= 0 && d < 64) {
                const Box& pb = boxes[nodes[static_cast<size_t>(p)].id];
                b.x += pb.x;
                b.y += pb.y;
                p = parentOf(static_cast<size_t>(p));
                ++d;
            }
            abs[i] = b;
            depth[i] = d;
        }

        out << "    <mxGraphModel dx=\"1400\" dy=\"900\" grid=\"1\" gridSize=\"10\" guides=\"1\" tooltips=\"1\" "
               "connect=\"1\" arrows=\"1\" fold=\"1\" page=\"0\" pageScale=\"1\" pageWidth=\"1169\" pageHeight=\"827\" "
               "math=\"0\" shadow=\"0\">\n      <root>\n        <mxCell id=\"0\" />\n        <mxCell id=\"1\" parent=\"0\" />\n";

        // Title
        size_t tasks = 0, tables = 0, dags = 0;
        for (auto& n : nodes) {
            if (n.kind == NodeKind::Task) ++tasks;
            if (n.kind == NodeKind::Table || n.kind == NodeKind::View) ++tables;
            if (n.kind == NodeKind::Dag || n.kind == NodeKind::Pipeline) ++dags;
        }
        std::vector<std::string> stats;
        if (dags) stats.push_back(std::to_string(dags) + (dags == 1 ? " DAG" : " DAGs"));
        if (tasks) stats.push_back(std::to_string(tasks) + (tasks == 1 ? " task" : " tasks"));
        if (tables) stats.push_back(std::to_string(tables) + (tables == 1 ? " table" : " tables"));
        stats.push_back(std::to_string(g.edges().size()) + " links");
        std::string title = "<b><font style=\"font-size: 18px;\">" + htmlEscape(g.name) +
                            "</font></b><br><font color=\"#777777\">" + htmlEscape(join(stats, " · ")) +
                            " · generated by " + htmlEscape(opt.generator) + "</font>";
        Box tb;
        tb.w = std::max(420.0, contentW);
        tb.h = 50;
        writeVertex("p" + std::to_string(pageNo) + "title", title,
                    "text;html=1;align=left;verticalAlign=top;whiteSpace=wrap;spacingLeft=0;spacingTop=0;", "1", tb, {}, {});

        // Nodes, parents first.
        std::vector<size_t> order(nodes.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return depth[a] < depth[b]; });
        for (size_t i : order) {
            const Node& n = nodes[i];
            long p = parentOf(i);
            std::string parent = p >= 0 ? cellId(static_cast<size_t>(p)) : "1";
            std::vector<std::pair<std::string, std::string>> attrs;
            attrs.emplace_back("kind", kindName(n.kind));
            if (!n.files.empty()) attrs.emplace_back("defined_in", join(n.files, "\n"));
            std::string tip = n.tooltip;
            if (!n.files.empty()) tip += (tip.empty() ? "" : "\n") + join(n.files, "\n");
            writeVertex(cellId(i), labelHtml(n), nodeStyle(n, containerHeader(n, lopt)), parent, boxes[n.id], attrs, tip);
        }

        // Edges
        size_t ei = 0;
        for (const auto& e : g.edges()) {
            auto ia = index.find(e.from), ib = index.find(e.to);
            if (ia == index.end() || ib == index.end()) continue;
            std::string style = edgeStyle(e.kind);
            const Box& a = abs[ia->second];
            const Box& b = abs[ib->second];
            if (opt.leftToRight && b.x >= a.x + a.w + 10) {
                style += "exitX=1;exitY=0.5;exitDx=0;exitDy=0;entryX=0;entryY=0.5;entryDx=0;entryDy=0;";
            } else if (!opt.leftToRight && b.y >= a.y + a.h + 10) {
                style += "exitX=0.5;exitY=1;exitDx=0;exitDy=0;entryX=0.5;entryY=0;entryDx=0;entryDy=0;";
            }
            std::string label = opt.edgeLabels ? e.label : std::string();
            std::string id = "p" + std::to_string(pageNo) + "e" + std::to_string(ei++);
            std::string src = cellId(ia->second), dst = cellId(ib->second);
            if (!e.tooltip.empty() || (!opt.edgeLabels && !e.label.empty())) {
                std::string tip = e.label;
                if (!e.tooltip.empty()) tip += (tip.empty() ? "" : "\n") + e.tooltip;
                out << "        <UserObject id=\"" << id << "\" label=\"" << xmlEscape(htmlEscape(label)) << "\" tooltip=\""
                    << xmlEscape(tip) << "\">\n          <mxCell style=\"" << xmlEscape(style) << "\" edge=\"1\" parent=\"1\" source=\""
                    << src << "\" target=\"" << dst << "\">\n            <mxGeometry relative=\"1\" as=\"geometry\" />\n"
                    << "          </mxCell>\n        </UserObject>\n";
            } else {
                out << "        <mxCell id=\"" << id << "\" value=\"" << xmlEscape(htmlEscape(label)) << "\" style=\""
                    << xmlEscape(style) << "\" edge=\"1\" parent=\"1\" source=\"" << src << "\" target=\"" << dst
                    << "\">\n          <mxGeometry relative=\"1\" as=\"geometry\" />\n        </mxCell>\n";
            }
        }

        if (opt.legend) renderLegend(contentW + 60, top);
        out << "      </root>\n    </mxGraphModel>\n";
    }

    void renderLegend(double x, double y) {
        std::vector<const Node*> samples;
        std::set<std::string> seen;
        for (const auto& n : g.nodes()) {
            if (isContainer(n.kind)) continue;
            std::string key = std::string(kindName(n.kind)) + "/" + n.variant;
            if (n.kind == NodeKind::Task && seen.size() > 40) continue;
            if (seen.insert(key).second) samples.push_back(&n);
        }
        std::set<int> edgeKinds;
        for (const auto& e : g.edges()) edgeKinds.insert(static_cast<int>(e.kind));
        if (samples.empty()) return;
        std::stable_sort(samples.begin(), samples.end(),
                         [](const Node* a, const Node* b) { return static_cast<int>(a->kind) < static_cast<int>(b->kind); });
        const double rowH = 34, width = 210;
        double h = 30 + 10 + rowH * static_cast<double>(samples.size() + edgeKinds.size()) + 6;
        std::string lid = "p" + std::to_string(pageNo) + "legend";
        Box lb{x, y, width, h};
        writeVertex(lid, "Legend",
                    "swimlane;html=1;startSize=30;rounded=1;arcSize=4;fillColor=#FFFFFF;strokeColor=#BBBBBB;"
                    "swimlaneFillColor=#FFFFFF;fontStyle=1;container=1;collapsible=1;",
                    "1", lb, {}, {});
        double cy = 40;
        int k = 0;
        for (const Node* n : samples) {
            Node sample = *n;
            sample.label = legendLabel(*n);
            sample.subtitle.clear();
            Box b{12, cy, 186, 26};
            writeVertex(lid + "i" + std::to_string(k++), htmlEscape(sample.label),
                        nodeStyle(sample, 0) + "fontSize=11;", lid, b, {}, {});
            cy += rowH;
        }
        for (int ek : edgeKinds) {
            EdgeKind kind = static_cast<EdgeKind>(ek);
            std::string eid = lid + "e" + std::to_string(ek);
            out << "        <mxCell id=\"" << eid << "\" value=\"\" style=\"" << xmlEscape(edgeStyle(kind))
                << "\" edge=\"1\" parent=\"" << lid << "\">\n          <mxGeometry relative=\"1\" as=\"geometry\">\n"
                << "            <mxPoint x=\"12\" y=\"" << cy + 13 << "\" as=\"sourcePoint\" />\n"
                << "            <mxPoint x=\"62\" y=\"" << cy + 13 << "\" as=\"targetPoint\" />\n"
                << "          </mxGeometry>\n        </mxCell>\n";
            Box tb{70, cy, 130, 26};
            writeVertex(eid + "t", htmlEscape(edgeLegend(kind)),
                        "text;html=1;align=left;verticalAlign=middle;fontSize=11;", lid, tb, {}, {});
            cy += rowH;
        }
    }
};

std::string mermaidId(size_t i) { return "n" + std::to_string(i); }

std::string mermaidText(const std::string& s) {
    std::string r;
    for (char c : s) {
        if (c == '"') r += "#quot;";
        else if (c == '\n') r += "<br>";
        else r += c;
    }
    return r;
}

}  // namespace

NodeLook nodeLook(const Node& n) {
    switch (n.kind) {
        case NodeKind::Dag: return {"#E6E6E6", "#666666", "#FCFCFC", Shape::Container, false};
        case NodeKind::Group: return {"#E1D5E7", "#9673A6", "#FBF8FD", Shape::Container, true};
        case NodeKind::Schema: return {"#DAE8FC", "#6C8EBF", "#F7FAFF", Shape::Container, false};
        case NodeKind::Task: {
            Palette p = taskPalette(n.variant);
            return {p.fill, p.stroke, p.fill, Shape::Rounded, n.variant == "sensor"};
        }
        case NodeKind::Table: {
            Palette p = tablePalette(n.variant);
            bool dashed = n.variant == "temp" || n.variant == "ephemeral";
            return {p.fill, p.stroke, p.fill, Shape::Cylinder, dashed};
        }
        case NodeKind::View: return {"#E1D5E7", "#9673A6", "#E1D5E7", Shape::View, true};
        case NodeKind::External:
            if (n.variant == "dag") return {"#F8CECC", "#B85450", "#F8CECC", Shape::Hexagon, false};
            if (n.variant == "kafka") return {"#E8DEF8", "#7E57C2", "#E8DEF8", Shape::Parallelogram, false};
            if (n.variant == "s3") return {"#D5F0EC", "#2D8C7A", "#D5F0EC", Shape::Document, false};
            if (n.variant == "system") return {"#F5F5F5", "#666666", "#F5F5F5", Shape::Rounded, true};
            return {"#F5F5F5", "#666666", "#F5F5F5", Shape::Document, false};
        case NodeKind::Dataset: return {"#FFF2CC", "#D6B656", "#FFF2CC", Shape::Parallelogram, false};
        case NodeKind::Query: return {"#FFFFFF", "#999999", "#FFFFFF", Shape::Note, false};
        case NodeKind::Pipeline: return {"#E6E6E6", "#666666", "#E6E6E6", Shape::Rounded, false};
    }
    return {"#DAE8FC", "#6C8EBF", "#DAE8FC", Shape::Rounded, false};
}

EdgeLook edgeLook(EdgeKind k) {
    switch (k) {
        case EdgeKind::Dependency: return {"#4D4D4D", false, 1.0};
        case EdgeKind::Lineage: return {"#6C8EBF", false, 1.5};
        case EdgeKind::CrossDag: return {"#B85450", true, 1.5};
        case EdgeKind::TaskRead: return {"#9673A6", true, 1.0};
        case EdgeKind::TaskWrite: return {"#D79B00", true, 1.0};
        case EdgeKind::Dataset: return {"#B09500", true, 1.0};
    }
    return {"#4D4D4D", false, 1.0};
}

std::string renderDrawio(const std::vector<Graph>& pages, const RenderOptions& opt) {
    std::ostringstream out;
    out << "<mxfile host=\"" << xmlEscape(opt.generator) << "\" agent=\"" << xmlEscape(opt.generator)
        << "\" type=\"device\">\n";
    int no = 1;
    for (const auto& g : pages) {
        PageRender pr(g, opt, no);
        pr.render();
        out << "  <diagram id=\"page-" << no << "\" name=\"" << xmlEscape(g.name) << "\">\n" << pr.out.str()
            << "  </diagram>\n";
        ++no;
    }
    out << "</mxfile>\n";
    return out.str();
}

std::string renderMermaid(const std::vector<Graph>& pages, const RenderOptions& opt) {
    std::ostringstream out;
    for (const auto& g : pages) {
        out << "%% " << g.name << "\n";
        out << "flowchart " << (opt.leftToRight ? "LR" : "TB") << "\n";
        const auto& nodes = g.nodes();
        std::unordered_map<std::string, size_t> index;
        for (size_t i = 0; i < nodes.size(); ++i) index[nodes[i].id] = i;
        std::map<std::string, std::vector<size_t>> children;
        for (size_t i = 0; i < nodes.size(); ++i) children[index.count(nodes[i].parent) ? nodes[i].parent : ""].push_back(i);
        std::function<void(const std::string&, int)> emit = [&](const std::string& parent, int indent) {
            std::string pad(static_cast<size_t>(indent) * 2, ' ');
            for (size_t i : children[parent]) {
                const Node& n = nodes[i];
                std::string label = mermaidText(n.label);
                if (!n.subtitle.empty()) label += "<br><small>" + mermaidText(n.subtitle) + "</small>";
                if (isContainer(n.kind)) {
                    out << pad << "subgraph " << mermaidId(i) << "[\"" << label << "\"]\n";
                    emit(n.id, indent + 1);
                    out << pad << "end\n";
                    continue;
                }
                out << pad << mermaidId(i);
                switch (n.kind) {
                    case NodeKind::Table: out << "[(\"" << label << "\")]"; break;
                    case NodeKind::View: out << "([\"" << label << "\"])"; break;
                    case NodeKind::Dataset: out << "[/\"" << label << "\"/]"; break;
                    case NodeKind::External:
                        if (n.variant == "kafka") out << "[/\"" << label << "\"/]";
                        else out << "{{\"" << label << "\"}}";
                        break;
                    case NodeKind::Pipeline: out << "[[\"" << label << "\"]]"; break;
                    case NodeKind::Query: out << ">\"" << label << "\"]"; break;
                    default: out << "[\"" << label << "\"]";
                }
                out << "\n";
            }
        };
        emit("", 1);
        for (const auto& e : g.edges()) {
            auto a = index.find(e.from), b = index.find(e.to);
            if (a == index.end() || b == index.end()) continue;
            bool dashed = e.kind != EdgeKind::Dependency && e.kind != EdgeKind::Lineage;
            out << "  " << mermaidId(a->second) << (dashed ? " -.-> " : " --> ") << mermaidId(b->second) << "\n";
        }
        out << "\n";
    }
    return out.str();
}

std::string renderJson(const std::vector<Graph>& pages) {
    std::ostringstream out;
    out << "{\n  \"pages\": [";
    bool firstPage = true;
    for (const auto& g : pages) {
        out << (firstPage ? "\n" : ",\n") << "    {\n      \"name\": \"" << jsonEscape(g.name) << "\",\n      \"nodes\": [";
        firstPage = false;
        bool first = true;
        for (const auto& n : g.nodes()) {
            out << (first ? "\n" : ",\n") << "        {\"id\": \"" << jsonEscape(n.id) << "\", \"label\": \""
                << jsonEscape(n.label) << "\", \"kind\": \"" << kindName(n.kind) << "\", \"variant\": \""
                << jsonEscape(n.variant) << "\", \"parent\": \"" << jsonEscape(n.parent) << "\", \"subtitle\": \""
                << jsonEscape(n.subtitle) << "\", \"files\": [";
            for (size_t i = 0; i < n.files.size(); ++i) out << (i ? ", " : "") << "\"" << jsonEscape(n.files[i]) << "\"";
            out << "]}";
            first = false;
        }
        out << "\n      ],\n      \"edges\": [";
        first = true;
        for (const auto& e : g.edges()) {
            out << (first ? "\n" : ",\n") << "        {\"from\": \"" << jsonEscape(e.from) << "\", \"to\": \""
                << jsonEscape(e.to) << "\", \"kind\": \"" << edgeKindName(e.kind) << "\", \"label\": \""
                << jsonEscape(e.label) << "\"}";
            first = false;
        }
        out << "\n      ]\n    }";
    }
    out << "\n  ]\n}\n";
    return out.str();
}

}  // namespace d2d
