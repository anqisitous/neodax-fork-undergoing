#ifndef NX_EXITS_HPP
#define NX_EXITS_HPP

#include <cstdio>

#ifdef __cplusplus
extern "C" {
#endif

/* fork() を起点に、グループ kill と wait が同じ窓にあるかを TSV で出す。
 * 戻り値: 0=全部そろっている / 1=抜け穴あり / 2=読めない。 */
int nx_exit_sites(const char *root, FILE *out);

#ifdef __cplusplus
}
#endif

#endif