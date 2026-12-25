// chain_layers.hpp — 読む前の絞り込み (R2)。essay と think が共用する。
//
// 順番は 「タグ → 鎖」。本文は、両方を通った行だけ読む。
//   層1 (タグ): chain_tags.tsv を読む (表は 1 か所)。
//       文=否定 の鎖は読まない (対偶の深読みは次の巡に回す)。
//       語 のタグが付いた鎖は、その語の文脈として採用された実績がある。
//       その語のタグが付いていない鎖 (別の語の文脈) は読まない。
//       タグが 1 つも無い鎖 (古いデータ) は、層1 では止めない。
//   層2 (鎖): 検索語の鎖と chain_overlap >= 3 の行だけ本文を読む。
//       比べるのは、層1 を通った鎖だけ (同じタグ層の中だけ)。
// どの行も通らなければ全文を返す (鎖のないデータでも読めるように)。
#ifndef KOTOBA_CHAIN_LAYERS_HPP
#define KOTOBA_CHAIN_LAYERS_HPP

#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include "chain.hpp"
#include "hexio.hpp"

namespace chain_layers {

// 鎖 -> (タグ種, 値) の集合。chain_tags.tsv は hex の 3 列。
struct TagTable {
    std::map<std::string, std::set<std::pair<std::string,std::string>>> tags;
};

// 1 回だけ読む (essay / think の両方が同じ表を見る)
inline const TagTable& load_tags(){
    static TagTable t;
    static bool loaded=false;
    if(loaded) return t;
    loaded=true;
    std::ifstream f("chain_tags.tsv");
    std::string l;
    while(std::getline(f,l)){
        while(!l.empty()&&(l.back()=='\r'||l.back()=='\n')) l.pop_back();
        size_t t1=l.find('\t'); if(t1==std::string::npos) continue;
        size_t t2=l.find('\t',t1+1); if(t2==std::string::npos) continue;
        t.tags[hex_maybe(l.substr(0,t1))].insert(
            {hex_maybe(l.substr(t1+1,t2-t1-1)), hex_maybe(l.substr(t2+1))});
    }
    return t;
}

// 文脈 (改行区切り) を 2 段で絞る。term はその文脈の語。
inline std::string filter_by_layers(const std::string& term,const std::string& ctx){
    const std::string tc=chain_of(term);
    if(tc.empty()) return ctx;
    const TagTable& T=load_tags();
    std::string out; int kept=0;
    size_t p=0;
    while(p<ctx.size()){
        size_t e=ctx.find('\n',p); if(e==std::string::npos) e=ctx.size();
        std::string line=ctx.substr(p,e-p); p=e+1;
        if(line.empty()) continue;
        const std::string c=chain_of(line);
        if(c.empty()) continue;
        // 層1 (タグ)
        bool neg = c.find("not")!=std::string::npos;      // 旧データ互換
        auto it=T.tags.find(c);
        if(it!=T.tags.end()){
            bool has_word_tag=false, has_term=false;
            for(const auto& kv:it->second){
                if(kv.first=="文" && kv.second=="否定") neg=true;
                if(kv.first=="語"){ has_word_tag=true; if(kv.second==term) has_term=true; }
            }
            if(has_word_tag && !has_term) continue;   // 別の語の文脈 → 読まない
        }
        if(neg) continue;                              // 否定 → 次の巡
        // 層2 (鎖): 検索語の鎖と重なり 3 以上の行だけ本文を読む
        if(chain_overlap(tc,c)<3) continue;
        out+=line+"\n"; kept++;
    }
    return kept>0 ? out : ctx;
}

}  // namespace chain_layers
#endif
