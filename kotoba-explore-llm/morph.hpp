// morph.hpp — 助詞で意味を区切る分かち書き。
// 「[自分 読んだ 言語 中枢]に[探索機を渡し][文章を書けるようにする。]」
// の「に / を」に当たる単語で区切り、助詞は無視する。
//
// UTF-8 の文字単位で扱う。日本語の助詞は複数バイトなので、
// バイト列ではなく文字 (UTF-8 のシーケンス) で比較する。
#ifndef KOTOBA_MORPH_HPP
#define KOTOBA_MORPH_HPP

#include <string>
#include <vector>

namespace morph {

// 区切り助詞 (この前後で文節を切る)。読みの等価な揺れも収める。
extern const std::string KUTOUTEN;
extern const std::vector<std::string> JOSHI;

// UTF-8 の 1 文字の長さ (バイト数)を先頭バイトから求める。
inline size_t utf8_char_len(unsigned char c) {
    if (c < 0x80) return 1;
    if (c < 0xE0) return 2;
    if (c < 0xF0) return 3;
    return 4;
}

// 位置 i から 1 文字 (UTF-8 シーケンス) を取り出す。
inline std::string utf8_next(const std::string& s, size_t i) {
    if (i >= s.size()) return "";
    size_t len = utf8_char_len((unsigned char)s[i]);
    if (i + len > s.size()) len = s.size() - i;
    return s.substr(i, len);
}

// ASCII の英数字かどうか (1 バイト文字に限る)。
inline bool is_ascii_alnum(const std::string& ch) {
    if (ch.size() != 1) return false;
    char c = ch[0];
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// ASCII の空白かどうか。
inline bool is_ascii_space(const std::string& ch) {
    if (ch.size() != 1) return false;
    char c = ch[0];
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

// ASCII の "_-.#/" のいずれかかどうか。
inline bool is_ascii_extra(const std::string& ch) {
    if (ch.size() != 1) return false;
    char c = ch[0];
    return c == '_' || c == '-' || c == '.' || c == '#' || c == '/';
}

// 文 → 文節リスト。各文節は助詞を除いた内容語列。
std::vector<std::string> split_clauses(const std::string& text);

// 文節 → 内容語トークン列。英数の連なりは 1 語、それ以外は 1 字ずつも許す。
std::vector<std::string> tokenize(const std::string& clause);

// テキスト → [[語…], [語…], …] の文節木素。助詞は捨てる。
std::vector<std::vector<std::string>> segment(const std::string& text);

}  // namespace morph
#endif
