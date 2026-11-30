// nx_baro.hpp — フロー例のバロメータ (デバッグ用)
#pragma once

#include <cstdio>

#ifdef __cplusplus
extern "C" {
#endif

struct nx_tpl_graph_t_tag;

/* g は nx_tpl_graph_t へのポインタ (前方宣言で受ける)。 */
int nx_baro_one_graph(const void *g, const char *name, int par_decl, FILE *out);
int nx_baro_dir(const char *dir, FILE *out);

#ifdef __cplusplus
}
#endif
