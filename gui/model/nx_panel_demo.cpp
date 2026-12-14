// nx_panel_demo.cpp — PanelModel + Raster の最小見本。
// バックパック UI のモックを 1 枚の RLE8 BMP に焼く。依存ゼロ。
//
// 使い方: c++ -std=c++17 -I gui/model gui/model/nx_panel_demo.cpp -o /tmp/nx_panel_demo
//         /tmp/nx_panel_demo ~/Downloads/nx_panel_demo.bmp

#include "nx_raster.hpp"
#include "nx_panel.hpp"

#include <iostream>

int main(int argc, char **argv) {
    const std::string out = argc > 1 ? argv[1] : "nx_panel_demo.bmp";

    nx::PanelModel panel("BACKPACK DEMO", 220);
    panel.add_row("Files of the session:");
    panel.add_row("");
    panel.add_row("  [a] nx_raster.hpp   raster");
    panel.add_row("  [b] nx_panel.hpp    panel");
    panel.add_row("  [c] cpp to svg      ok");
    panel.add_row("  [d] svg to cpp      ok");

    // 当たり判定の見本: (x,y) を 1 点打って拾う (3 行目 = " [a] ..." の行)。
    const int hit_y = nx::PanelModel::title_h + 3 * nx::PanelModel::cell_h + 2;
    const nx::PanelCell *hit = panel.hit_test(nx::PanelModel::pad + 2, hit_y);
    if (hit) panel.pick(hit->rect.x, hit->rect.y);
    if (hit) panel.put_backpack("picked", hit->text);

    nx::Raster r(panel.width(), panel.height());
    panel.bake(r);
    if (!r.write_bmp(out)) {
        std::cerr << "write failed: " << out << "\n";
        return 1;
    }
    // LQOI (lossy QoI) でも保存し、ラウンドトリップで検証する。
    const std::string lqoi = out + ".lqoi";
    if (!r.write_lqoi(lqoi, 2)) {
        std::cerr << "lqoi write failed: " << lqoi << "\n";
        return 1;
    }
    nx::Raster back = nx::Raster::decode_lqoi(lqoi, 2);
    const std::string bmp2 = out + ".from_lqoi.bmp";
    back.write_bmp(bmp2);
    std::cout << "wrote " << out << " (" << r.width() << "x" << r.height()
              << "), picked '" << panel.selected() << "' at hit_test\n";
    std::cout << "wrote " << lqoi << " (lossy qoi) and " << bmp2 << " (roundtrip)\n";
    return 0;
}
