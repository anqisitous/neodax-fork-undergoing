#include "nx_layers.hpp"

#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>

namespace {

bool src_name(const char *n) {
    const char *exts[] = {".c", ".cc", ".cpp", ".mm", ".h", ".hpp", ".node"};
    size_t len = std::strlen(n);
    for (const char *e : exts) {
        size_t m = std::strlen(e);
        if (len > m && std::strcmp(n + len - m, e) == 0) return true;
    }
    return false;
}

std::string load(const std::string &p) {
    std::string s;
    FILE *f = std::fopen(p.c_str(), "rb");
    if (!f) return s;
    char b[65536];
    size_t got;
    while ((got = std::fread(b, 1, sizeof b, f)) > 0) s.append(b, got);
    std::fclose(f);
    return s;
}

void walk(const std::string &dir, std::vector<std::string> &out) {
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> subs;
    while (struct dirent *e = readdir(d)) {
        if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0) continue;
        if (e->d_name[0] == '.') continue;
        if (std::strcmp(e->d_name, "build") == 0) continue;
        std::string p = dir + "/" + e->d_name;
        struct stat st;
        if (stat(p.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) subs.push_back(p);
        else if (src_name(e->d_name)) out.push_back(p);
    }
    closedir(d);
    for (const std::string &s : subs) walk(s, out);
}

std::string rel(const std::string &p, const std::string &base) {
    if (p.compare(0, base.size() + 1, base + "/") == 0) return p.substr(base.size() + 1);
    return p;
}

unsigned long long fnv(const std::string &s) {
    unsigned long long h = 1469598103934665603ULL;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    return h;
}

bool ends(const std::string &s, const char *e) {
    size_t n = std::strlen(e);
    return s.size() >= n && s.compare(s.size() - n, n, e) == 0;
}

int layer_of(const std::string &r, const std::string &src) {
    if (ends(r, ".node")) return 0;
    const bool hdr = ends(r, ".h") || ends(r, ".hpp");
    const bool has_arr = src.find("std::vector") != std::string::npos ||
                         src.find("float *") != std::string::npos ||
                         src.find("float*") != std::string::npos;
    const bool has_cls = src.find("class ") != std::string::npos ||
                         src.find("struct ") != std::string::npos;
    if (has_arr) return 1;
    if (has_cls) return 2;
    if (hdr) return 2;
    return 3;
}

const int kWeight[4] = {4, 3, 3, 1};
const char *kName[4] = {"abstract", "array", "class", "impl"};

} // namespace

extern "C" int nx_layers_scan(const char *root, FILE *out) {
    if (!out) out = stdout;
    std::string base = (root && *root) ? root : ".";
    while (base.size() > 1 && base.back() == '/') base.pop_back();

    std::vector<std::string> files;
    walk(base, files);

    int count[4] = {0, 0, 0, 0};
    int points[4] = {0, 0, 0, 0};
    std::map<std::string, std::string> owner;
    std::set<std::string> declared;
    for (const std::string &f : files) {
        const std::string r = rel(f, base);
        const std::string src = load(f);
        const int L = layer_of(r, src);
        count[L]++;
        points[L] += kWeight[L];
        std::fprintf(out, "LAYER\t%s\t%s\t+%d\n", kName[L], r.c_str(), kWeight[L]);
        std::set<std::string> syms;
        size_t at = 0;
        while ((at = src.find("\n", at)) != std::string::npos) {
            at++;
            if (src.compare(at, 5, "node ") == 0 || src.compare(at, 5, "link ") == 0) {
                size_t b = src.find_first_not_of(" \t", at + 5);
                size_t e = src.find_first_of(" \t\r\n{", b);
                if (b != std::string::npos && e != std::string::npos && e > b)
                    syms.insert(src.substr(b, e - b));
            }
        }
        for (const std::string &s : syms) {
            std::map<std::string, std::string>::iterator it = owner.find(s);
            if (it == owner.end()) { owner[s] = r; continue; }
            if (it->second == r) continue;
            std::fprintf(out, "DUP\t%s\t%s\t%s\n", s.c_str(), it->second.c_str(), r.c_str());
        }
    }

    std::fprintf(out, "LAYERS\tabstract=%d(%d)\tarray=%d(%d)\tclass=%d(%d)\timpl=%d(%d)\n",
                 points[0], count[0], points[1], count[1],
                 points[2], count[2], points[3], count[3]);
    return count[0] > 0 ? 0 : 1;
}

extern "C" int nx_layers_score(const char *root, FILE *out) {
    if (!out) out = stdout;
    std::string base = (root && *root) ? root : ".";
    while (base.size() > 1 && base.back() == '/') base.pop_back();
    std::vector<std::string> files;
    walk(base, files);

    std::map<unsigned long long, std::string> seen;
    int dup = 0;
    for (const std::string &f : files) {
        const std::string d = load(f);
        if (d.size() < 64) continue;
        const unsigned long long h = fnv(d);
        std::map<unsigned long long, std::string>::iterator it = seen.find(h);
        if (it == seen.end()) { seen[h] = rel(f, base); continue; }
        std::fprintf(out, "DUPFILE\t%s\t%s\n", it->second.c_str(), rel(f, base).c_str());
        dup++;
    }

    int caps = 0;
    for (const std::string &f : files) {
        const std::string src = load(f);
        size_t at = 0;
        while ((at = src.find('[', at)) != std::string::npos) {
            size_t close = src.find(']', at);
            if (close == std::string::npos) break;
            std::string inside = src.substr(at + 1, close - at - 1);
            at = close + 1;
            if (inside.empty() || inside[0] < '0' || inside[0] > '9' || inside.size() > 6) continue;
            std::fprintf(out, "CAP\t%s\t%d\t%s\n", rel(f, base).c_str(), (int)at, inside.c_str());
            caps++;
        }
    }

    std::fprintf(out, "SCORE\tdup_files=%d\tcaps=%d\n", dup, caps);
    nx_layers_scan(root, out);
    return dup ? 1 : 0;
}
