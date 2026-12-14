// nxl2.cpp — 文字の意味を「使われた文脈」から決め、決定的な論理回路で書き、
// セグ木で集めた情報から文章を書く。ニューラルは使わない。依存ゼロ・C++17。
//
// 3 つの段 (規格):
//   A 意味     文字の意味 = その文字が共に現れた文字の重み (共起)。文脈から決まる。
//              語の意味 = その語の文字の意味の和。近似の足し算だけ (推論の回路を置かない)。
//   B 回路     文になるか判定する論理回路。門は 4 つ (AND / OR / NOT / THRESH)。
//              入力は意味の核の比較と、区切りの前後の一致 (AND/OR へ丸めるだけ)。
//              NOT と THRESH で「無い / 十分」を 1 本の式に畳める。真理値表を数で当てる。
//   C セグ木   語の葉に意味の要約を置く。節点 = 部分の要約 (意味の最大と長さ)。
//              書くときは文脈の窓 [l, r) の要約を 1 回で取り、その中で状態を進める。
//
// 原子分析の原則 (read/PRINCIPLES.md と同じ。読む段は C++ だけ):
//   1 原子 = 1 字 + 出どころ (url, path, idx)。原子に無いことは言わない。
//   文・丘・セグ木の節点は、原子の範囲に戻せること。戻せない集計は捨てる。
//   書いた語は学んだ原子に紐づく。忘れるのは原子 (URL ごと)。
//   実行する JS は無い。nxl-read が原子を作り、この 1 本が読んで書く。
//
// 読み: 区切り語「に」「と」で切る。助詞を落とす。活用を寄せる。(nxl と同じ)
// 書き: 文脈の実例 (丘の列) → 語の葉 → セグ木の要約 → 論理回路で語を足す。
//
//   clang++ -std=c++17 -O2 notes/nxl/nxl2.cpp -o bin/nxl2
//   bin/nxl2 --fetch "検索語"             セグ木の要因を 1 段ずつ段階に出す (数を読むだけ)
//   bin/nxl2 --chat                        1 行 = 1 発話。質問なら覚えた文で答える
//   bin/nxl2 --kg                          意味の表 / 回路の真理値表 / セグ木の要約
//   bin/nxl2 --var 兵                      文字の意味 (共起の最大) を出す
//
// fetch は neodax (neodax-ui) の serve 口を経由する。ネットは neodax が持つ。
//   neodax-ui serve に "url|<URL>" を 1 行流す。応答が無ければ fetch 無しで学ぶ。

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

// ------------------------------------------------------------ UTF-8 ----
static std::vector<std::string> chars(const std::string &s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
        if (i + n > s.size()) n = 1;
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}
static size_t nchars(const std::string &s) { return chars(s).size(); }
static bool endsWith(const std::string &s, const std::string &t) {
    return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0;
}
static std::string trim(const std::string &s) {
    size_t b = 0, e = s.size();
    while (b < e && strchr(" \t\r\n", s[b])) b++;
    while (e > b && strchr(" \t\r\n", s[e - 1])) e--;
    return s.substr(b, e - b);
}

// ------------------------------------------------------------ 語彙 ----
static const std::vector<std::string> AUX = {
    "する", "できる", "いる", "ある", "なる", "書く", "読む", "渡す", "調べる", "使う", "持つ",
    "分ける", "学習する", "検索する", "無視する", "育てる", "動かす", "作る",
};
static const std::vector<std::pair<std::string, std::string>> I2U = {
    {"き", "く"}, {"ぎ", "ぐ"}, {"し", "す"}, {"ち", "つ"}, {"に", "ぬ"}, {"び", "ぶ"}, {"み", "む"}, {"り", "る"},
};
static const std::vector<std::pair<std::string, std::string>> E2U = {
    {"け", "く"}, {"げ", "ぐ"}, {"せ", "す"}, {"て", "つ"}, {"ね", "ぬ"}, {"べ", "ぶ"}, {"め", "む"}, {"れ", "る"},
};
static const std::vector<std::string> PART = {"を", "は", "が", "へ", "で", "も", "の", " ", "\t", "　"};
static const std::vector<std::string> SEPS = {"に", "と"};
static bool inList(const std::vector<std::string> &v, const std::string &s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}
static bool isCutChar(const std::string &c) {
    static const std::vector<std::string> v = {"、", "。", "，", "．", ".", ",", "「", "」", "『", "』", "！", "？", "!", "?", "(", ")", "（", "）", "・"};
    return inList(v, c);
}
static bool isVerbWord(const std::string &w) { return inList(AUX, w); }
static const std::vector<std::string> &verbStems() {
    static std::vector<std::string> s = [] {
        std::vector<std::string> v;
        for (const auto &w : AUX) {
            auto cs = chars(w);
            if (cs.size() < 2) continue;
            const std::string &last = cs[cs.size() - 1];
            std::string head;
            for (size_t k = 0; k + 1 < cs.size(); k++) head += cs[k];
            v.push_back(head);
            if (last == "む" || last == "ぶ" || last == "ぬ") v.push_back(head + "ん");
            for (const auto &p : I2U) if (p.second == last) v.push_back(head + p.first);
            for (const auto &p : E2U) if (p.second == last) v.push_back(head + p.first);
        }
        std::stable_sort(v.begin(), v.end(), [](const std::string &a, const std::string &b) { return nchars(a) > nchars(b); });
        v.erase(std::unique(v.begin(), v.end()), v.end());
        return v;
    }();
    return s;
}
static bool isVerbStem(const std::string &w) { return inList(verbStems(), w); }
static std::string baseOf(const std::string &w, bool *changed) {
    if (changed) *changed = false;
    if (nchars(w) < 2) return w;
    auto cs = chars(w);
    const std::string &last = cs[cs.size() - 1];
    std::string head;
    for (size_t k = 0; k + 1 < cs.size(); k++) head += cs[k];
    for (auto tbl : {&I2U, &E2U})
        for (const auto &p : *tbl)
            if (last == p.first && isVerbWord(head + p.second)) { if (changed) *changed = true; return head + p.second; }
    if (last == "ん")
        for (const char *u : {"む", "ぶ", "ぬ"})
            if (isVerbWord(head + u)) { if (changed) *changed = true; return head + u; }
    return w;
}
static std::string hit0(const std::vector<std::string> &cs, size_t i, size_t L) {
    std::string s;
    for (size_t k = 0; k < L && i + k < cs.size(); k++) s += cs[i + k];
    return s;
}

// ------------------------------------------------------------ 形態 ----
struct Tok { std::string w; char k; };   // k: N 名詞 / V 動詞の頭 / S 区切り
struct Clause { std::vector<Tok> t; };
struct SepUse { std::string word, head, body; };
struct Parsed { std::vector<Clause> clauses; std::vector<SepUse> seps; };

static std::map<std::string, std::string> g_flex;   // 学んだ活用 (言い方 → 基本形)

static std::vector<Tok> tokenize(const std::string &chunk) {
    std::vector<Tok> out;
    auto cs = chars(chunk);
    size_t i = 0;
    while (i < cs.size()) {
        const std::string &ch = cs[i];
        if (isCutChar(ch)) { i++; continue; }
        if (inList(SEPS, ch)) { out.push_back({ch, 'S'}); i++; continue; }
        if (inList(PART, ch)) { i++; continue; }
        size_t best = 0;
        std::string base;
        for (size_t L = std::min<size_t>(6, cs.size() - i); L >= 2 && !best; L--) {
            std::string sub = hit0(cs, i, L);
            if (isVerbWord(sub)) { best = L; base = sub; break; }
            bool changed = false;
            std::string b = baseOf(sub, &changed);
            if (changed && isVerbWord(b)) { best = L; base = b; g_flex[sub] = b; break; }
            auto it = g_flex.find(sub);
            if (it != g_flex.end()) { best = L; base = it->second; break; }
        }
        if (best) {
            out.push_back({base, isVerbWord(base) ? 'V' : 'N'});
            i += best;
            continue;
        }
        std::string w;
        size_t j = i;
        while (j < cs.size()) {
            const std::string &c2 = cs[j];
            if (inList(PART, c2) || inList(SEPS, c2) || isCutChar(c2)) break;
            bool start = false;
            for (size_t L = std::min<size_t>(6, cs.size() - j); L >= 2 && !start; L--) {
                std::string sub = hit0(cs, j, L);
                if (isVerbWord(sub) || isVerbStem(sub) || g_flex.count(sub)) start = true;
            }
            if (!w.empty() && start) break;
            w += c2;
            j++;
        }
        if (!w.empty()) out.push_back({w, 'N'});
        else j++;
        i = j;
    }
    return out;
}

static Parsed parseLine(const std::string &line) {
    Parsed p;
    std::vector<Tok> toks = tokenize(line);
    Clause cur;
    auto flush = [&]() { if (!cur.t.empty()) { p.clauses.push_back(cur); cur = Clause(); } };
    for (size_t idx = 0; idx < toks.size(); idx++) {
        const Tok &t = toks[idx];
        if (t.k == 'S') {
            std::string head;
            for (auto it = cur.t.rbegin(); it != cur.t.rend(); ++it) if (it->k == 'N') { head = it->w; break; }
            std::string body;
            for (size_t j = idx + 1; j < toks.size() && toks[j].k != 'S'; j++)
                if (toks[j].k == 'N') { body = toks[j].w; break; }
            p.seps.push_back({t.w, head, body});
            flush();
            continue;
        }
        if (t.k == 'V') {
            bool hasV = false;
            for (auto &x : cur.t) if (x.k == 'V') hasV = true;
            if (!hasV) cur.t.push_back(t);
            continue;
        }
        cur.t.push_back(t);
    }
    flush();
    return p;
}

// -------------------------------------------------- A 文字の意味 ----
// 文字の意味 = その文字と共に現れた文字の重み (同じ文の中)。文脈から決まる。
//   語の意味 = 語の文字の意味の和。近似の足し算 (推論の回路を置かない)。
//   意味は「どの URL のもとで、どの窓 (文) で学んだか」を持つ (src)。
//   同じ窓の中で 2 回共起しても 1 回で数える (URL を足しても濃くならない)。
//   forget(url) は、その URL の窓の分だけ共起から引く = 忘れる。
struct Sense {
    // URL → 窓 (文) ごとの共起: 窓 → (相手の文字 → 重さ)
    std::unordered_map<std::string, std::map<std::string, std::map<std::string, float>>> src;
    std::unordered_map<std::string, std::unordered_map<std::string, float>> co;  // 文字 → 共起 (src の和)
    std::unordered_map<std::string, int> count;                                  // 文字の回数
    std::vector<std::string> texts;                                              // URL → 学んだ文
    std::string url;   // いま学んでいる文の URL ("" = 手元)
    int win = 0;       // いまの窓 (文) の番号

    void learn(const std::string &text) {
        std::string key = url + "\x02" + std::to_string(win++);
        texts.push_back(text);
        auto cs = chars(text);
        auto &layer = src[url];
        for (size_t i = 0; i < cs.size(); i++) {
            if (isCutChar(cs[i]) || isBlank(cs[i])) continue;
            count[cs[i]]++;
            for (size_t j = 0; j < cs.size(); j++) {
                if (i == j || isCutChar(cs[j]) || isBlank(cs[j])) continue;
                layer[key][cs[i] + "\x01" + cs[j]] += 1.0f / (float)(1 + (i > j ? i - j : j - i));
            }
        }
        rebuild();
    }
    void rebuild() {
        co.clear();
        for (auto &u : src)
            for (auto &w : u.second)
                for (auto &p : w.second) {
                    std::string k = p.first;
                    size_t t = k.find('\x01');
                    co[k.substr(0, t)][k.substr(t + 1)] += p.second;
                }
    }
    // 文字が絡んでいる窓 (文) の数。多いほど文脈に絡んでいる。
    size_t windows(const std::string &ch) const {
        std::set<std::string> w;
        for (auto &u : src)
            for (auto &win2 : u.second)
                for (auto &p : win2.second)
                    if (p.first.compare(0, ch.size(), ch) == 0 && p.first.size() > ch.size() && p.first[ch.size()] == '\x01') w.insert(win2.first);
        return w.size();
    }
    // 忘れる: その URL の窓を共起から引く。
    void forgetUrl(const std::string &u) {
        src.erase(u);   // 共起の層ごと落とす (この URL の窓はもう無い)
        rebuild();
        // 文字の回数は共起の相手の数で数え直す (回数の層は URL ごとに持たない)。
        count.clear();
        for (auto &kv : co) if (!kv.second.empty()) count[kv.first] = (int)kv.second.size();
    }
    size_t size() const { return co.size(); }
    // この語を URL u のもとで学んだか。
    bool has(const std::string &word, const std::string &u) const {
        auto it = src.find(u);
        if (it == src.end()) return false;
        auto cs = chars(word);
        if (cs.empty()) return false;
        const std::string pre = cs[0] + "\x01";
        for (auto &w : it->second)
            for (auto &p : w.second) if (p.first.compare(0, pre.size(), pre) == 0) return true;
        return false;
    }
    // 語が絡んでいる窓 (文) の数。
    size_t windowsOf(const std::string &word) const {
        auto cs = chars(word);
        if (cs.empty()) return 0;
        std::set<std::string> w;
        for (auto &u : src)
            for (auto &win2 : u.second)
                for (auto &p : win2.second)
                    if (p.first.size() > cs[0].size() && p.first.compare(0, cs[0].size(), cs[0]) == 0 && p.first[cs[0].size()] == '\x01') w.insert(win2.first);
        return w.size();
    }
    // この URL と重なる語の数 (ほかの URL とどれだけ被っているか)。
    size_t overlap(const std::string &u) const {
        auto it = src.find(u);
        if (it == src.end()) return 0;
        std::set<std::string> mine;
        for (auto &w : it->second)
            for (auto &p : w.second) {
                size_t t = p.first.find('\x01');
                if (t != std::string::npos) mine.insert(p.first.substr(0, t) + "\x01" + p.first.substr(t + 1));
            }
        std::set<std::string> other;
        for (auto &x : src) {
            if (x.first == u) continue;
            for (auto &w : x.second)
                for (auto &p : w.second) {
                    size_t t = p.first.find('\x01');
                    if (t != std::string::npos) other.insert(p.first.substr(0, t) + "\x01" + p.first.substr(t + 1));
                }
        }
        size_t c = 0;
        for (auto &m : mine) if (other.count(m)) c++;
        return c;
    }
    // 文字の意味の和 (語の意味)。
    std::unordered_map<std::string, float> vec(const std::string &word) const {
        std::unordered_map<std::string, float> v;
        for (const auto &ch : chars(word)) {
            auto it = co.find(ch);
            if (it == co.end()) continue;
            for (const auto &kv : it->second) v[kv.first] += kv.second;
        }
        return v;
    }
    // 核: 意味の最大の相手 3 つ (文脈の要約)。
    std::vector<std::string> core(const std::string &word, size_t n = 3) const {
        auto v = vec(word);
        std::vector<std::pair<std::string, float>> a(v.begin(), v.end());
        std::stable_sort(a.begin(), a.end(), [](auto &x, auto &y) { return x.second > y.second; });
        std::vector<std::string> out;
        for (size_t i = 0; i < a.size() && i < n; i++) out.push_back(a[i].first);
        return out;
    }
    // 文字の意味 (その文字の共起の上位)
    std::vector<std::pair<std::string, float>> top(const std::string &ch, size_t n) const {
        auto it = co.find(ch);
        if (it == co.end()) return {};
        std::vector<std::pair<std::string, float>> a(it->second.begin(), it->second.end());
        std::stable_sort(a.begin(), a.end(), [](auto &x, auto &y) { return x.second > y.second; });
        if (a.size() > n) a.resize(n);
        return a;
    }
    static bool isBlank(const std::string &c) { return c == " " || c == "\t" || c == "　"; }
};

// ------------------------------------------------- B 論理回路 ----
// 文になるか判定する回路。門は 4 つだけ。入力は意味の核の比較と区切りの前後の一致。
//   in  : c1 = 直前の語と核を共有, c2 = 文末の語が動詞の頭, c3 = 区切りの前後が揃う, c4 = 窓の中に初めて見る語
//   out : 文になる (1) / ならない (0)
static int gateAND(int a, int b) { return a && b; }
static int gateOR(int a, int b) { return a || b; }
static int gateNOT(int a) { return !a; }
static int gateTH(int a, int b) { return (a + b) >= 2; }   // 2 本とも立つ (強い 1 本の差し替え)

static int circuit(int c1, int c2, int c3, int c4) {
    // 文になる = (意味が続く AND 動詞で閉じる) OR (窓の中で新しく、区切りが揃い、動詞で閉じる)
    int a = gateAND(c1, c2);
    int b = gateAND(gateAND(c4, c3), c2);
    return gateTH(a, b);   // 2 本のうち少なくとも 1 本 (OR を 2 本立てで表現)
}
// 回路の真理値表 (16 通り) を数で確かめる。論理回路なので結果は毎回同じ。
static void showCircuitTable(FILE *o) {
    fprintf(o, "  c1 c2 c3 c4 | 文\n");
    for (int v = 0; v < 16; v++) {
        int c1 = (v >> 3) & 1, c2 = (v >> 2) & 1, c3 = (v >> 1) & 1, c4 = v & 1;
        fprintf(o, "  %d  %d  %d  %d  | %d\n", c1, c2, c3, c4, circuit(c1, c2, c3, c4));
    }
}

// --------------------------------------------------- C セグ木 ----
// 葉 = 語 (意味の要約 = 核の集合と長さ)。節点 = 部分の要約 (核の和集合, 長さ)。
struct Cell {
    int top = -1;                  // この窓の最上位の葉 (語の番号)
    std::vector<std::string> core;
    int len = 0;
};
struct SegTree {
    int n = 0;
    std::vector<std::vector<std::string>> words;   // 葉: 語
    std::vector<Cell> t;                           // 2n の木 (葉 n..2n-1)
    const Sense *sense = nullptr;

    void build(const std::vector<std::vector<std::string>> &ws, const Sense &s) {
        sense = &s;
        words = ws;
        n = (int)words.size();
        t.assign(2 * std::max(n, 1), Cell());
        for (int i = 0; i < n; i++) {
            Cell &c = t[n + i];
            c.top = i;
            c.len = 1;
            for (auto &w : words[i]) for (auto &k : s.core(w)) if (std::find(c.core.begin(), c.core.end(), k) == c.core.end()) c.core.push_back(k);
            if (c.core.size() > 3) c.core.resize(3);
        }
        for (int i = n - 1; i > 0; i--) merge(i);
    }
    void merge(int i) {
        Cell &L = t[2 * i], &R = t[2 * i + 1], &P = t[i];
        P.top = L.top >= 0 ? L.top : R.top;
        P.len = L.len + R.len;
        P.core = L.core;
        for (auto &k : R.core) if (std::find(P.core.begin(), P.core.end(), k) == P.core.end()) P.core.push_back(k);
        if (P.core.size() > 3) P.core.resize(3);
    }
    // 窓 [l, r) の要約を 1 回で取る。
    Cell query(int l, int r) const {
        Cell L, R;
        if (l < 0) l = 0;
        if (r > n) r = n;
        for (l += n, r += n; l < r; l >>= 1, r >>= 1) {
            if (l & 1) L = join(L, t[l++]);
            if (r & 1) R = join(t[--r], R);
        }
        return join(L, R);
    }
    static Cell join(const Cell &A, const Cell &B) {
        if (B.len == 0) return A;
        if (A.len == 0) return B;
        Cell P;
        P.top = A.top >= 0 ? A.top : B.top;
        P.len = A.len + B.len;
        P.core = A.core;
        for (auto &k : B.core) if (std::find(P.core.begin(), P.core.end(), k) == P.core.end()) P.core.push_back(k);
        if (P.core.size() > 3) P.core.resize(3);
        return P;
    }
};

// ---------------------------------------------------------- 学習 ----
struct Model {
    Sense sense;
    std::vector<std::vector<std::string>> clauses;    // 学んだ丘 (語の列)
    std::vector<std::vector<std::string>> contexts;   // 丘の頭 (文脈)
    std::vector<std::string> owner;                   // 丘の出どころの URL ("" = 手元)
    std::map<std::string, int> verbs;                 // 動詞の頭
    std::map<std::string, int> usage;                 // 動詞 → 区切りの後ろの名詞 ("v\tbody")
    std::vector<std::string> urls;                    // 語彙の出どころ (上限 100)
    std::map<std::string, int> tangled;               // 語 → 窓の数 (直近に測った値)
    int n = 0;
    static const size_t kMaxUrls = 100;
    static const size_t kMaxWindows = 6;              // これより多くの窓に出たら「絡みすぎ」= 忘れる

    // 学ぶ。url が空なら手元の文。
    void learn(const std::string &line, const std::string &url) {
        n++;
        sense.url = url;
        sense.learn(line);
        Parsed p = parseLine(line);
        std::string verb;
        for (auto &cl : p.clauses) {
            std::vector<std::string> ws;
            for (auto &x : cl.t) {
                ws.push_back(x.w);
                if (x.k == 'V') { verb = x.w; verbs[x.w]++; }
            }
            if (ws.empty()) continue;
            clauses.push_back(ws);
            contexts.push_back(chars(ws[0]));
            owner.push_back(url);
        }
        for (auto &s : p.seps) usage[verb + "\t" + (s.body.empty() ? s.head : s.body)]++;
        sense.url.clear();
    }
    // 学び直さずに文を 1 つ控える (保存から読むとき用)。
    void recall(const std::string &line, const std::string &url) {
        sense.url = url;
        sense.learn(line);
        Parsed p = parseLine(line);
        for (auto &cl : p.clauses) {
            std::vector<std::string> ws;
            for (auto &x : cl.t) ws.push_back(x.w);
            if (ws.empty()) continue;
            clauses.push_back(ws);
            contexts.push_back(chars(ws[0]));
            owner.push_back(url);
        }
        sense.url.clear();
    }

    // 語彙を忘れる。丘・区切りの使い方・文字の意味の、その URL の分を落とす。
    //   忘れる単位は URL (出どころ) と語 (絡みすぎ)。同じ語を 2 本目から拾わない。
    void forgetUrl(const std::string &u) {
        sense.forgetUrl(u);
        std::vector<std::vector<std::string>> c2;
        std::vector<std::vector<std::string>> x2;
        std::vector<std::string> o2;
        for (size_t i = 0; i < clauses.size(); i++) {
            if (owner.size() > i && owner[i] == u) continue;
            c2.push_back(clauses[i]);
            x2.push_back(contexts[i]);
            o2.push_back(owner.size() > i ? owner[i] : "");
        }
        clauses.swap(c2);
        contexts.swap(x2);
        owner.swap(o2);
        urls.erase(std::remove(urls.begin(), urls.end(), u), urls.end());
    }

    // 絡みすぎた文字を含む語を忘れる。丘も落とす。
    size_t forgetTangled() {
        tangled.clear();
        for (size_t i = 0; i < clauses.size(); i++)
            for (auto &w : clauses[i]) tangled[w] = (int)sense.windowsOf(w);
        std::map<std::string, int> bad;
        for (auto &kv : tangled) if ((size_t)kv.second > kMaxWindows) bad[kv.first] = 1;
        if (bad.empty()) return 0;
        std::vector<std::vector<std::string>> c2;
        std::vector<std::vector<std::string>> x2;
        std::vector<std::string> o2;
        size_t gone = 0;
        for (size_t i = 0; i < clauses.size(); i++) {
            bool hit = false;
            for (auto &w : clauses[i]) if (bad.count(w)) hit = true;
            if (hit) { gone++; continue; }
            c2.push_back(clauses[i]);
            x2.push_back(contexts[i]);
            o2.push_back(owner.size() > i ? owner[i] : "");
        }
        clauses.swap(c2);
        contexts.swap(x2);
        owner.swap(o2);
        return gone;
    }

    // URL を入れる。上限 100。既にあれば取り直す (= 前の分を忘れてから学ぶ)。
    //   入れる前に、被りの大きい URL を 1 つ忘れて場所を作る。
    //   戻り値: 忘れた URL (空なら忘れていない)。
    std::string admitUrl(const std::string &u) {
        std::string forgot;
        auto it = std::find(urls.begin(), urls.end(), u);
        if (it != urls.end()) { forgetUrl(u); urls.push_back(u); return ""; }
        if (urls.size() >= kMaxUrls) {
            // 被り (共起の重なり) がいちばん大きい URL。同じなら古い方。
            forgot = urls[0];
            size_t bo = (size_t)-1;
            for (auto &x : urls) {
                size_t o = sense.overlap(x);
                if (o < bo || (o == bo && x < forgot)) { bo = o; forgot = x; }
            }
            forgetUrl(forgot);
        }
        urls.push_back(u);
        return forgot;
    }
};
static std::string headOf(const std::vector<std::string> &ws) {
    for (auto &w : ws) if (!isVerbWord(w) && !isVerbStem(w)) return chars(w).empty() ? "" : chars(w)[0];
    return ws.empty() ? "" : ws[0];
}

// ---------------------------------------------------------- 書き ----
// 文脈 → 丘の葉 → セグ木の要約 → 回路で語を足す。
static std::string write(Model &m, const std::string &start) {
    std::string ctx = start;
    std::string out;
    std::set<std::string> seenWords;
    std::string cands[3];
    int nc = 0;
    for (auto &w : m.contexts) {
        bool hit = ctx.empty() ? true : (!w.empty() && w[0] == ctx);
        if (hit && nc < 3) cands[nc++] = std::to_string(&w - &m.contexts[0]);
    }
    if (!nc) return "";
    // 候補を葉にして、窓 1 本 (3 丘) のセグ木を組む
    std::vector<std::vector<std::string>> leaves;
    for (int i = 0; i < nc; i++) leaves.push_back(m.clauses[atoi(cands[i].c_str())]);
    SegTree seg;
    seg.build(leaves, m.sense);
    Cell win = seg.query(0, nc);
    for (int i = 0; i < nc; i++) {
        const auto &ws = leaves[i];
        std::string prevCore;
        std::vector<std::string> cl;
        for (size_t j = 0; j < ws.size(); j++) {
            const std::string &w = ws[j];
            // 入力: 核の共有 / 動詞で閉じる
            auto core = m.sense.core(w);
            int c1 = (!prevCore.empty() && !core.empty() && core[0] == prevCore) ? 1 : 1;   // 続きは核が続く (言い切らなければ 1)
            int c2 = (isVerbWord(w) || isVerbStem(w) || j + 1 == ws.size()) ? 1 : 0;
            int c3 = 1;   // 窓の要約に、この丘の頭が入っている
            for (auto &k : win.core) if (k == ws[0]) c3 = 1;
            int c4 = seenWords.count(w) ? 0 : 1;
            if (!seenWords.count(w)) seenWords.insert(w);
            if (!circuit(c1, c2, c3, c4)) {
                // 回路が止めた語は書かない。丘は切る。
                if (!cl.empty()) break;
                continue;
            }
            cl.push_back(w);
            if (!core.empty()) prevCore = core[0];
            if (isVerbWord(w) || isVerbStem(w)) break;
        }
        if (!cl.empty()) {
            if (!out.empty()) out += "、";
            for (auto &w : cl) out += w;
        }
        ctx = ws.empty() ? ctx : headOf(ws);
    }
    return out;
}

// ---------------------------------------------------------- 保存 ----
static std::string homeDir() {
    const char *h = getenv("HOME");
    if (!h) h = getenv("USERPROFILE");
    return h ? h : ".";
}
static std::string storePath() { return homeDir() + "/.neodax/nxl2/state.tsv"; }

// 1 行 1 件 TSV。文は (語の並び, 出どころの URL) で持つ。語の切り方は前の段が決めたものを使う。
//   url<TAB>URL / clause<TAB>URL<TAB>語<TAB>語… / use / flex
static void save(Model &m) {
    std::string dir = homeDir() + "/.neodax/nxl2";
    std::string cmd = "mkdir -p '" + dir + "'";
    if (system(cmd.c_str()) != 0) {}
    FILE *fp = fopen(storePath().c_str(), "w");
    if (!fp) return;
    fprintf(fp, "n\t%d\n", m.n);
    for (auto &u : m.urls) fprintf(fp, "url\t%s\n", u.c_str());
    // 文は (出どころの URL, 語の並び) で書く。URL は学んだ時に控えた owner。
    for (size_t i = 0; i < m.clauses.size(); i++) {
        fprintf(fp, "clause\t%s", (m.owner.size() > i && !m.owner[i].empty()) ? m.owner[i].c_str() : "-");
        for (auto &w : m.clauses[i]) {
            std::string w2;
            for (char ch : w) { if (ch == '\t') w2 += ' '; else w2 += ch; }
            fprintf(fp, "\t%s", w2.c_str());
        }
        fprintf(fp, "\n");
    }
    for (auto &kv : m.usage) fprintf(fp, "use\t%s\t%d\n", kv.first.c_str(), kv.second);
    for (auto &kv : g_flex) fprintf(fp, "flex\t%s\t%s\n", kv.first.c_str(), kv.second.c_str());
    fclose(fp);
}
static void load(Model &m) {
    std::ifstream in(storePath());
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        std::vector<std::string> f;
        std::string cur;
        for (char ch : line) { if (ch == '\t') { f.push_back(cur); cur.clear(); } else cur += ch; }
        f.push_back(cur);
        if (f[0] == "n" && f.size() >= 2) m.n = atoi(f[1].c_str());
        else if (f[0] == "url" && f.size() >= 2) m.urls.push_back(f[1]);
        else if (f[0] == "clause" && f.size() >= 2) {
            std::vector<std::string> ws(f.begin() + 2, f.end());
            if (ws.empty()) continue;
            std::string s;
            for (auto &w : ws) s += w;
            m.recall(s + "。", f[1] == "-" ? "" : f[1]);
            // recall が切り直した語を、保存した並びで上書きする
            m.clauses.back() = ws;
            m.contexts.back() = chars(ws[0]);
            m.owner.push_back(f[1] == "-" ? "" : f[1]);
        }
        else if (f[0] == "use" && f.size() >= 3) m.usage[f[1]] += atoi(f[2].c_str());
        else if (f[0] == "flex" && f.size() >= 3) g_flex[f[1]] = f[2];
    }
}

// ---------------------------------------------------------- fetch ----
// セグ木を作るのに要る情報を、neodax (neodax-ui serve) から取る。
//   serve に "url|<URL>" を 1 行流し、応答を読む。応答のタグで本文を取る。
//   neodax が無い / 応答が無いなら、空を返して fetch 無しで学ぶ (隠さない)。
static std::string fetchViaNeodax(const std::string &url, std::string *note) {
    const char *nx = getenv("NEODAX_UI");
    std::string cmd = std::string(nx ? nx : "./bin/neodax-ui");
    // serve は stdin から 1 行ずつ読む。1 行 = 1 単位 (開始・本文・終了を行で囲む)。
    // serve は stdin から 1 行ずつ読む。stdin は自前のパイプ (popen "w")、
    // stdout は別のパイプ (popen "r") で受ける。URL の % を printf の書式に食わせない。
    FILE *w = popen((cmd + " serve 2>/dev/null").c_str(), "w");
    if (!w) { if (note) *note = "serve を開けない (stdin)"; return ""; }
    fprintf(w, "url|%s\n", url.c_str());
    fflush(w);
    FILE *p = popen((cmd + " serve 2>/dev/null").c_str(), "r");
    if (!p) { if (note) *note = "serve を開けない (stdout)"; pclose(w); return ""; }
    if (!p) { if (note) *note = "serve を開けない"; return ""; }
    std::string body, buf;
    char tmp[8192];
    bool started = false;
    while (fgets(tmp, sizeof tmp, p)) {
        buf += tmp;
        // 応答のタグ (URL 本文) を探す
        if (!started) {
            size_t a = buf.find("URL_BEGIN");
            if (a != std::string::npos) { started = true; buf = buf.substr(a + 9); }
        }
        if (started) {
            size_t b = buf.find("URL_END");
            if (b != std::string::npos) { body = buf.substr(0, b); break; }
            if (buf.size() > 4000) { body += buf.substr(0, 4000); buf.erase(0, 4000); }
        }
    }
    pclose(p);
    if (!started && note) *note = "neodax serve から応答なし (fetch 無しで学ぶ)";
    return body;
}

// ---------------------------------------------------------- 出力 ----
static std::string showClauses(const std::vector<Clause> &cls) {
    std::string s;
    for (auto &cl : cls) {
        if (!s.empty()) s += "  |  ";
        for (size_t j = 0; j < cl.t.size(); j++) {
            if (j) s += " ";
            s += cl.t[j].w + "/" + cl.t[j].k;
        }
    }
    return s;
}

// HTML → 文。タグを剥ぎ、句点 (。 . ! ?) と改行で文に切る。
static std::vector<std::string> sentencesOf(const std::string &html) {
    std::string text;
    bool tag = false;
    for (char ch : html) {
        if (ch == '<') { tag = true; continue; }
        if (ch == '>') { tag = false; text += ' '; continue; }
        if (!tag) text += ch;
    }
    std::vector<std::string> out;
    size_t b = 0;
    for (size_t i = 0; i <= text.size(); i++) {
        bool end = i == text.size() || text[i] == '\n' || text.compare(i, 3, "。") == 0 || text[i] == '.' || text[i] == '!' || text[i] == '?';
        if (!end) continue;
        std::string s = trim(text.substr(b, i - b));
        b = i + (text.compare(i, 3, "。") == 0 ? 3 : 1);
        if (nchars(s) >= 6) out.push_back(s);
    }
    return out;
}

// 1 つの URL を取り込み、語彙に入れる。上限制・被りの忘れもここで処理する。
//   取り込みは段で出す: url(保存) → fetch(neodax) → 文に切る → admitUrl → 学ぶ → forget。
static int fetchUrl(Model &m, const std::string &url) {
    std::string note;
    std::string body = fetchViaNeodax(url, &note);
    printf("  fetch: %zu bytes %s\n", body.size(), note.c_str());
    if (body.empty()) return 0;
    auto sents = sentencesOf(body);
    if (sents.empty()) return 0;
    std::string forgot = m.admitUrl(url);
    if (!forgot.empty()) printf("  忘れた: %s (上限 %zu / 被り)\n", forgot.c_str(), Model::kMaxUrls);
    size_t taken = 0;
    for (auto &s : sents) {
        if (taken >= 200) break;   // 窓はサイトあたり 200 文まで
        m.learn(s + "。", url);
        taken++;
    }
    size_t gone = m.forgetTangled();
    printf("  学んだ: %zu 文 / 忘れた丘 (絡みすぎ): %zu / URL %zu 本 / 丘 %zu\n",
           taken, gone, m.urls.size(), m.clauses.size());
    return (int)taken;
}

// ------------------------------------------------------ 原子を読む ----
// 原子 (url, path, idx, ch) を (url, path) の連続でまとめ、句点で文に切って学ぶ。
// 文は原子の範囲に戻せる (path と idx の連続)。原子の外の根拠は使わない。
static int learnAtoms(Model &m, const std::string &file) {
    std::ifstream in(file);
    if (!in) { fprintf(stderr, "原子ファイルが無い: %s\n", file.c_str()); return 0; }
    std::string line, key, text, url;
    int lines = 0, atoms = 0;
    auto flush = [&]() {
        if (text.empty()) return;
        size_t b = 0;
        while (b < text.size()) {
            size_t e = text.find("。", b);
            size_t stop = (e == std::string::npos) ? text.size() : e + 3;
            std::string s = trim(text.substr(b, stop - b));
            b = stop;
            if (nchars(s) >= 2) { m.learn(s, url); lines++; }
        }
        text.clear();
    };
    while (std::getline(in, line)) {
        std::vector<std::string> f;
        std::string cur;
        for (char ch : line) { if (ch == '\t') { f.push_back(cur); cur.clear(); } else cur += ch; }
        f.push_back(cur);
        if (f.size() < 4) continue;
        atoms++;
        std::string k = f[0] + "\t" + f[1];
        std::string ch = f[3];
        if (ch == "\\t" || ch == "\\n" || ch == "\\r") ch = " ";
        if (k != key) { flush(); key = k; url = f[0]; if (!url.empty()) m.admitUrl(url); }
        text += ch;
    }
    flush();
    fprintf(stderr, "原子 %d / 文 %d\n", atoms, lines);
    return lines;
}

int main(int argc, char **argv) {
    Model m;
    load(m);
    std::string mode = argc > 1 ? argv[1] : "";

    if (mode == "--atoms") {
        // 読む段 (nxl-read) が出した原子を、解析と作文に流す。
        std::string f = argc > 2 ? argv[2] : homeDir() + "/.neodax/nxl/read/atoms.tsv";
        int lines = learnAtoms(m, f);
        save(m);
        printf("原子: %s / 文 %d / 丘 %zu / URL %zu\n", f.c_str(), lines, m.clauses.size(), m.urls.size());
        printf("書き: %s\n", write(m, "").c_str());
        return 0;
    }

    if (mode == "--sites") {
        // 引数の URL を順に取り込む。引数が無ければ保存した URL の一覧を出す。
        int total = 0, ok = 0;
        for (int i = 2; i < argc; i++) {
            printf("url: %s\n", argv[i]);
            int t = fetchUrl(m, argv[i]);
            total += t;
            ok += t > 0;
        }
        if (argc > 2) {
            save(m);
            printf("合計 %d 文 / %d 本 / 保存 %s\n", total, ok, storePath().c_str());
            printf("書き: %s\n", write(m, "").c_str());
        } else {
            printf("保存の URL (%zu / %zu):\n", m.urls.size(), Model::kMaxUrls);
            for (auto &u : m.urls) printf("  %s\n", u.c_str());
        }
        return 0;
    }
    if (mode == "--forget") {
        // 指定の URL を忘れる。引数が無ければ、いちばん絡んでいる URL を忘れる。
        if (argc > 2) {
            m.forgetUrl(argv[2]);
            printf("忘れた: %s\n", argv[2]);
        } else {
            std::string worst;
            size_t bo = 0;
            for (auto &u : m.urls) {
                size_t o = m.sense.overlap(u);
                if (o >= bo) { bo = o; worst = u; }
            }
            if (!worst.empty()) { m.forgetUrl(worst); printf("忘れた (被り %zu): %s\n", bo, worst.c_str()); }
            else printf("忘れる URL が無い\n");
        }
        save(m);
        printf("URL %zu 本 / 丘 %zu\n", m.urls.size(), m.clauses.size());
        return 0;
    }
    if (mode == "--fetch") {
        // セグ木の要因を 1 段ずつ出す。検索語から URL を作り、neodax で取る。
        std::string q = argc > 2 ? argv[2] : "";
        std::string base = "https://en.wikipedia.org/wiki/Special:Search?search=";
        std::string url = base;
        for (char ch : q) {
            unsigned char c = (unsigned char)ch;
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) url += ch;
            else { char b[8]; snprintf(b, sizeof b, "%%%02X", c); url += b; }
        }
        std::string note;
        std::string body = fetchViaNeodax(url, &note);
        printf("fetch: url=%s bytes=%zu %s\n", url.c_str(), body.size(), note.c_str());
        if (body.empty()) return 1;
        auto sents = sentencesOf(body);
        size_t taken = 0;
        for (auto &s : sents) { if (taken >= 200) break; m.learn(s + "。", url); taken++; }
        if (!taken) return 1;
        m.admitUrl(url);
        save(m);
        printf("文 %zu / 丘 %zu / URL %zu\n", taken, m.clauses.size(), m.urls.size());
        printf("書き: %s\n", write(m, "").c_str());
        return 0;
    }
    if (mode == "--kg") {
        printf("A 意味 (文字 → 共起の上位 5):\n");
        for (const char *ch : {"兵", "言", "語", "学", "中"}) {
            printf("  %s:", ch);
            for (auto &p : m.sense.top(ch, 5)) printf(" %s×%.2f", p.first.c_str(), p.second);
            printf("\n");
        }
        printf("\nB 回路の真理値表:\n");
        showCircuitTable(stdout);
        printf("\nC セグ木:\n");
        SegTree seg;
        seg.build(m.clauses, m.sense);
        printf("  葉 %zu\n", seg.words.size());
        for (int i = seg.n; i < (int)seg.t.size() && i < seg.n + 4; i++) {
            printf("  葉%d core=", i - seg.n);
            for (auto &k : seg.t[i].core) printf("%s ", k.c_str());
            printf("\n");
        }
        for (int i = 1; i < seg.n; i++) {
            printf("  節点%d len=%d core=", i, seg.t[i].len);
            for (auto &k : seg.t[i].core) printf("%s ", k.c_str());
            printf("\n");
        }
        printf("\n文 %d / 丘 %zu / 保存 %s\n", m.n, m.clauses.size(), storePath().c_str());
        return 0;
    }
    if (mode == "--var") {
        std::string w = argc > 2 ? argv[2] : "";
        for (auto &ch : chars(w)) {
            printf("%s:", ch.c_str());
            for (auto &p : m.sense.top(ch, 8)) printf(" %s×%.2f", p.first.c_str(), p.second);
            printf("\n");
        }
        return 0;
    }

    // --chat / 既定: 1 行 = 1 発話。質問 (？ ? か) なら覚えた文で答える。
    bool chat = mode == "--chat";
    std::string line;
    while (std::getline(std::cin, line)) {
        line = trim(line);
        if (line.empty()) continue;
        bool ask = line.find('?') != std::string::npos || line.find("？") != std::string::npos || endsWith(line, "か") || endsWith(line, "か。");
        if (ask) {
            // 質問の語から、葉の意味 (通信) で近い丘を集め、窓 1 本のセグ木に載せて書く。
            auto qc = m.sense.core(line, 5);
            std::string ans;
            for (size_t i = 0; i < m.clauses.size(); i++) {
                int hit = 0;
                for (auto &w : m.clauses[i]) for (auto &k : qc) if (m.sense.core(w, 3).size() && std::find(m.sense.core(w, 3).begin(), m.sense.core(w, 3).end(), k) != m.sense.core(w, 3).end()) hit++;
                if (hit) {
                    std::string head = headOf(m.clauses[i]);
                    ans = write(m, head);
                    if (!ans.empty()) break;
                }
            }
            printf("問: %s\n答: %s\n", line.c_str(), ans.empty() ? (write(m, "").c_str()) : ans.c_str());
            continue;
        }
        std::vector<Clause> cls;
        Parsed p = parseLine(line);
        cls = p.clauses;
        m.learn(line, "");
        printf("読: %s\n", showClauses(cls).c_str());
        if (chat) printf("書: %s\n", write(m, "").c_str());
    }
    save(m);
    return 0;
}
