// nx_scc.hpp — 強連結成分 (Tarjan)。同じ ring = 同じ annulus
// (互いに到達できる、同時に入れ替え可能なまとまり)。
// nx_tplcpp.cpp の未使用の複製を、ここへ移して共用する (アルゴリズムは同一)。
#ifndef NX_SCC_HPP
#define NX_SCC_HPP

#include <algorithm>
#include <utility>
#include <vector>

/* Tarjan SCC。同じ ring = 同じ annulus (同時に入れ替え可能なまとまり)。
   再帰は使わない (深さが頂点数に伸びる鎖でスタックが尽きる)。
   枠 fr は (頂点, 次に見る辺)。訪れる順番と ring の番号は再帰版と同じ。 */
inline void nx_scc(const std::vector<std::vector<int>> &adj,
                   std::vector<int> &ring, int &nring) {
    int n = (int)adj.size();
    std::vector<int> idx(n, -1), low(n, 0), st;
    std::vector<char> on(n, 0);
    ring.assign(n, -1);
    nring = 0;
    int counter = 0;

    std::vector<std::pair<int, size_t>> fr;
    for (int s = 0; s < n; s++) {
        if (idx[s] >= 0) continue;
        idx[s] = low[s] = counter++;
        st.push_back(s); on[s] = 1;
        fr.push_back({s, 0});
        while (!fr.empty()) {
            const int v = fr.back().first;
            if (fr.back().second < adj[v].size()) {
                const int w = adj[v][fr.back().second++];
                if (idx[w] < 0) {
                    idx[w] = low[w] = counter++;
                    st.push_back(w); on[w] = 1;
                    fr.push_back({w, 0});
                } else if (on[w]) {
                    low[v] = std::min(low[v], idx[w]);
                }
                continue;
            }
            fr.pop_back();
            if (!fr.empty()) {
                const int p = fr.back().first;
                low[p] = std::min(low[p], low[v]);
            }
            if (low[v] == idx[v]) {
                while (true) {
                    const int w = st.back(); st.pop_back(); on[w] = 0;
                    ring[w] = nring;
                    if (w == v) break;
                }
                nring++;
            }
        }
    }
}

#endif
