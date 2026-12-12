// nx_gridui.cpp — "gridui" の実体。見本の 1 枚を焼く。
//
// グリッドと焼き手は gui/model/nx_gridui.hpp。ここは見本の並べ方と
// 引数の解釈だけを持つ (描く規則を 2 か所に置かない)。
//
//   ./bin/neodax-ui gridui --out /tmp/nxgridui.bmp --click 34,74

#include "nx_gridui.hpp"
#include "../../../gui/model/nx_gridui.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

// "X,Y" を 2 つの数にする。読めなければ false。
bool parse_xy(const char *s, int *x, int *y) {
    if (!s || !*s) return false;
    char *end = NULL;
    const long a = std::strtol(s, &end, 10);
    if (!end || *end != ',') return false;
    char *end2 = NULL;
    const long b = std::strtol(end + 1, &end2, 10);
    if (!end2 || *end2) return false;
    *x = (int)a;
    *y = (int)b;
    return true;
}

// 見本の 1 枚。窓・イベント・IME はまだ無い (皮を付ける段で足す)。
void build_scene(nxg::Grid &g) {
    const int COLS = g.cols();

    // ---- 窓の見出し ----
    g.fill(0, 0, COLS, 1, nxg::C_PANEL);
    g.text(2, 0, "NX GRIDUI  -  RAW CPP CHAR GRID + RASTER  -  OUT: BMP",
           nxg::C_DIM, nxg::C_PANEL);

    // ---- モードの帯 (shift 単押しで切る) ----
    g.fill(0, 1, COLS, 1, nxg::C_STRIP);
    g.text(2, 1, "SHIFT: tap switches mode   NOW: CLICK-PLACE (1 click = 1 insert)",
           nxg::C_ON_STRIP, nxg::C_STRIP);

    // ---- 中央: コードのセル (クリックした文字の位置に差し込む) ----
    g.frame(2, 3, 55, 11, nxg::C_LINE, nxg::C_BG);
    g.text(4, 4, "CELL: click inserts at the char you clicked",
           nxg::C_DIM, nxg::C_BG);
    g.text(4, 6, "void Grid::text(int x, int y, const char* s) {",
           nxg::C_TEXT, nxg::C_BG);
    g.text(4, 7, "  for (int i = 0; s[i]; i++) {", nxg::C_TEXT, nxg::C_BG);
    g.put(10, 7, '|', nxg::C_ON_ACCENT, nxg::C_ACCENT);
    g.text(4, 8, "    put(x + i, y, s[i], fg, bg);", nxg::C_TEXT, nxg::C_BG);
    g.text(4, 9, "  }", nxg::C_TEXT, nxg::C_BG);
    g.text(4, 10, "}", nxg::C_TEXT, nxg::C_BG);
    g.put(5, 10, ' ', nxg::C_ON_ACCENT, nxg::C_CARET);   // キャレットの塊

    // ---- 左下: Tab で出るトグル (検索 + 履歴) ----
    g.frame(2, 16, 55, 14, nxg::C_ACCENT, nxg::C_BG);
    g.text(4, 17, "search: for", nxg::C_TEXT, nxg::C_PANEL);
    g.put(16, 17, ' ', nxg::C_TEXT, nxg::C_CARET);       // 検索欄のキャレット
    for (int x = 3; x < 56; x++) g.put(x, 18, '-', nxg::C_LINE, nxg::C_BG);
    g.fill(3, 19, 53, 1, nxg::C_SELECT);                 // 選択行 (琥珀の面)
    g.text(4, 19, "for (auto &kv : c.weights) {", nxg::C_ON_SELECT, nxg::C_SELECT);
    g.text(5, 21, "return NSDragOperationCopy;", nxg::C_TEXT, nxg::C_BG);
    g.text(5, 23, "formatIndex = -1;", nxg::C_DIM, nxg::C_BG);
    g.text(4, 27, "UP/DN pick   RIGHT: insert   TAB: older   SHIFT: mode",
           nxg::C_DIM, nxg::C_BG);

    // ---- 右: 独立フレーム (バックパック) ----
    g.frame(59, 3, 36, 18, nxg::C_LINE, nxg::C_PANEL);
    g.text(61, 4, "BACKPACK (drag a row onto code)", nxg::C_DIM, nxg::C_PANEL);
    g.text(61, 6, "[1] for (auto &kv : c.weights) {", nxg::C_ON_SELECT, nxg::C_SELECT);
    g.text(61, 8, "[2] return NSDragOperationCopy;", nxg::C_TEXT, nxg::C_PANEL);
    g.text(61, 10, "[3] formatIndex = -1;", nxg::C_TEXT, nxg::C_PANEL);
    g.text(61, 12, "[4] replace_lines(file, lo, hi)", nxg::C_TEXT, nxg::C_PANEL);
    g.text(61, 14, "[5] - (void)saveAll;", nxg::C_TEXT, nxg::C_PANEL);
    g.text(61, 17, "click: set current   drag: take out", nxg::C_DIM, nxg::C_PANEL);

    // ---- 下: 状態の 1 行 ----
    g.text(2, 32, "IME: enter commits the floating text as-is   shift tap: commit",
           nxg::C_DIM, nxg::C_BG);
}

} // namespace

extern "C" int nx_gridui_render(const char *out_path, const char *click, void *out) {
    FILE *o = (FILE *)out;
    const char *path = (out_path && *out_path) ? out_path : "nxgridui.bmp";

    const int COLS = 96, ROWS = 36, DOT = 2;
    nxg::Grid g(COLS, ROWS);
    build_scene(g);

    nxg::Raster r(g, DOT);
    r.render();
    std::string err;
    if (!r.write_bmp(path, err)) {
        if (o) std::fprintf(o, "gridui: %s\n", err.c_str());
        return 1;
    }
    if (o) std::fprintf(o, "%s (%dx%d)\n", path, r.width(), r.height());

    int cx = -1, cy = -1;
    if (click && *click) {
        if (!parse_xy(click, &cx, &cy)) {
            if (o) std::fprintf(o, "gridui: --click は X,Y\n");
            return 2;
        }
    } else {
        cx = r.width() / 2;   /* 既定は中央を押したことにする */
        cy = r.height() / 2;
    }
    const nxg::Hit h = r.hit(cx, cy);
    if (o) {
        if (!h.ok) std::fprintf(o, "click %d,%d: out of image\n", cx, cy);
        else std::fprintf(o, "click %d,%d: cell %d,%d dot %d,%d char '%c'\n",
                          cx, cy, h.gx, h.gy, h.col, h.row, g.at(h.gx, h.gy).ch);
    }
    return 0;
}
