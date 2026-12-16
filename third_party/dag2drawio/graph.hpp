// SPDX-License-Identifier: MIT
#pragma once

#include <deque>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace d2d {

enum class NodeKind {
    Task,       // a task / operator / op inside a DAG
    Dag,        // container: a DAG, flow or job
    Group,      // container: a task group
    Schema,     // container: a SQL schema or file
    Table,      // SQL table
    View,       // SQL view
    External,   // file, stage, URL or DAG that was not found
    Dataset,    // Airflow dataset / asset
    Query,      // a SELECT that does not write anywhere
    Pipeline    // a whole DAG as one block (data flow page)
};

enum class EdgeKind {
    Dependency,  // task -> task
    Lineage,     // table -> table
    CrossDag,    // DAG -> DAG (sensors, triggers)
    TaskRead,    // table -> task
    TaskWrite,   // task -> table
    Dataset      // dataset <-> task / DAG
};

bool isContainer(NodeKind k);
const char* kindName(NodeKind k);
const char* edgeKindName(EdgeKind k);

struct Node {
    std::string id;
    std::string label;
    std::string subtitle;
    NodeKind kind = NodeKind::Task;
    std::string variant;  // style hint: python, sensor, sql, source, final, temp, kafka, s3 ...
    std::string parent;   // id of the container node, empty for top level
    std::string tooltip;
    std::vector<std::string> files;  // "path:line" where the node is defined
};

struct Edge {
    std::string from;
    std::string to;
    EdgeKind kind = EdgeKind::Dependency;
    std::string label;
    std::string tooltip;
};

// A directed graph with container nodes. Node references stay valid after adding nodes.
class Graph {
public:
    std::string name;

    // Returns the node with this id. Creates it if it does not exist.
    Node& addNode(const std::string& id, NodeKind kind, const std::string& label);
    Node* find(const std::string& id);
    const Node* find(const std::string& id) const;
    bool has(const std::string& id) const { return index_.count(id) != 0; }

    // Adds an edge once. Returns false if the same edge already exists or it is a self loop.
    bool addEdge(const std::string& from, const std::string& to, EdgeKind kind, const std::string& label = {},
                 const std::string& tooltip = {});

    const std::deque<Node>& nodes() const { return nodes_; }
    std::deque<Node>& nodes() { return nodes_; }
    const std::vector<Edge>& edges() const { return edges_; }
    std::vector<Edge>& edges() { return edges_; }
    bool empty() const { return nodes_.empty(); }

    // Adds `file` to the node's file list once.
    static void addFile(Node& n, const std::string& file);

private:
    std::deque<Node> nodes_;
    std::vector<Edge> edges_;
    std::unordered_map<std::string, size_t> index_;
    std::map<std::tuple<std::string, std::string, int>, size_t> edgeIndex_;
};

}  // namespace d2d
