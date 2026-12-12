#ifndef NX_GRIDUI_PLAN_HPP
#define NX_GRIDUI_PLAN_HPP

/*
 * nx_gridui — 文字グリッドの見本を 1 枚焼く (CLI の "gridui" の実体)
 *
 * 実装は gui/model/nx_gridui.hpp (グリッドと焼き手)。ここは入口だけを持つ。
 * 別バイナリを作らない: 手でコンパイルせず、neodax-ui の同じ入口から呼ぶ。
 *
 *   neodax-ui gridui [--out PATH] [--click X,Y]
 *
 * --click は画像のピクセル座標。当たったセル・字形内ドット・文字を 1 行で
 * 返す (クリックした文字の位置に差し込むための逆写像)。
 */

#include <cstdio>

#ifdef __cplusplus
extern "C" {
#endif

/* out_path が NULL なら "nxgridui.bmp"。click は "X,Y" か NULL
   (NULL なら中央を押したことにする)。out が NULL なら何も書かない。
   戻り値: 0 = 焼けた / 1 = 焼けない。 */
int nx_gridui_render(const char *out_path, const char *click, void *out);

#ifdef __cplusplus
}
#endif

#endif /* NX_GRIDUI_PLAN_HPP */
