// SPDX-License-Identifier: MIT
#include "layout.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <numeric>
#include <vector>

#include "util.hpp"

namespace d2d {

double containerHeader(const Node& n, const LayoutOptions& opt) {
    return opt.header + (n.subtitle.empty() ? 0 : 14);
}

Box nodeSize(const Node& n) {
    if (n.kind == NodeKind::Pipeline) {
        // A whole DAG: bold name, then the description and a summary, wrapped.
        std::vector<std::string> sub = split(n.subtitle, '\n');
        double labelLen = static_cast<double>(utf8Length(n.label));
        double longest = 0;
        for (auto& l : sub) longest = std::max(longest, static_cast<double>(utf8Length(l)));
        double w = std::clamp(std::max(labelLen * 8.0, std::min(longest * 6.0, 300.0)) + 34, 200.0, 320.0);
        double inner = w - 26;
        double lines = std::max(1.0, std::ceil(labelLen * 8.0 / inner));
        double subLines = 0;
        for (auto& l : sub) subLines += std::max(1.0, std::ceil(static_cast<double>(utf8Length(l)) * 6.0 / inner));
        Box b;
        b.w = std::round(w);
        b.h = std::round(std::max(56.0, 24 + 17 * lines + 14 * subLines));
        return b;
    }
    const double charW = 7.0;
    double labelLen = static_cast<double>(utf8Length(n.label));
    double subLen = static_cast<double>(utf8Length(n.subtitle));
    double minW = 120, maxW = 260;
    if (n.kind == NodeKind::Table || n.kind == NodeKind::View) minW = 130;
    double w = std::max(labelLen * charW, subLen * 6.0) + 30;
    w = std::clamp(w, minW, maxW);
    double inner = w - 26;
    double lines = std::max(1.0, std::ceil(labelLen * charW / inner));
    double h = 20 + 16 * lines + (n.subtitle.empty() ? 0 : 14);
    h = std::max(h, 42.0);
    if (n.kind == NodeKind::Table || n.kind == NodeKind::View) h += 14;
    if (n.kind == NodeKind::Dataset || n.kind == NodeKind::External) w += 20;
    if (n.kind == NodeKind::Query) h += 6;
    Box b;
    b.w = std::round(w);
    b.h = std::round(h);
    return b;
}

namespace {

struct Fenwick {
    std::vector<int> t;
    explicit Fenwick(size_t n) : t(n + 1, 0) {}
    void add(size_t i) {
        for (++i; i < t.size(); i += i & (~i + 1)) ++t[i];
    }
    int sum(size_t i) const {  // sum of [0, i)
        int s = 0;
        for (; i > 0; i -= i & (~i + 1)) s += t[i];
        return s;
    }
};

// Layered layout of one connected component.
void layeredLayout(int n, const std::vector<std::pair<int, int>>& inEdges, const std::vector<double>& msz,
                   const std::vector<double>& csz, const LayoutOptions& opt, std::vector<double>& mposOut,
                   std::vector<double>& cposOut, double& extMain, double& extCross) {
    // 1. Break cycles with a DFS.
    std::vector<std::vector<int>> out(n);
    for (auto& e : inEdges) {
        if (e.first != e.second) out[e.first].push_back(e.second);
    }
    for (auto& o : out) {
        std::sort(o.begin(), o.end());
        o.erase(std::unique(o.begin(), o.end()), o.end());
    }
    std::vector<int> state(n, 0);
    std::vector<std::pair<int, int>> dagEdges;
    for (int s = 0; s < n; ++s) {
        if (state[s]) continue;
        std::vector<std::pair<int, size_t>> stack{{s, 0}};
        state[s] = 1;
        while (!stack.empty()) {
            auto& top = stack.back();
            int u = top.first;
            if (top.second < out[u].size()) {
                int v = out[u][top.second++];
                if (state[v] == 1) {
                    dagEdges.emplace_back(v, u);  // back edge: reverse it
                } else {
                    dagEdges.emplace_back(u, v);
                    if (state[v] == 0) {
                        state[v] = 1;
                        stack.emplace_back(v, 0);
                    }
                }
            } else {
                state[u] = 2;
                stack.pop_back();
            }
        }
    }
    std::sort(dagEdges.begin(), dagEdges.end());
    dagEdges.erase(std::unique(dagEdges.begin(), dagEdges.end()), dagEdges.end());

    // 2. Longest path layering.
    std::vector<std::vector<int>> succ(n), pred(n);
    for (auto& e : dagEdges) {
        succ[e.first].push_back(e.second);
        pred[e.second].push_back(e.first);
    }
    std::vector<int> indeg(n), topo;
    topo.reserve(n);
    for (int v = 0; v < n; ++v) indeg[v] = static_cast<int>(pred[v].size());
    for (int v = 0; v < n; ++v) {
        if (!indeg[v]) topo.push_back(v);
    }
    for (size_t i = 0; i < topo.size(); ++i) {
        for (int w : succ[topo[i]]) {
            if (--indeg[w] == 0) topo.push_back(w);
        }
    }
    std::vector<int> layer(n, 0);
    for (int v : topo) {
        for (int w : succ[v]) layer[w] = std::max(layer[w], layer[v] + 1);
    }
    for (auto it = topo.rbegin(); it != topo.rend(); ++it) {
        int v = *it;
        if (pred[v].empty() && !succ[v].empty()) {
            int m = INT_MAX;
            for (int w : succ[v]) m = std::min(m, layer[w]);
            layer[v] = m - 1;
        }
    }

    // 3. Dummy nodes for long edges.
    std::vector<int> lay = layer;
    std::vector<double> ms(msz.begin(), msz.begin() + n), cs(csz.begin(), csz.begin() + n);
    std::vector<bool> dummy(n, false);
    std::vector<std::pair<int, int>> segs;
    for (auto& e : dagEdges) {
        int u = e.first, v = e.second;
        int span = lay[v] - lay[u];
        int prev = u;
        for (int k = 1; k < span; ++k) {
            int d = static_cast<int>(lay.size());
            lay.push_back(lay[u] + k);
            ms.push_back(0);
            cs.push_back(8);
            dummy.push_back(true);
            segs.emplace_back(prev, d);
            prev = d;
        }
        segs.emplace_back(prev, v);
    }
    const int N = static_cast<int>(lay.size());
    int L = 0;
    for (int v = 0; v < N; ++v) L = std::max(L, lay[v] + 1);
    std::vector<std::vector<int>> layers(L);
    for (int v = 0; v < N; ++v) layers[lay[v]].push_back(v);
    std::vector<std::vector<int>> up(N), down(N);
    for (auto& s : segs) {
        down[s.first].push_back(s.second);
        up[s.second].push_back(s.first);
    }

    // 4. Crossing reduction with barycenters.
    std::vector<double> pos(N, 0);
    auto renumber = [&]() {
        for (auto& l : layers) {
            for (size_t i = 0; i < l.size(); ++i) pos[l[i]] = static_cast<double>(i);
        }
    };
    // Initial order: DFS from sources keeps chains together.
    {
        std::vector<int> order(N, -1);
        int counter = 0;
        std::vector<int> stack;
        for (int s = 0; s < N; ++s) {
            if (!up[s].empty() || order[s] >= 0) continue;
            stack.push_back(s);
            while (!stack.empty()) {
                int v = stack.back();
                stack.pop_back();
                if (order[v] >= 0) continue;
                order[v] = counter++;
                for (auto it = down[v].rbegin(); it != down[v].rend(); ++it) {
                    if (order[*it] < 0) stack.push_back(*it);
                }
            }
        }
        for (int v = 0; v < N; ++v) {
            if (order[v] < 0) order[v] = counter++;
        }
        for (auto& l : layers) {
            std::sort(l.begin(), l.end(), [&](int a, int b) { return order[a] < order[b]; });
        }
    }
    renumber();

    auto crossings = [&]() {
        long total = 0;
        for (int l = 0; l + 1 < L; ++l) {
            std::vector<std::pair<int, int>> es;
            for (int u : layers[l]) {
                for (int v : down[u]) es.emplace_back(static_cast<int>(pos[u]), static_cast<int>(pos[v]));
            }
            std::sort(es.begin(), es.end());
            Fenwick fw(layers[l + 1].size() + 1);
            for (size_t i = 0; i < es.size(); ++i) {
                size_t p = static_cast<size_t>(es[i].second);
                total += static_cast<long>(i) - fw.sum(p + 1);
                fw.add(p);
            }
        }
        return total;
    };

    long best = crossings();
    std::vector<std::vector<int>> bestLayers = layers;
    for (int it = 0; it < 24 && best > 0; ++it) {
        bool downward = it % 2 == 0;
        auto sweepLayer = [&](int l, bool useUp) {
            auto& lv = layers[l];
            std::vector<std::pair<double, int>> keyed;
            keyed.reserve(lv.size());
            for (int v : lv) {
                const auto& nb = useUp ? up[v] : down[v];
                double b = pos[v];
                if (!nb.empty()) {
                    double s = 0;
                    for (int w : nb) s += pos[w];
                    b = s / static_cast<double>(nb.size());
                }
                keyed.emplace_back(b, v);
            }
            std::stable_sort(keyed.begin(), keyed.end(),
                             [](const auto& a, const auto& b) { return a.first < b.first; });
            for (size_t i = 0; i < keyed.size(); ++i) {
                lv[i] = keyed[i].second;
                pos[lv[i]] = static_cast<double>(i);
            }
        };
        if (downward) {
            for (int l = 1; l < L; ++l) sweepLayer(l, true);
        } else {
            for (int l = L - 2; l >= 0; --l) sweepLayer(l, false);
        }
        long c = crossings();
        if (c < best) {
            best = c;
            bestLayers = layers;
        }
    }
    layers = bestLayers;
    renumber();

    // 5. Coordinates.
    std::vector<double> layerMain(L, 0), layerOffset(L, 0);
    for (int l = 0; l < L; ++l) {
        for (int v : layers[l]) layerMain[l] = std::max(layerMain[l], ms[v]);
    }
    for (int l = 1; l < L; ++l) layerOffset[l] = layerOffset[l - 1] + layerMain[l - 1] + opt.layerGap;
    std::vector<double> mpos(N), cpos(N, 0);
    for (int v = 0; v < N; ++v) mpos[v] = layerOffset[lay[v]] + (layerMain[lay[v]] - ms[v]) / 2;

    auto gap = [&](int a, int b) { return (dummy[a] || dummy[b]) ? 10.0 : opt.nodeGap; };
    double maxExtent = 0;
    std::vector<double> extent(L, 0);
    for (int l = 0; l < L; ++l) {
        double c = 0;
        for (size_t i = 0; i < layers[l].size(); ++i) {
            int v = layers[l][i];
            if (i) c += gap(layers[l][i - 1], v);
            cpos[v] = c;
            c += cs[v];
        }
        extent[l] = c;
        maxExtent = std::max(maxExtent, c);
    }
    for (int l = 0; l < L; ++l) {
        double shift = (maxExtent - extent[l]) / 2;
        for (int v : layers[l]) cpos[v] += shift;
    }
    for (int iter = 0; iter < 10; ++iter) {
        bool downward = iter % 2 == 0;
        auto place = [&](int l) {
            auto& lv = layers[l];
            size_t k = lv.size();
            if (!k) return;
            std::vector<double> desired(k), F(k), B(k);
            for (size_t i = 0; i < k; ++i) {
                int v = lv[i];
                double sum = 0;
                int cnt = 0;
                auto addNb = [&](const std::vector<int>& nb) {
                    for (int w : nb) {
                        sum += cpos[w] + cs[w] / 2;
                        ++cnt;
                    }
                };
                if (iter >= 6) {
                    addNb(up[v]);
                    addNb(down[v]);
                } else {
                    addNb(downward ? up[v] : down[v]);
                }
                desired[i] = cnt ? sum / cnt - cs[v] / 2 : cpos[v];
            }
            F[0] = desired[0];
            for (size_t i = 1; i < k; ++i) {
                F[i] = std::max(desired[i], F[i - 1] + cs[lv[i - 1]] + gap(lv[i - 1], lv[i]));
            }
            B[k - 1] = desired[k - 1];
            for (size_t i = k - 1; i-- > 0;) {
                B[i] = std::min(desired[i], B[i + 1] - cs[lv[i]] - gap(lv[i], lv[i + 1]));
            }
            for (size_t i = 0; i < k; ++i) cpos[lv[i]] = (F[i] + B[i]) / 2;
        };
        if (downward) {
            for (int l = 1; l < L; ++l) place(l);
        } else {
            for (int l = L - 2; l >= 0; --l) place(l);
        }
    }
    double minC = 1e18, maxC = -1e18;
    for (int v = 0; v < N; ++v) {
        minC = std::min(minC, cpos[v]);
        maxC = std::max(maxC, cpos[v] + cs[v]);
    }
    if (N == 0) minC = maxC = 0;
    mposOut.assign(n, 0);
    cposOut.assign(n, 0);
    for (int v = 0; v < n; ++v) {
        mposOut[v] = std::round(mpos[v]);
        cposOut[v] = std::round(cpos[v] - minC);
    }
    extMain = L ? layerOffset[L - 1] + layerMain[L - 1] : 0;
    extCross = maxC - minC;
}

struct UnionFind {
    std::vector<int> p;
    explicit UnionFind(int n) : p(n) { std::iota(p.begin(), p.end(), 0); }
    int find(int x) {
        while (p[x] != x) x = p[x] = p[p[x]];
        return x;
    }
    void unite(int a, int b) { p[find(a)] = find(b); }
};

// Lays out the children of one container. Sizes (w,h) of children must be known.
// Returns the content size; child x/y are set relative to the content origin.
void layoutLevel(const std::vector<int>& children, const std::vector<std::pair<int, int>>& edges,
                 std::vector<Box>& boxes, const LayoutOptions& opt, double& contentW, double& contentH) {
    const int n = static_cast<int>(children.size());
    contentW = contentH = 0;
    if (!n) return;
    std::unordered_map<int, int> local;
    for (int i = 0; i < n; ++i) local[children[i]] = i;
    std::vector<std::pair<int, int>> le;
    UnionFind uf(n);
    std::vector<bool> connected(n, false);
    for (auto& e : edges) {
        auto a = local.find(e.first), b = local.find(e.second);
        if (a == local.end() || b == local.end() || a->second == b->second) continue;
        le.emplace_back(a->second, b->second);
        uf.unite(a->second, b->second);
        connected[a->second] = connected[b->second] = true;
    }
    const bool lr = opt.leftToRight;
    auto mainSize = [&](int i) { return lr ? boxes[children[i]].w : boxes[children[i]].h; };
    auto crossSize = [&](int i) { return lr ? boxes[children[i]].h : boxes[children[i]].w; };

    std::unordered_map<int, std::vector<int>> comps;
    std::vector<int> compOrder, isolated;
    for (int i = 0; i < n; ++i) {
        if (!connected[i]) {
            isolated.push_back(i);
            continue;
        }
        int r = uf.find(i);
        if (!comps.count(r)) compOrder.push_back(r);
        comps[r].push_back(i);
    }
    std::stable_sort(compOrder.begin(), compOrder.end(),
                     [&](int a, int b) { return comps[a].size() > comps[b].size(); });

    std::vector<double> mainPos(n, 0), crossPos(n, 0);
    double crossCursor = 0, maxMain = 0;
    for (int r : compOrder) {
        const auto& members = comps[r];
        std::unordered_map<int, int> idx;
        for (size_t k = 0; k < members.size(); ++k) idx[members[k]] = static_cast<int>(k);
        std::vector<std::pair<int, int>> ce;
        for (auto& e : le) {
            auto a = idx.find(e.first);
            if (a == idx.end()) continue;
            ce.emplace_back(a->second, idx[e.second]);
        }
        std::vector<double> ms, cs;
        for (int m : members) {
            ms.push_back(mainSize(m));
            cs.push_back(crossSize(m));
        }
        std::vector<double> mp, cp;
        double em = 0, ec = 0;
        layeredLayout(static_cast<int>(members.size()), ce, ms, cs, opt, mp, cp, em, ec);
        for (size_t k = 0; k < members.size(); ++k) {
            mainPos[members[k]] = mp[k];
            crossPos[members[k]] = cp[k] + crossCursor;
        }
        crossCursor += ec + opt.componentGap;
        maxMain = std::max(maxMain, em);
    }
    if (!isolated.empty()) {
        // Unconnected nodes go into lines along the cross axis (like parallel tasks),
        // several lines side by side when there are many.
        const size_t k = isolated.size();
        const size_t perLine = k <= 8 ? k : static_cast<size_t>(std::ceil(std::sqrt(static_cast<double>(k)) * 1.5));
        double mainCursor = 0, lineMain = 0, c = crossCursor, crossEnd = crossCursor;
        for (size_t j = 0; j < k; ++j) {
            int i = isolated[j];
            if (j > 0 && j % perLine == 0) {
                mainCursor += lineMain + opt.layerGap / 2;
                lineMain = 0;
                c = crossCursor;
            }
            mainPos[i] = mainCursor;
            crossPos[i] = c;
            c += crossSize(i) + opt.nodeGap;
            lineMain = std::max(lineMain, mainSize(i));
            crossEnd = std::max(crossEnd, c - opt.nodeGap);
        }
        maxMain = std::max(maxMain, mainCursor + lineMain);
        crossCursor = crossEnd + opt.componentGap;
    }
    double extCross = std::max(0.0, crossCursor - opt.componentGap);
    for (int i = 0; i < n; ++i) {
        Box& b = boxes[children[i]];
        b.x = lr ? mainPos[i] : crossPos[i];
        b.y = lr ? crossPos[i] : mainPos[i];
    }
    contentW = lr ? maxMain : extCross;
    contentH = lr ? extCross : maxMain;
}

}  // namespace

std::unordered_map<std::string, Box> layoutGraph(const Graph& g, const LayoutOptions& opt) {
    const auto& nodes = g.nodes();
    const int n = static_cast<int>(nodes.size());
    std::unordered_map<std::string, int> idx;
    for (int i = 0; i < n; ++i) idx[nodes[i].id] = i;
    std::vector<int> parent(n, -1), depth(n, 0);
    for (int i = 0; i < n; ++i) {
        auto it = idx.find(nodes[i].parent);
        if (!nodes[i].parent.empty() && it != idx.end() && it->second != i) parent[i] = it->second;
    }
    // Guard against parent cycles.
    for (int i = 0; i < n; ++i) {
        int d = 0, p = parent[i];
        while (p >= 0 && d <= n) {
            ++d;
            p = parent[p];
        }
        if (d > n) parent[i] = -1;
        depth[i] = std::min(d, n);
    }
    std::vector<std::vector<int>> children(n);
    std::vector<int> roots;
    for (int i = 0; i < n; ++i) {
        if (parent[i] >= 0) children[parent[i]].push_back(i);
        else roots.push_back(i);
    }
    // Lift edges to the level of the lowest common container.
    std::unordered_map<int, std::vector<std::pair<int, int>>> levelEdges;  // container (-1 root) -> edges
    for (const auto& e : g.edges()) {
        auto ia = idx.find(e.from), ib = idx.find(e.to);
        if (ia == idx.end() || ib == idx.end()) continue;
        int a = ia->second, b = ib->second;
        while (depth[a] > depth[b]) a = parent[a];
        while (depth[b] > depth[a]) b = parent[b];
        if (a == b) continue;
        while (parent[a] != parent[b]) {
            a = parent[a];
            b = parent[b];
        }
        levelEdges[parent[a]].emplace_back(a, b);
    }

    std::vector<Box> boxes(n);
    for (int i = 0; i < n; ++i) {
        if (!isContainer(nodes[i].kind)) boxes[i] = nodeSize(nodes[i]);
    }
    // Containers, deepest first.
    std::vector<int> order;
    for (int i = 0; i < n; ++i) {
        if (isContainer(nodes[i].kind)) order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) { return depth[a] > depth[b]; });
    for (int c : order) {
        double cw = 0, ch = 0;
        layoutLevel(children[c], levelEdges[c], boxes, opt, cw, ch);
        double header = containerHeader(nodes[c], opt);
        for (int ch_ : children[c]) {
            boxes[ch_].x += opt.padding;
            boxes[ch_].y += header + opt.padding;
        }
        double labelW = static_cast<double>(std::max(utf8Length(nodes[c].label) * 8, utf8Length(nodes[c].subtitle) * 7)) + 60;
        boxes[c].w = std::round(std::max({cw + 2 * opt.padding, labelW, 160.0}));
        boxes[c].h = std::round(children[c].empty() ? header + 40 : ch + header + 2 * opt.padding);
    }
    double rw = 0, rh = 0;
    layoutLevel(roots, levelEdges[-1], boxes, opt, rw, rh);

    std::unordered_map<std::string, Box> result;
    for (int i = 0; i < n; ++i) result[nodes[i].id] = boxes[i];
    return result;
}

}  // namespace d2d
