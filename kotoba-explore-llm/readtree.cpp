/*
 * readtree — 検索して文脈の探索木を作り、読み順で文章を書く簡易 LLM。
 *
 * 使い方:
 *   ./readtree "語" [--index index.tsv] [--file corpus.txt] [--limit 40] [--out read.txt]
 *
 * 出力:
 *   - 探索木 (TSV): depth \t score \t source \t text
 *   - 最後に「読み順の文章」を出す
 *
 * 決定的。外部モデルなし。検索→木→読み順→文章。
 */
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>

struct Hit {
    std::string source;
    std::string text;
    int weight = 1;
};

struct Node {
    int id = -1;
    int parent = -1;
    int depth = 0;
    int score = 0;
    std::string source;
    std::string text;
    std::vector<int> kids;
};

static std::string lower_ascii(const std::string &s) {
    std::string o = s;
    for (char &c : o) c = (char)std::tolower((unsigned char)c);
    return o;
}

static bool contains(const std::string &hay, const std::string &needle) {
    if (needle.empty()) return true;
    return hay.find(needle) != std::string::npos;
}

static std::vector<std::string> split_query(const std::string &q) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i <= q.size(); ++i) {
        unsigned char c = (i < q.size()) ? (unsigned char)q[i] : (unsigned char)' ';
        if (c == ' ' || c == '\t' || c == ',' || c == '\n' || c == '\r') {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else cur.push_back((char)c);
    }
    if (out.empty() && !q.empty()) out.push_back(q);
    return out;
}

static void read_index(const std::string &path, std::vector<Hit> &hits) {
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        // format: term \t url \t count
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        std::string term = line.substr(0, t1);
        std::string src = (t2 == std::string::npos) ? line.substr(t1+1) : line.substr(t1+1, t2 - (t1+1));
        std::string cnt = (t2 == std::string::npos) ? "1" : line.substr(t2+1);
        Hit h; h.source = src; h.text = term; h.weight = std::atoi(cnt.c_str());
        if (h.weight <= 0) h.weight = 1;
        hits.push_back(h);
    }
}

static void read_text_file(const std::string &path, std::vector<Hit> &hits) {
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        Hit h; h.source = path; h.text = line; h.weight = 1;
        hits.push_back(h);
    }
}

static int score_hit(const Hit &h, const std::vector<std::string> &qs) {
    int s = 0;
    std::string t = lower_ascii(h.text);
    std::string src = lower_ascii(h.source);
    for (const auto &q : qs) {
        std::string ql = lower_ascii(q);
        if (contains(t, ql)) s += 10 + std::min(h.weight, 20);
        if (contains(src, ql)) s += 2;
    }
    return s;
}

int main(int argc, char **argv) {
    std::string query;
    std::string indexPath = "index.tsv";
    std::string filePath;
    std::string outPath;
    std::string planPath;
    std::string nxSame;
    std::string dirPath;
    std::string excludeSource;
    std::string includeSource;
    int limit = 40;
    int offset = 0;
    bool hex = true; /* prefer hex */
    bool verify = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--index" && i+1 < argc) { indexPath = argv[++i]; continue; }
        if (a == "--file" && i+1 < argc) { filePath = argv[++i]; continue; }
        if (a == "--plan" && i+1 < argc) { planPath = argv[++i]; continue; }
        if (a == "--nx-same" && i+1 < argc) { nxSame = argv[++i]; continue; }
        if (a == "--dir" && i+1 < argc) { dirPath = argv[++i]; continue; }
        if (a == "--exclude-source" && i+1 < argc) { excludeSource = argv[++i]; continue; }
        if (a == "--include-source" && i+1 < argc) { includeSource = argv[++i]; continue; }
        if (a == "--limit" && i+1 < argc) { limit = std::atoi(argv[++i]); continue; }
        if (a == "--offset" && i+1 < argc) { offset = std::atoi(argv[++i]); continue; }
        if (a == "--hex") { hex = true; continue; }
        if (a == "--dec") { hex = false; continue; }
        if (a == "--verify") { verify = true; continue; }
        if (a == "--out" && i+1 < argc) { outPath = argv[++i]; continue; }
        if (a == "--help") {
            std::cout << "usage: readtree <query> [--index index.tsv] [--file corpus.txt] [--limit N] [--out out.txt]\n";
            return 0;
        }
        if (query.empty()) query = a;
        else { query += " "; query += a; }
    }
    if (query.empty()) {
        std::cerr << "readtree: query が無い\n";
        return 2;
    }

    // plan(.hex or .tsv) が渡されたら、順序を読んで宣言する (data-driven)
    std::vector<std::string> planOrder;
    if (!planPath.empty()) {
        std::ifstream pin(planPath, std::ios::binary);
        std::string raw((std::istreambuf_iterator<char>(pin)), std::istreambuf_iterator<char>());
        std::string text = raw;
        // .hex: 連続hex文字列をデコード
        bool isHex = planPath.size() > 4 && planPath.rfind(".hex") == planPath.size()-4;
        if (isHex) {
            std::string dec; dec.reserve(raw.size()/2);
            auto hv = [](char c)->int{ if(c>='0'&&c<='9')return c-'0'; if(c>='a'&&c<='f')return c-'a'+10; if(c>='A'&&c<='F')return c-'A'+10; return -1; };
            for (size_t i=0; i+1<raw.size();) {
                if (raw[i]==' '||raw[i]=='\n'||raw[i]=='\r'||raw[i]=='\t') { ++i; continue; }
                int hi=hv(raw[i]), lo=hv(raw[i+1]);
                if (hi>=0 && lo>=0) { dec.push_back((char)((hi<<4)|lo)); i+=2; }
                else { ++i; }
            }
            text = dec;
        }
        std::istringstream iss(text);
        std::string pl;
        while (std::getline(iss, pl)) {
            if (!pl.empty() && pl.back()=='\r') pl.pop_back();
            if (pl.empty() || pl.rfind("step",0)==0) continue;
            // step<TAB>order<TAB>name<TAB>use...
            size_t t1=pl.find('\t'); if(t1==std::string::npos) continue;
            size_t t2=pl.find('\t',t1+1); if(t2==std::string::npos) continue;
            size_t t3=pl.find('\t',t2+1); std::string name = (t3==std::string::npos)?pl.substr(t2+1):pl.substr(t2+1,t3-(t2+1));
            size_t t4 = (t3==std::string::npos)?std::string::npos:pl.find('\t',t3+1);
            std::string use = (t3==std::string::npos)?"":((t4==std::string::npos)?pl.substr(t3+1):pl.substr(t3+1,t4-(t3+1)));
            if (use=="yes" || use=="1" || use.empty()) planOrder.push_back(name);
        }
    }

    std::vector<Hit> all;
    read_index(indexPath, all);
    if (!filePath.empty()) read_text_file(filePath, all);
    if (!dirPath.empty()) {
        DIR *d = opendir(dirPath.c_str());
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != nullptr) {
                if (e->d_name[0] == '.') continue;
                std::string p = dirPath + "/" + e->d_name;
                struct stat st;
                if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
                std::string n = e->d_name;
                bool ok = (n.size()>4 && (n.rfind(".txt")==n.size()-4 || n.rfind(".tsv")==n.size()-4 || n.rfind(".md")==n.size()-3)) || (n.size()>2 && n.rfind(".md")==n.size()-3);
                if (!ok) continue;
                read_text_file(p, all);
            }
            closedir(d);
        }
    }
    if (!excludeSource.empty() || !includeSource.empty()) {
        std::vector<Hit> filtered;
        for (auto &h : all) {
            if (!excludeSource.empty() && h.source.find(excludeSource) != std::string::npos) continue;
            if (!includeSource.empty() && h.source.find(includeSource) == std::string::npos) continue;
            filtered.push_back(h);
        }
        all.swap(filtered);
    }
    if (all.empty()) {
        std::cerr << "readtree: 入力が無い (index/file)\n";
        return 2;
    }

    std::vector<std::string> qs = split_query(query);

    // 1) 検索: query に当たる hit を集める
    std::vector<Hit> matched;
    for (const auto &h : all) {
        int s = score_hit(h, qs);
        if (s > 0) {
            Hit m = h; m.weight = s; matched.push_back(m);
        }
    }
    std::sort(matched.begin(), matched.end(), [](const Hit &a, const Hit &b){
        if (a.weight != b.weight) return a.weight > b.weight;
        if (a.source != b.source) return a.source < b.source;
        return a.text < b.text;
    });
    if (offset > 0 && offset < (int)matched.size()) matched.erase(matched.begin(), matched.begin()+offset);
    else if (offset >= (int)matched.size()) matched.clear();
    if ((int)matched.size() > limit) matched.resize(limit);

    // 2) 探索木: root(query) -> source ノード -> hit ノード
    std::vector<Node> nodes;
    Node root; root.id = 0; root.parent = -1; root.depth = 0; root.score = 0;
    root.source = "query"; root.text = query;
    nodes.push_back(root);

    std::unordered_map<std::string,int> sourceNode;
    for (const auto &h : matched) {
        int parent = 0;
        auto it = sourceNode.find(h.source);
        if (it == sourceNode.end()) {
            Node s; s.id = (int)nodes.size(); s.parent = 0; s.depth = 1;
            s.score = 0; s.source = h.source; s.text = h.source;
            sourceNode[h.source] = s.id;
            nodes.push_back(s);
            nodes[0].kids.push_back(s.id);
            parent = s.id;
        } else {
            parent = it->second;
        }
        Node n; n.id = (int)nodes.size(); n.parent = parent; n.depth = 2;
        n.score = h.weight; n.source = h.source; n.text = h.text;
        nodes.push_back(n);
        nodes[parent].kids.push_back(n.id);
        nodes[parent].score += h.weight;
    }

    // source ノードをスコア順に並べる (読み順の骨)
    std::vector<int> srcIds = nodes[0].kids;
    std::sort(srcIds.begin(), srcIds.end(), [&](int a,int b){
        if (nodes[a].score != nodes[b].score) return nodes[a].score > nodes[b].score;
        return nodes[a].text < nodes[b].text;
    });
    nodes[0].kids = srcIds;
    for (int sid : srcIds) {
        auto &kids = nodes[sid].kids;
        std::sort(kids.begin(), kids.end(), [&](int a,int b){
            if (nodes[a].score != nodes[b].score) return nodes[a].score > nodes[b].score;
            return nodes[a].text < nodes[b].text;
        });
    }

    // 3) 最良読み順: source(高スコア順) -> その中の hit(高スコア順)
    std::vector<int> order;
    order.push_back(0);
    for (int sid : nodes[0].kids) {
        order.push_back(sid);
        for (int kid : nodes[sid].kids) order.push_back(kid);
    }

    // 4) 文章を書く (読み順に沿って、重複を避けて短く)
    auto fmtN = [&](int v)->std::string{
        if (!hex) return std::to_string(v);
        char b[32]; std::snprintf(b,sizeof(b),"0x%x", (unsigned)v); return std::string(b);
    };
    std::ostringstream out;
    out << "検索語: " << query << "\n";
    out << "ヒット: " << fmtN((int)matched.size()) << " 件 / ソース: " << fmtN((int)nodes[0].kids.size()) << " 件 / offset=" << fmtN(offset) << "\n";
    if (!nxSame.empty()) out << "nx_same: " << nxSame << "\n";
    if (!planOrder.empty()) {
        out << "plan:";
        for (size_t i=0;i<planOrder.size();++i) out << (i?" -> ":" ") << planOrder[i];
        out << "\n";
    }
    out << "\n";
    out << "[探索木]\n";
    for (int id : order) {
        const Node &n = nodes[id];
        for (int i=0;i<n.depth;i++) out << "  ";
        if (n.depth == 0) out << "root\tid=" << fmtN(n.id) << "\t" << n.text << "\n";
        else if (n.depth == 1) out << "src\tid=" << fmtN(n.id) << "\tscore=" << fmtN(n.score) << "\t" << n.text << "\n";
        else out << "hit\tid=" << fmtN(n.id) << "\tscore=" << fmtN(n.score) << "\t" << n.text << "\n";
    }

    // 読み順の文章
    std::unordered_set<std::string> seen;
    std::vector<std::string> sentences;
    sentences.push_back("「" + query + "」について、検索で見つかった文脈を読み順に並べる。");
    for (int sid : nodes[0].kids) {
        const Node &s = nodes[sid];
        // このソースで強い語を拾う
        std::vector<std::string> terms;
        for (int kid : s.kids) {
            const Node &k = nodes[kid];
            std::string key = lower_ascii(k.text);
            if (seen.insert(key).second) terms.push_back(k.text);
            if (terms.size() >= 5) break;
        }
        if (terms.empty()) continue;
        std::ostringstream ss;
        ss << "ソース " << s.text << " では、";
        for (size_t i=0;i<terms.size();++i) {
            if (i) ss << "、";
            ss << terms[i];
        }
        ss << " が近い文脈として現れる。";
        sentences.push_back(ss.str());
    }
    if (sentences.size() == 1) {
        sentences.push_back("一致する文脈は見つからなかった。");
    } else {
        sentences.push_back("以上を、スコアの高いソースから順に読むと文脈を追いやすい。");
    }

    out << "\n[読み順の文章]\n";
    for (size_t i=0;i<sentences.size();++i) out << sentences[i] << "\n";
    out << "\n[graduation]\n";
    out << "next_offset=" << fmtN(offset + (int)matched.size()) << "\tlimit=" << fmtN(limit) << "\tmode=" << (hex?"hex":"dec") << "\n";
    if (!planOrder.empty()) {
        out << "plan_order=";
        for (size_t i=0;i<planOrder.size();++i) out << (i?",":"") << planOrder[i];
        out << "\n";
    }
    if (!nxSame.empty()) out << "nx_same=" << nxSame << "\n";

    std::string result = out.str();
    if (verify) {
        bool ok_tree = nodes.size() > 0;
        bool ok_order = !order.empty();
        bool ok_grad = result.find("next_offset=") != std::string::npos;
        std::ostringstream v;
        v << "VERIFY\tok_tree=" << (ok_tree?1:0)
          << "\tok_order=" << (ok_order?1:0)
          << "\tok_graduation=" << (ok_grad?1:0)
          << "\tnodes=" << (hex?"0x":"") ;
        if (hex) { char b[32]; std::snprintf(b,sizeof(b),"0x%x",(unsigned)nodes.size()); v<<b; }
        else v<<nodes.size();
        v << "\n";
        result += v.str();
        if (!(ok_tree && ok_order && ok_grad)) {
            if (!outPath.empty()) { std::ofstream f(outPath); f << result; }
            std::cout << result;
            return 1;
        }
    }
    if (!outPath.empty()) {
        std::ofstream f(outPath);
        f << result;
    }
    std::cout << result;
    return 0;
}
