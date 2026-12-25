// nx_ring.hpp — 回路をモジュールとして扱うバイナリのグラフ (annulus 構造を流用)。
//
// ID の空間 (32 ビット):
//   上位 16 ビット = モジュール番号 (追加のたびに単調増加。再利用しない)
//   下位 16 ビット = モジュール内の回路番号 (モジュールごとに 0 から)
//   既存の ID は付け直さない。モジュール内が 65536 を超えたら分割して新しい番号を振る。
//   モジュール番号が尽きたら追加は失敗 (黙って再利用しない)。
//
// バイナリ形式 (区切り文字なし。長さは各カウントで決まる。リトルエンディアン):
//   [モジュール数 u32]
//   モジュール × モジュール数 : [モジュール番号 u16][回路数 u32]
//                               回路 × 回路数 : [入力幅 u16][出力幅 u16][層 u8][種類 u8]
//   [接続数 u32]
//   接続 × 接続数 : [出力元 ID u32][入力先 ID u32][種類 u8][枝刈り u8]
// 層・種類・接続の種類の番号と名前は nx_ring_meta.hpp (既存 nx_tplcpp.hpp と同じ番号)。
// 型は持たない。接続できるかは、出力元の出力幅と入力先の入力幅が一致するかだけで決める。
//
// 接続の向き: kind が requires の接続 (from, to) は「from は to を前提にする」。
//   to が先に実行される (既存 nx_tplcpp.cpp と同じ向き)。
// annulus (強連結成分の ring) は nx_scc.hpp の Tarjan を使う。
#ifndef NX_RING_HPP
#define NX_RING_HPP

#include <algorithm>
#include <cstdint>
#include <map>
#include <vector>
#include "nx_scc.hpp"
#include "nx_ring_meta.hpp"

namespace nx_ring {

typedef uint32_t Id;
const uint32_t kMaxLocal = 0xFFFF;     /* モジュール内の回路番号の上限 */
const uint32_t kMaxModule = 0xFFFF;    /* モジュール番号の上限 */

inline Id make_id(uint32_t module, uint32_t local) { return (module << 16) | (local & 0xFFFF); }
inline uint32_t module_of(Id id) { return id >> 16; }
inline uint32_t local_of(Id id) { return id & 0xFFFF; }

struct Node {
    Id id;
    uint16_t in_w, out_w;
    uint8_t layer;   /* nx_ring_meta::Layer */
    uint8_t head;    /* nx_ring_meta::Head */
};
struct Edge {
    Id from, to;
    uint8_t kind;    /* nx_ring_meta::EdgeKind */
    uint8_t pruned;  /* 学習で枝刈り済みなら 1 */
};
struct Graph {
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    uint32_t next_module = 0;                  /* 次に振るモジュール番号 (単調増加) */
    std::map<uint32_t, uint32_t> next_local;   /* モジュールごとの次の回路番号 */
};

/* モジュールを 1 つ足す。番号を返す。尽きたら -1 (再利用しない) */
inline int add_module(Graph &g) {
    if (g.next_module > kMaxModule) return -1;
    return (int)g.next_module++;
}

/* 回路を 1 つ足す。モジュール内が上限を超えるなら -1 (分割して別モジュールにする) */
inline int add_node(Graph &g, uint32_t module, uint16_t in_w, uint16_t out_w,
                    nx_ring_meta::Layer layer = nx_ring_meta::Layer::Other,
                    nx_ring_meta::Head head = nx_ring_meta::Head::Step) {
    uint32_t &local = g.next_local[module];   /* 回路番号は 0 から連番 */
    if (local > kMaxLocal) return -1;
    const Id id = make_id(module, local++);
    g.nodes.push_back(Node{id, in_w, out_w, (uint8_t)layer, (uint8_t)head});
    return (int)id;
}

/* 接続を 1 つ足す (既定は requires・枝刈りなし) */
inline void add_edge(Graph &g, Id from, Id to,
                     nx_ring_meta::EdgeKind kind = nx_ring_meta::EdgeKind::Requires) {
    g.edges.push_back(Edge{from, to, (uint8_t)kind, 0});
}

inline int index_of(const Graph &g, Id id) {
    for (int i = 0; i < (int)g.nodes.size(); i++)
        if (g.nodes[i].id == id) return i;
    return -1;
}

inline std::vector<uint8_t> encode(const Graph &g) {
    std::vector<uint8_t> b;
    auto put8 = [&](uint32_t v) { b.push_back((uint8_t)(v & 0xFF)); };
    auto put16 = [&](uint32_t v) { put8(v & 0xFF); put8((v >> 8) & 0xFF); };
    auto put32 = [&](uint32_t v) { put16(v & 0xFFFF); put16(v >> 16); };

    /* モジュールごとに、回路を番号順に並べて書く */
    std::vector<Node> sorted = g.nodes;
    std::sort(sorted.begin(), sorted.end(), [](const Node &a, const Node &b) { return a.id < b.id; });
    std::vector<uint32_t> mods;
    for (const Node &n : sorted)
        if (mods.empty() || mods.back() != module_of(n.id)) mods.push_back(module_of(n.id));
    put32((uint32_t)mods.size());
    for (uint32_t m : mods) {
        size_t cnt = 0;
        for (const Node &n : sorted) if (module_of(n.id) == m) cnt++;
        put16(m);
        put32((uint32_t)cnt);
        for (const Node &n : sorted)
            if (module_of(n.id) == m) { put16(n.in_w); put16(n.out_w); put8(n.layer); put8(n.head); }
    }
    put32((uint32_t)g.edges.size());
    for (const Edge &e : g.edges) { put32(e.from); put32(e.to); put8(e.kind); put8(e.pruned); }
    return b;
}

/* 長さが合わない・存在しない回路を指す接続がある場合は false */
inline bool decode(const std::vector<uint8_t> &b, Graph &g) {
    size_t at = 0;
    auto need = [&](size_t k) { return at + k <= b.size(); };
    auto get8 = [&]() -> uint32_t { return b[at++]; };
    auto get16 = [&]() -> uint32_t { uint32_t lo = get8(); return lo | (get8() << 8); };
    auto get32 = [&]() -> uint32_t { uint32_t lo = get16(); return lo | (get16() << 16); };
    g = Graph{};
    if (!need(4)) return false;
    const uint32_t nm = get32();
    for (uint32_t i = 0; i < nm; i++) {
        if (!need(6)) return false;
        const uint32_t m = get16();
        const uint32_t cnt = get32();
        if (!need((size_t)cnt * 6)) return false;
        for (uint32_t k = 0; k < cnt; k++) {
            const uint16_t in_w = (uint16_t)get16();
            const uint16_t out_w = (uint16_t)get16();
            const uint8_t layer = (uint8_t)get8();
            const uint8_t head = (uint8_t)get8();
            g.nodes.push_back(Node{make_id(m, k), in_w, out_w, layer, head});
        }
        if (cnt > 0) g.next_local[m] = cnt;
        if (m + 1 > g.next_module) g.next_module = m + 1;
    }
    if (!need(4)) return false;
    const uint32_t ne = get32();
    if (!need((size_t)ne * 10)) return false;
    for (uint32_t i = 0; i < ne; i++) {
        const Id from = get32(), to = get32();
        const uint8_t kind = (uint8_t)get8();
        const uint8_t pruned = (uint8_t)get8();
        if (index_of(g, from) < 0 || index_of(g, to) < 0) return false;
        g.edges.push_back(Edge{from, to, kind, pruned});
    }
    return at == b.size();
}

/* 接続できるか: 出力幅 == 入力幅 (自分自身にはつながない) */
inline bool can_connect(const Graph &g, Id from, Id to) {
    if (from == to) return false;
    const int a = index_of(g, from), b = index_of(g, to);
    if (a < 0 || b < 0) return false;
    return g.nodes[a].out_w == g.nodes[b].in_w;
}

/* 回路 id にくっつけられる回路 (幅が合うもの。どちら向きでも) */
inline std::vector<Id> attachable(const Graph &g, Id id) {
    std::vector<Id> out;
    for (const Node &n : g.nodes)
        if (n.id != id && (can_connect(g, id, n.id) || can_connect(g, n.id, id))) out.push_back(n.id);
    return out;
}

/* 各回路の接続数 (出入りの両方、枝刈り済みを除く)。nodes と同じ並び */
inline std::vector<int> degrees(const Graph &g) {
    std::vector<int> d(g.nodes.size(), 0);
    for (const Edge &e : g.edges) {
        if (e.pruned) continue;
        d[index_of(g, e.from)]++;
        d[index_of(g, e.to)]++;
    }
    return d;
}

/* ---- 順位づけの向き (既存コードの統一版) ----
   矢印 a→b は「a が先、b が後」。
     requires  : to が先、from が後   → 矢印 (to, from)
     converges : from が先、to が後   → 矢印 (from, to)
     それ以外  : 矢印なし (順位づけにも循環にも使わない)
   既存の順位づけ・循環判定と同じ向き。ただし循環判定は既存では loops / renders / next も
   from→to として使っていた (統一版では使わない。この違いは実データでは出ない)。 */
inline bool arrow_of(const Edge &e, Id &a, Id &b) {
    switch ((nx_ring_meta::EdgeKind)e.kind) {
        case nx_ring_meta::EdgeKind::Requires:  a = e.to;   b = e.from; return true;
        case nx_ring_meta::EdgeKind::Converges: a = e.from; b = e.to;   return true;
        default: return false;
    }
}

/* 回路の ID → 位置 (一度だけ作る。線形探索を避ける) */
inline std::map<Id, int> position_map(const Graph &g) {
    std::map<Id, int> pos;
    for (int i = 0; i < (int)g.nodes.size(); i++) pos[g.nodes[i].id] = i;
    return pos;
}

/* 順位づけ (既存 order と同じ手順): 前提が揃った回路をスタックから取り出す。
   矢印に入らなかった回路は、番号順に末尾へ回す。
   戻り値は末尾に回した回路の数 (循環と、循環の後ろに詰まった回路)。 */
inline int order(const Graph &g, std::vector<int> &out) {
    const int n = (int)g.nodes.size();
    const std::map<Id, int> pos = position_map(g);
    std::vector<std::vector<int>> need(n);
    std::vector<int> indeg(n, 0);
    for (const Edge &e : g.edges) {
        Id a, b;
        if (!arrow_of(e, a, b)) continue;
        need[pos.at(a)].push_back(pos.at(b));
        indeg[pos.at(b)]++;
    }
    out.clear();
    std::vector<int> q;
    for (int i = 0; i < n; i++) if (indeg[i] == 0) q.push_back(i);
    std::vector<char> done(n, 0);
    while (!q.empty()) {
        const int v = q.back();
        q.pop_back();
        out.push_back(v);
        done[v] = 1;
        for (int w : need[v]) if (--indeg[w] == 0) q.push_back(w);
    }
    int rest = 0;
    for (int i = 0; i < n; i++) if (!done[i]) { out.push_back(i); rest++; }
    return rest;
}

/* 循環 (annulus): 矢印の強連結成分。nodes と同じ並びで、同じ値 = 同じ ring。戻り値は ring の数。
   Tarjan は先に完了した成分ほど「依存されていない」側。ring の番号は既存の矢印の向きで
   いちばん先に実行されるものから順。 */
inline int rings(const Graph &g, std::vector<int> &ring) {
    const int n = (int)g.nodes.size();
    const std::map<Id, int> pos = position_map(g);
    std::vector<std::vector<int>> adj(n);
    for (const Edge &e : g.edges) {
        Id a, b;
        if (arrow_of(e, a, b)) adj[pos.at(a)].push_back(pos.at(b));
    }
    int nring = 0;
    nx_scc(adj, ring, nring);
    return nring;
}

/* 循環に入っている回路の数 (強連結成分のサイズが 2 以上、または自己ループ) */
inline int cyclic_count(const Graph &g) {
    const int n = (int)g.nodes.size();
    const std::map<Id, int> pos = position_map(g);
    std::vector<int> ring;
    rings(g, ring);
    std::vector<int> size(n, 0);
    for (int i = 0; i < n; i++) size[ring[i]]++;
    std::vector<char> self(n, 0);
    for (const Edge &e : g.edges) {
        Id a, b;
        if (arrow_of(e, a, b) && a == b) self[pos.at(a)] = 1;
    }
    int cnt = 0;
    for (int i = 0; i < n; i++) if (size[ring[i]] > 1 || self[i]) cnt++;
    return cnt;
}

/* 段 (深さ): 既存 build_graph の段の計算と同じ。種類を見ず、全部の辺を使う。
   「to が上、from が下」。上下が決まらない環は同じ段に潰す。 */
inline void levels(const Graph &g, std::vector<int> &ring) {
    const int n = (int)g.nodes.size();
    const std::map<Id, int> pos = position_map(g);
    std::vector<std::vector<int>> above(n);
    std::vector<std::pair<int, int>> es;   /* (from, to) */
    for (const Edge &e : g.edges) {
        const int f = pos.at(e.from), t = pos.at(e.to);
        es.push_back({f, t});
        above[t].push_back(f);
    }
    std::vector<int> group(n);
    for (int i = 0; i < n; i++) group[i] = i;
    for (int s = 0; s < n; s++) {
        std::vector<char> vis(n, 0);
        std::vector<int> st(above[s].begin(), above[s].end());
        bool back_to_s = false;
        while (!st.empty()) {
            const int v = st.back();
            st.pop_back();
            if (v == s) { back_to_s = true; break; }
            if (vis[v]) continue;
            vis[v] = 1;
            for (int w : above[v]) st.push_back(w);
        }
        if (back_to_s)
            for (int i = 0; i < n; i++)
                if (i == s || vis[i]) group[i] = s;
    }
    ring.assign(n, 0);
    for (int guard = 0; guard < 256; guard++) {
        bool changed = false;
        for (const auto &e : es) {
            if (group[e.first] != e.first || group[e.second] != e.second) continue;
            if (ring[e.second] < ring[e.first] + 1) {
                ring[e.second] = ring[e.first] + 1;
                changed = true;
            }
        }
        if (!changed) break;
    }
    for (int i = 0; i < n; i++) ring[i] = ring[group[i]];
}

/* 接続の多い回路から切る: 接続数が max_deg を超えている間、いちばん多い回路の
   接続を全部外す (回路は残るが、どの回路にもつながらなくなる)。
   切った回路の ID を切った順に返す。同数なら ID の小さいほうから切る。 */
inline std::vector<Id> cut_hubs(Graph &g, int max_deg) {
    std::vector<Id> cut;
    while (true) {
        const std::vector<int> d = degrees(g);
        int hub = -1;
        for (int i = 0; i < (int)d.size(); i++)
            if (d[i] > max_deg && (hub < 0 || d[i] > d[hub] ||
                                   (d[i] == d[hub] && g.nodes[i].id < g.nodes[hub].id)))
                hub = i;
        if (hub < 0) break;
        const Id hid = g.nodes[hub].id;
        std::vector<Edge> keep;
        for (const Edge &e : g.edges)
            if (e.from != hid && e.to != hid) keep.push_back(e);
        g.edges.swap(keep);
        cut.push_back(hid);
    }
    return cut;
}

}  // namespace nx_ring
#endif
