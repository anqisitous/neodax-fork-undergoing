#include "nx_stale.hpp"

#include <cstring>
#include <string>
#include <vector>

namespace {

struct Run { size_t lo, hi; };

/* 差異の形を分類する。古い側を使ったときに何が壊れるかは、
 * 「どこが」より「どう違うか」で決まることが多い。 */
struct Shape {
    int regions;        /* 連続して違う区間の数 */
    size_t width_min;   /* 最も細い区間 */
    size_t width_max;   /* 最も広い区間 */
    long long grow;     /* 長さの差 (b - a) */
    bool prefix;        /* 先頭から違うか */
    bool suffix;        /* 末尾まで違うか */
    bool interior;      /* 途中だけ違うか (先頭末尾は一致) */
};

void runs(const unsigned char *a, const unsigned char *b, size_t n, std::vector<Run> &out) {
    bool open = false;
    size_t lo = 0;
    for (size_t i = 0; i < n; i++) {
        if (a[i] == b[i]) {
            if (open) { Run r = {lo, i}; out.push_back(r); open = false; }
            continue;
        }
        if (!open) { lo = i; open = true; }
    }
    if (open) { Run r = {lo, n}; out.push_back(r); }
}

Shape shape_of(const std::vector<Run> &v, size_t na, size_t nb) {
    Shape s;
    s.regions = (int)v.size();
    s.width_min = (size_t)-1;
    s.width_max = 0;
    for (const Run &r : v) {
        const size_t w = r.hi - r.lo;
        if (w < s.width_min) s.width_min = w;
        if (w > s.width_max) s.width_max = w;
    }
    if (v.empty()) s.width_min = 0;
    s.grow = (long long)nb - (long long)na;
    const size_t n = na < nb ? na : nb;
    s.prefix = !v.empty() && v.front().lo == 0;
    s.suffix = na != nb || (!v.empty() && v.back().hi == n);
    s.interior = !v.empty() && !s.prefix && v.back().hi < n;
    return s;
}

/* 影響の重み。呼び出し側が足す前提で、独立した根拠ごとに 1 行。 */
void impact(FILE *out, const char *kind, int weight, const char *detail) {
    std::fprintf(out, "IMPACT\tkind=%s\tweight=%d\tdetail=%s\n", kind, weight, detail);
}

} // namespace

extern "C" int nx_stale_impact(const unsigned char *a, size_t na,
                                const unsigned char *b, size_t nb, FILE *out) {
    if (!out) out = stdout;
    if (!a || !b) return 2;

    const size_t n = na < nb ? na : nb;
    std::vector<Run> v;
    runs(a, b, n, v);
    if (na != nb) { Run t = {n, na > nb ? na : nb}; v.push_back(t); }

    const Shape s = shape_of(v, na, nb);

    if (s.regions == 0 && s.grow == 0) {
        std::fprintf(out, "STALE\tverdict=identical\treason=差分なし\n");
        return 1;
    }

    /* 古い側を使い続けたときの影響。型ごとに 1 行。 */
    int total = 0;
    if (s.regions == 1 && s.width_max <= 8) {
        impact(out, "pinpoint", 1, "1 点だけ違う。古い側は同じ関数の旧版で、値がずれる");
        total += 1;
    }
    if (s.regions >= 2 && s.regions <= 16) {
        impact(out, "scatter", s.regions, "何か所も散っている。古い側は直し漏れが残る");
        total += s.regions;
    }
    if (s.regions == 0 && s.grow != 0) {
        impact(out, "tail", 2, "中身は同じで長さだけ違う。古い側は末尾が欠ける");
        total += 2;
    }
    if (s.grow != 0) {
        impact(out, "shape", 3, "長さが違うので同じ位置を指さない。参照が全部ずれる");
        total += 3;
    }
    if (s.prefix) {
        impact(out, "head", 4, "先頭から違う。古い側は宣言部が合わず読めない");
        total += 4;
    }
    if (s.interior) {
        impact(out, "island", 5, "途中だけ違う。古い側は同じ処理が 2 か所に残る");
        total += 5;
    }
    if (s.regions > 16) {
        impact(out, "rewrite", 6, "差が全域に散っている。古い側を使うと直すより書き直す方が速い");
        total += 6;
    }

    std::fprintf(out, "STALE\tverdict=stale\tregions=%d\twidth=%zu..%zu\tgrow=%lld\tscore=%d\n",
                 s.regions, s.width_min, s.width_max, s.grow, total);

    /* 荒い改善が要るときの候補。大きいほど先に試す。 */
    if (total >= 6) {
        std::fprintf(out, "RECOVER\tcoarse=rewrite\teffect=%d\n", total);
    } else if (s.regions >= 2) {
        std::fprintf(out, "RECOVER\tcoarse=merge\teffect=%d\n", s.regions);
    } else {
        std::fprintf(out, "RECOVER\tcoarse=accept\teffect=1\n");
    }
    return 0;
}
