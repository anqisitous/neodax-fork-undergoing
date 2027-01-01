#include "fetcher.hpp"

#include "integration/web/nx_web.hpp"

#include <cctype>
#include <iostream>

namespace {

std::string text_of_html(const std::string &html) {
    std::string out;
    bool tag = false;
    bool script = false;
    for (size_t i = 0; i < html.size();) {
        if (html.compare(i, 7, "<script") == 0 || html.compare(i, 6, "<style") == 0) {
            const size_t close = html.find("</", i);
            if (close == std::string::npos) break;
            const size_t end = html.find('>', close);
            if (end == std::string::npos) break;
            i = end + 1;
            script = false;
            continue;
        }
        if (html[i] == '<') { tag = true; ++i; continue; }
        if (html[i] == '>') { tag = false; ++i; continue; }
        if (!tag && !script) {
            if (html.compare(i, 5, "&amp;") == 0) { out += '&'; i += 5; continue; }
            if (html.compare(i, 4, "&lt;") == 0) { out += '<'; i += 4; continue; }
            if (html.compare(i, 4, "&gt;") == 0) { out += '>'; i += 4; continue; }
            if (html.compare(i, 6, "&quot;") == 0) { out += '"'; i += 6; continue; }
            out += html[i];
        }
        ++i;
    }
    std::string cleaned;
    bool space = false;
    for (char c : out) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            space = true;
        } else {
            if (space && !cleaned.empty()) cleaned += ' ';
            space = false;
            cleaned += c;
        }
    }
    return cleaned;
}

} // namespace

std::string fetch(const std::string &url, int timeout_seconds) {
    nxweb::Request request;
    request.id = "fetcher";
    request.url = url;
    request.kind = nxweb::RequestKind::Page;
    request.max_bytes = 200000;
    const nxweb::Response response = nxweb::native_fetch(request, "", timeout_seconds);
    if (response.status >= 400 || (response.status == 0 && response.body.empty())) return "";
    return response.body;
}

std::string fetch_text(const std::string &url, int timeout_seconds, size_t limit) {
    std::string text = text_of_html(fetch(url, timeout_seconds));
    if (text.size() > limit) text.resize(limit);
    return text;
}

#ifdef NX_FETCHER_CLI
int main(int argc, char **argv) {
    if (argc < 2) {
        std::cerr << "usage: fetcher URL\n";
        return 2;
    }
    std::cout << fetch_text(argv[1]) << '\n';
    return 0;
}
#endif
