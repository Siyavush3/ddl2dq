// SPDX-License-Identifier: MIT
#include "graph.hpp"

#include <algorithm>

namespace d2d {

bool isContainer(NodeKind k) { return k == NodeKind::Dag || k == NodeKind::Group || k == NodeKind::Schema; }

const char* kindName(NodeKind k) {
    switch (k) {
        case NodeKind::Task: return "task";
        case NodeKind::Dag: return "dag";
        case NodeKind::Group: return "group";
        case NodeKind::Schema: return "schema";
        case NodeKind::Table: return "table";
        case NodeKind::View: return "view";
        case NodeKind::External: return "external";
        case NodeKind::Dataset: return "dataset";
        case NodeKind::Query: return "query";
        case NodeKind::Pipeline: return "pipeline";
    }
    return "node";
}

const char* edgeKindName(EdgeKind k) {
    switch (k) {
        case EdgeKind::Dependency: return "dependency";
        case EdgeKind::Lineage: return "lineage";
        case EdgeKind::CrossDag: return "cross_dag";
        case EdgeKind::TaskRead: return "task_read";
        case EdgeKind::TaskWrite: return "task_write";
        case EdgeKind::Dataset: return "dataset";
    }
    return "edge";
}

Node& Graph::addNode(const std::string& id, NodeKind kind, const std::string& label) {
    auto it = index_.find(id);
    if (it != index_.end()) return nodes_[it->second];
    Node n;
    n.id = id;
    n.kind = kind;
    n.label = label;
    nodes_.push_back(std::move(n));
    index_[id] = nodes_.size() - 1;
    return nodes_.back();
}

Node* Graph::find(const std::string& id) {
    auto it = index_.find(id);
    return it == index_.end() ? nullptr : &nodes_[it->second];
}

const Node* Graph::find(const std::string& id) const {
    auto it = index_.find(id);
    return it == index_.end() ? nullptr : &nodes_[it->second];
}

bool Graph::addEdge(const std::string& from, const std::string& to, EdgeKind kind, const std::string& label,
                    const std::string& tooltip) {
    if (from == to) return false;
    auto key = std::make_tuple(from, to, static_cast<int>(kind));
    auto it = edgeIndex_.find(key);
    if (it != edgeIndex_.end()) {
        // Merge labels and tooltips of duplicate edges.
        Edge& e = edges_[it->second];
        if (!label.empty() && e.label.find(label) == std::string::npos) {
            e.label = e.label.empty() ? label : e.label + ", " + label;
        }
        if (!tooltip.empty() && e.tooltip.find(tooltip) == std::string::npos) {
            e.tooltip = e.tooltip.empty() ? tooltip : e.tooltip + "\n" + tooltip;
        }
        return false;
    }
    edgeIndex_[key] = edges_.size();
    edges_.push_back(Edge{from, to, kind, label, tooltip});
    return true;
}

void Graph::addFile(Node& n, const std::string& file) {
    if (file.empty()) return;
    if (std::find(n.files.begin(), n.files.end(), file) == n.files.end()) n.files.push_back(file);
}

}  // namespace d2d
