#ifndef NX_JUMP_HPP
#define NX_JUMP_HPP

/*
 * nx_jump — 実 HTML 例からジャンプ率を検証する。
 *
 * なぜ要るか:
 *   「HTML を実際の例から学習する」の実測側。実ページのタグ階層と
 *   文字サイズを事実 (TSV) として残し、見出し/本文の比率 (ジャンプ率)
 *   を出す。絵で見るだけでは判断が残らないので、部品 (data-* 属性つき
 *   SVG) として出す。tpl-cpp --svg と同じ往復の形。
 *
 * データの形 (TSV, 1 行 = 1 要素):
 *   ファイル \t タグ \t 文字サイズ(px) \t 見出し段(1-6, 本文は 0)
 *   例: page.html \t h2 \t 24 \t 2
 *
 * ジャンプ率 (日本語組版の定義):
 *   見出しの文字サイズ ÷ 本文の文字サイズ。100% = 同一、150% = 1.5 ジャンプ。
 *   目安: 120% 未満は「見出しが効いていない」、300% 超は「飛びすぎ」。
 *
 * 制限 (正直に書く):
 *   外部 CSS は読まない。font-size は inline style / <font size> /
 *   見出し段の既定比 (h1=200% … h6=75%) から出す。実ページの多くは
 *   ここで取れる比率が「段の設計」そのものなので、目的には足りる。
 */

#include <cstdio>
#include <string>
#include <vector>

/* HTML ファイル 1 枚から事実を抽出する。
   tsv_path が NULL でなければ追記する (事実は 1 か所に貯める)。
   戻り値: 抽出できた要素数 (0 は失敗)。 */
int nx_jump_extract(const char *html_path, const char *tsv_path,
                    std::string &err);

/* 抽出済み 1 枚分の事実からジャンプ率を報告する。
   svg_path が NULL でなければ部品付き SVG を書く。 */
int nx_jump_report(const char *html_path, const char *svg_path, FILE *out,
                   std::string &err);

/* 部品付き SVG の本体 (data-tag / data-size / data-jump を持つ)。 */
std::string nx_jump_svg(const char *html_path);

/* 直近に抽出した要素 (検証と GUI から読むため)。 */
struct nx_jump_el_t {
    std::string tag;
    int    level = 0;      /* 見出し段 1-6、本文 0 */
    double size_px = 0;    /* 推定文字サイズ */
    double jump = 0;       /* 見出しのみ。本文サイズに対する比 (%) */
    std::string text;      /* 先頭 40 文字 */
};
const std::vector<nx_jump_el_t> &nx_jump_last_elements();
double nx_jump_last_body_size();

#endif
