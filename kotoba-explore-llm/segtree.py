# segtree.py — 完全二分木の区間 max セグメント木。
# 探索木の各深さで「候補スコアの区間最大」を O(log n) で引くのに使う。

class SegTreeMax:
    def __init__(self, values):
        n = 1
        while n < max(1, len(values)):
            n <<= 1
        self.n = n
        self.t = [(-1e18, None)] * (2 * n)
        for i, (v, tag) in enumerate(values):
            self.t[n + i] = (v, tag)
        for i in range(n - 1, 0, -1):
            self.t[i] = max(self.t[2 * i], self.t[2 * i + 1])

    def range_max(self, lo: int, hi: int):
        """[lo, hi) の (最大スコア, その候補)。"""
        res = (-1e18, None)
        lo += self.n; hi += self.n
        while lo < hi:
            if lo & 1:
                res = max(res, self.t[lo]); lo += 1
            if hi & 1:
                hi -= 1; res = max(res, self.t[hi])
            lo >>= 1; hi >>= 1
        return res

    def update(self, i: int, value, tag):
        i += self.n
        self.t[i] = (value, tag)
        i >>= 1
        while i:
            self.t[i] = max(self.t[2 * i], self.t[2 * i + 1])
            i >>= 1
