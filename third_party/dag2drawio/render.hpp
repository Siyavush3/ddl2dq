// SPDX-License-Identifier: MIT
#pragma once

#include <string>
#include <vector>

#include "graph.hpp"
#include "layout.hpp"

namespace d2d {

struct RenderOptions {
    bool leftToRight = true;
    bool legend = true;
    bool edgeLabels = false;
    std::string generator = "dag2drawio";
};

// Shapes and colors shared by the draw.io output and the GUI preview.
enum class Shape { Container, Rounded, Cylinder, View, Hexagon, Document, Parallelogram, Note };

struct NodeLook {
    const char* fill;    // shape fill, or title bar of a container
    const char* stroke;
    const char* body;    // inside of a container
    Shape shape;
    bool dashed;
};
NodeLook nodeLook(const Node& n);

struct EdgeLook {
    const char* color;
    bool dashed;
    double width;
};
EdgeLook edgeLook(EdgeKind k);

// draw.io / diagrams.net file with one diagram page per graph.
std::string renderDrawio(const std::vector<Graph>& pages, const RenderOptions& opt);
// Mermaid flowchart (one block per page, separated by comments).
std::string renderMermaid(const std::vector<Graph>& pages, const RenderOptions& opt);
// Machine readable graph.
std::string renderJson(const std::vector<Graph>& pages);

}  // namespace d2d
