// SPDX-License-Identifier: MIT
#pragma once

#include <string>
#include <unordered_map>

#include "graph.hpp"

namespace d2d {

struct Box {
    double x = 0, y = 0, w = 0, h = 0;
};

struct LayoutOptions {
    bool leftToRight = true;
    double nodeGap = 26;    // between nodes of one layer
    double layerGap = 70;   // between layers
    double padding = 18;    // inside containers
    double header = 34;     // container title height
    double componentGap = 50;
};

// Layered (Sugiyama style) layout of a graph with nested containers.
// Box coordinates are relative to the parent container (draw.io convention).
std::unordered_map<std::string, Box> layoutGraph(const Graph& g, const LayoutOptions& opt);

// Estimated size of a leaf node, also used by the renderer.
Box nodeSize(const Node& n);

// Height of the title bar of a container node.
double containerHeader(const Node& n, const LayoutOptions& opt);

}  // namespace d2d
