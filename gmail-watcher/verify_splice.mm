// verify_splice.mm — Gmail 観測 TSV を検査する splice 流チェック器
//
// neodax の splice と同じ流れ: observe → tree → emit → bake → run
//   - Node (抽象基底) は data() で TSV 行、rule() で判定コードを出すだけ。
//   - emit / bake / run はノードの種類を知らない。
//   - 検査を足すのは Node を 1 つ書いて木に入れるだけ。
//   - code は観測の状態を焼き込まないので、同じコードがどんな TSV にも使える。
//   - 渡し方は stdin (1 行 3 列 <kind>\t<key>\t<value>)。
//   - bake はコードのハッシュをキーに ~/.neodax/splice/<hash>.bin を 1 度だけ作る。
//   - run はそのバイナリを単体で実行する (neodax を通さない)。
//
// 使い方:
//   ./verify-splice --show            データとコードを表示 (焼かない)
//   ./verify-splice --bake            バイナリを焼くところまで
//   ./verify-splice --run             焼かずにキャッシュ済みバイナリで実行
//   ./verify-splice < obs.tsv         bake + run (TSV は stdin かファイル)
//   ./gmail-watcher --once | ./verify-splice

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

/* ---------------------------------------------------------------- */
/* Node (抽象基底): data() と rule() だけを持つ                        */
/* ---------------------------------------------------------------- */
struct Node {
    virtual ~Node() {}
    virtual const char *name() const = 0;
    /* 観測から data 行 (<kind>\t<key>\t<value>) を作る */
    virtual void data(const std::vector<std::string> &obs, std::vector<std::string> &out) const = 0;
    /* 判定コード (C++) を出す。状態は焼き込まない */
    virtual std::string rule() const = 0;
};

/* Node 1: 未読行が取れているか (行の形が壊れていないか) */
struct NodeUnreadRows : Node {
    const char *name() const override { return "unread_rows"; }
    mutable std::string raw;
    void data(const std::vector<std::string> &obs, std::vector<std::string> &out) const override {
        int rows = 0;
        raw.clear();
        for (const std::string &l : obs) {
            std::istringstream is(l);
            std::string kind, key, value;
            if (!std::getline(is, kind, '\t')) continue;
            std::getline(is, key, '\t');
            std::getline(is, value);
            if (kind == "rows") { rows = std::atoi(key == "count" ? value.c_str() : key.c_str()); raw = (key == "count" ? value : key); }
            if (kind == "row")
                out.push_back("row\t" + key + "\t" + value);
        }
        out.push_back("rows\tcount\t" + std::to_string(rows));
        out.push_back("raw\tcount\t" + raw);   /* 非整数判定用に元の値も渡す */
    }
    std::string rule() const override {
        return
        "  /* 未読行が取れている: rows の値が整数でない・row の形が壊れていれば FINDING */\n"
        "  {\n"
        "    bool digits = !raw_count.empty();\n"
        "    for (char c : raw_count) if (c < '0' || c > '9') digits = false;\n"
        "    if (!digits) { printf(\"FINDING\\tunread_rows\\trows の値が整数でない (%s)\\n\", raw_count.c_str()); bad = 1; }\n"
        "  }\n"
        "  for (auto &kv : row_value) {\n"
        "    if (kv.second.empty() || kv.second[0].find('|') == std::string::npos) {\n"
        "      printf(\"FINDING\\tunread_rows\\trow %d の形が 3 列でない\\n\", kv.first); bad = 1;\n"
        "    }\n"
        "  }\n"
        "  printf(\"NOTE\\tunread_rows\\trows=%d\\n\", rows_count);\n";
    }
};

/* Node 2: 削除対象 index が一覧の行数内か */
struct NodeDeleteIndex : Node {
    const char *name() const override { return "delete_index"; }
    void data(const std::vector<std::string> &obs, std::vector<std::string> &out) const override {
        /* 観測の rows/row をそのまま渡す (判定コードが範囲を見る) */
        for (const std::string &l : obs)
            if (l.rfind("rows\t", 0) == 0 || l.rfind("row\t", 0) == 0) out.push_back(l);
    }
    std::string rule() const override {
        return
        "  /* 削除対象 index は行数の内になければならない */\n"
        "  for (auto &kv : row_index) {\n"
        "    if (kv.first < 0 || kv.first >= rows_count) {\n"
        "      printf(\"FINDING\\tdelete_index\\trow %d が行数 %d の外\\n\", kv.first, rows_count); bad = 1;\n"
        "    }\n"
        "  }\n"
        "  printf(\"NOTE\\tdelete_index\\trows=%d row_lines=%d\\n\", rows_count, (int)row_value.size());\n";
    }
};

/* Node 3: 重複 id (index) がないか */
struct NodeDupId : Node {
    const char *name() const override { return "dup_id"; }
    void data(const std::vector<std::string> &obs, std::vector<std::string> &out) const override {
        for (const std::string &l : obs)
            if (l.rfind("row\t", 0) == 0) out.push_back(l);
    }
    std::string rule() const override {
        return
        "  /* 同じ index で内容が異なる行が複数あれば FINDING (同一内容の再送は数えない) */\n"
        "  int distinct = 0;\n"
        "  for (auto &kv : row_value) {\n"
        "    int distinct_vals = 0;\n"
        "    for (size_t a = 0; a < kv.second.size(); a++) {\n"
        "      bool dup = false;\n"
        "      for (size_t b = 0; b < a; b++) if (kv.second[a] == kv.second[b]) dup = true;\n"
        "      if (!dup) distinct_vals++;\n"
        "    }\n"
        "    if (distinct_vals > 1) {\n"
        "      printf(\"FINDING\\tdup_id\\trow %d に異なる内容が %d 通り\\n\", kv.first, distinct_vals); bad = 1;\n"
        "    }\n"
        "    distinct++;\n"
        "  }\n"
        "  printf(\"NOTE\\tdup_id\\tdistinct=%d\\n\", distinct);\n";
    }
};

/* ---------------------------------------------------------------- */
/* 木: ノードを依存で並べる。emit / bake / run は種類を知らない         */
/* ---------------------------------------------------------------- */
static void tree(std::vector<Node *> &out) {
    static NodeUnreadRows n1;
    static NodeDeleteIndex n2;
    static NodeDupId n3;
    out.push_back(&n1);
    out.push_back(&n2);   /* n1 が作った rows を使う */
    out.push_back(&n3);
}

/* 観測 TSV → 全ノードの data 行 */
static std::string emit_data(const std::vector<std::string> &obs) {
    std::vector<Node *> nodes;
    tree(nodes);
    std::ostringstream o;
    for (Node *n : nodes) {
        std::vector<std::string> d;
        n->data(obs, d);
        o << "# data: " << n->name() << "\n";
        for (const std::string &l : d) o << l << "\n";
    }
    return o.str();
}

/* 全ノードの rule を寄せた検査コード (状態を焼き込まない) */
static std::string emit_rule() {
    std::vector<Node *> nodes;
    tree(nodes);
    std::ostringstream o;
    o << "// generated by gmail-watcher verify-splice (state-free checker)\n";
    o << "#include <cstdio>\n#include <cstring>\n#include <map>\n#include <string>\n#include <vector>\n\n";
    o << "static int rows_count = 0;\n";
    o << "static std::string raw_count;\n";
    o << "static std::map<int,std::vector<std::string> > row_value;\n";
    o << "static std::map<int,int> row_index;\n";
    o << "int main() {\n  int bad = 0;\n";
    o << "  char line[8192];\n";
    o << "  while (fgets(line, sizeof line, stdin)) {\n";
    o << "    size_t n = strlen(line); while (n && (line[n-1]=='\\n'||line[n-1]=='\\r')) line[--n]=0;\n";
    o << "    if (!n || line[0]=='#') continue;\n";
    o << "    char kind[64]={0}, key[64]={0};\n";
    o << "    char *tab1 = strchr(line, '\\t'); if (!tab1) continue;\n";
    o << "    memcpy(kind, line, tab1 - line < 63 ? tab1 - line : 63);\n";
    o << "    char *tab2 = strchr(tab1 + 1, '\\t');\n";
    o << "    if (tab2) { size_t kl = tab2 - (tab1+1); memcpy(key, tab1+1, kl < 63 ? kl : 63); }\n";
    o << "    else strncpy(key, tab1 + 1, 63);\n";
    o << "    const char *value = tab2 ? tab2 + 1 : \"\";\n";
    o << "    if (!strcmp(kind, \"raw\") && !strcmp(key, \"count\")) raw_count = value;\n";
    o << "    else if (!strcmp(kind, \"rows\") && !strcmp(key, \"count\")) rows_count = atoi(value);\n";
    o << "    else if (!strcmp(kind, \"rows\")) rows_count = atoi(key);\n";
    o << "    else if (!strcmp(kind, \"row\")) { int i = atoi(key); row_index[i]++; row_value[i].push_back(value); }\n";
    o << "  }\n";
    for (Node *n : nodes) o << "  /* ---- " << n->name() << " ---- */\n" << n->rule() << "\n";
    o << "  printf(bad ? \"VERDICT\\tFINDING\\n\" : \"VERDICT\\tHEALTHY\\n\");\n";
    o << "  return bad ? 1 : 0;\n}\n";
    return o.str();
}

/* FNV-1a でコードのハッシュ (bake のキャッシュキー) */
static std::string fnv(const std::string &s) {
    unsigned long long h = 1469598103934665603ULL;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    char b[32];
    std::snprintf(b, sizeof b, "%016llx", h);
    return b;
}

static bool file_exists(const char *p) {
    struct stat st;
    return ::stat(p, &st) == 0;
}

/* bake: 同じコードなら焼き直さない。返り値はバイナリのパス */
static std::string bake(const std::string &code, bool verbose) {
    const char *home = getenv("HOME");
    std::string dir = (home && *home ? home : ".") + std::string("/.neodax/splice");
    ::mkdir(dir.c_str(), 0755);
    std::string hash = fnv(code);
    std::string bin = dir + "/" + hash + ".bin";
    if (file_exists(bin.c_str())) {
        if (verbose) std::printf("BAKE\tキャッシュあり\t%s\n", bin.c_str());
        return bin;
    }
    std::string src = "/tmp/verify-splice-" + hash + ".cpp";
    { std::ofstream f(src); f << code; }
    std::string cmd = "clang++ -std=c++17 -O1 -o '" + bin + "' '" + src + "' 2>&1";
    FILE *p = ::popen(cmd.c_str(), "r");
    std::string err;
    char buf[512];
    while (p && fgets(buf, sizeof buf, p)) err += buf;
    if (p) ::pclose(p);
    if (!file_exists(bin.c_str())) {
        std::printf("BAKE\t失敗\t%s\n", err.c_str());
        return "";
    }
    if (verbose) std::printf("BAKE\t焼いた\t%s\n", bin.c_str());
    return bin;
}

/* run: バイナリに TSV を stdin で渡す。バイナリは単体で動く */
static int run(const std::string &bin, const std::string &tsv) {
    FILE *p = ::popen(("'" + bin + "'").c_str(), "w");
    if (!p) { std::printf("RUN\t起動できない\n"); return 2; }
    fwrite(tsv.data(), 1, tsv.size(), p);
    ::pclose(p);
    return 0;
}

int main(int argc, char **argv) {
    bool show = false, bake_only = false, run_only = false;
    std::string file;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--show")) show = true;
        else if (!strcmp(argv[i], "--bake")) bake_only = true;
        else if (!strcmp(argv[i], "--run")) run_only = true;
        else file = argv[i];
    }

    /* observe: 観測 TSV を読む (stdin かファイル) */
    std::vector<std::string> obs;
    {
        std::string all;
        if (!file.empty()) { std::ifstream f(file); std::stringstream ss; ss << f.rdbuf(); all = ss.str(); }
        else { std::stringstream ss; ss << std::cin.rdbuf(); all = ss.str(); }
        std::istringstream is(all);
        std::string l;
        while (std::getline(is, l)) if (!l.empty()) obs.push_back(l);
    }

    const std::string data = emit_data(obs);
    const std::string code = emit_rule();

    if (show) {
        std::printf("# == data (1 行 3 列) ==\n%s\n# == code ==\n%s", data.c_str(), code.c_str());
        return 0;
    }

    const std::string bin = bake(code, true);
    if (bin.empty()) return 2;
    if (bake_only) return 0;
    (void)run_only;
    return run(bin, data);
}
