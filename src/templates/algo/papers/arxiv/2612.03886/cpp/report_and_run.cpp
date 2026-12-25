// Report-and-Run (R&R), based on arXiv:2612.03886.
//
// This is the paper's core algorithm for non-negative edge weights. It uses
// distance/hop pairs to make zero-weight edges strictly progress, per-source
// settled lists and candidate stacks, and incoming-edge notifications.
// Johnson reweighting and the degree-reduction preprocessing for the paper's
// arbitrary-weight/general-degree theorem are intentionally outside this file.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace report_and_run {

struct Edge {
    int from;
    int to;
    double weight;
};

struct Distance {
    double value;
    std::size_t hops;
};

struct Result {
    bool ok;
    std::string error;
    std::vector<std::vector<double>> distance;
};

struct Candidate {
    Distance distance;
    int vertex;
};

static bool less_distance(const Distance& a, const Distance& b) {
    return a.value < b.value || (a.value == b.value && a.hops < b.hops);
}

static bool less_candidate(const Candidate& a, const Candidate& b) {
    if (less_distance(a.distance, b.distance)) return true;
    if (less_distance(b.distance, a.distance)) return false;
    return a.vertex < b.vertex;
}

Result solve(int n, const std::vector<Edge>& edges) {
    if (n < 0) return {false, "vertex count must be non-negative", {}};

    const double inf = std::numeric_limits<double>::infinity();
    const std::size_t no_hops = std::numeric_limits<std::size_t>::max();
    std::vector<std::vector<int>> outgoing(static_cast<std::size_t>(n));
    std::vector<std::vector<int>> incoming(static_cast<std::size_t>(n));
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const Edge& e = edges[i];
        if (e.from < 0 || e.from >= n || e.to < 0 || e.to >= n)
            return {false, "edge endpoint is outside [0, n)", {}};
        if (!std::isfinite(e.weight) || e.weight < 0.0)
            return {false, "this core implementation requires finite non-negative weights", {}};
        outgoing[static_cast<std::size_t>(e.from)].push_back(static_cast<int>(i));
        incoming[static_cast<std::size_t>(e.to)].push_back(static_cast<int>(i));
    }

    std::vector<std::vector<Distance>> d(
        static_cast<std::size_t>(n),
        std::vector<Distance>(static_cast<std::size_t>(n), {inf, no_hops}));
    std::vector<std::vector<unsigned char>> settled(
        static_cast<std::size_t>(n),
        std::vector<unsigned char>(static_cast<std::size_t>(n), 0));
    std::vector<std::vector<int>> settled_list(static_cast<std::size_t>(n));
    std::vector<std::vector<Candidate>> candidates(static_cast<std::size_t>(n));
    std::vector<std::size_t> edge_ptr(edges.size(), 0);

    auto settle = [&](int source, int vertex) {
        if (settled[static_cast<std::size_t>(source)][static_cast<std::size_t>(vertex)])
            return;
        settled[static_cast<std::size_t>(source)][static_cast<std::size_t>(vertex)] = 1;
        settled_list[static_cast<std::size_t>(source)].push_back(vertex);
        const Distance base = d[static_cast<std::size_t>(source)][static_cast<std::size_t>(vertex)];
        for (int edge_id : outgoing[static_cast<std::size_t>(vertex)]) {
            const Edge& e = edges[static_cast<std::size_t>(edge_id)];
            const Distance next{base.value + e.weight, base.hops + 1};
            Distance& old = d[static_cast<std::size_t>(source)][static_cast<std::size_t>(e.to)];
            if (less_distance(next, old)) old = next;
        }
        auto& stack = candidates[static_cast<std::size_t>(source)];
        while (!stack.empty() &&
               settled[static_cast<std::size_t>(source)]
                      [static_cast<std::size_t>(stack.back().vertex)])
            stack.pop_back();
    };

    auto offer = [&](std::vector<int>& work, int source, int vertex) {
        const Candidate next{
            d[static_cast<std::size_t>(source)][static_cast<std::size_t>(vertex)], vertex};
        // The paper treats an empty stack top as infinity; an infinite key
        // therefore never becomes a candidate.
        if (!std::isfinite(next.distance.value)) return;
        auto& stack = candidates[static_cast<std::size_t>(source)];
        if (stack.empty() || less_candidate(next, stack.back())) {
            stack.push_back(next);
            work.push_back(source);
        }
    };

    for (int s = 0; s < n; ++s) {
        d[static_cast<std::size_t>(s)][static_cast<std::size_t>(s)] = {0.0, 0};
        settle(s, s);
    }

    for (int round = 1; round < n; ++round) {
        std::vector<int> work;
        work.reserve(static_cast<std::size_t>(n));
        for (int u = 0; u < n; ++u) work.push_back(u);

        while (!work.empty()) {
            const int u = work.back();
            work.pop_back();
            for (int edge_id : incoming[static_cast<std::size_t>(u)]) {
                const Edge& e = edges[static_cast<std::size_t>(edge_id)];
                std::size_t& p = edge_ptr[static_cast<std::size_t>(edge_id)];
                const auto& list = settled_list[static_cast<std::size_t>(u)];
                while (p < list.size() &&
                       settled[static_cast<std::size_t>(e.from)]
                              [static_cast<std::size_t>(list[p])])
                    ++p;
                if (p < list.size()) {
                    offer(work, e.from, list[p]);
                } else {
                    const auto& stack = candidates[static_cast<std::size_t>(u)];
                    if (!stack.empty()) offer(work, e.from, stack.back().vertex);
                }
            }
        }

        for (int s = 0; s < n; ++s) {
            auto& stack = candidates[static_cast<std::size_t>(s)];
            while (!stack.empty() &&
                   settled[static_cast<std::size_t>(s)]
                          [static_cast<std::size_t>(stack.back().vertex)])
                stack.pop_back();
            if (!stack.empty()) settle(s, stack.back().vertex);
        }
    }

    std::vector<std::vector<double>> answer(
        static_cast<std::size_t>(n), std::vector<double>(static_cast<std::size_t>(n), inf));
    for (int s = 0; s < n; ++s)
        for (int v = 0; v < n; ++v)
            answer[static_cast<std::size_t>(s)][static_cast<std::size_t>(v)] =
                d[static_cast<std::size_t>(s)][static_cast<std::size_t>(v)].value;
    return {true, {}, std::move(answer)};
}

}  // namespace report_and_run

// Input: n m, followed by m directed edges (from to weight), all zero-based.
// Output: an n-by-n distance matrix; unreachable pairs are printed as INF.
int main() {
    int n = 0;
    std::size_t m = 0;
    if (!(std::cin >> n >> m)) {
        std::cerr << "usage: report_and_run < input.txt\n";
        return 2;
    }
    std::vector<report_and_run::Edge> edges;
    edges.reserve(m);
    for (std::size_t i = 0; i < m; ++i) {
        report_and_run::Edge e{};
        if (!(std::cin >> e.from >> e.to >> e.weight)) {
            std::cerr << "invalid edge at index " << i << '\n';
            return 2;
        }
        edges.push_back(e);
    }

    const report_and_run::Result result = report_and_run::solve(n, edges);
    if (!result.ok) {
        std::cerr << result.error << '\n';
        return 1;
    }
    for (const auto& row : result.distance) {
        for (std::size_t j = 0; j < row.size(); ++j) {
            if (j) std::cout << ' ';
            if (std::isinf(row[j])) std::cout << "INF";
            else std::cout << std::setprecision(17) << row[j];
        }
        std::cout << '\n';
    }
    return 0;
}
