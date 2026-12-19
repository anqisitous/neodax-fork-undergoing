#include "nx_give.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>

namespace {

std::string load(const std::string &p) {
    std::string s;
    FILE *f = std::fopen(p.c_str(), "rb");
    if (!f) return s;
    char b[65536]; size_t got;
    while ((got = std::fread(b, 1, sizeof b, f)) > 0) s.append(b, got);
    std::fclose(f);
    return s;
}

void walk(const std::string &dir, std::vector<std::string> &out) {
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> subs;
    while (struct dirent *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        if (std::strcmp(e->d_name, "build") == 0) continue;
        if (std::strcmp(e->d_name, "bin") == 0) continue;
        std::string p = dir + "/" + e->d_name;
        struct stat st;
        if (stat(p.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) subs.push_back(p); else out.push_back(p);
    }
    closedir(d);
    for (const std::string &s : subs) walk(s, out);
}

bool ends(const std::string &s, const char *e) {
    size_t n = std::strlen(e);
    return s.size() >= n && s.compare(s.size() - n, n, e) == 0;
}

bool is_src(const std::string &f) {
    return ends(f,".c")||ends(f,".cc")||ends(f,".cpp")||ends(f,".mm")||
           ends(f,".h")||ends(f,".hpp")||ends(f,".m");
}

void split_tokens(const std::string &s, std::vector<std::string> &out) {
    std::string cur;
    for (size_t i = 0; i <= s.size(); ++i) {
        char c = (i < s.size()) ? s[i] : '\n';
        if (c == ',' || c == '\n' || c == '\r' || c == '\t') {
            // trim
            size_t a = 0, b = cur.size();
            while (a < b && (cur[a]==' '||cur[a]=='\t')) ++a;
            while (b > a && (cur[b-1]==' '||cur[b-1]=='\t')) --b;
            if (b > a) out.push_back(cur.substr(a, b-a));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
}

} // namespace

extern "C" int nx_give(const char *req, const char *dir, FILE *out) {
    if (!out) out = stdout;
    if (!req || !*req) { std::fprintf(out, "give: 要件が無い\n"); return 2; }
    std::string base = (dir && *dir) ? dir : ".";
    while (base.size() > 1 && base.back() == '/') base.pop_back();

    // req: comma/newline separated tokens, or a file path containing tokens.
    std::vector<std::string> tokens;
    struct stat rst;
    if (stat(req, &rst) == 0 && S_ISREG(rst.st_mode)) {
        split_tokens(load(req), tokens);
    } else {
        split_tokens(req, tokens);
    }
    if (tokens.empty()) { std::fprintf(out, "give: 要件トークンが空\n"); return 2; }

    std::vector<std::string> files;
    walk(base, files);

    // Read source bodies once; record per-file presence.
    struct F { std::string path; std::string body; };
    std::vector<F> src;
    for (const std::string &f : files) {
        if (!is_src(f)) continue;
        F e; e.path = f; e.body = load(f);
        src.push_back(e);
    }

    int missing = 0;
    for (const std::string &t : tokens) {
        int hits = 0;
        for (const F &f : src) {
            if (f.body.find(t) != std::string::npos) {
                std::fprintf(out, "HIT\t%s\t%s\n", t.c_str(), f.path.c_str());
                hits++;
            }
        }
        std::fprintf(out, "REQ\t%s\tpresent=%d\tfiles=%d\n", t.c_str(), hits > 0 ? 1 : 0, hits);
        if (hits == 0) missing++;
    }

    std::fprintf(out, "GIVE\tsrc_files=%zu\treq=%zu\tmissing=%d\tbase=%s\n",
                 src.size(), tokens.size(), missing, base.c_str());
    return missing == 0 ? 0 : 1;
}
