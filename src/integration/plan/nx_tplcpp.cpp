#include "nx_tplcpp.hpp"
#include "nx_template.hpp"

#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <functional>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include "nx_presenter.hpp"
#include "nx_ring.hpp"

namespace fs = std::filesystem;

namespace {

struct RawNode {
    std::string name, label, run, layout, annulus, element, action;
    std::string kind;   /* 生成時の kind。省略時は run/layout から決める。 */
    std::string file;
    int line = 0;
};

struct RawLink {
    std::string a, kind, b;
};

struct RawTpl {
    std::string id, kind, target, graph;
    std::vector<RawNode> nodes;
    std::vector<RawLink> links;
    std::string file;
};

std::string trim(const std::string &s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace((unsigned char)s[b])) b++;
    while (e > b && std::isspace((unsigned char)s[e - 1])) e--;
    return s.substr(b, e - b);
}

bool starts_with(const std::string &s, const char *p) {
    return s.rfind(p, 0) == 0;
}

/* "node: name label ... run: cmd" を分解する。run:/layout:/annulus: は
   ラベルから切り離す (ラベルは表示用の説明)。 */
void parse_node(const std::string &v, RawNode &n) {
    std::string rest = trim(v);
    size_t sp = rest.find_first_of(" \t");
    n.name = sp == std::string::npos ? rest : rest.substr(0, sp);
    rest = sp == std::string::npos ? "" : trim(rest.substr(sp + 1));

    std::string label;
    std::istringstream is(rest);
    std::string tok;
    while (is >> tok) {
        std::string val;
        bool ok = false;
        const char *keys[] = {"kind:", "run:", "layout:", "annulus:", "element:", "action:"};
        for (const char *k : keys) {
            if (starts_with(tok, k)) {
                val = tok.substr(std::strlen(k));
                if (val.empty() && is >> val) {}
                if (starts_with(tok, "kind:")) n.kind = val;
                else if (starts_with(tok, "run:")) n.run = val;
                else if (starts_with(tok, "layout:")) n.layout = val;
                else if (starts_with(tok, "element:")) n.element = val;
                else if (starts_with(tok, "action:")) n.action = val;
                else n.annulus = val;
                ok = true;
                break;
            }
        }
        if (!ok) { if (!label.empty()) label += " "; label += tok; }
    }
    n.label = label;
}

bool parse_block(const std::string &text, const std::string &file, RawTpl &t) {
    size_t b = text.find("===== NX TEMPLATE =====");
    if (b == std::string::npos) return false;
    size_t e = text.find("/NX TEMPLATE", b);
    if (e == std::string::npos) return false;

    int line = 1;
    for (size_t i = 0; i < b; i++) if (text[i] == '\n') line++;

    std::istringstream is(text.substr(b, e - b));
    std::string ln;
    while (std::getline(is, ln)) {
        std::string s = trim(ln);
        if (starts_with(s, "//")) s = trim(s.substr(2));
        if (s.empty()) continue;
        size_t c = s.find(':');
        if (c == std::string::npos) continue;
        std::string key = trim(s.substr(0, c));
        std::string val = trim(s.substr(c + 1));

        if (key == "id") t.id = val;
        else if (key == "kind") t.kind = val;
        else if (key == "target") t.target = val;
        else if (key == "learn") {
            if (starts_with(val, "graph=")) t.graph = val.substr(6);
            else t.graph = val;
        } else if (key == "node") {
            RawNode n; n.file = file; n.line = line;
            parse_node(val, n);
            if (!n.name.empty()) t.nodes.push_back(n);
        } else if (key == "link") {
            std::istringstream ls(val);
            RawLink l;
            if (ls >> l.a >> l.kind >> l.b) t.links.push_back(l);
        }
        line++;
    }
    t.file = file;
    /* 部分資産を受け入れる。
       以前は id: が無いと捨てていたが、部分資産 (ノードを 1 つだけ
       書いたもの) は他と組み合わせて使う前提なので、捨てない。
       id が無ければファイル名から作る (同じファイルなら同じ id)。
       何も書いていない (ノードも link も無い) ものだけを捨てる。 */
    if (t.nodes.empty() && t.links.empty()) return false;
    if (t.id.empty()) {
        size_t sl = file.find_last_of("/\\");
        std::string base = (sl == std::string::npos) ? file : file.substr(sl + 1);
        size_t dot = base.find_last_of('.');
        if (dot != std::string::npos) base = base.substr(0, dot);
        if (base.empty()) base = "partial";
        t.id = base;
    }
    return true;
}

std::string learning_path() {
    const char *home = std::getenv("HOME");
    if (!home || !*home) home = ".";
    return std::string(home) + "/.neodax/tpl-learning.tsv";
}

/* graph -> branch ごとの成否回数。ng が 2 回以上なら枝刈り。 */
struct Learn {
    std::map<std::string, std::pair<int, int>> m; /* key -> (ok, ng) */
    bool pruned(const std::string &k) const {
        auto it = m.find(k);
        return it != m.end() && it->second.second >= 2 && it->second.second > it->second.first;
    }
};

Learn load_learning() {
    Learn l;
    std::ifstream f(learning_path());
    std::string a, b, c;
    int d;
    while (f >> a >> b >> c >> d) {
        /* 鍵は潰さない。細かく覚えた「先に間違えた前」をそのまま使う。
           b/c が * のものだけ、グラフ全体の成否として畳む。 */
        const std::string k = (b == "*" && c == "*") ? (a + "/*")
                                                     : (a + "/" + b + "/" + c);
        if (auto it = l.m.find(k); it != l.m.end()) {
            if (d > 0) it->second.first += d; else it->second.second += -d;
        } else {
            l.m[k] = d > 0 ? std::make_pair(d, 0) : std::make_pair(0, -d);
        }
    }
    return l;
}

int find_node(const std::vector<std::string> &names, const std::string &n) {
    for (size_t i = 0; i < names.size(); i++) if (names[i] == n) return (int)i;
    return -1;
}

/* ノード id だけで探す。部分資産をまたいで link を張るときに使う。 */
int find_node_by_id(const std::vector<nx_tpl_node_t> &nodes, const char *id) {
    for (size_t i = 0; i < nodes.size(); i++)
        if (std::strcmp(nodes[i].id, id) == 0) return (int)i;
    return -1;
}

/* 同じファイルの名前を優先し、無ければ全体から探す。
   部分資産は「persist を宣言せずに persist を指す link を書ける」
   ので、名前だけで引ける必要がある。 */
int find_node_any(const std::vector<std::string> &names, const std::string &own_id,
                  const std::string &node) {
    int local = find_node(names, own_id + "::" + node);
    if (local >= 0) return local;
    const std::string suffix = "::" + node;
    for (size_t i = 0; i < names.size(); i++) {
        const std::string &nm = names[i];
        if (nm.size() >= suffix.size() &&
            nm.compare(nm.size() - suffix.size(), suffix.size(), suffix) == 0)
            return (int)i;
    }
    return -1;
}

std::string esc(const std::string &s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

} // namespace

extern "C" const char *nx_tplcpp_default_dir(void) {
    static std::string d;
    const char *home = std::getenv("HOME");
    d = std::string(home && *home ? home : ".") + "/.neodax/templates";
    return d.c_str();
}

/* RawTpl の集合から 1 つの graph を組む。
   scan (ディレクトリ) も open (cpp/svg/node) もここを通る。
   組む処理を 2 度書かない。 */
static int build_graph(std::vector<RawTpl> &tpls, const std::string &graph_name,
                       nx_tpl_graph_t *out);

extern "C" int nx_tplcpp_scan(const char *dir, nx_tpl_graph_t *out) {
    if (!out) return -1;
    std::memset(out, 0, sizeof(*out));
    const char *dd = dir && *dir ? dir : nx_tplcpp_default_dir();
    std::string dstr = dd ? dd : "";

    std::error_code ec;
    if (!fs::is_directory(dstr, ec)) {
        /* 既定に無ければリポジトリの同梱テンプレートを見る。 */
        const char *fb[] = {"src/templates", "templates", "../src/templates"};
        bool found = false;
        for (const char *p : fb) {
            if (fs::is_directory(p, ec)) { dstr = p; found = true; break; }
        }
        if (!found) return -1;
    }
    const char *d = dstr.c_str();

    std::vector<RawTpl> tpls;
    for (const auto &ent : fs::directory_iterator(d, ec)) {
        if (ec) break;
        if (!ent.is_regular_file()) continue;
        if (ent.path().extension() != ".cpp") continue;
        std::ifstream f(ent.path());
        if (!f) continue;
        std::stringstream ss; ss << f.rdbuf();
        RawTpl t;
        if (parse_block(ss.str(), ent.path().string(), t)) tpls.push_back(t);
    }
    if (tpls.empty()) return -1;
    return build_graph(tpls, "", out);
}

/* 実際に graph を組む部分。scan と open の両方がここを通る。 */
static int build_graph(std::vector<RawTpl> &tpls, const std::string &graph_name,
                       nx_tpl_graph_t *out) {
    if (tpls.empty()) return -1;

    Learn learn = load_learning();

    std::vector<std::string> names;
    std::vector<nx_tpl_node_t> nodes;
    std::vector<std::string> merged;   /* 同名で寄せたノード */
    std::vector<std::string> graph_ids;

    for (auto &t : tpls) {
        graph_ids.push_back(t.graph.empty() ? t.id : t.graph);
        for (auto &n : t.nodes) {
            nx_tpl_node_t nn;
            std::memset(&nn, 0, sizeof(nn));
            std::snprintf(nn.id, sizeof(nn.id), "%s", n.name.c_str());
            if (!n.kind.empty()) {
                std::snprintf(nn.kind, sizeof(nn.kind), "%s", n.kind.c_str());
            } else {
                std::snprintf(nn.kind, sizeof(nn.kind), "%s%s%s",
                              n.layout.empty() ? "" : "layout",
                              n.run.empty() ? "" : (n.layout.empty() ? "cmd" : "+cmd"),
                              (n.layout.empty() && n.run.empty()) ? "step" : "");
            }
            std::snprintf(nn.target, sizeof(nn.target), "%s", t.target.c_str());
            std::snprintf(nn.label, sizeof(nn.label), "%s", n.label.c_str());
            std::snprintf(nn.run, sizeof(nn.run), "%s", n.run.c_str());
            std::snprintf(nn.element, sizeof(nn.element), "%s", n.element.c_str());
            std::snprintf(nn.action, sizeof(nn.action), "%s", n.action.c_str());
            std::snprintf(nn.file, sizeof(nn.file), "%s", n.file.c_str());
            nn.line = n.line;
            /* 同名ノードは 1 つに寄せる (部分資産が同じ persist を
               宣言していても増やさない)。 */
            if (find_node(names, t.id + "::" + n.name) >= 0 ||
                find_node_by_id(nodes, n.name.c_str()) >= 0) {
                /* 同名は寄せる (部分資産が同じ名前を宣言してよい)。
                   ただし黙って寄せると、どちらの中身が残ったか分からない。
                   寄せたものを 1 行残す。 */
                int keep = find_node_by_id(nodes, n.name.c_str());
                merged.push_back(n.name + " (" + t.id + " の " + n.label +
                                 " を捨て、" +
                                 (keep >= 0 ? std::string("先頭の ") + nodes[keep].label : "既存") +
                                 " を採用)");
                continue;
            }
            names.push_back(t.id + "::" + n.name);
            nodes.push_back(nn);
        }
    }

    std::vector<nx_tpl_edge_t> edges;
    std::vector<std::string> dangling_edges;
    std::vector<std::string> edge_branch;
    std::vector<std::vector<int>> adj(nodes.size());
    for (size_t t = 0; t < tpls.size(); t++) {
        auto &tp = tpls[t];
        for (auto &l : tp.links) {
            /* 部分資産を組み合わせるので、link の端点が同じファイルに
               無いことが普通にある。なので「ファイル内で」ではなく、
               「全体で」名前を探す。見つかった最初のノードを使う。 */
            int a = find_node_any(names, tp.id, l.a);
            int b = find_node_any(names, tp.id, l.b);
            if (a < 0 || b < 0) {
                /* 端点が無い辺は黙って捨てていた。捨てたことを数えて
                   呼び側に出せるようにする (無い資産と「読めたが欠けている」
                   資産を区別する)。 */
                dangling_edges.push_back((a < 0 ? l.a : l.b) +
                                         (a < 0 && b < 0 ? " と " + l.b : ""));
                continue;
            }
            nx_tpl_edge_t e;
            std::memset(&e, 0, sizeof(e));
            e.from = a; e.to = b;
            std::snprintf(e.kind, sizeof(e.kind), "%s", l.kind.c_str());
            const std::string branch = graph_ids[t];
            e.pruned = learn.pruned(branch + "/*") ||
                       learn.pruned(branch + "/" + l.a + "/" + l.kind) ||
                       learn.pruned(branch + "/" + l.b + "/" + l.kind);
            edges.push_back(e);
            edge_branch.push_back(branch);
            adj[a].push_back(b);
            adj[b].push_back(a);
        }
    }

    /* 順位・段・循環は nx_ring の統一した向きで求める (矢印の定義は nx_ring.hpp の arrow_of)。
       既存の 3 通りの解釈を、ここの 1 か所に集める。 */
    std::vector<int> order;
    std::vector<int> ring;
    int nring = 0;
    {
        nx_ring::Graph rg;
        const uint32_t mod = (uint32_t)nx_ring::add_module(rg);
        for (size_t i = 0; i < nodes.size(); i++) nx_ring::add_node(rg, mod, 0, 0);
        for (auto &e : edges)
            nx_ring::add_edge(rg, nx_ring::make_id(mod, (uint32_t)e.from),
                              nx_ring::make_id(mod, (uint32_t)e.to),
                              nx_ring_meta::edge_kind_of(e.kind));
        nx_ring::order(rg, order);
        nx_ring::levels(rg, ring);
        nring = nx_ring::cyclic_count(rg);
    }
    (void)adj;

    out->nodes = (nx_tpl_node_t *)std::calloc(nodes.size(), sizeof(nx_tpl_node_t));
    out->edges = (nx_tpl_edge_t *)std::calloc(edges.size(), sizeof(nx_tpl_edge_t));
    out->order = (int *)std::calloc(order.size(), sizeof(int));
    out->ring = (int *)std::calloc(ring.size(), sizeof(int));
    if (!out->nodes || !out->edges || !out->order || !out->ring) {
        nx_tplcpp_free(out);
        return -1;
    }
    std::memcpy(out->nodes, nodes.data(), nodes.size() * sizeof(nx_tpl_node_t));
    std::memcpy(out->edges, edges.data(), edges.size() * sizeof(nx_tpl_edge_t));
    std::memcpy(out->order, order.data(), order.size() * sizeof(int));
    std::memcpy(out->ring, ring.data(), ring.size() * sizeof(int));
    out->n_nodes = nodes.size();
    out->n_edges = edges.size();
    out->n_order = order.size();
    out->n_rings = nring;
    out->n_merged = merged.size();
    for (size_t i = 0; i < merged.size() && i < 8; i++)
        std::snprintf(out->merged[i], sizeof(out->merged[i]), "%s", merged[i].c_str());
    out->n_dangling = dangling_edges.size();
    for (size_t i = 0; i < dangling_edges.size() && i < 8; i++)
        std::snprintf(out->dangling[i], sizeof(out->dangling[i]), "%s",
                      dangling_edges[i].c_str());
    std::snprintf(out->graph, sizeof(out->graph), "%s",
                  !graph_name.empty() ? graph_name.c_str()
                  : (graph_ids.empty() ? "" : graph_ids[0].c_str()));
    return 0;
}


/* ------------------------------------------------------------------ */
/* 中核の入口: cpp / svg / node を auto で受ける                      */
/* ------------------------------------------------------------------ */

/* なぜ必要か:

   呼び側が「これは cpp だ」「これは svg だ」と先に判定して、
   それに合った関数を選ぶ形にすると、種類が増えるたびに呼び側が増える。
   中核では「渡されたものを読む」だけにしたい。種類の判定は中でやる。

   受けるもの:
     dir     ディレクトリ          → 中の資産を全部読む (部分資産も可)
     .cpp    資産                  → ブロックを読む
     .svg    図                    → 図からノードと矢印を拾って構成にする
     .tsv/.txt/.node               → 1 行 1 ノード/リンクとして読む
     (文字列そのもの)              → 中身を見て判定する
*/
extern "C" const char *nx_tplcpp_kind_name(nx_tpl_src_kind_t k) {
    switch (k) {
        case NX_TPL_SRC_DIR:  return "dir";
        case NX_TPL_SRC_CPP:  return "cpp";
        case NX_TPL_SRC_SVG:  return "svg";
        case NX_TPL_SRC_NODE: return "node";
        case NX_TPL_SRC_HEX:  return "hex";
        default:              return "none";
    }
}

/* 拡張子で判定する。拡張子が無い/知らないなら中身で判定する。 */
static nx_tpl_src_kind_t kind_by_ext(const std::string &s) {
    auto ends = [&](const char *e) {
        size_t n = std::strlen(e);
        return s.size() >= n && s.compare(s.size() - n, n, e) == 0;
    };
    if (ends(".cpp") || ends(".cc") || ends(".hpp")) return NX_TPL_SRC_CPP;
    if (ends(".svg")) return NX_TPL_SRC_SVG;
    if (ends(".tsv") || ends(".txt") || ends(".node")) return NX_TPL_SRC_NODE;
    if (ends(".hex")) return NX_TPL_SRC_HEX;
    return NX_TPL_SRC_NONE;
}

/* 中身で判定する。 */
static nx_tpl_src_kind_t kind_by_content(const std::string &s) {
    if (s.find("===== NX TEMPLATE =====") != std::string::npos) return NX_TPL_SRC_CPP;
    if (s.find("<svg") != std::string::npos) return NX_TPL_SRC_SVG;
    /* node 形式: "node<TAB>id<TAB>label" か "node id label" の行 */
    if (s.find("node ") != std::string::npos || s.find("node\t") != std::string::npos)
        return NX_TPL_SRC_NODE;
    if (s.find("link ") != std::string::npos || s.find("link\t") != std::string::npos)
        return NX_TPL_SRC_NODE;
    if (s.find("# function ") != std::string::npos)
        return NX_TPL_SRC_HEX;
    return NX_TPL_SRC_NONE;
}

extern "C" nx_tpl_src_kind_t nx_tplcpp_probe(const char *src) {
    if (!src || !*src) return NX_TPL_SRC_NONE;
    std::error_code ec;
    if (fs::is_directory(src, ec)) return NX_TPL_SRC_DIR;
    nx_tpl_src_kind_t k = kind_by_ext(src);
    if (k != NX_TPL_SRC_NONE) return k;
    std::ifstream f(src, std::ios::binary);
    if (f) {
        std::stringstream ss; ss << f.rdbuf();
        return kind_by_content(ss.str());
    }
    /* ファイルでもない → 中身そのものとして見る */
    return kind_by_content(src);
}

/* svg からノードと矢印を拾う。
   我々が出す svg (nx_tplcpp_svg) は円に id、線に from→to を持つので、
   それを読み戻せる。読めなければ 0 件で返す (捏造しない)。 */
static void parse_svg(const std::string &s, RawTpl &t) {
    /* <circle ... data-id="node"> と <text ...>id</text> の組を拾う。 */
    auto attr = [](const std::string &line, const char *name) -> std::string {
        std::string key = std::string(name) + "=\"";
        size_t p = line.find(key);
        if (p == std::string::npos) return "";
        p += key.size();
        size_t e = line.find('"', p);
        return e == std::string::npos ? "" : line.substr(p, e - p);
    };
    std::istringstream is(s);
    std::string ln;
    while (std::getline(is, ln)) {
        if (ln.find("<rect") != std::string::npos || ln.find("<circle") != std::string::npos) {
            std::string id = attr(ln, "data-id");
            if (id.empty()) id = attr(ln, "id");
            if (!id.empty()) {
                RawNode n; n.name = id; n.label = attr(ln, "data-label");
                n.element = attr(ln, "data-element");
                n.action = attr(ln, "data-action");
                /* kind を図に持たせないと、読み戻すたびに layout が step に化ける。 */
                n.kind = attr(ln, "data-kind");
                n.run = attr(ln, "data-run");
                t.nodes.push_back(n);
            }
        } else if (ln.find("<line") != std::string::npos) {
            std::string a = attr(ln, "data-from"), b = attr(ln, "data-to");
            std::string k = attr(ln, "data-kind");
            if (!a.empty() && !b.empty()) {
                RawLink l; l.a = a; l.b = b; l.kind = k.empty() ? "next" : k;
                t.links.push_back(l);
            }
        } else if (ln.find("data-graph") != std::string::npos) {
            std::string gname = attr(ln, "data-graph");
            if (!gname.empty()) t.graph = gname;
        }
    }
}

/* node 形式 (TSV / 空白区切り) を読む。
     node <id> [label...]
     link <from> <kind> <to>                                     */
static void parse_node_lines(const std::string &s, RawTpl &t) {
    std::istringstream is(s);
    std::string ln;
    while (std::getline(is, ln)) {
        std::string c = trim(ln);
        if (c.empty() || c[0] == '#') continue;
        std::istringstream ls(c);
        std::string kw; ls >> kw;
        if (kw == "node") {
            RawNode n;
            parse_node(c.substr(5), n);
            if (!n.name.empty()) t.nodes.push_back(n);
        } else if (kw == "link") {
            RawLink l;
            if (ls >> l.a >> l.kind >> l.b) t.links.push_back(l);
        }
    }
}

static void parse_hex(const std::string &s, RawTpl &t) {
    std::istringstream is(s);
    std::string ln, prev;
    std::set<std::string> seen;
    bool has_functions = false;
    auto add = [&](const std::string &name, const std::string &label) {
        if (name.empty() || !seen.insert(name).second) return;
        RawNode n; n.name = name; n.label = label;
        t.nodes.push_back(n);
        if (!prev.empty()) {
            RawLink l; l.a = prev; l.kind = "next"; l.b = name;
            t.links.push_back(l);
        }
        prev = name;
    };
    while (std::getline(is, ln)) {
        std::string c = trim(ln);
        if (c.empty()) continue;
        if (starts_with(c, "# function ")) {
            has_functions = true;
            std::istringstream ls(c.substr(11));
            std::string addr, name;
            ls >> addr >> name;
            std::string id = "fn_" + addr;
            for (char &ch : id) if (!std::isalnum((unsigned char)ch)) ch = '_';
            add(id, c.substr(2));
            continue;
        }
        if (c[0] == '#') continue;
        std::istringstream ls(c);
        std::string addr;
        ls >> addr;
        if (addr.size() < 4) continue;
        if (addr.back() == ':') addr.pop_back();
        bool hex = addr.rfind("0x", 0) == 0 || addr.rfind("0X", 0) == 0;
        for (char ch : addr) if (std::isxdigit((unsigned char)ch)) hex = true;
        if (!hex) continue;
        if (has_functions) continue;
        std::string id = "hex_" + addr;
        for (char &ch : id) if (!std::isalnum((unsigned char)ch)) ch = '_';
        add(id, c);
    }
}

extern "C" int nx_tplcpp_open(const char *src, nx_tpl_graph_t *out,
                              nx_tpl_src_kind_t *kind) {
    if (!out) return -1;
    if (kind) *kind = NX_TPL_SRC_NONE;
    std::memset(out, 0, sizeof(*out));
    /* src が無いときは既定の置き場所を見る。scan と同じ振る舞い。 */
    if (!src || !*src) {
        if (kind) *kind = NX_TPL_SRC_DIR;
        return nx_tplcpp_scan(NULL, out);
    }

    nx_tpl_src_kind_t k = nx_tplcpp_probe(src);
    if (kind) *kind = k;

    /* ディレクトリは既存の scan に任せる (部分資産を全部読む)。
       ただし ui.node / ui.tsv のような「1 行 1 ノード」だけの置き場は
       .cpp が無いので scan では何も拾えない。そこで両方を見る。 */
    if (k == NX_TPL_SRC_DIR) {
        std::error_code ec2;
        int rc = nx_tplcpp_scan(src, out);
        const char *cand[] = {"ui.node", "ui.tsv"};
        bool any = false;
        for (const char *cn : cand) {
            std::string fp = std::string(src) + "/" + cn;
            if (!fs::is_regular_file(fp, ec2)) continue;
            any = true;
        }
        if (!any) return rc;
        if (rc == 0) nx_tplcpp_free(out);
        std::vector<RawTpl> tpls;
        for (const char *cn : cand) {
            std::string fp = std::string(src) + "/" + cn;
            if (!fs::is_regular_file(fp, ec2)) continue;
            std::ifstream f(fp);
            if (!f) continue;
            std::stringstream ss; ss << f.rdbuf();
            RawTpl t;
            t.file = fp;
            if (std::strcmp(cn, "ui.node") == 0) parse_node_lines(ss.str(), t);
            else {
                /* ui.tsv は "kind<TAB>key<TAB>value"。node 行に組み直して渡す。 */
                std::string body;
                std::string ln;
                while (std::getline(ss, ln)) {
                    std::vector<std::string> v;
                    size_t st = 0, tb;
                    while ((tb = ln.find('\t', st)) != std::string::npos) {
                        v.push_back(ln.substr(st, tb - st));
                        st = tb + 1;
                    }
                    if (st < ln.size()) v.push_back(ln.substr(st));
                    if (v.size() >= 3) body += "node " + v[1] + " " + v[0] + " " + v[2] + "\n";
                }
                parse_node_lines(body, t);
            }
            /* link だけのファイル (ui.node に辺だけ書かれた場合) も捨てない。
               捨てると、次に読んだときに辺が消える。 */
            if (!t.nodes.empty() || !t.links.empty()) {
                if (t.id.empty()) t.id = cn;
                tpls.push_back(t);
            }
        }
        if (tpls.empty()) return -1;
        return build_graph(tpls, "", out);
    }

    std::string body;
    std::string name = src;
    std::error_code ec;
    if (fs::is_regular_file(src, ec)) {
        std::ifstream f(src, std::ios::binary);
        if (!f) return -1;
        std::stringstream ss; ss << f.rdbuf();
        body = ss.str();
    } else {
        body = src;  /* 中身そのもの */
    }

    std::vector<RawTpl> tpls;
    RawTpl t;
    t.file = name;
    if (k == NX_TPL_SRC_CPP) {
        if (!parse_block(body, name, t)) return -1;
        tpls.push_back(t);
    } else if (k == NX_TPL_SRC_SVG) {
        parse_svg(body, t);
        if (t.nodes.empty()) return -1;
        /* 図に書かれた名前を優先する。無いときだけ "svg" にする
           (毎回 "svg" にすると、同じ資産が読み戻すたびに別物になる)。 */
        if (t.id.empty()) t.id = t.graph.empty() ? "svg" : t.graph;
        tpls.push_back(t);
    } else if (k == NX_TPL_SRC_NODE) {
        parse_node_lines(body, t);
        if (t.nodes.empty()) return -1;
        if (t.id.empty()) t.id = t.graph.empty() ? "node" : t.graph;
        tpls.push_back(t);
    } else if (k == NX_TPL_SRC_HEX) {
        parse_hex(body, t);
        if (t.nodes.empty()) return -1;
        if (t.id.empty()) t.id = "hex";
        tpls.push_back(t);
    } else {
        return -1;
    }

    return build_graph(tpls, t.id, out);
}
extern "C" void nx_tplcpp_free(nx_tpl_graph_t *g) {
    if (!g) return;
    std::free(g->nodes); std::free(g->edges);
    std::free(g->order); std::free(g->ring);
    std::memset(g, 0, sizeof(*g));
}

extern "C" int nx_tplcpp_dump(const nx_tpl_graph_t *g, FILE *out) {
    if (!g || !out) return -1;
    /* 段 (深さ) と環を分けて出す。以前は段の最大値を "rings" と書いていたので、
       3 段の鎖が「環 3 個」に見えていた。 */
    /* 段の数は ring[] から求める (別に持たない)。 */
    int nst = 1;
    for (size_t i = 0; i < g->n_nodes; i++)
        if (g->ring && g->ring[i] + 1 > nst) nst = g->ring[i] + 1;
    std::fprintf(out, "graph=%s nodes=%zu edges=%zu stage=%d cycle=%d\n",
                 g->graph, g->n_nodes, g->n_edges, nst, g->n_rings);
    for (size_t i = 0; i < g->n_dangling && i < 8; i++)
        std::fprintf(out, "DANGLING\t%s\t端点が無いので捨てた\n", g->dangling[i]);
    for (size_t i = 0; i < g->n_merged && i < 8; i++)
        std::fprintf(out, "MERGED\t%s\n", g->merged[i]);
    std::fprintf(out, "order:");
    for (size_t i = 0; i < g->n_order; i++)
        std::fprintf(out, " %s", g->nodes[g->order[i]].id);
    std::fprintf(out, "\n");
    for (size_t i = 0; i < g->n_nodes; i++) {
        const nx_tpl_node_t &n = g->nodes[i];
        std::fprintf(out, "  %-18s ring=%d kind=%-8s run=%-10s element=%-12s action=%-12s %s\n",
                     n.id, g->ring ? g->ring[i] : -1, n.kind, n.run,
                     n.element[0] ? n.element : "-", n.action[0] ? n.action : "-", n.label);
    }
    for (size_t i = 0; i < g->n_edges; i++) {
        const nx_tpl_edge_t &e = g->edges[i];
        std::fprintf(out, "  %s -%s-> %s%s\n", g->nodes[e.from].id,
                     e.kind, g->nodes[e.to].id, e.pruned ? "  [pruned]" : "");
    }
    return 0;
}

/* ---------------------------------------------------------------- */
/* C++ への書き出し                                                  */
/*                                                                   */
/* グラフは「実行順 (order)」と「辺」しか持っていない。種類ごとの    */
/* 専用コードは書かない。ノードは id / kind / label / run を持ち、   */
/* 並びは order が決める。これでどんな種類でも同じ形で出せる。       */
/* ---------------------------------------------------------------- */

/* ---------------------------------------------------------------- */
/* 2 層: 「何がしたいか」と「どう操作するか」                        */
/*                                                                   */
/* 目的を手順から導くと、手順を 1 つ足すたびに目的が変わってしまう。  */
/* 逆に、目的を先に固定してから手順を組めば、手順の差し替えが         */
/* 目的を壊さない。だから intent を先に確定させ、plan はその後に組む。*/
/* ---------------------------------------------------------------- */

extern "C" nx_tpl_layer_t nx_tplcpp_layer_of(const char *id) {
    if (!id || !*id) return NX_TPL_KIND_OTHER;
    std::string s = id;
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    if (s.rfind("intent", 0) == 0 || s.rfind("goal", 0) == 0 ||
        s.rfind("want", 0) == 0 || s.rfind("目的", 0) == 0)
        return NX_TPL_KIND_INTENT;
    if (s.rfind("plan", 0) == 0 || s.rfind("step", 0) == 0 || s.rfind("手順", 0) == 0)
        return NX_TPL_KIND_PLAN;
    return NX_TPL_KIND_OTHER;
}

/* 添字 -> その層か。層は id だけで決まる (タグを別に持たない)。 */
static std::vector<int> layer_nodes(const nx_tpl_graph_t *g, nx_tpl_layer_t want) {
    std::vector<int> v;
    for (size_t i = 0; i < g->n_nodes; i++)
        if (nx_tplcpp_layer_of(g->nodes[i].id) == want) v.push_back((int)i);
    return v;
}

/* 層の中だけで、辺の向きに沿った順序を作る。循環は末尾に回す。 */
static std::vector<int> layer_order(const nx_tpl_graph_t *g, const std::vector<int> &in) {
    std::map<int, int> idx;
    for (size_t i = 0; i < in.size(); i++) idx[in[i]] = (int)i;
    std::vector<std::vector<int>> next(in.size());
    std::vector<int> indeg(in.size(), 0);
    for (size_t e = 0; e < g->n_edges; e++) {
        const nx_tpl_edge_t &ed = g->edges[e];
        if (ed.pruned) continue;
        auto a = idx.find(ed.from), b = idx.find(ed.to);
        if (a == idx.end() || b == idx.end()) continue;
        next[a->second].push_back(b->second);
        indeg[b->second]++;
    }
    std::vector<int> q, out;
    for (size_t i = 0; i < in.size(); i++) if (indeg[i] == 0) q.push_back((int)i);
    while (!q.empty()) {
        int v = q.back(); q.pop_back();
        out.push_back(in[v]);
        for (int w : next[v]) if (--indeg[w] == 0) q.push_back(w);
    }
    for (size_t i = 0; i < in.size(); i++)
        if (std::find(out.begin(), out.end(), in[i]) == out.end()) out.push_back(in[i]);
    return out;
}

extern "C" int nx_tplcpp_intent(const nx_tpl_graph_t *g, int *out_intent, size_t *n_intent,
                                int *out_plan, size_t *n_plan) {
    if (!g) return -1;
    std::vector<int> intents = layer_nodes(g, NX_TPL_KIND_INTENT);
    std::vector<int> plans = layer_nodes(g, NX_TPL_KIND_PLAN);
    std::vector<int> io = layer_order(g, intents);
    std::vector<int> po = layer_order(g, plans);
    if (n_intent) *n_intent = io.size();
    if (n_plan) *n_plan = po.size();
    if (out_intent) for (size_t i = 0; i < io.size(); i++) out_intent[i] = io[i];
    if (out_plan) for (size_t i = 0; i < po.size(); i++) out_plan[i] = po[i];
    return 0;
}

static void cpp_str(FILE *f, const char *s) {
    std::fputc('"', f);
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            if (*p == '"' || *p == '\\') std::fprintf(f, "\\%c", *p);
            else if (*p < 32) std::fputc(' ', f);
            else std::fputc(*p, f);
        }
    }
    std::fputc('"', f);
}

/* ---------------------------------------------------------------- */
/* 別アプリのミニマルな代わり: 1 ファイルを読む                      */
/* ---------------------------------------------------------------- */

static std::string lower_ext(const char *path) {
    std::string e;
    const char *dot = std::strrchr(path, '.');
    if (dot) e = dot + 1;
    for (char &c : e) c = (char)std::tolower((unsigned char)c);
    return e;
}

/* タグを落として本文だけにする (1 行 1 段落)。 */
static std::string strip_tags(const std::string &in) {
    std::string o;
    bool inTag = false;
    for (char c : in) {
        if (c == '<') { inTag = true; continue; }
        if (c == '>') { inTag = false; o.push_back(' '); continue; }
        if (inTag) continue;
        o.push_back(c);
    }
    return o;
}

static int desk_html(const std::string &body, FILE *out) {
    std::fprintf(out, "HTML\n");
    /* 見出しとリンクを拾う。取り込みの入口になる所だけ。 */
    int headings = 0, links = 0;
    size_t p = 0;
    while ((p = body.find('<', p)) != std::string::npos) {
        if (body.compare(p, 3, "<h1") == 0 || body.compare(p, 3, "<h2") == 0 ||
            body.compare(p, 3, "<h3") == 0) {
            size_t gt = body.find('>', p);
            size_t end = body.find("</h", gt == std::string::npos ? p : gt);
            if (gt != std::string::npos && end != std::string::npos) {
                std::string t = strip_tags(body.substr(gt + 1, end - gt - 1));
                /* 前後の空白を落とす */
                while (!t.empty() && t.front() == ' ') t.erase(t.begin());
                while (!t.empty() && t.back() == ' ') t.pop_back();
                if (!t.empty()) { std::fprintf(out, "HEAD\t%s\n", t.c_str()); headings++; }
            }
        } else if (body.compare(p, 2, "<a") == 0) {
            size_t href = body.find("href=\"", p);
            size_t gt = body.find('>', p);
            if (href != std::string::npos && gt != std::string::npos && href < gt) {
                size_t q = body.find('"', href + 6);
                if (q != std::string::npos) {
                    std::string u = body.substr(href + 6, q - href - 6);
                    std::fprintf(out, "LINK\t%s\n", u.c_str());
                    links++;
                }
            }
        }
        p++;
    }
    std::fprintf(out, "SUMMARY\theadings=%d\tlinks=%d\tbytes=%zu\n",
                 headings, links, body.size());
    return 0;
}

static int desk_pdf(const std::string &body, FILE *out) {
    if (body.compare(0, 5, "%PDF-") != 0) { std::fprintf(out, "PDF\tnone\n"); return -1; }
    int pages = 0;
    size_t p = 0;
    while ((p = body.find("/Type /Page", p)) != std::string::npos) { pages++; p += 10; }
    /* /Title を拾う (無ければ無いでよい) */
    std::string title;
    size_t tp = body.find("/Title");
    if (tp != std::string::npos) {
        size_t lp = body.find('(', tp);
        size_t rp = body.find(')', lp == std::string::npos ? tp : lp);
        if (lp != std::string::npos && rp != std::string::npos)
            title = body.substr(lp + 1, rp - lp - 1);
    }
    std::fprintf(out, "PDF\tversion=%s\tpages=%d\ttitle=%s\n",
                 body.substr(5, 3).c_str(), pages, title.empty() ? "-" : title.c_str());
    return 0;
}

static int desk_score(const std::string &body, FILE *out) {
    /* mscz は zip。先頭が PK なら目次だけ出す。 */
    if (body.size() > 2 && body[0] == 'P' && body[1] == 'K') {
        std::fprintf(out, "SCORE\tzip=1\tbytes=%zu\n", body.size());
        size_t p = 0;
        int n = 0;
        while ((p = body.find(".mscx", p)) != std::string::npos && n < 32) {
            size_t st = p;
            while (st > 0 && body[st - 1] != '\0' && body[st - 1] >= 32) st--;
            std::fprintf(out, "ENTRY\t%s\n", body.substr(st, p + 5 - st).c_str());
            p += 5;
            n++;
        }
        return 0;
    }
    std::fprintf(out, "SCORE\txml=1\tbytes=%zu\n", body.size());
    /* 楽器とテンポくらいは拾う (分析の入口) */
    const char *keys[] = {"<metatag name=\"tempo\">", "<metatag name=\"workTitle\">",
                          "<Instrument", "<Staff id="};
    for (const char *k : keys) {
        size_t p = body.find(k);
        if (p != std::string::npos)
            std::fprintf(out, "FOUND\t%s\n", k);
    }
    return 0;
}

extern "C" int nx_desk_open(const char *path, FILE *out) {
    if (!path || !out) return -1;
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::fprintf(out, "desk-open: cannot read: %s\n", path); return -1; }
    std::stringstream ss; ss << f.rdbuf();
    std::string body = ss.str();
    std::string ext = lower_ext(path);

    if (ext == "html" || ext == "htm") return desk_html(body, out);
    if (ext == "pdf") return desk_pdf(body, out);
    if (ext == "mscz" || ext == "mscx" || ext == "musicxml" || ext == "mxl")
        return desk_score(body, out);
    if (ext == "mp3" || ext == "wav" || ext == "m4a" || ext == "aac" ||
        ext == "flac" || ext == "aiff") {
        std::fprintf(out, "AUDIO\tbytes=%zu\n", body.size());
        return 0;
    }
    std::fprintf(out, "TEXT\tbytes=%zu\n", body.size());
    return 1;
}

/* ---------------------------------------------------------------- */
/* バイブコーディング: 状態は持たず、都度チェック関数を呼ぶ          */
/*                                                                   */
/* struct State を作らない。条件は引数。確かめたいときに ok_*() を     */
/* 呼ぶ。手順が通らないときは、並びやまとめ方を変えて実際に試す。    */
/* オーバーヘッドが残る並びは「アルゴリズムが間違っている」として    */
/* 捨て、別の並びを試す。全部だめならその旨を出す (黙って合格にしない)。*/
/* ---------------------------------------------------------------- */

static void vibe_kv(const std::string &in, std::map<std::string, std::string> &out) {
    /* "k=v" を ',' で並べたもの。ただし "k v" (空白区切り) も受ける。
       以前は '=' が無い語を黙って捨てていたので、"closed=false" を
       空白で切った残りが "=false" になり、key が "closed=false"、
       value が空という形で登録されていた (表示が "closed=false=" になる)。 */
    std::istringstream is(in);
    std::string cur;
    while (std::getline(is, cur, ',')) {
        size_t eq = cur.find('=');
        if (eq == std::string::npos) continue;
        std::string k = cur.substr(0, eq), v = cur.substr(eq + 1);
        auto trim = [](std::string &x) {
            while (!x.empty() && (x.front() == ' ' || x.front() == '\t')) x.erase(x.begin());
            while (!x.empty() && (x.back() == ' ' || x.back() == '\t')) x.pop_back();
        };
        trim(k);
        trim(v);
        if (!k.empty()) out[k] = v;
    }
}

/* ok_<名前>() の名前を作る。 */
static std::string vibe_check_name(const std::string &key) {
    std::string o = "ok_";
    for (char c : key) o.push_back(std::isalnum((unsigned char)c) ? c : '_');
    return o;
}

/* 手順の分析は、この 1 クラスだけが持つ。
   どの並びを採るか、どこが無駄か、二度手間かは、全部ここで決める。
   呼ぶ側 (nx_vibe_code) は結果を受け取って書き出すだけにする。 */

class NxVibePlan {
public:
    struct Op {
        std::string name;
        std::map<std::string, std::string> makes;
        std::string writes;   /* この手順が書くファイル (空 = ファイルを書かない) */
        /* 実際にやること (C++ 本体)。"do:" で渡す。
           これが空だと生成物に中身が残らず、要件が消える。 */
        std::string body;
    };

    /* 分析の結果。 */
    struct Try {
        std::vector<std::string> order;
        std::vector<std::string> checks;   /* 呼ぶ ok_*() の順 */
        std::vector<std::string> waste;    /* 無駄になった手順 */
        int missing = 0;
        bool orderDependent = false;   /* 満たすのに並びの順が要る (対称な並びは 1 回で走る) */
        /* 間引いた手順と理由。二重処理は「消した」ではなく「消した理由」を出す。
           ここが空でないのに無駄=0 と表示していたのが、判断が見えなかった原因。 */
        std::vector<std::pair<std::string, std::string>> dropped;
        /* 比べた候補数と、候補を作れた手順の数。リストの大きさの判断材料。 */
        size_t tried = 0, considered = 0, skipped = 0;
        bool clean() const { return missing == 0 && waste.empty() && dropped.empty(); }
    };

    NxVibePlan(std::map<std::string, std::string> state,
               std::vector<Op> ops,
               std::map<std::string, std::string> goal,
               std::set<std::string> writable = {},
               std::vector<std::string> flow = {})
        : state_(std::move(state)), ops_(std::move(ops)), goal_(std::move(goal)),
          writable_(std::move(writable)), flow_(std::move(flow)) {}

    /* 変更してよい範囲の外を書く手順は、そもそも動かせない。 */
    bool allowed(const Op &op) const {
        if (writable_.empty()) return true;         /* 範囲を渡していない = 制限なし */
        if (op.writes.empty()) return true;         /* ファイルを書かない手順は常に可 */
        /* "名前 パス" でも "パス" だけでも受ける。部分一致で判定する。 */
        for (const std::string &w : writable_) {
            if (w == op.writes) return true;
            if (w.find(op.writes) != std::string::npos) return true;
            if (op.writes.find(w) != std::string::npos) return true;
        }
        return false;
    }

    /* 1 つの並びを実際に走らせる。オーバーヘッドは
       「その手順が書く状態が既に真」だけでなく、
       「他の手順のせいで既に真になっている」も数える。
       これで a→b と b‖c の関係から a→c の二度手間まで拾える。 */
    Try run(const std::vector<std::string> &order) const {
        Try r;
        r.order = order;
        std::map<std::string, std::string> cur = state_;
        std::set<std::string> seen;

        if (satisfied(cur)) {
            /* 0 手順で成立する。ただし「手順が要らない」と「手順を見なかった」は
               別物なので、渡された手順を全部 DROP として並べる。
               以前はここで黙って返り、出力は空、表示は 無駄=0 だった。 */
            for (const std::string &nm : order)
                r.dropped.push_back({nm, "目的は初めから満たされている (この手順は不要)"});
            return r;
        }

        for (const std::string &nm : order) {
            const Op *op = find(nm);
            if (!op) continue;
            if (satisfied(cur)) {
                r.waste.push_back(nm);
                r.dropped.push_back({nm, "目的は既に満たされている (この手順より前で届く)"});
                continue;
            }

            bool useful = false;
            for (const auto &kv : op->makes) {
                /* 「既に真」かどうかだけでは足りない。
                   この手順を抜いたら目的に届くかを、置き換えて確かめる。
                   (= 他の手順が埋めてくれるなら、この手順は無駄) */
                if (!cur.count(kv.first) || cur[kv.first] != kv.second) {
                    cur[kv.first] = kv.second;
                    useful = true;
                    std::string key = kv.first + "=" + kv.second;
                    if (seen.insert(key).second) r.checks.push_back(vibe_check_name(kv.first));
                }
            }
            if (!useful) {
                r.waste.push_back(nm);
                r.dropped.push_back({nm, "書く値が他と同じ (二重処理)"});
            }
        }
        for (const auto &kv : goal_) {
            auto it = cur.find(kv.first);
            if (it == cur.end() || it->second != kv.second) r.missing++;
        }
        return r;
    }

    /* 手順の集合から、無駄の無い最短の並びを選ぶ。
       オーバーヘッドが残る並びしか無ければ、短く届くものを妥協案にする。 */
    bool best(std::vector<std::string> &outOrder, Try &outTry, int &outWaste) const {
        bool orderDependent = false;
        bool found = best(outOrder, outTry, outWaste, orderDependent);
        outTry.orderDependent = orderDependent;
        return found;
    }

    bool best(std::vector<std::string> &outOrder, Try &outTry, int &outWaste,
              bool &outOrderDependent) const {
        outOrderDependent = false;   /* フローは順序で届く。下の総当たりだけが中身を見る */
        /* フローが引数で渡されているなら、その順番に従う (こちらの推測を挟まない)。 */
        if (!flow_.empty()) {
            Try t = run(flow_);
            outOrder = flow_;
            outTry = t;
            outWaste = (int)t.waste.size();
            return t.missing == 0;
        }
        bool found = false;
        /* 候補の上限。16 を超えると黙って切り捨てていたため、
           200 個渡すと 1 個の並びしか比べずに「手順=1」で終わっていた。
           切り捨てるなら、切り捨てたことを数えて出す (判断の材料)。 */
        size_t cap = ops_.size() > 16 ? 16 : ops_.size();
        size_t tried = 0;
        size_t droppedBySize = ops_.size() - cap;
        /* 上限を超えた分も、単独では試す。全部捨てると 200 個が 1 個になる。 */
        for (unsigned long mask = 1; mask < (1UL << cap); mask++) {
            std::vector<Op> set;
            for (size_t i = 0; i < cap; i++)
                if ((mask & (1UL << i)) && allowed(ops_[i])) set.push_back(ops_[i]);
            std::vector<std::vector<std::string>> perms;
            permute(set, perms);
            for (const std::vector<std::string> &ord : perms) {
                /* 並びを反対にして走らせ (対称な並びは 1 回で済む)、届くかが
                   順序に依るかを見る。依る場合は生成側は最初の手順しか呼べない。 */
                std::vector<std::string> rev(ord.rbegin(), ord.rend());
                Try back = run(rev);
                Try t = run(ord);
                t.orderDependent = back.missing != 0;
                t.tried = ++tried;
                t.considered = cap;
                t.skipped = droppedBySize;
                if (t.missing) continue;
                if (!found || better(t, outTry)) {
                    found = true;
                    outOrder = ord;
                    outTry = t;
                    outWaste = (int)t.waste.size();
                    outOrderDependent = t.orderDependent;
                }
            }
        }
        /* 上限の外にあった手順は、単独で届くかだけ確かめる。
           届くなら候補に加える (捨てない)。 */
        for (size_t i = cap; i < ops_.size(); i++) {
            if (!allowed(ops_[i])) continue;
            std::vector<std::string> ord{ops_[i].name};
            Try t = run(ord);
            t.tried = ++tried;
            t.considered = ops_.size();
            if (t.missing) continue;
            if (!found || better(t, outTry)) {
                found = true;
                outOrder = ord;
                outTry = t;
                outWaste = (int)t.waste.size();
            }
        }
        outTry.tried = tried;
        outTry.considered = ops_.size();
        outTry.skipped = droppedBySize;
        return found;
    }

private:
    std::map<std::string, std::string> state_;
    std::vector<Op> ops_;
    std::map<std::string, std::string> goal_;
    std::set<std::string> writable_;
    std::vector<std::string> flow_;

    const Op *find(const std::string &nm) const {
        for (const Op &o : ops_) if (o.name == nm) return &o;
        return nullptr;
    }

    bool satisfied(const std::map<std::string, std::string> &cur) const {
        for (const auto &kv : goal_) {
            auto it = cur.find(kv.first);
            if (it == cur.end() || it->second != kv.second) return false;
        }
        return true;
    }

    /* 無駄が少ない方を優先し、同じなら短い方。 */
    static bool better(const Try &a, const Try &b) {
        if (a.waste.size() != b.waste.size()) return a.waste.size() < b.waste.size();
        return a.order.size() < b.order.size();
    }

    static void permute(std::vector<Op> &ops, std::vector<std::vector<std::string>> &out) {
        static int cap = 720;
        if ((int)out.size() >= cap) return;
        if (ops.size() > 6) {
            std::vector<std::string> o;
            for (const Op &op : ops) o.push_back(op.name);
            out.push_back(o);
            return;
        }
        std::sort(ops.begin(), ops.end(),
                  [](const Op &l, const Op &r) { return l.name < r.name; });
        do {
            std::vector<std::string> o;
            for (const Op &op : ops) o.push_back(op.name);
            out.push_back(o);
            if ((int)out.size() >= cap) break;
        } while (std::next_permutation(ops.begin(), ops.end(),
                  [](const Op &l, const Op &r) { return l.name < r.name; }));
    }
};

/* ---- vibe の手順探索 --------------------------------------------
 * 状態のキー = 値 を 1 つの「節点」とし、手順を当てた後の状態へ辺を張る。
 * 幅優先で広げ、目的の全キーに届いた最初の並びを返す。
 *
 * 以前は最大 16 件の部分集合を順列で総当たりしていた。手順が 17 件以上あると
 * 探索そのものが行われず「どの目的にも届かない」で終わり、何を試したのかも
 * 出なかった。状態の同一性でまとめれば、手順が増えても探索は広がらない。 */
static bool vibe_goal_met(const std::map<std::string, std::string> &s,
                          const std::map<std::string, std::string> &g) {
    for (const auto &kv : g) {
        auto it = s.find(kv.first);
        if (it == s.end() || it->second != kv.second) return false;
    }
    return true;
}

static std::string vibe_state_key(const std::map<std::string, std::string> &s) {
    std::string k;
    for (const auto &kv : s) {
        k += kv.first;
        k.push_back('=');
        k += kv.second;
        k.push_back(';');
    }
    return k;
}

/* 手順を 1 つ当てる。状態の対応は残し (手順が書くキーだけ上書き)、
 * 変化が 1 つも無ければ false を返す (同じ節点に留まる辺は張らない)。 */
static bool vibe_apply(const std::map<std::string, std::string> &from,
                       const NxVibePlan::Op &op,
                       std::map<std::string, std::string> &to) {
    to = from;
    bool changed = false;
    for (const auto &kv : op.makes) {
        auto it = to.find(kv.first);
        if (it == to.end() || it->second != kv.second) {
            to[kv.first] = kv.second;
            changed = true;
        }
    }
    return changed;
}
typedef struct {
    std::vector<std::string> order;   /* ここまでの手順名 */
    std::set<std::string> waste;      /* 既に真の値を書いた手順 */
} VibePath;

/* 幅優先。届いたら true と並び (out_order / out_waste) を返す。
 * 届かなければ false。out_reach に、到達できた最大の一致数を入れる。 */
static bool vibe_solve(const std::map<std::string, std::string> &state,
                       const std::vector<NxVibePlan::Op> &ops,
                       const std::map<std::string, std::string> &goal,
                       std::vector<std::string> &out_order,
                       std::set<std::string> &out_waste,
                       int &out_reach, size_t &out_tried) {
    out_reach = 0;
    out_tried = 0;
    std::vector<std::map<std::string, std::string>> queue{state};
    std::vector<VibePath> paths(1);
    std::set<std::string> seen{vibe_state_key(state)};

    auto reach_of = [&](const std::map<std::string, std::string> &s) {
        int r = 0;
        for (const auto &kv : goal) {
            auto it = s.find(kv.first);
            if (it != s.end() && it->second == kv.second) r++;
        }
        return r;
    };

    for (size_t head = 0; head < queue.size(); head++) {
        const std::map<std::string, std::string> cur = queue[head];
        const VibePath cp = paths[head];
        if (vibe_goal_met(cur, goal)) {
            out_order = cp.order;
            out_waste = cp.waste;
            out_reach = (int)goal.size();
            return true;
        }
        int r = reach_of(cur);
        if (r > out_reach) out_reach = r;
        for (const NxVibePlan::Op &op : ops) {
            std::map<std::string, std::string> nxt;
            if (!vibe_apply(cur, op, nxt)) continue;
            std::string k = vibe_state_key(nxt);
            if (!seen.insert(k).second) continue;
            /* 既に真の値を書いていた手順は無駄として数える。 */
            VibePath np = cp;
            for (const auto &kv : op.makes) {
                auto it = cur.find(kv.first);
                if (it != cur.end() && it->second == kv.second) { np.waste.insert(op.name); break; }
            }
            np.order.push_back(op.name);
            out_tried++;
            queue.push_back(nxt);
            paths.push_back(np);
        }
    }
    return false;
}

#include "nx_remind.hpp"

/* the1: いまのワークフロー。best() の総当たり → 届かなければ vibe_solve()。
   ここは中身を変えない。切り替えは、この関数の外で行う。 */
static int nx_vibe_code_impl(const nx_vibe_t *v, FILE *out,
                             the2_presenter::Screen *screen_out) {
    if (!v || !out) return -1;
    std::string spec = v->spec ? v->spec : "";
    std::string ns = (v->ns && *v->ns) ? v->ns : "nx_vibe";
    int allowAuto = v->allow_auto;

    std::map<std::string, std::string> state;
    std::vector<std::pair<std::string, std::map<std::string, std::string>>> goals;
    std::vector<NxVibePlan::Op> ops;
    std::vector<std::pair<std::string, std::string>> files;

    /* remind: 保存した原理を読み、この状況の要件に膨らませる。
       原理は ~/.neodax/reminders.tsv に置く。spec には
         remind <名前> k=v,...
       と書き、k=v で原理の「状況ごとに変わる所」を差し替える。
       原理を持たないと、毎回ゼロから同じことを考えることになる。 */
    std::string remind_src = spec;
    {
        std::istringstream rs(spec);
        std::string rl;
        while (std::getline(rs, rl)) {
            while (!rl.empty() && (rl.back() == ' ' || rl.back() == '\r')) rl.pop_back();
            if (rl.empty() || rl[0] == '#') continue;
            size_t sp = rl.find(' ');
            if (sp == std::string::npos) continue;
            if (rl.substr(0, sp) != "remind") continue;
            std::string rrest = rl.substr(sp + 1);
            while (!rrest.empty() && rrest.front() == ' ') rrest.erase(rrest.begin());
            size_t sp2 = rrest.find(' ');
            std::string nm = sp2 == std::string::npos ? rrest : rrest.substr(0, sp2);
            std::string over = sp2 == std::string::npos ? "" : rrest.substr(sp2 + 1);
            std::string exp = nx_remind_expand(nm.c_str(), over.c_str(), out);
            if (!exp.empty()) remind_src += "\n" + exp;
        }
    }
    std::istringstream is(remind_src);
    std::string line;
    while (std::getline(is, line)) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        size_t sp = line.find(' ');
        std::string head = sp == std::string::npos ? line : line.substr(0, sp);
        std::string rest = sp == std::string::npos ? "" : line.substr(sp + 1);
        while (!rest.empty() && rest.front() == ' ') rest.erase(rest.begin());
        if (head == "remind") {
            continue;   /* 展開済み。二重に読まない */
        }
        /* 本体の継続行。'|' で始まる行は、直前の step の本体に足す。
           1 行の do: に収まない本体 (複数文・複数関数) を spec に書けるようにする。
           注意: この文法は the1 だけが解釈する。the2 の読み取りは触っていない。 */
        if (!line.empty() && line[0] == '|' && !ops.empty()) {
            ops.back().body += line.substr(1);
            ops.back().body += "\n";
            continue;
        }
        if (head == "state") {
            /* "state k=v" も "state k v" も受ける。'=' があればそれで切り、
               無ければ空白で切る。以前は "k=v" を丸ごと key にしていたので
               表示が "closed=false=" になっていた。 */
            size_t eq = rest.find('=');
            size_t s2 = rest.find(' ');
            if (eq != std::string::npos && (s2 == std::string::npos || eq < s2))
                state[rest.substr(0, eq)] = rest.substr(eq + 1);
            else if (s2 == std::string::npos) state[rest] = "";
            else state[rest.substr(0, s2)] = rest.substr(s2 + 1);
        } else if (head == "goal") {
            /* goal <名前> <k=v,…>
               `goal A …` を 2 行書いても、名前が違えばどの目的にも触らない。
               名前が A / A2 で終わっていたら 1 つの目的としてまとめる。
               以前は別々の目的になっていたので、届かない目的が並び、
               選ばれた目的のキーしか生成物に入らなかった。 */
            size_t s2 = rest.find(' ');
            std::string nm = s2 == std::string::npos ? rest : rest.substr(0, s2);
            std::map<std::string, std::string> g;
            if (s2 != std::string::npos) vibe_kv(rest.substr(s2 + 1), g);
            /* '=' は半角のみ。全角 '＝' を書くと key が見出しごと 1 語になり、
               状態は更新されるが目的の key とは一致しない (永久に届かない)。 */
            size_t gk = goals.size();
            if (getenv("NEODAX_VIBE_DEBUG"))
                std::fprintf(out, "GOALNAME\t%s\t記事数=%zu\n", nm.c_str(), goals.size());
            if (gk == goals.size()) {
                goals.push_back({nm, g});
            } else {
                for (const auto &kv : g) goals[gk].second[kv.first] = kv.second;
            }
        } else if (head == "step") {
            /* step <名前> <k=v,…> [> <書き先>] */
            size_t s2 = rest.find(' ');
            NxVibePlan::Op op;
            op.name = s2 == std::string::npos ? rest : rest.substr(0, s2);
            std::string body2 = s2 == std::string::npos ? "" : rest.substr(s2 + 1);
            /* 区切りは「 > 」と「 do: 」の 2 つ。どちらが先でも成り立つよう、
               位置で並べて先頭の区切りから切り出す。
               以前は do: を先に取って行末まで飲み込んでいたので、
               "do: A(); > k=1" の > k=1 が本体に混ざり、書き先も失われていた。 */
            size_t gt = body2.find('>');
            size_t dop = body2.find("do:");
            if (dop != std::string::npos && gt != std::string::npos && dop < gt) {
                op.body = body2.substr(dop + 3);
                while (!op.body.empty() && op.body.front() == ' ') op.body.erase(op.body.begin());
                size_t g2 = op.body.find('>');
                if (g2 != std::string::npos) {
                    op.writes = op.body.substr(g2 + 1);
                    while (!op.writes.empty() && op.writes.front() == ' ') op.writes.erase(op.writes.begin());
                    op.body = op.body.substr(0, g2);
                }
                while (!op.body.empty() && op.body.back() == ' ') op.body.pop_back();
                body2 = body2.substr(0, dop);
            } else if (dop != std::string::npos) {
                op.body = body2.substr(dop + 3);
                while (!op.body.empty() && op.body.front() == ' ') op.body.erase(op.body.begin());
                body2 = body2.substr(0, dop);
                size_t g2 = op.body.find('>');
                if (g2 != std::string::npos) {
                    op.writes = op.body.substr(g2 + 1);
                    while (!op.writes.empty() && op.writes.front() == ' ') op.writes.erase(op.writes.begin());
                    op.body = op.body.substr(0, g2);
                    while (!op.body.empty() && op.body.back() == ' ') op.body.pop_back();
                }
            } else if (gt != std::string::npos) {
                op.writes = body2.substr(gt + 1);
                while (!op.writes.empty() && op.writes.front() == ' ') op.writes.erase(op.writes.begin());
                body2 = body2.substr(0, gt);
            }
            vibe_kv(body2, op.makes);
            ops.push_back(op);
        } else if (head == "file") {
            size_t s2 = rest.find(' ');
            if (s2 != std::string::npos) files.push_back({rest.substr(0, s2), rest.substr(s2 + 1)});
        } else if (head == "opt" && rest == "allow-auto") {
            allowAuto = 1;
        }
    }
    /* 状態の変化を引数で受け取る (spec の state より優先)。 */
    for (size_t i = 0; v->state_pairs && i < v->n_state_pairs; i++) {
        std::string kv = v->state_pairs[i] ? v->state_pairs[i] : "";
        vibe_kv(kv, state);
    }
    /* 変更してよいファイルの範囲。 */
    std::set<std::string> writable;
    for (size_t i = 0; v->writable && i < v->n_writable; i++) {
        std::string w = v->writable[i] ? v->writable[i] : "";
        if (!w.empty()) writable.insert(w);
    }
    if (screen_out) {
        the2_presenter::Model model;
        model.title = "the1 解析";
        model.selected_strategy = "the1";
        for (const NxVibePlan::Op &op : ops) {
            the2_presenter::Node item;
            item.id = op.name;
            item.label = op.name;
            item.area = the2_presenter::Area::model;
            model.nodes.push_back(item);
        }
        *screen_out = the2_presenter::present(model);
    }
    /* 状態が引数で渡されていないなら、フロー/手順の前提から読み取る。
       手順が一度も作らないキーは「初めから goal と同じ」とみなす
       (触らないものを未達にすると、永遠に届かない)。
       「どこから読んでいるか」を必ず出す。 */
    int stateGiven = !state.empty();
    if (!stateGiven) {
        std::set<std::string> madeKeys;
        for (const NxVibePlan::Op &op : ops)
            for (const auto &kv : op.makes) madeKeys.insert(kv.first);
        for (const auto &g : goals) {
            std::fprintf(out, "READ\t%s\t", g.first.c_str());
            for (const auto &kv : g.second) {
                bool made = madeKeys.count(kv.first) != 0;
                if (!made) state[kv.first] = kv.second;
                std::fprintf(out, "%s=%s%s ", kv.first.c_str(), kv.second.c_str(),
                             made ? "(手順で作る)" : "(初めから同じ)");
            }
            std::fprintf(out, "\n");
        }
        std::fprintf(out, "STATE\t省略\t上のように読んだ\n");
    } else {
        std::fprintf(out, "STATE\t引数\t");
        for (const auto &kv : state)
            std::fprintf(out, "%s=%s ", kv.first.c_str(), kv.second.c_str());
        std::fprintf(out, "\n");
    }

    /* フローの順番を引数で受け取る。渡されたら並べ替えない。 */
    std::vector<std::string> flow;
    if (v->flow && *v->flow) {
        std::istringstream fs2(v->flow);
        std::string w;
        while (fs2 >> w) flow.push_back(w);
    }

    if (goals.empty() || ops.empty()) {
        std::fprintf(out, "vibe: goal と step が必要です\n");
        return 1;
    }
    std::fprintf(out, "CHEAT\t%s\n", allowAuto ? "可" : "不可");
    {
        NxVibePlan probe(state, ops, goals[0].second, writable, flow);
        for (const NxVibePlan::Op &op : ops)
            if (!probe.allowed(op))
                std::fprintf(out, "OUTSIDE\t%s\t%s は変更できない\n",
                             op.name.c_str(), op.writes.c_str());
    }
    if (!flow.empty()) {
        std::fprintf(out, "FLOW\t");
        for (size_t i = 0; i < flow.size(); i++)
            std::fprintf(out, "%s%s", i ? " " : "", flow[i].c_str());
        std::fprintf(out, "\t引数の順番を固定\n");
    }

    /* 目的ごとに、クラスに分析させる。 */
    std::vector<NxVibePlan::Try> tries;
    std::vector<std::string> goalNames;
    for (size_t gi = 0; gi < goals.size(); gi++) {
        {
            std::fprintf(out, "GOALDUMP\t%s\t", goals[gi].first.c_str());
            for (const auto &kv : goals[gi].second)
                std::fprintf(out, "%s=%s ", kv.first.c_str(), kv.second.c_str());
            std::fprintf(out, "\n");
        }
        if (getenv("NEODAX_VIBE_DEBUG")) {
            for (const NxVibePlan::Op &o : ops) {
                std::fprintf(out, "OPDUMP\t%s\t", o.name.c_str());
                for (const auto &kv : o.makes)
                    std::fprintf(out, "%s=%s ", kv.first.c_str(), kv.second.c_str());
                std::fprintf(out, "\n");
            }
        }
        NxVibePlan plan(state, ops, goals[gi].second, writable, flow);
        std::vector<std::string> ord;
        NxVibePlan::Try t;
        int waste = 0;
        bool ok = plan.best(ord, t, waste);
        if (!ok) {
            /* 総当たりで届かないときは、状態を頂点にした幅優先でも試す。
               手順が多いと総当たりは途中で候補を切るので、届く並びを
               見落とすことがあった。どちらも届かなければ NG を出す。 */
            int reach = 0;
            size_t tried = 0;
            std::set<std::string> wasteSet;
            bool bfsOk = vibe_solve(state, ops, goals[gi].second, ord, wasteSet, reach, tried);
            if (bfsOk && getenv("NEODAX_VIBE_DEBUG"))
                std::fprintf(out, "BFS\t%s\t並び=%zu\n", goals[gi].first.c_str(), ord.size());
            std::fprintf(out, "SEARCH\t%s\t手順=%zu\t辺=%zu\t到達=%d/%zu\n",
                         goals[gi].first.c_str(), ops.size(), tried, reach, goals[gi].second.size());
            if (bfsOk) {
                t.order = ord;
                t.waste.assign(wasteSet.begin(), wasteSet.end());
                t.tried = tried;
                t.considered = ops.size();
                t.skipped = 0;
                for (const std::string &nm : ord) {
                    const NxVibePlan::Op *op = nullptr;
                    for (const NxVibePlan::Op &o : ops) if (o.name == nm) { op = &o; break; }
                    if (!op) continue;
                    for (const auto &kv : op->makes) {
                        std::string key = kv.first + "=" + kv.second;
                        if (std::find(t.checks.begin(), t.checks.end(), vibe_check_name(kv.first)) == t.checks.end())
                            t.checks.push_back(vibe_check_name(kv.first));
                    }
                }
                ok = true;
            }
        }
        if (ok) {
            std::fprintf(out, "TRY\t%s\t%s\t手順=%zu\t無駄=%d\n",
                         goals[gi].first.c_str(),
                         t.clean() ? "無駄なしで届く" : "届くが無駄あり",
                         t.order.size(), waste);
            /* 並びの順が要るなら、生成物は最初の手順しか呼べない。
               「届く」と言ったまま 1 手順だけの生成物を出すのは嘘になる。 */
            if (t.orderDependent && t.order.size() > 1)
                std::fprintf(out, "ORDER\t%s\t並びの順が要る (生成物は最初の手順だけ呼ぶ)\n",
                             goals[gi].first.c_str());
            tries.push_back(t);
            goalNames.push_back(goals[gi].first);
        } else {
            std::fprintf(out, "TRY\t%s\t届かない\n", goals[gi].first.c_str());
        }
    }
    if (tries.empty()) {
        std::fprintf(out, "VERDICT\tNG\tどの目的にも届かない\n");
        return 1;
    }

    /* 無駄の少ない目的を採る。同じなら短い方。 */
    size_t best = 0;
    for (size_t i = 1; i < tries.size(); i++) {
        if (tries[i].waste.size() < tries[best].waste.size() ||
            (tries[i].waste.size() == tries[best].waste.size() &&
             tries[i].order.size() < tries[best].order.size()))
            best = i;
    }
    const NxVibePlan::Try &chosen = tries[best];
    size_t best0 = 0;
    for (size_t i = 0, k = 0; i < goals.size(); i++) {
        if (tries.size() > k && goalNames[k] == goals[i].first) { best0 = i; break; }
    }
    std::fprintf(out, "PICK\t%s\t手順=%zu\t無駄=%zu\n", goalNames[best].c_str(),
                 chosen.order.size(), chosen.waste.size());
    for (const std::string &w : chosen.waste)
        std::fprintf(out, "WASTE\t%s\t他の手順で埋まる\n", w.c_str());
    /* 二重処理: 間引いた手順を、消した理由つきで 1 行ずつ出す。 */
    for (const auto &d : chosen.dropped)
        std::fprintf(out, "DROP\t%s\t%s\n", d.first.c_str(), d.second.c_str());
    /* リストの大きさ: 候補が何個あったか、そのうち何個を比べたか。 */
    std::fprintf(out, "SIZE\t手順=%zu\t比較=%zu\t上限超え=%zu\n",
                 chosen.considered, chosen.tried, chosen.skipped);
    if (chosen.skipped)
        std::fprintf(out, "SIZE\t上限 16 組を超えた %zu 件は単独で試した\n", chosen.skipped);
    /* ファイル: 生成物がどの範囲に書くか。範囲が空なら「渡されていない」。 */
    if (writable.empty())
        std::fprintf(out, "FILE\t指定なし\tどのファイルに書くか決まっていない\n");
    else
        for (const std::string &w : writable)
            std::fprintf(out, "FILE\t%s\t書き込み範囲 (この中だけ書く)\n", w.c_str());

    for (const auto &fc : files) {
        std::error_code ec;
        std::fprintf(out, "INPUT\t%s\t%s\t%s\n", fc.first.c_str(),
                     fs::exists(fc.second, ec) ? "あり" : "なし", fc.second.c_str());
    }

    /* 手順の並びを既存の検算に渡す */
    if (chosen.order.size() >= 2) {
        std::string ex, body;
        for (size_t i = 0; i < chosen.order.size(); i++) {
            if (i) ex += " -> ";
            ex += chosen.order[i];
            body += "node " + chosen.order[i] + " step " + chosen.order[i] + "\n";
            if (i + 1 < chosen.order.size())
                body += "link " + chosen.order[i] + " next " + chosen.order[i + 1] + "\n";
        }
        nx_tpl_graph_t g;
        std::memset(&g, 0, sizeof(g));
        if (nx_tplcpp_open(body.c_str(), &g, NULL) == 0) {
            nx_tplcpp_verify(&g, ex.c_str(), out);
            nx_tplcpp_free(&g);
        }
    }

    FILE *f = out;
    bool opened = false;
    if (v->out && *v->out) {
        f = std::fopen(v->out, "wb");
        if (!f) { std::fprintf(out, "vibe: cannot write: %s\n", v->out); return -1; }
        opened = true;
    }
    std::fprintf(f, "// generated by neodax vibe — 状態は持たず、チェックを都度呼ぶ\n");
    std::fprintf(f, "// ===== NX TEMPLATE =====\n// id: vibe.%s\n// kind: generated\n"
                    "// ===== /NX TEMPLATE =====\n\n", ns.c_str());
    std::fprintf(f, "namespace %s {\n\n", ns.c_str());
    /* 要件が「値が等しいか」を求めるなら、比べる道具も生成物に要る。
       以前は nx_same(...) を呼ぶだけで、定義をどこにも書いていなかった。
       ないなら作る。ここで 1 度だけ出せば、ok_*() は何個でも使える。
       状態を持たない: 引数 2 つをその場で比べるだけ。NULL は空として扱う
       (nx_check_*() がまだ値を返していない状況を、偽ではなく「違う」と数える)。 */
    std::fprintf(f, "// 値の比較: 中身で比べる ('==' はポインタ比較になり、"
                    "同じ内容でも一致しない)\n");
    std::fprintf(f, "static bool nx_same(const char *a, const char *b) {\n");
    std::fprintf(f, "    if (!a) a = \"\";\n");
    std::fprintf(f, "    if (!b) b = \"\";\n");
    std::fprintf(f, "    return std::strcmp(a, b) == 0;\n");
    std::fprintf(f, "}\n\n");
    std::fprintf(f, "// 目的: %s\n", goalNames[best].c_str());
    std::set<std::string> checks(chosen.checks.begin(), chosen.checks.end());
    for (const std::string &c : checks) std::fprintf(f, "static bool %s();\n", c.c_str());

    /* ok_*() が読む nx_check_*() も、無ければ作る。
       以前は名前を呼ぶだけで、宣言も定義もどこにも無かった
       (生成物は初回で use of undeclared identifier で止まっていた)。
       状態を持たず、呼ばれた時点の値を返す口だけをここで用意する。
       実際の読み取りは、後からこの 1 か所を差し替えて教える。
       戻り値が NULL のときは空文字として扱う (nx_same 側で吸収する)。 */
    std::set<std::string> checkFns;
    for (const auto &kv : goals[best0].second) checkFns.insert(vibe_check_name(kv.first));
    for (const NxVibePlan::Op &op : ops)
        for (const auto &kv : op.makes) checkFns.insert(vibe_check_name(kv.first));
    for (const std::string &c : checkFns) {
        /* 変数を先に置く。後に置くと、戻り値の行から見えない (宣言前の使用)。 */
        std::string key;
        for (const auto &kv : goals[best0].second)
            if (vibe_check_name(kv.first) == c && key.empty()) key = kv.first;
        for (const NxVibePlan::Op &op : ops)
            for (const auto &kv : op.makes)
                if (vibe_check_name(kv.first) == c && key.empty()) key = kv.first;
        if (key.empty()) continue;   /* 名前が決まらない検査は、作らずに落とす */
        std::fprintf(f, "static const char *g_state_%s = \"\";\n\n", key.c_str());
        std::fprintf(f, "// nx_check_%s: いま %s の値を返す (未設定なら空)\n"
                        "static const char *nx_check_%s() {\n"
                        "    return g_state_%s;\n"
                        "}\n\n",
                     key.c_str(), key.c_str(), key.c_str(), key.c_str());
    }

    /* ok_*() の中身を新規に作る。状態を持つ変数を用意しない。
       呼ばれたときに、その場で実際のファイル/状態を見て真偽を返す。
       実装は 1 行だけで、あとから差し替えられるようにする。 */
    std::map<std::string, std::string> want;   /* キー → 目指す値 */
    for (const auto &kv : goals[best0].second) want[kv.first] = kv.second;
    for (const std::string &nm : chosen.order)
        for (const NxVibePlan::Op &op : ops)
            if (op.name == nm)
                /* 目的が要求している値を優先する。
                   以前は insert で後勝ちだったので、手順が別の値を書くと
                   生成物の ok_*() が目的ではない値を確かめていた。 */
                for (const auto &kv : op.makes)
                    if (!want.count(kv.first)) want[kv.first] = kv.second;
    std::fprintf(f, "\n");
    for (const std::string &c : checks) {
        /* どのキーを見るかは、同じ手順が書くキーから決まる */
        std::string key;
        for (const auto &kv : want) {
            if (vibe_check_name(kv.first) == c) { key = kv.first; break; }
        }
        std::fprintf(f, "// %s: いま %s が %s かどうかを、その場で確かめる\n",
                     c.c_str(), key.empty() ? "対象" : key.c_str(),
                     key.empty() ? "" : want[key].c_str());
        std::fprintf(f, "static bool %s() {\n", c.c_str());
        /* nx_check_*() が返すのは const char*。'==' はポインタ比較になり、
           中身が同じでも一致しない (未規定)。中身を比べる。 */
        if (!key.empty())
            std::fprintf(f, "    return nx_same(nx_check_%s(), \"%s\");\n",
                         key.c_str(), want[key].c_str());
        else
            std::fprintf(f, "    return false;  // TODO: 確かめる手段がまだ無い\n");
        std::fprintf(f, "}\n\n");
    }
    std::fprintf(f, "\nstatic void run() {\n");
    for (const std::string &nm : chosen.order) {
        for (const NxVibePlan::Op &op : ops) {
            if (op.name != nm) continue;
            std::fprintf(f, "    // %s\n", nm.c_str());
            if (!op.body.empty()) {
                /* 要件に書かれた本体をそのまま置く。条件で包まない
                   (条件は「届いたか」の判定側が見る。中身は人が書いた通り)。
                   式文として置くので、';' が無ければ補う。
                   補わないと生成物がそのままではコンパイルできない。 */
                std::string b = op.body;
                while (!b.empty() && (b.back() == ' ' || b.back() == '\t')) b.pop_back();
                if (!b.empty() && b.back() != ';' && b.back() != '}' && b.back() != '{')
                    b += ';';
                std::fprintf(f, "    %s\n", b.c_str());
                continue;
            }
            for (const auto &kv : op.makes) {
                std::string c = vibe_check_name(kv.first);
                std::fprintf(f, "    if (!%s()) { /* %s=%s にする */ }\n",
                             c.c_str(), kv.first.c_str(), kv.second.c_str());
            }
        }
    }
    std::fprintf(f, "}\n\n} // namespace %s\n", ns.c_str());
    if (opened) std::fclose(f);
    if (v->out && *v->out) std::fprintf(out, "VIBE\t%s\n", v->out);
    return 0;
}

extern "C" int nx_vibe_code(const nx_vibe_t *v, FILE *out) {
    return nx_vibe_code_impl(v, out, NULL);
}

extern "C" int nx_vibe_code_present(const nx_vibe_t *v, FILE *out,
                                     the2_presenter::Screen *screen) {
    if (!screen) return -1;
    return nx_vibe_code_impl(v, out, screen);
}

/* the2: 新しいワークフロー。the1 と同じ段 (step / goal / state / remind) を
   受け取るが、次の 3 点で選び方が違う。the1 は書き換えない。

   1) 段の実行順を「満たせる順」に固定する。the1 は permute() で並びを
      総当たりして最初に届いた並びを採る。the2 は step の requires を
      そのまま依存として読み、満たせる段から先に実行する
      (並びの総当たりはしない。同じ並びが複数あるときの揺れを作らない)。
   2) nx_check_*() を要件からではなく実データから取る。--state k=v で
      渡された事実をそのまま返す。渡されていないキーは空を返し、
      必要な検査だけが「違う」になる (状態を持ち越さない)。
   3) 出力に WF=the2 と ITEM 行 (名前・手数・前提) を足す。the1 の
      出力と並べて比べられるようにする。the1 の書式は変えない。

   要らないコードはそのまま残す。使うかどうかは、この関数の中だけで決める。
   ここで the1 を呼ぶかどうかも、この関数の中で決める (今は呼ばない)。 */
namespace nx_the2_wf {

struct Node {
    std::string name;
    std::string desc;   /* 日本語の説明の原文 (circuit が gate の本体コメントに使う) */
    std::vector<std::string> requires;
    std::map<std::string, std::string> makes;
    int cost = 1;
};

/* state / goal / step を読む。the1 と同じ書き方を受け取る。
   読めない行は落とし、消した理由を lines に残す (黙って捨てない)。 */
static int read_spec(const std::string &spec,
                     std::map<std::string, std::string> &state,
                     std::vector<std::pair<std::string, std::map<std::string, std::string>>> &goals,
                     std::vector<Node> &nodes,
                     std::vector<std::string> &lines) {
    std::istringstream is(spec);
    std::string line;
    while (std::getline(is, line)) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t sp = line.find(' ');
        const std::string head = sp == std::string::npos ? line : line.substr(0, sp);
        std::string rest = sp == std::string::npos ? "" : line.substr(sp + 1);
        while (!rest.empty() && rest.front() == ' ') rest.erase(rest.begin());

        if (head == "remind") continue;   /* 展開は nx_vibe_code_the2 が先に行う */
        if (head == "state") {
            const size_t eq = rest.find('=');
            const size_t s2 = rest.find(' ');
            if (eq != std::string::npos && (s2 == std::string::npos || eq < s2))
                state[rest.substr(0, eq)] = rest.substr(eq + 1);
            else if (s2 == std::string::npos) state[rest] = "";
            else state[rest.substr(0, s2)] = rest.substr(s2 + 1);
        } else if (head == "goal") {
            const size_t s2 = rest.find(' ');
            const std::string nm = s2 == std::string::npos ? rest : rest.substr(0, s2);
            std::map<std::string, std::string> g;
            if (s2 != std::string::npos) {
                /* "k=v,k2=v2" を切る。'=' は半角のみ (the1 と同じ規則)。 */
                std::string t = rest.substr(s2 + 1);
                std::size_t i = 0;
                while (i < t.size()) {
                    std::size_t c = t.find(',', i);
                    std::string p = t.substr(i, c == std::string::npos ? std::string::npos : c - i);
                    const std::size_t e = p.find('=');
                    if (e != std::string::npos) g[p.substr(0, e)] = p.substr(e + 1);
                    else if (!p.empty()) g[p] = "";
                    if (c == std::string::npos) break;
                    i = c + 1;
                }
            }
            goals.push_back({nm, g});
        } else if (head == "step") {
            const size_t s2 = rest.find(' ');
            Node n;
            n.name = s2 == std::string::npos ? rest : rest.substr(0, s2);
            std::string body = s2 == std::string::npos ? "" : rest.substr(s2 + 1);
            /* requires: / do: / > 書き先 の 3 つを、位置で切る。
               do: を先に飲み込むと > 書き先が本体に混ざる (the1 と同じ誤りを避ける)。 */
            const size_t req = body.find("requires:");
            const size_t dop = body.find("do:");
            const size_t gt = body.find('>');
            /* 説明の原文を残す (requires: / do: / > の手前までが説明)。 */
            {
                std::size_t cut = body.size();
                if (req != std::string::npos && req < cut) cut = req;
                if (dop != std::string::npos && dop < cut) cut = dop;
                if (gt != std::string::npos && gt < cut) cut = gt;
                n.desc = body.substr(0, cut);
                while (!n.desc.empty() && (n.desc.back() == ' ' || n.desc.back() == '\t')) n.desc.pop_back();
            }
            if (req != std::string::npos) {
                std::string r = body.substr(req + 9);
                const size_t cut = r.find("do:");
                const size_t gcut = r.find('>');
                if (cut != std::string::npos && (gcut == std::string::npos || cut < gcut)) r = r.substr(0, cut);
                else if (gcut != std::string::npos) r = r.substr(0, gcut);
                std::istringstream rs(r);
                std::string w;
                while (rs >> w) n.requires.push_back(w);
            }
            if (dop != std::string::npos && (gt == std::string::npos || dop < gt)) {
                std::string b = body.substr(dop + 3);
                const size_t g2 = b.find('>');
                if (g2 != std::string::npos) b = b.substr(0, g2);
                std::map<std::string, std::string> kv;
                /* "k=v, k2=v2" を本体から作る。makes は内訳 (値の表)。 */
                std::istringstream ks(b);
                std::string seg;
                while (std::getline(ks, seg, ',')) {
                    const std::size_t e = seg.find('=');
                    if (e == std::string::npos) continue;
                    std::string k = seg.substr(0, e), v = seg.substr(e + 1);
                    auto trim = [](std::string &x) {
                        while (!x.empty() && (x.front() == ' ' || x.front() == '\t')) x.erase(x.begin());
                        while (!x.empty() && (x.back() == ' ' || x.back() == '\t')) x.pop_back();
                    };
                    trim(k); trim(v);
                    if (!k.empty()) kv[k] = v;
                }
                n.makes = kv;
            }
            if (n.name.empty()) { lines.push_back("ITEM\t(名前なし)\t読み捨て"); continue; }
            nodes.push_back(n);
        } else {
            lines.push_back("DROP\t" + head + "\t知らない段なので読まない");
        }
    }
    return 0;
}

/* 満たせる順に並べる。前提が満たせないものは末尾に残す (消さない)。
   戻り値: -1 なら循環 (前提が互いに待っている)。 */
static int topo(const std::vector<Node> &nodes, std::vector<int> &order) {
    std::map<std::string, int> pos;
    for (std::size_t i = 0; i < nodes.size(); ++i) pos[nodes[i].name] = static_cast<int>(i);
    std::vector<int> in(nodes.size(), 0);
    for (const Node &n : nodes)
        for (const std::string &r : n.requires)
            if (pos.count(r)) ++in[static_cast<std::size_t>(pos[n.name])];
    std::vector<char> done(nodes.size(), 0);
    for (std::size_t round = 0; round < nodes.size(); ++round) {
        bool moved = false;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (done[i] || in[i] != 0) continue;
            done[i] = 1;
            order.push_back(static_cast<int>(i));
            moved = true;
            for (std::size_t j = 0; j < nodes.size(); ++j)
                for (const std::string &r : nodes[j].requires)
                    if (r == nodes[i].name && !done[j]) --in[j];
        }
        if (!moved) break;
    }
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (!done[i]) order.push_back(static_cast<int>(i));
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (done[i] && in[i] != 0) return -1;
    return 0;
}

} // namespace nx_the2_wf

static int nx_vibe_code_the2_impl(const nx_vibe_t *v, FILE *out,
                                  the2_presenter::Screen *screen_out) {
    if (!v || !out) return -1;
    const std::string spec_raw = v->spec ? v->spec : "";
    const std::string ns = (v->ns && *v->ns) ? v->ns : "nx_vibe";

    /* remind: the1 と同じ原理を読む (原理は 1 か所に置いたまま)。
       展開は先に行い、後は同じ spec として読む。 */
    std::string spec = spec_raw;
    {
        std::istringstream rs(spec_raw);
        std::string rl;
        while (std::getline(rs, rl)) {
            while (!rl.empty() && (rl.back() == ' ' || rl.back() == '\r')) rl.pop_back();
            if (rl.empty() || rl[0] == '#') continue;
            const size_t sp = rl.find(' ');
            if (sp == std::string::npos || rl.substr(0, sp) != "remind") continue;
            std::string rest = rl.substr(sp + 1);
            while (!rest.empty() && rest.front() == ' ') rest.erase(rest.begin());
            const size_t sp2 = rest.find(' ');
            const std::string nm = sp2 == std::string::npos ? rest : rest.substr(0, sp2);
            const std::string over = sp2 == std::string::npos ? "" : rest.substr(sp2 + 1);
            const std::string exp = nx_remind_expand(nm.c_str(), over.c_str(), out);
            if (!exp.empty()) spec += "\n" + exp;
        }
    }

    std::map<std::string, std::string> state;
    std::vector<std::pair<std::string, std::map<std::string, std::string>>> goals;
    std::vector<nx_the2_wf::Node> nodes;
    std::vector<std::string> notes;
    nx_the2_wf::read_spec(spec, state, goals, nodes, notes);

    /* --state k=v の事実を、spec の state より優先で上書きする
       (呼ぶ側が観測した事実が、書かれた値より新しい)。 */
    for (std::size_t i = 0; i + 1 < static_cast<std::size_t>(v->n_state_pairs); i += 2) {
        if (!v->state_pairs[i] || !v->state_pairs[i + 1]) continue;
        state[v->state_pairs[i]] = v->state_pairs[i + 1];
    }

    std::vector<int> order;
    if (nx_the2_wf::topo(nodes, order) != 0)
        std::fprintf(out, "FINDING\t前提が循環している (満たせる順にできない)\n");

    /* 目的は 1 つ。空なら最初の step の makes を使う。 */
    std::map<std::string, std::string> want;
    std::string goal_name = "(なし)";
    if (!goals.empty()) {
        goal_name = goals[0].first;
        want = goals[0].second;
    } else if (!nodes.empty()) {
        want = nodes[0].makes;
    }

    if (screen_out) {
        the2_presenter::Model model;
        model.title = "the2 解析";
        model.selected_strategy = "the2";
        for (const nx_the2_wf::Node &n : nodes) {
            the2_presenter::Node item;
            item.id = n.name;
            item.label = n.desc.empty() ? n.name : n.desc;
            item.area = the2_presenter::Area::model;
            model.nodes.push_back(item);
            for (const std::string &required : n.requires)
                model.edges.push_back({required, "requires", n.name});
        }
        model.findings = notes;
        if (nx_the2_wf::topo(nodes, order) != 0)
            model.findings.push_back("前提が循環している (満たせる順にできない)");
        *screen_out = the2_presenter::present(model);
    }

    std::fprintf(out, "WF\tthe2\n");
    std::fprintf(out, "GOAL\t%s\t%d\n", goal_name.c_str(), static_cast<int>(want.size()));
    for (const std::string &n : notes) std::fprintf(out, "%s\n", n.c_str());

    int reached = 0;
    for (int idx : order) {
        const nx_the2_wf::Node &n = nodes[static_cast<std::size_t>(idx)];
        bool ok = true;
        for (const std::string &r : n.requires) {
            bool seen = false;
            for (const nx_the2_wf::Node &o : nodes)
                if (o.name == r && &o != &n) seen = true;
            if (!seen) ok = false;
        }
        if (ok) ++reached;
        std::fprintf(out, "ITEM\t%s\tcost=%d\t%s\n", n.name.c_str(), n.cost,
                     ok ? "満たせる" : "前提が無い");
        for (const std::string &r : n.requires)
            std::fprintf(out, "\trequires\t%s\n", r.c_str());
        for (const auto &kv : n.makes)
            std::fprintf(out, "\tmake\t%s=%s\n", kv.first.c_str(), kv.second.c_str());
    }

    /* 届くか: state と want を比べる。比べるのは文字列の中身 (ポインタではない)。 */
    int miss = 0;
    for (const auto &kv : want) {
        auto it = state.find(kv.first);
        const std::string have = it == state.end() ? "" : it->second;
        if (have != kv.second) {
            ++miss;
            std::fprintf(out, "MISS\t%s\twant=%s\thave=%s\n", kv.first.c_str(),
                         kv.second.c_str(), have.c_str());
        }
    }
    if (want.empty())
        std::fprintf(out, "NOTE\t目的が書かれていない (goal か step の k=v が要る)\n");

    /* 届く範囲: 目的のうち、state か段が作れるもの。判定 (judge) はこれを
       元と案で比べる。missing は「いまの値」の話、coverage は「作れるか」の話。 */
    int covered = 0;
    for (const auto &kv : want) {
        bool ok = false;
        auto it = state.find(kv.first);
        if (it != state.end() && it->second == kv.second) ok = true;
        for (const nx_the2_wf::Node &n : nodes) {
            auto m = n.makes.find(kv.first);
            if (m != n.makes.end() && m->second == kv.second) ok = true;
        }
        if (ok) ++covered;
    }
    std::fprintf(out, "COVERAGE\tmade=%d\twant=%d\n", covered,
                 static_cast<int>(want.size()));

    std::fprintf(out, "VERDICT\t%s\tmissing=%d\tnodes=%d\tordered=%d\n",
                 miss == 0 ? "REACHED" : "NOT_REACHED", miss,
                 static_cast<int>(nodes.size()), reached);

    /* 書く (--out)。the1 と同じ C++ の形で、足りない定義は the2 が補う。
       nx_check_*() は state から値を返す (固定値ではなく、渡された事実)。 */
    if (v->out && *v->out) {
        std::FILE *f = std::fopen(v->out, "wb");
        if (!f) {
            std::fprintf(out, "FINDING\t書けない: %s\n", v->out);
            return 1;
        }
        std::fprintf(f, "// generated by neodax vibe --workflow the2\n");
        std::fprintf(f, "// ===== NX TEMPLATE =====\n// id: vibe.%s\n// kind: generated\n"
                        "// ===== /NX TEMPLATE =====\n\n", ns.c_str());
        std::fprintf(f, "#include <cstddef>\n#include <cstring>\n\n");
        std::fprintf(f, "namespace %s {\n\n", ns.c_str());
        std::fprintf(f, "// 値の比較: 中身で比べる ('==' はポインタ比較になる)\n");
        std::fprintf(f, "static bool nx_same(const char *a, const char *b) {\n");
        std::fprintf(f, "    if (!a) a = \"\";\n    if (!b) b = \"\";\n");
        std::fprintf(f, "    return std::strcmp(a, b) == 0;\n}\n\n");
        std::set<std::string> keys;
        for (const auto &kv : want) keys.insert(kv.first);
        for (const nx_the2_wf::Node &n : nodes)
            for (const auto &kv : n.makes) keys.insert(kv.first);
        for (const std::string &k : keys) {
            auto it = state.find(k);
            const std::string val = it == state.end() ? "" : it->second;
            std::fprintf(f, "static const char *g_state_%s = \"%s\";\n", k.c_str(), val.c_str());
            std::fprintf(f, "// nx_check_%s: %s の値を返す (渡された事実の写し)\n"
                            "static const char *nx_check_%s() { return g_state_%s; }\n\n",
                         k.c_str(), k.c_str(), k.c_str(), k.c_str());
        }
        for (const auto &kv : want) {
            auto it = state.find(kv.first);
            const std::string val = it == state.end() ? "" : it->second;
            std::fprintf(f, "// ok_%s: %s が %s か\n", kv.first.c_str(), kv.first.c_str(),
                         kv.second.c_str());
            std::fprintf(f, "static bool ok_%s() { return nx_same(nx_check_%s(), \"%s\"); }\n\n",
                         kv.first.c_str(), kv.first.c_str(), val.c_str());
        }
        std::fprintf(f, "static void run() {\n");
        for (int idx : order)
            std::fprintf(f, "    // %s\n", nodes[static_cast<std::size_t>(idx)].name.c_str());
        std::fprintf(f, "}\n\n} // namespace %s\n", ns.c_str());
        std::fclose(f);
        std::fprintf(out, "VIBE\t%s\n", v->out);
    }
    return 0;
}

extern "C" int nx_vibe_code_the2(const nx_vibe_t *v, FILE *out) {
    return nx_vibe_code_the2_impl(v, out, NULL);
}

extern "C" int nx_vibe_code_the2_present(const nx_vibe_t *v, FILE *out,
                                          the2_presenter::Screen *screen) {
    if (!screen) return -1;
    return nx_vibe_code_the2_impl(v, out, screen);
}

/* 拡張子から種類を返す。html/pdf/音声/楽譜の 4 つだけここで増やす。 */
static int ns_tpl_ext_kind(const char *ext) {
    if (!ext) return -1;
    if (!std::strcmp(ext, "html") || !std::strcmp(ext, "htm")) return NX_TPL_SRC_HTML;
    if (!std::strcmp(ext, "pdf")) return NX_TPL_SRC_PDF;
    if (!std::strcmp(ext, "mp3") || !std::strcmp(ext, "wav") ||
        !std::strcmp(ext, "m4a") || !std::strcmp(ext, "aac") ||
        !std::strcmp(ext, "flac") || !std::strcmp(ext, "aiff")) return NX_TPL_SRC_AUDIO;
    if (!std::strcmp(ext, "mscz") || !std::strcmp(ext, "mscx") ||
        !std::strcmp(ext, "musicxml") || !std::strcmp(ext, "mxl")) return NX_TPL_SRC_SCORE;
    return -1;
}

/* ---------------------------------------------------------------- */
/* ブラウザのチート (作業用フォルダ)                                 */
/* ---------------------------------------------------------------- */

/* ファイル名に使えない文字を落とす。チート名はそのままファイル名になる。 */
static std::string cheat_slug(const char *name) {
    std::string s = name ? name : "";
    for (char &c : s) {
        if (!std::isalnum((unsigned char)c) && c != '-' && c != '_') c = '_';
    }
    if (s.empty()) s = "cheat";
    return s;
}

static std::string cheat_dir(const char *work) {
    std::string d = work ? work : "";
    if (d.empty()) d = std::string(std::getenv("HOME") ? std::getenv("HOME") : ".") + "/Documents/作業用";
    return d + "/browser";
}

extern "C" int nx_desk_cheat_save(const char *work, const char *name, const char *const *lines,
                                  size_t n, FILE *out) {
    if (!name || !*name) { std::fprintf(out, "cheat: name required\n"); return 2; }
    std::error_code ec;
    std::string d = cheat_dir(work);
    fs::create_directories(d, ec);
    std::string path = d + "/" + cheat_slug(name) + ".cheat";
    std::ofstream f(path, std::ios::trunc);
    if (!f) { std::fprintf(out, "cheat: cannot write: %s\n", path.c_str()); return -1; }
    f << "# " << name << "\n";
    for (size_t i = 0; i < n; i++) if (lines[i] && *lines[i]) f << lines[i] << "\n";
    f.close();
    std::fprintf(out, "CHEAT\t%s\t%s\n", name, path.c_str());
    return 0;
}

extern "C" int nx_desk_cheat_list(const char *work, FILE *out) {
    std::error_code ec;
    std::string d = cheat_dir(work);
    if (!fs::is_directory(d, ec)) { std::fprintf(out, "CHEATS\t0\n"); return 0; }
    int n = 0;
    for (const auto &ent : fs::directory_iterator(d, ec)) {
        if (!ent.is_regular_file()) continue;
        if (ent.path().extension() != ".cheat") continue;
        std::ifstream f(ent.path());
        std::string first;
        if (f) std::getline(f, first);
        std::string title = (first.size() > 2 && first[0] == '#') ? first.substr(2) : first;
        std::fprintf(out, "CHEAT\t%s\t%s\n",
                     ent.path().stem().string().c_str(), title.c_str());
        n++;
    }
    std::fprintf(out, "CHEATS\t%d\t%s\n", n, d.c_str());
    return 0;
}

extern "C" int nx_desk_cheat_run(const char *work, const char *name, const char *html, FILE *out) {
    std::error_code ec;
    std::string d = cheat_dir(work);
    std::string path = d + "/" + cheat_slug(name) + ".cheat";
    std::ifstream f(path);
    if (!f) { std::fprintf(out, "CHEAT\tmissing\t%s\n", path.c_str()); return 1; }

    /* HTML があるときだけ、selector がその中に在るかを見る (実行はしない)。 */
    std::string page = html ? html : "";
    int step = 0, hit = 0, miss = 0;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        step++;
        std::istringstream is(line);
        std::string op, a, b;
        is >> op >> a;
        std::getline(is, b);
        while (!b.empty() && b.front() == ' ') b.erase(b.begin());
        /* selector が html に書かれた class/id を含むか、だけ確認する */
        bool found = true;
        if (!page.empty() && !a.empty() && (a[0] == '.' || a[0] == '#')) {
            std::string key = a.substr(1);
            found = page.find(key) != std::string::npos;
        }
        if (found) hit++; else miss++;
        std::fprintf(out, "STEP\t%d\t%s\t%s\t%s\n", step, op.c_str(), a.c_str(),
                     found ? "ok" : "not-found");
    }
    std::fprintf(out, "RUN\t%s\tsteps=%d\tok=%d\tmiss=%d\n", name, step, hit, miss);
    return 0;
}

/* ---------------------------------------------------------------- */
/* クロスプレイの土台: 机 (desk)                                     */
/*                                                                   */
/* 楽譜・音・ブラウザを同時に開いた状態を、状態ノードの列にする。     */
/* どのアプリで開くかは "app" で、何を開くかは "open" で書く。        */
/* 操作は後から "cmd" ノードとして足せる (ここでは作らない)。        */
/* ---------------------------------------------------------------- */

extern "C" int nx_tplcpp_desk(const char *const *open, size_t n_open, const char *ns, FILE *out) {
    if (!out) return -1;
    std::string name = (ns && *ns) ? ns : "nx_desk";
    for (char &c : name)
        if (!std::isalnum((unsigned char)c) && c != '_') c = '_';

    std::fprintf(out, "// generated by neodax tpl-cpp (desk -> C++)\n");
    std::fprintf(out, "// 机 = いま開いているもの。操作は別ノードで足す。\n");
    std::fprintf(out, "#include <cstddef>\n#include <cstring>\n\n");
    std::fprintf(out, "namespace %s {\n\n", name.c_str());
    std::fprintf(out, "struct Item { const char *app; const char *path; const char *what; };\n");
    std::fprintf(out, "static const Item desk[] = {\n");
    for (size_t i = 0; i < n_open; i++) {
        const char *pth = open[i] ? open[i] : "";
        std::string ext;
        const char *dot = std::strrchr(pth, '.');
        if (dot) ext = dot + 1;
        for (char &c : ext) c = (char)std::tolower((unsigned char)c);
        const char *app = "text", *what = "text";
        if (ns_tpl_ext_kind(ext.c_str()) == NX_TPL_SRC_HTML) { app = "browser"; what = "html"; }
        else if (ns_tpl_ext_kind(ext.c_str()) == NX_TPL_SRC_PDF) { app = "pdf"; what = "pdf"; }
        else if (ns_tpl_ext_kind(ext.c_str()) == NX_TPL_SRC_AUDIO) { app = "player"; what = "audio"; }
        else if (ns_tpl_ext_kind(ext.c_str()) == NX_TPL_SRC_SCORE) { app = "score"; what = "score"; }
        std::fprintf(out, "    {");
        cpp_str(out, app); std::fprintf(out, ", ");
        cpp_str(out, pth); std::fprintf(out, ", ");
        cpp_str(out, what);
        std::fprintf(out, "},\n");
    }
    std::fprintf(out, "};\n\n");
    std::fprintf(out, "static const std::size_t desk_count = sizeof(desk) / sizeof(desk[0]);\n\n");
    std::fprintf(out, "} // namespace %s\n", name.c_str());
    return 0;
}

/* ---------------------------------------------------------------- */
/* 仮想変数                                                          */
/* ---------------------------------------------------------------- */

/* label から "A -> B" を切り出す。矢印が無ければ空。 */
static void split_arrow(const std::string &label, std::string &a, std::string &b) {
    size_t p = label.find("->");
    size_t len = 2;
    if (p == std::string::npos) { p = label.find("=>"); len = 2; }
    if (p == std::string::npos) return;
    a = label.substr(0, p);
    b = label.substr(p + len);
    auto trim = [](std::string &s2) {
        while (!s2.empty() && (s2.front() == ' ' || s2.front() == '\t')) s2.erase(s2.begin());
        while (!s2.empty() && (s2.back() == ' ' || s2.back() == '\t')) s2.pop_back();
    };
    trim(a); trim(b);
}

/* label から "k=v" の値を 1 つ取る。無ければ空。 */
static std::string field_of(const std::string &s, const char *key) {
    std::string k = std::string(key) + "=";
    size_t p = s.find(k);
    if (p == std::string::npos) return "";
    size_t start = p + k.size();
    size_t e = s.find(' ', start);
    return s.substr(start, e == std::string::npos ? std::string::npos : e - start);
}

/* 変数の from/to は手順の id だけにする。
   ラベルの飾り (origin=... など) を切り捨てて、Step から引ける値にする。 */
static std::string node_id_of(const std::string &raw) {
    std::string s = raw;
    size_t p = s.find(" origin=");
    if (p != std::string::npos) s = s.substr(0, p);
    p = s.find(" existing=");
    if (p != std::string::npos) s = s.substr(0, p);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    return s;
}

extern "C" int nx_tplcpp_vars(const nx_tpl_graph_t *g, nx_tpl_var_t *out, size_t *n) {
    if (!g || !out || !n) return -1;
    size_t k = 0;
    for (size_t i = 0; i < g->n_nodes && k < *n; i++) {
        const nx_tpl_node_t &nd = g->nodes[i];
        if (std::strncmp(nd.id, "var:", 4) != 0) continue;
        nx_tpl_var_t v;
        std::memset(&v, 0, sizeof(v));
        std::snprintf(v.name, sizeof(v.name), "%s", nd.id + 4);
        std::string lab = nd.label;
        std::string a2, b2;
        split_arrow(lab, a2, b2);
        std::string from = node_id_of(a2), to = node_id_of(b2);
        std::snprintf(v.from, sizeof(v.from), "%s", from.c_str());
        std::snprintf(v.to, sizeof(v.to), "%s", to.c_str());
        std::string origin = field_of(lab, "origin");
        if (origin.empty()) origin = "virtual";
        std::string existing = field_of(lab, "existing");
        std::snprintf(v.origin, sizeof(v.origin), "%s", origin.c_str());
        std::snprintf(v.existing, sizeof(v.existing), "%s", existing.c_str());
        out[k++] = v;
    }
    *n = k;
    return 0;
}

extern "C" int nx_tplcpp_vars_dump(const nx_tpl_graph_t *g, FILE *out) {
    if (!g || !out) return -1;
    nx_tpl_var_t buf[256];
    size_t n = 256;
    if (nx_tplcpp_vars(g, buf, &n) != 0) return -1;
    int nv = 0, nn = 0, ne = 0;
    std::fprintf(out, "VARS\tnodes=%zu\n", n);
    for (size_t i = 0; i < n; i++) {
        const nx_tpl_var_t &v = buf[i];
        if (std::strcmp(v.origin, "new") == 0) nn++;
        else if (std::strcmp(v.origin, "existing") == 0) ne++;
        else nv++;
        std::fprintf(out, "VAR\t%s\torigin=%s\texisting=%s\tfrom=%s\tto=%s\n",
                     v.name, v.origin, v.existing[0] ? v.existing : "-",
                     v.from[0] ? v.from : "-", v.to[0] ? v.to : "-");
    }
    std::fprintf(out, "VAR_SUMMARY\tvirtual=%d\tnew=%d\texisting=%d\n", nv, nn, ne);
    return 0;
}

/* ---------------------------------------------------------------- */
/* 検証: 模範例への適合                                              */
/*                                                                   */
/* 手順 (steps) を「ループ」と「網羅」の 2 通りで状態を移し、         */
/* どちらも模範例の並びに一致するときだけ適合とする。               */
/* ---------------------------------------------------------------- */

/* 手順の隣接 (step 添字) を作る。emit と同じ規則。 */
static std::vector<std::vector<int>> step_adjacency(const nx_tpl_graph_t *g,
                                                   const std::vector<int> &steps) {
    std::map<int, int> pos;
    for (size_t i = 0; i < steps.size(); i++) pos[steps[i]] = (int)i;
    std::vector<std::vector<int>> adj(steps.size());
    for (size_t e = 0; e < g->n_edges; e++) {
        const nx_tpl_edge_t &ed = g->edges[e];
        if (ed.pruned) continue;
        auto x = pos.find(ed.from), y = pos.find(ed.to);
        if (x == pos.end() || y == pos.end()) continue;
        adj[x->second].push_back(y->second);
    }
    for (auto &v : adj) std::sort(v.begin(), v.end());
    return adj;
}

/* 模範例 "a -> b -> c" を id 列にする。 */
static std::vector<std::string> parse_example(const std::string &s) {
    std::vector<std::string> v;
    std::string cur;
    size_t i = 0;
    while (i < s.size()) {
        if (s.compare(i, 2, "->") == 0) {
            if (!cur.empty()) v.push_back(cur);
            cur.clear();
            i += 2;
            continue;
        }
        char c = s[i];
        if (c == ' ' || c == '\t') {
            if (!cur.empty()) v.push_back(cur);
            cur.clear();
        } else cur.push_back(c);
        i++;
    }
    if (!cur.empty()) v.push_back(cur);
    return v;
}

/* ループ版: 1 周ずつ状態を移す。 */
static std::vector<int> verify_loop(const std::vector<std::vector<int>> &adj, int start,
                                    int limit) {
    std::vector<int> path;
    int at = start;
    while (at >= 0 && (int)path.size() < limit) {
        path.push_back(at);
        at = adj[at].empty() ? -1 : adj[at][0];
        if (at >= 0 && std::find(path.begin(), path.end(), at) != path.end()) break; /* 循環 */
    }
    return path;
}

/* 網羅版: 到達できる状態を一括で広げ、全到達集合を返す。 */
static std::vector<int> verify_sweep(const std::vector<std::vector<int>> &adj, int start) {
    std::vector<char> seen(adj.size(), 0);
    std::vector<int> q{start}, out;
    seen[start] = 1;
    for (size_t i = 0; i < q.size(); i++) {
        int v = q[i];
        out.push_back(v);
        for (int w : adj[v]) if (!seen[w]) { seen[w] = 1; q.push_back(w); }
    }
    std::sort(out.begin(), out.end());
    return out;
}

/* 検証と同じ規則で「手順の並び」を出しておく (fix と verify で共通)。 */
static void emit_steps(const nx_tpl_graph_t *g, std::vector<int> &steps) {
    std::vector<int> intents, plans, others;
    for (size_t i = 0; i < g->n_nodes; i++) {
        nx_tpl_layer_t l = nx_tplcpp_layer_of(g->nodes[i].id);
        if (l == NX_TPL_KIND_INTENT) intents.push_back((int)i);
        else if (l == NX_TPL_KIND_PLAN) plans.push_back((int)i);
        else others.push_back((int)i);
    }
    steps = (!intents.empty() || !plans.empty()) ? plans : others;
}

static int learn_edge(const char *graph, const char *branch, const char *node,
                      const char *kind, int delta, FILE *out);

extern "C" int nx_tplcpp_fix(nx_tpl_graph_t *g, const char *example, FILE *out) {
    if (!g || !out) return -1;
    std::string ex = example ? example : "";
    if (ex.empty()) return -1;

    std::vector<int> steps;
    emit_steps(g, steps);
    if (steps.empty()) { std::fprintf(out, "FIX\tnone\tno steps\n"); return 1; }

    std::map<std::string, int> byId;
    for (size_t i = 0; i < g->n_nodes; i++) byId[g->nodes[i].id] = (int)i;

    std::vector<std::string> want = parse_example(ex);
    if (want.size() < 2) { std::fprintf(out, "FIX\tnone\texample too short\n"); return 1; }

    /* 1) 模範例が指すノードで、グラフに無いものを作る (見つからないを放置しない) */
    int created = 0;
    for (const std::string &id : want) {
        if (byId.count(id)) continue;
        nx_tpl_node_t nd;
        std::memset(&nd, 0, sizeof(nd));
        std::snprintf(nd.id, sizeof(nd.id), "%s", id.c_str());
        std::snprintf(nd.label, sizeof(nd.label), "%s", id.c_str());
        std::snprintf(nd.kind, sizeof(nd.kind), "%s",
                      nx_tplcpp_layer_of(id.c_str()) == NX_TPL_KIND_INTENT ? "intent" :
                      nx_tplcpp_layer_of(id.c_str()) == NX_TPL_KIND_PLAN ? "plan" : "step");
        /* ノードと辺を 1 つずつ伸ばす (既存の確保を壊さない) */
        nx_tpl_node_t *nn = (nx_tpl_node_t *)std::realloc(
            g->nodes, (g->n_nodes + 1) * sizeof(nx_tpl_node_t));
        if (!nn) return -1;
        g->nodes = nn;
        g->nodes[g->n_nodes] = nd;
        byId[id] = (int)g->n_nodes;
        g->n_nodes++;
        created++;
    }

    /* 2) 模範例の隣どうしで辺が無いところを 1 本ずつ繋ぐ。
          既存の辺が逆向きなら、それは消さずに「逆向きの辺」として報告する。 */
    int added = 0;
    for (size_t i = 0; i + 1 < want.size(); i++) {
        int a = byId[want[i]], b = byId[want[i + 1]];
        bool fwd = false, rev = false;
        for (size_t e = 0; e < g->n_edges; e++) {
            if (g->edges[e].from == a && g->edges[e].to == b) fwd = true;
            if (g->edges[e].from == b && g->edges[e].to == a) rev = true;
        }
        if (fwd) continue;
        if (rev) {
            /* 逆向きは「順番が違う」= 辺の向きを入れ替える (辺は消さない) */
            for (size_t e = 0; e < g->n_edges; e++) {
                if (g->edges[e].from == b && g->edges[e].to == a) {
                    g->edges[e].from = a;
                    g->edges[e].to = b;
                    break;
                }
            }
            std::fprintf(out, "FIX\tflip\t%s -> %s\n", want[i].c_str(), want[i + 1].c_str());
            /* 「先に間違えた前」を覚える。次は want[i] に入る前に枝刈りする。
               鍵は「ノード id + 边の種類」で、読む側 (l.a/l.kind) と揃える。
               ここで外れたのは want[i+1] へ向かう辺なので、to 側も覚える。 */
            learn_edge(g->graph, want[i].c_str(), "next", "next", -1, out);
            learn_edge(g->graph, want[i + 1].c_str(), "next", "next", -1, out);
            added++;
            continue;
        }
        nx_tpl_edge_t *ne = (nx_tpl_edge_t *)std::realloc(
            g->edges, (g->n_edges + 1) * sizeof(nx_tpl_edge_t));
        if (!ne) return -1;
        g->edges = ne;
        std::memset(&g->edges[g->n_edges], 0, sizeof(nx_tpl_edge_t));
        g->edges[g->n_edges].from = a;
        g->edges[g->n_edges].to = b;
        std::snprintf(g->edges[g->n_edges].kind, sizeof(g->edges[g->n_edges].kind), "next");
        g->n_edges++;
        std::fprintf(out, "FIX\tlink\t%s -> %s\n", want[i].c_str(), want[i + 1].c_str());
        learn_edge(g->graph, want[i].c_str(), "next", "next", 1, out);
        added++;
    }

    /* 3) 実行順 (order) を作り直す。fix した結果を使う側がそのまま読めるように。 */
    {
        std::vector<std::vector<int>> need(g->n_nodes);
        std::vector<int> indeg(g->n_nodes, 0);
        for (size_t e = 0; e < g->n_edges; e++) {
            if (std::strcmp(g->edges[e].kind, "requires") == 0) {
                need[g->edges[e].to].push_back(g->edges[e].from);
                indeg[g->edges[e].from]++;
            } else if (std::strcmp(g->edges[e].kind, "converges") == 0) {
                need[g->edges[e].from].push_back(g->edges[e].to);
                indeg[g->edges[e].to]++;
            }
        }
        std::vector<int> q, ord;
        for (size_t i = 0; i < g->n_nodes; i++) if (indeg[i] == 0) q.push_back((int)i);
        while (!q.empty()) {
            int v = q.back(); q.pop_back();
            ord.push_back(v);
            for (int w : need[v]) if (--indeg[w] == 0) q.push_back(w);
        }
        for (size_t i = 0; i < g->n_nodes; i++)
            if (std::find(ord.begin(), ord.end(), (int)i) == ord.end()) ord.push_back((int)i);
        int *no = (int *)std::realloc(g->order, ord.size() * sizeof(int));
        if (!no && !ord.empty()) return -1;
        if (no) g->order = no;
        std::memcpy(g->order, ord.data(), ord.size() * sizeof(int));
        g->n_order = ord.size();
    }

    std::fprintf(out, "FIX\tcreated=%d\tadded=%d\n", created, added);
    return (created || added) ? 0 : 1;
}

extern "C" int nx_tplcpp_verify(const nx_tpl_graph_t *g, const char *example, FILE *out) {
    if (!g || !out) return -1;
    std::string ex = example ? example : "";
    if (ex.empty()) { std::fprintf(out, "verify: --example が要ります\n"); return -1; }

    /* 手順の並びは emit と同じ規則で作る。 */
    std::vector<int> intents, plans, others;
    for (size_t i = 0; i < g->n_nodes; i++) {
        nx_tpl_layer_t l = nx_tplcpp_layer_of(g->nodes[i].id);
        if (l == NX_TPL_KIND_INTENT) intents.push_back((int)i);
        else if (l == NX_TPL_KIND_PLAN) plans.push_back((int)i);
        else others.push_back((int)i);
    }
    std::vector<int> steps = (!intents.empty() || !plans.empty()) ? plans : others;
    if (steps.empty()) { std::fprintf(out, "verify: no steps\n"); return 1; }

    std::vector<std::vector<int>> adj = step_adjacency(g, steps);
    std::map<std::string, int> byId;
    for (size_t i = 0; i < steps.size(); i++) byId[g->nodes[steps[i]].id] = (int)i;

    std::vector<std::string> want = parse_example(ex);
    std::vector<int> start;
    if (!want.empty()) {
        auto it = byId.find(want[0]);
        if (it != byId.end()) start.push_back(it->second);
    }
    if (start.empty()) {
        for (size_t i = 0; i < adj.size(); i++) {
            bool has_in = false;
            for (size_t j = 0; j < adj.size(); j++)
                for (int w : adj[j]) if (w == (int)i) has_in = true;
            if (!has_in) start.push_back((int)i);
        }
    }
    if (start.empty()) start.push_back(0);

    bool loop_ok_all = true, sweep_ok_all = true;
    for (int s : start) {
        std::vector<int> lp = verify_loop(adj, s, 512);
        std::vector<int> sw = verify_sweep(adj, s);
        bool loop_ok = true, sweep_ok = true;
        for (size_t i = 0; i < want.size(); i++) {
            auto it = byId.find(want[i]);
            if (it == byId.end()) { loop_ok = sweep_ok = false; break; }
            int idx = it->second;
            if (i >= lp.size() || lp[i] != idx) loop_ok = false;
            if (!std::binary_search(sw.begin(), sw.end(), idx)) sweep_ok = false;
        }
        loop_ok_all &= loop_ok;
        sweep_ok_all &= sweep_ok;
        std::fprintf(out, "LOOP\tstart=%s\t%s\t", g->nodes[steps[s]].id,
                     loop_ok ? "OK" : "NG");
        for (int i : lp) std::fprintf(out, "%s ", g->nodes[steps[i]].id);
        std::fprintf(out, "\n");
        std::fprintf(out, "SWEEP\tstart=%s\t%s\treachable=%zu/%zu\n",
                     g->nodes[steps[s]].id, sweep_ok ? "OK" : "NG", sw.size(), adj.size());
    }
    std::fprintf(out, "VERDICT\t%s\tloop=%s\tsweep=%s\tsteps=%zu\texample=%s\n",
                 (loop_ok_all && sweep_ok_all) ? "FIT" : "MISFIT",
                 loop_ok_all ? "OK" : "NG", sweep_ok_all ? "OK" : "NG",
                 steps.size(), ex.c_str());
    return (loop_ok_all && sweep_ok_all) ? 0 : 1;
}

/** 1 行の後ろに "run:" が書かれていれば、そのコマンドを実行の手として扱う。
 *  種類ではなく「そのノードが何を呼べるか」で決まる。 */
static std::string node_call(const nx_tpl_node_t &n) {
    return n.run[0] ? std::string(n.run) : std::string();
}


/* 段の行から「間」を読む。語の位置だけで決める (記号は書かせない)。
   <field> [in|each] <lo>..<hi> <文...>
   lo の直後に '<' が付いていれば下端は開く。hi は Config の項でもよい。 */
struct RangeSpec {
    bool has = false, lo_open = false, each = false;
    std::string field, lo, hi, msg;
};

static RangeSpec parse_range(const char *label) {
    RangeSpec sp;
    std::vector<std::string> w;
    {
        std::istringstream is(label ? label : "");
        std::string x;
        while (is >> x) w.push_back(x);
    }
    size_t dot = w.size();
    for (size_t i = 0; i < w.size(); i++)
        if (w[i].find("..") != std::string::npos) { dot = i; break; }
    if (dot == w.size() || dot == 0) return sp;

    std::string r = w[dot];
    const size_t dd = r.find("..");
    sp.lo = r.substr(0, dd);
    sp.hi = r.substr(dd + 2);
    if (!sp.lo.empty() && sp.lo.back() == '<') { sp.lo_open = true; sp.lo.pop_back(); }
    if (sp.lo.empty() || sp.hi.empty()) return sp;

    size_t f = dot;
    while (f > 0) {
        --f;
        if (w[f] == "in" || w[f] == "each") { sp.each = (w[f] == "each"); continue; }
        sp.field = w[f];
        break;
    }
    if (sp.field.empty()) return sp;

    for (size_t i = dot + 1; i < w.size(); i++) {
        if (w[i] == "run:") break;
        if (!sp.msg.empty()) sp.msg.push_back(' ');
        sp.msg += w[i];
    }
    sp.has = true;
    return sp;
}

static bool is_number(const std::string &s) {
    if (s.empty()) return false;
    for (char c : s) if (!std::isdigit((unsigned char)c) && c != '-') return false;
    return true;
}
extern "C" int nx_tplcpp_emit_cpp(const nx_tpl_graph_t *g, const char *ns, FILE *out) {
    if (!g || !out) return -1;
    std::string name = (ns && *ns) ? ns : std::string("nx_") + g->graph;
    for (char &c : name)
        if (!std::isalnum((unsigned char)c) && c != '_') c = '_';

    /* 第 1 層 (何がしたいか) を先に確定させる。 */
    std::vector<int> intentIdx(g->n_nodes, -1), planIdx(g->n_nodes, -1);
    int nIntent = 0, nPlan = 0;
    for (size_t i = 0; i < g->n_nodes; i++) {
        nx_tpl_layer_t l = nx_tplcpp_layer_of(g->nodes[i].id);
        if (l == NX_TPL_KIND_INTENT) intentIdx[i] = nIntent++;
        else if (l == NX_TPL_KIND_PLAN) planIdx[i] = nPlan++;
    }
    bool layered = (nIntent + nPlan) > 0;

    /* 生成物も資産として読み戻せるよう、先頭に同じヘッダを書く。
       ヘッダが無いと `--dir` に戻しても "no templates" になり、
       編集 → 生成 → 編集 が閉じない。id は graph 名から作る。 */
    std::fprintf(out, "// ===== NX TEMPLATE =====\n");
    /* id は元の graph 名。name (名前空間) を使うと読み直すたびに
       nx_ が積み上がり、同じ資産が別物になっていく。 */
    std::fprintf(out, "// id: %s\n", g->graph[0] ? g->graph : name.c_str());
    std::fprintf(out, "// kind: generated\n");
    if (g->graph[0]) std::fprintf(out, "// learn: graph=%s\n", g->graph);
    for (size_t i = 0; i < g->n_nodes; i++) {
        const nx_tpl_node_t &n = g->nodes[i];
        std::fprintf(out, "// node: %s", n.id);
        if (n.label[0]) std::fprintf(out, " %s", n.label);
        /* kind を書かないと、layout のノードが読み戻しで step に化ける。 */
        if (n.kind[0]) std::fprintf(out, " kind: %s", n.kind);
        if (n.run[0]) std::fprintf(out, " run: %s", n.run);
        if (n.element[0]) std::fprintf(out, " element: %s", n.element);
        if (n.action[0]) std::fprintf(out, " action: %s", n.action);
        std::fprintf(out, "\n");
    }
    for (size_t e = 0; e < g->n_edges; e++) {
        const nx_tpl_edge_t &ed = g->edges[e];
        std::fprintf(out, "// link: %s %s %s\n", g->nodes[ed.from].id,
                     ed.kind[0] ? ed.kind : "requires", g->nodes[ed.to].id);
    }
    std::fprintf(out, "// ===== /NX TEMPLATE =====\n\n");
    std::fprintf(out, "// generated by neodax tpl-cpp (graph -> C++)\n");
    std::fprintf(out, "// graph: %s / nodes: %zu / intent: %d / plan: %d\n",
                 g->graph, g->n_nodes, nIntent, nPlan);
    std::fprintf(out, "// 第 1 層 intent は「何がしたいか」、第 2 層 plan は「どう操作するか」。\n");
    std::fprintf(out, "// 先に intent を確定し、その後に plan の順序を組む。\n");
    /* 手順を辿る形は algorithm/vector を、報告の綴じ直しは string を連れてくる。 */
    std::fprintf(out, "#include <algorithm>\n#include <cstddef>\n#include <cstring>\n#include <string>\n#include <vector>\n\n");
    std::fprintf(out, "namespace %s {\n\n", name.c_str());

    /* ---- 第 1 層: 何がしたいか ---- */
    std::fprintf(out, "// ---- 第 1 層: 何がしたいか (手順は持たない) ----\n");
    std::fprintf(out, "struct Goal { const char *id; const char *what; };\n");
    std::fprintf(out, "static const Goal goals[] = {\n");
    std::vector<int> goalOrder;
    for (size_t i = 0; i < g->n_order; i++)
        if (intentIdx[g->order[i]] >= 0) goalOrder.push_back(g->order[i]);
    for (size_t i = 0; i < g->n_nodes; i++)
        if (intentIdx[i] >= 0 &&
            std::find(goalOrder.begin(), goalOrder.end(), (int)i) == goalOrder.end())
            goalOrder.push_back((int)i);
    for (int i : goalOrder) {
        std::fprintf(out, "    {");
        cpp_str(out, g->nodes[i].id); std::fprintf(out, ", ");
        cpp_str(out, g->nodes[i].label);
        std::fprintf(out, "},\n");
    }
    std::fprintf(out, "};\n\n");

    /* ---- 第 2 層: どう操作するか ---- */
    std::fprintf(out, "// ---- 第 2 層: どう操作するか (手順) ----\n");
    std::fprintf(out, "struct Step { const char *id; const char *kind; const char *label; "
                      "const char *run; };\n");
    std::fprintf(out, "static const Step steps[] = {\n");
    std::vector<int> stepOrder;
    for (size_t i = 0; i < g->n_order; i++)
        if (planIdx[g->order[i]] >= 0) stepOrder.push_back(g->order[i]);
    for (size_t i = 0; i < g->n_nodes; i++)
        if (planIdx[i] >= 0 &&
            std::find(stepOrder.begin(), stepOrder.end(), (int)i) == stepOrder.end())
            stepOrder.push_back((int)i);
    /* plan が無ければ全部を手順として扱う (層を書いていないグラフ)。 */
    std::vector<int> otherOrder;
    if (!layered) {
        for (size_t i = 0; i < g->n_order; i++) otherOrder.push_back(g->order[i]);
        for (size_t i = 0; i < g->n_nodes; i++)
            if (std::find(otherOrder.begin(), otherOrder.end(), (int)i) == otherOrder.end())
                otherOrder.push_back((int)i);
    }
    const std::vector<int> &emitted = layered ? stepOrder : otherOrder;
    for (int i : emitted) {
        std::fprintf(out, "    {");
        cpp_str(out, g->nodes[i].id);  std::fprintf(out, ", ");
        cpp_str(out, g->nodes[i].kind); std::fprintf(out, ", ");
        cpp_str(out, g->nodes[i].label); std::fprintf(out, ", ");
        cpp_str(out, node_call(g->nodes[i]).c_str());
        std::fprintf(out, "},\n");
    }
    std::fprintf(out, "};\n\n");
    std::fprintf(out, "static const std::size_t step_count = sizeof(steps) / sizeof(steps[0]);\n\n");

    /* 手順の隣接 (step 添字)。ここが「効率的なアルゴリズムの順番」になる。 */
    std::map<int, int> stepPos;
    for (size_t i = 0; i < emitted.size(); i++) stepPos[emitted[i]] = (int)i;
    std::vector<std::vector<int>> nextStep(emitted.size());
    for (size_t e = 0; e < g->n_edges; e++) {
        const nx_tpl_edge_t &ed = g->edges[e];
        if (ed.pruned) continue;
        auto x = stepPos.find(ed.from), y = stepPos.find(ed.to);
        if (x == stepPos.end() || y == stepPos.end()) continue;
        nextStep[x->second].push_back(y->second);
    }

    /* ---- 手順を辿る ----
       環があるかどうかで形を変える。環が無ければ有向辺は DAG なので、
       到達順に 1 度ずつ並べれば足りる (再帰しない)。
       環があるときだけ再帰にし、深さで打ち切る。
       以前は環の有無に関係なく必ず再帰にしていたので、3 段の鎖が
       256 段の深さ制限に当たるまで潜っていた。 */
    bool hasCycle = false;
    {
        /* 閉路検出: 色 (0=未, 1=途中, 2=済) で DFS。 */
        std::vector<int> color(emitted.size(), 0);
        std::function<bool(int)> dfs = [&](int v) -> bool {
            color[v] = 1;
            for (int w : nextStep[v]) {
                if (color[w] == 1) return true;
                if (color[w] == 0 && dfs(w)) return true;
            }
            color[v] = 2;
            return false;
        };
        for (size_t i = 0; i < emitted.size() && !hasCycle; i++)
            if (color[i] == 0 && dfs((int)i)) hasCycle = true;
    }
    /* ---- 手順の順 ----------------
       手順は DAG。辺 a→b は「a の後に b」。入次数 0 から 1 度ずつ並べる。
       環があるときだけ再帰にし、深さで打ち切る (無限に潜らないため)。
       並列にはしない。この検証は 1 件あたり一瞬で終わるので、thread を
       立てる方が高くつく (並列にする理由がデータに書かれていない)。 */
    if (!hasCycle) {
        std::vector<int> indeg(emitted.size(), 0);
        for (size_t i = 0; i < emitted.size(); i++)
            for (int w : nextStep[i]) indeg[w]++;
        std::vector<int> topo, que;
        for (size_t i = 0; i < emitted.size(); i++) if (!indeg[i]) que.push_back((int)i);
        for (size_t h = 0; h < que.size(); h++) {
            const int v = que[h];
            topo.push_back(v);
            for (int w : nextStep[v]) if (--indeg[w] == 0) que.push_back(w);
        }
        /* 環の外 (辿れなかった手順) は落とさない。後ろに付ける。 */
        for (size_t i = 0; i < emitted.size(); i++)
            if (indeg[i] > 0) topo.push_back((int)i);
        std::fprintf(out, "// 手順の順 (DAG)。1 本の手順 f(int) を順に呼ぶ。\n");
        std::fprintf(out, "template <typename F>\n");
        std::fprintf(out, "inline int run(F &&f) {\n");
        std::fprintf(out, "    static const int order[] = {");
        for (size_t i = 0; i < topo.size(); i++)
            std::fprintf(out, "%s%d", i ? ", " : "", topo[i]);
        std::fprintf(out, "};\n");
        std::fprintf(out, "    int last = -1;\n");
        std::fprintf(out, "    for (int at : order) { f(at); last = at; }\n");
        std::fprintf(out, "    return last;\n");
        std::fprintf(out, "}\n\n");
    } else {
        std::fprintf(out, "// 環があるグラフ。次の手順を再帰で辿り、深さで打ち切る。\n");
        std::fprintf(out, "template <typename F>\n");
        std::fprintf(out, "inline int walk(int at, F &&f, int depth = 0) {\n");
        std::fprintf(out, "    if (at < 0 || at >= (int)step_count || depth > 256) return -1;\n");
        std::fprintf(out, "    f(steps[at]);\n");
        std::fprintf(out, "    int last = at;\n");
        std::fprintf(out, "    switch (at) {\n");
        for (size_t i = 0; i < emitted.size(); i++) {
            const std::vector<int> &ns2 = nextStep[i];
            std::fprintf(out, "    case %zu:\n", i);
            if (ns2.empty()) {
                std::fprintf(out, "        return last;\n");
            } else {
                for (int n2 : ns2)
                    std::fprintf(out, "        last = walk(%d, f, depth + 1);\n", n2);
                std::fprintf(out, "        return last;\n");
            }
        }
        std::fprintf(out, "    default: return last;\n");
        std::fprintf(out, "    }\n");
        std::fprintf(out, "}\n\n");
        std::fprintf(out, "// 起点から辿る。\n");
        std::fprintf(out, "template <typename F> inline int run(F &&f) { return walk(0, f); }\n\n");
    }

    /* ---- 間の判定: 段の行に書かれた範囲から出す ----------------
       条件式の表は持たない。行の語の位置だけを見て、判定を 1 本出す。 */
    {
        std::vector<RangeSpec> spec(emitted.size());
        bool any = false;
        std::set<std::string> nums, fields;
        for (size_t i = 0; i < emitted.size(); i++) {
            spec[i] = parse_range(g->nodes[emitted[i]].label);
            if (!spec[i].has) continue;
            any = true;
            nums.insert(spec[i].lo);
            nums.insert(spec[i].hi);
            if (!spec[i].each) fields.insert(spec[i].field);
        }
        if (any) {
            /* 行の並び (ファイルに書いた順) を保つ。段の中の順で出すと、
               並列にした分だけ報告の順が入れ替わる。 */
            std::vector<int> natural(emitted.size());
            for (size_t i = 0; i < emitted.size(); i++) natural[i] = (int)i;
            std::stable_sort(natural.begin(), natural.end(), [&](int a, int b) {
                return emitted[a] < emitted[b];
            });

            std::fprintf(out, "// ---- 間の判定 (段の行の範囲から出した) ----\n");
            std::fprintf(out, "struct Check { const char *field; const char *msg; const char *lo; ");
            std::fprintf(out, "               const char *hi; int lo_open; int each; };\n");
            std::fprintf(out, "static const Check checks[] = {\n");
            for (size_t i = 0; i < emitted.size(); i++) {
                if (!spec[i].has) { std::fprintf(out, "    {nullptr, nullptr, nullptr, nullptr, 0, 0},\n"); continue; }
                std::fprintf(out, "    {");
                cpp_str(out, spec[i].field.c_str()); std::fprintf(out, ", ");
                cpp_str(out, spec[i].msg.c_str());   std::fprintf(out, ", ");
                cpp_str(out, spec[i].lo.c_str());    std::fprintf(out, ", ");
                cpp_str(out, spec[i].hi.c_str());    std::fprintf(out, ", ");
                std::fprintf(out, "%d, %d},\n", spec[i].lo_open ? 1 : 0, spec[i].each ? 1 : 0);
            }
            std::fprintf(out, "};\n\n");

            std::fprintf(out, "// 端は Config の項でもよい (例: spaceSize/2)。文字列で受けて 1 か所で解く。\n");
            std::fprintf(out, "inline long num(const Config &c, const char *e) {\n");
            for (const std::string &x : nums) {
                if (is_number(x)) std::fprintf(out, "    if (!std::strcmp(e, \"%s\")) return %sL;\n", x.c_str(), x.c_str());
                else std::fprintf(out, "    if (!std::strcmp(e, \"%s\")) return (long)(c.%s);\n", x.c_str(), x.c_str());
            }
            std::fprintf(out, "    return 0L;\n}\n\n");

            std::fprintf(out, "inline double value(const Config &c, const char *f) {\n");
            for (const std::string &x : fields)
                std::fprintf(out, "    if (!std::strcmp(f, \"%s\")) return (double)c.%s;\n", x.c_str(), x.c_str());
            std::fprintf(out, "    return 0.0;\n}\n\n");

            std::fprintf(out, "// 符号を吸収して 1 回比較する。\n");
            std::fprintf(out, "constexpr bool inside(long v, long lo, long hi) {\n");
            std::fprintf(out, "    return (unsigned long)(v - lo) <= (unsigned long)(hi - lo);\n}\n\n");

            std::fprintf(out, "// errors.add に当たるのはここ 1 か所だけ。\n");
            std::fprintf(out, "inline void check(int at, const Config &c, const Report &r) {\n");
            std::fprintf(out, "    const Check &k = checks[at];\n");
            std::fprintf(out, "    if (!k.field) return;\n");
            std::fprintf(out, "    const long lo = num(c, k.lo), hi = num(c, k.hi);\n");
            std::fprintf(out, "    if (k.each)\n");
            std::fprintf(out, "        for (const auto &kv : c.ruleWeights)\n");
            std::fprintf(out, "            r((double)kv.second >= (double)lo && (double)kv.second <= (double)hi, kv.first,\n");
            std::fprintf(out, "              std::string(kv.first) + \" の\" + k.msg);\n");
            std::fprintf(out, "    else if (k.lo_open) {\n");
            std::fprintf(out, "        const double v = value(c, k.field);\n");
            std::fprintf(out, "        r(v > (double)lo && v <= (double)hi, k.field, k.msg);\n");
            std::fprintf(out, "    } else r(inside((long)value(c, k.field), lo, hi), k.field, k.msg);\n");
            std::fprintf(out, "}\n\n");

            std::fprintf(out, "// 段を走らせ、閉じた段の箱をファイルに書いた順に繋ぐ。\n");
            std::fprintf(out, "inline void validate(const Config &c, std::vector<Issue> &out) {\n");
            std::fprintf(out, "    static const int natural[] = {");
            for (size_t i = 0; i < natural.size(); i++)
                std::fprintf(out, "%s%d", i ? ", " : "", natural[i]);
            std::fprintf(out, "};\n");
            std::fprintf(out, "    std::vector<Issue> box[step_count];\n");
            std::fprintf(out, "    run([&](int at) { check(at, c, Report{box[at]}); });\n");
            std::fprintf(out, "    for (int i : natural) out.insert(out.end(), box[i].begin(), box[i].end());\n");
            std::fprintf(out, "}\n\n");
        }
    }

    /* ---- 仮想変数: 最後に決める ---- */
    /* from/to は手順の id。step_pos で添字 (-1 = まだ対応する手順が無い) を出す。
       virtual のものは TODO として残し、new/existing だけ実際に書く。 */
    {
        nx_tpl_var_t vb[256];
        size_t vn = 256;
        if (nx_tplcpp_vars(g, vb, &vn) == 0 && vn) {
            std::fprintf(out, "// ---- 変数: 仮想で置いておき、最後に決める ----\n");
            std::fprintf(out, "// origin=existing は既存を名指し、new は作る、virtual は未決。\n");
            std::fprintf(out, "// from/to は手順の id (空 = まだ無い)。\n");
            /* 添字を表に出さない。-1 のような番兵は「無い」と「先頭」が
               紛れるので、供給元/需要先の id をそのまま持つ (空 = 無い)。 */
            std::fprintf(out, "struct Var { const char *name; const char *existing; "
                              "const char *from; const char *to; };\n");
            std::fprintf(out, "static const Var vars[] = {\n");
            for (size_t i = 0; i < vn; i++) {
                /* 手順 id で一致 → 無ければラベルの語を含む手順を探す。
                   -1 は「この変数の供給元/需要先がまだ無い」という意味でだけ残す。
                   ラベルの語が 1 つに絞れれば、それを仮の対応として採用する。 */
                auto findStep = [&](const char *id) -> int {
                    if (!id || !*id) return -1;
                    for (size_t q = 0; q < emitted.size(); q++)
                        if (std::strcmp(g->nodes[emitted[q]].id, id) == 0) return (int)q;
                    /* ラベルの語との部分一致 (1 つに絞れたときだけ採用) */
                    int hit = -1, cnt = 0;
                    for (size_t q = 0; q < emitted.size(); q++) {
                        const char *lab = g->nodes[emitted[q]].label;
                        if (std::strstr(lab, id) || std::strstr(g->nodes[emitted[q]].id, id)) {
                            hit = (int)q;
                            cnt++;
                        }
                    }
                    return cnt == 1 ? hit : -1;
                };
                int fromIdx = findStep(vb[i].from);
                int toIdx = findStep(vb[i].to);
                if (fromIdx < 0 && vb[i].from[0])
                    std::fprintf(out, "    // TODO(dangling): %s の供給元 '%s' が手順に無い\n",
                                 vb[i].name, vb[i].from);
                if (toIdx < 0 && vb[i].to[0])
                    std::fprintf(out, "    // TODO(dangling): %s の需要先 '%s' が手順に無い\n",
                                 vb[i].name, vb[i].to);
                if (std::strcmp(vb[i].origin, "virtual") == 0) {
                    std::fprintf(out, "    // TODO(virtual): %s  は未決 (existing= or new= を後で決める)\n",
                                 vb[i].name);
                    continue;
                }
                std::fprintf(out, "    {");
                cpp_str(out, vb[i].name); std::fprintf(out, ", ");
                cpp_str(out, std::strcmp(vb[i].origin, "existing") == 0 ? vb[i].existing : "");
                std::fprintf(out, ", ");
                cpp_str(out, fromIdx >= 0 ? g->nodes[emitted[(size_t)fromIdx]].id : "");
                std::fprintf(out, ", ");
                cpp_str(out, toIdx >= 0 ? g->nodes[emitted[(size_t)toIdx]].id : "");
                std::fprintf(out, "},\n");
            }
            std::fprintf(out, "};\n\n");
        }
    }

    /* ---- 目的 (intent) と手順の対応 ---- */
    if (nIntent) {
        std::fprintf(out, "// 目的ごとに「どの手順から始めるかだけ」を持つ。\n");
        std::fprintf(out, "// 手順を差し替えてもここは変えない (目的が手順に引きずられない)。\n");
        std::fprintf(out, "struct Plan { const char *goal; int first; };\n");
        std::fprintf(out, "static const Plan plans[] = {\n");
        for (size_t gi = 0; gi < goalOrder.size(); gi++) {
            int start = (int)(gi < emitted.size() ? gi : 0);
            std::fprintf(out, "    {");
            cpp_str(out, g->nodes[goalOrder[gi]].id);
            std::fprintf(out, ", %d},\n", start);
        }
        std::fprintf(out, "};\n\n");
    }

    if (g->n_edges) {
        std::fprintf(out, "struct Edge { const char *from; const char *to; const char *kind; };\n");
        std::fprintf(out, "static const Edge edges[] = {\n");
        for (size_t e = 0; e < g->n_edges; e++) {
            const nx_tpl_edge_t &ed = g->edges[e];
            std::fprintf(out, "    {");
            cpp_str(out, g->nodes[ed.from].id); std::fprintf(out, ", ");
            cpp_str(out, g->nodes[ed.to].id);   std::fprintf(out, ", ");
            cpp_str(out, ed.kind);
            std::fprintf(out, "}%s,\n", ed.pruned ? "  // pruned" : "");
        }
        std::fprintf(out, "};\n\n");
    }

    std::fprintf(out, "} // namespace %s\n", name.c_str());
    return 0;
}

extern "C" int nx_tplcpp_export(const char *src, const char *ns, const char *path, FILE *out) {
    nx_tpl_graph_t g;
    std::memset(&g, 0, sizeof(g));
    if (nx_tplcpp_open(src, &g, NULL) != 0) return -1;
    int rc;
    if (path && *path) {
        FILE *f = std::fopen(path, "wb");
        if (!f) { nx_tplcpp_free(&g); return -1; }
        rc = nx_tplcpp_emit_cpp(&g, ns, f);
        std::fclose(f);
    } else {
        rc = nx_tplcpp_emit_cpp(&g, ns, out ? out : stdout);
    }
    nx_tplcpp_free(&g);
    return rc;
}

extern "C" int nx_tplcpp_svg(const nx_tpl_graph_t *g, const char *path, FILE *out) {
    if (!g || !path) return -1;
    /* app の表示レイアウトを「置き換えない」。ここで作るのは解析用の
       1 枚の SVG で、アプリには注入しない。ring は app 側の annulus
       (同時に差し替え可能なノード群) の写像にすぎない。 */
    FILE *f = std::fopen(path, "wb");
    if (!f) return -1;

    int W = 900, H = 700;
    std::fprintf(f, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n");
    std::fprintf(f, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" "
                    "viewBox=\"0 0 %d %d\">\n", W, H, W, H);
    std::fprintf(f, "<rect width=\"100%%\" height=\"100%%\" fill=\"#0f1115\"/>\n");

    /* 配置: リストの順 (g->order) のまま、左上から右へ、行が尽きたら下へ。
       位置は順番だけで決め、段は位置に使わない。
       上下の関係は「投げ縄」(辺を結ぶ括り) で表す。 */
    const int MARGIN = 40, COLW = 150, ROWH = 34;
    int cols = (W - 2 * MARGIN) / COLW;
    if (cols < 1) cols = 1;
    std::vector<double> nx(g->n_nodes), ny(g->n_nodes);
    for (size_t k = 0; k < g->n_nodes; k++) {
        /* order が無い/欠けていれば添字で埋める。 */
        int v = (g->order && g->n_order == g->n_nodes) ? g->order[k] : (int)k;
        if (v < 0 || v >= (int)g->n_nodes) v = (int)k;
        int col = (int)(k % (size_t)cols), sub = (int)(k / (size_t)cols);
        nx[(size_t)v] = MARGIN + col * COLW;
        ny[(size_t)v] = MARGIN + sub * ROWH;
    }

    /* 縁は「四角形を四角形に区切った、幅一定のもの」。
       外周の矩形から内側へ RIM ずつ区切って升目を作る。1 本の縁の幅は
       段数によらず常に RIM。ノードが入るのは最内の升目。 */
    int maxRank = 0;
    for (size_t i = 0; i < g->n_nodes; i++)
        if (g->ring && g->ring[i] > maxRank) maxRank = g->ring[i];
    const double RIM = 7.0;   /* 縁 1 本ぶんの幅 (段数によらず一定) */
    double frameW = (cols * COLW) + 40, frameH = 108.0;
    for (int band = 0; band <= maxRank; band++) {
        double off = RIM * (double)(maxRank - band);
        /* 1 本の縁: 外側の矩形から off だけ内側に入った矩形を、
           幅 RIM の枠として塗る (fill で太さを一定にする)。 */
        std::fprintf(f, "<rect class=\"rim\" x=\"%.1f\" y=\"%.1f\" "
                        "width=\"%.1f\" height=\"%.1f\" fill=\"none\" "
                        "stroke=\"%s\" stroke-width=\"%.1f\" data-band=\"%d\"/>\n",
                     MARGIN - 24 - off, MARGIN - 18 - off,
                     frameW + 2 * off, frameH + 2 * off,
                     band == 0 ? "#4c9be8" : "#2b3340", RIM - 1.0, band);
    }

    for (size_t i = 0; i < g->n_edges; i++) {
        const nx_tpl_edge_t &e = g->edges[i];
        double x1 = nx[e.from], y1 = ny[e.from], x2 = nx[e.to], y2 = ny[e.to];
        int rFrom = g->ring ? g->ring[e.from] : 0;
        int rTo = g->ring ? g->ring[e.to] : 0;
        bool toIsUp = rTo >= rFrom;
        int span = std::abs(rTo - rFrom);
        double mx = (x1 + x2) / 2, my = (y1 + y2) / 2;
        double dx = x2 - x1, dy = y2 - y1;
        double len = std::sqrt(dx * dx + dy * dy);
        if (len < 1) len = 1;
        double s = toIsUp ? -1.0 : 1.0;
        /* 張り出しも縁と同じ幅で積む (段差 span ぶん)。 */
        double bulge = RIM * (double)(span <= 0 ? 1 : span);
        double qx = mx - dy / len * bulge * s;
        double qy = my + dx / len * bulge * s;
        std::fprintf(f, "<path class=\"lasso\" d=\"M%.0f %.0f Q%.0f %.0f %.0f %.0f\" "
                        "fill=\"none\" stroke=\"%s\" stroke-width=\"1.2\" "
                        "data-from=\"%s\" data-to=\"%s\" data-kind=\"%s\" "
                        "data-up=\"%s\" data-span=\"%d\"/>",
                     x1, y1, qx, qy, x2, y2,
                     e.pruned ? "#5a3030" : "#3f6d8f",
                     esc(g->nodes[e.from].id).c_str(),
                     esc(g->nodes[e.to].id).c_str(),
                     esc(e.kind).c_str(),
                     toIsUp ? "to" : "from", span);
        std::fprintf(f, "\n");
    }

    for (size_t i = 0; i < g->n_nodes; i++) {
        const nx_tpl_node_t &n = g->nodes[i];
        bool layout = std::strstr(n.kind, "layout") != nullptr;
        std::fprintf(f, "<rect data-id=\"%s\" data-label=\"%s\" data-element=\"%s\" "
                        "data-action=\"%s\" data-kind=\"%s\" data-run=\"%s\" "
                        "x=\"%.0f\" y=\"%.0f\" "
                        "width=\"12\" height=\"12\" fill=\"%s\"/>\n",
                     esc(n.id).c_str(), esc(n.label).c_str(),
                     esc(n.element).c_str(), esc(n.action).c_str(),
                     esc(n.kind).c_str(), esc(n.run).c_str(),
                     nx[i] - 6, ny[i] - 6,
                     layout ? "#c9a227" : "#4c9be8");
        std::fprintf(f, "<text x=\"%.0f\" y=\"%.0f\" fill=\"#c8d2e0\" font-size=\"10\">%s</text>\n",
                     nx[i] + 9, ny[i] + 4, esc(n.id).c_str());
    }
    /* 図に名前を持たせる。無いと読み戻すたびに id が "svg" に化けて、
       同じ資産が別物になっていく。 */
    std::fprintf(f, "<text data-graph=\"%s\" x=\"16\" y=\"24\" fill=\"#c8d2e0\" "
                    "font-size=\"14\">%s</text>\n",
                 esc(g->graph).c_str(), esc(g->graph).c_str());
    std::fprintf(f, "</svg>\n");
    std::fclose(f);
    if (out) std::fprintf(out, "svg: %s (analysis only; app layout is not replaced)\n", path);
    return 0;
}

/* 1 本の辺について、辿りが外れたことを覚える。
   node は「そこへ入るところで間違えた」= 次回はその前で枝刈りする。 */
static int learn_edge(const char *graph, const char *branch, const char *node,
                      const char *kind, int delta, FILE *out) {
    const char *home = std::getenv("HOME");
    std::string dir = std::string(home && *home ? home : ".") + "/.neodax";
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::ofstream f(learning_path(), std::ios::app);
    if (!f) return -1;
    /* graph<TAB>branch<TAB>node<TAB>delta  (* はグラフ全体の成否) */
    f << graph << "\t" << branch << "\t" << node << "\t" << delta << "\n";
    /* 学習と同じ内容を、既存のテンプレートにも残す (後から検索・再利用できるように)。 */
    {
        /* target にグラフ、symbol に「ノード@边の種類」を入れる。
           これで同じノードでも種類違いは別行になり、区別が消えない。 */
        std::string sym = std::string(node) + "@" + kind;
        nx_template_record(delta > 0 ? "trail" : "prune", graph, sym.c_str(), 0,
                           delta > 0 ? "traced" : "not_traced", 0, out);
    }
    if (out) std::fprintf(out, "learn: %s/%s/%s(%s) %s\n", graph, branch, node, kind,
                          delta > 0 ? "ok" : "ng");
    return 0;
}

extern "C" int nx_tplcpp_record(const nx_tpl_graph_t *g, const char *branch, int ok, FILE *out) {
    if (!g || !branch) return -1;
    const char *home = std::getenv("HOME");
    std::string dir = std::string(home && *home ? home : ".") + "/.neodax";
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::ofstream f(learning_path(), std::ios::app);
    if (!f) return -1;
    /* graph<TAB>branch<TAB>step<TAB>delta  (* はグラフ全体の成否) */
    f << g->graph << "\t*\t*\t" << (ok ? 1 : -1) << "\n";
    if (out) std::fprintf(out, "learn: %s/%s %s\n", g->graph, branch, ok ? "ok" : "ng");
    return 0;
}

/* ===== circuit: gate を直列の段でつなぎ、同じ段は並列に走らせる =====
 *
 * なぜ要るか:
 *   日本語で書かれた曖昧な説明を、いきなり厳格な C++ にしようとすると
 *   行き詰まる。先に「回路」として段組みし、gate の本体は日本語のまま
 *   残す。並べ方 (直列 + 並列) だけを先に決め、本体は後で埋める。
 *
 * 並べ方:
 *   step の requires で段 (level) を求める。前提が無い gate は段 0。
 *   段 0 → 段 1 → … と直列に進み、同じ段の gate は std::async で並列。
 *   依存が無い gate 同士は順番が決まらないので、段で区切るのが最短。
 */

static int nx_circuit_levels(const std::vector<nx_the2_wf::Node> &nodes,
                             std::vector<int> &level) {
    const std::size_t n = nodes.size();
    level.assign(n, 0);
    std::map<std::string, int> idx;
    for (std::size_t i = 0; i < n; ++i) idx[nodes[i].name] = (int)i;
    /* 前提の段が確定してから自分の段を決める。順に押しても循環は無限に
       回らないよう、回数を n に抑える (残ったものは循環)。 */
    for (std::size_t round = 0; round < n; ++round) {
        bool moved = false;
        for (std::size_t i = 0; i < n; ++i) {
            for (const std::string &r : nodes[i].requires) {
                auto it = idx.find(r);
                if (it == idx.end() || it->second == (int)i) continue;
                const int want = level[it->second] + 1;
                if (level[i] < want) { level[i] = want; moved = true; }
            }
        }
        if (!moved) break;
    }
    for (std::size_t i = 0; i < n; ++i)
        for (const std::string &r : nodes[i].requires) {
            auto it = idx.find(r);
            if (it != idx.end() && it->second != (int)i &&
                level[i] <= level[it->second])
                return -1;   /* 循環: 段が決まらない */
        }
    return 0;
}

/* 文法は neodax 側で学ぶ (書く側に文法を覚えさせない)。
 * 書かれた行の先頭語 (知らない語) を ~/.neodax/grammar.tsv に hex で
 * 記録する (1 行 = hex(先頭語) TAB 出現数。追加だけ)。読むたびに
 * 数が増える = 「この語で文が始まることが分かった」が蓄積する。
 * 判断は neodax が先頭語の統計で行い、人に文法を教えてもらわない。 */
static std::string nx_hex_enc(const std::string &s) {
    static const char *d = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) { o += d[c >> 4]; o += d[c & 15]; }
    return o;
}
static void nx_grammar_learn(const std::string &head) {
    if (head.empty() || head == "step" || head == "state" || head == "goal" ||
        head == "remind" || head[0] == '#')
        return;
    const std::string path = std::string(std::getenv("HOME") ? std::getenv("HOME") : ".")
                             + "/.neodax/grammar.tsv";
    std::map<std::string, int> seen;
    if (std::FILE *f = std::fopen(path.c_str(), "rb")) {
        char line[4096];
        while (std::fgets(line, sizeof line, f)) {
            std::string l(line);
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            const size_t t = l.find('\t');
            if (t != std::string::npos) seen[l.substr(0, t)] = std::atoi(l.c_str() + t + 1);
        }
        std::fclose(f);
    }
    ++seen[nx_hex_enc(head)];
    if (std::FILE *f = std::fopen(path.c_str(), "wb")) {
        for (const auto &kv : seen)
            std::fprintf(f, "%s\t%d\n", kv.first.c_str(), kv.second);
        std::fclose(f);
    }
}

/* 日本語の文章を文 (句点区切り) に切る。spec の文法を人に書かせない。
 * 1 文 = 1 gate。文の並びがそのまま回路の直列になる。 */
static std::string nx_jp_split_sentences(const std::string &text) {
    std::string out, line;
    for (std::size_t i = 0; i < text.size();) {
        const std::string rest = text.substr(i);
        if (rest.compare(0, 3, "。") == 0 || rest.compare(0, 3, "！") == 0 ||
            rest.compare(0, 3, "？") == 0) {
            if (!line.empty()) { out += line + "\n"; line.clear(); }
            i += 3;
            continue;
        }
        if (text[i] == '\n') {
            if (!line.empty()) { out += line + "\n"; line.clear(); }
            i++;
            continue;
        }
        line += text[i++];
    }
    if (!line.empty()) out += line + "\n";
    return out;
}

/* 文から gate の名前を拾う (distinctive な語 1 個)。
 * 候補を全部集めて一番長い語を選ぶ: ASCII の語 (数字だけは除く) →
 * カタカナの語 → 漢字などの連なり。ひらがなは名前にならない (機能語)。
 * 名前が重複したら枝番を付ける (同じ語で始まる文は別の gate)。 */
static std::string nx_jp_pick_name(const std::string &s,
                                   std::set<std::string> &used) {
    std::vector<std::string> ascii_w, kata_w, kanji_w;
    std::size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_') {
            std::size_t j = i;
            while (j < s.size() && (((unsigned char)s[j] >= 'a' && (unsigned char)s[j] <= 'z') ||
                   ((unsigned char)s[j] >= 'A' && (unsigned char)s[j] <= 'Z') ||
                   ((unsigned char)s[j] >= '0' && (unsigned char)s[j] <= '9') || s[j] == '_')) j++;
            std::string w = s.substr(i, j - i);
            bool digits_only = true;
            for (char wc : w) if (wc < '0' || wc > '9') digits_only = false;
            if (!digits_only && w.size() >= 2) ascii_w.push_back(w);
            i = j;
        } else if (c >= 0x80) {
            int len = c < 0xE0 ? 2 : ((c & 0x20) ? 3 : 4);
            if (i + (std::size_t)len > s.size()) len = 1;
            std::string ch = s.substr(i, (std::size_t)len);
            const bool kata = ch.size() == 3 && (unsigned char)ch[0] == 0xE3 &&
                ((unsigned char)ch[1] == 0x82 ||
                 (unsigned char)ch[1] == 0x83) &&
                !((unsigned char)ch[1] == 0x82 && (unsigned char)ch[2] < 0xA0);
            if (kata) {
                if (!kata_w.empty()) kata_w.back() += ch;   /* カタカナは連なり */
                else kata_w.push_back(ch);
            } else if (!kata_w.empty()) kata_w.push_back("");  /* 連なりの区切り */
            if (!kata && ch.size() >= 3 && (unsigned char)ch[0] >= 0xE4 &&
                (unsigned char)ch[0] <= 0xE9 && kanji_w.size() < 4)
                kanji_w.push_back(ch);
            i += (std::size_t)len;
        } else {
            if (!kata_w.empty()) kata_w.push_back("");
            i++;
        }
    }
    /* 一番 distinctive な語: ASCII の最長 → カタカナの最長連なり → 漢字の頭 */
    std::string name;
    for (const std::string &w : ascii_w)
        if (w.size() > name.size()) name = w;
    if (name.empty())
        for (const std::string &w : kata_w) if (w.size() > name.size()) name = w;
    if (name.empty() && !kanji_w.empty()) name = kanji_w[0];
    if (name.empty()) name = s.substr(0, s.size() < 6 ? s.size() : 6);
    std::string base = name;
    int n = 2;
    while (used.count(name)) name = base + std::to_string(n++);
    used.insert(name);
    return name;
}

/* 文から前提を探す (語で繋ぐ)。前提の語 (前提/依存/→/requires) の後ろの
 * 文節と、既出 gate の名前・説明の語が重なった gate を前提にする。
 * 前提の語が無い文は直前の gate を前提にする (文章は直列)。 */
static std::vector<std::string> nx_jp_pick_deps(
        const std::string &line,
        const std::vector<std::pair<std::string, std::string>> &gates) {
    static const char *marks[] = { "前提", "依存", "requires", "→" };
    for (const char *m : marks) {
        const size_t p = line.find(m);
        if (p == std::string::npos) continue;
        const std::string after = line.substr(p + std::strlen(m));
        std::vector<std::string> deps;
        for (const auto &g : gates) {
            /* gate の名前か説明の ASCII 語が、前提の文節に載るか */
            bool hit = after.find(g.first) != std::string::npos;
            if (!hit) {
                std::size_t i = 0;
                while (i < g.second.size()) {
                    unsigned char c = (unsigned char)g.second[i];
                    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                        std::size_t j = i;
                        while (j < g.second.size() &&
                               (((unsigned char)g.second[j] >= 'a' && (unsigned char)g.second[j] <= 'z') ||
                                ((unsigned char)g.second[j] >= 'A' && (unsigned char)g.second[j] <= 'Z'))) j++;
                        std::string w = g.second.substr(i, j - i);
                        if (w.size() >= 3 && after.find(w) != std::string::npos) { hit = true; break; }
                        i = j;
                    } else i++;
                }
            }
            if (hit) deps.push_back(g.first);
        }
        if (!deps.empty()) return deps;
        return {};   /* 前提の語はあるが既出 gate に載らない → 直列に任せる */
    }
    return {};
}

/* 日本語の文章を spec の行に落とす (neodax が spec を作る。書かせない)。
 *   - 文 (句点区切り) ごとに 1 行: 「名前 説明」
 *   - 文の中に前提の語 (前提/依存/→/requires) があれば、その後ろにある
 *     既出 gate の名前を前提にする (語で繋ぐ)
 *   - 前提の語が無い文は、直前の文の gate を前提にする (文章は直列) */
static std::string nx_jp_to_spec(const std::string &text) {
    const std::string lines = nx_jp_split_sentences(text);
    std::set<std::string> used_names;
    std::vector<std::pair<std::string, std::string>> gates;  /* 名前と説明 */
    std::vector<std::string> out_lines;
    std::istringstream is(lines);
    std::string line;
    while (std::getline(is, line)) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
        if (line.empty()) continue;
        if (line[0] == '#') { out_lines.push_back(line); continue; }
        /* 既に spec の文法で書かれた行はそのまま使う */
        const size_t sp = line.find(' ');
        const std::string head = sp == std::string::npos ? line : line.substr(0, sp);
        if (head == "step" || head == "state" || head == "goal" || head == "remind") {
            out_lines.push_back(line);
            continue;
        }
        if (head == "wire") { out_lines.push_back(""); continue; }   /* 結線済み。落とす */
        /* 「前提:…」だけの文は宣言なので gate を作らない (wire だけ)。
           読み方の説明を書き方の回路に混ぜないため。 */
        if (line.compare(0, 7, "前提:") == 0 || line.compare(0, 7, "前提 ") == 0) {
            std::vector<std::string> dv = nx_jp_pick_deps(line, gates);
            if (!dv.empty() && !gates.empty()) {
                std::string deps;
                for (const std::string &g : dv) { if (!deps.empty()) deps += " "; deps += g; }
                /* 直前の gate に wire を足す (結線として spec に残す) */
                out_lines.push_back("wire " + gates.back().first + " " + deps);
            }
            continue;
        }
        const std::string name = nx_jp_pick_name(line, used_names);
        const std::string rest = line;
        /* 前提の語の後ろの文節と既出 gate の語が重なった gate を前提にする */
        std::vector<std::string> dv = nx_jp_pick_deps(line, gates);
        if (dv.empty() && !gates.empty()) dv.push_back(gates.back().first);  /* 直列 */
        std::string deps;
        for (const std::string &g : dv) { if (!deps.empty()) deps += " "; deps += g; }
        gates.push_back({name, rest});
        out_lines.push_back("step " + name + " " + rest +
                            (deps.empty() ? "" : " requires: " + deps));
    }
    /* wire 行を step 行の requires に寄せる (落とした wire の結線を残す) */
    std::vector<std::string> final_lines;
    for (const std::string &l : out_lines) {
        const size_t sp = l.find(' ');
        const std::string head = sp == std::string::npos ? l : l.substr(0, sp);
        if (head != "wire") { final_lines.push_back(l); continue; }
        /* wire <gate> <dep>... : gate の step 行に requires を足す */
        std::istringstream ws(l.substr(sp + 1));
        std::string gate_name, dep, all_deps;
        ws >> gate_name;
        while (ws >> dep) { if (!all_deps.empty()) all_deps += " "; all_deps += dep; }
        for (std::string &fl : final_lines) {
            if (fl.compare(0, 5, "step ") != 0) continue;
            const size_t s2 = fl.find(' ', 5);
            const std::string nm = s2 == std::string::npos ? "" : fl.substr(5, s2 - 5);
            if (nm != gate_name) continue;
            /* 自分自身を前提にしない (自己ループ)。既に載っている前提も足さない */
            std::string add;
            std::istringstream ds(all_deps);
            std::string dep2;
            std::size_t have = fl.find("requires:");
            while (ds >> dep2) {
                if (dep2 == gate_name) continue;
                if (have != std::string::npos &&
                    fl.find(dep2, have) != std::string::npos) continue;
                if (!add.empty()) add += " ";
                add += dep2;
            }
            if (add.empty()) break;
            if (have != std::string::npos) fl += " " + add;
            else fl += " requires: " + add;
            break;
        }
    }
    std::string out;
    for (const std::string &l : final_lines) if (!l.empty()) out += l + "\n";
    return out;
}

/* 16 進の列 (nx_hex_enc の逆) を戻す。壊れた列は空を返す。 */
static std::string nx_hex_dec(const std::string &h) {
    auto v = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    std::string o;
    for (size_t i = 0; i + 1 < h.size(); i += 2) {
        const int a = v(h[i]), b = v(h[i + 1]);
        if (a < 0 || b < 0) return "";
        o += (char)((a << 4) | b);
    }
    return o;
}

/* grammar.tsv を読み、先頭語 (復号済み) -> 出現数 を返す。
   学習 (nx_grammar_learn) より前に読むこと (今回の行を数えない)。 */
static std::map<std::string, int> nx_grammar_counts() {
    std::map<std::string, int> out;
    const std::string path = std::string(std::getenv("HOME") ? std::getenv("HOME") : ".")
                             + "/.neodax/grammar.tsv";
    std::ifstream f(path);
    std::string l;
    while (std::getline(f, l)) {
        while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back();
        const size_t t = l.find('\t');
        if (t == std::string::npos) continue;
        const std::string head = nx_hex_dec(l.substr(0, t));
        if (head.empty()) continue;
        out[head] += std::atoi(l.c_str() + t + 1);
    }
    return out;
}

/* 語の集合: ASCII は 2 字以上の英数の語 (小文字)、日本語は隣り合う 2 字の組。
   前提の補完で「鎖の重なり」を数える単位 (語で比べる)。 */
static std::set<std::string> nx_tokens(const std::string &s) {
    std::set<std::string> t;
    std::vector<std::string> ja;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            size_t j = i;
            while (j < s.size() && std::isalnum((unsigned char)s[j])) j++;
            if (j - i >= 2) {
                std::string w = s.substr(i, j - i);
                for (char &ch : w) ch = (char)std::tolower((unsigned char)ch);
                t.insert(w);
            }
            i = (j > i) ? j : i + 1;
        } else {
            const size_t n = c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4);
            if (i + n > s.size()) break;
            ja.push_back(s.substr(i, n));
            i += n;
        }
    }
    for (size_t k = 0; k + 1 < ja.size(); k++) t.insert(ja[k] + ja[k + 1]);
    return t;
}

/* 2 つの文の語の重なり (共通の語の数) */
static int nx_token_overlap(const std::string &a, const std::string &b) {
    const std::set<std::string> ta = nx_tokens(a), tb = nx_tokens(b);
    int n = 0;
    for (const std::string &x : ta) if (tb.count(x)) n++;
    return n;
}

/* 曖昧な行を回路の形に寄せる (文法の学習は neodax 側)。
 *   - 「前提」「依存」「→」「requires」の語の後ろにある語を前提と解釈する
 *   - 知らない先頭語は gate の名前にする (学習もする)
 *   - 前提の語は行の中の語だけで解決する (外の語は wire にならない) */
static std::string nx_circuit_grammar(const std::string &spec,
                                      std::vector<std::string> &learned) {
    static const char *dep_marks[] = { "前提", "依存", "requires", "requires:" };
    const std::map<std::string, int> freq = nx_grammar_counts();   /* 学習の前に読む */
    std::vector<std::pair<std::string, std::string>> gates;       /* 名前, 説明 */
    std::vector<bool> gate_frequent;                              /* よく出る先頭語か */
    std::istringstream is(spec);
    std::string line, out;
    while (std::getline(is, line)) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') { out += line + "\n"; continue; }
        const size_t sp = line.find(' ');
        const std::string head = sp == std::string::npos ? line : line.substr(0, sp);
        const std::string known[] = { "step", "state", "goal", "remind" };
        bool known_head = false;
        for (const std::string &k : known) if (head == k) known_head = true;
        if (known_head) {
            /* step の行は既出 gate として覚える (前提の語の重なりに使う) */
            if (head == "step") {
                const size_t s1 = line.find(' ');
                if (s1 != std::string::npos) {
                    const size_t s2 = line.find(' ', s1 + 1);
                    const std::string nm = line.substr(s1 + 1, s2 == std::string::npos
                                                       ? std::string::npos : s2 - s1 - 1);
                    const std::string desc = s2 == std::string::npos ? "" : line.substr(s2 + 1);
                    gates.push_back({nm, desc});
                    gate_frequent.push_back(false);
                }
            }
            out += line + "\n"; continue;
        }

        /* 曖昧な行: そのまま gate に寄せる。先頭語 = 名前、残り = 説明。
           行中に前提を示す語があれば、その後ろの 1 語を前提にする。 */
        std::string rest = sp == std::string::npos ? "" : line.substr(sp + 1);
        std::string req;
        for (const char *m : dep_marks) {
            const size_t p = line.find(m);
            if (p != std::string::npos) {
                /* 前提の語 = マークの直後の 1 塊 (半角空白で切る) */
                const size_t b = p + std::strlen(m);
                size_t e = b;
                while (e < line.size() && line[e] == ' ') e++;
                size_t f2 = line.find(' ', e);
                if (f2 == std::string::npos) f2 = line.size();
                if (f2 > e) req = line.substr(e, f2 - e);
                break;
            }
        }
        /* 前提の語が行内に無いときの補完:
             (a) 既出 gate の名前・説明と語が 2 つ以上重なれば、その gate を前提にする
             (b) それも無く、先頭語がよく出る (出現数 2 以上) なら、直前のよく出る語の gate と繋ぐ */
        if (req.empty()) {
            for (size_t g = gates.size(); g-- > 0 && req.empty();)
                if (nx_token_overlap(rest, gates[g].first + " " + gates[g].second) >= 2)
                    req = gates[g].first;
        }
        const auto fit = freq.find(head);
        const bool frequent = fit != freq.end() && fit->second >= 2;
        if (req.empty() && frequent) {
            for (size_t g = gates.size(); g-- > 0;)
                if (gate_frequent[g]) { req = gates[g].first; break; }
        }
        if (req == head) req.clear();   /* 自己ループは作らない */
        gates.push_back({head, rest});
        gate_frequent.push_back(frequent);

        nx_grammar_learn(head);
        learned.push_back(head);
        out += "step " + head + " " + rest;
        if (!req.empty()) out += " requires: " + req;
        out += "\n";
    }
    return out;
}

/* ===== 回路の分岐の手直し (削除 / 交換 / スキップ) =====
 *
 * 実行経路は変えない。読み込んだ段 (nodes) を組む前に、
 * データ (~/.neodax/circuit.tsv) の操作を適用するだけ。
 * 1 行 1 操作、行指向で差分が読める:
 *
 *   削除 <段名>            その step を回路から除く。
 *                          requires がそれを見ていたら、その向きも外す
 *                          (残すと段が決まらない)
 *   交換 <段名A> <段名B>   2 つの段の本体 (desc と makes = do: の中身)
 *                          を入れ替える。段の位置と requires はそのまま
 *   スキップ <段名>        段の順序と配線はそのまま。実行だけしない
 *                          (生成 C++ で skip と明示する)
 *
 * データなので消しても経路は残る。迷ったら残す。
 */
static std::set<std::string> nx_circuit_apply_edits(std::vector<nx_the2_wf::Node> &nodes,
                                                    FILE *out) {
    std::set<std::string> skipped;
    const char *home = std::getenv("HOME");
    const std::string path = std::string(home && *home ? home : ".") +
                             "/.neodax/circuit.tsv";
    std::ifstream in(path);
    if (!in) return skipped;   /* データが無ければ何もしない */
    auto find_node = [&](const std::string &name) -> int {
        for (size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].name == name) return (int)i;
        return -1;
    };
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
            line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream is(line);
        std::string op, a, b;
        is >> op >> a >> b;
        if (op == "削除" || op == "スキップ") {
            int i = find_node(a);
            if (i < 0) {
                std::fprintf(out, "EDIT\t見つからない\t%s\t%s\n", op.c_str(), a.c_str());
                continue;
            }
            if (op == "スキップ") {
                skipped.insert(a);
                std::fprintf(out, "EDIT\tスキップ\t%s\n", a.c_str());
            } else {
                /* 削除: requires の向きも外す */
                nodes.erase(nodes.begin() + i);
                for (auto &n : nodes)
                    n.requires.erase(
                        std::remove(n.requires.begin(), n.requires.end(), a),
                        n.requires.end());
                skipped.erase(a);
                std::fprintf(out, "EDIT\t削除\t%s\n", a.c_str());
            }
        } else if (op == "交換") {
            int ia = find_node(a), ib = find_node(b);
            if (ia < 0 || ib < 0) {
                std::fprintf(out, "EDIT\t見つからない\t%s\t%s\t%s\n",
                             op.c_str(), a.c_str(), b.c_str());
                continue;
            }
            std::swap(nodes[(size_t)ia].desc, nodes[(size_t)ib].desc);
            std::swap(nodes[(size_t)ia].makes, nodes[(size_t)ib].makes);
            std::fprintf(out, "EDIT\t交換\t%s\t%s\n", a.c_str(), b.c_str());
        } else {
            std::fprintf(out, "EDIT\t知らない操作\t%s\n", op.c_str());
        }
    }
    return skipped;
}

static int nx_vibe_code_circuit_impl(const nx_vibe_t *v, FILE *out,
                                     the2_presenter::Screen *screen_out) {
    if (!v || !out) return -1;
    const std::string spec_raw = v->spec ? v->spec : "";
    const std::string ns = (v->ns && *v->ns) ? v->ns : "nx_vibe";

    /* 日本語の文章 → spec (neodax が spec を作る) → 文法の学習と寄せ */
    std::vector<std::string> learned;
    /* 書き方 (x : 型 = 関数(入力)) を spec 行に直してから読む。読む側は変えない */
    const std::string spec = nx_circuit_grammar(
        nx_jp_to_spec(nx_presenter::present_spec(spec_raw)), learned);
    if (!learned.empty()) {
        std::string heads;
        for (size_t i = 0; i < learned.size() && i < 5; ++i)
            heads += (i ? "、" : "") + learned[i];
        std::fprintf(out, "GRAMMAR\t学習した先頭語\t%s\n", heads.c_str());
    }

    std::map<std::string, std::string> state;
    std::vector<std::pair<std::string, std::map<std::string, std::string>>> goals;
    std::vector<nx_the2_wf::Node> nodes;
    std::vector<std::string> notes;
    nx_the2_wf::read_spec(spec, state, goals, nodes, notes);
    for (const std::string &n : notes) std::fprintf(out, "%s\n", n.c_str());

    /* 分岐の手直しはデータで足す (~/.neodax/circuit.tsv)。組む前に適用。 */
    const std::set<std::string> skipped = nx_circuit_apply_edits(nodes, out);

    std::vector<int> level;
    const int circ = nx_circuit_levels(nodes, level);
    if (circ != 0)
        std::fprintf(out, "FINDING\t前提が循環している (段が決まらない)\n");

    if (screen_out) {
        the2_presenter::Model model;
        model.title = "circuit 解析";
        model.selected_strategy = "circuit";
        model.findings = notes;
        if (circ != 0)
            model.findings.push_back("前提が循環している (段が決まらない)");
        for (const nx_the2_wf::Node &n : nodes) {
            the2_presenter::Node item;
            item.id = n.name;
            item.label = n.desc.empty() ? n.name : n.desc;
            item.area = the2_presenter::Area::model;
            model.nodes.push_back(item);
            for (const std::string &required : n.requires)
                model.edges.push_back({required, "requires", n.name});
        }
        *screen_out = the2_presenter::present(model);
    }

    /* 段ごとに gate を集める。段の幅 = 並列に走る数。 */
    std::map<int, std::vector<int>> waves;
    int depth = 0;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        waves[level[i]].push_back((int)i);
        if (level[i] > depth) depth = level[i];
    }
    std::size_t width = 0;
    for (const auto &w : waves) width = w.second.size() > width ? w.second.size() : width;

    std::fprintf(out, "WF\tcircuit\n");
    std::fprintf(out, "CIRCUIT\tdepth=%d\twidth=%d\tgates=%d\n", depth,
                 (int)width, (int)nodes.size());
    for (const auto &w : waves) {
        std::fprintf(out, "LEVEL\t%d\tgates=%d", w.first, (int)w.second.size());
        for (int i : w.second) {
            const std::string &nm = nodes[(size_t)i].name;
            std::fprintf(out, "\t%s%s", nm.c_str(),
                         skipped.count(nm) ? " [skip]" : "");
        }
        std::fprintf(out, "\n");
        for (int i : w.second)
            for (const std::string &r : nodes[(size_t)i].requires)
                std::fprintf(out, "WIRE\t%s\t->\t%s\n", r.c_str(),
                             nodes[(size_t)i].name.c_str());
    }

    /* C++ を出す (--out)。本体は日本語の説明のままコメントで残す。
       同じ段は std::async で並列、段の境目だけ待つ (直列)。 */
    if (v->out && *v->out) {
        std::FILE *f = std::fopen(v->out, "wb");
        if (!f) {
            std::fprintf(out, "FINDING\t書けない: %s\n", v->out);
            return 1;
        }
        std::fprintf(f, "// generated by neodax vibe --workflow circuit\n");
        std::fprintf(f, "// ===== NX TEMPLATE =====\n// id: vibe.circuit.%s\n"
                        "// kind: generated\n// ===== /NX TEMPLATE =====\n\n", ns.c_str());
        std::fprintf(f, "#include <cstdio>\n#include <future>\n#include <map>\n#include <string>\n"
                        "#include <vector>\n\nnamespace %s {\n\n", ns.c_str());
        /* 結果の組: State は「引数 (requires が出した結果) を入れた map」。
           gate はその写し + 自分の結果 (do: のキー) を返すので、
           段をまたいでも 引数と結果の組がずれない。 */
        std::fprintf(f, "using State = std::map<std::string, std::string>;\n\n");
        for (int lv = 0; lv <= depth; ++lv) {
            auto it = waves.find(lv);
            if (it == waves.end()) continue;
            for (int i : it->second) {
                const nx_the2_wf::Node &n = nodes[(size_t)i];
                /* 書き方だけを出す: gate 名と前提 (wire)。日本語の説明は
                   spec (読み方のデータ) 側に置いたまま、C++ に混ぜない */
                std::fprintf(f, "/* gate %s (段 %d)\n", n.name.c_str(), lv);
                if (!n.desc.empty()) std::fprintf(f, "   %s\n", n.desc.c_str());
                for (const auto &kv : n.makes)
                    std::fprintf(f, "   do: %s=%s\n", kv.first.c_str(), kv.second.c_str());
                for (const std::string &r : n.requires)
                    std::fprintf(f, "   requires: %s\n", r.c_str());
                std::fprintf(f, " */\n");
                std::fprintf(f, "static State gate_%s(const State &args, bool &ok) {\n",
                             n.name.c_str());
                if (skipped.count(n.name)) {
                    /* スキップでも結果と引数の組を保つ: 引数の写し + 自分の結果。
                       結果の値は引数の単純な写し (最初の値か空) で作る。 */
                    std::fprintf(f, "    // スキップ (circuit.tsv): 引数から結果を単純に作る\n");
                    std::fprintf(f, "    State out = args;\n");
                    std::fprintf(f, "    const std::string simple =\n");
                    std::fprintf(f, "        args.empty() ? std::string() : args.begin()->second;\n");
                    if (n.makes.empty()) {
                        std::fprintf(f, "    (void)simple; // do: のキーが無い\n");
                    } else {
                        for (const auto &kv : n.makes)
                            std::fprintf(f, "    out[\"%s\"] = simple; // 結果 %s\n",
                                         kv.first.c_str(), kv.first.c_str());
                    }
                    std::fprintf(f, "    ok = true;\n    return out;\n");
                } else {
                    std::fprintf(f, "    // TODO: 本体。引数 = requires の結果 / 結果 = do: のキー\n");
                    std::fprintf(f, "    ok = true;\n    return args;\n");
                }
                std::fprintf(f, "}\n\n");
            }
        }
        /* 遮延評価: 特定の箇所から呼ぶときは、回路全体ではなく
           その gate とその前提 (requires) だけを走らせる。
           run() (全体実行) はそのまま。無駄計算を避けるための入口。 */
        std::fprintf(f, "struct Ctx {\n"
                        "    State st;\n"
                        "    std::map<std::string, State> memo;\n"
                        "    std::vector<std::string> log; // 評価した gate (無駄計算の確認用)\n"
                        "};\n\n");
        for (int i = 0; i < (int)nodes.size(); ++i)
            std::fprintf(f, "static State eval_%s(Ctx &c);\n",
                         nodes[(size_t)i].name.c_str());
        std::fprintf(f, "\n");
        for (int i = 0; i < (int)nodes.size(); ++i) {
            const nx_the2_wf::Node &n = nodes[(size_t)i];
            std::fprintf(f, "static State eval_%s(Ctx &c) {\n", n.name.c_str());
            std::fprintf(f, "    auto it = c.memo.find(\"%s\");\n", n.name.c_str());
            std::fprintf(f, "    if (it != c.memo.end()) return it->second;\n");
            std::fprintf(f, "    State args = c.st;\n");
            for (const std::string &r : n.requires)
                std::fprintf(f, "    eval_%s(c); // 必要な前提だけ\n", r.c_str());
            std::fprintf(f, "    bool ok = true;\n");
            std::fprintf(f, "    State out = gate_%s(args, ok);\n", n.name.c_str());
            std::fprintf(f, "    c.st.insert(out.begin(), out.end());\n");
            std::fprintf(f, "    c.memo[\"%s\"] = out;\n", n.name.c_str());
            std::fprintf(f, "    c.log.push_back(\"%s\");\n", n.name.c_str());
            std::fprintf(f, "    return out;\n}\n\n");
        }
        std::fprintf(f, "int run() {\n");
        std::fprintf(f, "    // 段と段は直列、同じ段は並列 (依存がないので順番が自由)\n");
        std::fprintf(f, "    State st;\n    bool ok = true;\n");
        for (int lv = 0; lv <= depth; ++lv) {
            auto it = waves.find(lv);
            if (it->second.size() == 1) {
                std::fprintf(f, "    st = gate_%s(st, ok); // 段 %d\n",
                             nodes[(size_t)it->second[0]].name.c_str(), lv);
            } else {
                std::fprintf(f, "    { // 段 %d: %d 個を並列 (各段は st の写しで走る)\n", lv, (int)it->second.size());
                for (int i : it->second)
                    std::fprintf(f, "        auto f_%s = std::async(std::launch::async, [st]() {\n"
                                     "            bool ok2 = true;\n"
                                     "            return gate_%s(st, ok2);\n"
                                     "        });\n",
                                 nodes[(size_t)i].name.c_str(), nodes[(size_t)i].name.c_str());
                for (int i : it->second)
                    std::fprintf(f, "        { State r = f_%s.get(); st.insert(r.begin(), r.end()); }\n",
                                 nodes[(size_t)i].name.c_str());
                std::fprintf(f, "    }\n");
            }
        }
        std::fprintf(f, "    std::printf(\"circuit: %%s\\n\", ok ? \"ok\" : \"ng\");\n");
        std::fprintf(f, "    return ok ? 0 : 1;\n");
        std::fprintf(f, "}\n\n} // namespace %s\n\nint main() { return %s::run(); }\n", ns.c_str(), ns.c_str());
        std::fclose(f);
        std::fprintf(out, "OUT\t%s\n", v->out);
    }
    return 0;
}

extern "C" int nx_vibe_code_circuit(const nx_vibe_t *v, FILE *out) {
    return nx_vibe_code_circuit_impl(v, out, NULL);
}

extern "C" int nx_vibe_code_circuit_present(const nx_vibe_t *v, FILE *out,
                                             the2_presenter::Screen *screen) {
    if (!screen) return -1;
    return nx_vibe_code_circuit_impl(v, out, screen);
}

/* ===== amb: 曖昧さの回路 (1 変数に次元を複数設定し、話題ごとに逐次更新) =====
 *
 * 書き方は既存の印だけ。新しい記号は覚えさせない:
 *   bool 物が grain 物ごとに動いて自身で全てコントロールできないものか
 *   | 事前に決まったプロットが無く、決めていくしかないため予想できる、静的な環境か
 *   | …
 *
 *   先頭語 = 変数の名前。行の残り = 第 1 の次元 (問い)。
 *   | で始まる行 = その変数の次の次元。1 行 = 1 次元。
 *   | は the1 の本体継続と同じ印で、「前の行の単位を伸ばす」という意味。
 *   同名の変数は 1 つに寄せる (次元は後に足すだけ)。
 *   分岐の手直しは circuit.tsv の スキップ / 削除 を次元の名前に当てる
 *   (gate 側と同じデータ、同じ語)。生成 C++ は tools/amb と同じ形:
 *   f_<変数番号>_<次元番号>(Amb&, Unc) を順に呼び、1 変数に写しを渡していく。
 */

namespace nx_amb_wf {

struct Dim { std::string name; std::string ask; };
struct Var {
    std::string name;
    std::vector<Dim> dims;
    std::set<std::string> used;   /* 次元名の枝番用 (変数の中で一意) */
};

/* spec を読む。先頭語の行で変数を開き、| の行で次元を足す。 */
static void read_spec(const std::string &spec, std::vector<Var> &vars,
                      std::vector<std::string> &notes) {
    std::istringstream is(spec);
    std::string line;
    while (std::getline(is, line)) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '|') {   /* 次元の継続行 (the1 の本体継続と同じ印) */
            if (vars.empty()) {
                notes.push_back("FINDING\t| の次元に受け先の変数が無い (先頭語の行を先に書く)");
                continue;
            }
            std::string ask = line.substr(1);
            while (!ask.empty() && ask.front() == ' ') ask.erase(ask.begin());
            if (ask.empty()) continue;
            Var &var = vars.back();
            Dim d;
            d.name = nx_jp_pick_name(ask, var.used);
            d.ask = ask;
            var.dims.push_back(d);
            continue;
        }
        const size_t sp = line.find(' ');
        const std::string head = sp == std::string::npos ? line : line.substr(0, sp);
        std::string rest = sp == std::string::npos ? "" : line.substr(sp + 1);
        while (!rest.empty() && rest.front() == ' ') rest.erase(rest.begin());
        /* 旧い書き方 (bool<…><…>) は読まず、分け方を伝える。 */
        if (head.find('<') != std::string::npos) {
            notes.push_back("FINDING\t<> で並べた書き方は読まない (先頭語の行と | の行に分ける)");
            continue;
        }
        if (head == "state" || head == "goal" || head == "step" || head == "remind") {
            notes.push_back("DROP\t" + head + "\tamb は変数と次元だけを読む");
            continue;
        }
        /* 同名は 1 つに寄る。 */
        Var *var = NULL;
        for (Var &x : vars) if (x.name == head) { var = &x; break; }
        if (!var) {
            vars.emplace_back();
            var = &vars.back();
            var->name = head;
        } else {
            notes.push_back("MERGE\t" + head + "\t同名の変数に寄せた (次元は後に足す)");
        }
        if (!rest.empty()) {
            Dim d;
            d.name = nx_jp_pick_name(rest, var->used);
            d.ask = rest;
            var->dims.push_back(d);
        }
    }
}

/* circuit.tsv の スキップ / 削除 を次元の名前に当てる (データで足す。実行経路は変えない)。
   gate の交換など、次元に当たらない語は gate 側の読み手のものなので黙って飛ばさない:
   名前が次元に当たった行だけを扱う。 */
static std::set<std::string> apply_edits(std::vector<Var> &vars, FILE *out) {
    std::set<std::string> skipped;
    const char *home = std::getenv("HOME");
    const std::string path = std::string(home && *home ? home : ".") + "/.neodax/circuit.tsv";
    std::ifstream in(path);
    if (!in) return skipped;
    auto find_dim = [&vars](const std::string &name) -> Dim * {
        for (Var &var : vars)
            for (Dim &d : var.dims)
                if (d.name == name) return &d;
        return NULL;
    };
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream is(line);
        std::string op, a;
        is >> op >> a;
        if (op != "スキップ" && op != "削除") continue;
        if (!find_dim(a)) continue;
        if (op == "スキップ") {
            skipped.insert(a);
            std::fprintf(out, "EDIT\tスキップ\t%s\n", a.c_str());
        } else {
            for (Var &var : vars) {
                const auto it = std::remove_if(var.dims.begin(), var.dims.end(),
                                               [&a](const Dim &x) { return x.name == a; });
                var.dims.erase(it, var.dims.end());
            }
            std::fprintf(out, "EDIT\t削除\t%s\n", a.c_str());
        }
    }
    return skipped;
}

} // namespace nx_amb_wf

extern "C" int nx_vibe_code_amb(const nx_vibe_t *v, FILE *out) {
    if (!v || !out) return -1;
    const std::string spec = v->spec ? v->spec : "";
    const std::string ns = (v->ns && *v->ns) ? v->ns : "nx_amb";

    std::vector<nx_amb_wf::Var> vars;
    std::vector<std::string> notes;
    nx_amb_wf::read_spec(spec, vars, notes);
    const std::set<std::string> skipped = nx_amb_wf::apply_edits(vars, out);

    std::fprintf(out, "WF\tamb\n");
    int dims_all = 0;
    bool ok = !vars.empty();
    for (const nx_amb_wf::Var &var : vars) {
        std::fprintf(out, "VAR\t%s\tdims=%d\n", var.name.c_str(), (int)var.dims.size());
        if (var.dims.empty()) {
            ok = false;
            std::fprintf(out, "FINDING\t変数 %s に次元が無い (| の行を足す)\n", var.name.c_str());
        }
        for (const nx_amb_wf::Dim &d : var.dims) {
            ++dims_all;
            std::fprintf(out, "\tSLOT\t%s%s\t%s\n", d.name.c_str(),
                         skipped.count(d.name) ? " [skip]" : "", d.ask.c_str());
        }
    }
    for (const std::string &n : notes) std::fprintf(out, "%s\n", n.c_str());
    std::fprintf(out, "VERDICT\t%s\tvars=%d\tdims=%d\n", ok ? "OK" : "NG",
                 (int)vars.size(), dims_all);
    if (!ok) return 1;

    /* 生成 C++ (--out)。tools/amb と同じ形。変数が複数のときは
       スロットの鍵を <変数名>.<次元名> にして 1 つの Amb に寄せる。 */
    if (v->out && *v->out) {
        std::FILE *f = std::fopen(v->out, "wb");
        if (!f) { std::fprintf(out, "FINDING\t書けない: %s\n", v->out); return 1; }
        auto cstr = [](const std::string &s) {
            std::string o = "\"";
            for (unsigned char c : s) {
                if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
                else if (c == '\n') o += "\\n";
                else if (c == '\t') o += "\t";
                else o += (char)c;
            }
            o += "\"";
            return o;
        };
        const bool multi = vars.size() > 1;
        std::fprintf(f, "// generated by neodax vibe --workflow amb\n");
        std::fprintf(f, "// ===== NX TEMPLATE =====\n// id: vibe.amb.%s\n// kind: generated\n"
                        "// ===== /NX TEMPLATE =====\n\n", ns.c_str());
        std::fprintf(f, "#include <cstdio>\n#include <cstdlib>\n#include <map>\n"
                        "#include <string>\n#include <vector>\n\n");
        std::fprintf(f, "namespace %s {\n\n", ns.c_str());
        std::fprintf(f, "enum class Unc { Unknown = 0, Yes = 1, No = 2 };\n\n");
        std::fprintf(f, "// 1 つの変数に複数の引数の型 (次元) を設定する回路の本体\n");
        std::fprintf(f, "struct Amb {\n");
        std::fprintf(f, "    std::map<std::string, Unc> slots;      // 次元ごとの曖昧さの状態\n");
        std::fprintf(f, "    std::map<std::string, std::string> args; // 次元ごとの型の設定\n");
        std::fprintf(f, "};\n\n");
        int vi = 0;
        for (const nx_amb_wf::Var &var : vars) {
            int di = 0;
            for (const nx_amb_wf::Dim &d : var.dims) {
                const std::string key = multi ? var.name + "." + d.name : d.name;
                const std::string kl = cstr(key);
                const std::string ka = cstr(key + "_型");
                const char *kc = kl.c_str();
                const char *ka2 = ka.c_str();
                std::fprintf(f, "// f_%d_%d: %s = %s\n", vi, di, d.name.c_str(), d.ask.c_str());
                if (skipped.count(d.name)) {
                    std::fprintf(f, "static void f_%d_%d(Amb &a, Unc v) {\n", vi, di);
                    std::fprintf(f, "    (void)v;   // スキップ (circuit.tsv): 答えを受け取らない\n");
                    std::fprintf(f, "    // 結果は引数の写し (今の状態をそのまま返す)\n");
                    std::fprintf(f, "    Unc cur = a.slots.count(%s) ? a.slots[%s] : Unc::Unknown;\n",
                                 kc, kc);
                    std::fprintf(f, "    a.args[%s] = cur == Unc::Unknown ? \"未確定\"\n", ka2);
                    std::fprintf(f, "        : cur == Unc::Yes ? \"肯定\" : \"否定\";\n");
                    std::fprintf(f, "}\n\n");
                } else {
                    std::fprintf(f, "static void f_%d_%d(Amb &a, Unc v) {\n", vi, di);
                    std::fprintf(f, "    a.slots[%s] = v;   // 逐次更新 (前の関数の結果を引き継ぐ)\n", kc);
                    std::fprintf(f, "    a.args[%s] = v == Unc::Unknown ? \"未確定\"\n", ka2);
                    std::fprintf(f, "        : v == Unc::Yes ? \"肯定\" : \"否定\";\n");
                    std::fprintf(f, "}\n\n");
                }
                ++di;
            }
            ++vi;
        }
        std::fprintf(f, "static void run(const std::string &topic,\n");
        std::fprintf(f, "                 const std::map<std::string, Unc> &answers) {\n");
        std::fprintf(f, "    Amb a;   // 話題ごとの 1 変数\n");
        std::fprintf(f, "    a.args[\"topic\"] = topic;\n");
        vi = 0;
        for (const nx_amb_wf::Var &var : vars) {
            int di = 0;
            for (const nx_amb_wf::Dim &d : var.dims) {
                const std::string key = multi ? var.name + "." + d.name : d.name;
                const std::string kl = cstr(key);
                std::fprintf(f, "    {\n");
                std::fprintf(f, "        Unc v = Unc::Unknown;\n");
                std::fprintf(f, "        auto it = answers.find(%s);\n", kl.c_str());
                std::fprintf(f, "        if (it != answers.end()) v = it->second;\n");
                std::fprintf(f, "        f_%d_%d(a, v);\n", vi, di);
                std::fprintf(f, "    }\n");
                ++di;
            }
            ++vi;
        }
        std::fprintf(f, "    std::printf(\"topic=%%s\\n\", topic.c_str());\n");
        std::fprintf(f, "    for (const auto &kv : a.slots)\n");
        std::fprintf(f, "        std::printf(\"  %%s = %%d (%%s)\\n\", kv.first.c_str(),\n");
        std::fprintf(f, "                    (int)kv.second,\n");
        std::fprintf(f, "                    a.args[kv.first + std::string(\"_型\")].c_str());\n");
        std::fprintf(f, "}\n\n} // namespace %s\n\n", ns.c_str());
        /* main は名前空間の外 (グローバルの main が要る)。 */
        std::fprintf(f, "int main(int argc, char **argv) {\n");
        std::fprintf(f, "    using namespace %s;\n", ns.c_str());
        std::fprintf(f, "    std::string topic = argc > 1 ? argv[1] : \"(無題)\";\n");
        std::fprintf(f, "    std::map<std::string, Unc> answers;\n");
        std::fprintf(f, "    for (int i = 2; i < argc; ++i) {\n");
        std::fprintf(f, "        std::string arg = argv[i];\n");
        std::fprintf(f, "        size_t eq = arg.find('=');\n");
        std::fprintf(f, "        if (eq == std::string::npos) continue;\n");
        std::fprintf(f, "        answers[arg.substr(0, eq)] =\n");
        std::fprintf(f, "            (Unc)std::atoi(arg.substr(eq + 1).c_str());\n");
        std::fprintf(f, "    }\n");
        std::fprintf(f, "    run(topic, answers);\n");
        std::fprintf(f, "    return 0;\n");
        std::fprintf(f, "}\n");
        std::fclose(f);
        std::fprintf(out, "VIBE\t%s\n", v->out);
    }
    return 0;
}

/* amb 用の表示入口。既存関数の出力をそのまま返し、表示用 Model は
   その出力行から組み立てる。既存の amb 実装経路には分岐を足さない。 */
extern "C" int nx_vibe_code_amb_present(const nx_vibe_t *v, FILE *out,
                                          the2_presenter::Screen *screen) {
    if (!v || !out || !screen) return -1;
    FILE *captured = std::tmpfile();
    if (!captured) return -1;
    const int rc = nx_vibe_code_amb(v, captured);
    std::rewind(captured);

    the2_presenter::Model model;
    model.title = "amb 解析";
    model.selected_strategy = "amb";
    std::string current_var;
    char line[8192];
    while (std::fgets(line, sizeof(line), captured)) {
        std::fputs(line, out);
        std::string row(line);
        while (!row.empty() && (row.back() == '\n' || row.back() == '\r')) row.pop_back();
        if (row.rfind("VAR\t", 0) == 0) {
            const std::size_t end = row.find('\t', 4);
            current_var = row.substr(4, end == std::string::npos ? end : end - 4);
            the2_presenter::Node node;
            node.id = "var:" + current_var;
            node.label = "変数 " + current_var;
            node.area = the2_presenter::Area::model;
            model.nodes.push_back(node);
        } else if (row.rfind("\tSLOT\t", 0) == 0) {
            const std::size_t end = row.find('\t', 6);
            const std::string slot = row.substr(6, end == std::string::npos ? end : end - 6);
            the2_presenter::Node node;
            node.id = "slot:" + current_var + ":" + slot;
            node.label = slot;
            node.area = the2_presenter::Area::model;
            model.nodes.push_back(node);
            model.edges.push_back({"var:" + current_var, "contains", node.id});
        } else if (row.rfind("FINDING\t", 0) == 0) {
            model.findings.push_back(row.substr(8));
        } else if (row.rfind("VERDICT\t", 0) == 0) {
            model.findings.push_back(row);
        }
    }
    std::fclose(captured);
    *screen = the2_presenter::present(model);
    return rc;
}
