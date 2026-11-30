// nx_remind.cpp — 原理の保存と展開。
#include "nx_remind.hpp"

#include <sys/stat.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string remind_path() {
  const char *h = std::getenv("HOME");
  std::string base = h && *h ? h : ".";
  base += "/.neodax";
  mkdir(base.c_str(), 0755);
  return base + "/reminders.tsv";
}

/* 1 行を 3 列に切る。区切りはタブ。本文はタブを含まない前提で書く。 */
struct Row {
  std::string name, keys, body;
};

std::vector<Row> remind_load() {
  std::vector<Row> rows;
  std::ifstream in(remind_path());
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    Row r;
    size_t a = line.find('\t');
    if (a == std::string::npos) continue;
    size_t b = line.find('\t', a + 1);
    if (b == std::string::npos) continue;
    r.name = line.substr(0, a);
    r.keys = line.substr(a + 1, b - a - 1);
    r.body = line.substr(b + 1);
    rows.push_back(r);
  }
  return rows;
}

/* "k=v,k=v" を読む。値に空白が混じっても切れないよう ',' だけで割る。 */
std::map<std::string, std::string> remind_kv(const std::string &s) {
  std::map<std::string, std::string> m;
  std::istringstream is(s);
  std::string part;
  while (std::getline(is, part, ',')) {
    while (!part.empty() && part.front() == ' ') part.erase(part.begin());
    while (!part.empty() && part.back() == ' ') part.pop_back();
    if (part.empty()) continue;
    size_t eq = part.find('=');
    if (eq == std::string::npos) continue;
    m[part.substr(0, eq)] = part.substr(eq + 1);
  }
  return m;
}

/* 本文の ${名前} を置き換える。置き換えられない変数が残ったら、
   その原理は今の状況に当てられないので空を返す (黙って当てない)。 */
bool remind_subst(const std::string &body, const std::map<std::string, std::string> &kv,
                  const std::map<std::string, std::string> &def, std::string &out) {
  out.clear();
  for (size_t i = 0; i < body.size();) {
    if (body[i] == '$' && i + 1 < body.size() && body[i + 1] == '{') {
      size_t close = body.find('}', i + 2);
      if (close == std::string::npos) { out.push_back(body[i]); i++; continue; }
      std::string var = body.substr(i + 2, close - i - 2);
      /* 呼ぶ側の値が優先。無ければ原理の既定。どちらにも無ければ当てられない。
         注意: it が def を指したあと kv.end() と比べると、別のコンテナの
         end() 同士の比較になり、常に「見つかった」と判定されてしまう
         (空文字で埋まり、壊れた spec が黙って通る)。先に有無を確定させる。 */
      const std::string *val = nullptr;
      auto itk = kv.find(var);
      if (itk != kv.end()) val = &itk->second;
      else {
        auto itd = def.find(var);
        if (itd != def.end()) val = &itd->second;
      }
      if (!val) return false;
      out += *val;
      i = close + 1;
    } else {
      out.push_back(body[i]);
      i++;
    }
  }
  return true;
}

}  // namespace

extern "C" int nx_remind_save(const char *name, const char *keys, const char *body, FILE *out) {
  if (!name || !*name || !body || !*body) {
    if (out) std::fprintf(out, "remind: name と body が要ります\n");
    return 2;
  }
  std::vector<Row> rows = remind_load();
  bool replaced = false;
  for (Row &r : rows)
    if (r.name == name) {
      r.keys = keys ? keys : "";
      r.body = body;
      replaced = true;
    }
  if (!replaced) rows.push_back({name, keys ? keys : "", body});

  std::string path = remind_path();
  std::FILE *f = std::fopen(path.c_str(), "wb");
  if (!f) { if (out) std::fprintf(out, "remind: 書けません %s\n", path.c_str()); return 1; }
  std::fprintf(f, "# neodax reminders: name\tkeys\tbody\n");
  for (const Row &r : rows)
    std::fprintf(f, "%s\t%s\t%s\n", r.name.c_str(), r.keys.c_str(), r.body.c_str());
  std::fclose(f);
  if (out) std::fprintf(out, "REMIND\t%s\t%s\n", name, replaced ? "replaced" : "saved");
  return 0;
}

extern "C" const char *nx_remind_expand(const char *name, const char *overrides, FILE *out) {
  static std::string cache;
  cache.clear();
  if (!name || !*name) return cache.c_str();
  std::vector<Row> rows = remind_load();
  const Row *hit = nullptr;
  for (const Row &r : rows)
    if (r.name == name) { hit = &r; break; }
  if (!hit) {
    if (out) std::fprintf(out, "REMIND\t%s\tNOT_FOUND\n", name);
    return cache.c_str();
  }
  std::map<std::string, std::string> kv = remind_kv(overrides ? overrides : "");
  /* keys 列は「この原理が要求する変数」。既定値ではない。
     渡されていない変数は埋められないので、当てずに止める。
     既定にしてしまうと、状況を指定したつもりで前の状況の値が残る。 */
  std::map<std::string, std::string> def;
  std::string body = hit->body;
  /* 本文中の "\\n" は行の区切りとして扱う (1 原理に複数 step を置ける) */
  std::string joined;
  for (size_t i = 0; i < body.size(); i++) {
    if (body[i] == '\\' && i + 1 < body.size() && body[i + 1] == 'n') { joined.push_back('\n'); i++; }
    else joined.push_back(body[i]);
  }
  std::string expanded;
  /* 1 行ずつ置換する。行の切れ目を跨いで置換しない。 */
  std::istringstream ls(joined);
  std::string l;
  int nlines = 0;
  while (std::getline(ls, l)) {
    if (l.empty()) continue;
    std::string o;
    if (!remind_subst(l, kv, def, o)) {
      if (out) std::fprintf(out, "REMIND\t%s\tCANNOT_APPLY\t%s\n", name, l.c_str());
      return cache.c_str();
    }
    expanded += o + "\n";
    nlines++;
  }
  cache = expanded;
  if (out) std::fprintf(out, "REMIND\t%s\tAPPLIED\tlines=%d\n", name, nlines);
  return cache.c_str();
}

extern "C" int nx_remind_list(FILE *out) {
  if (!out) out = stdout;
  std::vector<Row> rows = remind_load();
  std::fprintf(out, "# reminders (%s)\n", remind_path().c_str());
  if (rows.empty()) { std::fprintf(out, "  (空)\n"); return 0; }
  for (const Row &r : rows)
    std::fprintf(out, "  %-16s keys=%s\n      %s\n", r.name.c_str(), r.keys.c_str(), r.body.c_str());
  return 0;
}
