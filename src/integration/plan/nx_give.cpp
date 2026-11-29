#include "nx_give.hpp"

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

} // namespace

extern "C" int nx_give(const char *req, const char *dir, FILE *out) {
    if (!out) out = stdout;
    if (!req) { std::fprintf(out, "give: 要件が無い\n"); return 2; }
    std::string base = (dir && *dir) ? dir : ".";
    while (base.size() > 1 && base.back() == '/') base.pop_back();

    std::vector<std::string> files;
    walk(base, files);

    const char *need[] = {"clap_plugin_entry", "CLAP_PLUGIN_FACTORY_ID",
                          "CLAP_EXT_AUDIO_PORTS", "CLAP_EXT_PARAMS"};
    std::string body;
    for (const std::string &f : files) {
        if (!ends(f, ".cpp") && !ends(f, ".h") && !ends(f, ".hpp")) continue;
        const std::string s = load(f);
        body += s;
        std::fprintf(out, "FILE\t%s\t%d\n", f.c_str(), (int)s.size());
    }

    int missing = 0;
    for (const char *n : need) {
        const bool has = body.find(n) != std::string::npos;
        std::fprintf(out, "REQ\t%s\t%s\n", n, has ? "ok" : "missing");
        if (!has) missing++;
    }

    std::fprintf(out, "GIVE\tfiles=%zu\tmissing=%d\trequirement=%s\n",
                 files.size(), missing, req);
    return missing == 0 ? 0 : 1;
}
