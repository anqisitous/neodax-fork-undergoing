#include "nx_delta.hpp"

#include <cstring>
#include <string>
#include <vector>

struct Span { size_t lo, hi; };

static void emit_span(FILE *out, const char *kind, const std::vector<Span> &v, size_t total) {
    size_t covered = 0;
    for (const Span &s : v) covered += s.hi - s.lo;
    std::fprintf(out, "%s\tspans=%zu\tbytes=%zu\ttotal=%zu\tratio=%.3f\n",
                 kind, v.size(), covered, total,
                 total ? (double)covered / (double)total : 0.0);
}

static void coalesce(std::vector<Span> &v) {
    if (v.empty()) return;
    std::vector<Span> m;
    m.push_back(v[0]);
    for (size_t i = 1; i < v.size(); i++) {
        Span &t = m.back();
        if (v[i].lo <= t.hi) { if (v[i].hi > t.hi) t.hi = v[i].hi; }
        else m.push_back(v[i]);
    }
    v.swap(m);
}

static void runs_bits(const unsigned char *a, const unsigned char *b, size_t n,
                      std::vector<Span> &out) {
    bool open = false;
    size_t lo = 0;
    for (size_t i = 0; i < n; i++) {
        if (a[i] == b[i]) { if (open) { Span s = {lo, i}; out.push_back(s); open = false; } continue; }
        if (!open) { lo = i; open = true; }
    }
    if (open) { Span s = {lo, n}; out.push_back(s); }
}

extern "C" int nx_delta_bytes(const unsigned char *a, size_t na,
                               const unsigned char *b, size_t nb, FILE *out) {
    if (!out) out = stdout;
    const size_t n = na < nb ? na : nb;
    std::vector<Span> sp;
    runs_bits(a, b, n, sp);
    size_t diffs = 0;
    for (const Span &s : sp) diffs += s.hi - s.lo;
    if (na != nb) {
        Span tail = {n, na > nb ? na : nb};
        sp.push_back(tail);
    }
    coalesce(sp);
    emit_span(out, "DELTA", sp, na > nb ? na : nb);
    std::fprintf(out, "DELTA_TAIL\tlen_a=%zu\tlen_b=%zu\tlen_delta=%lld\n",
                 na, nb, (long long)nb - (long long)na);
    return diffs ? 0 : 1;
}

extern "C" int nx_delta_bits(const unsigned char *a, size_t na,
                              const unsigned char *b, size_t nb, FILE *out) {
    if (!out) out = stdout;
    const size_t n = na < nb ? na : nb;
    unsigned long long bits = 0;
    int first = -1, last = -1;
    for (size_t i = 0; i < n; i++) {
        const unsigned char x = a[i] ^ b[i];
        if (!x) continue;
        bits += (unsigned long long)__builtin_popcount(x);
        if (first < 0) first = (int)i;
        last = (int)i;
    }
    std::fprintf(out, "BITDELTA\tchanged_bits=%llu\tfirst=%d\tlast=%d\tbytes=%zu\n",
                 bits, first, last, n);
    return bits ? 0 : 1;
}

extern "C" int nx_delta_lines(const char *a, size_t na, const char *b, size_t nb, FILE *out) {
    if (!out) out = stdout;
    const size_t n = na < nb ? na : nb;
    std::vector<Span> sp;
    runs_bits((const unsigned char *)a, (const unsigned char *)b, n, sp);
    if (na != nb) {
        Span tail = {n, na > nb ? na : nb};
        sp.push_back(tail);
    }
    coalesce(sp);
    emit_span(out, "LINEDELTA", sp, n);
    size_t op = 0;
    for (const Span &s : sp) {
        for (size_t i = s.lo; i < s.hi && i < n; i++) {
            if (a[i] == '\n' || b[i] == '\n') { op++; break; }
        }
    }
    std::fprintf(out, "LINEOP\truns_touched=%zu\tlen_a=%zu\tlen_b=%zu\n", op, na, nb);
    return op ? 0 : 1;
}
