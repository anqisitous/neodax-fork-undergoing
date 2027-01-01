// logic.hpp — 蓋然的論理回路。ニューラルなし。
// ゲートは「引数を持つ関数」: gate(ch, role, ctx)
//   ch   = 対象の文字 (UTF-8 の 1 文字)
//   role = 要求される役割 (head 語頭 / mid 語中 / tail 語尾 / conj 活用語尾)
//   ctx  = 状況フラグ (文節先頭か、前後の文字種、文節内位置 …)
// 統計は助詞以外の出現から取り、状況に応じて場合分けした証拠を OR 回路
// (noisy-OR: P = 1 - Π(1 - e_i)) で合成して開閉を決める。
#ifndef KOTOBA_LOGIC_HPP
#define KOTOBA_LOGIC_HPP

#include <string>
#include <vector>
#include <map>
#include <set>
#include <utility>

namespace logic {

// 役割: 語頭 / 語中 / 語尾 / 活用語尾
extern const std::vector<std::string> ROLES;

// 証拠ゼロでも論理を閉じない下限
extern const double FLOOR;

// OR 回路。証拠のリスト (0..1) を合成する: P = 1 - Π(1 - e_i)
double noisy_or(const std::vector<double>& evidences);

// AND 回路: P = Π(e_i)
double noisy_and(const std::vector<double>& evidences);

// UTF-8 の 1 文字の長さ (バイト数)を先頭バイトから求める。
inline size_t utf8_char_len(unsigned char c) {
    if (c < 0x80) return 1;
    if (c < 0xE0) return 2;
    if (c < 0xF0) return 3;
    return 4;
}

// 文字列を UTF-8 の文字 (シーケンス) に分割する。
inline std::vector<std::string> utf8_chars(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t len = utf8_char_len((unsigned char)s[i]);
        if (i + len > s.size()) len = s.size() - i;
        out.push_back(s.substr(i, len));
        i += len;
    }
    return out;
}

// 文字列の先頭 1 文字 (UTF-8)。空文字列なら空文字列。
inline std::string utf8_first(const std::string& s) {
    if (s.empty()) return "";
    size_t len = utf8_char_len((unsigned char)s[0]);
    if (len > s.size()) len = s.size();
    return s.substr(0, len);
}

// 文字列の末尾 1 文字 (UTF-8)。空文字列なら空文字列。
inline std::string utf8_last(const std::string& s) {
    if (s.empty()) return "";
    size_t i = s.size() - 1;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    return s.substr(i);
}

// 文字列から先頭 n 文字を取る (UTF-8 文字単位)。
inline std::string utf8_prefix(const std::string& s, size_t n) {
    auto chars = utf8_chars(s);
    if (n >= chars.size()) return s;
    std::string out;
    for (size_t i = 0; i < n; i++) out += chars[i];
    return out;
}

// 文字列から先頭 n 文字を除いた残り (UTF-8 文字単位)。
inline std::string utf8_suffix(const std::string& s, size_t n) {
    auto chars = utf8_chars(s);
    if (n >= chars.size()) return "";
    std::string out;
    for (size_t i = n; i < chars.size(); i++) out += chars[i];
    return out;
}

// 文字列が suffix で終わるかどうか (UTF-8 文字単位の比較)。
inline bool utf8_ends_with(const std::string& s, const std::string& suffix) {
    if (suffix.empty()) return true;
    if (suffix.size() > s.size()) return false;
    return s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// 文字列の長さ (UTF-8 文字単位)。
inline size_t utf8_length(const std::string& s) {
    return utf8_chars(s).size();
}

// ゲートに渡す状況 (ctx)。Python の dict に相当する。
struct GateContext {
    bool clause_head = false;   // 文節先頭か
    bool has_prev = false;      // 前の文字があるか
    std::string prev;           // 前の文字 (UTF-8)
    bool has_next = false;      // 後の文字があるか
    std::string next;           // 後の文字 (UTF-8)
    bool after_stem = false;    // 語幹の後か
};

// 文字の出現統計を保持するクラス。
class CharLogic {
public:
    CharLogic();

    // ---------- 学習 ----------
    // 語 w から統計を学ぶ。clause_head が真なら文節先頭の出現として数える。
    // conj_tail があれば、その活用語尾の文字も conj 役割として数える。
    void learn_word(const std::string& w, bool clause_head = false,
                    const std::string& conj_tail = "");

    // 共通語幹ペアから活用語尾を学ぶ。食べる/食べた → 語幹 食べ に {る,た}。
    // words: 学習に使う語のリスト。
    // 戻り値: 語幹 → 活用語尾の集合のマップ。
    const std::map<std::string, std::set<std::string>>& learn_conjugation(
        const std::vector<std::string>& words);

    // 語幹から活用形の候補をスコア順 (降順) で返す。
    // 戻り値: (活用語尾, 語のスコア) の対のリスト。
    std::vector<std::pair<std::string, double>> conjugate(const std::string& stem) const;

    // ---------- ゲート ----------
    // 文字 ch が状況 ctx のもとで役割 role を担える蓋然性 (0..1)。
    double gate(const std::string& ch, const std::string& role,
                const GateContext& ctx = {}) const;

    // 文字から要件を策定する: どの役割のゲートが開くか。
    // 戻り値: role → ゲート値 (小数第 3 位に丸める) のマップ。
    std::map<std::string, double> requirements(
        const std::string& ch, const GateContext& ctx = {}) const;

    // 語の適合度: 各文字の最良ゲートを AND で束ねる (蓋然的 AND)。
    double word_score(const std::string& w, const GateContext& ctx = {}) const;

private:
    // 役割 x 文字ごとの出現統計
    std::map<std::string, std::map<std::string, int>> pos_count_;
    // 文節先頭の文字の出現統計
    std::map<std::string, int> clause_head_count_;
    // 全体の文字出現統計 (助詞以外)
    std::map<std::string, int> char_total_;
    // 学習した語の集合
    std::set<std::string> word_set_;
    // 語幹 → 活用語尾の集合
    std::map<std::string, std::set<std::string>> conj_;
};

}  // namespace logic
#endif
