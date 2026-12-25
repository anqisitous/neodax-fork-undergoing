// nx_scc.hpp — 強連結成分 (Tarjan)。同じ ring = 同じ annulus
// (互いに到達できる、同時に入れ替え可能なまとまり)。
// nx_tplcpp.cpp の未使用の複製を、ここへ移して共用する (アルゴリズムは同一)。
#ifndef NX_SCC_HPP
#define NX_SCC_HPP

#include <algorithm>
#include <functional>
#include <vector>

/* Tarjan SCC。同じ ring = 同じ annulus (同時に入れ替え可能なまとまり)。 */
inline void nx_scc(const std::vector<std::vector<int>> &adj,
                   std::vector<int> &ring, int &nring) {
    int n = (int)adj.size();
    std::vector<int> idx(n, -1), low(n, 0), st;
    std::vector<char> on(n, 0);
    ring.assign(n, -1);
    nring = 0;
    int counter = 0;

    std::function<void(int)> dfs = [&](int v) {
        idx[v] = low[v] = counter++;
        st.push_back(v); on[v] = 1;
        for (int w : adj[v]) {
            if (idx[w] < 0) { dfs(w); low[v] = std::min(low[v], low[w]); }
            else if (on[w]) low[v] = std::min(low[v], idx[w]);
        }
        if (low[v] == idx[v]) {
            while (true) {
                int w = st.back(); st.pop_back(); on[w] = 0;
                ring[w] = nring;
                if (w == v) break;
            }
            nring++;
        }
    };
    for (int i = 0; i < n; i++) if (idx[i] < 0) dfs(i);
}

#endif
