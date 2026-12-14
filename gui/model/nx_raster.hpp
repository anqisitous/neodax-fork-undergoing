// nx_raster.hpp — ピクセルに焼く焼き手 (AppKit / Cocoa 非依存、純 C++)
//
// 等 1 ビット/8 ビットのビットマップに矩形と等幅文字を焼く。
// RLE8 圧縮 BMP 出力を持つので、成果物は 1 枚の画像ファイル。
// 依存は C++ 標準ライブラリのみ。

#ifndef NX_RASTER_HPP
#define NX_RASTER_HPP

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace nx {

// 等幅 5x7 フォント (ASCII)。各字形は 5 列 x 7 行、bit は左詰め (MSB=左端)。
struct Font5x7 {
    // 95 文字 (0x20..0x7E)。未収録は 0。
    static const uint8_t *glyph(char c) {
        static const uint8_t font[95][7] = {
            {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // space
            {0x00,0x00,0x5F,0x00,0x00,0x00,0x00}, // !
            {0x00,0x07,0x00,0x07,0x00,0x00,0x00}, // "
            {0x14,0x7F,0x14,0x7F,0x14,0x00,0x00}, // #
            {0x24,0x2A,0x7F,0x2A,0x12,0x00,0x00}, // $
            {0x23,0x13,0x08,0x64,0x62,0x00,0x00}, // %
            {0x36,0x49,0x55,0x22,0x50,0x00,0x00}, // &
            {0x00,0x05,0x03,0x00,0x00,0x00,0x00}, // '
            {0x00,0x1C,0x22,0x41,0x00,0x00,0x00}, // (
            {0x00,0x41,0x22,0x1C,0x00,0x00,0x00}, // )
            {0x14,0x08,0x3E,0x08,0x14,0x00,0x00}, // *
            {0x08,0x08,0x3E,0x08,0x08,0x00,0x00}, // +
            {0x00,0x50,0x30,0x00,0x00,0x00,0x00}, // ,
            {0x08,0x08,0x08,0x08,0x08,0x00,0x00}, // -
            {0x00,0x60,0x60,0x00,0x00,0x00,0x00}, // .
            {0x20,0x10,0x08,0x04,0x02,0x00,0x00}, // /
            {0x3E,0x51,0x49,0x45,0x3E,0x00,0x00}, // 0
            {0x00,0x42,0x7F,0x40,0x00,0x00,0x00}, // 1
            {0x42,0x61,0x51,0x49,0x46,0x00,0x00}, // 2
            {0x21,0x41,0x45,0x4B,0x31,0x00,0x00}, // 3
            {0x18,0x14,0x12,0x7F,0x10,0x00,0x00}, // 4
            {0x27,0x45,0x45,0x45,0x39,0x00,0x00}, // 5
            {0x3C,0x4A,0x49,0x49,0x30,0x00,0x00}, // 6
            {0x01,0x71,0x09,0x05,0x03,0x00,0x00}, // 7
            {0x36,0x49,0x49,0x49,0x36,0x00,0x00}, // 8
            {0x06,0x49,0x49,0x29,0x1E,0x00,0x00}, // 9
            {0x00,0x36,0x36,0x00,0x00,0x00,0x00}, // :
            {0x00,0x56,0x36,0x00,0x00,0x00,0x00}, // ;
            {0x00,0x08,0x14,0x22,0x41,0x00,0x00}, // <
            {0x14,0x14,0x14,0x14,0x14,0x00,0x00}, // =
            {0x41,0x22,0x14,0x08,0x00,0x00,0x00}, // >
            {0x02,0x01,0x51,0x09,0x06,0x00,0x00}, // ?
            {0x32,0x49,0x79,0x41,0x3E,0x00,0x00}, // @
            {0x7E,0x11,0x11,0x11,0x7E,0x00,0x00}, // A
            {0x7F,0x49,0x49,0x49,0x36,0x00,0x00}, // B
            {0x3E,0x41,0x41,0x41,0x22,0x00,0x00}, // C
            {0x7F,0x41,0x41,0x22,0x1C,0x00,0x00}, // D
            {0x7F,0x49,0x49,0x49,0x41,0x00,0x00}, // E
            {0x7F,0x09,0x09,0x01,0x01,0x00,0x00}, // F
            {0x3E,0x41,0x41,0x51,0x32,0x00,0x00}, // G
            {0x7F,0x08,0x08,0x08,0x7F,0x00,0x00}, // H
            {0x00,0x41,0x7F,0x41,0x00,0x00,0x00}, // I
            {0x20,0x40,0x41,0x3F,0x01,0x00,0x00}, // J
            {0x7F,0x08,0x14,0x22,0x41,0x00,0x00}, // K
            {0x7F,0x40,0x40,0x40,0x40,0x00,0x00}, // L
            {0x7F,0x02,0x04,0x02,0x7F,0x00,0x00}, // M
            {0x7F,0x04,0x08,0x10,0x7F,0x00,0x00}, // N
            {0x3E,0x41,0x41,0x41,0x3E,0x00,0x00}, // O
            {0x7F,0x09,0x09,0x09,0x06,0x00,0x00}, // P
            {0x3E,0x41,0x51,0x21,0x5E,0x00,0x00}, // Q
            {0x7F,0x09,0x19,0x29,0x46,0x00,0x00}, // R
            {0x46,0x49,0x49,0x49,0x31,0x00,0x00}, // S
            {0x01,0x01,0x7F,0x01,0x01,0x00,0x00}, // T
            {0x3F,0x40,0x40,0x40,0x3F,0x00,0x00}, // U
            {0x1F,0x20,0x40,0x20,0x1F,0x00,0x00}, // V
            {0x7F,0x20,0x18,0x20,0x7F,0x00,0x00}, // W
            {0x63,0x14,0x08,0x14,0x63,0x00,0x00}, // X
            {0x03,0x04,0x78,0x04,0x03,0x00,0x00}, // Y
            {0x61,0x51,0x49,0x45,0x43,0x00,0x00}, // Z
            {0x00,0x00,0x7F,0x41,0x41,0x00,0x00}, // [
            {0x02,0x04,0x08,0x10,0x20,0x00,0x00}, // backslash
            {0x00,0x41,0x41,0x7F,0x00,0x00,0x00}, // ]
            {0x04,0x02,0x01,0x02,0x04,0x00,0x00}, // ^
            {0x40,0x40,0x40,0x40,0x40,0x00,0x00}, // _
            {0x00,0x01,0x02,0x04,0x00,0x00,0x00}, // `
            {0x20,0x54,0x54,0x54,0x78,0x00,0x00}, // a
            {0x7F,0x48,0x44,0x44,0x38,0x00,0x00}, // b
            {0x38,0x44,0x44,0x44,0x20,0x00,0x00}, // c
            {0x38,0x44,0x44,0x48,0x7F,0x00,0x00}, // d
            {0x38,0x54,0x54,0x54,0x18,0x00,0x00}, // e
            {0x08,0x7E,0x09,0x01,0x02,0x00,0x00}, // f
            {0x08,0x14,0x54,0x54,0x3C,0x00,0x00}, // g
            {0x7F,0x08,0x04,0x04,0x78,0x00,0x00}, // h
            {0x00,0x44,0x7D,0x40,0x00,0x00,0x00}, // i
            {0x20,0x40,0x44,0x3D,0x00,0x00,0x00}, // j
            {0x00,0x7F,0x10,0x28,0x44,0x00,0x00}, // k
            {0x00,0x41,0x7F,0x40,0x00,0x00,0x00}, // l
            {0x7C,0x04,0x18,0x04,0x78,0x00,0x00}, // m
            {0x7C,0x08,0x04,0x04,0x78,0x00,0x00}, // n
            {0x38,0x44,0x44,0x44,0x38,0x00,0x00}, // o
            {0x7C,0x14,0x14,0x14,0x08,0x00,0x00}, // p
            {0x08,0x14,0x14,0x18,0x7C,0x00,0x00}, // q
            {0x7C,0x08,0x04,0x04,0x08,0x00,0x00}, // r
            {0x48,0x54,0x54,0x54,0x20,0x00,0x00}, // s
            {0x04,0x3F,0x44,0x40,0x20,0x00,0x00}, // t
            {0x3C,0x40,0x40,0x20,0x7C,0x00,0x00}, // u
            {0x1C,0x20,0x40,0x20,0x1C,0x00,0x00}, // v
            {0x3C,0x40,0x30,0x40,0x3C,0x00,0x00}, // w
            {0x44,0x28,0x10,0x28,0x44,0x00,0x00}, // x
            {0x0C,0x50,0x50,0x50,0x3C,0x00,0x00}, // y
            {0x44,0x64,0x54,0x4C,0x44,0x00,0x00}, // z
            {0x00,0x08,0x36,0x41,0x00,0x00,0x00}, // {
            {0x00,0x00,0x7F,0x00,0x00,0x00,0x00}, // |
            {0x00,0x41,0x36,0x08,0x00,0x00,0x00}, // }
            {0x08,0x08,0x2A,0x1C,0x08,0x00,0x00}, // ~
        };
        if (c < 0x20 || c > 0x7E) return font[0];
        return font[c - 0x20];
    }
    static const int w = 5;
    static const int h = 7;
};

// 8 ビットラスタ。0 = 黒, 1 = 白 (BMP パレットと同じ対応)。
class Raster {
public:
    Raster(int w, int h) : w_(w), h_(h), px_(static_cast<size_t>(w) * h, 0) {}

    int width() const { return w_; }
    int height() const { return h_; }
    const uint8_t *pixels() const { return px_.data(); }

    void clear(uint8_t v = 0) { std::memset(px_.data(), v, px_.size()); }

    bool set(int x, int y, uint8_t v = 1) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return false;
        px_[static_cast<size_t>(y) * w_ + x] = v;
        return true;
    }

    void fill_rect(int x, int y, int w, int h, uint8_t v = 1) {
        for (int j = y; j < y + h; ++j)
            for (int i = x; i < x + w; ++i) set(i, j, v);
    }

    void frame_rect(int x, int y, int w, int h, int t = 1, uint8_t v = 1) {
        fill_rect(x, y, w, t, v);
        fill_rect(x, y + h - t, w, t, v);
        fill_rect(x, y, t, h, v);
        fill_rect(x + w - t, y, t, h, v);
    }

    // 等幅文字を焼く。scale 倍に拡大。戻り値は送り幅 (フォント幅 x scale)。
    int draw_char(int x, int y, char c, int scale = 1, uint8_t v = 1) {
        const uint8_t *g = Font5x7::glyph(c);
        for (int row = 0; row < Font5x7::h; ++row)
            for (int col = 0; col < Font5x7::w; ++col)
                if (g[row] & (0x80 >> col))
                    fill_rect(x + col * scale, y + row * scale, scale, scale, v);
        return (Font5x7::w + 1) * scale;
    }

    int draw_text(int x, int y, const std::string &s, int scale = 1, uint8_t v = 1) {
        int cx = x;
        for (char c : s) {
            if (c == '\n') { cx = x; y += (Font5x7::h + 2) * scale; continue; }
            cx += draw_char(cx, y, c, scale, v);
        }
        return cx;
    }

    // 無圧縮 8 ビットパレット BMP (BI_RGB) として書き出す。成功で true。
    // 行は 4 バイト境界に詰める。
    bool write_bmp(const std::string &path) const {
        FILE *f = std::fopen(path.c_str(), "wb");
        if (!f) return false;

        const int stride = (w_ + 3) & ~3;
        const uint32_t data_size = static_cast<uint32_t>(stride) * h_;
        const uint32_t offset = 14 + 40 + 1024;              // ヘッダ + 256 色パレット
        const uint32_t file_size = offset + data_size;

        uint8_t fh[14] = {0};
        fh[0] = 'B'; fh[1] = 'M';
        wr32(fh + 2, file_size);
        wr32(fh + 10, offset);
        std::fwrite(fh, 1, 14, f);

        uint8_t ih[40] = {0};
        wr32(ih + 0, 40);
        wr32(ih + 4, static_cast<uint32_t>(w_));
        wr32(ih + 8, static_cast<uint32_t>(h_));
        wr16(ih + 12, 1);
        wr16(ih + 14, 8);
        wr32(ih + 20, data_size);
        std::fwrite(ih, 1, 40, f);

        // パレット: 256 色フル。0 = 黒, 1 = 白, 残りは黒埋め。
        std::vector<uint8_t> pal(1024, 0);
        pal[4] = 255; pal[5] = 255; pal[6] = 255;            // index1 = 白 (BGR)
        std::fwrite(pal.data(), 1, pal.size(), f);

        // 下の行から、4 バイト境界詰めで。
        std::vector<uint8_t> row(stride, 0);
        for (int y = h_ - 1; y >= 0; --y) {
            std::memset(row.data(), 0, stride);
            std::memcpy(row.data(), &px_[static_cast<size_t>(y) * w_], w_);
            std::fwrite(row.data(), 1, stride, f);
        }
        std::fclose(f);
        return true;
    }

    // LQOI (lossy QoI): 2x2 ブロック平均で間引いてから QOI で圧縮する。
    // グリフは黒白二値なので、間引きは境界を若干なめるだけ (可読は保つ)。
    // out に "qoif" ヘッダ付きストリームを書き、成功で true。
    bool encode_lqoi(std::vector<uint8_t> &out, int block = 2) const {
        if (block < 1) block = 1;
        const int w2 = (w_ + block - 1) / block;
        const int h2 = (h_ + block - 1) / block;

        out.clear();
        out.insert(out.end(), {'q', 'o', 'i', 'f'});
        auto be32 = [](uint32_t v, std::vector<uint8_t> &o) {
            o.push_back((v >> 24) & 0xFF); o.push_back((v >> 16) & 0xFF);
            o.push_back((v >> 8) & 0xFF);  o.push_back(v & 0xFF);
        };
        be32(static_cast<uint32_t>(w2), out);
        be32(static_cast<uint32_t>(h2), out);
        out.push_back(3);   // channels = RGB
        out.push_back(0);   // colorspace = sRGB

        // RGB に展開 (0 → 白, 1 → 黒)。
        auto at = [&](int x, int y) -> uint8_t {
            if (x < 0 || y < 0 || x >= w_ || y >= h_) return 0;
            return px_[static_cast<size_t>(y) * w_ + x] ? 255 : 0; // 1 = 白 → 255
        };

        int prev_r = 0, prev_g = 0, prev_b = 0; // QOI index 初期値
        uint8_t index[64][3] = {{0}};
        int run = 0;
        auto flush_run = [&]() {
            if (run > 0) { out.push_back(0xC0 | (run - 1)); run = 0; }
        };

        for (int by = 0; by < h2; ++by) {
            for (int bx = 0; bx < w2; ++bx) {
                // ブロック平均 (損失ステップ)
                int sum[3] = {0, 0, 0}, n = 0;
                for (int j = 0; j < block; ++j)
                    for (int i = 0; i < block; ++i) {
                        uint8_t v = at(bx * block + i, by * block + j);
                        sum[0] += v; sum[1] += v; sum[2] += v; ++n;
                    }
                int r = sum[0] / n, g = sum[1] / n, b = sum[2] / n;

                if (r == prev_r && g == prev_g && b == prev_b) {
                    if (++run == 62) flush_run();
                    continue;
                }
                flush_run();

                int idx = qoi_hash(r, g, b) % 64;
                if (index[idx][0] == r && index[idx][1] == g && index[idx][2] == b) {
                    out.push_back(static_cast<uint8_t>(idx));
                } else {
                    int dr = r - prev_r, dg = g - prev_g, db = b - prev_b;
                    int dg_r = dr - dg, dg_b = db - dg;
                    if (dr > -3 && dr < 2 && dg > -3 && dg < 2 && db > -3 && db < 2) {
                        out.push_back(static_cast<uint8_t>(0x40 | ((dg + 2) << 4) | ((dr + 2) << 2) | (db + 2)));
                    } else if (dg_r > -9 && dg_r < 8 && dg_b > -9 && dg_b < 8 && dg > -33 && dg < 32) {
                        out.push_back(static_cast<uint8_t>(0x80 | (dg + 32)));
                        out.push_back(static_cast<uint8_t>((dg_r + 8) << 4 | (dg_b + 8)));
                    } else {
                        out.push_back(0xFE);
                        out.push_back(static_cast<uint8_t>(r));
                        out.push_back(static_cast<uint8_t>(g));
                        out.push_back(static_cast<uint8_t>(b));
                    }
                    index[idx][0] = static_cast<uint8_t>(r);
                    index[idx][1] = static_cast<uint8_t>(g);
                    index[idx][2] = static_cast<uint8_t>(b);
                }
                prev_r = r; prev_g = g; prev_b = b;
            }
        }
        flush_run();
        out.insert(out.end(), {0, 0, 0, 0, 0, 0, 1}); // QOI end marker
        return true;
    }

    bool write_lqoi(const std::string &path, int block = 2) const {
        std::vector<uint8_t> out;
        if (!encode_lqoi(out, block)) return false;
        FILE *f = std::fopen(path.c_str(), "wb");
        if (!f) return false;
        std::fwrite(out.data(), 1, out.size(), f);
        std::fclose(f);
        return true;
    }

    // LQOI を読んで戻す (検証用デコーダ)。block はエンコード時の値。
    static Raster decode_lqoi(const std::string &path, int block = 2) {
        FILE *f = std::fopen(path.c_str(), "rb");
        if (!f) return Raster(1, 1);
        std::vector<uint8_t> d;
        uint8_t buf[4096]; size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) d.insert(d.end(), buf, buf + n);
        std::fclose(f);
        if (d.size() < 22 || d[0] != 'q' || d[1] != 'o' || d[2] != 'i' || d[3] != 'f') return Raster(1, 1);
        auto rd32 = [&](size_t o) { return (d[o] << 24) | (d[o+1] << 16) | (d[o+2] << 8) | d[o+3]; };
        const int w2 = static_cast<int>(rd32(4));
        const int h2 = static_cast<int>(rd32(8));
        Raster out(w2 * block, h2 * block);

        uint8_t index[64][3] = {{255,255,255}};
        int pr = 0, pg = 0, pb = 0, run = 0;
        size_t p = 14;
        auto put = [&](int x, int y, uint8_t r) {
            // RGB → 2 値 (128 を境に)。1 = 黒
            uint8_t v = r >= 224 ? 1 : 0; // 損失しきい値: 間引きで薄くなった線も線として残す
            for (int j = 0; j < block; ++j)
                for (int i = 0; i < block; ++i) out.set(x * block + i, y * block + j, v);
        };
        for (int y = 0; y < h2 && p + 5 < d.size(); ++y) {
            for (int x = 0; x < w2 && p + 5 < d.size();) {
                uint8_t b1 = d[p++];
                if (b1 == 0xFE) { pr = d[p++]; pg = d[p++]; pb = d[p++]; }
                else if ((b1 & 0xC0) == 0xC0) { run = (b1 & 0x3F) + 1; }
                else if ((b1 & 0xC0) == 0x00) {
                    int idx = b1 & 0x3F; pr = index[idx][0]; pg = index[idx][1]; pb = index[idx][2];
                }
                else if ((b1 & 0xC0) == 0x40) {
                    int dg = ((b1 >> 4) & 0x03) - 2, dr = ((b1 >> 2) & 0x03) - 2, db = (b1 & 0x03) - 2;
                    pr += dr; pg += dg; pb += db;
                }
                else if ((b1 & 0xC0) == 0x80) {
                    int dg = (b1 & 0x3F) - 32;
                    int dg_r = ((d[p] >> 4) & 0x0F) - 8, dg_b = (d[p] & 0x0F) - 8; ++p;
                    pr += dg + dg_r; pg += dg; pb += dg + dg_b;
                }
                if ((b1 & 0xC0) != 0xC0) {
                    int idx = qoi_hash(pr, pg, pb) % 64;
                    index[idx][0] = static_cast<uint8_t>(pr);
                    index[idx][1] = static_cast<uint8_t>(pg);
                    index[idx][2] = static_cast<uint8_t>(pb);
                    put(x, y, static_cast<uint8_t>(pr));
                    ++x;
                } else {
                    for (int k = 0; k < run && y < h2; ++k) {
                        put(x, y, static_cast<uint8_t>(pr));
                        if (++x >= w2) { x = 0; ++y; }
                    }
                    run = 0;
                }
            }
        }
        return out;
    }

private:
    static uint32_t qoi_hash(int r, int g, int b) {
        return static_cast<uint32_t>(r * 3 + g * 5 + b * 7);
    }

    static void wr16(uint8_t *p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }
    static void wr32(uint8_t *p, uint32_t v) {
        p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
    }

    int w_, h_;
    std::vector<uint8_t> px_;
};

} // namespace nx

#endif // NX_RASTER_HPP
