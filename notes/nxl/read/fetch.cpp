// fetch.cpp — 会話の生データを受け取り、原子 (1 字 + 出どころ) に落とす C++。
// JS は実行しない。受け取った本文 (JSON / HTML) をそのまま C++ で解析する。
//
//   clang++ -std=c++17 -O2 notes/nxl/read/fetch.cpp -o bin/nxl-read
//
//   bin/nxl-read --json FILE    JSON の文字列 (content / text / message) を原子に
//   bin/nxl-read --html FILE    保存した HTML の本文を原子に
//   bin/nxl-read --curl URL     取ってから原子に (cookie は ~/.neodax/nxl/read/cookie.txt)
//
// 出力: url \t path \t idx \t ch   (1 行 1 原子)
//   既定の出力先は ~/.neodax/nxl/read/atoms.tsv。--out で変えられる。
//
// 原子分析の原則 (read/PRINCIPLES.md):
//   1 原子 = 1 字 + 出どころ。path は「どのキー / どのノードの何文字目か」。
//   ここで作った原子だけが、あとの文・丘・セグ木の根拠になる。

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// ------------------------------------------------------------ UTF-8 ----
static std::vector<std::string> chars(const std::string &s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
        if (i + n > s.size()) n = 1;
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}

static std::string readAll(const std::string &file) {
    FILE *fp = fopen(file.c_str(), "rb");
    if (!fp) return "";
    std::string s;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, fp)) > 0) s.append(buf, n);
    fclose(fp);
    return s;
}

static std::string homeDir() {
    const char *h = getenv("HOME");
    if (!h) h = getenv("USERPROFILE");
    return h ? h : ".";
}

static std::string outPath(const char *given) {
    return given ? std::string(given) : homeDir() + "/.neodax/nxl/read/atoms.tsv";
}

static std::string esc(const std::string &ch) {
    if (ch == "\t") return "\\t";
    if (ch == "\n") return "\\n";
    if (ch == "\r") return "\\r";
    return ch;
}

// ------------------------------------------------------------ 原子 ----
struct Atoms {
    std::string url;
    FILE *fp = nullptr;
    size_t n = 0;
    void open(const std::string &path) {
        // 親のフォルダを作る
        size_t cut = path.rfind('/');
        if (cut != std::string::npos) {
            std::string dir = path.substr(0, cut);
            std::string cmd = "mkdir -p '" + dir + "'";
            if (system(cmd.c_str()) != 0) {}
        }
        fp = fopen(path.c_str(), "wb");
    }
    // 文字列 1 つを原子にする。path は出どころ。連続する空白は 1 つに畳む。
    void put(const std::string &path, const std::string &text) {
        if (!fp) return;
        auto cs = chars(text);
        bool space = false;
        for (size_t i = 0; i < cs.size(); i++) {
            if (cs[i] == "\n" || cs[i] == "\r" || cs[i] == "\t") cs[i] = " ";
            bool isSpace = (cs[i] == " ");
            if (isSpace && space) continue;
            space = isSpace;
            fprintf(fp, "%s\t%s\t%zu\t%s\n", url.c_str(), path.c_str(), i, esc(cs[i]).c_str());
            n++;
        }
    }
    void close() {
        if (fp) fclose(fp);
        fp = nullptr;
    }
};

// ------------------------------------------------------------ JSON ----
// \uXXXX (上位/下位サロゲート) を含む文字列の復号。
static void putUtf8(std::string &o, unsigned cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) {
        o += (char)(0xC0 | (cp >> 6));
        o += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        o += (char)(0xE0 | (cp >> 12));
        o += (char)(0x80 | ((cp >> 6) & 0x3F));
        o += (char)(0x80 | (cp & 0x3F));
    } else {
        o += (char)(0xF0 | (cp >> 18));
        o += (char)(0x80 | ((cp >> 12) & 0x3F));
        o += (char)(0x80 | ((cp >> 6) & 0x3F));
        o += (char)(0x80 | (cp & 0x3F));
    }
}
static bool hex4(const std::string &s, size_t i, unsigned &v) {
    if (i + 4 > s.size()) return false;
    v = 0;
    for (size_t k = 0; k < 4; k++) {
        char c = s[i + k];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return false;
    }
    return true;
}

// キーが読む対象か。会話の本文を運ぶキーだけを拾う。
static bool wantedKey(const std::string &k) {
    static const char *keys[] = {"content", "text", "message", "value", "raw", "chunks", "title"};
    for (const char *x : keys) if (k == x) return true;
    return false;
}

// キーと文字列の対を順に拾う。配列・入れ子は気にしない (順序が会話の順)。
static void scanJson(const std::string &s, size_t from, size_t to, Atoms &a, const std::string &prefix) {
    std::string key;
    for (size_t i = from; i < to; i++) {
        if (s[i] != '"') continue;
        // 文字列を 1 つ読む
        std::string v;
        size_t j = i + 1;
        bool closed = false;
        for (; j < to; j++) {
            char c = s[j];
            if (c == '\\' && j + 1 < to) {
                char e = s[j + 1];
                if (e == 'n') { v += '\n'; j++; }
                else if (e == 't') { v += '\t'; j++; }
                else if (e == 'r') { v += '\r'; j++; }
                else if (e == 'u') {
                    unsigned cp = 0;
                    if (hex4(s, j + 2, cp)) { putUtf8(v, cp); j += 5; }
                    else { v += e; j++; }
                } else { v += e; j++; }
                continue;
            }
            if (c == '"') { closed = true; break; }
            v += c;
        }
        if (!closed) return;
        i = j;
        // キーか値か: 次に ':' が来ればキー
        size_t k = i + 1;
        while (k < to && strchr(" \t\r\n", s[k])) k++;
        if (k < to && s[k] == ':') {
            key = v;
            continue;
        }
        if (wantedKey(key) && !v.empty()) a.put(prefix + key + "#" + std::to_string(a.n), v);
    }
}

// ------------------------------------------------------------ HTML ----
static std::string stripTags(const std::string &html) {
    std::string text;
    bool tag = false;
    for (char c : html) {
        if (c == '<') { tag = true; text += ' '; continue; }
        if (c == '>') { tag = false; text += ' '; continue; }
        if (!tag) text += c;
    }
    return text;
}

// <script ...>…</script> の中身。サーバが生の会話を入れる場所。
static std::vector<std::string> scriptBodies(const std::string &html) {
    std::vector<std::string> out;
    size_t p = 0;
    for (;;) {
        size_t a = html.find("<script", p);
        if (a == std::string::npos) break;
        size_t gt = html.find('>', a);
        if (gt == std::string::npos) break;
        size_t b = html.find("</script", gt);
        if (b == std::string::npos) break;
        out.push_back(html.substr(gt + 1, b - gt - 1));
        p = b + 8;
    }
    return out;
}

// ------------------------------------------------------------ 取得 ----
static std::string curl(const std::string &url) {
    // cookie はファイルから。無ければ付けない (403 のときはその旨を出す)。
    std::string cookiePath = homeDir() + "/.neodax/nxl/read/cookie.txt";
    std::string cookie = readAll(cookiePath);
    while (!cookie.empty() && (cookie.back() == '\n' || cookie.back() == '\r')) cookie.pop_back();
    std::string cmd = "curl -sS -L --compressed -A 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                      "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36'";
    if (!cookie.empty()) cmd += " -H 'cookie: " + cookie + "'";
    cmd += " '" + url + "'";
    FILE *p = popen(cmd.c_str(), "r");
    if (!p) return "";
    std::string body;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) body.append(buf, n);
    pclose(p);
    return body;
}

int main(int argc, char **argv) {
    std::string mode = argc > 1 ? argv[1] : "";
    std::string arg = argc > 2 ? argv[2] : "";
    const char *outArg = nullptr;
    for (int i = 3; i < argc; i++) if (!strcmp(argv[i], "--out") && i + 1 < argc) outArg = argv[i + 1];

    if (mode.empty() || (mode != "--json" && mode != "--html" && mode != "--curl")) {
        fprintf(stderr,
                "使い方:\n"
                "  nxl-read --json FILE   JSON を原子に\n"
                "  nxl-read --html FILE   保存した HTML を原子に\n"
                "  nxl-read --curl URL    取ってから原子に\n"
                "  共通: --out FILE (既定 ~/.neodax/nxl/read/atoms.tsv)\n");
        return 2;
    }

    std::string body;
    std::string url;
    if (mode == "--curl") {
        url = arg;
        body = curl(url);
        if (body.empty()) { fprintf(stderr, "応答が空 (cookie と URL を確かめる)\n"); return 1; }
        size_t head = body.find_first_not_of(" \t\r\n");
        if (head != std::string::npos && body[head] == '<' && body.find("Just a moment", head) != std::string::npos) {
            fprintf(stderr, "Cloudflare の確認画面。cookie (~/.neodax/nxl/read/cookie.txt) が要る\n");
            return 1;
        }
    } else {
        body = readAll(arg);
        url = "file://" + arg;
        if (body.empty()) { fprintf(stderr, "読めない: %s\n", arg.c_str()); return 1; }
    }

    Atoms a;
    a.url = url;
    std::string path = outPath(outArg);
    a.open(path);
    if (!a.fp) { fprintf(stderr, "書けない: %s\n", path.c_str()); return 1; }

    if (mode == "--json") {
        scanJson(body, 0, body.size(), a, "json:");
    } else {
        // 1) script の中の生データを先に読む (会話の順)
        for (auto &s : scriptBodies(body))
            if (s.find('"') != std::string::npos && s.find(':') != std::string::npos)
                scanJson(s, 0, s.size(), a, "script:");
        // 2) 表示されている本文
        std::string text = stripTags(body);
        a.put("html:text", text);
    }
    a.close();
    printf("原子 %zu 件 → %s\n", a.n, path.c_str());
    return a.n ? 0 : 3;
}
