// nxl.cpp — 読んだ文脈を探索木にして、いちばんいい読み方で文章を書く簡易 LLM。
// 依存ゼロ・1 ファイル・UTF-8。Windows / macOS / Linux の clang++ / g++ で同じ。
//
//   clang++ -std=c++17 -O2 notes/nxl/nxl.cpp -o bin/nxl
//   bin/nxl < notes/nxl/corpus.txt       1 行 = 1 文を学び、読みと書きを出す
//   bin/nxl --walk < ...                 1 文ずつ 区切り → 丘 → 読み を出す
//   bin/nxl --kg                         学んだ文構造の表 (区切り / 活用 / 文脈)
//   bin/nxl --var 兵                     語の活用 (兵士 → 兵 …)
//   bin/nxl --write [語]                 学んだ文脈から書く
//
// 規格
//   1. 動詞の形を先に寄せる。します / しろ / した → する。寄せる対は学んだ表から。
//   2. 助詞 (を は が へ で も の) を落とす。
//   3. 区切り語「に」「と」で丘を切る。
//        「に」 … 後ろの名詞は、直前の丘の動詞の相手 (目的語)。直前の名詞を頭に持つ。
//        「と」 … 後ろの名詞は並列。前と同じ役 (名詞なら名詞の丘)。
//      例: 自分 読んだ 言語 中枢 に 探索機を渡し 文章を書けるようにする
//          → に の前 = [自分 読む 言語 中枢]、後ろ = [探索機]、その後の動詞 = 渡す
//   4. 丘 = 名詞の連なり + 動詞の頭 1 つ。丘の中の推移の数が賛否。
//   5. 探索木 = trie (文脈 → 丘の文字列)。探索機 = trie を最大の枝で渡る。
//      読み = 丘の推移の多い順。書き = 文脈の trie → 次の丘の頭 → …
//   「探索機を渡し」は 2 語に割る (探索機 = 名詞 / 渡す = 動詞だけ)。

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

// ------------------------------------------------------------ UTF-8 ----
// 文字単位で切る (1 字 = 3 バイトの漢字も 1 字に数える)。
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
// 助動詞・動詞の頭 (辞書形)。ここで丘が終わる。表は 1 か所だけ。
//   頭の形 (読ん / 渡し / 調べ) は、ここに載っている語から作る (写さない)。
static const std::vector<std::string> AUX = {
    "する", "できる", "いる", "ある", "なる", "書く", "読む", "渡す", "調べる", "使う", "持つ",
    "分ける", "学習する", "検索する", "無視する", "育てる", "動かす", "創る", "作る",
};
// 言い方 → 基本形 (長いものを先に当てる)。終止の言い方だけをここに置く。
static const std::vector<std::pair<std::string, std::string>> FLEX_ORDER = {
    {"できました", "できる"}, {"できます", "できる"}, {"できた", "できる"},
    {"しました", "する"}, {"します", "する"}, {"した", "する"}, {"しろ", "する"},
    {"います", "いる"}, {"いた", "いる"}, {"いて", "いる"},
};
// 五段の送り仮名: い段 → う段 (渡し → 渡す / 書ける → 書く は え段 なので別扱い)。
static const std::vector<std::pair<std::string, std::string>> I2U = {
    {"き", "く"}, {"ぎ", "ぐ"}, {"し", "す"}, {"ち", "つ"}, {"に", "ぬ"}, {"び", "ぶ"}, {"み", "む"}, {"り", "る"},
};
static const std::vector<std::pair<std::string, std::string>> E2U = {
    {"け", "く"}, {"げ", "ぐ"}, {"せ", "す"}, {"て", "つ"}, {"ね", "ぬ"}, {"べ", "ぶ"}, {"め", "む"}, {"れ", "る"},
};
// 助詞 (区切り語以外)。落とす。空白も助詞と同じ (区切りとして数えない字は増やさない)。
static const std::vector<std::string> PART = {"を", "は", "が", "へ", "で", "も", "の", " ", "\t", "　"};
// 区切り語。
static const std::vector<std::string> SEPS = {"に", "と"};

static bool inList(const std::vector<std::string> &v, const std::string &s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

// 動詞の字の 头 (読ん / 渡し / 調べ / 書け)。表 (AUX) から作る。
//   読む → 読ま/読み/読む/読め/読も のうち、句中で起きるのは 読ん と 読み。
static const std::vector<std::string> &verbStems() {
    static std::vector<std::string> s = [] {
        std::vector<std::string> v;
        for (const auto &w : AUX) {
            auto cs = chars(w);
            if (cs.size() < 2) continue;
            const std::string &last = cs[cs.size() - 1];
            std::string head;
            for (size_t k = 0; k + 1 < cs.size(); k++) head += cs[k];
            v.push_back(head);                        // そのままの語幹 (読, 渡)
            if (last == "む") v.push_back(head + "ん");  // 読ん
            if (last == "ぶ") v.push_back(head + "ん");
            if (last == "ぬ") v.push_back(head + "ん");
            for (const auto &p : I2U) if (p.second == last) v.push_back(head + p.first);
            for (const auto &p : E2U) if (p.second == last) v.push_back(head + p.first);
            if (last == "く") { v.push_back(head + "っ"); }
        }
        std::sort(v.begin(), v.end(), [](const std::string &a, const std::string &b) { return nchars(a) > nchars(b); });
        v.erase(std::unique(v.begin(), v.end()), v.end());
        return v;
    }();
    return s;
}

// ------------------------------------------------------------ 活用 ----
// 学んだ対 (言い方 → 基本形)。入力から埋まる。名詞の活用もここに入る。
struct Flex {
    std::map<std::string, std::string> t;
    // 寄せる。pair が非空なら学んだ/新しく学ぶ対。
    std::string apply(const std::string &w, std::string *from) const {
        auto it = t.find(w);
        if (it != t.end()) { if (from) *from = it->first; return it->second; }
        for (const auto &f : FLEX_ORDER) {
            if (f.first == "し") continue;   // 「渡し」は語の頭が残るのでここでは使わない
            if (endsWith(w, f.first) && nchars(w) > nchars(f.first)) {
                std::string base = w.substr(0, w.size() - f.first.size()) + f.second;
                if (from) *from = w;
                return base;
            }
        }
        return w;
    }
    void learn(const std::string &from, const std::string &to) {
        if (from != to) t[from] = to;
    }
};

// --------------------------------------------------------- 探索木 ----
// trie: 文字の木。n = 通った回数、end = 丘の終わりに来た回数。
struct Trie {
    int n = 0, end = 0;
    std::unordered_map<std::string, Trie *> c;   // 字 → 枝
    ~Trie() { for (auto &kv : c) delete kv.second; }
    void add(const std::string &s, size_t i = 0) {
        n++;
        if (i >= s.size()) { end++; return; }
        std::string ch = chars(s)[i];
        Trie *&nx = c[ch];
        if (!nx) nx = new Trie();
        nx->add(s, i + 1);
    }
    const Trie *get(const std::string &s) const {
        const Trie *nd = this;
        for (const auto &ch : chars(s)) {
            auto it = nd->c.find(ch);
            if (it == nd->c.end()) return nullptr;
            nd = it->second;
        }
        return nd;
    }
    // 探索機: この節点でいちばん太い枝。直前の字は避ける。
    std::string choose(const std::string &prev) const {
        std::string best;
        double sc = -1;
        for (const auto &kv : c) {
            double s = (double)kv.second->n / (double)(n ? n : 1) + (kv.second->end ? 0.05 : 0) - (kv.first == prev ? 0.3 : 0);
            if (s > sc) { sc = s; best = kv.first; }
        }
        return best;
    }
};

// ---------------------------------------------------------- 解析 ----
struct Tok { std::string w; char k; };   // k: 'N' 名詞 / 'V' 動詞の頭
struct Clause { std::vector<Tok> t; };
struct SepUse { std::string word, head, body; };

struct Parsed {
    std::vector<Clause> clauses;
    std::vector<SepUse> seps;
    std::vector<Tok> toks;
};

// 動詞の頭になるか (辞書形)。
static bool isVerbWord(const std::string &w) { return inList(AUX, w); }
// 送り仮名の形 (読ん / 渡し / 調べ …) か。文中の語の境目に使う。
static bool isVerbStem(const std::string &w) { return inList(verbStems(), w); }

// 言い方 → 基本形。送り仮名 (い段→う段 / え段→う段) で語幹が表にあれば寄せる。
//   読ん → 読む (ん は む/ぶ/ぬ のどの頭か分からない。頭の字で選ぶ) は learn の側。
static std::string baseOf(const std::string &w, bool *changed) {
    if (changed) *changed = false;
    if (nchars(w) < 2) return w;
    auto cs = chars(w);
    const std::string &last = cs[cs.size() - 1];
    std::string head;
    for (size_t k = 0; k + 1 < cs.size(); k++) head += cs[k];
    for (auto tbl : {&I2U, &E2U}) {
        for (const auto &p : *tbl) {
            if (last != p.first) continue;
            std::string base = head + p.second;
            if (isVerbWord(base)) { if (changed) *changed = true; return base; }
        }
    }
    if (last == "ん") {
        for (const char *u : {"む", "ぶ", "ぬ"}) {
            std::string base = head + u;
            if (isVerbWord(base)) { if (changed) *changed = true; return base; }
        }
    }
    if (last == "っ") {
        std::string base = head + "く";
        if (isVerbWord(base)) { if (changed) *changed = true; return base; }
    }
    return w;
}

// 句読点・括弧。丘の切れ目。表は 1 か所。
static bool isCutChar(const std::string &c) {
    static const std::vector<std::string> v = {
        "、", "。", "，", "．", ".", ",", "「", "」", "『", "』", "！", "？", "!", "?", "(", ")", "（", "）", "・"
    };
    return inList(v, c);
}

// 語の切り出し (文字の列の i から L 字)。
static std::string hit0(const std::vector<std::string> &cs, size_t i, size_t L) {
    std::string s;
    for (size_t k = 0; k < L && i + k < cs.size(); k++) s += cs[i + k];
    return s;
}

// 語に割る。名詞 / 動詞 / 区切り の列。助詞は落とす。
static std::vector<Tok> tokenize(const std::string &chunk, Flex &flex) {
    std::vector<Tok> out;
    auto cs = chars(chunk);
    size_t i = 0;
    while (i < cs.size()) {
        const std::string &ch = cs[i];
        if (isCutChar(ch)) { i++; continue; }
        if (inList(SEPS, ch)) { out.push_back({ch, 'S'}); i++; continue; }
        if (inList(PART, ch)) { i++; continue; }
        // 動詞の頭。ここで前の名詞が終わる。
        //   表の語そのもの (する / 読む) と、送り仮名の形 (読ん / 渡し / 調べ) の 2 種類。
        //   送り仮名の形は「2 字以上」に限る (「して」の し で切らないため)。
        size_t best = 0;
        std::string base;
        for (size_t L = std::min<size_t>(6, cs.size() - i); L >= 2 && !best; L--) {
            std::string sub = hit0(cs, i, L);
            if (isVerbWord(sub)) { best = L; base = sub; break; }
            if (isVerbStem(sub)) {
                bool changed = false;
                std::string b = baseOf(sub, &changed);
                if (changed && isVerbWord(b)) { best = L; base = b; break; }
            }
        }
        // 言い方 (します / した …) は丘の頭で寄せる (辞書形が表にあれば動詞、無ければ名詞)
        if (!best) {
            for (size_t L = std::min<size_t>(6, cs.size() - i); L >= 2 && !best; L--) {
                std::string sub = hit0(cs, i, L);
                std::string from;
                std::string f = flex.apply(sub, &from);
                if (!from.empty()) { best = L; base = f; break; }
            }
        }
        if (best) {
            if (base != hit0(cs, i, best)) flex.learn(hit0(cs, i, best), base);
            out.push_back({base, isVerbWord(base) ? 'V' : 'N'});
            i += best;
            continue;
        }
        // それ以外: 名詞の連なり。動詞の頭が始まる所で切る。
        std::string w;
        size_t j = i;
        while (j < cs.size()) {
            const std::string &c2 = cs[j];
            if (inList(PART, c2) || inList(SEPS, c2) || isCutChar(c2)) break;
            // ここから動詞の頭が始まるなら切る
            bool start = false;
            for (size_t L = std::min<size_t>(6, cs.size() - j); L >= 2 && !start; L--) {
                std::string sub = hit0(cs, j, L);
                if (isVerbWord(sub) || isVerbStem(sub)) start = true;
            }
            if (w.size() && start) break;
            w += c2;
            j++;
        }
        if (!w.empty()) out.push_back({w, 'N'});
        else j++;
        i = j;
    }
    return out;
}

// 丘に並べる。区切りは丘の境界。
static Parsed parseLine(const std::string &line, Flex &flex) {
    Parsed p;
    p.toks = tokenize(line, flex);
    Clause cur;
    auto flush = [&]() { if (!cur.t.empty()) { p.clauses.push_back(cur); cur = Clause(); } };
    for (size_t idx = 0; idx < p.toks.size(); idx++) {
        const Tok &t = p.toks[idx];
        if (t.k == 'S') {
            std::string head;
            for (auto it = cur.t.rbegin(); it != cur.t.rend(); ++it) if (it->k == 'N') { head = it->w; break; }
            std::string body;
            for (size_t j = idx + 1; j < p.toks.size() && p.toks[j].k != 'S'; j++)
                if (p.toks[j].k == 'N') { body = p.toks[j].w; break; }
            p.seps.push_back({t.w, head, body});
            flush();
            continue;
        }
        if (t.k == 'V') {   // 丘に動詞の頭は 1 つ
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

// ---------------------------------------------------------- モデル ----
// データ = 数 (TSV に書く)。索引 = 数から組む (trie / 丘の列 / 語の集合)。
struct Model {
    Flex flex;
    std::unordered_map<std::string, Trie *> ctxPre;                // 文脈 → 丘の trie
    std::unordered_map<std::string, std::map<std::string, int>> ctxNext;  // 文脈 → 次の丘の頭
    std::unordered_map<std::string, std::map<std::string, int>> trans;    // 語,役,位置 → 次の語
    std::unordered_map<std::string, std::map<std::string, int>> usage;    // 動詞 → 区切りの後ろの名詞
    std::map<std::string, std::map<size_t, int>> preset;                  // 丘の語 → 幅の刻み
    std::map<std::string, int> presetTotal;                               // 丘の語 → 数
    std::map<std::string, size_t> presetCtx;                              // 文脈 → よく取る幅
    std::map<std::string, std::map<size_t, int>> presetCtxSeen;           // 文脈 → 幅の刻み
    int n = 0;
    std::vector<std::pair<std::string, std::string>> commits;            // (文脈, 丘の文字列)
    std::map<std::string, int> words;                                    // 学んだ語
    ~Model() { for (auto &kv : ctxPre) delete kv.second; }
};

// 索引 (数から組む)。trie と丘の列は、TSV を読んだ後に組む。
struct Runtime {
    std::vector<std::string> known;                                       // 学んだ語 (長い順)
    std::map<std::string, std::vector<std::vector<std::string>>> ctxClauses; // 文脈 → 学んだ丘 (語の列)
};

static std::string tkey(const std::string &w, char k, size_t pos) {
    return w + '\x01' + k + '\x01' + std::to_string(pos);
}

// 索引を組む: 学んだ数 (commits / words) から trie / 丘の列 / 語の集合を組む。
//   学びの途中では trie を触らない。組むのは 1 か所 (ここ) だけ。
static void buildIndex(Model &m, Runtime &rt) {
    for (auto &kv : m.ctxPre) delete kv.second;
    m.ctxPre.clear();
    rt.ctxClauses.clear();
    rt.known.clear();
    for (auto &c : m.commits) {
        Trie *&t = m.ctxPre[c.first];
        if (!t) t = new Trie();
        t->add(c.second);
        auto &v = rt.ctxClauses[c.first];
        bool dup = false;
        for (auto &e : v) if (e.size() == 1 && e[0] == c.second) dup = true;
        if (!dup) v.push_back({c.second});
    }
    for (auto &kv : m.words) rt.known.push_back(kv.first);
    std::stable_sort(rt.known.begin(), rt.known.end(), [](const std::string &a, const std::string &b) { return nchars(a) > nchars(b); });
}

// 幅の刻み: 丘の語の数 (動詞の頭は含めない)。
//   幅は文全体の幅ではなく「この丘が何個の名詞を取るか」。学ぶ前に測る。
//   幅は学習の入力ではなく学習の前段 (規格の 1 番目) なので、m の trie へ入れない。
static size_t clauseWidth(const Clause &cl) {
    size_t w = 0;
    for (auto &x : cl.t) if (x.k == 'N') w++;
    return w;
}
static void learnWidth(const Clause &cl, std::map<std::string, std::map<size_t, int>> &preset, std::map<std::string, int> &total) {
    std::string span;
    for (auto &x : cl.t) span += x.w;
    size_t w = clauseWidth(cl);
    preset[span][w]++;
    total[span]++;
}

static void learn(Model &m, const std::string &line) {
    m.n++;
    Parsed p = parseLine(line, m.flex);
    // 区切りの使い方: 区切りの後ろの名詞を、丘の動詞が取る。
    std::string verb = "?";
    for (auto &cl : p.clauses) for (auto &x : cl.t) if (x.k == 'V') { verb = x.w; break; }
    for (auto &s : p.seps) m.usage[verb][s.body.empty() ? s.head : s.body]++;
    // 丘の連なり → 文脈の trie と 次の丘
    std::string ctx;
    for (auto &cl : p.clauses) {
        std::string str;
        for (auto &x : cl.t) str += x.w;
        m.commits.push_back({ctx, str});   // 丘 (文脈, 文字列) を控える
        for (size_t j = 0; j < cl.t.size(); j++) {
            m.trans[tkey(cl.t[j].w, cl.t[j].k, j)][j + 1 < cl.t.size() ? cl.t[j + 1].w : "."]++;
            m.words[cl.t[j].w] = 1;
        }
        std::string head;
        for (auto &x : cl.t) if (x.k == 'N') { head = x.w; break; }
        if (head.empty()) head = cl.t[0].w;
        // 文脈の鍵は頭の 1 文字 (trie の鍵と同じ)。
        std::string hkey = head.empty() ? std::string() : chars(head)[0];
        m.ctxNext[ctx][hkey]++;
        ctx = hkey;
    }
}

// ---------------------------------------------------------- 読み ----
struct Row { std::string w; char k; size_t pos; std::string next; int n; };

static std::vector<Row> readRows(Model &m, const std::string &line, std::vector<Clause> *cls, std::vector<SepUse> *seps) {
    Flex f = m.flex;
    Parsed p = parseLine(line, f);
    if (cls) *cls = p.clauses;
    if (seps) *seps = p.seps;
    std::vector<Row> rows;
    for (auto &cl : p.clauses)
        for (size_t j = 0; j < cl.t.size(); j++) {
            std::string nx = j + 1 < cl.t.size() ? cl.t[j + 1].w : ".";
            auto it = m.trans.find(tkey(cl.t[j].w, cl.t[j].k, j));
            int c = 0;
            if (it != m.trans.end()) { auto g = it->second.find(nx); if (g != it->second.end()) c = g->second; }
            rows.push_back({cl.t[j].w, cl.t[j].k, j, nx, c});
        }
    return rows;
}

// ---------------------------------------------------------- 書き ----
// 子の節点を 1 文字で取る。
// 数の最大の鍵。表が小さいので線形で足りる。
static std::string keyMax(const std::map<std::string, int> &m) {
    std::string best;
    int bc = 0;
    for (auto &kv : m) if (kv.second > bc) { bc = kv.second; best = kv.first; }
    return best;
}

static const Trie *trieChild(const Trie *nd, const std::string &ch) {
    if (!nd) return nullptr;
    auto it = nd->c.find(ch);
    return it == nd->c.end() ? nullptr : it->second;
}
// pos から始まる学んだ語のうち最長のもの (known は長い順)。無ければ ""。
static std::string longestKnown(const std::string &s, size_t pos, const std::vector<std::string> &known) {
    auto cs = chars(s);
    for (auto &k : known) {
        auto kc = chars(k);
        if (pos + kc.size() > cs.size()) continue;
        bool ok = true;
        for (size_t i = 0; i < kc.size(); i++) if (cs[pos + i] != kc[i]) ok = false;
        if (ok) return k;
    }
    return "";
}
// 丘を 1 つ書く: 文脈の trie (探索木) の中を 1 文字ずつ歩く (探索機)。
//   歩いた文字列 s が、学んだ丘の文字列になった瞬間に丘を返す。
//   学んだ丘 = 語の連なり。丘の先頭が文脈に続く丘 (続き) かそうでないかは
//   ctxNext (順の表) で判断する。幅 (名詞の数) は学ぶ前に測った型から採る。
//   数を増やす登録 (trie への add) はしない。s を見るだけ。
// 丘を 1 つ書く。探索木の歩き:
//   1) 文脈 (頭の 1 文字) の丘の列から、頭が trie の太い枝と噛み合う丘を選ぶ。
//      無ければ文脈の空 ("") の丘。
//   2) 語を 1 つずつ書く。各段で trie を 1 文字ずつ進み、学んだ語に当たる枝を採る
//      (探索機 = その節点でいちばん太い枝)。前読みだけで、数は増やさない。
//   3) 丘の型 (幅 = 名詞の数) を文脈ごとの刻みで採り、その数で動詞の前まで止める。
static const std::vector<std::string> *pickClause(Model &m, Runtime &rt, const std::string &ctx, std::string *headOut, size_t *widthOut) {
    auto it = rt.ctxClauses.find(ctx);
    if (it == rt.ctxClauses.end() || it->second.empty()) it = rt.ctxClauses.find("");
    if (it == rt.ctxClauses.end() || it->second.empty()) return nullptr;
    // 文脈の下の幅 (学んだ型)
    size_t want = m.presetCtx.count(ctx) ? m.presetCtx[ctx] : 0;
    if (widthOut) *widthOut = want;
    // 頭が trie の太い枝と一致する丘を先に。無ければ幅が近い丘。
    const Trie *t = m.ctxPre.count(ctx) ? m.ctxPre[ctx] : (m.ctxPre.count("") ? m.ctxPre[""] : nullptr);
    std::string head1 = t ? t->choose("") : "";
    const std::vector<std::string> *best = &it->second[0];
    long bestScore = -1;
    for (auto &e : it->second) {
        if (e.empty()) continue;
        long sc = 0;
        if (!head1.empty() && !e[0].empty() && e[0].compare(0, nchars(head1) * 3, head1) == 0) sc += 10;
        size_t w = 0;
        for (auto &x : e) w += (isVerbWord(x) || isVerbStem(x)) ? 0 : 1;
        if (want) sc -= (long)(w > want ? w - want : want - w);
        if (sc > bestScore) { bestScore = sc; best = &e; }
    }
    if (headOut) *headOut = best->empty() ? "" : chars((*best)[0])[0];
    return best;
}

static std::string writeClause(Model &m, Runtime &rt, const std::string &ctx, std::string *headOut) {
    size_t want = 0;
    const std::vector<std::string> *cl = pickClause(m, rt, ctx, headOut, &want);
    if (!cl || cl->empty()) return "";
    std::string out;
    size_t nouns = 0;
    for (size_t i = 0; i < cl->size(); i++) {
        const std::string &w = (*cl)[i];
        bool isV = isVerbWord(w) || isVerbStem(w);
        out += w;
        if (isV) break;                               // 動詞の頭で丘は終わり
        nouns++;
        if (want && nouns >= want) break;             // 幅の刻みで止まる
    }
    return out;
}

// 文を書く。前の丘の頭 (文脈) で次の丘を探す。順の表 (ctxNext) で次へ進む。
//   進む先が無くなったら、文脈の空 ("") の丘に戻る (最初の丘)。
static std::string write(Model &m, Runtime &rt, const std::string &start) {
    std::string out, ctx = start;
    for (int g = 0; g < 8; g++) {
        std::string head;
        std::string cl = writeClause(m, rt, ctx, &head);
        if (cl.empty()) {
            if (ctx.empty() || g > 0) break;
            ctx = "";
            cl = writeClause(m, rt, ctx, &head);
            if (cl.empty()) break;
        }
        if (!out.empty()) out += "、";
        out += cl;
        // 次の文脈 = 学んだ順の表 (ctxNext) の次の丘の頭。頭は trie の鍵そのもの。
        auto it = m.ctxNext.find(ctx);
        std::string next;
        if (it != m.ctxNext.end() && !it->second.empty()) next = keyMax(it->second);
        ctx = next.empty() ? head : next;
    }
    return out;
}

// ---------------------------------------------------------- 保存 ----
static std::string homeDir() {
    const char *h = getenv("HOME");
    if (!h) h = getenv("USERPROFILE");   // Windows
    return h ? h : ".";
}
static std::string storePath() { return homeDir() + "/.neodax/nxl/state.tsv"; }

// 保存は 1 行 1 件の TSV。木は (文脈, 丘) の対で持つ (文字の木は読み込みで組み直す)。
static void save(Model &m, const std::string &file) {
    std::string dir = file.substr(0, file.rfind('/'));
    std::string cmd = "mkdir -p '" + dir + "'";
    if (system(cmd.c_str()) != 0) {}
    FILE *fp = fopen(file.c_str(), "w");
    if (!fp) return;
    fprintf(fp, "n\t%d\n", m.n);
    for (auto &kv : m.flex.t) fprintf(fp, "flex\t%s\t%s\n", kv.first.c_str(), kv.second.c_str());
    for (auto &kv : m.ctxPre) {
        // 丘は trie から文字列で戻す
        std::vector<std::string> acc;
        std::vector<std::pair<const Trie *, std::string>> st{{kv.second, ""}};
        while (!st.empty()) {
            auto [nd, pre] = st.back();
            st.pop_back();
            if (nd->end) acc.push_back(pre);
            for (auto &c : nd->c) st.push_back({c.second, pre + c.first});
        }
        for (auto &s : acc) fprintf(fp, "pre\t%s\t%s\n", kv.first.c_str(), s.c_str());
    }
    for (auto &kv : m.words) fprintf(fp, "word\t%s\n", kv.first.c_str());
    for (auto &kv : m.ctxNext) for (auto &x : kv.second) fprintf(fp, "next\t%s\t%s\t%d\n", kv.first.c_str(), x.first.c_str(), x.second);
    for (auto &kv : m.trans) for (auto &x : kv.second) fprintf(fp, "trans\t%s\t%s\t%d\n", kv.first.c_str(), x.first.c_str(), x.second);
    for (auto &kv : m.usage) for (auto &x : kv.second) fprintf(fp, "use\t%s\t%s\t%d\n", kv.first.c_str(), x.first.c_str(), x.second);
    fclose(fp);
}
static void load(Model &m, const std::string &file) {
    std::ifstream in(file);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        std::vector<std::string> f;
        std::string rest = line;
        // 最後の列以外は \t で割る (区切りの後ろの名詞に \t は入らない)
        std::vector<std::string> parts;
        std::string cur;
        for (char ch : rest) { if (ch == '\t') { parts.push_back(cur); cur.clear(); } else cur += ch; }
        parts.push_back(cur);
        f.swap(parts);
        if (f.empty()) continue;
        if (f[0] == "n" && f.size() >= 2) m.n = atoi(f[1].c_str());
        else if (f[0] == "flex" && f.size() >= 3) m.flex.t[f[1]] = f[2];
        // 丘は索引に入れない (数として控える。索引は buildIndex が 1 か所で組む)。
        else if (f[0] == "pre" && f.size() >= 3) m.commits.push_back({f[1], f[2]});
        else if (f[0] == "word" && f.size() >= 2) m.words[f[1]] = 1;
        else if (f[0] == "next" && f.size() >= 4) m.ctxNext[f[1]][f[2]] = atoi(f[3].c_str());
        else if (f[0] == "trans" && f.size() >= 4) m.trans[f[1]][f[2]] = atoi(f[3].c_str());
        else if (f[0] == "use" && f.size() >= 4) m.usage[f[1]][f[2]] = atoi(f[3].c_str());
    }
}

// ---------------------------------------------------------- 出力 ----
static std::string showRows(const std::vector<Row> &rows) {
    std::string s;
    for (auto &r : rows) {
        char buf[64];
        snprintf(buf, sizeof buf, "%s·%s·%d", r.w.c_str(), r.k == 86 ? "V" : "N", r.n);
        if (!s.empty()) s += "  ";
        s += buf;
    }
    return s;
}
static std::string showSeps(Model &m, const std::vector<SepUse> &seps, std::vector<Clause> &cls) {
    std::string verb = "?";
    for (auto &cl : cls) for (auto &x : cl.t) if (x.k == 'V') { verb = x.w; break; }
    std::string s;
    for (auto &u : seps) {
        s += u.word + ": " + u.head + " → " + u.body;
        auto it = m.usage.find(verb);
        if (it != m.usage.end() && !it->second.empty()) {
            std::string best;
            int bc = -1;
            for (auto &kv : it->second) if (kv.second > bc) { bc = kv.second; best = kv.first; }
            s += " (学んだ相手: " + best + "×" + std::to_string(bc) + ")";
        }
        s += "  /  ";
    }
    return s;
}

int main(int argc, char **argv) {
    Model m;
    load(m, storePath());
    std::string mode = argc > 1 ? argv[1] : "";
    std::vector<std::string> input;
    std::string line;
    while (std::getline(std::cin, line)) { line = trim(line); if (!line.empty()) input.push_back(line); }

    if (mode == "--kg") {
        printf("区切りの使い方 (動詞 → 後ろに置く名詞):\n");
        for (auto &kv : m.usage) {
            printf("  %s:", kv.first.c_str());
            for (auto &x : kv.second) printf(" %s×%d", x.first.c_str(), x.second);
            printf("\n");
        }
        printf("\n学んだ活用 (言い方 → 基本形):\n");
        for (auto &kv : m.flex.t) printf("  %s → %s\n", kv.first.c_str(), kv.second.c_str());
        printf("\n文脈 (丘の頭 → 丘の数):\n");
        for (auto &kv : m.ctxPre) printf("  [%s] %d\n", kv.first.c_str(), kv.second->n);
        printf("\n文 %d / 文脈 %zu / 保存 %s\n", m.n, m.ctxPre.size(), storePath().c_str());
        return 0;
    }
    if (mode == "--var") {
        std::string w = argc > 2 ? argv[2] : "";
        for (auto &kv : m.flex.t) if (kv.first.rfind(w, 0) == 0) printf("%s → %s\n", kv.first.c_str(), kv.second.c_str());
        for (auto &kv : m.trans) {
            std::string ww = kv.first.substr(0, kv.first.find('\x01'));
            if (!w.empty() && ww.find(w) != std::string::npos) printf("%s ×%d\n", ww.c_str(), kv.second.begin()->second);
        }
        return 0;
    }
    {
        Runtime rt;
        buildIndex(m, rt);
        if (mode == "--write") { printf("%s\n", write(m, rt, argc > 2 ? argv[2] : "").c_str()); return 0; }
    }

    // 先に幅を測る (全行を同じ規格で扱う)。測るための字は学んだ表を使う。
    //   文脈ごとに「よく取る幅」も測る (presetCtx)。
    {
        Flex f = m.flex;
        for (auto &l : input) {
            Parsed p = parseLine(l, f);
            // 文脈は「直前の丘の頭 (名詞) の 1 文字目」= trie の鍵。
            std::string ctx;
            for (auto &cl : p.clauses) {
                learnWidth(cl, m.preset, m.presetTotal);
                m.presetCtxSeen[ctx][clauseWidth(cl)]++;
                std::string head;
                for (auto &x : cl.t) if (x.k == 'N') { head = x.w; break; }
                if (head.empty() && !cl.t.empty()) head = cl.t[0].w;
                if (!head.empty()) ctx = chars(head)[0];
            }
        }
        for (auto &kv : m.presetCtxSeen) {
            int bc = -1; size_t bw = 0;
            for (auto &x : kv.second) if (x.second > bc) { bc = x.second; bw = x.first; }
            m.presetCtx[kv.first] = bw;
        }
    }

    bool walk = mode == "--walk" || mode == "-w";
    for (auto &l : input) {
        learn(m, l);
        std::vector<Clause> cls;
        std::vector<SepUse> seps;
        std::vector<Row> rows = readRows(m, l, &cls, &seps);
        if (walk) {
            printf("\n#%s\n", l.c_str());
            printf("  区切り: %s\n", showSeps(m, seps, cls).c_str());
            std::string cc;
            for (auto &cl : cls) {
                if (!cc.empty()) cc += "  |  ";
                for (size_t j = 0; j < cl.t.size(); j++) {
                    if (j) cc += " ";
                    cc += cl.t[j].w + "/" + cl.t[j].k;
                }
            }
            printf("  丘: %s\n", cc.c_str());
            printf("  読み: %s\n", showRows(rows).c_str());
        } else {
            printf("読み: %s\n", showRows(rows).c_str());
            if (!seps.empty()) printf("区切り: %s\n", showSeps(m, seps, cls).c_str());
        }
    }
    if (!input.empty()) {
        // 学びの後で索引を組む。書くのは索引の上で。保存はその後。
        Runtime rt;
        buildIndex(m, rt);
        std::string w = write(m, rt, "");
        if (walk) {
            printf("\n読み方の採点 (丘の幅の刻み):\n");
            for (auto &kv : m.preset) {
                std::string s;
                for (auto &x : kv.second) s += " 幅" + std::to_string(x.first) + "×" + std::to_string(x.second);
                printf("  %s →%s\n", kv.first.c_str(), s.c_str());
            }
        }
        save(m, storePath());
        printf("\n書き: %s\n", w.c_str());
        printf("(文 %d / 文脈 %zu / 丘の型 %zu / 保存 %s)\n", m.n, m.ctxPre.size(), m.preset.size(), storePath().c_str());
    }
    return 0;
}
