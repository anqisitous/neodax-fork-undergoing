#ifndef NX_FOLDCHECK_HPP
#define NX_FOLDCHECK_HPP

#include <cstdio>

#ifdef __cplusplus
extern "C" {
#endif

/* --header の実装を、指定式 (仕様) と突き合わせる検査を焼いて走らせる。
 * 検査コードは neodax が生成し、~/.neodax/fold にハッシュでキャッシュする。
 * 戻り値: 0=一致 / 1=不一致 / 2=焼けない・走らない。 */
int nx_fold_check(const char *header, long sweep, FILE *out);

#ifdef __cplusplus
}
#endif

#endif