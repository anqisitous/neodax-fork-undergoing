#ifndef NX_VIEW_HPP
#define NX_VIEW_HPP

/*
 * nx_view — emulator が載せる view (app / html / pdf / pptx / txt) を
 * ウィジェットの列に読み込む。
 *
 * why:
 *   emulator のウィジェットはこれまで手組みの表 (neodax-ui.mm の
 *   kNxWidgets) か vcap.tsv の仮想キャプチャだけだった。実物の view
 *   (HTML 例 / PDF / PPTX / TXT) を同じ表に載せられるようにする。
 *   AE に限らない。種類はファイルの拡張子で決める (呼ぶ側が判定しない)。
 *
 * data:
 *   ViewWidget 1 件 = emulator の 1 四角 (rect + 名前 + テキスト)
 *   txt  : 段落ごとに 1 ウィジェット
 *   html : jump と同じ抽出 (nx_jump) を使い、ブロックごとに 1 ウィジェット
 *   pdf  : ページごとに 1 ウィジェット。PDFKit で本文・寸法・タイトルも分析する
 *   pptx : スライドごとに 1 ウィジェット (unzip で slide XML の文字を取る)
 *
 * 実行経路は増やさない: 読み込みはこの 1 か所。emulator の描画も
 * neodax-ui.mm の既存の表に流し込むだけ。
 */

#include <cstddef>
#include <string>
#include <vector>

#include "../../../the2/pdf_analyzer.hpp"

namespace nxview {

enum class Kind { Unknown, Txt, Html, Pdf, Pptx };

struct Widget {
    std::string name;      /* emulator に出す名前 */
    double x = 0, y = 0, w = 0, h = 0;
    std::string text;      /* 中身の先頭 (報告用) */
};

/* PDF の分析結果は the2 の実装を共有する。 */
using PdfPage = the2_pdf::Page;
using PdfAnalysis = the2_pdf::Analysis;

Kind kind_from_path(const char *path);
const char *kind_name(Kind k);

/* PDF の本文・ページ寸法・タイトルを読み取る。macOS では PDFKit を使う。 */
bool analyze_pdf(const char *path, PdfAnalysis &out, std::string &err);

/* path の view を読み、widget 列を作る。失敗時 false。
   pdf != nullptr を指定すると、PDF の分析結果も返す。 */
bool load(const char *path, std::vector<Widget> &out, std::string &err,
          PdfAnalysis *pdf = nullptr);

} // namespace nxview

#endif
