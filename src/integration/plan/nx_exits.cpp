// nx_exits — 出口 (fork / _exit / 待ち / グループ kill) の呼び出し箇所を静的に集める。
//
// 目的:
//   fork() を起点に、その前後 window 行で見える事実 (group kill / wait / detach / exec)
//   を TSV で並べる。判定は事実だけ。window 外は見ていない。
//
// 出力は TSV (kind / file / line / 属性)。状態を型に持たず、
// 呼ぶたびにファイルを読み直すだけの検査関数として置く。

#include "nx_exits.hpp"

#include <cstdio>
#include <cstring>
#include <cctype>
#include <string>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>

namespace {

const int kWindow = 80;

bool is_source(const char *name) {
    size_t n = std::strlen(name);
    const char *exts[] = {".c", ".cc", ".cpp", ".mm", ".h", ".hpp"};
    for (const char *e : exts) {
        size_t m = std::strlen(e);
        if (n > m && std::strcmp(name + n - m, e) == 0) return true;
    }
    return false;
}

std::vector<std::string> read_lines(const std::string &path) {
    std::vector<std::string> out;
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    std::string cur;
    int ch;
    while ((ch = std::fgetc(f)) != EOF) {
        if (ch == '\n') { out.push_back(cur); cur.clear(); }
        else cur.push_back((char)ch);
    }
    if (!cur.empty()) out.push_back(cur);
    std::fclose(f);
    return out;
}

bool has(const std::string &s, const char *needle) {
    return s.find(needle) != std::string::npos;
}

bool in_code(const std::string &line, size_t at) {
    size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (i + 1 < line.size() && line[i] == '/' && (line[i + 1] == '/' || line[i + 1] == '*')) return false;
    if (i < line.size() && line[i] == '*') return false;
    int quotes = 0;
    for (size_t k = 0; k < at && k < line.size(); ++k)
        if (line[k] == '"') ++quotes;
    return (quotes % 2) == 0;
}

/* 関数らしい行を上へ探す (事実としての囲み)。class/namespace は辿らない。 */
static std::string enclosing(const std::vector<std::string> &lines, size_t i) {
    for (size_t k = i + 1; k-- > 0 && i - k < 200; ) {
        const std::string &l = lines[k];
        size_t p = l.find('(');
        if (p == std::string::npos) continue;
        if (l.find(';') != std::string::npos) continue;
        if (l.find("if(") != std::string::npos || l.find("if (") != std::string::npos) continue;
        if (l.find("for(") != std::string::npos || l.find("for (") != std::string::npos) continue;
        if (l.find("while(") != std::string::npos || l.find("while (") != std::string::npos) continue;
        if (l.find("switch(") != std::string::npos || l.find("switch (") != std::string::npos) continue;
        // take token before '('
        size_t e = p;
        while (e > 0 && (l[e-1]==' '||l[e-1]=='\t')) --e;
        size_t b = e;
        while (b > 0 && (std::isalnum((unsigned char)l[b-1]) || l[b-1]=='_' || l[b-1]==':')) --b;
        if (e <= b) continue;
        std::string name = l.substr(b, e-b);
        // 呼び出し行っぽいものは飛ばす (定義っぽさ: 行末が { か ) 単体で続く)
        bool deflike = (l.find('{') != std::string::npos) || (l.find(") {") != std::string::npos);
        // 先頭カラム寄りの宣言/定義を優先
        if (!deflike) {
            // よくある呼び出し名は除外
            const char *calls[] = {"snprintf","fprintf","printf","std::to_string","return","sizeof",NULL};
            bool skip=false; for(int c=0; calls[c]; ++c) if(name==calls[c]) {skip=true;break;}
            if (skip) continue;
        }
        return name;
    }
    return "-";
}

void scan_file(const std::string &path, const char *shown, FILE *out, int &sites, int &holes) {
    std::vector<std::string> lines = read_lines(path);
    for (size_t i = 0; i < lines.size(); ++i) {
        size_t at = lines[i].find("fork()");
        if (at == std::string::npos || !in_code(lines[i], at)) continue;
        size_t lo = i >= (size_t)kWindow ? i - kWindow : 0;
        size_t hi = i + kWindow < lines.size() ? i + kWindow : lines.size() - 1;
        bool setpgid = false, group_kill = false, waits = false, exec = false, detach = false;
        for (size_t j = lo; j <= hi; ++j) {
            if (has(lines[j], "setpgid")) setpgid = true;
            if (has(lines[j], "kill(-")) group_kill = true;
            if (has(lines[j], "waitpid")) waits = true;
            if (has(lines[j], "exec")) exec = true;
            if (has(lines[j], "setsid")) detach = true;
        }
        ++sites;
        const char *kind = detach ? "fork-detach" : "fork";
        const char *verdict;
        if (detach) verdict = "DETACH_SEEN";
        else if (waits) verdict = "WAIT_SEEN";
        else verdict = "NO_WAIT_NO_DETACH_IN_WINDOW";
        if (!waits && !detach) ++holes;
        std::fprintf(out, "%s\t%s\t%zu\tgroup_kill=%d\tsetpgid=%d\twait=%d\texec=%d\twindow=%d\t%s\tenclosing=%s\n",
                     kind, shown, i + 1, group_kill ? 1 : 0, setpgid ? 1 : 0,
                     waits ? 1 : 0, exec ? 1 : 0, kWindow, verdict,
                     enclosing(lines, i).c_str());
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        size_t at = lines[i].find("_exit(");
        if (at == std::string::npos) at = lines[i].find("exit(");
        if (at == std::string::npos || !in_code(lines[i], at)) continue;
        std::fprintf(out, "exit\t%s\t%zu\t-\t-\t-\t-\t-\tenclosing=%s\n", shown, i + 1,
                     enclosing(lines, i).c_str());
    }
}

void walk(const std::string &dir, const std::string &root, FILE *out, int &sites, int &holes) {
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> sub;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] == '.') continue;
        std::string p = dir + "/" + e->d_name;
        struct stat st;
        if (stat(p.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) { sub.push_back(p); continue; }
        if (!is_source(e->d_name)) continue;
        std::string shown = p.size() > root.size() + 1 ? p.substr(root.size() + 1) : p;
        scan_file(p, shown.c_str(), out, sites, holes);
    }
    closedir(d);
    for (const std::string &s : sub) walk(s, root, out, sites, holes);
}

} // namespace

extern "C" int nx_exit_sites(const char *root, FILE *out) {
    if (!out) out = stdout;
    std::string base = (root && *root) ? root : ".";
    while (base.size() > 1 && base.back() == '/') base.pop_back();
    int sites = 0, holes = 0;
    walk(base, base, out, sites, holes);
    std::fprintf(out, "SUMMARY\tfork=%d\tno_wait_no_detach_in_window=%d\twindow=%d\n", sites, holes, kWindow);
    return holes ? 1 : 0;
}