// morph.cpp — 助詞で意味を区切る分かち書きの実装。
#include "morph.hpp"

namespace morph {

const std::string KUTOUTEN = "、。！？!?\n";

const std::vector<std::string> JOSHI = {
    "において", "について", "としても", "ならば", "からは", "までも",
    "によって", "としては", "への", "には", "では", "では",
    "の", "に", "へ", "を", "が", "は", "で", "と", "も", "や", "か",
    "から", "より", "って", "た", "だ", "ば", "ね", "よ", "な",
};

// 文字 ch が KUTOUTEN に含まれるかどうか。
static bool is_kutouten(const std::string& ch) {
    return KUTOUTEN.find(ch) != std::string::npos;
}

// 位置 i から JOSHI のいずれかがマッチするか。マッチした長さを返し、しなければ 0。
static size_t match_joshi(const std::string& text, size_t i) {
    for (const auto& j : JOSHI) {
        if (text.compare(i, j.size(), j) == 0) return j.size();
    }
    return 0;
}

// 文 → 文節リスト。各文節は助詞を除いた内容語列。
std::vector<std::string> split_clauses(const std::string& text) {
    std::vector<std::string> out;
    std::string buf;
    size_t i = 0;
    while (i < text.size()) {
        std::string ch = utf8_next(text, i);
        if (is_kutouten(ch)) {
            if (!buf.empty()) {
                // strip: 前後の空白を除去
                size_t b = 0, e = buf.size();
                while (b < e && is_ascii_space(buf.substr(b, 1))) b++;
                while (e > b && is_ascii_space(buf.substr(e - 1, 1))) e--;
                std::string trimmed = buf.substr(b, e - b);
                if (!trimmed.empty()) out.push_back(trimmed);
                buf.clear();
            }
            i += ch.size();
            continue;
        }
        size_t jlen = match_joshi(text, i);
        if (jlen > 0) {
            // 助詞の直前に日本語があるときだけ区切る (英単語の途中を守る)
            if (!buf.empty()) {
                size_t b = 0, e = buf.size();
                while (b < e && is_ascii_space(buf.substr(b, 1))) b++;
                while (e > b && is_ascii_space(buf.substr(e - 1, 1))) e--;
                std::string trimmed = buf.substr(b, e - b);
                if (!trimmed.empty()) out.push_back(trimmed);
                buf.clear();
            }
            i += jlen;
            continue;
        }
        buf += ch;
        i += ch.size();
    }
    if (!buf.empty()) {
        size_t b = 0, e = buf.size();
        while (b < e && is_ascii_space(buf.substr(b, 1))) b++;
        while (e > b && is_ascii_space(buf.substr(e - 1, 1))) e--;
        std::string trimmed = buf.substr(b, e - b);
        if (!trimmed.empty()) out.push_back(trimmed);
    }
    return out;
}

// 文節 → 内容語トークン列。英数の連なりは 1 語、それ以外は 1 字ずつも許す。
std::vector<std::string> tokenize(const std::string& clause) {
    std::vector<std::string> toks;
    std::string cur;
    size_t i = 0;
    while (i < clause.size()) {
        std::string ch = utf8_next(clause, i);
        if (is_ascii_space(ch)) {
            if (!cur.empty()) { toks.push_back(cur); cur.clear(); }
        } else if (is_ascii_alnum(ch) || is_ascii_extra(ch)) {
            cur += ch;
        } else {
            if (!cur.empty()) { toks.push_back(cur); cur.clear(); }
            toks.push_back(ch);
        }
        i += ch.size();
    }
    if (!cur.empty()) toks.push_back(cur);
    return toks;
}

// テキスト → [[語…], [語…], …] の文節木素。助詞は捨てる。
std::vector<std::vector<std::string>> segment(const std::string& text) {
    std::vector<std::vector<std::string>> segs;
    for (const auto& clause : split_clauses(text)) {
        auto toks = tokenize(clause);
        if (!toks.empty()) segs.push_back(toks);
    }
    return segs;
}

}  // namespace morph
