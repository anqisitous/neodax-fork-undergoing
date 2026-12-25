// kotoba_ring.hpp — 検索 (webfetch) が作るつながり (隣り合う語の対) に annulus を当てる。
//
// 語を回路の 1 つとみなし、語 a→b のつながりを「a が b につながる」矢印にする。
// 矢印を辿って互いに行き来できる語の集まりが ring (annulus。強連結成分)。
// 同じ ring の語は、ひとまとまりの概念として一緒に書かれるべき塊になる。
// 計算は src/integration/plan/nx_ring.hpp の rings() をそのまま使う (二重実装はしない)。
#ifndef KOTOBA_RING_HPP
#define KOTOBA_RING_HPP

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "nx_ring.hpp"

namespace kotoba_ring {

struct Rings {
    std::map<std::string, int> ring_of;   /* 語 → ring 番号 */
    std::map<int, int> size_of;           /* ring 番号 → 語の数 */
    int count = 0;                        /* ring の数 */
};

/* pairs は (a, b) = 「a の次に b」。フィルタ済みのものを渡す。
   語が上限 (1 モジュール 65536 語) を超えるときは空の結果を返す。 */
inline Rings compute(const std::vector<std::pair<std::string, std::string>> &pairs) {
    Rings r;
    std::map<std::string, int> idx;
    std::vector<std::string> names;
    auto id_of = [&](const std::string &w) {
        auto it = idx.find(w);
        if (it != idx.end()) return it->second;
        const int k = (int)names.size();
        idx[w] = k;
        names.push_back(w);
        return k;
    };
    for (const auto &p : pairs) { id_of(p.first); id_of(p.second); }
    if (names.size() > (size_t)nx_ring::kMaxLocal + 1) return r;

    nx_ring::Graph g;
    const uint32_t mod = (uint32_t)nx_ring::add_module(g);
    for (size_t i = 0; i < names.size(); i++) nx_ring::add_node(g, mod, 0, 0);
    for (const auto &p : pairs) {
        const int a = idx[p.first], b = idx[p.second];
        if (a == b) continue;
        nx_ring::add_edge(g, nx_ring::make_id(mod, (uint32_t)a), nx_ring::make_id(mod, (uint32_t)b),
                          nx_ring_meta::EdgeKind::Converges);
    }
    std::vector<int> ring;
    r.count = nx_ring::rings(g, ring);
    for (size_t i = 0; i < names.size(); i++) {
        r.ring_of[names[i]] = ring[i];
        r.size_of[ring[i]]++;
    }
    return r;
}

}  // namespace kotoba_ring
#endif
