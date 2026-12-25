// mixed_reading.hpp — 切れ目で区切り、言語ごとに普通読み / 飛ばし読みを分ける。
//
// 流れ:
//   1. 本文を切れ目 (句点・感嘆符・疑問符・改行) で区間に割る。
//   2. 区間の言語を見る (日本語 / 英語 / 判定できない)。
//   3. 言語が変わる切れ目では、少し先 (K 区間) まで見て確かめる。
//      新しい言語が K 区間の中で続くときだけ切り替える (1 区間の混ざりでは切り替えない)。
//      判定できない区間は、今の言語のまま読む。
//   4. 日本語の区間は普通読み (文をそのまま出す)。
//      それ以外 (英語など) は飛ばし読み (回路でつながる語の鎖だけを出す)。
#ifndef KOTOBA_MIXED_READING_HPP
#define KOTOBA_MIXED_READING_HPP

#include <cstdio>
#include <string>
#include <vector>
#include "chain.hpp"

namespace mixed_reading {

enum class Lang { Ja, En, Unknown };
enum class Mode { Read, Skim };          /* 普通読み / 飛ばし読み */

/* 切れ目で割る (区切り文字は区間の末尾に残す)。UTF-8 の 3 バイトの句読点も扱う。 */
inline std::vector<std::string> split_at_boundaries(const std::string &text) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = (unsigned char)text[i];
        const int len = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
        const std::string ch = text.substr(i, (size_t)len);
        cur += ch;
        i += (size_t)len;
        const bool boundary = ch == "\n" || ch == "!" || ch == "?" ||
                              ch == "\xE3\x80\x82" ||      /* 。 */
                              ch == "\xEF\xBC\x81" ||      /* ！ */
                              ch == "\xEF\xBC\x9F";        /* ？ */
        if (boundary) { out.push_back(cur); cur.clear(); }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

/* 区間の言語。日本語 (かな・漢字) と英字を数える。少なすぎると判定しない。 */
inline Lang lang_of(const std::string &seg) {
    int ja = 0, en = 0;
    for (size_t i = 0; i < seg.size();) {
        const unsigned char c = (unsigned char)seg[i];
        if (c < 0x80) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) en++;
            i++;
        } else {
            const int len = c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4);
            if (len == 3 && c >= 0xE3 && c <= 0xE9) ja++;   /* かな・カタカナ・漢字 */
            i += (size_t)len;
        }
    }
    if (ja + en < 3) return Lang::Unknown;
    if (ja * 2 >= ja + en) return Lang::Ja;
    return Lang::En;
}

inline Mode mode_of(Lang l, Mode current) {
    if (l == Lang::Ja) return Mode::Read;
    if (l == Lang::En) return Mode::Skim;
    return current;                          /* 判定できない区間は今の読みのまま */
}

/* 区間 i から先 K 区間を見る。言語が今と違うものが続く (K 区間すべて) ときだけ true。 */
inline bool switch_confirmed(const std::vector<Lang> &langs, size_t i, size_t K, Lang now) {
    if (i + 1 >= langs.size()) return false;
    size_t seen = 0;
    for (size_t j = i + 1; j < langs.size() && seen < K; j++, seen++) {
        if (langs[j] == Lang::Unknown) continue;
        if (langs[j] == now) return false;   /* 元の言語に戻った → 切り替えない */
    }
    return seen > 0;
}

struct Result {
    std::vector<std::string> read_lines;     /* 普通読み: 文そのまま */
    std::vector<std::string> skim_lines;     /* 飛ばし読み: 回路でつながる語の鎖 */
    int switches = 0;
};

/* 本文 → 普通読み / 飛ばし読み。K は切り替えを確かめる区間数。 */
inline Result read_mixed(const std::string &body, size_t K = 3) {
    Result r;
    const std::vector<std::string> segs = split_at_boundaries(body);
    std::vector<Lang> langs;
    for (const auto &s : segs) langs.push_back(lang_of(s));

    Mode mode = Mode::Read;
    Lang now = Lang::Unknown;
    for (size_t i = 0; i < segs.size(); i++) {
        Lang target = langs[i];
        if (target != Lang::Unknown && target != now) {
            if (now == Lang::Unknown || switch_confirmed(langs, i, K, now)) {
                if (now != Lang::Unknown) r.switches++;
                now = target;
                mode = mode_of(now, mode);
            }
            /* 確かめられなかった切れ目は、今の言語のまま読む */
        } else if (now == Lang::Unknown && target == Lang::Unknown) {
            /* まだ言語が決まらない先頭の区間は、読みを決めずに飛ばす */
            continue;
        }
        if (mode == Mode::Read) {
            const bool blank = segs[i].find_first_not_of(" \t\r\n") == std::string::npos;
            if (!blank) r.read_lines.push_back(segs[i]);
        } else {
            const std::string chain = chain_of(segs[i]);
            if (!chain.empty()) r.skim_lines.push_back(chain);
        }
    }
    return r;
}

}  // namespace mixed_reading
#endif
