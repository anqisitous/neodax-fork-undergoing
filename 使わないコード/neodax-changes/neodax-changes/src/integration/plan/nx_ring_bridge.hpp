// nx_ring_bridge.hpp — 既存のテンプレートグラフ (nx_tpl_graph_t) と、バイナリの回路グラフ
// (nx_ring::Graph) を行き来させる橋渡し。
//
// 方針:
//   - 構造 (回路・接続・辺の種類・枝刈り) は nx_ring のバイナリに入れる。
//   - 名前 (nx_tpl_node_t.id などの文字列) はバイナリに入れない。回路の番号と同じ順で
//     別の表 (names_of) に持つ。区切り文字を増やさないため。
//   - 層と種類 (Layer / Head) は既存のグラフに無いので、既定値 (Other / Step) で入る。
//     既存の判定 (nx_tplcpp_layer_of など) を使うのは呼び出し側。
#ifndef NX_RING_BRIDGE_HPP
#define NX_RING_BRIDGE_HPP

#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "nx_ring.hpp"
#include "nx_tplcpp.hpp"

namespace nx_ring_bridge {

/* 既存グラフを nx_ring のグラフへ (1 つのモジュールに入れる)。
   回路が上限を超える・辺が範囲外の回路を指す場合は false。 */
inline bool from_tpl(const nx_tpl_graph_t &g, nx_ring::Graph &out) {
    out = nx_ring::Graph{};
    if (g.n_nodes > (size_t)nx_ring::kMaxLocal + 1) return false;
    const int mod = nx_ring::add_module(out);
    if (mod < 0) return false;
    for (size_t i = 0; i < g.n_nodes; i++)
        if (nx_ring::add_node(out, (uint32_t)mod, 0, 0) < 0) return false;
    for (size_t i = 0; i < g.n_edges; i++) {
        const nx_tpl_edge_t &e = g.edges[i];
        if (e.from < 0 || e.to < 0 || (size_t)e.from >= g.n_nodes || (size_t)e.to >= g.n_nodes)
            return false;
        nx_ring::add_edge(out, nx_ring::make_id((uint32_t)mod, (uint32_t)e.from),
                          nx_ring::make_id((uint32_t)mod, (uint32_t)e.to),
                          nx_ring_meta::edge_kind_of(e.kind));
        out.edges.back().pruned = e.pruned ? 1 : 0;
    }
    return true;
}

/* 回路の名前。nx_ring の回路番号 (0 から連番) と同じ並び。 */
inline std::vector<std::string> names_of(const nx_tpl_graph_t &g) {
    std::vector<std::string> out;
    out.reserve(g.n_nodes);
    for (size_t i = 0; i < g.n_nodes; i++) out.push_back(g.nodes[i].id);
    return out;
}

/* 既存グラフ → バイナリ */
inline bool to_bytes(const nx_tpl_graph_t &g, std::vector<uint8_t> &out) {
    nx_ring::Graph rg;
    if (!from_tpl(g, rg)) return false;
    out = nx_ring::encode(rg);
    return true;
}

/* バイナリ → nx_ring のグラフ (壊れていれば false) */
inline bool from_bytes(const std::vector<uint8_t> &b, nx_ring::Graph &out) {
    return nx_ring::decode(b, out);
}

/* ファイルへ保存・読み込み (バイナリのそのまま。区切り文字なし) */
inline bool save(const std::string &path, const nx_ring::Graph &g) {
    const std::vector<uint8_t> b = nx_ring::encode(g);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char *>(b.data()), (std::streamsize)b.size());
    return (bool)f;
}

inline bool load(const std::string &path, nx_ring::Graph &out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return nx_ring::decode(b, out);
}

}  // namespace nx_ring_bridge
#endif
