#ifndef NX_NORM_HPP
#define NX_NORM_HPP

/*
 * nx_norm — 自然な入力を neodax が読む正規形に寄せる (正規化)。
 *
 * why:
 *   語順を交換した言い換えや英文の入力は、現状そのまま spec に渡すと
 *   別の意味のデータとして解釈される (goal html_layout 追記=残った は
 *   追記=残った と読まれる)。正規化で辞書 (tools/norm/dict.tsv) の
 *   キー/値/名前の分類に従って正規形 goal <名前> k=v に寄せる。
 *
 * 規約:
 *   実行経路は増やさない。norm は「文字列を別の文字列に変える」だけ。
 *   辞書はデータで、1 行足すだけで語を追加できる。
 *   goal 行だけを正規化し、ほかの行はそのまま通す ( limitation を明記)。
 */

#include <string>
#include <vector>

namespace nxnorm {

struct Dict {
    std::vector<std::string> keys;   /* 正規形のキー */
    std::vector<std::string> vals;   /* 正規形の値 */
    /* 表記 → (種別, 正規形) */
    std::vector<std::pair<std::string, std::pair<std::string, std::string>>> map;
};

Dict load_dict(const char *path);

/* 1 行を正規化する。goal 行でキーと値が両方決まれば正規形に寄せ、
   決まらなければ元の行をそのまま返す。
   state / step 行の k=v も辞書で分類して寄せる (requires の順は保つ)。 */
std::string normalize_line(const Dict &d, const std::string &line);

/* その行が neodax に読める形 (先頭語が state/goal/step で k=v を持つ) か。
   自分で読める文かのセルフチェックに使う。 */
bool readable(const std::string &line);
std::string normalize_line(const Dict &d, const std::string &line);

/* ファイル全体。1 行ずつ normalize_line を通す。 */
std::string normalize_text(const Dict &d, const std::string &text);

} // namespace nxnorm

#endif
