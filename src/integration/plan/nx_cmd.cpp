#include "nx_cmd.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <cctype>

/* GUI と CLI が共有している唯一の入口。中身を 2 つ持たない。 */
extern "C" int nx_cli_dispatch_public(int argc, char **argv)
    __attribute__((weak));

namespace {

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* 1 行 → 語。引用符の中は 1 語として扱う。 */
static std::vector<std::string> split_words(const std::string &line) {
    std::vector<std::string> words;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && is_space(line[i])) ++i;
        if (i >= line.size()) break;

        std::string w;
        char quote = 0;
        if (line[i] == '"' || line[i] == '\'') quote = line[i++];

        while (i < line.size()) {
            const char c = line[i];
            if (quote) {
                if (c == quote) { ++i; break; }
                w += c; ++i;
            } else {
                if (is_space(c) || c == '(' || c == ')' || c == '{' || c == '}') {
                    if (w.empty() && (c == '(' || c == ')' || c == '{' || c == '}')) {
                        w += c; ++i;
                    }
                    break;
                }
                w += c; ++i;
            }
        }
        if (!w.empty()) words.push_back(std::move(w));
        if (i < line.size() && !quote) {
            char c = line[i];
            if (c == '(' || c == ')' || c == '{' || c == '}') {
                words.push_back(std::string(1, c));
                ++i;
            }
        }
    }
    return words;
}

/* 1 行 → 並列の単位。'∥' (U+2225) で切る。 */
static std::vector<std::string> split_parallel(const std::string &line) {
    std::vector<std::string> parts;
    std::string cur;
    for (std::size_t i = 0; i < line.size();) {
        const unsigned char c = static_cast<unsigned char>(line[i]);
        if (c == 0xE2 && i + 2 < line.size() &&
            static_cast<unsigned char>(line[i + 1]) == 0x88 &&
            static_cast<unsigned char>(line[i + 2]) == 0xA5) {
            parts.push_back(cur);
            cur.clear();
            i += 3;
        } else {
            cur += line[i++];
        }
    }
    parts.push_back(cur);
    return parts;
}

/* 入れ子の数え上げ。0 釣り合う / -1 閉じすぎ / -2 閉じ足りない / -3 省略の誤用 */
static int paren_balance(const std::string &s) {
    int open = 0, pending = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '(') {
            ++open;
        } else if (c == '{') {
            ++open; ++pending;
        } else if (c == ')') {
            /* 省略が効くのは ')' がそこで尽きるときだけ。
               離れた ')' を吸おうとしたら誤用。 */
            const bool next_is_close = (i + 1 < s.size() && s[i + 1] == ')');
            if (pending > 0 && next_is_close) return -3;
            open -= (1 + pending);
            pending = 0;
            if (open < 0) return -1;
        }
    }
    return open == 0 ? 0 : -2;
}

static std::string trim(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && is_space(s[a])) ++a;
    while (b > a && is_space(s[b - 1])) --b;
    return s.substr(a, b - a);
}

/* { ... } の中身を取り出す。見つからなければ空。 */
static std::string extract_brace_body(const std::string &s, std::size_t pos) {
    int depth = 0;
    std::size_t start = std::string::npos;
    for (std::size_t i = pos; i < s.size(); ++i) {
        if (s[i] == '{') {
            if (depth == 0) start = i + 1;
            ++depth;
        } else if (s[i] == '}') {
            --depth;
            if (depth == 0 && start != std::string::npos)
                return s.substr(start, i - start);
            if (depth < 0) return "";
        } else if (s[i] == '(') {
            /* 通常の括弧は深さだけ見る */
            ++depth;
        } else if (s[i] == ')') {
            --depth;
            if (depth < 0) return "";
        }
    }
    return "";
}

/* "..." や (...) の先頭ブロックを抜く。 */
static std::string extract_paren_body(const std::string &s, std::size_t pos) {
    int depth = 0;
    std::size_t start = std::string::npos;
    for (std::size_t i = pos; i < s.size(); ++i) {
        if (s[i] == '(' || s[i] == '{') {
            if (depth == 0) start = i + 1;
            ++depth;
        } else if (s[i] == ')' || s[i] == '}') {
            --depth;
            if (depth == 0 && start != std::string::npos)
                return s.substr(start, i - start);
            if (depth < 0) return "";
        }
    }
    return "";
}

/* 語 → argv。'--' を書かせないための対応表はここ 1 か所だけ。 */
static std::vector<std::string> to_argv(const std::string &block) {
    const std::string t = trim(block);
    const std::vector<std::string> w = split_words(t);
    std::vector<std::string> a;
    a.emplace_back("neodax-cmd");
    if (w.empty()) return a;

    const std::string &k = w[0];

    if (k == "insert") {
        if (w.size() < 2) return {};
        if (w.size() >= 4 && w[2] == "=") {
            a.insert(a.end(), {"node-set", "--key", w[1], "--label", w[3]});
            for (std::size_t i = 4; i < w.size(); ++i) a.push_back(w[i]);
        } else {
            a.insert(a.end(), {"node-new", "--key", w[1]});
            for (std::size_t i = 2; i < w.size(); ++i) a.push_back(w[i]);
        }
    } else if (k == "link") {
        if (w.size() < 4 || w[2] != "->") return {};
        a.insert(a.end(), {"node-link", "--from", w[1], "--to", w[3]});
        for (std::size_t i = 4; i < w.size(); ++i) a.push_back(w[i]);
    } else if (k == "remove") {
        if (w.size() < 2) return {};
        a.insert(a.end(), {"node-rm", "--key", w[1]});
        for (std::size_t i = 2; i < w.size(); ++i) a.push_back(w[i]);
    } else if (k == "cmd") {
        /* cmd --file / cmd --line を cpp風のまま受ける: cmd file path / cmd line ... */
        if (w.size() >= 3 && w[1] == "file") {
            a.insert(a.end(), {"cmd", "--file", w[2]});
        } else if (w.size() >= 3 && w[1] == "line") {
            std::string rest;
            for (std::size_t i = 2; i < w.size(); ++i) {
                if (!rest.empty()) rest += ' ';
                rest += w[i];
            }
            a.insert(a.end(), {"cmd", "--line", rest});
        } else {
            a.insert(a.end(), w.begin(), w.end());
        }
    } else {
        a.insert(a.end(), w.begin(), w.end());
    }
    return a;
}

/* dispatch に渡すための char**。所有権は呼び出し側 (free_argv)。 */
static char **dup_argv(const std::vector<std::string> &a) {
    auto **v = static_cast<char **>(std::calloc(a.size() + 1, sizeof(char *)));
    if (!v) return nullptr;
    for (std::size_t i = 0; i < a.size(); ++i)
        v[i] = ::strdup(a[i].c_str());
    v[a.size()] = nullptr;
    return v;
}

static void free_argv(char **v, int n) {
    if (!v) return;
    for (int i = 0; i < n; ++i) std::free(v[i]);
    std::free(v);
}

struct Race {
    std::mutex              mu;
    std::condition_variable cv;
    bool                    done = false;
    int                     rc = 2;
};

static int run_line(const std::string &line, FILE *out, FILE *log); /* forward */

/* 1 つの単位を実行して、結果を返し、log に 1 行残す。 */
static int run_block(const std::string &block, FILE *out, FILE *log) {
    const std::string t = trim(block);
    if (t.empty()) return 0;

    /* repeat N { ... } / repeat N <cmd> */
    {
        const std::vector<std::string> w = split_words(t);
        if (!w.empty() && w[0] == "repeat" && w.size() >= 3) {
            char *endp = nullptr;
            long n = std::strtol(w[1].c_str(), &endp, 10);
            if (endp && *endp == '\0' && n >= 0) {
                std::string body;
                const std::size_t brace = t.find('{');
                if (brace != std::string::npos) body = trim(extract_brace_body(t, brace));
                else {
                    /* repeat N <rest...> */
                    std::size_t pos = t.find(w[1]);
                    if (pos != std::string::npos) pos += w[1].size();
                    body = trim(t.substr(pos));
                }
                int rc = 0;
                for (long i = 0; i < n; ++i) {
                    rc = run_line(body, out, log);
                    if (rc != 0) return rc;
                }
                if (log) { std::fprintf(log, "LOG\trepeat %ld\trc=%d\n", n, rc); std::fflush(log); }
                return rc;
            }
        }

        /* while <cond> { <body> }  (cond も body も 1 行コマンド) */
        if (!w.empty() && w[0] == "while" && w.size() >= 2) {
            std::string cond;
            std::string body;
            const std::size_t brace = t.find('{');
            const std::size_t paren = t.find('(');
            if (paren != std::string::npos && (brace == std::string::npos || paren < brace)) {
                cond = trim(extract_paren_body(t, paren));
                if (brace != std::string::npos) body = trim(extract_brace_body(t, brace));
            } else if (brace != std::string::npos) {
                /* while <cond> { body } : cond は while と { の間 */
                cond = trim(t.substr(5, brace - 5));
                body = trim(extract_brace_body(t, brace));
            } else {
                /* while <cond> :: <body> 形式は使わない。1行で cond だけは危険なので弾く */
                if (log) std::fprintf(log, "nx_cmd: while には { ... } が要る\n");
                return 2;
            }
            int guard = 0;
            int rc = 0;
            while (guard++ < 100000) {
                rc = run_line(cond, out, log);
                if (rc != 0) break; /* cond が偽(非0)になったら抜ける */
                rc = run_line(body, out, log);
                if (rc != 0) return rc;
            }
            if (guard > 100000) {
                if (log) std::fprintf(log, "nx_cmd: while が上限に達した\n");
                return 2;
            }
            return 0;
        }
    }

    const std::vector<std::string> a = to_argv(t);
    int rc = 2;
    if (a.size() > 1 && nx_cli_dispatch_public) {
        if (char **v = dup_argv(a)) {
            rc = nx_cli_dispatch_public(static_cast<int>(a.size()), v);
            free_argv(v, static_cast<int>(a.size()));
        }
    } else {
        if (log) std::fprintf(log, "nx_cmd: 解けない行: %s\n", t.c_str());
        return 2;
    }
    if (log) {
        std::fprintf(log, "LOG\t%s\trc=%d\n", t.c_str(), rc);
        std::fflush(log);
    }
    return rc;
}

/* 1 行（並列含む）を実行する。 */
static int run_line(const std::string &line, FILE *out, FILE *log) {
    if (!out) out = stdout;
    FILE *lg = log ? log : stderr;
    const std::string t = trim(line);
    if (t.empty()) return 0;

    const int pb = paren_balance(t);
    if (pb != 0) {
        std::fprintf(lg, "nx_cmd: 括弧が崩れている (rc=%d): %s\n", pb, t.c_str());
        return 2;
    }

    const std::vector<std::string> blocks = split_parallel(t);
    if (blocks.size() <= 1) {
        return run_block(t, out, log);
    }

    /* 並列: 一番早く返ったものを返す。残りは log から後で読む。 */
    auto race = std::make_shared<Race>();
    int started = 0;
    for (const std::string &b : blocks) {
        const std::string bt = trim(b);
        if (bt.empty()) continue;
        try {
            std::thread([race, bt, log]() {
                const int rc = run_block(bt, nullptr, log);
                std::lock_guard<std::mutex> lk(race->mu);
                if (!race->done) {
                    race->done = true;
                    race->rc = rc;
                    race->cv.notify_one();
                }
            }).detach();
            ++started;
        } catch (...) {
            /* 起こせなかった分は、その単位を順に実行する。 */
            run_block(bt, out, log);
        }
    }
    if (started == 0) return 2;
    std::unique_lock<std::mutex> lk(race->mu);
    race->cv.wait(lk, [&] { return race->done; });
    return race->rc;
}

} // namespace

extern "C" {

int nx_cmd_split(const char *line, char ***out, int *n) {
    if (!out || !n) return -1;
    *out = nullptr; *n = 0;
    if (!line) return 0;
    const std::vector<std::string> w = split_words(line);
    if (w.empty()) return 0;
    char **v = static_cast<char **>(std::calloc(w.size() + 1, sizeof(char *)));
    if (!v) return -1;
    for (std::size_t i = 0; i < w.size(); ++i) v[i] = ::strdup(w[i].c_str());
    v[w.size()] = nullptr;
    *out = v; *n = static_cast<int>(w.size());
    return 0;
}

void nx_cmd_free(char **w, int n) { free_argv(w, n); }

int nx_cmd_block(const char *line, char ***out, int *n) {
    if (!out || !n) return -1;
    *out = nullptr; *n = 0;
    if (!line) return 0;
    const std::vector<std::string> p = split_parallel(line);
    if (p.empty()) return 0;
    char **v = static_cast<char **>(std::calloc(p.size() + 1, sizeof(char *)));
    if (!v) return -1;
    for (std::size_t i = 0; i < p.size(); ++i) v[i] = ::strdup(p[i].c_str());
    v[p.size()] = nullptr;
    *out = v; *n = static_cast<int>(p.size());
    return 0;
}

int nx_cmd_build(const char *block, char ***argv, int *argc) {
    if (!argv || !argc) return -1;
    *argv = nullptr; *argc = 0;
    if (!block) return 0;
    const std::vector<std::string> a = to_argv(block);
    if (a.size() <= 1) return 0;
    char **v = dup_argv(a);
    if (!v) return -1;
    *argv = v; *argc = static_cast<int>(a.size());
    return 0;
}

int nx_cmd_paren(const char *s) { return s ? paren_balance(s) : 0; }

int nx_cmd_run(const char *line, FILE *out, FILE *log) {
    if (!line) return -1;
    return run_line(std::string(line), out, log);
}

int nx_cmd_file(const char *path, FILE *out, FILE *log) {
    if (!path) return -1;
    std::ifstream in(path);
    if (!in) return -1;

    FILE *lg = log ? log : stderr;
    std::string buf;
    std::string accum;
    int lineno = 0, rc = 0;
    int start_line = 0;

    auto flush = [&](void) -> int {
        const std::string t = trim(accum);
        accum.clear();
        if (t.empty()) return 0;
        const int r = run_line(t, out, log);
        if (r != 0) {
            std::fprintf(lg, "nx_cmd: %s:%d で止まった (rc=%d)\n", path, start_line, r);
        }
        return r;
    };

    while (std::getline(in, buf)) {
        ++lineno;
        const std::size_t b = buf.find_first_not_of(" \t\r");
        if (b == std::string::npos) continue;
        if (buf[b] == '#') continue;

        if (accum.empty()) start_line = lineno;
        if (!accum.empty()) accum += "\n";
        accum += buf.substr(b);

        /* 括弧が閉じるまで貯める（複数行ブロック対応）。 */
        const int pb = paren_balance(accum);
        if (pb == -2) continue; /* まだ閉じていない */
        if (pb != 0) {
            std::fprintf(lg, "nx_cmd: %s:%d 括弧が崩れている (rc=%d)\n", path, start_line, pb);
            return 2;
        }
        rc = flush();
        if (rc != 0) return rc;
    }

    if (!trim(accum).empty()) {
        const int pb = paren_balance(accum);
        if (pb != 0) {
            std::fprintf(lg, "nx_cmd: %s:%d 括弧が閉じていない (rc=%d)\n", path, start_line, pb);
            return 2;
        }
        rc = flush();
    }
    return rc;
}

} // extern "C"
