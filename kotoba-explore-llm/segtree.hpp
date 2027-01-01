// segtree.hpp — 完全二分木の区間 max セグメント木。
// 探索木の各深さで「候補スコアの区間最大」を O(log n) で引くのに使う。
#ifndef KOTOBA_SEGTREE_HPP
#define KOTOBA_SEGTREE_HPP

#include <vector>
#include <string>
#include <utility>
#include <cstddef>

namespace segtree {

//候補とスコアの対。tag が空文字列のときは「候補なし」を表す。
using Candidate = std::pair<double, std::string>;

//負の無限大に相当する初期スコア。Python の -1e18 に合わせる。
inline double neg_inf() { return -1e18; }

//2 つ候補をスコアで比較して大きい方を返す。スコアが同じなら tag で決める。
inline Candidate max_candidate(const Candidate& a, const Candidate& b) {
    if (a.first != b.first) return a.first > b.first ? a : b;
    return a.second >= b.second ? a : b;
}

class SegTreeMax {
public:
    // values: (スコア, タグ) のリスト。長さ 0 でも動く (n=1)。
    explicit SegTreeMax(const std::vector<Candidate>& values) {
        size_t n = 1;
        while (n < std::max<size_t>(1, values.size())) n <<= 1;
        n_ = n;
        t_.assign(2 * n_, Candidate(neg_inf(), ""));
        for (size_t i = 0; i < values.size(); i++) t_[n_ + i] = values[i];
        for (size_t i = n_ - 1; i > 0; i--) t_[i] = max_candidate(t_[2 * i], t_[2 * i + 1]);
    }

    // [lo, hi) の (最大スコア, その候補)。範囲が空なら (neg_inf, "")。
    Candidate range_max(size_t lo, size_t hi) const {
        Candidate res(neg_inf(), "");
        lo += n_; hi += n_;
        while (lo < hi) {
            if (lo & 1) { res = max_candidate(res, t_[lo]); lo++; }
            if (hi & 1) { hi--; res = max_candidate(res, t_[hi]); }
            lo >>= 1; hi >>= 1;
        }
        return res;
    }

    // 位置 i に (value, tag) をセットする。
    void update(size_t i, double value, const std::string& tag) {
        i += n_;
        t_[i] = Candidate(value, tag);
        i >>= 1;
        while (i) {
            t_[i] = max_candidate(t_[2 * i], t_[2 * i + 1]);
            i >>= 1;
        }
    }

private:
    size_t n_;
    std::vector<Candidate> t_;
};

}  // namespace segtree
#endif
