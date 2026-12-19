// jump.cpp — 実例の HTML から「ジャンプ率」を測り、SVG にして、
//            ポインタ操作のやりづらさを判定する。入出力はすべて hex 列。
//
//   jump scan  FILE|- [--url U] [--out samples.hex] [--svg jump.svg]
//                     [--ux ux_friction.hex] [--layout-svg ux.svg]
//                     [--model jump_model.hex] [--width 800]
//   jump learn [samples.hex] [jump_model.hex]
//   jump dump  FILE.hex          (hex 列を読める形に戻す)
//
// ジャンプ率 = 最大の文字サイズ ÷ 本文の文字サイズ (本文 = 文字数で最多のサイズ)。
//   低 (< 1.5)  落ち着き・読み物 / 中 (< 2.5) / 高 (>= 2.5) 活発・目を引く
//
// 注意 (忠実度): レイアウトは実エンジンではなく推定。ビューポート幅固定・
//   マージン簡略・文字幅は係数で近似している。実ビューとの差は
//   fidelity 列に "est" と残し、後で直す対象として扱う。
#include "hexio.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace std;

namespace {

// ---------------------------------------------------------------- 長さ
struct Len { double v = 0; char u = 0; bool set = false; };  // u: p e r % t

string trim(string s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
string lower(string s) { for (auto &c : s) c = (char)tolower((unsigned char)c); return s; }

Len parse_len(string s) {
    Len L;
    s = lower(trim(s));
    size_t bang = s.find('!');
    if (bang != string::npos) s = trim(s.substr(0, bang));
    if (s.empty()) return L;
    static const map<string, double> kw = {
        {"xx-small", 9}, {"x-small", 10}, {"small", 13}, {"medium", 16},
        {"large", 18}, {"x-large", 24}, {"xx-large", 32}};
    auto it = kw.find(s);
    if (it != kw.end()) { L.v = it->second; L.u = 'p'; L.set = true; return L; }
    if (s == "smaller") { L.v = 0.83; L.u = 'e'; L.set = true; return L; }
    if (s == "larger")  { L.v = 1.2;  L.u = 'e'; L.set = true; return L; }
    char *e = nullptr;
    double v = strtod(s.c_str(), &e);
    if (e == s.c_str()) return L;
    string u = trim(e);
    if (u == "px" || u.empty()) L.u = 'p';
    else if (u == "em") L.u = 'e';
    else if (u == "rem") L.u = 'r';
    else if (u == "%") L.u = '%';
    else if (u == "pt") L.u = 't';
    else return L;
    L.v = v; L.set = true;
    return L;
}
double resolve(const Len &L, double parent, double root) {
    switch (L.u) {
    case 'p': return L.v;
    case 'e': return L.v * parent;
    case 'r': return L.v * root;
    case '%': return L.v / 100.0 * parent;
    case 't': return L.v * 4.0 / 3.0;
    }
    return parent;
}

// ---------------------------------------------------------------- CSS
struct Rule {
    string tag, id;
    vector<string> cls;
    int spec = 0, order = 0;
    map<string, string> d;
};

vector<Rule> parse_css(string css, int &order) {
    vector<Rule> out;
    for (size_t p; (p = css.find("/*")) != string::npos;) {
        size_t q = css.find("*/", p + 2);
        css.erase(p, q == string::npos ? string::npos : q + 2 - p);
    }
    size_t i = 0;
    while (i < css.size()) {
        size_t ob = css.find('{', i);
        if (ob == string::npos) break;
        string sel = trim(css.substr(i, ob - i));
        size_t cb;
        if (!sel.empty() && sel[0] == '@') {          // @media 等は丸ごと飛ばす
            int depth = 1;
            cb = ob + 1;
            while (cb < css.size() && depth) {
                if (css[cb] == '{') depth++;
                else if (css[cb] == '}') depth--;
                cb++;
            }
            i = cb;
            continue;
        }
        cb = css.find('}', ob);
        if (cb == string::npos) cb = css.size();
        string body = css.substr(ob + 1, cb - ob - 1);
        i = cb + 1;

        map<string, string> d;
        stringstream bs(body);
        string decl;
        while (getline(bs, decl, ';')) {
            size_t c = decl.find(':');
            if (c == string::npos) continue;
            string k = lower(trim(decl.substr(0, c)));
            string v = trim(decl.substr(c + 1));
            size_t bang = v.find('!');
            if (bang != string::npos) v = trim(v.substr(0, bang));
            if (!k.empty()) d[k] = v;
        }
        stringstream ss(sel);
        string one;
        while (getline(ss, one, ',')) {
            one = trim(one);
            if (one.empty() || one.find(':') != string::npos) continue;  // 疑似クラスは状態依存 → 除外
            size_t cut = one.find_last_of(" >+~");
            string last = cut == string::npos ? one : one.substr(cut + 1);
            Rule r;
            r.d = d;
            r.order = order++;
            size_t k = 0;
            while (k < last.size()) {
                char c = last[k];
                if (c == '.' || c == '#') {
                    size_t j = k + 1;
                    while (j < last.size() && (isalnum((unsigned char)last[j]) || last[j] == '-' || last[j] == '_')) j++;
                    string nm = last.substr(k + 1, j - k - 1);
                    if (c == '.') { r.cls.push_back(nm); r.spec += 10; }
                    else { r.id = nm; r.spec += 100; }
                    k = j;
                } else if (c == '[') {
                    size_t j = last.find(']', k);
                    k = j == string::npos ? last.size() : j + 1;
                    r.spec += 10;
                } else if (c == '*') {
                    k++;
                } else {
                    size_t j = k;
                    while (j < last.size() && (isalnum((unsigned char)last[j]) || last[j] == '-')) j++;
                    if (j == k) { k++; continue; }
                    r.tag = lower(last.substr(k, j - k));
                    r.spec += 1;
                    k = j;
                }
            }
            out.push_back(r);
        }
    }
    return out;
}

// ---------------------------------------------------------------- 文書
struct Run { string tag, snippet; double fs = 16; int chars = 0; double y = 0; };
struct Widget {
    string tag, label;
    double x = 0, y = 0, w = 0, h = 0, fs = 16;
    bool primary = false;
    double T = 0, D = 0;
    vector<string> flags;
    bool surface = false;
};
struct Doc {
    vector<Run> runs;
    vector<Widget> ws;
    double W = 800, H = 0;
};

struct El {
    string tag, id;
    set<string> cls;
    double fs = 16;
    bool skip = false;
    int widget = -1;
    double sx = 0, sy = 0, padX = 0, padY = 0, lh = 0, decW = 0, decH = 0;
    bool block = false, heading = false;
};

const set<string> kVoid = {"br", "img", "input", "hr", "meta", "link", "area", "base", "col", "embed", "source", "track", "wbr"};
const set<string> kBlock = {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "li", "ul", "ol", "section", "article",
                            "header", "footer", "nav", "main", "form", "table", "tr", "blockquote", "pre", "aside", "body", "figure"};
const set<string> kSkipText = {"script", "style", "noscript", "head", "svg", "template"};

double ua_mult(const string &t) {
    if (t == "h1") return 2.0;
    if (t == "h2") return 1.5;
    if (t == "h3") return 1.17;
    if (t == "h5") return 0.83;
    if (t == "h6") return 0.67;
    if (t == "small" || t == "sub" || t == "sup") return 0.83;
    return 1.0;
}

int utf8_chars(const string &s) { int n = 0; for (unsigned char c : s) if ((c & 0xC0) != 0x80) n++; return n; }
string utf8_head(const string &s, int n) {
    int k = 0; size_t i = 0;
    while (i < s.size() && k < n) { i++; while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) i++; k++; }
    return s.substr(0, i);
}
double text_width(const string &s, double fs) {   // 全角 1.0em / 半角 0.55em の近似
    double w = 0;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        w += (len >= 3 ? 1.0 : 0.55) * fs;
        i += len;
    }
    return w;
}

string xml_esc(const string &s) {
    string o;
    for (char c : s) {
        if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;"; else o += c;
    }
    return o;
}

map<string, string> parse_style_attr(const string &s) {
    map<string, string> d;
    stringstream ss(s);
    string decl;
    while (getline(ss, decl, ';')) {
        size_t c = decl.find(':');
        if (c == string::npos) continue;
        d[lower(trim(decl.substr(0, c)))] = trim(decl.substr(c + 1));
    }
    return d;
}

// padding の縦横合計 (px)。em は fs 換算。
void parse_padding(const string &v, double fs, double &padX, double &padY) {
    vector<double> t;
    stringstream ss(v);
    string tok;
    while (ss >> tok) { Len L = parse_len(tok); t.push_back(L.set ? resolve(L, fs, 16) : 0); }
    if (t.empty()) return;
    double T = t[0], R = t.size() > 1 ? t[1] : t[0], B = t.size() > 2 ? t[2] : t[0], Lf = t.size() > 3 ? t[3] : R;
    padX = (R + Lf) / 2.0;
    padY = (T + B) / 2.0;
}

Doc parse_html(const string &html, double W) {
    Doc doc;
    doc.W = W;
    int order = 0;
    vector<Rule> rules;
    // <style> を先に集める
    {
        size_t p = 0;
        string low = lower(html);
        while ((p = low.find("<style", p)) != string::npos) {
            size_t gt = low.find('>', p);
            size_t end = low.find("</style", gt);
            if (gt == string::npos || end == string::npos) break;
            auto r = parse_css(html.substr(gt + 1, end - gt - 1), order);
            rules.insert(rules.end(), r.begin(), r.end());
            p = end;
        }
    }
    stable_sort(rules.begin(), rules.end(), [](const Rule &a, const Rule &b) {
        return a.spec != b.spec ? a.spec < b.spec : a.order < b.order;
    });

    double root = 16, x = 0, y = 0, lineH = 0;
    bool primarySeen = false;
    vector<El> st;
    El base; base.tag = "#root"; st.push_back(base);

    auto newline = [&]() { y += lineH; x = 0; lineH = 0; };

    auto place_text = [&](const string &txt, double fs) {
        double lh = 1.4 * fs;
        lineH = max(lineH, lh);
        x += text_width(txt, fs);
        while (x > doc.W) { x -= doc.W; y += lh; lineH = lh; }
    };

    size_t i = 0, n = html.size();
    while (i < n) {
        if (html[i] != '<') {
            size_t j = html.find('<', i);
            if (j == string::npos) j = n;
            string txt = html.substr(i, j - i);
            i = j;
            bool skip = false;
            for (auto &e : st) if (e.skip) skip = true;
            if (skip) continue;
            // 実体参照を最低限だけ戻す
            for (auto &pr : vector<pair<string, string>>{{"&nbsp;", " "}, {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}}) {
                size_t q;
                while ((q = txt.find(pr.first)) != string::npos) txt.replace(q, pr.first.size(), pr.second);
            }
            string c; bool sp = false;
            for (char ch : txt) {
                if (isspace((unsigned char)ch)) { sp = true; continue; }
                if (sp && !c.empty()) c += ' ';
                sp = false; c += ch;
            }
            if (c.empty()) continue;
            El &top = st.back();
            Run r;
            r.tag = top.tag; r.fs = top.fs; r.chars = utf8_chars(c); r.snippet = utf8_head(c, 20); r.y = y;
            doc.runs.push_back(r);
            place_text(c, top.fs);
            for (int k = (int)st.size() - 1; k >= 0; k--)
                if (st[k].widget >= 0) { doc.ws[st[k].widget].label += (doc.ws[st[k].widget].label.empty() ? "" : " ") + c; break; }
            continue;
        }
        if (html.compare(i, 4, "<!--") == 0) {
            size_t e = html.find("-->", i + 4);
            i = e == string::npos ? n : e + 3;
            continue;
        }
        size_t gt = i + 1;
        char q = 0;
        while (gt < n && (q || html[gt] != '>')) {
            if (q) { if (html[gt] == q) q = 0; }
            else if (html[gt] == '"' || html[gt] == '\'') q = html[gt];
            gt++;
        }
        string inner = html.substr(i + 1, gt - i - 1);
        i = gt < n ? gt + 1 : n;
        if (inner.empty() || inner[0] == '!' || inner[0] == '?') continue;

        bool closing = inner[0] == '/';
        if (closing) inner = inner.substr(1);
        size_t ts = 0;
        while (ts < inner.size() && !isspace((unsigned char)inner[ts]) && inner[ts] != '/') ts++;
        string tag = lower(inner.substr(0, ts));
        string attrs = inner.substr(ts);

        if (closing) {
            for (int k = (int)st.size() - 1; k >= 1; k--) {
                if (st[k].tag != tag) continue;
                El e = st[k];
                st.resize(k);
                if (e.widget >= 0) {
                    Widget &w = doc.ws[e.widget];
                    bool one = (y == e.sy);
                    w.w = one ? (x - e.sx) + 2 * e.padX : doc.W - e.sx;
                    w.h = (y - e.sy) + max(lineH, e.lh) + 2 * e.padY;
                    if (w.w < w.fs) w.w = w.fs;   // 画像リンク等: 幅不明は文字サイズ分を下限にする
                    if (e.decW > 0) w.w = e.decW;
                    if (e.decH > 0) w.h = e.decH;
                    x += 2 * e.padX;
                    lineH = max(lineH, w.h);
                }
                if (e.heading) { newline(); y += 0.4 * e.fs; }
                else if (e.block) newline();
                break;
            }
            continue;
        }

        // 属性
        map<string, string> at;
        {
            size_t k = 0;
            while (k < attrs.size()) {
                while (k < attrs.size() && (isspace((unsigned char)attrs[k]) || attrs[k] == '/')) k++;
                size_t s = k;
                while (k < attrs.size() && !isspace((unsigned char)attrs[k]) && attrs[k] != '=' && attrs[k] != '/') k++;
                string nm = lower(attrs.substr(s, k - s));
                string val;
                while (k < attrs.size() && isspace((unsigned char)attrs[k])) k++;
                if (k < attrs.size() && attrs[k] == '=') {
                    k++;
                    while (k < attrs.size() && isspace((unsigned char)attrs[k])) k++;
                    if (k < attrs.size() && (attrs[k] == '"' || attrs[k] == '\'')) {
                        char qq = attrs[k++];
                        size_t e2 = attrs.find(qq, k);
                        if (e2 == string::npos) e2 = attrs.size();
                        val = attrs.substr(k, e2 - k);
                        k = e2 + 1;
                    } else {
                        size_t s2 = k;
                        while (k < attrs.size() && !isspace((unsigned char)attrs[k])) k++;
                        val = attrs.substr(s2, k - s2);
                    }
                }
                if (!nm.empty()) at[nm] = val;
            }
        }

        El e;
        e.tag = tag;
        e.id = at.count("id") ? at["id"] : "";
        if (at.count("class")) { stringstream cs(at["class"]); string c; while (cs >> c) e.cls.insert(c); }
        El &par = st.back();
        e.skip = par.skip || kSkipText.count(tag);
        e.block = kBlock.count(tag) > 0;
        e.heading = tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6';

        // 適用する宣言を (詳細度, 出現順) で畳む
        map<string, string> comp;
        for (auto &r : rules) {
            if (!r.tag.empty() && r.tag != tag) continue;
            if (!r.id.empty() && r.id != e.id) continue;
            bool ok = true;
            for (auto &c : r.cls) if (!e.cls.count(c)) ok = false;
            if (!ok) continue;
            for (auto &kv : r.d) comp[kv.first] = kv.second;
        }
        if (at.count("style")) for (auto &kv : parse_style_attr(at["style"])) comp[kv.first] = kv.second;

        double fs = par.fs * ua_mult(tag);
        if (tag == "html" || tag == "body") fs = par.fs;
        if (comp.count("font-size")) {
            Len L = parse_len(comp["font-size"]);
            if (L.set) fs = resolve(L, par.fs, root);
        }
        if (tag == "html") root = fs;
        e.fs = fs;

        if (!e.skip && (e.block || tag == "br")) { newline(); if (e.heading) y += 0.4 * fs; }

        bool widgetTag = tag == "a" || tag == "button" || tag == "input" || tag == "select" || tag == "textarea";
        if (!e.skip && widgetTag && !(tag == "a" && !at.count("href"))) {
            string type = at.count("type") ? lower(at["type"]) : "";
            if (!(tag == "input" && type == "hidden")) {
                Widget w;
                w.tag = tag == "input" ? "input:" + (type.empty() ? string("text") : type) : tag;
                w.fs = fs;
                w.x = x; w.y = y;
                double padX = 0, padY = 0;
                if (tag == "button" || (tag == "input" && (type == "submit" || type == "button"))) { padX = 8; padY = 3; }
                if (comp.count("padding")) parse_padding(comp["padding"], fs, padX, padY);
                double wd = 0, ht = 0;
                if (comp.count("width"))  { Len L = parse_len(comp["width"]);  if (L.set && L.u == 'p') wd = L.v; }
                if (comp.count("height")) { Len L = parse_len(comp["height"]); if (L.set && L.u == 'p') ht = L.v; }
                if (comp.count("min-height") && ht == 0) { Len L = parse_len(comp["min-height"]); if (L.set && L.u == 'p') ht = L.v; }
                string cl = lower(at.count("class") ? at["class"] : "");
                bool isPrimary = !primarySeen &&
                    (tag == "button" || type == "submit" || cl.find("primary") != string::npos || cl.find("cta") != string::npos);
                if (isPrimary) { w.primary = true; primarySeen = true; }

                bool immediate = (tag == "input" || tag == "select" || tag == "textarea");
                if (immediate) {
                    double lh = 1.4 * fs;
                    if (type == "checkbox" || type == "radio") { w.w = 13; w.h = 13; }
                    else if (type == "submit" || type == "button") {
                        w.label = at.count("value") ? at["value"] : "";
                        w.w = text_width(w.label, fs) + 2 * padX; w.h = lh + 2 * padY;
                    } else { w.w = 160; w.h = lh + 8; if (tag == "textarea") { w.w = 200; w.h = 60; } }
                    if (wd > 0) w.w = wd;
                    if (ht > 0) w.h = ht;
                    if (x + w.w > doc.W) { newline(); w.x = x; w.y = y; }
                    x += w.w + 4; lineH = max(lineH, w.h);
                    doc.ws.push_back(w);
                    if (tag == "input") continue;     // void: スタックには積まない
                } else {
                    e.widget = (int)doc.ws.size();
                    e.sx = x; e.sy = y; e.padX = padX; e.padY = padY; e.lh = 1.4 * fs;
                    e.decW = wd; e.decH = ht;          // 宣言サイズは閉じタグで推定値を置き換える
                    doc.ws.push_back(w);
                }
            }
        }
        if (kVoid.count(tag) || (!inner.empty() && inner.back() == '/')) continue;
        st.push_back(e);
    }
    newline();
    doc.H = y;
    return doc;
}

// ---------------------------------------------------------------- 解析
struct Jump { double body = 16, mx = 16, mn = 16, ratio = 1, low = 1; int chars = 0; string band; };

string band_of(double r) { return r < 1.5 ? "低" : r < 2.5 ? "中" : "高"; }

Jump analyze(const Doc &d) {
    Jump j;
    map<int, int> by;
    for (auto &r : d.runs) { by[(int)(r.fs * 2 + 0.5)] += r.chars; j.chars += r.chars; }
    int bestK = 32, bestC = -1;
    for (auto &kv : by) if (kv.second > bestC) { bestC = kv.second; bestK = kv.first; }
    j.body = bestK / 2.0;
    j.mx = j.mn = j.body;
    for (auto &r : d.runs) {
        if (r.chars < 2) continue;
        j.mx = max(j.mx, r.fs);
        j.mn = min(j.mn, r.fs);
    }
    j.ratio = j.mx / j.body;
    j.low = j.body / j.mn;
    j.band = band_of(j.ratio);
    return j;
}

// ---------------------------------------------------------------- 操作シミュレーション
double rect_gap(const Widget &a, const Widget &b) {
    double dx = max({b.x - (a.x + a.w), a.x - (b.x + b.w), 0.0});
    double dy = max({b.y - (a.y + a.h), a.y - (b.y + b.h), 0.0});
    return hypot(dx, dy);
}

void simulate(Doc &d, double body) {
    double px = d.W / 2, py = 0;
    for (auto &r : d.runs) if (r.tag.size() == 2 && r.tag[0] == 'h') { py = r.y; break; }   // 読み始め = 最初の見出し
    for (size_t i = 0; i < d.ws.size(); i++) {
        Widget &w = d.ws[i];
        double cx = w.x + w.w / 2, cy = w.y + w.h / 2;
        w.D = hypot(cx - px, cy - py);
        double We = max(1.0, min(w.w, w.h));
        w.T = 0.1 + 0.15 * log2(w.D / We + 1.0);                 // フィッツの法則
        px = cx; py = cy;
        if (We < 24) w.flags.push_back("小さい");
        double gap = 1e9;
        for (size_t j = 0; j < d.ws.size(); j++) if (j != i) gap = min(gap, rect_gap(w, d.ws[j]));
        if (gap < 8) w.flags.push_back("密");
        if (w.T > 1.0) w.flags.push_back("遠い");
        if (w.fs < body * 0.85 && w.tag != "input:checkbox" && w.tag != "input:radio") w.flags.push_back("文字小");
        if (w.primary && cy > 700) w.flags.push_back("主操作が折り返しの下");
        w.surface = w.flags.size() >= 2 || (w.primary && cy > 700);
    }
}

// ---------------------------------------------------------------- 出力
string fmt(double v) { char b[32]; snprintf(b, sizeof b, "%.2f", v); return b; }

string jump_svg(const Doc &d, const Jump &j, const string &url) {
    const int Wd = 900;
    ostringstream o;
    vector<const Run *> rs;
    for (auto &r : d.runs) if (r.chars >= 2) rs.push_back(&r);
    if (rs.size() > 40) rs.resize(40);
    double y = 70;
    vector<double> ys;
    for (auto *r : rs) { double s = min(r->fs, 64.0); y += s * 1.35 + 6; ys.push_back(y); }
    o << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << Wd << "\" height=\"" << (int)(y + 30)
      << "\" viewBox=\"0 0 " << Wd << " " << (int)(y + 30) << "\" font-family=\"Hiragino Sans, Noto Sans CJK JP, Yu Gothic, Meiryo, sans-serif\">\n";
    o << "<rect width=\"100%\" height=\"100%\" fill=\"#fff\"/>\n";
    o << "<text x=\"20\" y=\"28\" font-size=\"18\" font-weight=\"bold\">ジャンプ率 " << fmt(j.ratio) << "（" << j.band
      << "）  本文 " << fmt(j.body) << "px / 最大 " << fmt(j.mx) << "px / 最小 " << fmt(j.mn) << "px</text>\n";
    o << "<text x=\"20\" y=\"48\" font-size=\"12\" fill=\"#666\">" << xml_esc(url) << "</text>\n";
    for (size_t k = 0; k < rs.size(); k++) {
        const Run &r = *rs[k];
        double s = min(r.fs, 64.0);
        double yy = ys[k];
        o << "<text x=\"20\" y=\"" << fmt(yy) << "\" font-size=\"" << fmt(s) << "\">" << xml_esc(r.snippet) << "</text>\n";
        double bw = max(4.0, r.fs / j.mx * 220.0);
        o << "<rect x=\"560\" y=\"" << fmt(yy - 10) << "\" width=\"" << fmt(bw) << "\" height=\"10\" fill=\""
          << (r.fs > j.body * 1.2 ? "#d9534f" : r.fs < j.body * 0.9 ? "#999" : "#5b8def") << "\"/>\n";
        o << "<text x=\"" << fmt(560 + bw + 6) << "\" y=\"" << fmt(yy) << "\" font-size=\"11\" fill=\"#444\">"
          << xml_esc(r.tag) << " " << fmt(r.fs) << "px ×" << fmt(r.fs / j.body) << "</text>\n";
    }
    o << "</svg>\n";
    return o.str();
}

string layout_svg(const Doc &d, const string &url) {
    int H = (int)max(200.0, d.H + 60);
    ostringstream o;
    o << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << (int)d.W + 40 << "\" height=\"" << H
      << "\" font-family=\"Hiragino Sans, Noto Sans CJK JP, Yu Gothic, Meiryo, sans-serif\">\n<rect width=\"100%\" height=\"100%\" fill=\"#fafafa\"/>\n";
    o << "<text x=\"20\" y=\"16\" font-size=\"12\" fill=\"#666\">推定レイアウト（実エンジンではない）" << xml_esc(url) << "</text>\n";
    o << "<rect x=\"20\" y=\"24\" width=\"" << (int)d.W << "\" height=\"" << (int)d.H << "\" fill=\"#fff\" stroke=\"#ccc\"/>\n";
    o << "<line x1=\"20\" y1=\"" << 24 + 700 << "\" x2=\"" << 20 + (int)d.W << "\" y2=\"" << 24 + 700
      << "\" stroke=\"#bbb\" stroke-dasharray=\"4\"/>\n";
    for (size_t i = 0; i < d.ws.size(); i++) {
        auto &w = d.ws[i];
        o << "<rect x=\"" << fmt(20 + w.x) << "\" y=\"" << fmt(24 + w.y) << "\" width=\"" << fmt(w.w) << "\" height=\"" << fmt(w.h)
          << "\" fill=\"" << (w.surface ? "#fde2e1" : "#e3f0ff") << "\" stroke=\"" << (w.surface ? "#d9534f" : "#5b8def") << "\"/>\n";
        o << "<text x=\"" << fmt(20 + w.x + 2) << "\" y=\"" << fmt(24 + w.y + 10) << "\" font-size=\"9\">" << i << " " << xml_esc(utf8_head(w.label, 8)) << "</text>\n";
    }
    o << "</svg>\n";
    return o.str();
}

string join(const vector<string> &v, const string &sep) {
    string s;
    for (size_t i = 0; i < v.size(); i++) { if (i) s += sep; s += v[i]; }
    return s;
}

string slurp(const string &path) {
    stringstream ss;
    if (path == "-") ss << cin.rdbuf();
    else { ifstream f(path, ios::binary); if (!f) { fprintf(stderr, "jump: 読めない: %s\n", path.c_str()); exit(2); } ss << f.rdbuf(); }
    return ss.str();
}

void append_row(const string &path, const vector<string> &cols) {
    ofstream f(path, ios::app);
    for (size_t i = 0; i < cols.size(); i++) { if (i) f << '\t'; f << hex_encode(cols[i]); }
    f << '\n';
}

vector<vector<string>> read_rows(const string &path) {
    vector<vector<string>> rows;
    ifstream f(path);
    string line;
    while (getline(f, line)) {
        if (line.empty()) continue;
        vector<string> cols;
        stringstream ss(line);
        string c;
        while (getline(ss, c, '\t')) cols.push_back(hex_maybe(c));
        rows.push_back(cols);
    }
    return rows;
}

double pct(vector<double> v, double p) {
    if (v.empty()) return 0;
    sort(v.begin(), v.end());
    double k = p * (v.size() - 1);
    size_t a = (size_t)floor(k), b = (size_t)ceil(k);
    return v[a] + (v[b] - v[a]) * (k - a);
}

int cmd_scan(int argc, char **argv) {
    string file = argc > 0 ? argv[0] : "-", url = file, out, svg, ux, lsvg, model;
    double W = 800;
    for (int i = 1; i < argc; i++) {
        string a = argv[i];
        auto nx = [&]() -> string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--url") url = nx(); else if (a == "--out") out = nx(); else if (a == "--svg") svg = nx();
        else if (a == "--ux") ux = nx(); else if (a == "--layout-svg") lsvg = nx(); else if (a == "--model") model = nx();
        else if (a == "--width") W = atof(nx().c_str());
    }
    Doc d = parse_html(slurp(file), W);
    Jump j = analyze(d);
    simulate(d, j.body);

    printf("対象 %s\n", url.c_str());
    printf("ジャンプ率 %s（%s）  本文 %spx / 最大 %spx / 最小 %spx / 文字数 %d\n", fmt(j.ratio).c_str(), j.band.c_str(),
           fmt(j.body).c_str(), fmt(j.mx).c_str(), fmt(j.mn).c_str(), j.chars);
    printf("本文÷最小 %s（小さい注記の落差）\n", fmt(j.low).c_str());
    if (!model.empty()) {
        for (auto &r : read_rows(model)) {
            if (r.size() >= 6 && r[0] == "ratio") {
                double p25 = atof(r[2].c_str()), p50 = atof(r[3].c_str()), p75 = atof(r[4].c_str());
                const char *pos = j.ratio < p25 ? "学習例の下位4分の1より低い" : j.ratio < p50 ? "学習例の中央より下"
                                  : j.ratio < p75 ? "学習例の中央より上" : "学習例の上位4分の1より高い";
                printf("学習モデル比較 %s（学習例 n=%s, 25%%=%s 中央=%s 75%%=%s）\n", pos, r[1].c_str(), fmt(p25).c_str(), fmt(p50).c_str(), fmt(p75).c_str());
            }
        }
    }
    printf("\n操作シミュレーション（推定レイアウト 幅%dpx、読み始め=最初の見出し、DOM順にポインタ移動）\n", (int)W);
    int surf = 0;
    for (size_t i = 0; i < d.ws.size(); i++) {
        auto &w = d.ws[i];
        printf("  #%zu %-14s %-10s 位置(%d,%d) 大きさ%dx%d 移動%.2fs %s%s\n", i, w.tag.c_str(),
               utf8_head(w.label, 10).c_str(), (int)w.x, (int)w.y, (int)w.w, (int)w.h, w.T,
               w.flags.empty() ? "" : ("[" + join(w.flags, "/") + "] ").c_str(), w.surface ? "→ すぐ出す" : "");
        if (w.surface) surf++;
    }
    printf("やりづらい箇所 %d 件を即時に出す対象にした。\n", surf);
    printf("忠実度 est（推定。実ビューとの差は後で直す対象）\n");

    if (!out.empty())
        append_row(out, {url, fmt(j.body), fmt(j.mx), fmt(j.mn), fmt(j.ratio), to_string(j.chars), j.band, "est"});
    if (!ux.empty())
        for (size_t i = 0; i < d.ws.size(); i++) {
            auto &w = d.ws[i];
            append_row(ux, {url, to_string(i), w.tag, w.label, fmt(w.x), fmt(w.y), fmt(w.w), fmt(w.h), fmt(w.T),
                            join(w.flags, "/"), w.surface ? "now" : "-", "est"});
        }
    if (!svg.empty()) { ofstream(svg) << jump_svg(d, j, url); printf("SVG %s\n", svg.c_str()); }
    if (!lsvg.empty()) { ofstream(lsvg) << layout_svg(d, url); printf("SVG %s\n", lsvg.c_str()); }
    return 0;
}

int cmd_learn(int argc, char **argv) {
    string in = argc > 0 ? argv[0] : "samples.hex", out = argc > 1 ? argv[1] : "jump_model.hex";
    vector<double> ratio, body;
    for (auto &r : read_rows(in)) {
        if (r.size() < 5) continue;
        body.push_back(atof(r[1].c_str()));
        ratio.push_back(atof(r[4].c_str()));
    }
    if (ratio.empty()) { fprintf(stderr, "jump: 学習できる行がない (%s)\n", in.c_str()); return 1; }
    ofstream(out, ios::trunc).close();
    for (auto &kv : vector<pair<string, vector<double> *>>{{"ratio", &ratio}, {"body", &body}}) {
        auto &v = *kv.second;
        append_row(out, {kv.first, to_string(v.size()), fmt(pct(v, .25)), fmt(pct(v, .5)), fmt(pct(v, .75)),
                         fmt(*min_element(v.begin(), v.end())), fmt(*max_element(v.begin(), v.end()))});
    }
    printf("学習 n=%zu → %s\n", ratio.size(), out.c_str());
    return 0;
}

int cmd_dump(int argc, char **argv) {
    if (argc < 1) { fprintf(stderr, "jump dump FILE.hex\n"); return 1; }
    for (auto &r : read_rows(argv[0])) puts(join(r, "\t").c_str());
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        fputs("使い方: jump scan FILE|- [オプション] / jump learn [samples.hex] [model.hex] / jump dump FILE.hex\n", stderr);
        return 1;
    }
    string c = argv[1];
    if (c == "scan") return cmd_scan(argc - 2, argv + 2);
    if (c == "learn") return cmd_learn(argc - 2, argv + 2);
    if (c == "dump") return cmd_dump(argc - 2, argv + 2);
    fprintf(stderr, "jump: 知らないコマンド %s\n", c.c_str());
    return 1;
}
