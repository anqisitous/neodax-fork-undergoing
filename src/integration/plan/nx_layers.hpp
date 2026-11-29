#ifndef NX_LAYERS_HPP
#define NX_LAYERS_HPP

#include <cstdio>

#ifdef __cplusplus
extern "C" {
#endif

int nx_layers_scan(const char *root, FILE *out);
int nx_layers_score(const char *root, FILE *out);

#ifdef __cplusplus
}
#endif

#endif
