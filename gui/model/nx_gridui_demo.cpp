/*
 * nx_gridui_demo — エディター画面の最小見本を 1 枚 BMP に焼く。
 *
 *   clang++ -std=c++17 -O2 gui/model/nx_gridui_demo.cpp -o /tmp/nxgridui
 *   /tmp/nxgridui            # ~/Downloads/neodax-fork-undergoing/nxgridui.png を出す
 *   /tmp/nxgridui --out /tmp/x.bmp
 *
 * 中身: タイトル / モード帯 (Shift 切替) / コードセル (クリック挿入の
 * 目印) / Tab トグルの検索+履歴パネル / 右にバックパック / 下に IME 的ヒント。
 * 全部 C++ の文字グリッド + 焼き手。Cocoa は一切描かない。
 */

#include "nx_gridui.hpp"
#include <cstring>
#include <string>

using namespace nxg;

// ---- 小道具。グリッドに直に書く。 ----

// 帯 (塗り + 文字)
static void strip(Grid &g, int x, int y, int w, const char *s,
                  unsigned char bg, unsigned char fg) {
    g.fill(x, y, w, 1, bg);
    g.text(x, y, s, fg, bg);
}

// 普通の行
static void line(Grid &g, int x, int y, const char *s,
                 unsigned char fg = C_TEXT, unsigned char bg = C_BG) {
    g.text(x, y, s, fg, bg);
}

int main(int argc, char **argv) {
    const char *out = "nxgridui.png";
    for (int i = 1; i < argc; i++)
        if (!std::strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];

    Grid g(100, 40);          // 100 桁 × 40 行。5x7 字 + dot=4 で 2404x1284px。
    const int DOT = 8;

    // ===== タイトルバー =====
    strip(g, 0, 0, 100, " neodax editor   [grid raster mock]   no cocoa views ",
          C_PANEL, C_DIM);
    g.put(99, 0, 'x', C_DIM, C_PANEL);

    // ===== モード帯 (Shift 1 回押しで切替) =====
    // 左: 文字入力モード / 右: クリックで置くモード。今は文字入力側が有効。
    strip(g, 1, 2, 33, " [TEXT]  type > click-place ", C_STRIP, C_ON_STRIP);
    strip(g, 36, 2, 33, "  click-place  (shift x1) ", C_PANEL, C_DIM);

    // ===== コードセル (中央左) =====
    g.frame(1, 4, 60, 20, C_LINE, C_BG);
    line(g, 3, 5, "for (auto &kv : c.weights) {", C_TEXT);
    line(g, 3, 6, "  if (kv.second <= 0) {", C_TEXT);
    // クリック挿入の目印: アクセント棒 = 次のクリックでこの文字位置に差し込む
    g.put(10, 7, 'r', C_ON_ACCENT, C_ACCENT);
    line(g, 11, 7, "eturn kv.second;", C_DIM);
    line(g, 11, 7, "      <-- click inserts here", C_DIM);
    // キャレットの塊 (文字入力モードの居場所)
    g.fill(6, 10, 1, 1, C_CARET);
    g.put(6, 10, 'p', C_BG, C_CARET);
    line(g, 3, 10, "  su");
    line(g, 7, 10, "m += kv.second;", C_TEXT);
    line(g, 3, 12, "  }", C_TEXT);
    line(g, 3, 13, "}", C_TEXT);
    line(g, 3, 15, "click -> insert at char pos | shift-tap -> swap mode", C_DIM);

    // ===== Tab トグル: 検索 + 履歴パネル =====
    g.frame(1, 25, 60, 12, C_LINE, C_PANEL);
    // 検索入力 (マーク付き = IME 変換中の文字列)
    strip(g, 2, 26, 57, " tab: search                          ", C_PANEL, C_DIM);
    line(g, 3, 26, "search: fo", C_TEXT, C_PANEL);
    g.fill(13, 26, 6, 1, C_ACCENT);              // 変換中 (marked) の下線
    line(g, 13, 26, "r (au", C_ON_ACCENT, C_ACCENT);
    // 履歴。琥珀の行 = 上下で選択、右で確定。
    line(g, 3, 28, "  for (auto &kv : c.weights) {", C_TEXT);
    strip(g, 2, 29, 57, " > for (auto &kv : c.weights) {        ", C_SELECT, C_ON_SELECT);
    g.fill(3, 29, 1, 1, C_ON_SELECT);            // 余計な ' > ' の色は面に任せる
    line(g, 3, 30, "  for (int i = 0; i < n; ++i) {", C_TEXT);
    line(g, 3, 31, "  if (kv.second <= 0) {", C_TEXT);
    line(g, 3, 33, "up/down pick  right confirm  enter ok (marked text)", C_DIM);

    // ===== バックパック (右枠) =====
    g.frame(62, 2, 37, 30, C_LINE, C_BG);
    strip(g, 63, 3, 35, " backpack ", C_ACCENT, C_ON_ACCENT);
    line(g, 64, 5,  "[1] if (kv.second <= 0) {", C_TEXT);
    strip(g, 63, 6, 35, " [2] su", C_SELECT, C_ON_SELECT);   // 選択中 = ドラッグ元
    line(g, 70, 6, " += kv.second;", C_ON_SELECT, C_SELECT);
    line(g, 64, 7,  "[3] }", C_TEXT);
    line(g, 64, 8,  "[4] return kv.second;", C_TEXT);
    line(g, 64, 9,  "[5] for (int i = 0; i < n; ++i) {", C_TEXT);
    line(g, 64, 11, "drag [2] -> drop in code cell", C_DIM);
    line(g, 64, 12, "shift-drag select + enter = save", C_DIM);
    line(g, 64, 14, "no newlines: flat snippets only", C_DIM);

    // ===== 下の IME ヒント =====
    strip(g, 1, 38, 97, " ime: compose here -> shift tap = confirm  |  enter = raw "
                        "text  |  tab = toggle panel ", C_PANEL, C_DIM);

    // ===== 焼く =====
    Raster r(g, DOT);
    r.render();
    std::string err;
    if (!r.write_png(out, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::printf("wrote %s (%dx%d px)\n", out, r.width(), r.height());
    return 0;
}
