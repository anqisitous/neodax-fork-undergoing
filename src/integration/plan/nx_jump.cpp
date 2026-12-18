#include "nx_jump.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

namespace {

/* 見出し段の既定比 (UA 既定・h6=0.75 に対する本文比 %)。
   外部 CSS を読まない代わりの「段の設計」の値。 */
const int kDefaultPercent[7] = {100, 200, 150, 117, 100, 83, 75};

struct Tok {
    bool is_tag = false;
    std::string text;   /* タグ名 (小文字) またはテキスト */
    std::string attrs;  /* タグの属性列 (元のまま) */
};

std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

/* style="font-size:24px" のような属性列から px を探す。 */
bool font_px_in(const std::string &attrs, double &out) {
    size_t p = lower(attrs).find("font-size");
    if (p == std::string::npos) return false;
    size_t d = attrs.find_first_of("0123456789", p);
    if (d == std::string::npos) return false;
    out = std::atof(attrs.c_str() + d);
    return out > 0;
}

/* <font size="5"> の legacy 尺 (3=100%、1 段 ±20%)。 */
bool font_legacy(const std::string &attrs, double &out) {
    size_t p = attrs.find("size");
    if (p == std::string::npos) return false;
    size_t d = attrs.find_first_of("0123456789", p);
    if (d == std::string::npos) return false;
    int n = std::atoi(attrs.c_str() + d);
    if (n < 1 || n > 7) return false;
    out = 16.0 * std::pow(1.2, n - 3);
    return true;
}

std::string esc(std::string s) {
    std::string o;
    for (char c : s) {
        switch (c) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            default:  o += c;
        }
    }
    return o;
}

/* TSV の 1 列に使えない文字を空欄に落とす。 */
std::string tsv_clean(const std::string &s) {
    std::string o;
    for (char c : s)
        if (c != '\t' && c != '\n' && c != '\r') o += c;
    return o;
}

std::vector<nx_jump_el_t> g_last;
double g_body = 16.0;

/* 事実を 1 枚分の行にする (TSV 書き出しと報告の共通材料)。 */
void build_elements(const std::vector<Tok> &toks, const std::string &src) {
    g_last.clear();
    std::string text;
    for (const Tok &t : toks) {
        if (!t.is_tag) { text += t.text; continue; }
        /* 開きタグの判定は先に slash を剥いてから行う (</p> は "p") */
        const std::string closed = (!t.text.empty() && t.text[0] == '/')
                                       ? t.text.substr(1) : std::string();
        const std::string &tag = closed.empty() ? t.text : closed;
        bool heading = tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6';
        bool block = heading || tag == "p" || tag == "li" || tag == "blockquote" ||
                     tag == "td" || tag == "th" || tag == "figcaption" ||
                     tag == "dt" || tag == "dd";
        if (!closed.empty()) {  /* 閉じ: 直前のテキストを块として確定する */
            if (!text.empty() && block) {
                nx_jump_el_t e;
                e.tag = closed;
                e.level = heading ? closed[1] - '0' : 0;
                double px = 0;
                const Tok *openTok = nullptr;
                /* 対応する開きタグの属性からサイズを取る */
                for (int i = (int)toks.size() - 1; i >= 0; i--) {
                    if (toks[i].is_tag && toks[i].text == closed && toks[i].attrs.size()) {
                        openTok = &toks[i];
                        break;
                    }
                }
                if (openTok) {
                    if (!font_px_in(openTok->attrs, px))
                        font_legacy(openTok->attrs, px);
                }
                if (px <= 0) {
                    if (e.level > 0) px = g_body * kDefaultPercent[e.level] / 100.0;
                    else if (e.tag == "small") px = g_body * 0.8;
                    else if (e.tag == "th")    px = g_body * 1.0; /* 太さは別 */
                    else                        px = g_body;
                }
                e.size_px = px;
                if (e.level > 0) e.jump = px / g_body * 100.0;
                std::string s = text;
                if (s.size() > 40) s = s.substr(0, 40) + "…";
                e.text = tsv_clean(s);
                g_last.push_back(e);
            }
            if (block) text.clear();
            continue;
        }
        /* 開きタグ: 本文サイズの宣言 (body 直下) を拾う */
        if (tag == "body") {
            double px = 0;
            if (font_px_in(t.attrs, px)) g_body = px;
        }
        if (tag == "br" || tag == "p") { /* p は空でも块として扱う */ }
    }
    (void)src;
}

} // namespace

const std::vector<nx_jump_el_t> &nx_jump_last_elements() { return g_last; }
double nx_jump_last_body_size() { return g_body; }

std::string nx_jump_svg(const char *html_path) {
    /* 幅は共通、高さは文字サイズに比例。块を縦に積む。 */
    const double W = 720, X = 24, Y0 = 28;
    double y = Y0;
    std::ostringstream o;
    o << "<?xml version='1.0' encoding='UTF-8'?>\n"
      << "<svg xmlns='http://www.w3.org/2000/svg' width='" << W << "' height='"
      << (int)(y + 8) << "'>\n"
      << "<rect width='100%' height='100%' fill='#14161a'/>\n";
    for (const nx_jump_el_t &e : g_last) {
        double h = std::max(10.0, e.size_px * 1.6);
        const char *fill = e.level ? "#4a7fd0" : "#3a3f4b";
        o << "<g data-file='" << esc(html_path ? html_path : "")
          << "' data-tag='" << esc(e.tag) << "' data-size='" << e.size_px << "'";
        if (e.level) o << " data-jump='" << (int)std::lround(e.jump) << "'";
        o << ">\n"
          << "  <rect x='" << X << "' y='" << y << "' width='" << (W - X * 2)
          << "' height='" << h << "' fill='" << fill
          << "' stroke='#6c7482'/>\n"
          << "  <text x='" << (X + 6) << "' y='" << (y + e.size_px)
          << "' font-size='" << e.size_px << "' fill='#e6e9ef'>"
          << esc(e.text) << "</text>\n"
          << "</g>\n";
        y += h + 4;
    }
    o << "</svg>\n";
    /* 高さを後から正しく出すための置換 (先頭の height 属性) */
    std::string s = o.str();
    std::ostringstream hh;
    hh << (int)(y + 8);
    size_t a = s.find("width='" + std::to_string((int)W) + "' height='");
    if (a != std::string::npos) {
        size_t b = s.find('\'', a + std::string("width='" + std::to_string((int)W) + "' height='").size());
        if (b != std::string::npos)
            s = s.substr(0, a + std::string("width='" + std::to_string((int)W) + "' height='").size()) +
                hh.str() + s.substr(b);
    }
    return s;
}

int nx_jump_extract(const char *html_path, const char *tsv_path,
                    std::string &err) {
    std::ifstream f(html_path);
    if (!f) { err = "cannot open " + std::string(html_path); return 0; }
    g_body = 16.0;

    std::stringstream ss; ss << f.rdbuf();
    std::string s = ss.str();

    /* 1 回の走査でタグとテキストに分ける (HTML 全体を DOM にしない) */
    std::vector<Tok> toks;
    size_t i = 0;
    Tok cur;
    while (i < s.size()) {
        size_t lt = s.find('<', i);
        if (lt == std::string::npos) break;
        if (lt > i) {
            cur = Tok(); cur.is_tag = false;
            cur.text = s.substr(i, lt - i);
            toks.push_back(cur);
        }
        if (s.compare(lt, 4, "<!--") == 0) {
            size_t e = s.find("-->", lt);
            if (e == std::string::npos) break;
            i = e + 3;
            continue;
        }
        size_t gt = s.find('>', lt);
        if (gt == std::string::npos) break;
        cur = Tok(); cur.is_tag = true;
        std::string inner = s.substr(lt + 1, gt - lt - 1);
        size_t sp = inner.find_first_of(" \t\n\r");
        if (sp == std::string::npos) { cur.text = lower(inner); }
        else {
            cur.text = lower(inner.substr(0, sp));
            cur.attrs = inner.substr(sp + 1);
        }
        toks.push_back(cur);
        i = gt + 1;
    }

    build_elements(toks, html_path);
    if (g_last.empty()) { err = "no block elements found"; return 0; }

    if (tsv_path) {
        std::ofstream t(tsv_path, std::ios::app);
        if (!t) { err = "cannot write " + std::string(tsv_path); return 0; }
        for (const nx_jump_el_t &e : g_last)
            t << tsv_clean(html_path) << '\t' << e.tag << '\t'
              << (int)std::lround(e.size_px) << '\t' << e.level << '\n';
    }
    return (int)g_last.size();
}

int nx_jump_report(const char *html_path, const char *svg_path, FILE *out,
                   std::string &err) {
    if (g_last.empty()) {
        /* 抽出をまだなら、ここでやる (TSV は出さない) */
        int n = nx_jump_extract(html_path, NULL, err);
        if (n <= 0) return 1;
    }
    fprintf(out, "# ジャンプ率 (%s)\n", html_path);
    fprintf(out, "# 本文サイズ: %.0fpx\n", g_body);
    fprintf(out, "# タグ\t段\tサイズ(px)\tジャンプ率(%%)\t判定\n");
    int findings = 0;
    for (const nx_jump_el_t &e : g_last) {
        if (!e.level) continue;
        const char *verdict = "OK";
        if (e.jump < 120)      { verdict = "FINDING 見出しが効いていない"; findings++; }
        else if (e.jump > 300) { verdict = "FINDING 飛びすぎ";            findings++; }
        fprintf(out, "%s\t%d\t%.0f\t%.0f%%\t%s\n",
                e.tag.c_str(), e.level, e.size_px, e.jump, verdict);
    }
    fprintf(out, "# 見出し %zu 件 / 全块 %zu 件 / FINDING %d 件\n",
            std::count_if(g_last.begin(), g_last.end(),
                          [](const nx_jump_el_t &e){ return e.level > 0; }),
            g_last.size(), findings);
    if (svg_path) {
        std::ofstream f(svg_path);
        if (!f) { err = "cannot write " + std::string(svg_path); return 2; }
        f << nx_jump_svg(html_path);
    }
    return 0;
}
