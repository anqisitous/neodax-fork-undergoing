#ifndef NX_DELTA_HPP
#define NX_DELTA_HPP

#include <cstdio>

#ifdef __cplusplus
extern "C" {
#endif

int nx_delta_bytes(const unsigned char *a, size_t na,
                   const unsigned char *b, size_t nb, FILE *out);
int nx_delta_bits(const unsigned char *a, size_t na,
                  const unsigned char *b, size_t nb, FILE *out);
int nx_delta_lines(const char *a, size_t na, const char *b, size_t nb, FILE *out);

#ifdef __cplusplus
}
#endif

#endif
