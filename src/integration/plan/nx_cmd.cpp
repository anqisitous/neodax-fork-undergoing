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

/* GUI と CLI が共有している唯一の入口。中身を 2 つ持たない。 */
extern "C" int nx_cli_dispatch_public(int argc, char **argv)
    __attribute__((weak));

namespace {

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* 1 行 → 語。引用符の中は 1 語として扱う。 */
std::vector<std::string> split_words(const std::string &line) {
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
                if (is_space(c)) break;
                w += c; ++i;
            }
        }
        words.push_back(std::move(w));
    }
    return words;
}

/* 1 行 → 並列の単位。'∥' (U+2225) で切る。 */
std::vector<std::string> split_parallel(const std::string &line) {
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
int paren_balance(const std::string &s) {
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

/* 語 → argv。'--' を書かせないための対応表はここ 1 か所だけ。 */
std::vector<std::string> to_argv(const std::string &block) {
    const std::vector<std::string> w = split_words(block);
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
    } else {
        a.insert(a.end(), w.begin(), w.end());
    }
    return a;
}

/* dispatch に渡すための char**。所有権は呼び出し側 (free_argv)。 */
char **dup_argv(const std::vector<std::string> &a) {
    auto **v = static_cast<char **>(std::calloc(a.size() + 1, sizeof(char *)));
    if (!v) return nullptr;
    for (std::size_t i = 0; i < a.size(); ++i)
        v[i] = ::strdup(a[i].c_str());
    v[a.size()] = nullptr;
    return v;
}

void free_argv(char **v, int n) {
    if (!v) return;
    for (int i = 0; i < n; ++i) std::free(v[i]);
    std::free(v);
}

/* 1 つの単位を実行して、結果を返し、log に 1 行残す。 */
int run_block(const std::string &block, FILE *log) {
    const std::vector<std::string> a = to_argv(block);
    int rc = 2;
    if (a.size() > 1 && nx_cli_dispatch_public) {
        if (char **v = dup_argv(a)) {
            rc = nx_cli_dispatch_public(static_cast<int>(a.size()), v);
            free_argv(v, static_cast<int>(a.size()));
        }
    }
    if (log) {
        std::fprintf(log, "LOG\t%s\trc=%d\n", block.c_str(), rc);
        std::fflush(log);
    }
    return rc;
}

/* 先着を 1 つだけ返す。負けた側は殺さず、終わったら log に書く。 */
struct Race {
    std::mutex              mu;
    std::condition_variable cv;
    bool                    done = false;
    int                     rc = 2;
};

} // namespace

extern "C" {

int nx_cmd_split(const char *line, char ***out, int *n) {
    if (!out || !n) return -1;
    *out = nullptr; *n = 0;
    if (!line) return 0;

    const std::vector<std::string> w = split_words(line);
    if (char **v = dup_argv(w)) {
        *out = v;
        *n = static_cast<int>(w.size());
    }
    return 0;
}

void nx_cmd_free(char **w, int n) { free_argv(w, n); }

int nx_cmd_block(const char *line, char ***out, int *n) {
    if (!out || !n) return -1;
    *out = nullptr; *n = 0;
    if (!line) return 0;

    const std::vector<std::string> p = split_parallel(line);
    if (char **v = dup_argv(p)) {
        *out = v;
        *n = static_cast<int>(p.size());
    }
    return 0;
}

int nx_cmd_build(const char *block, char ***argv, int *argc) {
    if (!argv || !argc) return -1;
    *argv = nullptr; *argc = 0;
    if (!block) return 0;

    const std::vector<std::string> a = to_argv(block);
    if (a.size() <= 1) return 0;
    if (char **v = dup_argv(a)) {
        *argv = v;
        *argc = static_cast<int>(a.size());
    }
    return 0;
}

int nx_cmd_paren(const char *s) { return s ? paren_balance(s) : 0; }

int nx_cmd_run(const char *line, FILE *out, FILE *log) {
    if (!line) return -1;
    if (!out) out = stdout;
    FILE *lg = log ? log : stderr;

    /* 入れ子が崩れていたら実行しない。 */
    const int pb = paren_balance(line);
    if (pb != 0) {
        std::fprintf(lg, "nx_cmd: 括弧が崩れている (rc=%d)\n", pb);
        return 2;
    }

    const std::vector<std::string> blocks = split_parallel(line);

    if (blocks.size() <= 1) {
        return run_block(blocks.empty() ? std::string() : blocks[0], log);
    }

    /* 並列: 一番早く返ったものを返す。残りは log から後で読む。 */
    auto race = std::make_shared<Race>();

    int started = 0;
    for (const std::string &b : blocks) {
        if (b.find_first_not_of(" \t\r\n") == std::string::npos) continue;
        try {
            std::thread([race, b, log]() {
                const int rc = run_block(b, log);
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
            run_block(b, log);
        }
    }

    if (started == 0) return 2;

    std::unique_lock<std::mutex> lk(race->mu);
    race->cv.wait(lk, [&] { return race->done; });
    return race->rc;
}

int nx_cmd_file(const char *path, FILE *out, FILE *log) {
    if (!path) return -1;
    std::ifstream in(path);
    if (!in) return -1;

    FILE *lg = log ? log : stderr;
    std::string buf;
    int lineno = 0, rc = 0;

    while (std::getline(in, buf)) {
        ++lineno;
        const std::size_t b = buf.find_first_not_of(" \t\r");
        if (b == std::string::npos || buf[b] == '#') continue;

        rc = nx_cmd_run(buf.c_str() + b, out, log);
        if (rc != 0) {
            std::fprintf(lg, "nx_cmd: %s:%d で止まった (rc=%d)\n", path, lineno, rc);
            break;
        }
    }
    return rc;
}

} // extern "C"
