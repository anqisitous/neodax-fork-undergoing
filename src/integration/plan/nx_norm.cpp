#include "nx_norm.hpp"

#include <fstream>
#include <sstream>

namespace nxnorm {

Dict load_dict(const char *path) {
    Dict d;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> col;
        std::string cur;
        for (char c : line) {
            if (c == '\t') { col.push_back(cur); cur.clear(); }
            else cur += c;
        }
        col.push_back(cur);
        if (col.size() < 3) continue;
        const std::string &kind = col[0], &from = col[1], &to = col[2];
        d.map.push_back({from, {kind, to}});
        if (kind == "key") d.keys.push_back(to);
        if (kind == "val") d.vals.push_back(to);
    }
    return d;
}

/* 表記を辞書で分類する。ヒットすれば (種別, 正規形)、 else (\"\", 表記そのまま)。 */
static std::pair<std::string, std::string> classify(const Dict &d,
                                                    const std::string &tok) {
    for (const auto &e : d.map)
        if (e.first == tok) return e.second;
    return {"", tok};
}

static bool is_key(const Dict &d, const std::string &k) {
    for (const auto &x : d.keys) if (x == k) return true;
    return false;
}
static bool is_val(const Dict &d, const std::string &v) {
    for (const auto &x : d.vals) if (x == v) return true;
    return false;
}

/* k=v のペアを辞書で分類して "k=v" に寄せる。決まらなければ原表記。
   state / step の do: や状態の行で使う。 */
static std::string norm_pair(const Dict &d, const std::string &pair) {
    size_t eq = pair.find('=');
    if (eq == std::string::npos) return pair;
    std::string l = classify(d, pair.substr(0, eq)).second;
    std::string r = classify(d, pair.substr(eq + 1)).second;
    return l + "=" + r;
}

std::string normalize_line(const Dict &d, const std::string &line) {
    /* state / step 行: k=v のペアだけを辞書で寄せる (語順は保つ) */
    if (line.rfind("state ", 0) == 0 || line.rfind("step ", 0) == 0) {
        size_t sp = line.find(' ');
        std::string head = line.substr(0, sp), rest = line.substr(sp + 1);
        std::string out = head + " ";
        std::istringstream is(rest);
        std::string tok;
        bool first = true;
        while (is >> tok) {
            if (!first) out += " ";
            first = false;
            out += norm_pair(d, tok);
        }
        return out;
    }
    /* goal 行だけを対象にする ( limitation ) */
    if (line.rfind("goal ", 0) != 0) return line;
    std::string rest = line.substr(5);

    std::string key, val, name;
    std::vector<std::string> tokens;
    {
        std::istringstream is(rest);
        std::string t;
        while (is >> t) tokens.push_back(t);
    }
    for (const std::string &tok : tokens) {
        size_t eq = tok.find('=');
        if (eq != std::string::npos) {
            /* k=v の形: 左右を別々に分類する */
            std::string l = classify(d, tok.substr(0, eq)).second;
            std::string r = classify(d, tok.substr(eq + 1)).second;
            if (is_key(d, l) && key.empty()) key = l;
            if (is_val(d, r) && val.empty()) val = r;
            if (key.empty() && !l.empty()) key = l;   /* 辞書に無くてもキー候補 */
            if (val.empty() && !r.empty()) val = r;
            continue;
        }
        auto c = classify(d, tok);
        if (c.first == "key" && key.empty()) key = c.second;
        else if (c.first == "val" && val.empty()) val = c.second;
        else if (c.first == "name" && name.empty()) name = c.second;
        else if (c.first.empty() && name.empty()) name = c.second; /* 未知語は名前候補 */
    }
    if (key.empty() || val.empty()) return line;   /* 決まらないならそのまま */
    if (name.empty()) name = key;
    return "goal " + name + " " + key + "=" + val;
}

std::string normalize_text(const Dict &d, const std::string &text) {
    std::istringstream is(text);
    std::string out, line;
    while (std::getline(is, line)) {
        out += normalize_line(d, line);
        out += '\n';
    }
    return out;
}

bool readable(const std::string &line) {
    if (line.empty() || line[0] == '#') return true;   /* コメントは読める */
    size_t sp = line.find(' ');
    std::string head = sp == std::string::npos ? line : line.substr(0, sp);
    if (head != "state" && head != "goal" && head != "step" && head != "remind")
        return false;
    /* k=v を少なくとも 1 つ持つ */
    return line.find('=') != std::string::npos;
}

} // namespace nxnorm
