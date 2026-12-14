#ifndef NX_GRIDUI_HPP
#define NX_GRIDUI_HPP

/*
 * nx_gridui — 文字グリッド + 焼き手 (Cocoa に描かせない)
 *
 * なぜ文字グリッドか:
 *   クリックした「文字の位置」に差し込むには、画面が行 × 列の
 *   文字セルの並びとして C++ 側に無ければならない。svg から作る
 *   レイアウト (nx_tplcpp_open / nx_uilayout) はトポロジーであって
 *   文字位置を持たない。ここが足りなかった 1 つ。
 *
 * なぜ焼き手 (ラスタ) か:
 *   今の Renderer (nx_render) は SVG ファイルを書くだけで、窓に出る絵
 *   ではない。ここではグリッドをピクセルに焼き、1 枚のビットマップ
 *   として渡す。皮 (窓・イベント・IME・ドラッグ) はビットマップを
 *   貼るだけになる。
 *
 * 範囲:
 *   - 5x7 の内製フォント。定義は ".#" の 7 行で書く (手でビットを組まない)。
 *     3x5 では字が荒すぎたので 5x7 にした。小文字と記号を持つ。
 *     無い文字は四角で代用する (黙って空白にしない)。
 *   - 出力は無圧縮 PNG と無圧縮 24bit BMP。依存ゼロで Preview が開く。
 *     字形はビットマップのまま (滑らかにぼかさない)。
 */

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace nxg {

// ---- 色。16 色パレット。足りなくなったら項を足すだけ。 ----
struct Rgb { unsigned char r, g, b; };

enum {
    C_BG = 0,      // 背景の黒
    C_PANEL,       // セル / パネルの面
    C_LINE,        // 枠
    C_TEXT,        // 普通の文字
    C_DIM,         // 薄い文字
    C_ACCENT,      // 青アクセント
    C_ON_ACCENT,   // アクセル面の上の文字
    C_SELECT,      // 選択行 (琥珀)
    C_ON_SELECT,   // 選択行の文字
    C_STRIP,       // モードの帯 (緑)
    C_ON_STRIP,    // 帯の上の文字
    C_CARET,       // キャレットの塊
};

inline Rgb palette(unsigned char i) {
    static const Rgb p[16] = {
        {16, 17, 20},     // C_BG
        {28, 30, 36},     // C_PANEL
        {70, 74, 86},     // C_LINE
        {220, 224, 232},  // C_TEXT
        {120, 126, 140},  // C_DIM
        {92, 158, 235},   // C_ACCENT
        {10, 16, 24},     // C_ON_ACCENT
        {242, 166, 38},   // C_SELECT
        {24, 18, 8},      // C_ON_SELECT
        {46, 140, 90},    // C_STRIP
        {236, 244, 238},  // C_ON_STRIP
        {240, 240, 250},  // C_CARET
        {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0},
    };
    return p[i & 0x0f];
}

// ---- グリッド。1 セル = 1 文字 + 前 / 背後の色。 ----
struct Cell {
    char ch = ' ';
    unsigned char fg = C_TEXT;
    unsigned char bg = C_BG;
};

class Grid {
public:
    Grid(int cols, int rows) : cols_(cols), rows_(rows), c_((size_t)cols * rows) {
        clear(C_BG);
    }

    int cols() const { return cols_; }
    int rows() const { return rows_; }
    Cell &at(int x, int y) { return c_[(size_t)y * cols_ + x]; }
    const Cell &at(int x, int y) const { return c_[(size_t)y * cols_ + x]; }

    void clear(unsigned char bg) {
        for (Cell &c : c_) { c = Cell(); c.bg = bg; c.fg = C_TEXT; }
    }

    // 1 文字。グリッド外は黙って捨てる (範囲外に書かせない)。
    void put(int x, int y, char ch, unsigned char fg, unsigned char bg) {
        if (x < 0 || y < 0 || x >= cols_ || y >= rows_) return;
        Cell &c = at(x, y);
        c.ch = ch; c.fg = fg; c.bg = bg;
    }

    void text(int x, int y, const char *s, unsigned char fg, unsigned char bg) {
        for (int i = 0; s && s[i]; i++)
            put(x + i, y, s[i], fg, bg);
    }

    void fill(int x0, int y0, int w, int h, unsigned char bg) {
        for (int y = y0; y < y0 + h; y++)
            for (int x = x0; x < x0 + w; x++)
                if (x >= 0 && y >= 0 && x < cols_ && y < rows_)
                    at(x, y).bg = bg;   // 文字は残す。面だけ塗る。
    }

    // 枠。飾り文字は使わない。線はそのまま線。
    void frame(int x0, int y0, int w, int h, unsigned char fg, unsigned char bg) {
        if (w < 2 || h < 2) return;
        for (int x = x0 + 1; x < x0 + w - 1; x++) {
            put(x, y0, '-', fg, bg);
            put(x, y0 + h - 1, '-', fg, bg);
        }
        for (int y = y0 + 1; y < y0 + h - 1; y++) {
            put(x0, y, '|', fg, bg);
            put(x0 + w - 1, y, '|', fg, bg);
        }
        put(x0, y0, '+', fg, bg);
        put(x0 + w - 1, y0, '+', fg, bg);
        put(x0, y0 + h - 1, '+', fg, bg);
        put(x0 + w - 1, y0 + h - 1, '+', fg, bg);
    }

private:
    int cols_, rows_;
    std::vector<Cell> c_;
};

// ---- 5x7 内製フォント ----

// 1 字 = 7 行 × 5 列。定義は人間が読める ".#" で書き、焼くときに解釈する。
struct Glyph {
    char ch;
    const char *r[7];
};

// 表に無い文字は四角 (黙って空白にしない)。
inline const Glyph *glyph(char ch) {
    static const Glyph tab[] = {
        {' ', {".....", ".....", ".....", ".....", ".....", ".....", "....."}},
        {'A', {".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"}},
        {'B', {"####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."}},
        {'C', {".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."}},
        {'D', {"####.", "#...#", "#...#", "#...#", "#...#", "#...#", "####."}},
        {'E', {"#####", "#....", "#....", "####.", "#....", "#....", "#####"}},
        {'F', {"#####", "#....", "#....", "####.", "#....", "#....", "#...."}},
        {'G', {".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".###."}},
        {'H', {"#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"}},
        {'I', {"#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####"}},
        {'J', {"..###", "...#.", "...#.", "...#.", "...#.", "#..#.", ".##.."}},
        {'K', {"#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#"}},
        {'L', {"#....", "#....", "#....", "#....", "#....", "#....", "#####"}},
        {'M', {"#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"}},
        {'N', {"#...#", "##..#", "##..#", "#.#.#", "#..##", "#..##", "#...#"}},
        {'O', {".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."}},
        {'P', {"####.", "#...#", "#...#", "####.", "#....", "#....", "#...."}},
        {'Q', {".###.", "#...#", "#...#", "#...#", "#.#.#", "#..#.", ".##.#"}},
        {'R', {"####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"}},
        {'S', {".####", "#....", "#....", ".###.", "....#", "....#", "####."}},
        {'T', {"#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."}},
        {'U', {"#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."}},
        {'V', {"#...#", "#...#", "#...#", "#...#", "#...#", ".#.#.", "..#.."}},
        {'W', {"#...#", "#...#", "#...#", "#.#.#", "#.#.#", "##.##", "#...#"}},
        {'X', {"#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#"}},
        {'Y', {"#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.."}},
        {'Z', {"#####", "....#", "...#.", "..#..", ".#...", "#....", "#####"}},
        {'a', {".....", ".....", ".###.", "....#", ".####", "#...#", ".####"}},
        {'b', {"#....", "#....", "####.", "#...#", "#...#", "#...#", "####."}},
        {'c', {".....", ".....", ".####", "#....", "#....", "#....", ".####"}},
        {'d', {"....#", "....#", ".####", "#...#", "#...#", "#...#", ".####"}},
        {'e', {".....", ".....", ".###.", "#...#", "#####", "#....", ".###."}},
        {'f', {"..##.", ".#...", ".#...", "####.", ".#...", ".#...", ".#..."}},
        {'g', {".....", ".....", ".####", "#...#", ".####", "....#", ".###."}},
        {'h', {"#....", "#....", "#.##.", "##..#", "#...#", "#...#", "#...#"}},
        {'i', {"..#..", ".....", ".##..", "..#..", "..#..", "..#..", ".###."}},
        {'j', {"...#.", ".....", "..##.", "...#.", "...#.", "#..#.", ".##.."}},
        {'k', {"#....", "#....", "#..#.", "#.#..", "##...", "#.#..", "#..#."}},
        {'l', {".##..", "..#..", "..#..", "..#..", "..#..", "..#..", ".###."}},
        {'m', {".....", ".....", "##.#.", "#.#.#", "#.#.#", "#.#.#", "#.#.#"}},
        {'n', {".....", ".....", "#.##.", "##..#", "#...#", "#...#", "#...#"}},
        {'o', {".....", ".....", ".###.", "#...#", "#...#", "#...#", ".###."}},
        {'p', {".....", ".....", "####.", "#...#", "####.", "#....", "#...."}},
        {'q', {".....", ".....", ".####", "#...#", ".####", "....#", "....#"}},
        {'r', {".....", ".....", "#.##.", "##..#", "#....", "#....", "#...."}},
        {'s', {".....", ".....", ".####", "#....", ".###.", "....#", "####."}},
        {'t', {".#...", ".#...", "####.", ".#...", ".#...", ".#...", "..##."}},
        {'u', {".....", ".....", "#...#", "#...#", "#...#", "#..##", ".##.#"}},
        {'v', {".....", ".....", "#...#", "#...#", "#...#", ".#.#.", "..#.."}},
        {'w', {".....", ".....", "#...#", "#...#", "#.#.#", "#.#.#", ".#.#."}},
        {'x', {".....", ".....", "#...#", ".#.#.", "..#..", ".#.#.", "#...#"}},
        {'y', {".....", ".....", "#...#", "#...#", ".####", "....#", ".###."}},
        {'z', {".....", ".....", "#####", "...#.", "..#..", ".#...", "#####"}},
        {'0', {".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###."}},
        {'1', {"..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."}},
        {'2', {".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"}},
        {'3', {"#####", "...#.", "..#..", "...#.", "....#", "#...#", ".###."}},
        {'4', {"...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."}},
        {'5', {"#####", "#....", "####.", "....#", "....#", "#...#", ".###."}},
        {'6', {"..##.", ".#...", "#....", "####.", "#...#", "#...#", ".###."}},
        {'7', {"#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."}},
        {'8', {".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."}},
        {'9', {".###.", "#...#", "#...#", ".####", "....#", "...#.", ".##.."}},
        {':', {".....", "..#..", "..#..", ".....", "..#..", "..#..", "....."}},
        {'(', {"...#.", "..#..", "..#..", "..#..", "..#..", "..#..", "...#."}},
        {')', {".#...", "..#..", "..#..", "..#..", "..#..", "..#..", ".#..."}},
        {'[', {"..###", "..#..", "..#..", "..#..", "..#..", "..#..", "..###"}},
        {']', {"###..", "..#..", "..#..", "..#..", "..#..", "..#..", "###.."}},
        {'{', {"...#.", "..#..", "..#..", ".#...", "..#..", "..#..", "...#."}},
        {'}', {".#...", "..#..", "..#..", "...#.", "..#..", "..#..", ".#..."}},
        {'<', {"...#.", "..#..", ".#...", "#....", ".#...", "..#..", "...#."}},
        {'>', {".#...", "..#..", "...#.", "....#", "...#.", "..#..", ".#..."}},
        {'&', {".##..", "#..#.", "#.#..", ".#...", "#.#.#", "#..#.", ".##.#"}},
        {'*', {".....", "..#..", "#.#.#", ".###.", "#.#.#", "..#..", "....."}},
        {'.', {".....", ".....", ".....", ".....", ".....", ".##..", ".##.."}},
        {',', {".....", ".....", ".....", ".....", ".##..", "..#..", ".#..."}},
        {';', {".....", ".##..", ".##..", ".....", ".##..", "..#..", ".#..."}},
        {'/', {"....#", "....#", "...#.", "..#..", ".#...", "#....", "#...."}},
        {'-', {".....", ".....", ".....", "#####", ".....", ".....", "....."}},
        {'_', {".....", ".....", ".....", ".....", ".....", "#####", "....."}},
        {'+', {".....", "..#..", "..#..", "#####", "..#..", "..#..", "....."}},
        {'=', {".....", ".....", "#####", ".....", "#####", ".....", "....."}},
        {'%', {"##..#", "##.#.", "...#.", "..#..", ".#...", ".#.##", "#..##"}},
        {'#', {".#.#.", ".#.#.", "#####", ".#.#.", "#####", ".#.#.", ".#.#."}},
        {'!', {"..#..", "..#..", "..#..", "..#..", "..#..", ".....", "..#.."}},
        {'?', {".###.", "#...#", "....#", "...#.", "..#..", ".....", "..#.."}},
        {'\'', {"..#..", "..#..", ".....", ".....", ".....", ".....", "....."}},
        {'"', {".#.#.", ".#.#.", ".....", ".....", ".....", ".....", "....."}},
        {'|', {"..#..", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."}},
        {'^', {"..#..", ".#.#.", "#...#", ".....", ".....", ".....", "....."}},
        {'~', {".....", ".#...", "#.#.#", "...#.", ".....", ".....", "....."}},
        {'@', {".###.", "#...#", "#.###", "#.#.#", "#.###", "#....", ".###."}},
        {'$', {"..#..", ".####", "#.#..", ".###.", "..#.#", "####.", "..#.."}},
    };
    const int n = (int)(sizeof(tab) / sizeof(tab[0]));
    for (int i = 0; i < n; i++)
        if (tab[i].ch == ch) return &tab[i];
    return nullptr;   // 表に無い。焼き手が四角で代用する。
}

// ---- 焼き手。グリッドをピクセルに焼き、PNG / BMP として出す。 ----

// クリック位置をセルに戻した結果。窓はこれを「キャレットの位置」に使う。
// col / row は字形の中の何ドット目か (0..4 / 0..6)。セルの余白を押した
// ときは端に寄せる (黙って捨てない)。
struct Hit {
    bool ok = false;
    int gx = 0, gy = 0, col = 0, row = 0;
};
class Raster {
public:
    // dot: 1 ドットの倍率。セルは「字形 5x7 + 余白」で 6x8 ドット。
    // 字形の点は隙間なく並べる: 横の刻みと幅を同じ dot にする。
    // (刻みだけ広げると点の間に線が走り、字が読めなくなる)
    // 寸法を決めるだけ。焼くのは render()。コンストラクタで焼くと、
    // グリッドを書き換えてもう一度焼くことができない。
    Raster(const Grid &g, int dot)
        : g_(g), dot_(dot),
          cell_w_(6 * dot), cell_h_(8 * dot),
          w_(g.cols() * cell_w_ + dot),
          h_(g.rows() * cell_h_ + dot),
          buf_((size_t)w_ * h_ * 3, 0) {}

    // 焼く。何度でも呼べる (呼ぶたびに作り直す)。
    void render() { draw(); ready_ = true; }
    bool ready() const { return ready_; }

    int width() const { return w_; }
    int height() const { return h_; }

    // ピクセル → セル。焼いた絵と 1 対 1 にするため、式は draw() と同じ
    // 原点 (gx * cell_w_ + dot_ / 2) を使う。ここだけは写像を 2 つ持たない。
    Hit hit(int px, int py) const {
        Hit h;
        if (px < 0 || py < 0 || px >= w_ || py >= h_) return h;   // 外は ok=false
        h.gx = px / cell_w_;
        h.gy = py / cell_h_;
        if (h.gx >= g_.cols()) h.gx = g_.cols() - 1;
        if (h.gy >= g_.rows()) h.gy = g_.rows() - 1;
        const int ox = px - (h.gx * cell_w_ + dot_ / 2);
        const int oy = py - (h.gy * cell_h_ + dot_ / 2);
        h.col = ox / dot_;
        h.row = oy / dot_;
        if (h.col < 0) h.col = 0; if (h.col > 4) h.col = 4;
        if (h.row < 0) h.row = 0; if (h.row > 6) h.row = 6;
        h.ok = true;
        return h;
    }

    // ドット 1 個。焼き手の唯一の描画 primitive。
    void dot(int x, int y, Rgb c) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
        unsigned char *p = &buf_[((size_t)y * w_ + x) * 3];
        p[0] = c.b; p[1] = c.g; p[2] = c.r;   // BMP は BGR
    }

    void rect(int x, int y, int w, int h, Rgb c) {
        for (int yy = y; yy < y + h; yy++)
            for (int xx = x; xx < x + w; xx++)
                dot(xx, yy, c);
    }

    void draw() {
        // 背景
        rect(0, 0, w_, h_, palette(C_BG));
        // 各セル: 背景の面 → 字形のドット
        for (int gy = 0; gy < g_.rows(); gy++) {
            for (int gx = 0; gx < g_.cols(); gx++) {
                const Cell &c = g_.at(gx, gy);
                const int x0 = gx * cell_w_ + dot_ / 2;
                const int y0 = gy * cell_h_ + dot_ / 2;
                if (c.bg != C_BG)
                    rect(x0, y0, cell_w_ - dot_, cell_h_ - dot_, palette(c.bg));
                const Glyph *gl = glyph(c.ch);
                if (!gl) {
                    // 表に無い文字は四角。黙って空白にしない。
                    rect(x0, y0, 5 * dot_, 7 * dot_, palette(C_DIM));
                    continue;
                }
                for (int r = 0; r < 7; r++)
                    for (int col = 0; col < 5; col++) {
                        if (gl->r[r][col] != '#') continue;
                        rect(x0 + col * dot_, y0 + r * dot_,
                             dot_, dot_, palette(c.fg));
                    }
            }
        }
    }

    // 無圧縮 PNG (deflate の stored block)。依存ゼロ。Preview がそのまま開く。
    bool write_png(const char *path, std::string &err) const {
        if (!ready_) { err = "render() を先に呼ぶ"; return false; }
        // 生データ: 各行の先頭にフィルタ 0 (None) を付す。
        const size_t raw = (size_t)h_ * (1 + (size_t)w_ * 3);
        std::vector<unsigned char> rawv(raw, 0);
        for (int y = 0; y < h_; y++) {
            unsigned char *row = &rawv[(size_t)y * (1 + (size_t)w_ * 3)];
            row[0] = 0;   // フィルタ None
            std::memcpy(row + 1, &buf_[(size_t)y * w_ * 3], (size_t)w_ * 3);
        }
        // zlib ストリーム: 2 バイトの頭 + stored block 群 + adler32。
        std::vector<unsigned char> z;
        z.push_back(0x78); z.push_back(0x01);       // deflate, 最速
        size_t off = 0;
        while (off < raw) {
            const size_t n = (raw - off > 65535) ? 65535 : raw - off;
            const bool last = (off + n == raw);
            z.push_back(last ? 1 : 0);
            z.push_back(n & 255); z.push_back((n >> 8) & 255);
            z.push_back((~n) & 255); z.push_back(((~n) >> 8) & 255);
            z.insert(z.end(), rawv.begin() + off, rawv.begin() + off + n);
            off += n;
        }
        put32v(z, adler32(rawv.data(), raw));
        // チャンクを組み立てる。
        std::vector<unsigned char> f;
        const unsigned char sig[8] = {137, 'P', 'N', 'G', 13, 10, 26, 10};
        f.insert(f.end(), sig, sig + 8);
        chunk(f, "IHDR", [&](std::vector<unsigned char> &b) {
            put32v(b, (unsigned)w_);
            put32v(b, (unsigned)h_);
            b.push_back(8);    // bit depth
            b.push_back(2);    // color type: truecolor
            b.push_back(0); b.push_back(0); b.push_back(0);
        });
        chunk(f, "IDAT", [&](std::vector<unsigned char> &b) {
            b.insert(b.end(), z.begin(), z.end());
        });
        chunk(f, "IEND", [](std::vector<unsigned char> &) {});
        FILE *fp = std::fopen(path, "wb");
        if (!fp) { err = "open failed: "; err += path; return false; }
        const size_t n = std::fwrite(f.data(), 1, f.size(), fp);
        std::fclose(fp);
        if (n != f.size()) { err = "write failed: "; err += path; return false; }
        return true;
    }

    // 無圧縮 24bit BMP。依存ゼロ。Preview がそのまま開く。
    bool write_bmp(const char *path, std::string &err) const {
        if (!ready_) { err = "render() を先に呼ぶ"; return false; }
        const int row = (w_ * 3 + 3) & ~3;          // 4 バイト境界
        const size_t data = (size_t)row * h_;
        const size_t total = 14 + 40 + data;
        std::vector<unsigned char> f(total, 0);
        unsigned char *b = f.data();
        b[0] = 'B'; b[1] = 'M';
        put32(b + 2, (unsigned)total);
        put32(b + 10, 54);                          // ピクセルまでの位置
        put32(b + 14, 40);                          // DIB ヘッダ
        put32(b + 18, (unsigned)w_);
        put32(b + 22, (unsigned)h_);
        put16(b + 26, 1);
        put16(b + 28, 24);                          // 24bit
        put32(b + 34, (unsigned)data);
        for (int y = 0; y < h_; y++) {
            // BMP は下の行から。出力は上が手前。
            const int src = h_ - 1 - y;
            std::memcpy(b + 54 + (size_t)y * row,
                        &buf_[(size_t)src * w_ * 3], (size_t)w_ * 3);
        }
        FILE *fp = std::fopen(path, "wb");
        if (!fp) { err = "open failed: "; err += path; return false; }
        const size_t n = std::fwrite(b, 1, total, fp);
        std::fclose(fp);
        if (n != total) { err = "write failed: "; err += path; return false; }
        return true;
    }

private:
    // PNG / zlib 用の小道具。全部手で持つ。依存ゼロ。
    static void put32v(std::vector<unsigned char> &v, unsigned x) {
        v.push_back((x >> 24) & 255); v.push_back((x >> 16) & 255);
        v.push_back((x >> 8) & 255); v.push_back(x & 255);
    }
    static unsigned crc32(const unsigned char *d, size_t n) {
        unsigned c = 0xffffffffu;
        for (size_t i = 0; i < n; i++) {
            c ^= d[i];
            for (int k = 0; k < 8; k++)
                c = (c >> 1) ^ (0xedb88320u & (~(c & 1) + 1));
        }
        return c ^ 0xffffffffu;
    }
    static unsigned adler32(const unsigned char *d, size_t n) {
        unsigned a = 1, b = 0;
        for (size_t i = 0; i < n; i++) { a = (a + d[i]) % 65521; b = (b + a) % 65521; }
        return (b << 16) | a;
    }
    template <class F>
    static void chunk(std::vector<unsigned char> &f, const char *type, F fill) {
        std::vector<unsigned char> body;
        fill(body);
        put32v(f, (unsigned)body.size());
        const size_t t0 = f.size();
        for (int i = 0; i < 4; i++) f.push_back((unsigned char)type[i]);
        f.insert(f.end(), body.begin(), body.end());
        put32v(f, crc32(f.data() + t0, body.size() + 4));
    }

    static void put32(unsigned char *p, unsigned v) {
        p[0] = v & 255; p[1] = (v >> 8) & 255; p[2] = (v >> 16) & 255; p[3] = (v >> 24) & 255;
    }
    static void put16(unsigned char *p, unsigned v) {
        p[0] = v & 255; p[1] = (v >> 8) & 255;
    }

    const Grid &g_;
    int dot_, cell_w_, cell_h_, w_, h_;
    bool ready_ = false;
    std::vector<unsigned char> buf_;
};

} // namespace nxg

#endif // NX_GRIDUI_HPP
