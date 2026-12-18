#include "nx_amb.hpp"

#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

namespace nxamb {

const char *unc_name(Unc u) {
    switch (u) {
        case Unc::Yes: return "肯定";
        case Unc::No:  return "否定";
        default:       return "未確定";
    }
}

static std::string ident(size_t i) { return "dim_" + std::to_string(i); }

std::vector<Dim> load_dims(const char *dims_path, const char *skip_path) {
    std::vector<Dim> dims;
    std::ifstream in(dims_path);
    std::string line;
    size_t i = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        size_t t = line.find('\t');
        if (t == std::string::npos) continue;
        Dim d;
        d.id = ident(i++);
        d.name = line.substr(0, t);
        d.question = line.substr(t + 1);
        dims.push_back(d);
    }
    if (skip_path && *skip_path) {
        std::ifstream s(skip_path);
        std::set<std::string> skip;
        while (std::getline(s, line)) {
            if (line.empty() || line[0] == '#') continue;
            skip.insert(line);
        }
        for (Dim &d : dims)
            if (skip.count(d.id)) d.skip = true;
    }
    return dims;
}

void apply(Amb &a, const Dim &d, Unc v) {
    if (d.skip) {
        /* スキップ: 引数と結果の間を通さない。スロットは更新せず、
           今の状態を args にそのまま写す (結果 = 引数の写し)。 */
        Unc cur = a.slots.count(d.id) ? a.slots[d.id] : Unc::Unknown;
        a.args[d.id + "_型"] = unc_name(cur);
        return;
    }
    a.slots[d.id] = v;
    a.args[d.id + "_型"] = unc_name(v);
}

void run(const std::string &topic, const std::vector<Dim> &dims,
         const std::map<std::string, Unc> &answers, FILE *out) {
    Amb a;
    a.args["topic"] = topic;
    for (const Dim &d : dims) {
        Unc v = Unc::Unknown;
        auto it = answers.find(d.id);
        if (it != answers.end()) v = it->second;
        apply(a, d, v);
    }
    std::fprintf(out, "topic=%s\n", topic.c_str());
    for (const auto &kv : a.slots)
        std::fprintf(out, "  %s = %d (%s)\n", kv.first.c_str(), (int)kv.second,
                     a.args[kv.first + "_型"].c_str());
    /* スキップした次元はスロットに現れない。args に引数の写しが残る。 */
    for (const Dim &d : dims) {
        if (!d.skip) continue;
        std::fprintf(out, "  %s (スキップ) 引数=%s\n", d.id.c_str(),
                     a.args[d.id + "_型"].c_str());
    }
}

} // namespace nxamb
