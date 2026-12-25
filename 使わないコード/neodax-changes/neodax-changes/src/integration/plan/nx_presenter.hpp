// nx_presenter.hpp — 回路の書き方を、読む側が使う spec 行に直す変換器。
//
// 新しい書き方: 「出力 : 型 = 関数(入力, 入力)」 または 「出力 : 型 = (入力, 入力)」
//   入力を受け取り、型の出力を 1 つ作る。入力のうち別の行の出力名だけが前提になる。
//   例) x : 数 = 準備(ファイル)
//       y : 数 = 計算(x, 設定)      ← x は前提、設定は外からの入力
//
// 変換先は従来の step 行 (step 名前 説明 requires: 前提)。読む側のパーサ
// (nx_tplcpp.cpp / nx_vibe_wf.cpp / nx_norm.cpp) は一切変えない。
//
// 影響範囲: この 1 ファイルと、nx_tplcpp.cpp の呼び出し 1 箇所だけ。
// 厳密に一致する行だけを変換し、それ以外 (既存の step 行・wire 行・説明文) は
// 1 文字も変えずに通す。既存の spec は変換されずに動き続ける。
#ifndef NX_PRESENTER_HPP
#define NX_PRESENTER_HPP

#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace nx_presenter {

struct Line {
    std::string out;                 /* 出力の名前 */
    std::string type;                /* 型 */
    std::string fn;                  /* 関数名 (無ければ空) */
    std::vector<std::string> ins;    /* 入力の名前 */
};

inline std::string trim(const std::string &s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) e--;
    return s.substr(b, e - b);
}

/* 名前として使えるか (空でなく、空白・記号を含まない) */
inline bool is_name(const std::string &s) {
    if (s.empty()) return false;
    for (char c : s)
        if (c == ' ' || c == '\t' || c == '(' || c == ')' || c == ',' || c == '=' || c == ':')
            return false;
    return true;
}

/* 1 行を解く。形に合わなければ false (その行は変換しない) */
inline bool parse_line(const std::string &raw, Line &r) {
    const std::string line = trim(raw);
    /* 従来の行 (step / state / goal / remind / wire / # 注釈) は触らない */
    static const char *keep[] = { "step ", "state ", "goal ", "remind ", "wire ", "#" };
    for (const char *k : keep)
        if (line.compare(0, std::char_traits<char>::length(k), k) == 0) return false;

    const size_t eq = line.find('=');
    if (eq == std::string::npos) return false;
    const std::string left = trim(line.substr(0, eq));
    const std::string right = trim(line.substr(eq + 1));

    const size_t colon = left.find(':');
    if (colon == std::string::npos) return false;
    r.out = trim(left.substr(0, colon));
    r.type = trim(left.substr(colon + 1));
    if (!is_name(r.out) || !is_name(r.type)) return false;

    /* 右辺: 関数(入力, ...) か (入力, ...) */
    if (right.size() < 2 || right.back() != ')') return false;
    const size_t open = right.find('(');
    if (open == std::string::npos) return false;
    r.fn = trim(right.substr(0, open));
    if (!r.fn.empty() && !is_name(r.fn)) return false;
    const std::string args = right.substr(open + 1, right.size() - open - 2);
    r.ins.clear();
    std::istringstream as(args);
    std::string a;
    while (std::getline(as, a, ',')) {
        a = trim(a);
        if (a.empty()) continue;
        if (!is_name(a)) return false;
        r.ins.push_back(a);
    }
    return true;
}

/* 解析結果: 変換する行、その出力名、各行の前提 (入力のうち変換行の出力名だけ) */
struct Analysis {
    std::vector<std::string> lines;
    std::vector<Line> parsed;
    std::vector<bool> is_new;
    std::vector<std::vector<std::string>> reqs;
};

inline Analysis analyze(const std::string &text) {
    Analysis a;
    {
        std::istringstream is(text);
        std::string l;
        while (std::getline(is, l)) a.lines.push_back(l);
    }
    a.parsed.resize(a.lines.size());
    a.is_new.assign(a.lines.size(), false);
    a.reqs.resize(a.lines.size());
    std::set<std::string> outputs;   /* 変換される行が出す名前 */
    for (size_t i = 0; i < a.lines.size(); i++)
        if (parse_line(a.lines[i], a.parsed[i])) {
            a.is_new[i] = true;
            outputs.insert(a.parsed[i].out);
        }
    for (size_t i = 0; i < a.lines.size(); i++) {
        if (!a.is_new[i]) continue;
        const Line &r = a.parsed[i];
        /* 前提 = 入力のうち、別の変換行が出す名前 (外からの入力は前提にしない) */
        for (const std::string &in : r.ins)
            if (in != r.out && outputs.count(in)) a.reqs[i].push_back(in);
    }
    return a;
}

/* 内部用: 従来の step 行に直す。読む側のパーサがそのまま読む (表示には使わない) */
inline std::string present_spec(const std::string &text) {
    const Analysis a = analyze(text);
    std::string out;
    for (size_t i = 0; i < a.lines.size(); i++) {
        if (!a.is_new[i]) { out += a.lines[i] + "\n"; continue; }
        const Line &r = a.parsed[i];
        std::string desc = "入力";
        for (const std::string &in : r.ins) desc += " " + in;
        desc += " 型 " + r.type;
        if (!r.fn.empty()) desc += " 関数 " + r.fn;
        std::string req;
        for (const std::string &q : a.reqs[i]) req += (req.empty() ? "" : " ") + q;
        out += "step " + r.out + " " + desc;
        if (!req.empty()) out += " requires: " + req;
        out += "\n";
    }
    return out;
}

/* 表示用: 日本語の文にする。step / requires などの書式は出さない。
   従来の行は 1 文字も変えずに通す。 */
inline std::string describe_ja(const std::string &text) {
    const Analysis a = analyze(text);
    std::string out;
    for (size_t i = 0; i < a.lines.size(); i++) {
        if (!a.is_new[i]) { out += a.lines[i] + "\n"; continue; }
        const Line &r = a.parsed[i];
        std::string s = r.out + " は " + r.type + " の値。";
        if (!r.ins.empty()) {
            std::string ins;
            for (const std::string &in : r.ins) ins += (ins.empty() ? "" : "、") + in;
            s += ins + " から";
        }
        s += r.fn.empty() ? "作る。" : r.fn + "で作る。";
        if (!a.reqs[i].empty()) {
            std::string req;
            for (const std::string &q : a.reqs[i]) req += (req.empty() ? "" : "、") + q;
            s += req + " を前提にする。";
        }
        out += s + "\n";
    }
    return out;
}

}  // namespace nx_presenter
#endif
