#include "nx_view.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "nx_jump.hpp"

#if defined(__APPLE__)
#include <ApplicationServices/ApplicationServices.h>
#endif

namespace nxview {

Kind kind_from_path(const char *path) {
    if (!path) return Kind::Unknown;
    std::string p = path;
    size_t d = p.find_last_of('.');
    std::string ext = d == std::string::npos ? "" : p.substr(d + 1);
    for (char &c : ext) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (ext == "txt" || ext == "md") return Kind::Txt;
    if (ext == "html" || ext == "htm") return Kind::Html;
    if (ext == "pdf") return Kind::Pdf;
    if (ext == "pptx") return Kind::Pptx;
    return Kind::Unknown;
}

const char *kind_name(Kind k) {
    switch (k) {
        case Kind::Txt:  return "txt";
        case Kind::Html: return "html";
        case Kind::Pdf:  return "pdf";
        case Kind::Pptx: return "pptx";
        default:         return "unknown";
    }
}

/* ---- txt: 段落ごとに 1 ウィジェット ---- */
static bool load_txt(const char *path, std::vector<Widget> &out, std::string &err) {
    std::ifstream f(path);
    if (!f) { err = std::string("cannot open ") + path; return false; }
    std::stringstream ss; ss << f.rdbuf();
    std::string text = ss.str();

    double y = 24;
    int para = 0;
    std::string cur;
    auto flush = [&]() {
        if (cur.empty()) return;
        Widget w;
        int lines = 1;
        for (size_t i = 0; i < cur.size(); ++i) if (cur[i] == '\n') ++lines;
        w.name = "p" + std::to_string(++para);
        w.x = 24; w.y = y; w.w = 600;
        w.h = 16.0f * lines + 8;
        w.text = cur.substr(0, 60);
        out.push_back(w);
        y += w.h + 6;
        cur.clear();
    };
    std::istringstream is(text);
    std::string line;
    while (std::getline(is, line)) {
        if (line.empty()) { flush(); continue; }
        if (!cur.empty()) cur += '\n';
        cur += line;
    }
    flush();
    if (out.empty()) { err = "no text"; return false; }
    return true;
}

/* ---- html: jump の抽出をそのまま widget にする ---- */
static bool load_html(const char *path, std::vector<Widget> &out, std::string &err) {
    if (nx_jump_extract(path, nullptr, err) <= 0) return false;
    double y = 24;
    int i = 0;
    for (const nx_jump_el_t &e : nx_jump_last_elements()) {
        if (e.text.empty()) continue;
        Widget w;
        w.name = e.tag + std::to_string(++i);
        w.x = 24; w.y = y; w.w = 620;
        w.h = e.size_px * 1.6 > 12 ? e.size_px * 1.6 : 12;
        w.text = e.text;
        out.push_back(w);
        y += w.h + 4;
    }
    if (out.empty()) { err = "no blocks"; return false; }
    return true;
}

/* ---- pdf: ページごとに 1 ウィジェット (CoreGraphics) ---- */
static bool load_pdf(const char *path, std::vector<Widget> &out, std::string &err) {
#if defined(__APPLE__)
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        kCFAllocatorDefault, (const UInt8 *)path, (CFIndex)std::strlen(path), false);
    if (!url) { err = "bad url"; return false; }
    CGPDFDocumentRef doc = CGPDFDocumentCreateWithURL(url);
    CFRelease(url);
    if (!doc) { err = std::string("cannot open pdf ") + path; return false; }
    size_t n = CGPDFDocumentGetNumberOfPages(doc);
    for (size_t i = 1; i <= n; ++i) {
        CGPDFPageRef page = CGPDFDocumentGetPage(doc, i);
        CGRect box = CGPDFPageGetBoxRect(page, kCGPDFMediaBox);
        Widget w;
        w.name = "page" + std::to_string(i);
        /* 2 列に並べる ( emulator の表示域に収めるため) */
        w.x = 24 + (double)((i - 1) % 2) * 320;
        w.y = 24 + (double)((i - 1) / 2) * 420;
        w.w = 300; w.h = 400;
        (void)box;
        out.push_back(w);
    }
    CGPDFDocumentRelease(doc);
    if (out.empty()) { err = "pdf has no pages"; return false; }
    return true;
#else
    (void)path; (void)out;
    err = "pdf は macOS でだけ読める";
    return false;
#endif
}

/* ---- pptx: スライドごとに 1 ウィジェット (unzip で slide XML) ---- */
static std::string shell(const std::string &cmd) {
    std::string out;
    char buf[4096];
    FILE *p = popen(cmd.c_str(), "r");
    if (!p) return out;
    while (std::fgets(buf, sizeof buf, p)) out += buf;
    pclose(p);
    return out;
}

static std::string slide_text(const std::string &xml) {
    /* <a:t>…</a:t> をつなげる (先頭 80 文字) */
    std::string text;
    size_t p = 0;
    while ((p = xml.find("<a:t>", p)) != std::string::npos) {
        size_t e = xml.find("</a:t>", p);
        if (e == std::string::npos) break;
        text += xml.substr(p + 5, e - p - 5);
        p = e + 6;
        if (text.size() > 80) break;
    }
    return text.substr(0, 80);
}

static bool load_pptx(const char *path, std::vector<Widget> &out, std::string &err) {
    std::string q = std::string("'") + path + "'";
    std::string list = shell("/usr/bin/unzip -l " + q + " 2>/dev/null");
    if (list.empty()) { err = std::string("cannot read ") + path; return false; }
    std::istringstream is(list);
    std::string line;
    std::vector<int> slides;
    while (std::getline(is, line)) {
        size_t p = line.find("ppt/slides/slide");
        if (p == std::string::npos) continue;
        size_t e = line.find(".xml", p);
        if (e == std::string::npos) continue;
        int n = std::atoi(line.c_str() + p + 16);
        slides.push_back(n);
    }
    if (slides.empty()) { err = "no slides"; return false; }
    for (int n : slides) {
        std::string xml = shell("/usr/bin/unzip -p " + q +
                                " ppt/slides/slide" + std::to_string(n) + ".xml 2>/dev/null");
        Widget w;
        w.name = "slide" + std::to_string(n);
        w.x = 24 + (double)((n - 1) % 2) * 320;
        w.y = 24 + (double)((n - 1) / 2) * 260;
        w.w = 300; w.h = 240;
        w.text = slide_text(xml);
        out.push_back(w);
    }
    return true;
}

bool load(const char *path, std::vector<Widget> &out, std::string &err) {
    out.clear();
    Kind k = kind_from_path(path);
    switch (k) {
        case Kind::Txt:  return load_txt(path, out, err);
        case Kind::Html: return load_html(path, out, err);
        case Kind::Pdf:  return load_pdf(path, out, err);
        case Kind::Pptx: return load_pptx(path, out, err);
        default: err = std::string("unknown view type: ") + path; return false;
    }
}

} // namespace nxview
