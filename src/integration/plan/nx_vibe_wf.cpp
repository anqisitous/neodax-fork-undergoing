#include "nx_vibe_wf.h"

#include "nx_tplcpp.hpp"

#include <sys/stat.h>

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

/* ワークフロー (分析手法) の名前と版。ここだけが名前を知る。
   実装 (コード) と資料 (アイデア) を同じ表に載せる。
   資料はビルドと無関係なテキストで、取り込むかどうかは判定が決める。 */

namespace {

/* 組み込みの手法。新しい実装を足すのは、この表に 1 行足すだけ。 */
const nx_vibe_wf_ent_t kBuiltin[] = {
    { "the1", 1, nx_vibe_code,      NULL, "総当たり + 幅優先 (既存)" },
    { "the2", 1, nx_vibe_code_the2, NULL, "依存の順 + 観測事実 (新規)" },
    { "circuit", 1, nx_vibe_code_circuit, NULL, "gate を段で直列につなぎ、同じ段は並列。C++ は最後" },
    { "amb", 1, nx_vibe_code_amb, NULL, "曖昧さの回路: 1 変数に次元を複数設定し、話題ごとに逐次更新" },
};
const int kBuiltinCount = (int)(sizeof kBuiltin / sizeof kBuiltin[0]);

std::string home_dir() {
    const char *h = std::getenv("HOME");
    return (h && *h) ? std::string(h) : std::string(".");
}

std::string wf_dir() {
    mkdir((home_dir() + "/.neodax").c_str(), 0755);
    std::string d = home_dir() + "/.neodax/workflows";
    mkdir(d.c_str(), 0755);
    return d;
}

std::string index_path() { return home_dir() + "/.neodax/workflows.tsv"; }

std::vector<std::string> split_tabs(const std::string &s) {
    std::vector<std::string> v;
    std::size_t st = 0;
    while (true) {
        const std::size_t t = s.find('\t', st);
        if (t == std::string::npos) { v.push_back(s.substr(st)); break; }
        v.push_back(s.substr(st, t - st));
        st = t + 1;
    }
    return v;
}

/* 取り込んだ資料。deque なので、後から足しても前の要素の住所は動かない
   (表のポインタを配ってから足すため)。 */
struct Owned {
    std::string name, path, note;
    int version = 0;
    nx_vibe_wf_ent_t e;
};

std::deque<Owned> g_adopted;
bool g_loaded = false;

void load_adopted() {
    if (g_loaded) return;
    g_loaded = true;
    std::ifstream in(index_path());
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const std::vector<std::string> c = split_tabs(line);
        if (c.size() < 3 || c[0].empty() || c[1].empty()) continue;

        g_adopted.emplace_back();
        Owned &o = g_adopted.back();
        o.name = c[0];
        o.version = std::atoi(c[1].c_str());
        o.path = c[2];
        o.note = c.size() > 3 ? c[3] : "";
        o.e.name = o.name.c_str();
        o.e.version = o.version;
        o.e.analyze = nx_vibe_code_idea;
        o.e.path = o.path.c_str();
        o.e.note = o.note.c_str();
    }
}

const nx_vibe_wf_ent_t *find_any(const char *name, int version) {
    load_adopted();
    const char *nm = (name && *name) ? name : "the1";
    const nx_vibe_wf_ent_t *hit = NULL;
    int bestv = -1;

    for (int i = 0; i < kBuiltinCount; i++) {
        const nx_vibe_wf_ent_t &e = kBuiltin[i];
        if (std::strcmp(e.name, nm) != 0) continue;
        if (version == 0) { if (e.version > bestv) { bestv = e.version; hit = &e; } }
        else if (e.version == version) return &e;
    }
    for (const Owned &o : g_adopted) {
        if (o.name != nm) continue;
        if (version == 0) { if (o.version > bestv) { bestv = o.version; hit = &o.e; } }
        else if (o.version == version) return &o.e;
    }
    return version == 0 ? hit : NULL;
}

int next_version(const char *name) {
    load_adopted();
    const char *nm = (name && *name) ? name : "the1";
    int v = 0;
    for (int i = 0; i < kBuiltinCount; i++)
        if (std::strcmp(kBuiltin[i].name, nm) == 0 && kBuiltin[i].version > v)
            v = kBuiltin[i].version;
    for (const Owned &o : g_adopted)
        if (o.name == nm && o.version > v) v = o.version;
    return v + 1;
}

bool starts_with(const std::string &s, const char *p) {
    const std::size_t n = std::strlen(p);
    return s.size() >= n && s.compare(0, n, p) == 0;
}

std::string trim(const std::string &s) {
    std::string o = s;
    while (!o.empty() && (o.back() == ' ' || o.back() == '\t' || o.back() == '\r')) o.pop_back();
    std::size_t i = 0;
    while (i < o.size() && (o[i] == ' ' || o[i] == '\t')) ++i;
    return o.substr(i);
}

/* "k=v" の k を拾う。値は拾わない (区切りは空白と ',')。 */
void add_keys(const std::string &s, std::vector<std::string> &out) {
    std::size_t i = 0;
    while ((i = s.find('=', i)) != std::string::npos) {
        std::size_t b = i;
        while (b > 0 && (std::isalnum((unsigned char)s[b - 1]) || s[b - 1] == '_' ||
                         s[b - 1] == '.' || s[b - 1] == '-')) --b;
        const std::string k = s.substr(b, i - b);
        if (!k.empty()) out.push_back(k);
        ++i;
    }
}

struct Bits {
    std::vector<std::string> keep;                 /* state/goal/step の行 */
    std::vector<std::pair<std::string, std::string>> want;  /* 目的の k=v */
    std::vector<std::string> have;                 /* 既に作れる k */
    std::vector<std::string> steps;                /* 段の名前 */
    std::vector<std::pair<std::string, std::string>> needs;  /* 前提の名前, 使う段 */
    std::string last_step;                         /* 直前の段の名前 */
};

Bits read_bits(const std::string &spec) {
    Bits b;
    std::istringstream is(spec);
    std::string line;
    while (std::getline(is, line)) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const std::size_t sp = line.find(' ');
        const std::string head = sp == std::string::npos ? line : line.substr(0, sp);
        const std::string rest = sp == std::string::npos ? "" : line.substr(sp + 1);

        if (head == "state") {
            b.keep.push_back(line);
            add_keys(rest, b.have);
        } else if (head == "goal") {
            b.keep.push_back(line);
            /* 名前の後の k=v を目的として数える。 */
            std::size_t p = 0;
            while (p < rest.size() && rest[p] != ' ') ++p;
            const std::string kv = p < rest.size() ? rest.substr(p + 1) : "";
            std::istringstream ks(kv);
            std::string seg;
            while (std::getline(ks, seg, ',')) {
                const std::size_t e = seg.find('=');
                if (e == std::string::npos) continue;
                b.want.push_back({trim(seg.substr(0, e)), trim(seg.substr(e + 1))});
            }
        } else if (head == "step") {
            b.keep.push_back(line);
            /* 段の名前は "step <名前> ..." の 1 語目。次の段の requires に使う。 */
            const std::size_t sp2 = rest.find(' ');
            b.last_step = sp2 == std::string::npos ? rest : rest.substr(0, sp2);
            b.steps.push_back(b.last_step);
            /* requires: の後ろ (do: か > まで) の語を、前提の名前として持つ。 */
            const std::size_t rp = rest.find("requires:");
            if (rp != std::string::npos) {
                std::string r = rest.substr(rp + 9);
                const std::size_t cut = r.find("do:");
                const std::size_t gt = r.find('>');
                if (cut != std::string::npos && (gt == std::string::npos || cut < gt)) r = r.substr(0, cut);
                else if (gt != std::string::npos) r = r.substr(0, gt);
                std::istringstream rs(r);
                std::string w;
                while (rs >> w) b.needs.push_back({w, b.last_step});
            }
            add_keys(rest, b.have);
        } else if (head == "remind") {
            /* 展開済みの写しなので、案には残さない。 */
        } else {
            b.keep.push_back(line);
        }
    }
    return b;
}

bool known(const std::vector<std::string> &v, const std::string &k) {
    for (const std::string &x : v)
        if (x == k) return true;
    return false;
}

std::string join_lines(const std::vector<std::string> &v) {
    std::string o;
    for (const std::string &s : v) { o += s; o += '\n'; }
    return o;
}

/* 写しはコメントとして置く。読むとき (# で始まる行) に落ちるので、
   統合しても元の段と二重にならない。 */
std::string comment_lines(const std::vector<std::string> &v) {
    std::string o;
    for (const std::string &s : v) { o += "# "; o += s; o += '\n'; }
    return o;
}

std::string read_file(const char *path) {
    std::ifstream in(path);
    if (!in) return std::string();
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/* 案の中の "# base: <名前>" を読む。無ければ the1。 */
std::string read_base(const std::string &text) {
    std::istringstream is(text);
    std::string line;
    while (std::getline(is, line)) {
        const std::string t = trim(line);
        if (starts_with(t, "# base:")) return trim(t.substr(7));
    }
    return "the1";
}

/* 案の本体 (コメント行を除く)。 */
std::string read_body(const std::string &text) {
    std::istringstream is(text);
    std::string line, o;
    while (std::getline(is, line)) {
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        o += t;
        o += '\n';
    }
    return o;
}

/* 既存の実装の一覧 (pool) と出どころ。削ぎ落とし継承は
   「どのクラスから何を削ったか」で表す。案から pool は増やせない。
   新しい実装は、ここに足す (neodax が入れる) か、実装を書くかのどちらか。 */
struct ImplSrc { const char *name; const char *file; };
const ImplSrc kImpl[] = {
    { "nx_vibe_code",      "src/integration/plan/nx_tplcpp.cpp" },
    { "nx_vibe_code_the2", "src/integration/plan/nx_tplcpp.cpp" },
    { "nx_vibe_code_circuit", "src/integration/plan/nx_tplcpp.cpp" },
    { "nx_vibe_code_amb", "src/integration/plan/nx_tplcpp.cpp" },
    { "nx_vibe_code_idea", "src/integration/plan/nx_vibe_wf.cpp" },
};
const int kImplCount = (int)(sizeof kImpl / sizeof kImpl[0]);

bool in_pool(const std::string &n) {
    for (int i = 0; i < kImplCount; i++)
        if (n == kImpl[i].name) return true;
    return false;
}

const char *impl_of(const char *nm) {
    if (!nm || !*nm || std::strcmp(nm, "the1") == 0) return "nx_vibe_code";
    if (std::strcmp(nm, "the2") == 0) return "nx_vibe_code_the2";
    if (std::strcmp(nm, "circuit") == 0) return "nx_vibe_code_circuit";
    if (std::strcmp(nm, "amb") == 0) return "nx_vibe_code_amb";
    return "nx_vibe_code";
}

const char *impl_file(const std::string &n) {
    for (int i = 0; i < kImplCount; i++)
        if (n == kImpl[i].name) return kImpl[i].file;
    return "?";
}

/* "# tag: 値" の行を全部集める (順に)。 */
std::vector<std::string> tag_lines(const std::string &text, const char *tag) {
    std::vector<std::string> v;
    const std::string pat = std::string("# ") + tag + ":";
    std::istringstream is(text);
    std::string line;
    while (std::getline(is, line)) {
        const std::string t = trim(line);
        if (t.rfind(pat, 0) == 0) v.push_back(trim(t.substr(pat.size())));
    }
    return v;
}

std::vector<std::string> split_words(const std::string &s) {
    std::vector<std::string> v;
    std::istringstream is(s);
    std::string w;
    while (is >> w) v.push_back(w);
    return v;
}

/* 案の地図。使う側ごとに、その場所へ書く形で出す (1 か所に寄せない)。
   そのあとに個別削ぎ落とし継承: 汎用は具体が使わない残り。
   案では # の中に入るので、判定にも統合にも影響しない。 */
std::string sketch(const char *nm) {
    const std::string base = impl_of(nm);

    std::string o;
    o += "# == 使う側ごとの対応 (ノード) ==\n";
    o += "# 1 か所に寄せない。使う側のファイルに書く。\n";
    o += "#\n# -- gui/vibe.node --\n";
    o += "# node nx_vibe_wf_find    [1]選ぶ 名前と版で手法を決める\n";
    o += "# node kBuiltin\n";
    o += "# node nx_vibe_code\n# node nx_vibe_code_the2\n# node nx_vibe_code_idea\n";
    o += "# node nx_vibe_wf_draft\n# node nx_vibe_wf_judge\n# node nx_vibe_wf_adopt\n";
    o += "# link nx_vibe_wf_find    reads  kBuiltin\n";
    o += "# link nx_vibe_wf_find    calls  nx_vibe_code\n";
    o += "# link nx_vibe_wf_find    calls  nx_vibe_code_the2\n";
    o += "# link nx_vibe_wf_find    calls  nx_vibe_code_idea\n";
    o += "# link nx_vibe_wf_find    calls  nx_vibe_code_circuit\n";
    o += "# link nx_vibe_wf_find    calls  nx_vibe_code_amb\n";
    o += "# link nx_vibe_wf_find    calls  nx_vibe_wf_draft\n";
    o += "# link nx_vibe_wf_find    calls  nx_vibe_wf_judge\n";
    o += "# link nx_vibe_wf_find    calls  nx_vibe_wf_adopt\n";
    o += "#\n# -- src/integration/plan/vibe.node --\n";
    o += "# node kBuiltin              [表] 実装と資料の版を持つ\n";
    o += "# node nx_vibe_code          [2]組む 総当たり+幅優先\n";
    o += "# node nx_vibe_code_the2     [2]組む 依存の順\n";
    o += "# node nx_vibe_code_idea     [2]組む 案を base へ渡す\n";
    o += "# node nx_vibe_code_circuit  [2]組む gate を段で直列、同段は並列\n";
    o += "# node nx_vibe_code_amb      [2]組む 曖昧さの回路 (1 変数に次元を複数)\n";
    o += "# node nx_the2_wf_read_spec  [3]読む spec から nodes/goals/state\n";
    o += "# node nx_the2_wf_topo       [4]並べる 満たせる順\n";
    o += "# node nx_tplcpp_emit_cpp    [6]出す --out のときだけ C++\n";
    o += "# node nx_vibe_wf_draft      [7]案 資料を書く (ビルド外)\n";
    o += "# node nx_vibe_wf_judge      [8]判定 元と案を比べる (書かない)\n";
    o += "# node nx_vibe_wf_adopt      [9]取込 索引に足す\n";
    o += "# node impl_of              workflow 名から実装を選ぶ\n";
    o += "# node measure              同じ実装で元と案を比較する\n";
    o += "# node nx_vibe_wf_idea_steps [新規] 案の # 以外を段にする\n";
    o += "# node nx_ui_node_new        [禁止] 書くのはミニマル\n";
    o += "# link nx_vibe_code          writes nx_tplcpp_emit_cpp\n";
    o += "# link nx_vibe_code_the2     calls  nx_the2_wf_read_spec\n";
    o += "# link nx_vibe_code_the2     calls  nx_the2_wf_topo\n";
    o += "# link nx_vibe_code_the2     writes nx_tplcpp_emit_cpp\n";
    o += "# link nx_vibe_code_idea     calls  nx_vibe_code\n";
    o += "# link nx_vibe_code_idea     calls  nx_vibe_code_the2\n";
    o += "# link nx_vibe_code_idea     calls  nx_vibe_code_circuit\n";
    o += "# link nx_vibe_code_idea     calls  nx_vibe_code_amb\n";
    o += "# link nx_vibe_wf_judge      reads  impl_of\n";
    o += "# link nx_vibe_wf_judge      calls  measure\n";
    o += "# link nx_vibe_wf_judge      never  nx_ui_node_new\n";
    o += "# link nx_vibe_wf_adopt      calls  nx_vibe_wf_judge\n";
    o += "# link nx_vibe_wf_adopt      never  nx_ui_node_new\n";

    /* 個別削ぎ落とし継承: 使わない実装を、出どころごと削って持ってくる。
       走る実装は base が決める (uses は廃止して base に統合した)。 */
    o += "#\n# == 個別削ぎ落とし継承 ==\n";
    o += "# 汎用 = 具体が使わない残り。使わない実装を、出どころごと削って持ってくる。\n";
    o += "# 直すのは shaved / scope の 2 つ。shaved は 1 行 3 語 (link と同じ)。\n";
    o += "# 走る実装は base が決める。uses という別の欄は無い (base に統合)。\n";
    o += "# pool は neodax が持つので、案では直さない (食い違えば判定が止める):\n";
    for (int i = 0; i < kImplCount; i++)
        o += std::string("#   ") + kImpl[i].name + "  in  " + kImpl[i].file + "\n";
    o += "#\n";
    for (int i = 0; i < kImplCount; i++) {
        const std::string n = kImpl[i].name;
        /* 入口 (idea) は必ず通る。base の実装も使う。それ以外は削る。 */
        if (n == base || n == "nx_vibe_code_idea")
            o += "# scope: " + n + "\n";
        else
            o += "# shaved: " + n + " in " + kImpl[i].file + "\n";
    }
    o += "# 注: 同じ実装を具体と汎用の両方で使うなら、scope と shaved の両方に書く\n";
    o += "#     (共通 = そのまま継承。shared として数える)。\n";
    return o;
}

struct Metric {
    int rc = -1;
    int miss = 0, finding = 0, made = 0, want = 0;
    long long ms = 0;   /* 実際実行時間。走らせた実測だけで、見積りや推定は混ぜない */
};

/* 判定は「見るだけ」。--out があっても書かない (写しを作って渡す)。 */
Metric measure(const nx_vibe_t *v, const std::string &spec, const char *workflow) {
    Metric r;
    nx_vibe_t m = *v;
    m.spec = spec.c_str();
    m.out = NULL;
    m.wf_path = NULL;

    std::FILE *tmp = std::tmpfile();
    if (!tmp) return r;
    const char *impl = impl_of(workflow);
    /* 実際実行時間: 走らせた壁時計だけを数える (steady で、出力解析の外側で) */
    const auto t0 = std::chrono::steady_clock::now();
    if (std::strcmp(impl, "nx_vibe_code_the2") == 0)
        r.rc = nx_vibe_code_the2(&m, tmp);
    else if (std::strcmp(impl, "nx_vibe_code_circuit") == 0)
        r.rc = nx_vibe_code_circuit(&m, tmp);
    else if (std::strcmp(impl, "nx_vibe_code_amb") == 0)
        r.rc = nx_vibe_code_amb(&m, tmp);
    else
        r.rc = nx_vibe_code(&m, tmp);
    r.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - t0).count();
    std::rewind(tmp);
    char buf[4096];
    while (std::fgets(buf, sizeof buf, tmp)) {
        if (!std::strncmp(buf, "MISS\t", 5)) ++r.miss;
        else if (!std::strncmp(buf, "FINDING\t", 8)) ++r.finding;
        else if (!std::strncmp(buf, "COVERAGE\t", 9)) {
            int a = 0, b = 0;
            if (std::sscanf(buf + 9, "made=%d\twant=%d", &a, &b) == 2) {
                r.made = a;
                r.want = b;
            }
        } else if (!std::strncmp(buf, "CIRCUIT\t", 8)) {
            int depth = 0, width = 0, gates = 0;
            if (std::sscanf(buf + 8, "depth=%d\twidth=%d\tgates=%d",
                            &depth, &width, &gates) == 3)
                r.made = gates;
        } else if (!std::strncmp(buf, "\tSLOT\t", 6)) {
            ++r.made;
        } else if (!std::strncmp(buf, "TRY\t", 4)) {
            if (std::strstr(buf, "\t届かない")) ++r.miss;
            else if (std::strstr(buf, "\t手順=")) ++r.made;
        } else if (!std::strncmp(buf, "VERDICT\tNG", 10)) {
            ++r.miss;
        }
    }
    std::fclose(tmp);
    return r;
}

} // namespace

extern "C" {

const nx_vibe_wf_ent_t *nx_vibe_wf_find(const char *name, int version) {
    return find_any(name, version);
}

const nx_vibe_wf_ent_t *nx_vibe_wf_latest(const char *name) {
    return find_any(name, 0);
}

/* 案を作る。要件の写しと、まだ作れない目的キーの段を並べる。
   これはビルドと無関係な資料で、実装ではない。
   取り込むかどうかは、ここでは決めない (judge が決める)。 */
int nx_vibe_wf_draft(const nx_vibe_t *v, const char *name, const char *path, FILE *out) {
    if (!v) return -1;
    const char *nm = (name && *name) ? name : "the1";
    const std::string spec = v->spec ? v->spec : "";
    const Bits b = read_bits(spec);

    std::vector<std::string> fill;
    std::vector<std::string> made;   /* 実際に足した段の名前 */
    std::string prev = b.last_step;
    for (const auto &kv : b.want) {
        if (known(b.have, kv.first)) continue;
        /* 段の作り方は "step <名前> [requires: ...] do: k=v"。
           値は do: の中に置く (名前だけ書いても段は何も作らない)。
           名前は キー + 値。同じキーでも値が違えば別の段 (同じ値だけ飛ばす)。 */
        std::string vn = kv.second;
        for (char &c : vn)
            if (!std::isalnum((unsigned char)c) && c != '_') c = '_';
        const std::string name = "fill_" + kv.first + "_" + vn;
        if (known(made, name)) continue;
        std::string s = "step " + name;
        if (!prev.empty()) s += " requires: " + prev;
        s += " do: " + kv.first + "=" + kv.second;
        fill.push_back(s);
        made.push_back(name);
        prev = name;
    }

    /* k=v を書かないときは段そのものが単位。前提に挙げて、どの段にも
       無い名前を段として埋める (値は作らない。名前だけの段)。 */
    for (const auto &nd : b.needs) {
        if (known(b.steps, nd.first) || known(b.have, nd.first) || known(made, nd.first)) continue;
        fill.push_back("step " + nd.first);
        made.push_back(nd.first);
    }

    std::string text;
    text += "# neodax workflow idea — ビルドの外にある資料 (実装ではない)\n";
    text += "# name: " + std::string(nm) + "\n";
    /* 版は案に書かない。取り込むときに next_version() が決めるので、
       案の数値を書くと「その版になる」と読まれる (ならない)。 */
    text += "# version: (取り込み時に決まる。案では指定しない)\n";
    text += "# base: " + std::string(nm) + "\n";
    text += "# 元の要件の写し (参考。読むときは落ちる) と、\n";
    text += "# まだ作れない目的キーの段。取り込むかどうかは --judge が決める。\n\n";
    text += sketch(nm);
    text += "\n";
    text += comment_lines(b.keep);
    text += std::string("\n# 埋まっていない") + (b.want.empty() ? "前提の段" : "目的キー") +
            " (ここだけが案の本体)\n";
    text += join_lines(fill);

    if (path && *path) {
        std::FILE *f = std::fopen(path, "wb");
        if (!f) { std::fprintf(out ? out : stdout, "FINDING\t書けない: %s\n", path); return -1; }
        std::fputs(text.c_str(), f);
        std::fclose(f);
        std::fprintf(out ? out : stdout, "DRAFT\t%s\t%s\n", nm, path);
    } else {
        std::fputs(text.c_str(), out ? out : stdout);
    }
    return 0;
}

/* 案を既存のワークフローに統合してよいか判定する。
   見るのは 4 つ: 読めるか / 問題が増えないか / 届く範囲が広がるか /
   実際実行時間 (壁時計の実測。速い方を 2 回走わせて選ぶ)。
   高速走査の実装局面は、この実測時間が選ぶ。推定や見積りは混ぜない。
   取り込んでよいときだけ 0 を返す。 */
int nx_vibe_wf_judge(const nx_vibe_t *v, const char *name, const char *path, FILE *out) {
    if (!v || !path || !*path) return -1;
    FILE *o = out ? out : stdout;
    const char *nm = (name && *name) ? name : "the1";
    const std::string idea = read_file(path);
    if (idea.empty()) { std::fprintf(o, "JUDGE\t読めない\t%s\n", path); return -1; }

    /* 個別削ぎ落とし継承: 汎用は「具体が使わない残り」。
       書式は link と同じ 3 語: shaved <実装> in <ファイル>。
       具体と共通の実装は、そのまま継承してよい (shaved と scope の両方に書く)。
       宣言が食い違ったら取り込まない。ここで止めれば、読めない案は入らない。 */
    bool shave_ok = true;
    std::string why;

    const std::string idea_base = read_base(idea);
    if (idea_base != nm) {
        shave_ok = false;
        if (why.empty()) why = "base が名前と違う: # base: " + idea_base + " / 名前 " + nm;
    }
    /* 版は案では決めない (adopt が next_version で決める)。数値が書いてあれば止める。 */
    for (const std::string &l : tag_lines(idea, "version"))
        if (l.find_first_not_of("0123456789") == std::string::npos) {
            shave_ok = false;
            if (why.empty()) why = "版は案では決めない (取り込み時に決まる): # version: " + l;
        }

    std::vector<std::string> shaved, scope;
    for (const std::string &l : tag_lines(idea, "shaved")) {
        const std::vector<std::string> w = split_words(l);
        if (w.size() != 3 || w[1] != "in" || !in_pool(w[0])) {
            shave_ok = false;
            if (why.empty()) why = "shaved の書き方が違う (shaved <実装> in <ファイル>): " + l;
            continue;
        }
        if (std::string(impl_file(w[0])) != w[2]) {
            shave_ok = false;
            if (why.empty()) why = "出どころが違う: " + w[0] + " は " + impl_file(w[0]);
        }
        shaved.push_back(w[0]);
    }
    for (const std::string &l : tag_lines(idea, "scope"))
        for (const std::string &w : split_words(l)) scope.push_back(w);

    /* uses は廃止して base に統合した。2 つの欄を持たせない (食い違う元になる)。 */
    const std::vector<std::string> old_uses = tag_lines(idea, "uses");
    if (!old_uses.empty()) {
        shave_ok = false;
        if (why.empty()) why = "uses は廃止 (base に統合した)。行を消す: # uses: " + old_uses[0];
    }

    if (shaved.empty()) { shave_ok = false; if (why.empty()) why = "shaved が無い (具体が使う実装を削る)"; }
    if (scope.empty()) { shave_ok = false; if (why.empty()) why = "scope が無い (残りが空では汎用にならない)"; }
    for (const std::string &s : scope)
        if (!in_pool(s)) { shave_ok = false; if (why.empty()) why = "残りに無い実装: " + s; }

    int shared = 0;
    for (int i = 0; i < kImplCount; i++) {
        const std::string n = kImpl[i].name;
        if (!known(shaved, n) && !known(scope, n)) {
            shave_ok = false;
            if (why.empty()) why = "どちらにも無い: " + n + " (削るか残すか決める)";
        }
        if (known(shaved, n) && known(scope, n)) ++shared;
    }

    /* 走る実装は base。それが残り (scope) に入っていること。
       案は実装を新しく作れない。ある実装を使うか、使わないかだけを決める。 */
    if (shave_ok && !known(scope, impl_of(nm))) {
        shave_ok = false;
        if (why.empty()) why = std::string("走る実装が残りに無い: ") + impl_of(nm) + " (scope に入れる)";
    }

    std::fprintf(o, "SHAVE\tshaved=%d\tscope=%d\tshared=%d\timpl=%s\n",
                 (int)shaved.size(), (int)scope.size(), shared, impl_of(nm));
    for (int i = 0; i < kImplCount; i++) {
        const std::string impl = kImpl[i].name;
        if (known(shaved, impl))
            std::fprintf(o, "OUT pruning.candidates\nACTION remove\nIMPLEMENTATION %s\nSOURCE %s\nBASE %s\n###\n",
                         impl.c_str(), kImpl[i].file, nm);
        else if (known(scope, impl))
            std::fprintf(o, "OUT pruning.candidates\nACTION keep\nIMPLEMENTATION %s\nSOURCE %s\nBASE %s\n###\n",
                         impl.c_str(), kImpl[i].file, nm);
    }
    if (!shave_ok) {
        std::fprintf(o, "FINDING\t%s\n", why.c_str());
        std::fprintf(o, "JUDGE\t取り込まない\n");
        return 1;
    }

    const std::string spec = v->spec ? v->spec : "";
    Metric base = measure(v, spec, nm);
    Metric mrg  = measure(v, spec + "\n" + read_body(idea), nm);
    /* 実際実行時間は 2 回走らせて速い方を採用する。1 回だけだと
       他処理の揺れを「実測」と書いてしまう。段の数などの計数は
       同じ入力なら同じなので初回の実を検査に使う。 */
    const Metric base2 = measure(v, spec, nm);
    const Metric mrg2  = measure(v, spec + "\n" + read_body(idea), nm);
    if (base2.ms >= 0 && base2.ms < base.ms) base.ms = base2.ms;
    if (mrg2.ms  >= 0 && mrg2.ms  < mrg.ms)  mrg.ms  = mrg2.ms;

    const bool readable = mrg.rc >= 0;
    const bool no_worse = mrg.finding <= base.finding && mrg.miss <= base.miss;
    const bool wider = mrg.made > base.made || mrg.miss < base.miss;
    /* 高速走査の局面: 実際実行時間で決める。案が元以下の壁時計で走ったか。 */
    const bool faster = mrg.ms <= base.ms;

    std::fprintf(o, "JUDGE\t%s\t%s\n", name && *name ? name : "the1", path);
    std::fprintf(o, "JUDGE\t読める\t%d\n", readable ? 1 : 0);
    std::fprintf(o, "JUDGE\t元\tmade=%d want=%d miss=%d finding=%d\t%dms\n",
                 base.made, base.want, base.miss, base.finding, (int)base.ms);
    std::fprintf(o, "JUDGE\t案\tmade=%d want=%d miss=%d finding=%d\t%dms\n",
                 mrg.made, mrg.want, mrg.miss, mrg.finding, (int)mrg.ms);
    std::fprintf(o, "JUDGE\t悪くならない\t%d\n", no_worse ? 1 : 0);
    std::fprintf(o, "JUDGE\t届く範囲が広がる\t%d\n", wider ? 1 : 0);
    std::fprintf(o, "JUDGE\t実際時間で速い\t%d\tbase=%lldms\tidea=%lldms\n",
                 faster ? 1 : 0, base.ms, mrg.ms);

    const bool ok = readable && no_worse && (wider || faster);
    std::fprintf(o, "JUDGE\t%s\n", ok ? "取り込める" : "取り込まない");
    return ok ? 0 : 1;
}

/* 判定を通った案を、<名前> の次の版として統合する。
   案は資料のまま残し、元のファイルは消さない (戻せる)。 */
int nx_vibe_wf_adopt(const nx_vibe_t *v, const char *name, const char *path, FILE *out) {
    if (!v || !path || !*path) return -1;
    FILE *o = out ? out : stdout;
    const char *nm = (name && *name) ? name : "the1";

    if (nx_vibe_wf_judge(v, nm, path, o) != 0) {
        std::fprintf(o, "ADOPT\tなし\t判定で止めた\n");
        return 1;
    }

    const std::string idea = read_file(path);
    if (idea.empty()) return -1;

    const int ver = next_version(nm);
    const std::string dest = wf_dir() + "/" + nm + ".v" + std::to_string(ver) + ".wf";

    std::FILE *f = std::fopen(dest.c_str(), "wb");
    if (!f) { std::fprintf(o, "ADOPT\t書けない\t%s\n", dest.c_str()); return -1; }
    std::fprintf(f, "# base: %s\n", nm);
    std::fputs(idea.c_str(), f);
    std::fclose(f);

    std::FILE *ix = std::fopen(index_path().c_str(), "ab");
    if (!ix) { std::fprintf(o, "ADOPT\t索引が書けない\n"); return -1; }
    std::fprintf(ix, "%s\t%d\t%s\t案から統合 impl=%s\n", nm, ver, dest.c_str(),
                 impl_of(nm));
    std::fclose(ix);

    g_adopted.clear();
    g_loaded = false;
    load_adopted();

    std::fprintf(o, "ADOPT\t%s\tversion=%d\t%s\n", nm, ver, dest.c_str());
    return 0;
}

/* 資料から読む手法の入口。案の "# base:" の手法に、要件と案を合わせて渡す。
   実装を増やさない: 組むのは base の関数そのもの。 */
int nx_vibe_code_idea(const nx_vibe_t *v, FILE *out) {
    if (!v || !out) return -1;
    const std::string path = v->wf_path ? v->wf_path : "";
    if (path.empty()) return -1;
    const std::string text = read_file(path.c_str());
    if (text.empty()) return -1;

    const std::string base = read_base(text);
    const std::string merged = std::string(v->spec ? v->spec : "") + "\n" + read_body(text);

    nx_vibe_t m = *v;
    m.spec = merged.c_str();
    m.wf_path = NULL;

    if (base == "the2") return nx_vibe_code_the2(&m, out);
    if (base == "circuit") return nx_vibe_code_circuit(&m, out);
    if (base == "amb") return nx_vibe_code_amb(&m, out);
    return nx_vibe_code(&m, out);
}

/* 表を出す。名前・版・種別・何が違うか。 */
int nx_vibe_wf_list(FILE *out) {
    FILE *o = out ? out : stdout;
    load_adopted();
    std::fprintf(o, "WF\tname\tversion\tkind\tnote\n");
    for (int i = 0; i < kBuiltinCount; i++)
        std::fprintf(o, "WF\t%s\t%d\t実装\t%s\n", kBuiltin[i].name,
                     kBuiltin[i].version, kBuiltin[i].note ? kBuiltin[i].note : "");
    for (const Owned &e : g_adopted)
        std::fprintf(o, "WF\t%s\t%d\t資料\t%s\n", e.name.c_str(), e.version,
                     e.note.empty() ? "" : e.note.c_str());
    return 0;
}

/* 互換: 番号 ↔ 名前。 */
const char *nx_vibe_wf_name(int wf) {
    if (wf == NX_VIBE_WF_THE1) return "the1";
    if (wf == NX_VIBE_WF_THE2) return "the2";
    return "(不明)";
}

int nx_vibe_wf_parse(const char *name) {
    if (!name || !*name) return NX_VIBE_WF_THE1;
    if (!std::strcmp(name, "the1") || !std::strcmp(name, "old") ||
        !std::strcmp(name, "1")) return NX_VIBE_WF_THE1;
    if (!std::strcmp(name, "the2") || !std::strcmp(name, "new") ||
        !std::strcmp(name, "2")) return NX_VIBE_WF_THE2;
    return -1;
}

} // extern "C"
