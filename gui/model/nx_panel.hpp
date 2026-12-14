// nx_panel.hpp — 文字と矩形の画面モデル (PanelModel)
//
// セルテキストを「行 x 列の矩形グリッド」として持ち、当たり判定もここで引く。
// 描画は nx_raster.hpp に任せ、状態と判定はこの 1 ファイルで完結する。
// 依存は C++ 標準ライブラリのみ。

#ifndef NX_PANEL_HPP
#define NX_PANEL_HPP

#include <string>
#include <vector>

namespace nx {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const {
        return px >= x && py >= y && px < x + w && py < y + h;
    }
};

// 1 セル = 1 行のテキスト + その矩形。バックパックの項目に相当する。
struct PanelCell {
    std::string text;
    Rect rect;
    bool selected = false;
};

// バックパック: 後で「開けられる」項目の束。
struct BackpackItem {
    std::string name;
    std::string payload;
};

class PanelModel {
public:
    // レイアウト定数 (等幅グリッド)。1 行 = cell_h、1 文字 = cell_w。
    static constexpr int cell_w = 6;   // Font5x7 幅 5 + 送り 1
    static constexpr int cell_h = 9;   // フォント高 7 + 行送り 2
    static constexpr int pad = 4;
    static constexpr int title_h = cell_h + pad * 2;

    PanelModel(const std::string &title, int width)
        : title_(title), width_(width) {
        rows_.push_back(std::vector<PanelCell>()); // 先頭行を用意
    }

    // 1 行追加。テキストは cell_w 刻みで並べる。
    void add_row(const std::string &text) {
        ensure_capacity(text);
        std::vector<PanelCell> row;
        int cx = pad;
        for (char c : text) {
            PanelCell cell;
            cell.text = std::string(1, c);
            cell.rect = Rect{cx, content_y() + static_cast<int>(rows_.size()) * cell_h, cell_w, cell_h};
            row.push_back(cell);
            cx += cell_w;
        }
        rows_.push_back(row);
    }

    // 当たり判定。窓座標 (px, py) に当たるセルを返す。無ければ nullptr。
    const PanelCell *hit_test(int px, int py) const {
        for (const auto &row : rows_)
            for (const auto &cell : row)
                if (cell.rect.contains(px, py)) return &cell;
        return nullptr;
    }

    // 選択: 当たったセルを選び、バックパックに積む。
    bool pick(int px, int py) {
        for (auto &row : rows_)
            for (auto &cell : row) {
                const bool hit = cell.rect.contains(px, py);
                cell.selected = hit;
                if (hit) { selected_text_ = cell.text; return true; }
            }
        return false;
    }

    void put_backpack(const std::string &name, const std::string &payload) {
        backpack_.push_back({name, payload});
    }

    // 描画命令をラスタに焼く (焼き手 nx_raster に渡すだけ)。
    // 色の約束: 0 = 黒, 1 = 白。
    template <class RasterT>
    void bake(RasterT &r) const {
        r.clear(1);                                   // 用紙 = 白
        r.fill_rect(0, 0, width_, title_h, 0);        // タイトル帯 = 黒
        r.draw_text(pad, pad, title_.c_str(), 1, 1);  // タイトル = 白抜き
        for (const auto &row : rows_)
            for (const auto &cell : row) {
                if (cell.selected)
                    r.fill_rect(cell.rect.x, cell.rect.y, cell.rect.w, cell.rect.h, 0);
                r.draw_text(cell.rect.x, cell.rect.y, cell.text.c_str(), 1,
                            cell.selected ? 1 : 0);
            }
        // バックパック帯 (下端)
        const int by = height() - title_h;
        r.fill_rect(0, by, width_, title_h, 0);
        std::string bp = "BACKPACK:" + selected_text_;
        r.draw_text(pad, by + pad, bp.c_str(), 1, 1);
    }

    int content_y() const { return title_h; }
    int height() const { return content_y() + static_cast<int>(rows_.size()) * cell_h + pad + title_h; }
    int width() const { return width_; }
    const std::string &selected() const { return selected_text_; }

private:
    void ensure_capacity(const std::string &text) {
        int need = pad + static_cast<int>(text.size()) * cell_w + pad;
        if (need > width_) width_ = need;
    }

    std::string title_;
    int width_;
    std::vector<std::vector<PanelCell>> rows_;
    std::vector<BackpackItem> backpack_;
    std::string selected_text_;
};

} // namespace nx

#endif // NX_PANEL_HPP
