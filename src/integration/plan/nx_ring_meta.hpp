// nx_ring_meta.hpp — 既存 (nx_tplcpp.hpp) のメタデータを const で定義する。
// 番号は既存と同じ。static_assert で既存の定義とずれたら止める。
#ifndef NX_RING_META_HPP
#define NX_RING_META_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>
#include "nx_tplcpp.hpp"

namespace nx_ring_meta {

/* ノードの層 (既存 NX_TPL_KIND_*) */
enum class Layer : uint8_t { Other = 0, Intent = 1, Plan = 2 };
inline constexpr const char *kLayerName[] = { "other", "intent", "plan" };
static_assert(NX_TPL_KIND_OTHER == 0 && NX_TPL_KIND_INTENT == 1 && NX_TPL_KIND_PLAN == 2,
              "nx_tplcpp.hpp の層の番号が変わった");

/* ノードの種類 (spec の行頭語。既存の known_head と同じ 4 種) */
enum class Head : uint8_t { Step = 0, State = 1, Goal = 2, Remind = 3 };
inline constexpr const char *kHeadName[] = { "step", "state", "goal", "remind" };

/* エッジの種類 (既存 nx_tpl_edge_t.kind。既存コードで実際に出る種類を全部並べる)。
   既存の順位づけは種類ごとに向きが違う (nx_tplcpp.cpp の order / 循環判定 / 段):
     requires  : to が先、from が後
     converges : from が先、to が後
     next, loops, renders : 循環判定では from→to。順位づけでは使わない
   番号は既存のバイナリ互換のため、先頭 2 つは変えず後ろへ足す。 */
enum class EdgeKind : uint8_t {
    Requires = 0, Next = 1, Converges = 2, Loops = 3, Renders = 4, Other = 5
};
inline constexpr const char *kEdgeKindName[] = {
    "requires", "next", "converges", "loops", "renders", "other"
};
static_assert(sizeof(kEdgeKindName) / sizeof(kEdgeKindName[0]) == 6, "種類の名前と番号がずれた");

/* 文字列の種類 (既存の kind 文字列) を番号へ。知らない種類は Other (黙って捨てない) */
inline EdgeKind edge_kind_of(const char *s) {
    for (int i = 0; i < 5; i++)
        if (s && std::strcmp(s, kEdgeKindName[i]) == 0) return (EdgeKind)i;
    return EdgeKind::Other;
}

/* 上限 (既存 nx_tpl_graph_t の配列の大きさ) */
inline constexpr std::size_t kMaxDangling = 8;
inline constexpr std::size_t kMaxMerged = 8;
static_assert(sizeof(((nx_tpl_graph_t *)0)->dangling) / sizeof(((nx_tpl_graph_t *)0)->dangling[0]) == kMaxDangling,
              "dangling の上限が既存と違う");
static_assert(sizeof(((nx_tpl_graph_t *)0)->merged) / sizeof(((nx_tpl_graph_t *)0)->merged[0]) == kMaxMerged,
              "merged の上限が既存と違う");

}  // namespace nx_ring_meta
#endif
