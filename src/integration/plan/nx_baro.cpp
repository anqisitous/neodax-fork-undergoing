// nx_baro.cpp — フロー例のバロメータ (デバッグ用)
//
// 目的: neodax のフロー例を **統合せずに** 横断的に眺める。
//       1 例を読むのに node/edge を数える必要をなくす。
//
// 例ごとに 5 つの尺度を出し、最後に 1 行でまとめる:
//   width  実際に同じ段へ並んだノードの最大数 (neodax の ring から)
//   wide   幅 2 以上の段の数 (並列が効いている段)
//   fan    出次数の最大 (扇) と入次数の最大 (収束点)
//   iso    辺の無いノード。0 が良い
//   par    ソースに書かれた par= の最大。宣言と実態を比べるため
//
// 数字は「その例が何を主張しているか」に対して読む。
// par_matrix が par=8 と言っているなら width も 8 に近づくはず。
//
// これはデバッグ用。プロジェクトのコードには組み込まない。
#include "nx_baro.hpp"

#include "nx_tplcpp.hpp"

#include <dirent.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

// 1 ファイルから "par=N" の最大値を拾う。宣言の読み取りだけを行う。
int baro_par_in_file(const std::string &path) {
  FILE *f = std::fopen(path.c_str(), "rb");
  if (!f) return 0;
  int best = 0;
  std::string line;
  char buf[512];
  while (std::fgets(buf, sizeof buf, f)) {
    const char *p = buf;
    while ((p = std::strstr(p, "par=")) != nullptr) {
      p += 4;
      int v = std::atoi(p);
      if (v > best) best = v;
    }
  }
  std::fclose(f);
  return best;
}

std::vector<std::string> baro_list(const char *dir) {
  std::vector<std::string> out;
  DIR *d = opendir(dir);
  if (!d) return out;
  while (struct dirent *e = readdir(d)) {
    std::string nm = e->d_name;
    if (nm == "." || nm == "..") continue;
    if (nm.size() > 5 && nm.compare(nm.size() - 5, 5, ".node") == 0)
      out.push_back(std::string(dir) + "/" + nm);
  }
  closedir(d);
  std::sort(out.begin(), out.end());
  return out;
}

std::string baro_base(const std::string &p) {
  size_t s = p.find_last_of('/');
  std::string b = s == std::string::npos ? p : p.substr(s + 1);
  size_t dot = b.find_last_of('.');
  return dot == std::string::npos ? b : b.substr(0, dot);
}

}  // namespace

/* 外部公開は void* で受け (ヘッダで型を漏らさない)、中で型に戻す。 */
extern "C" int nx_baro_one_graph(const void *gv, const char *name, int par_decl, FILE *out) {
  const nx_tpl_graph_t *g = (const nx_tpl_graph_t *)gv;
  if (!gv) return -1;
  {
  if (!g || !out) return -1;
  if (g->n_nodes == 0) { std::fprintf(out, "BARO\t%-16s\tEMPTY\n", name); return 1; }

  const size_t n = g->n_nodes;
  std::vector<int> outdeg(n, 0), indeg(n, 0);
  for (size_t e = 0; e < g->n_edges; e++) {
    int a = g->edges[e].from, b = g->edges[e].to;
    if (a < 0 || b < 0 || (size_t)a >= n || (size_t)b >= n) continue;
    outdeg[a]++;
    indeg[b]++;
  }

  int max_out = 0, max_in = 0, isolated = 0;
  for (size_t i = 0; i < n; i++) {
    max_out = std::max(max_out, outdeg[i]);
    max_in = std::max(max_in, indeg[i]);
    if (outdeg[i] == 0 && indeg[i] == 0) isolated++;
  }

  // ring ごとのノード数 = 同じ段に並ぶ幅。
  // 注意: g->n_rings は「環に属するノード数」であって段の数ではない。
  //       段の数は ring[] の異なり数なので、ここで数え直す
  //       (数えずに使うと wide=2/0 のような比が出る)。
  std::map<int, int> ring_w;
  if (g->ring) {
    for (size_t i = 0; i < n; i++) ring_w[g->ring[i]]++;
  }
  const int n_stages = (int)ring_w.size();
  int width_max = 0, wide_rings = 0;
  for (const auto &kv : ring_w) {
    width_max = std::max(width_max, kv.second);
    if (kv.second >= 2) wide_rings++;
  }

  // 採点: 幅が実際に使われているか。宣言 par に対して段の幅がどこまで届くか。
  double use = 0.0;
  if (par_decl > 0) use = 100.0 * (double)width_max / (double)par_decl;
  else if (n_stages > 0) use = 100.0 * (double)wide_rings / (double)n_stages;

  double score = use;
  if (max_in >= 2) score += 20.0;   // 収束点がある
  score -= 30.0 * (double)isolated;
  if (score < 0.0) score = 0.0;
  if (score > 100.0) score = 100.0;
  const char *mark = score >= 70.0 ? "OK" : (score >= 40.0 ? "WEAK" : "THIN");
  // 宣言 par に対して段の幅が全然届かないときは、理由を添える。
  // 「par=8 と書いてあるのに 1 段しか無い」を数字だけから読み取れるようにする。
  const char *note = "";
  if (par_decl >= 4 && width_max <= 2) note = " PAR_UNUSED";
  if (isolated > 0) note = " ISOLATED";

  std::fprintf(out,
               "BARO\t%-16s\tn=%2zu e=%2zu wide=%d/%-2d width=%d par=%d "
               "fan=%d/%d iso=%d score=%3.0f %s%s\n",
               name, n, g->n_edges, wide_rings, n_stages, width_max, par_decl,
               max_out, max_in, isolated, score, mark, note);
  return 0;
  }
}

int nx_baro_dir(const char *dir, FILE *out) {
  if (!dir || !*dir) { std::fprintf(out, "baro: --dir required\n"); return 2; }
  if (!out) out = stdout;

  /* dir 全体を 1 つの資産として読む。node 行は .tsv、link 行は .node に
     分かれて置かれていても、neodax はディレクトリから両方寄せて読む。
     1 ファイルずつ読むと「link しか無い .node」を書式違いとして
     除外してしまい、資産の形を取り違える。 */
  {
    nx_tpl_graph_t gd;
    std::memset(&gd, 0, sizeof gd);
    nx_tpl_src_kind_t kd = NX_TPL_SRC_NONE;
    if (nx_tplcpp_open(dir, &gd, &kd) == 0 && gd.n_nodes > 0) {
      std::fprintf(out, "# baro — フロー例のバロメータ (デバッグ用)\n");
      std::fprintf(out, "# wide=幅2以上の段/全段  width=同じ段に並んだ最大数  par=宣言幅\n");
      std::fprintf(out, "# fan=出次数/入次数の最大  iso=孤立  score=幅の利用率+収束点-孤立\n");
      nx_baro_one_graph(&gd, baro_base(dir).c_str(), 0, out);
      nx_tplcpp_free(&gd);
      std::fprintf(out, "--done files=1 bad=0\n");
      return 0;
    }
    nx_tplcpp_free(&gd);
  }

  std::vector<std::string> files = baro_list(dir);
  if (files.empty()) { std::fprintf(out, "baro: *.node が無い %s\n", dir); return 1; }

  std::fprintf(out, "# baro — フロー例のバロメータ (デバッグ用)\n");
  std::fprintf(out, "# wide=幅2以上の段/全段  width=同じ段に並んだ最大数  par=宣言幅\n");
  std::fprintf(out, "# fan=出次数/入次数の最大  iso=孤立  score=幅の利用率+収束点-孤立\n");

  int bad = 0;
  for (const std::string &path : files) {
    nx_tpl_graph_t g;
    std::memset(&g, 0, sizeof g);
    nx_tpl_src_kind_t kind = NX_TPL_SRC_NONE;
    if (nx_tplcpp_open(path.c_str(), &g, &kind) != 0) {
      // 読めない理由を添える。中身が空なのか、書式が違うのかで対処が変わる。
      const char *why = "FORMAT";
      FILE *pf = std::fopen(path.c_str(), "rb");
      if (pf) {
        int lines = 0, has_node = 0, has_link = 0;
        char line[512];
        while (std::fgets(line, sizeof line, pf)) {
          lines++;
          if (std::strncmp(line, "node", 4) == 0) has_node = 1;
          if (std::strncmp(line, "link", 4) == 0) has_link = 1;
        }
        std::fclose(pf);
        if (lines <= 2 && !has_node && !has_link) why = "STUB";
        else if (!has_node && !has_link) why = "NO_NODE";
      } else {
        why = "NO_FILE";
      }
      std::fprintf(out, "BARO\t%-16s\tREAD_FAIL\t%s\n", baro_base(path).c_str(), why);
      bad++;
      continue;
    }
    const int par_decl = baro_par_in_file(path);
    nx_baro_one_graph(&g, baro_base(path).c_str(), par_decl, out);
    nx_tplcpp_free(&g);
  }
  std::fprintf(out, "--done files=%zu bad=%d\n", files.size(), bad);
  return bad ? 1 : 0;
}
