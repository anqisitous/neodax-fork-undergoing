#ifndef NX_STALE_HPP
#define NX_STALE_HPP

#include <cstdio>

#ifdef __cplusplus
extern "C" {
#endif

/* 差分を見落としたまま古い側を使ったときの影響を出す。
 * 出力行:
 *   STALE    verdict=...  reason=...
 *   IMPACT   kind=...     weight=N   detail=...
 *   RECOVER  action=...   est=N
 * rc: 0=差分あり(影響あり) / 1=差分なし / 2=読めない */
int nx_stale_impact(const unsigned char *a, size_t na,
                    const unsigned char *b, size_t nb, FILE *out);

#ifdef __cplusplus
}
#endif

#endif
