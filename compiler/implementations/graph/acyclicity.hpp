#pragma once

#include "../../domain/tokens/token.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <queue>
#include <ranges>
#include <utility>
#include <vector>

namespace facio::compiler::implementations::graph {

struct Edge {
    std::uint32_t from;
    std::uint32_t to;
    domain::SourceSpan source;
};

struct Witness {
    std::vector<Edge> steps;
};

// Edges must refer to existing vertices. Each result is a path of real edges
// closing at its first vertex; there is one witness per cyclic SCC.
[[nodiscard]] inline std::vector<Witness> cycles(std::uint32_t vertex_count,
                                           const std::vector<Edge>& edges) {
    std::vector<std::vector<std::uint32_t>> forward(vertex_count), reverse(vertex_count);
    for (std::uint32_t index = 0; index < edges.size(); ++index) {
        forward[edges[index].from].push_back(index);
        reverse[edges[index].to].push_back(index);
    }

    std::vector<std::uint8_t> seen(vertex_count);
    std::vector<std::uint32_t> finish;
    finish.reserve(vertex_count);
    for (std::uint32_t root = 0; root < vertex_count; ++root) {
        if (seen[root]) continue;
        seen[root] = 1;
        std::vector<std::pair<std::uint32_t, std::size_t>> stack{{root, 0}};
        while (!stack.empty()) {
            auto& [vertex, next] = stack.back();
            if (next == forward[vertex].size()) {
                finish.push_back(vertex);
                stack.pop_back();
                continue;
            }
            const auto target = edges[forward[vertex][next++]].to;
            if (!seen[target]) {
                seen[target] = 1;
                stack.emplace_back(target, 0);
            }
        }
    }

    std::vector<std::uint32_t> component(vertex_count, vertex_count);
    std::vector<std::vector<std::uint32_t>> groups;
    for (const auto root : std::views::reverse(finish)) {
        if (component[root] != vertex_count) continue;
        const auto id = static_cast<std::uint32_t>(groups.size());
        groups.emplace_back();
        std::vector<std::uint32_t> stack{root};
        component[root] = id;
        while (!stack.empty()) {
            const auto vertex = stack.back();
            stack.pop_back();
            groups.back().push_back(vertex);
            for (const auto edge_id : reverse[vertex]) {
                const auto predecessor = edges[edge_id].from;
                if (component[predecessor] == vertex_count) {
                    component[predecessor] = id;
                    stack.push_back(predecessor);
                }
            }
        }
    }

    std::vector<std::uint32_t> first(groups.size(), static_cast<std::uint32_t>(edges.size()));
    for (std::uint32_t index = 0; index < edges.size(); ++index) {
        const auto id = component[edges[index].from];
        if (id == component[edges[index].to] && first[id] == edges.size() &&
            (groups[id].size() == 1 || edges[index].from != edges[index].to))
            first[id] = index;
    }
    std::vector<Witness> result;
    for (std::uint32_t id = 0; id < groups.size(); ++id) {
        const bool multi = groups[id].size() > 1;
        const auto first_edge = first[id];
        if (first_edge == edges.size()) continue;
        Witness witness{{edges[first_edge]}};
        if (multi) {
            const auto destination = edges[first_edge].from;
            const auto start = edges[first_edge].to;
            std::vector<std::uint32_t> parent(vertex_count,
                static_cast<std::uint32_t>(edges.size()));
            std::queue<std::uint32_t> pending;
            pending.push(start);
            parent[start] = first_edge;
            while (!pending.empty() && parent[destination] == edges.size()) {
                const auto vertex = pending.front();
                pending.pop();
                for (const auto edge_id : forward[vertex]) {
                    const auto target = edges[edge_id].to;
                    if (component[target] != id || parent[target] != edges.size()) continue;
                    parent[target] = edge_id;
                    pending.push(target);
                }
            }
            std::vector<Edge> tail;
            for (auto cursor = destination; cursor != start;) {
                const auto edge_id = parent[cursor];
                tail.push_back(edges[edge_id]);
                cursor = edges[edge_id].from;
            }
            std::ranges::reverse(tail);
            witness.steps.insert(witness.steps.end(), tail.begin(), tail.end());
        }
        result.push_back(std::move(witness));
    }
    return result;
}

} // namespace facio::compiler::implementations::graph
